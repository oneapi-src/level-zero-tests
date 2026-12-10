/*
 * Copyright (C) 2026 Intel Corporation
 * SPDX-License-Identifier: MIT
 */

#include "utils/utils_child.hpp"
#include "utils_process_platform.hpp"

#include <algorithm>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

#include <gtest/gtest.h>

#include "logging/logging.hpp"
#include "utils/utils_gtest_helper.hpp"
#include "utils/utils_string.hpp"
#include "utils/utils_system.hpp"

namespace level_zero_tests {

namespace {

std::string current_test_name() {
  const auto *info = ::testing::UnitTest::GetInstance()->current_test_info();
  if (info == nullptr) {
    return "";
  }
  return std::string(info->test_suite_name()) + "." + info->name();
}

class failure_file_cleanup : public ::testing::EmptyTestEventListener {
public:
  void track(const std::filesystem::path &path) { path_ = path; }

private:
  void OnTestEnd(const ::testing::TestInfo &) override {
    if (!path_.empty()) {
      std::error_code ignored;
      std::filesystem::remove(path_, ignored);
      path_.clear();
    }
  }

  std::filesystem::path path_;
};

struct failure_file {
  // UTF-8, as the launcher passes environment values.
  std::string path;
  std::string test;
};

// A helper passes its own failure file on to its children; a test process
// uses one file per test.
std::optional<failure_file> failure_file_for_children() {
  const std::string inherited = detail::environment_utf8(failure_file_variable);
  if (!inherited.empty()) {
    const std::string test = detail::environment_utf8(failure_test_variable);
    return failure_file{inherited, test.empty() ? "-" : test};
  }
  const std::string test = current_test_name();
  if (test.empty()) {
    return std::nullopt;
  }
  static std::mutex mutex;
  const std::lock_guard<std::mutex> lock(mutex);
  static failure_file_cleanup *cleanup = nullptr;
  static std::string file_test;
  static std::filesystem::path path;
  if (file_test != test) {
    // Parameterised test names can push a path in %TEMP% past MAX_PATH.
    std::ostringstream file_name;
    file_name << "lzt_failures_" << get_process_id() << "_" << std::hex
              << std::setw(8) << std::setfill('0')
              << (std::hash<std::string>{}(test)&0xffffffffu) << ".log";
    std::error_code ec;
    path = std::filesystem::temp_directory_path(ec) / file_name.str();
    if (ec) {
      return std::nullopt;
    }
    std::filesystem::remove(path, ec);
    if (cleanup == nullptr) {
      cleanup = new failure_file_cleanup;
      ::testing::UnitTest::GetInstance()->listeners().Append(cleanup);
    }
    cleanup->track(path);
    file_test = test;
  }
  return failure_file{path.u8string(), test};
}

std::string records_of(process_id_t pid) {
  const auto file = failure_file_for_children();
  if (!file || pid == 0) {
    return "";
  }
  std::ifstream input(std::filesystem::u8path(file->path));
  const std::string marker = " pid=" + std::to_string(pid) + " ";
  std::string records;
  for (std::string line; std::getline(input, line);) {
    if (line.find(marker) != std::string::npos) {
      records += "\n  " + line;
    }
  }
  return records;
}

bool report_exit(int exit_code, bool timed_out, process_id_t pid,
                 source_location where) {
  if (exit_code == 0 && !timed_out) {
    return true;
  }
  const std::string child = "Child process " + std::to_string(pid);
  if (exit_code == child_skip_exit_code && !timed_out) {
    const std::string message = child + " skipped" + records_of(pid);
    GTEST_MESSAGE_AT_(where.file, where.line, message.c_str(),
                      ::testing::TestPartResult::kSkip);
    return false;
  }
  ADD_FAILURE_AT(where.file, where.line)
      << child
      << (timed_out ? std::string(" timed out and was killed")
                    : " exited with status " + std::to_string(exit_code))
      << records_of(pid);
  return false;
}

void parse_ze_check(const std::string &summary, failure_record &record) {
  const auto arrow = summary.rfind(" --> ");
  if (arrow == std::string::npos) {
    return;
  }
  const auto call = summary.substr(arrow + 5);
  record.api = call.substr(0, call.find('('));
  const std::string which = "Which is: ";
  const auto value = summary.rfind(which, arrow);
  if (value == std::string::npos) {
    return;
  }
  const auto start = value + which.size();
  const auto line = summary.substr(start, summary.find('\n', start) - start);
  if (line.rfind("ZE_RESULT_", 0) == 0) {
    record.result = line.substr(0, line.find(' '));
    return;
  }
  // A number, or "Unknown ze_result_t value: <number>" from utils_string.
  try {
    const auto token = line.substr(line.find_last_of(' ') + 1);
    std::size_t parsed = 0;
    const long long code = std::stoll(token, &parsed);
    if (parsed != token.size()) {
      return;
    }
    record.result = std::to_string(code);
    // Casting a value outside the enum's range to ze_result_t is undefined.
    if (code >= 0 && code <= ZE_RESULT_FORCE_UINT32) {
      const std::string name = to_string(static_cast<ze_result_t>(code));
      if (name.find(' ') == std::string::npos) {
        record.result = name;
      }
    }
  } catch (const std::exception &) {
  }
}

// Records each check as it fails, so the line survives a later crash.
class failure_recorder : public ::testing::EmptyTestEventListener {
  void OnTestPartResult(const ::testing::TestPartResult &result) override {
    if (!result.failed()) {
      return;
    }
    failure_record record;
    record.message = result.summary();
    record.where = {result.file_name() ? result.file_name() : "unknown",
                    result.line_number()};
    parse_ze_check(record.message, record);
    record_failure(record);
  }
};

void record_outcome(const char *kind, const std::string &message,
                    source_location where = {}, const char *result = "-") {
  failure_record record;
  record.kind = kind;
  record.result = result;
  record.message = message;
  record.where = where;
  record_failure(record);
}

// A check that failed before the skip still fails the helper.
int skip_exit_code() {
  return ::testing::Test::HasFailure() ? 1 : child_skip_exit_code;
}

} // namespace

process_options detail::launch_options(const process_options &options) {
  const auto file = failure_file_for_children();
  if (!file) {
    return options;
  }
  process_options launch = options;
  if (!launch.environment) {
    launch.environment =
        child_environment({{failure_file_variable, file->path},
                           {failure_test_variable, file->test}});
    return launch;
  }
  auto &environment = *launch.environment;
  environment.erase(std::remove_if(environment.begin(), environment.end(),
                                   [](const std::string &entry) {
                                     const auto key =
                                         entry.substr(0, entry.find('='));
                                     return key == failure_file_variable ||
                                            key == failure_test_variable;
                                   }),
                    environment.end());
  environment.push_back(std::string(failure_file_variable) + "=" + file->path);
  environment.push_back(std::string(failure_test_variable) + "=" + file->test);
  return launch;
}

void skip_child(const std::string &reason, source_location where) {
  throw child_skipped(reason, where);
}

int run_child(const std::function<void()> &body) {
  ::testing::UnitTest::GetInstance()->listeners().Append(new failure_recorder);
  try {
    body();
  } catch (const child_skipped &e) {
    record_outcome("SKIP", e.what(), e.where());
    LOG_INFO << "[Child] Skipping: " << e.what() << " at "
             << to_string(e.where());
    return skip_exit_code();
  } catch (const LztGtestSkipExecutionException &e) {
    record_outcome("SKIP", e.what(), {}, "ZE_RESULT_ERROR_UNSUPPORTED_VERSION");
    LOG_INFO << "[Child] Skipping: " << e.what();
    return skip_exit_code();
  } catch (const located_error &e) {
    LOG_ERROR << "[Child] Failed: " << e.what();
    return 1;
  } catch (const std::exception &e) {
    record_outcome("FAIL", std::string("Uncaught exception: ") + e.what());
    LOG_ERROR << "[Child] Failed: " << e.what();
    return 1;
  } catch (...) {
    record_outcome("FAIL", "Uncaught exception of unknown type");
    LOG_ERROR << "[Child] Failed: unknown exception";
    return 1;
  }
  return ::testing::Test::HasFailure() ? 1 : 0;
}

bool expect_child_exit(process &child, source_location where) {
  const process_id_t pid = child.id();
  if (!child.exit_code()) {
    child.wait(where);
  }
  return report_exit(*child.exit_code(), false, pid, where);
}

bool expect_child_exit(const process_output &result, source_location where) {
  return report_exit(result.exit_code, result.timed_out, result.id, where);
}

} // namespace level_zero_tests

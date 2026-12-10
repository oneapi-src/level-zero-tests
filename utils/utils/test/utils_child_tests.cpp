/*
 * Copyright (C) 2026 Intel Corporation
 * SPDX-License-Identifier: MIT
 */

#include "utils/utils_child.hpp"
#include "utils/utils_gtest_helper.hpp"
#include "utils/utils_system.hpp"
#include "utils_child_helper.hpp"

#include <filesystem>
#include <sstream>
#include <string>
#include <vector>

#include <gtest/gtest-spi.h>
#include <gtest/gtest.h>

namespace lzt = level_zero_tests;
namespace mode = level_zero_tests::child_helper::mode;

namespace {

bool contains(const std::string &text, const std::string &part) {
  return text.find(part) != std::string::npos;
}

std::filesystem::path helper_path() {
  return lzt::find_helper_executable(
      "utils_child_test_helper",
      {lzt::current_executable_path().parent_path()});
}

int exit_status(const char *selected) {
  lzt::process child(helper_path(), {selected});
  return child.wait();
}

// Captures what expect_child_exit() reports instead of failing this test.
bool report(lzt::process &child, ::testing::TestPartResultArray &results) {
  ::testing::ScopedFakeTestPartResultReporter reporter(
      ::testing::ScopedFakeTestPartResultReporter::
          INTERCEPT_ONLY_CURRENT_THREAD,
      &results);
  return lzt::expect_child_exit(child);
}

bool report(const char *selected, ::testing::TestPartResultArray &results) {
  lzt::process child(helper_path(), {selected});
  return report(child, results);
}

std::vector<std::string> record_lines(const std::string &message) {
  std::vector<std::string> lines;
  std::istringstream input(message);
  for (std::string line; std::getline(input, line);) {
    if (line.rfind("  FAIL ", 0) == 0 || line.rfind("  SKIP ", 0) == 0) {
      lines.push_back(line);
    }
  }
  return lines;
}

} // namespace

LZT_TEST(RunChild, ExitStatusFollowsTheOutcome) {
  EXPECT_EQ(exit_status(mode::pass), 0);
  EXPECT_EQ(exit_status(mode::skip), lzt::child_skip_exit_code);
  EXPECT_EQ(exit_status(mode::check_fails), 1);
  EXPECT_EQ(exit_status(mode::fails_then_skips), 1);
  EXPECT_EQ(exit_status(mode::throws), 1);
  EXPECT_EQ(exit_status(mode::os_error), 1);
}

LZT_TEST(ExpectChildExit, ReportsNothingForAPass) {
  ::testing::TestPartResultArray results;
  const bool passed = report(mode::pass, results);
  EXPECT_TRUE(passed);
  EXPECT_EQ(results.size(), 0);
}

LZT_TEST(ExpectChildExit, ReportsASkipAtTheCallSite) {
  ::testing::TestPartResultArray results;
  const bool passed = report(mode::skip, results);
  EXPECT_FALSE(passed);
  ASSERT_EQ(results.size(), 1);
  EXPECT_TRUE(results.GetTestPartResult(0).skipped());
  EXPECT_STREQ(results.GetTestPartResult(0).file_name(), __FILE__);
  const std::string message = results.GetTestPartResult(0).message();
  EXPECT_TRUE(contains(message, "SKIP pid=")) << message;
  EXPECT_TRUE(
      contains(message, " test=ExpectChildExit.ReportsASkipAtTheCallSite "))
      << message;
  EXPECT_TRUE(contains(message, "utils_child_helper.cpp:")) << message;
  EXPECT_TRUE(contains(message, "msg=nothing to test")) << message;
}

LZT_TEST(ExpectChildExit, ReportsAFailureForAFailedCheck) {
  ::testing::TestPartResultArray results;
  const bool passed = report(mode::check_fails, results);
  EXPECT_FALSE(passed);
  ASSERT_EQ(results.size(), 1);
  EXPECT_TRUE(results.GetTestPartResult(0).nonfatally_failed());
  const std::string message = results.GetTestPartResult(0).message();
  EXPECT_TRUE(contains(message, "exited with status 1")) << message;
  EXPECT_TRUE(contains(message, "FAIL pid=")) << message;
  EXPECT_TRUE(contains(message, " tid=")) << message;
  EXPECT_TRUE(contains(message, "utils_child_helper.cpp:")) << message;
}

LZT_TEST(ExpectChildExit, ReportsTheCallAndResultOfAZeCheck) {
  ::testing::TestPartResultArray results;
  EXPECT_FALSE(report(mode::ze_check_fails, results));
  ASSERT_EQ(results.size(), 1);
  const std::string message = results.GetTestPartResult(0).message();
  EXPECT_TRUE(
      contains(message, "api=zeFailingCall result=ZE_RESULT_ERROR_DEVICE_LOST"))
      << message;
}

LZT_TEST(ExpectChildExit, ReportsTheCodeOfAnUnknownZeResult) {
  ::testing::TestPartResultArray results;
  EXPECT_FALSE(report(mode::ze_check_unknown_result, results));
  ASSERT_EQ(results.size(), 1);
  const std::string message = results.GetTestPartResult(0).message();
  EXPECT_TRUE(contains(message, "api=zeUnknownResultCall result=2147483632 "))
      << message;
}

LZT_TEST(ExpectChildExit, NamesAZeResultPrintedAsANumber) {
  ::testing::TestPartResultArray results;
  EXPECT_FALSE(report(mode::ze_check_numeric_result, results));
  ASSERT_EQ(results.size(), 1);
  const std::string message = results.GetTestPartResult(0).message();
  EXPECT_TRUE(contains(message,
                       "api=zeFailingCall result=ZE_RESULT_ERROR_DEVICE_LOST "))
      << message;
}

LZT_TEST(ExpectChildExit, KeepsOnlyUsableResultCodes) {
  ::testing::TestPartResultArray results;
  EXPECT_FALSE(report(mode::ze_check_unusable_results, results));
  ASSERT_EQ(results.size(), 1);
  const auto lines = record_lines(results.GetTestPartResult(0).message());
  ASSERT_EQ(lines.size(), 3);
  EXPECT_TRUE(contains(lines[0], " result=-1 ")) << lines[0];
  EXPECT_TRUE(contains(lines[1], " result=4294967295 ")) << lines[1];
  EXPECT_TRUE(contains(lines[2], " result=- ")) << lines[2];
}

LZT_TEST(ExpectChildExit, ReportsAnUncaughtException) {
  ::testing::TestPartResultArray results;
  EXPECT_FALSE(report(mode::throws, results));
  ASSERT_EQ(results.size(), 1);
  const std::string message = results.GetTestPartResult(0).message();
  EXPECT_TRUE(contains(message, "msg=Uncaught exception: helper threw"))
      << message;
}

LZT_TEST(ExpectChildExit, ReportsTheCallOfAnOsError) {
  ::testing::TestPartResultArray results;
  EXPECT_FALSE(report(mode::os_error, results));
  ASSERT_EQ(results.size(), 1);
  const std::string message = results.GetTestPartResult(0).message();
  EXPECT_TRUE(contains(message, "api=lzt::shared_memory::open")) << message;
  EXPECT_TRUE(contains(message, "result=system:")) << message;
  EXPECT_TRUE(contains(message, "utils_child_helper.cpp:")) << message;
}

LZT_TEST(ExpectChildExit, KeepsConcurrentHelpersRecordsIntact) {
  const std::string payload =
      std::string(lzt::child_helper::failure_message_size, 'x') + " end";
  std::vector<lzt::process> children;
  for (int i = 0; i < 8; ++i) {
    children.emplace_back(helper_path(),
                          std::vector<std::string>{mode::many_failures});
  }
  for (auto &child : children) {
    ::testing::TestPartResultArray results;
    EXPECT_FALSE(report(child, results));
    ASSERT_EQ(results.size(), 1);
    const auto lines = record_lines(results.GetTestPartResult(0).message());
    ASSERT_EQ(lines.size(), lzt::child_helper::failure_count + 1);
    for (size_t i = 0; i + 1 < lines.size(); ++i) {
      EXPECT_TRUE(contains(lines[i], "msg=" + payload))
          << lines[i].substr(0, 200);
    }
    EXPECT_TRUE(contains(lines.back(), "msg=Uncaught exception: done"))
        << lines.back().substr(0, 200);
  }
}

class LongTestName : public ::testing::TestWithParam<int> {};

LZT_TEST_P(LongTestName, ReportsRecords) {
  ::testing::TestPartResultArray results;
  EXPECT_FALSE(report(mode::skip, results));
  ASSERT_EQ(results.size(), 1);
  const std::string message = results.GetTestPartResult(0).message();
  EXPECT_TRUE(contains(message, "msg=nothing to test")) << message;
  EXPECT_TRUE(contains(message, std::string(300, 'n'))) << message;
}

INSTANTIATE_TEST_SUITE_P(Child, LongTestName, ::testing::Values(0),
                         [](const auto &) { return std::string(300, 'n'); });

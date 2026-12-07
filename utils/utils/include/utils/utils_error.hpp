/*
 * Copyright (C) 2026 Intel Corporation
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <stdexcept>
#include <string>
#include <system_error>

namespace level_zero_tests {

// Stand-in for std::source_location, which needs C++20.
struct source_location {
  const char *file = "unknown";
  int line = 0;

#if defined(__GNUC__) || defined(__clang__) ||                                 \
    (defined(_MSC_VER) && _MSC_VER >= 1926)
  static constexpr source_location
  current(const char *file = __builtin_FILE(),
          int line = __builtin_LINE()) noexcept {
    return {file, line};
  }
#else
  static constexpr source_location current() noexcept { return {}; }
#endif
};

std::string to_string(const source_location &where);

// An OS error already attributed to the test line that made the call.
class located_error : public std::system_error {
public:
  // Unlike std::system_error, what() does not append the code's message.
  located_error(std::error_code code, const std::string &message,
                source_location where)
      : std::system_error(code), message_(message), where_(where) {}

  const char *what() const noexcept override { return message_.what(); }
  source_location where() const noexcept { return where_; }

private:
  // Copies without throwing, as an exception must.
  std::runtime_error message_;
  source_location where_;
};

// Set by the parent for every process launched inside a test. A helper appends
// one line per failure or skip, unknown fields as "-":
//   FAIL pid=<pid> tid=<OS thread id> test=<suite.name> at=<file:line>
//        api=<call> result=<code> msg=<text>
inline constexpr const char *failure_file_variable = "LZT_FAILURE_FILE";
inline constexpr const char *failure_test_variable = "LZT_FAILURE_TEST";

struct failure_record {
  // "FAIL" or "SKIP".
  const char *kind = "FAIL";
  std::string api = "-";
  std::string result = "-";
  std::string message;
  source_location where;
};

// No-op outside a helper process launched from a test.
void record_failure(const failure_record &record);

// Single exit for OS errors of the process and interprocess utilities.
// `api` is the utility the test called.
[[noreturn]] void raise_error(const char *api, std::error_code code,
                              const std::string &what, source_location where);

namespace detail {

// Empty when unset.
std::string environment_utf8(const char *name);

// An error a nested utility already attributed keeps its location.
template <typename Body>
decltype(auto) located(const char *api, source_location where, Body &&body) {
  try {
    return body();
  } catch (const located_error &) {
    throw;
  } catch (const std::system_error &error) {
    raise_error(api, error.code(), error.what(), where);
  }
}

} // namespace detail

} // namespace level_zero_tests

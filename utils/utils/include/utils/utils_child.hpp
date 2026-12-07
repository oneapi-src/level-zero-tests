/*
 * Copyright (C) 2026 Intel Corporation
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <functional>
#include <stdexcept>
#include <string>

#include "utils/utils_error.hpp"
#include "utils/utils_process.hpp"

namespace level_zero_tests {

// Exit status of a helper that found nothing to test; any other nonzero status
// is a failure.
inline constexpr int child_skip_exit_code = 77;

class child_skipped : public std::runtime_error {
public:
  child_skipped(const std::string &reason, source_location where)
      : std::runtime_error(reason), where_(where) {}

  source_location where() const noexcept { return where_; }

private:
  source_location where_;
};

[[noreturn]] void
skip_child(const std::string &reason,
           source_location where = source_location::current());

// Returns the exit status for a helper's main(): 0, child_skip_exit_code, or 1
// for a failed check or exception, each of which also goes to the failure file.
int run_child(const std::function<void()> &body);

// Reports a nonzero exit as a skip or failure of the running test at `where`,
// with the helper's failure file lines. Waits for the child if it still runs
// and returns true only for exit 0.
bool expect_child_exit(process &child,
                       source_location where = source_location::current());
bool expect_child_exit(const process_output &result,
                       source_location where = source_location::current());

} // namespace level_zero_tests

/*
 * Copyright (C) 2026 Intel Corporation
 * SPDX-License-Identifier: MIT
 */

#pragma once

namespace level_zero_tests {
namespace child_helper {
namespace mode {
inline constexpr const char *pass = "pass";
inline constexpr const char *skip = "skip";
inline constexpr const char *check_fails = "check_fails";
inline constexpr const char *fails_then_skips = "fails_then_skips";
inline constexpr const char *throws = "throws";
inline constexpr const char *os_error = "os_error";
inline constexpr const char *ze_check_fails = "ze_check_fails";
inline constexpr const char *ze_check_unknown_result =
    "ze_check_unknown_result";
inline constexpr const char *ze_check_numeric_result =
    "ze_check_numeric_result";
inline constexpr const char *ze_check_unusable_results =
    "ze_check_unusable_results";
inline constexpr const char *many_failures = "many_failures";
} // namespace mode

inline constexpr const char *missing_shared_memory = "lzt_child_helper_missing";

// Longer than a stdio buffer, so a buffered append would split the line.
inline constexpr int failure_message_size = 6000;
inline constexpr int failure_count = 20;
} // namespace child_helper
} // namespace level_zero_tests

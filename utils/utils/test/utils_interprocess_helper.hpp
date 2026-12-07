/*
 * Copyright (C) 2026 Intel Corporation
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <cstdint>

namespace level_zero_tests {
namespace interprocess_helper {

namespace mode {
inline constexpr const char *shared_memory = "shared_memory";
inline constexpr const char *semaphore = "semaphore";
} // namespace mode

enum class exit_code : int {
  success = 0,
  bad_arguments = 2,
  open_failed = 3,
  unexpected_contents = 4,
  unknown_mode = 5,
};

constexpr int to_int(exit_code code) { return static_cast<int>(code); }

struct shared_block {
  std::uint64_t parent_value;
  std::uint64_t child_value;
};

inline constexpr std::uint64_t parent_value = 0x1122334455667788ULL;
inline constexpr std::uint64_t child_value = 0x8877665544332211ULL;

} // namespace interprocess_helper
} // namespace level_zero_tests

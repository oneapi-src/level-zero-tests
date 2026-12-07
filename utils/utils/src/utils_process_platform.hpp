/*
 * Copyright (C) 2026 Intel Corporation
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "utils/utils_process.hpp"

#include <chrono>
#include <string>
#include <system_error>
#include <vector>

namespace level_zero_tests::detail {

struct output_stream {
  readable_pipe *source;
  std::string *sink;
};

// Adds the failure file variables when launched inside a test or a helper.
process_options launch_options(const process_options &options);

// Throws std::invalid_argument.
void validate(const process_options &options);

void close_native(native_handle_t handle);

std::chrono::milliseconds
remaining_until(std::chrono::steady_clock::time_point deadline);

bool drain_until(std::vector<output_stream> &streams,
                 std::chrono::steady_clock::time_point deadline);

bool wait_until(process &child, std::chrono::steady_clock::time_point deadline);

void kill(process &child, std::error_code &ec);

} // namespace level_zero_tests::detail

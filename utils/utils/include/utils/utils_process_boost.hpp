/*
 * Copyright (C) 2026 Intel Corporation
 * SPDX-License-Identifier: MIT
 */

#pragma once

// Boost.Process overloads kept until every caller uses lzt::process.

#include <boost/process/v2/process.hpp>
#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

namespace level_zero_tests {

void request_process_termination(boost::process::v2::process &process,
                                 boost::system::error_code &ec);
void request_process_termination(boost::process::v2::process &process);

void terminate_process(boost::process::v2::process &process,
                       boost::system::error_code &ec);
void terminate_process(boost::process::v2::process &process);

process_output run_process_with_timeout(
    const std::filesystem::path &executable,
    const std::vector<std::string> &arguments,
    const std::vector<std::string> &environment,
    std::chrono::steady_clock::duration timeout = default_process_timeout,
    process_stderr stderr_mode = process_stderr::inherit);

} // namespace level_zero_tests

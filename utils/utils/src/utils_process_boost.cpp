/*
 * Copyright (C) 2026 Intel Corporation
 * SPDX-License-Identifier: MIT
 */

#include "utils/utils_process.hpp"

#ifdef _WIN32
#include <boost/winapi/get_last_error.hpp>
#include <boost/winapi/process.hpp>
#else
#include <cerrno>
#include <signal.h>
#endif

namespace level_zero_tests {

void request_process_termination(boost::process::v2::process &process,
                                 boost::system::error_code &ec) {
  ec.clear();
  if (!process.is_open() || !process.running(ec) || ec) {
    return;
  }

#ifdef _WIN32
  if (!boost::winapi::TerminateProcess(process.native_handle(), 1)) {
    ec.assign(static_cast<int>(boost::winapi::GetLastError()),
              boost::system::system_category());
  }
#else
  if (::kill(process.id(), SIGKILL) == -1) {
    ec.assign(errno, boost::system::system_category());
  }
#endif
  if (ec) {
    boost::system::error_code status_error;
    if (!process.running(status_error) && !status_error) {
      ec.clear();
    }
  }
}

void request_process_termination(boost::process::v2::process &process) {
  boost::system::error_code ec;
  request_process_termination(process, ec);
  if (ec) {
    throw boost::system::system_error(ec, "Requesting helper termination");
  }
}

void terminate_process(boost::process::v2::process &process,
                       boost::system::error_code &ec) {
  request_process_termination(process, ec);
  if (!ec && process.is_open()) {
    process.wait(ec);
  }
}

void terminate_process(boost::process::v2::process &process) {
  boost::system::error_code ec;
  terminate_process(process, ec);
  if (ec) {
    throw boost::system::system_error(ec, "Terminating helper");
  }
}

process_output
run_process_with_timeout(const std::filesystem::path &executable,
                         const std::vector<std::string> &arguments,
                         const std::vector<std::string> &environment,
                         std::chrono::steady_clock::duration timeout,
                         process_stderr stderr_mode) {
  return run_process_with_timeout(executable, arguments,
                                  {environment, timeout, stderr_mode});
}

} // namespace level_zero_tests

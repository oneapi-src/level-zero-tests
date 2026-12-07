/*
 * Copyright (C) 2026 Intel Corporation
 * SPDX-License-Identifier: MIT
 */

#include "utils/utils_process.hpp"
#include "utils_process_platform.hpp"

#include <stdexcept>
#include <utility>

namespace level_zero_tests {

namespace detail {

std::chrono::milliseconds
remaining_until(std::chrono::steady_clock::time_point deadline) {
  const auto remaining = deadline - std::chrono::steady_clock::now();
  if (remaining <= std::chrono::steady_clock::duration::zero()) {
    return std::chrono::milliseconds::zero();
  }
  return std::chrono::ceil<std::chrono::milliseconds>(remaining);
}

void validate(const process_options &options) {
  if (options.stdout_pipe != nullptr &&
      options.stdout_pipe == options.stderr_pipe) {
    throw std::invalid_argument("A pipe can be attached to only one stream");
  }
}

} // namespace detail

namespace {

std::chrono::steady_clock::time_point
deadline_after(std::chrono::steady_clock::duration timeout) {
  using clock = std::chrono::steady_clock;
  const auto now = clock::now();
  if (timeout <= clock::duration::zero()) {
    return now;
  }
  if (timeout >= clock::time_point::max() - now) {
    return clock::time_point::max();
  }
  return now + timeout;
}

} // namespace

namespace detail {

pipe_end::pipe_end(pipe_end &&other) noexcept
    : handle_(std::exchange(other.handle_, invalid_native_handle)) {}

pipe_end &pipe_end::operator=(pipe_end &&other) noexcept {
  if (this != &other) {
    close();
    handle_ = std::exchange(other.handle_, invalid_native_handle);
  }
  return *this;
}

pipe_end::~pipe_end() { close(); }

void pipe_end::close() {
  if (handle_ != invalid_native_handle) {
    close_native(std::exchange(handle_, invalid_native_handle));
  }
}

} // namespace detail

std::string readable_pipe::read_all(source_location where) {
  constexpr auto api = "lzt::readable_pipe::read_all";
  if (native_handle() == invalid_native_handle) {
    raise_error(api, std::make_error_code(std::errc::bad_file_descriptor),
                "Reading from unconnected pipe", where);
  }
  return detail::located(api, where, [&] {
    std::string data;
    std::vector<detail::output_stream> streams{{this, &data}};
    if (!detail::drain_until(streams,
                             std::chrono::steady_clock::time_point::max())) {
      raise_error(api, std::make_error_code(std::errc::timed_out),
                  "Reading from pipe", where);
    }
    return data;
  });
}

bool process::running(source_location where) {
  std::error_code ec;
  const bool result = running(ec);
  if (ec) {
    raise_error("lzt::process::running", ec,
                "Checking helper status: " + ec.message(), where);
  }
  return result;
}

int process::wait(source_location where) {
  std::error_code ec;
  wait(ec);
  if (!ec && !exit_code_) {
    ec = std::make_error_code(std::errc::no_child_process);
  }
  if (ec) {
    raise_error("lzt::process::wait", ec,
                "Waiting for helper exit: " + ec.message(), where);
  }
  return *exit_code_;
}

void kill_process(process &process, std::error_code &ec) {
  ec.clear();
  if (!process.is_open() || !process.running(ec) || ec) {
    return;
  }
  detail::kill(process, ec);
  if (ec) {
    std::error_code status_error;
    if (!process.running(status_error) && !status_error) {
      ec.clear();
    }
  }
}

void kill_process(process &process, source_location where) {
  std::error_code ec;
  kill_process(process, ec);
  if (ec) {
    raise_error("lzt::kill_process", ec, "Killing helper: " + ec.message(),
                where);
  }
}

void terminate_process(process &process, std::error_code &ec) {
  kill_process(process, ec);
  if (!ec && process.is_open()) {
    process.wait(ec);
  }
}

void terminate_process(process &process, source_location where) {
  std::error_code ec;
  terminate_process(process, ec);
  if (ec) {
    raise_error("lzt::terminate_process", ec,
                "Terminating helper: " + ec.message(), where);
  }
}

process_output
run_process_with_timeout(const std::filesystem::path &executable,
                         const std::vector<std::string> &arguments,
                         const run_options &config, source_location where) {
  const auto deadline = deadline_after(config.timeout);
  const bool capture_stderr = config.stderr_mode == process_stderr::capture;

  writable_pipe stdin_pipe;
  readable_pipe stdout_pipe, stderr_pipe;
  process_options options;
  options.environment = config.environment;
  options.stdin_pipe = &stdin_pipe;
  options.stdout_pipe = &stdout_pipe;
  if (capture_stderr) {
    options.stderr_pipe = &stderr_pipe;
  }
  process child(executable, arguments, options, where);
  stdin_pipe.close();

  process_output result;
  result.id = child.id();
  std::vector<detail::output_stream> streams{{&stdout_pipe, &result.output}};
  if (capture_stderr) {
    streams.push_back({&stderr_pipe, &result.stderr_output});
  }

  result.timed_out =
      detail::located("lzt::run_process_with_timeout", where, [&] {
        return !detail::drain_until(streams, deadline) ||
               !detail::wait_until(child, deadline);
      });
  if (result.timed_out) {
    terminate_process(child, where);
  }
  result.exit_code = child.exit_code().value();
  return result;
}

} // namespace level_zero_tests

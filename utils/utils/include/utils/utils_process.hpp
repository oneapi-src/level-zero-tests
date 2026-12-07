/*
 * Copyright (C) 2026 Intel Corporation
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "utils/utils_error.hpp"

#ifndef _WIN32
#include <sys/types.h>
#endif

namespace level_zero_tests {

inline constexpr auto default_process_timeout = std::chrono::seconds(120);

#ifdef _WIN32
using native_handle_t = void *;
using process_id_t = unsigned long;
inline constexpr native_handle_t invalid_native_handle = nullptr;
#else
using native_handle_t = int;
using process_id_t = pid_t;
inline constexpr native_handle_t invalid_native_handle = -1;
#endif

class process;

namespace detail {

class pipe_end {
public:
  pipe_end(const pipe_end &) = delete;
  pipe_end &operator=(const pipe_end &) = delete;

  native_handle_t native_handle() const { return handle_; }
  void close();

protected:
  pipe_end() = default;
  pipe_end(pipe_end &&other) noexcept;
  pipe_end &operator=(pipe_end &&other) noexcept;
  ~pipe_end();

private:
  friend class level_zero_tests::process;

  native_handle_t handle_ = invalid_native_handle;
};

} // namespace detail

class readable_pipe : public detail::pipe_end {
public:
  std::string read_all(source_location where = source_location::current());
};

class writable_pipe : public detail::pipe_end {
public:
  void write(std::string_view data,
             source_location where = source_location::current());
};

struct process_options {
  // Replaces the inherited environment when set.
  std::optional<std::vector<std::string>> environment;
  writable_pipe *stdin_pipe = nullptr;
  // Must differ from stderr_pipe.
  readable_pipe *stdout_pipe = nullptr;
  readable_pipe *stderr_pipe = nullptr;
#ifdef _WIN32
  unsigned long creation_flags = 0;
#endif
};

class process {
public:
  process() = default;
  process(const std::filesystem::path &executable,
          const std::vector<std::string> &arguments,
          const process_options &options = {},
          source_location where = source_location::current());
#ifdef _WIN32
  process(process_id_t id, native_handle_t handle);
#endif
  process(process &&other) noexcept;
  process &operator=(process &&other) noexcept;
  process(const process &) = delete;
  process &operator=(const process &) = delete;
  ~process();

  bool is_open() const;
  process_id_t id() const { return id_; }
#ifdef _WIN32
  native_handle_t native_handle() const { return handle_; }
#endif

  bool running(source_location where = source_location::current());
  bool running(std::error_code &ec);
  int wait(source_location where = source_location::current());
  void wait(std::error_code &ec);
  std::optional<int> exit_code() const { return exit_code_; }
  void detach();

private:
  void release();

  process_id_t id_ = 0;
#ifdef _WIN32
  native_handle_t handle_ = nullptr;
#endif
  std::optional<int> exit_code_;
};

void kill_process(process &process, std::error_code &ec);
void kill_process(process &process,
                  source_location where = source_location::current());

void terminate_process(process &process, std::error_code &ec);
void terminate_process(process &process,
                       source_location where = source_location::current());

struct process_output {
  process_id_t id = 0;
  std::string output;
  int exit_code = -1;
  bool timed_out = false;
  std::string stderr_output;
};

enum class process_stderr { inherit, capture };

struct run_options {
  // Inherits the parent environment when unset.
  std::optional<std::vector<std::string>> environment;
  std::chrono::steady_clock::duration timeout = default_process_timeout;
  process_stderr stderr_mode = process_stderr::inherit;
};

// Drain the selected streams and wait for exit under one deadline. On timeout,
// return partial output after terminating and reaping the child.
process_output
run_process_with_timeout(const std::filesystem::path &executable,
                         const std::vector<std::string> &arguments,
                         const run_options &config = {},
                         source_location where = source_location::current());

} // namespace level_zero_tests

#include "utils/utils_process_boost.hpp"

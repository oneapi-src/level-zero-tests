/*
 * Copyright (C) 2026 Intel Corporation
 * SPDX-License-Identifier: MIT
 */

#include "utils/utils_error.hpp"

#include <algorithm>
#include <cstdlib>

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace level_zero_tests {

namespace {

unsigned long long process_id() {
#ifdef _WIN32
  return ::GetCurrentProcessId();
#else
  return static_cast<unsigned long long>(::getpid());
#endif
}

unsigned long long thread_id() {
#ifdef _WIN32
  return ::GetCurrentThreadId();
#elif defined(SYS_gettid)
  return static_cast<unsigned long long>(::syscall(SYS_gettid));
#else
  return 0;
#endif
}

std::string one_line(std::string text) {
  std::replace(text.begin(), text.end(), '\n', ' ');
  std::replace(text.begin(), text.end(), '\r', ' ');
  return text;
}

// Each line goes out in one append write so lines of concurrent helpers
// neither interleave nor overwrite each other. The CRT's append mode cannot
// promise that on Windows: it seeks to the end and then writes.
void append_line(const std::string &path, const std::string &line) {
#ifdef _WIN32
  const int length =
      ::MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
  if (length <= 0) {
    return;
  }
  std::wstring wide_path(static_cast<size_t>(length), L'\0');
  ::MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, wide_path.data(), length);
  const HANDLE file =
      ::CreateFileW(wide_path.c_str(), FILE_APPEND_DATA,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    return;
  }
  DWORD written = 0;
  ::WriteFile(file, line.data(), static_cast<DWORD>(line.size()), &written,
              nullptr);
  ::CloseHandle(file);
#else
  const int file =
      ::open(path.c_str(), O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0644);
  if (file < 0) {
    return;
  }
  [[maybe_unused]] const auto written = ::write(file, line.data(), line.size());
  ::close(file);
#endif
}

} // namespace

// The process launcher passes the environment as UTF-8, while the CRT's
// narrow getenv() would return the ANSI code page on Windows.
std::string detail::environment_utf8(const char *name) {
#ifdef _WIN32
  const int name_length =
      ::MultiByteToWideChar(CP_UTF8, 0, name, -1, nullptr, 0);
  std::wstring wide_name(static_cast<size_t>(name_length), L'\0');
  ::MultiByteToWideChar(CP_UTF8, 0, name, -1, wide_name.data(), name_length);
  const DWORD size = ::GetEnvironmentVariableW(wide_name.c_str(), nullptr, 0);
  if (size == 0) {
    return "";
  }
  std::wstring value(size, L'\0');
  const DWORD length =
      ::GetEnvironmentVariableW(wide_name.c_str(), value.data(), size);
  if (length == 0 || length >= size) {
    return "";
  }
  const int utf8_size =
      ::WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(length),
                            nullptr, 0, nullptr, nullptr);
  std::string utf8(static_cast<size_t>(utf8_size), '\0');
  ::WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(length),
                        utf8.data(), utf8_size, nullptr, nullptr);
  return utf8;
#else
  const char *value = std::getenv(name);
  return value ? value : "";
#endif
}

std::string to_string(const source_location &where) {
  return std::string(where.file) + ":" + std::to_string(where.line);
}

void record_failure(const failure_record &record) {
  const std::string path = detail::environment_utf8(failure_file_variable);
  if (path.empty()) {
    return;
  }
  const std::string test = detail::environment_utf8(failure_test_variable);
  const std::string line =
      std::string(record.kind) + " pid=" + std::to_string(process_id()) +
      " tid=" + std::to_string(thread_id()) +
      " test=" + (test.empty() ? "-" : test) +
      " at=" + to_string(record.where) + " api=" + one_line(record.api) +
      " result=" + one_line(record.result) +
      " msg=" + one_line(record.message) + "\n";
  append_line(path, line);
}

void raise_error(const char *api, std::error_code code, const std::string &what,
                 source_location where) {
  const std::string message =
      std::string(api) + " at " + to_string(where) + ": " + what;
  failure_record record;
  record.api = api;
  record.result =
      std::string(code.category().name()) + ":" + std::to_string(code.value());
  record.message = what;
  record.where = where;
  record_failure(record);
  throw located_error(code, message, where);
}

} // namespace level_zero_tests

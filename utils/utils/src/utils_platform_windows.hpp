/*
 * Copyright (C) 2026 Intel Corporation
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <string>
#include <system_error>
#include <utility>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace level_zero_tests::detail {

inline std::error_code last_error() {
  return std::error_code(static_cast<int>(::GetLastError()),
                         std::system_category());
}

[[noreturn]] inline void throw_last_error(const std::string &what) {
  throw std::system_error(last_error(), what);
}

class unique_handle {
public:
  unique_handle() = default;
  explicit unique_handle(HANDLE handle) : handle_(handle) {}
  unique_handle(unique_handle &&other) noexcept
      : handle_(std::exchange(other.handle_, nullptr)) {}
  unique_handle &operator=(unique_handle &&other) noexcept {
    reset(std::exchange(other.handle_, nullptr));
    return *this;
  }
  ~unique_handle() { reset(); }

  HANDLE get() const { return handle_; }
  HANDLE release() { return std::exchange(handle_, nullptr); }
  void reset(HANDLE handle = nullptr) {
    if (handle_ && handle_ != INVALID_HANDLE_VALUE) {
      ::CloseHandle(handle_);
    }
    handle_ = handle;
  }

private:
  HANDLE handle_ = nullptr;
};

inline std::wstring to_wide(const std::string &text) {
  if (text.empty()) {
    return {};
  }
  const int size = ::MultiByteToWideChar(
      CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
  if (size <= 0) {
    throw_last_error("Converting to UTF-16");
  }
  std::wstring wide(static_cast<size_t>(size), L'\0');
  ::MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                        wide.data(), size);
  return wide;
}

} // namespace level_zero_tests::detail

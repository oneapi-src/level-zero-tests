/*
 *
 * Copyright (C) 2019-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "utils/utils_system.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>

#if defined(_WIN64) || defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <Sysinfoapi.h>
#else
#include <unistd.h>
extern char **environ;
#endif

namespace level_zero_tests {

#if defined(_WIN64) || defined(_WIN32)

uint64_t total_available_host_memory() {
  MEMORYSTATUSEX stat;
  stat.dwLength = sizeof(stat);
  GlobalMemoryStatusEx(&stat);

  return stat.ullAvailPhys;
}

namespace detail {
uint64_t get_page_size() {
  SYSTEM_INFO si;
  GetSystemInfo(&si);
  return si.dwPageSize;
}
} // namespace detail

uint32_t get_process_id() { return to_u32(GetCurrentProcessId()); }

#else

uint64_t total_available_host_memory() {
  const uint64_t page_count = to_u64(sysconf(_SC_AVPHYS_PAGES));
  const uint64_t page_size = to_u64(sysconf(_SC_PAGE_SIZE));
  return page_count * page_size;
}

uint32_t get_process_id() { return to_u32(getpid()); }

namespace detail {
uint64_t get_page_size() { return to_u64(sysconf(_SC_PAGE_SIZE)); }
} // namespace detail

#endif

std::optional<std::string> getenv(const std::string &name) {
#if defined(_WIN64) || defined(_WIN32)
  char *raw_value = nullptr;
  size_t length = 0;
  if (_dupenv_s(&raw_value, &length, name.c_str()) != 0 ||
      raw_value == nullptr) {
    return std::nullopt;
  }
  const std::unique_ptr<char, decltype(&std::free)> owned(raw_value,
                                                          &std::free);
  std::string value(raw_value);
#else
  const char *raw_value = std::getenv(name.c_str());
  if (raw_value == nullptr) {
    return std::nullopt;
  }
  std::string value(raw_value);
#endif
  if (value.empty()) {
    return std::nullopt;
  }
  return value;
}

void putenv(const std::string &name, const std::string &value) {
#if defined(_WIN64) || defined(_WIN32)
  const int error = _putenv_s(name.c_str(), value.c_str());
#else
  const int error = setenv(name.c_str(), value.c_str(), 1) == 0 ? 0 : errno;
#endif
  if (error != 0) {
    throw std::runtime_error("Failed to set environment variable " + name +
                             ": " + std::strerror(error));
  }
}

void clearenv(const std::string &name) {
#if defined(_WIN64) || defined(_WIN32)
  const int error = _putenv_s(name.c_str(), "");
#else
  const int error = unsetenv(name.c_str()) == 0 ? 0 : errno;
#endif
  if (error != 0) {
    throw std::runtime_error("Failed to clear environment variable " + name +
                             ": " + std::strerror(error));
  }
}

namespace {

std::string_view environment_key(std::string_view entry) {
  return entry.substr(0, entry.find('=', 1));
}

bool same_environment_key(std::string_view lhs, std::string_view rhs) {
#if defined(_WIN64) || defined(_WIN32)
  return lhs.size() == rhs.size() &&
         std::equal(lhs.begin(), lhs.end(), rhs.begin(), [](char a, char b) {
           return std::toupper(static_cast<unsigned char>(a)) ==
                  std::toupper(static_cast<unsigned char>(b));
         });
#else
  return lhs == rhs;
#endif
}

std::vector<std::string> current_environment() {
  std::vector<std::string> environment;
#if defined(_WIN64) || defined(_WIN32)
  const std::unique_ptr<wchar_t, decltype(&FreeEnvironmentStringsW)> block(
      GetEnvironmentStringsW(), &FreeEnvironmentStringsW);
  if (!block) {
    return environment;
  }
  for (const wchar_t *entry = block.get(); *entry;
       entry += std::wcslen(entry) + 1) {
    const int length = static_cast<int>(std::wcslen(entry));
    const int size = WideCharToMultiByte(CP_UTF8, 0, entry, length, nullptr, 0,
                                         nullptr, nullptr);
    std::string narrow(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, entry, length, narrow.data(), size, nullptr,
                        nullptr);
    environment.push_back(std::move(narrow));
  }
#else
  for (char **entry = environ; *entry; ++entry) {
    environment.emplace_back(*entry);
  }
#endif
  return environment;
}

bool is_executable(const std::filesystem::path &candidate) {
  std::error_code ec;
  if (!std::filesystem::is_regular_file(candidate, ec)) {
    return false;
  }
#if defined(_WIN64) || defined(_WIN32)
  return true;
#else
  return access(candidate.c_str(), X_OK) == 0;
#endif
}

} // namespace

std::vector<std::string>
child_environment(const std::map<std::string, std::string> &overrides) {
  std::vector<std::string> environment;
  for (auto &entry : current_environment()) {
    const auto key = environment_key(entry);
    const auto overridden = std::any_of(
        overrides.begin(), overrides.end(), [&key](const auto &override_entry) {
          return same_environment_key(key, override_entry.first);
        });
    if (!overridden) {
      environment.push_back(std::move(entry));
    }
  }
  for (const auto &override_entry : overrides) {
    environment.push_back(override_entry.first + "=" + override_entry.second);
  }
  return environment;
}

std::filesystem::path
find_helper_executable(const std::filesystem::path &name,
                       const std::vector<std::filesystem::path> &directories) {
  for (const auto &directory : directories) {
    auto candidate = directory / name;
#if defined(_WIN64) || defined(_WIN32)
    if (!candidate.has_extension()) {
      candidate += ".exe";
    }
#endif
    if (is_executable(candidate)) {
      return candidate;
    }
  }
  throw std::runtime_error("Could not find helper executable: " +
                           name.string());
}

std::filesystem::path current_executable_path() {
#if defined(_WIN64) || defined(_WIN32)
  std::wstring buffer(MAX_PATH, L'\0');
  while (true) {
    const DWORD length = GetModuleFileNameW(nullptr, buffer.data(),
                                            static_cast<DWORD>(buffer.size()));
    if (length == 0) {
      throw std::runtime_error("Could not determine executable path");
    }
    if (length < buffer.size()) {
      buffer.resize(length);
      return buffer;
    }
    buffer.resize(buffer.size() * 2);
  }
#else
  return std::filesystem::read_symlink("/proc/self/exe");
#endif
}

} // namespace level_zero_tests

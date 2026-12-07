/*
 * Copyright (C) 2026 Intel Corporation
 * SPDX-License-Identifier: MIT
 */

#include "utils/utils_interprocess.hpp"
#include "utils_platform_windows.hpp"

#include <climits>
#include <cstdint>
#include <mutex>
#include <unordered_map>

namespace level_zero_tests {

namespace {

using detail::last_error;
using detail::throw_last_error;
using detail::to_wide;
using detail::unique_handle;

unique_handle check_created(HANDLE handle, const char *action,
                            const std::string &name) {
  const auto error = last_error();
  unique_handle owned(handle);
  if (handle == nullptr || error.value() == ERROR_ALREADY_EXISTS) {
    throw std::system_error(error, action + (" " + name));
  }
  return owned;
}

unique_handle check_opened(HANDLE handle, const char *action,
                           const std::string &name) {
  if (handle == nullptr) {
    throw_last_error(action + (" " + name));
  }
  return unique_handle(handle);
}

class name_registry {
public:
  void retain(const std::string &name, HANDLE handle) {
    HANDLE duplicate = nullptr;
    if (!::DuplicateHandle(::GetCurrentProcess(), handle, ::GetCurrentProcess(),
                           &duplicate, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
      throw_last_error("Retaining " + name);
    }
    unique_handle owned(duplicate);
    std::lock_guard<std::mutex> lock(mutex_);
    handles_[name] = std::move(owned);
  }

  void drop(const std::string &name) {
    std::lock_guard<std::mutex> lock(mutex_);
    handles_.erase(name);
  }

private:
  std::mutex mutex_;
  std::unordered_map<std::string, unique_handle> handles_;
};

name_registry &shared_memory_registry() {
  static name_registry registry;
  return registry;
}

name_registry &semaphore_registry() {
  static name_registry registry;
  return registry;
}

void *map_shared(HANDLE mapping, std::size_t size, const std::string &name) {
  void *data = ::MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, size);
  if (data == nullptr) {
    throw_last_error("Mapping shared memory " + name);
  }
  return data;
}

} // namespace

shared_memory shared_memory::create(const std::string &name, std::size_t size,
                                    source_location where) {
  return detail::located("lzt::shared_memory::create", where, [&] {
    const auto size64 = static_cast<std::uint64_t>(size);
    auto mapping = check_created(
        ::CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
                             static_cast<DWORD>(size64 >> 32),
                             static_cast<DWORD>(size64), to_wide(name).c_str()),
        "Creating shared memory", name);
    shared_memory memory;
    memory.data_ = map_shared(mapping.get(), size, name);
    memory.mapping_ = mapping.release();
    memory.size_ = size;
    shared_memory_registry().retain(name, memory.mapping_);
    return memory;
  });
}

shared_memory shared_memory::open(const std::string &name, std::size_t size,
                                  source_location where) {
  return detail::located("lzt::shared_memory::open", where, [&] {
    auto mapping = check_opened(
        ::OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, to_wide(name).c_str()),
        "Opening shared memory", name);
    shared_memory memory;
    memory.data_ = map_shared(mapping.get(), size, name);
    memory.mapping_ = mapping.release();
    memory.size_ = size;
    return memory;
  });
}

void shared_memory::remove(const std::string &name) {
  shared_memory_registry().drop(name);
}

void shared_memory::release() {
  if (data_ != nullptr) {
    ::UnmapViewOfFile(data_);
    data_ = nullptr;
    size_ = 0;
  }
  if (mapping_ != nullptr) {
    ::CloseHandle(mapping_);
    mapping_ = nullptr;
  }
}

named_semaphore named_semaphore::create(const std::string &name,
                                        unsigned int initial_count,
                                        source_location where) {
  return detail::located("lzt::named_semaphore::create", where, [&] {
    auto semaphore = check_created(
        ::CreateSemaphoreW(nullptr, static_cast<LONG>(initial_count), LONG_MAX,
                           to_wide(name).c_str()),
        "Creating semaphore", name);
    semaphore_registry().retain(name, semaphore.get());
    return named_semaphore(semaphore.release());
  });
}

named_semaphore named_semaphore::open(const std::string &name,
                                      source_location where) {
  return detail::located("lzt::named_semaphore::open", where, [&] {
    return named_semaphore(
        check_opened(::OpenSemaphoreW(SEMAPHORE_MODIFY_STATE | SYNCHRONIZE,
                                      FALSE, to_wide(name).c_str()),
                     "Opening semaphore", name)
            .release());
  });
}

void named_semaphore::remove(const std::string &name) {
  semaphore_registry().drop(name);
}

void named_semaphore::release() {
  if (handle_ != nullptr) {
    ::CloseHandle(handle_);
    handle_ = nullptr;
  }
}

void named_semaphore::post(source_location where) {
  return detail::located("lzt::named_semaphore::post", where, [&] {
    if (!::ReleaseSemaphore(handle_, 1, nullptr)) {
      throw_last_error("Posting semaphore");
    }
  });
}

void named_semaphore::wait(source_location where) {
  return detail::located("lzt::named_semaphore::wait", where, [&] {
    if (::WaitForSingleObject(handle_, INFINITE) != WAIT_OBJECT_0) {
      throw_last_error("Waiting on semaphore");
    }
  });
}

} // namespace level_zero_tests

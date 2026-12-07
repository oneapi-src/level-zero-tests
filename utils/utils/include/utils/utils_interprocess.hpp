/*
 * Copyright (C) 2026 Intel Corporation
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <cstddef>
#include <string>
#include <utility>

#include "utils/utils_error.hpp"

namespace level_zero_tests {

class shared_memory {
public:
  static shared_memory
  create(const std::string &name, std::size_t size,
         source_location where = source_location::current());
  static shared_memory open(const std::string &name, std::size_t size,
                            source_location where = source_location::current());
  static void remove(const std::string &name);

  shared_memory() = default;
  shared_memory(shared_memory &&other) noexcept
      : data_(std::exchange(other.data_, nullptr)),
        size_(std::exchange(other.size_, 0)),
        mapping_(std::exchange(other.mapping_, nullptr)) {}
  shared_memory &operator=(shared_memory &&other) noexcept {
    if (this != &other) {
      release();
      data_ = std::exchange(other.data_, nullptr);
      size_ = std::exchange(other.size_, 0);
      mapping_ = std::exchange(other.mapping_, nullptr);
    }
    return *this;
  }
  shared_memory(const shared_memory &) = delete;
  shared_memory &operator=(const shared_memory &) = delete;
  ~shared_memory() { release(); }

  void *data() const { return data_; }
  std::size_t size() const { return size_; }

private:
  void release();

  void *data_ = nullptr;
  std::size_t size_ = 0;
  void *mapping_ = nullptr;
};

class named_semaphore {
public:
  static named_semaphore
  create(const std::string &name, unsigned int initial_count,
         source_location where = source_location::current());
  static named_semaphore
  open(const std::string &name,
       source_location where = source_location::current());
  static void remove(const std::string &name);

  named_semaphore() = default;
  named_semaphore(named_semaphore &&other) noexcept
      : handle_(std::exchange(other.handle_, nullptr)) {}
  named_semaphore &operator=(named_semaphore &&other) noexcept {
    if (this != &other) {
      release();
      handle_ = std::exchange(other.handle_, nullptr);
    }
    return *this;
  }
  named_semaphore(const named_semaphore &) = delete;
  named_semaphore &operator=(const named_semaphore &) = delete;
  ~named_semaphore() { release(); }

  void post(source_location where = source_location::current());
  void wait(source_location where = source_location::current());

private:
  explicit named_semaphore(void *handle) : handle_(handle) {}
  void release();

  void *handle_ = nullptr;
};

} // namespace level_zero_tests

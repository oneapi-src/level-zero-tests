/*
 * Copyright (C) 2026 Intel Corporation
 * SPDX-License-Identifier: MIT
 */

#include "utils/utils_interprocess.hpp"
#include "utils_platform_posix.hpp"

#include <fcntl.h>
#include <semaphore.h>
#include <sys/mman.h>
#include <unistd.h>

namespace level_zero_tests {

namespace {

constexpr mode_t object_permissions = 0644;

using detail::throw_last_error;
using detail::unique_fd;

std::string object_name(const std::string &name) { return "/" + name; }

void *map_shared(int fd, std::size_t size, const std::string &name) {
  void *data = ::mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (data == MAP_FAILED) {
    throw_last_error("Mapping shared memory " + name);
  }
  return data;
}

} // namespace

shared_memory shared_memory::create(const std::string &name, std::size_t size,
                                    source_location where) {
  return detail::located("lzt::shared_memory::create", where, [&] {
    const auto path = object_name(name);
    unique_fd fd(::shm_open(path.c_str(), O_CREAT | O_EXCL | O_RDWR,
                            object_permissions));
    if (fd.get() < 0) {
      throw_last_error("Creating shared memory " + name);
    }
    shared_memory memory;
    try {
      if (::ftruncate(fd.get(), static_cast<off_t>(size)) != 0) {
        throw_last_error("Resizing shared memory " + name);
      }
      memory.data_ = map_shared(fd.get(), size, name);
    } catch (...) {
      ::shm_unlink(path.c_str());
      throw;
    }
    memory.size_ = size;
    return memory;
  });
}

shared_memory shared_memory::open(const std::string &name, std::size_t size,
                                  source_location where) {
  return detail::located("lzt::shared_memory::open", where, [&] {
    unique_fd fd(::shm_open(object_name(name).c_str(), O_RDWR, 0));
    if (fd.get() < 0) {
      throw_last_error("Opening shared memory " + name);
    }
    shared_memory memory;
    memory.data_ = map_shared(fd.get(), size, name);
    memory.size_ = size;
    return memory;
  });
}

void shared_memory::remove(const std::string &name) {
  ::shm_unlink(object_name(name).c_str());
}

void shared_memory::release() {
  if (data_ != nullptr) {
    ::munmap(data_, size_);
    data_ = nullptr;
    size_ = 0;
  }
}

named_semaphore named_semaphore::create(const std::string &name,
                                        unsigned int initial_count,
                                        source_location where) {
  return detail::located("lzt::named_semaphore::create", where, [&] {
    sem_t *semaphore = ::sem_open(object_name(name).c_str(), O_CREAT | O_EXCL,
                                  object_permissions, initial_count);
    if (semaphore == SEM_FAILED) {
      throw_last_error("Creating semaphore " + name);
    }
    return named_semaphore(semaphore);
  });
}

named_semaphore named_semaphore::open(const std::string &name,
                                      source_location where) {
  return detail::located("lzt::named_semaphore::open", where, [&] {
    sem_t *semaphore = ::sem_open(object_name(name).c_str(), 0);
    if (semaphore == SEM_FAILED) {
      throw_last_error("Opening semaphore " + name);
    }
    return named_semaphore(semaphore);
  });
}

void named_semaphore::remove(const std::string &name) {
  ::sem_unlink(object_name(name).c_str());
}

void named_semaphore::release() {
  if (handle_ != nullptr) {
    ::sem_close(static_cast<sem_t *>(handle_));
    handle_ = nullptr;
  }
}

void named_semaphore::post(source_location where) {
  return detail::located("lzt::named_semaphore::post", where, [&] {
    if (::sem_post(static_cast<sem_t *>(handle_)) != 0) {
      throw_last_error("Posting semaphore");
    }
  });
}

void named_semaphore::wait(source_location where) {
  return detail::located("lzt::named_semaphore::wait", where, [&] {
    while (::sem_wait(static_cast<sem_t *>(handle_)) != 0) {
      if (errno != EINTR) {
        throw_last_error("Waiting on semaphore");
      }
    }
  });
}

} // namespace level_zero_tests

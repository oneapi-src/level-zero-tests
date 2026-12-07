/*
 * Copyright (C) 2026 Intel Corporation
 * SPDX-License-Identifier: MIT
 */

#include "utils/utils_process.hpp"
#include "utils_platform_posix.hpp"
#include "utils_process_platform.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <climits>
#include <ctime>
#include <cstdlib>
#include <thread>
#include <utility>

#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

namespace level_zero_tests {

namespace {

using detail::last_error;
using detail::throw_last_error;
using detail::unique_fd;

class sigpipe_blocker {
public:
  sigpipe_blocker() {
    ::sigemptyset(&sigpipe_);
    ::sigaddset(&sigpipe_, SIGPIPE);
    ::pthread_sigmask(SIG_BLOCK, &sigpipe_, &previous_);
    sigset_t pending;
    was_pending_ =
        ::sigpending(&pending) == 0 && ::sigismember(&pending, SIGPIPE) == 1;
  }
  ~sigpipe_blocker() { ::pthread_sigmask(SIG_SETMASK, &previous_, nullptr); }
  sigpipe_blocker(const sigpipe_blocker &) = delete;
  sigpipe_blocker &operator=(const sigpipe_blocker &) = delete;

  void discard_raised_signal() const {
    if (was_pending_) {
      return;
    }
    const int saved_errno = errno;
    const timespec no_wait{};
    while (::sigtimedwait(&sigpipe_, nullptr, &no_wait) == -1 &&
           errno == EINTR) {
    }
    errno = saved_errno;
  }

private:
  sigset_t sigpipe_{};
  sigset_t previous_{};
  bool was_pending_ = false;
};

unique_fd move_above_stdio(unique_fd fd) {
  if (fd.get() > STDERR_FILENO) {
    return fd;
  }
  const int moved = ::fcntl(fd.get(), F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
  if (moved == -1) {
    throw_last_error("Creating pipe");
  }
  return unique_fd(moved);
}

std::array<unique_fd, 2> make_pipe() {
  int fds[2];
  if (::pipe2(fds, O_CLOEXEC) == -1) {
    throw_last_error("Creating pipe");
  }
  unique_fd read_end(fds[0]);
  unique_fd write_end(fds[1]);
  return {move_above_stdio(std::move(read_end)),
          move_above_stdio(std::move(write_end))};
}

int evaluate_exit_status(int status) {
  if (WIFEXITED(status)) {
    return WEXITSTATUS(status);
  }
  if (WIFSIGNALED(status)) {
    return WTERMSIG(status);
  }
  return status;
}

std::vector<int> open_fds() {
  std::vector<int> fds;
  DIR *dir = ::opendir("/proc/self/fd");
  if (!dir) {
    return fds;
  }
  const int dir_fd = ::dirfd(dir);
  while (const dirent *entry = ::readdir(dir)) {
    char *end = nullptr;
    const long fd = std::strtol(entry->d_name, &end, 10);
    if (end != entry->d_name && *end == '\0' && fd >= 3 && fd <= INT_MAX &&
        fd != dir_fd) {
      fds.push_back(static_cast<int>(fd));
    }
  }
  ::closedir(dir);
  return fds;
}

bool close_range([[maybe_unused]] int first, [[maybe_unused]] int last) {
#ifdef SYS_close_range
  return first > last ||
         ::syscall(SYS_close_range, static_cast<unsigned int>(first),
                   static_cast<unsigned int>(last), 0) == 0;
#else
  return false;
#endif
}

void close_inherited_fds(int keep_fd, const std::vector<int> &fallback_fds) {
  if (close_range(3, keep_fd - 1) && close_range(keep_fd + 1, INT_MAX)) {
    return;
  }
  for (const int fd : fallback_fds) {
    if (fd != keep_fd) {
      ::close(fd);
    }
  }
}

[[noreturn]] void exec_child(const std::array<int, 3> &child_fds, int error_fd,
                             const std::vector<int> &fallback_fds,
                             const char *path, char *const argv[],
                             char *const envp[]) {
  int error = 0;
  for (int target = 0; target < 3 && error == 0; ++target) {
    const int fd = child_fds[static_cast<size_t>(target)];
    if (fd < 0) {
      continue;
    }
    if (::dup2(fd, target) == -1) {
      error = errno;
    }
  }
  if (error == 0) {
    close_inherited_fds(error_fd, fallback_fds);
    ::execve(path, argv, envp);
    error = errno;
  }
  while (::write(error_fd, &error, sizeof(error)) == -1 && errno == EINTR) {
  }
  ::_exit(127);
}

int remaining_ms(std::chrono::steady_clock::time_point deadline) {
  if (deadline == std::chrono::steady_clock::time_point::max()) {
    return -1;
  }
  return static_cast<int>(std::min<std::chrono::milliseconds::rep>(
      detail::remaining_until(deadline).count(), INT_MAX));
}

} // namespace

void writable_pipe::write(std::string_view data, source_location where) {
  return detail::located("lzt::writable_pipe::write", where, [&] {
    const sigpipe_blocker blocker;
    while (!data.empty()) {
      const ssize_t count = ::write(native_handle(), data.data(), data.size());
      if (count >= 0) {
        data.remove_prefix(static_cast<size_t>(count));
      } else if (errno == EPIPE) {
        blocker.discard_raised_signal();
        throw_last_error("Writing to pipe");
      } else if (errno != EINTR) {
        throw_last_error("Writing to pipe");
      }
    }
  });
}

process::process(const std::filesystem::path &executable,
                 const std::vector<std::string> &arguments,
                 const process_options &given_options, source_location where) {
  detail::located("lzt::process", where, [&] {
    detail::validate(given_options);
    const process_options options = detail::launch_options(given_options);
    const std::array<detail::pipe_end *, 3> parent_ends{
        options.stdin_pipe, options.stdout_pipe, options.stderr_pipe};
    std::array<unique_fd, 3> child_ends;
    std::array<unique_fd, 3> parent_fds;
    for (size_t target = 0; target < parent_ends.size(); ++target) {
      if (!parent_ends[target]) {
        continue;
      }
      auto ends = make_pipe();
      const bool child_reads = target == STDIN_FILENO;
      child_ends[target] = std::move(ends[child_reads ? 0 : 1]);
      parent_fds[target] = std::move(ends[child_reads ? 1 : 0]);
    }

    std::vector<char *> argv{const_cast<char *>(executable.c_str())};
    for (const auto &argument : arguments) {
      argv.push_back(const_cast<char *>(argument.c_str()));
    }
    argv.push_back(nullptr);

    std::vector<char *> envp;
    if (options.environment) {
      for (const auto &entry : *options.environment) {
        envp.push_back(const_cast<char *>(entry.c_str()));
      }
      envp.push_back(nullptr);
    }

    auto error_pipe = make_pipe();
    const std::array<int, 3> child_fds{child_ends[0].get(), child_ends[1].get(),
                                       child_ends[2].get()};
    const std::vector<int> fallback_fds = open_fds();

    const pid_t pid = ::fork();
    if (pid == -1) {
      throw_last_error("Launching " + executable.string());
    }
    if (pid == 0) {
      exec_child(child_fds, error_pipe[1].get(), fallback_fds,
                 executable.c_str(), argv.data(),
                 options.environment ? envp.data() : environ);
    }

    error_pipe[1].reset();
    for (auto &child_end : child_ends) {
      child_end.reset();
    }

    int child_error = 0;
    ssize_t count;
    do {
      count = ::read(error_pipe[0].get(), &child_error, sizeof(child_error));
    } while (count == -1 && errno == EINTR);
    if (count > 0) {
      int status;
      while (::waitpid(pid, &status, 0) == -1 && errno == EINTR) {
      }
      throw std::system_error(child_error, std::system_category(),
                              "Launching " + executable.string());
    }

    id_ = pid;
    for (size_t target = 0; target < parent_ends.size(); ++target) {
      if (parent_ends[target]) {
        parent_ends[target]->close();
        parent_ends[target]->handle_ = parent_fds[target].release();
      }
    }
  });
}

process::process(process &&other) noexcept
    : id_(std::exchange(other.id_, 0)),
      exit_code_(std::exchange(other.exit_code_, std::nullopt)) {}

process &process::operator=(process &&other) noexcept {
  if (this != &other) {
    release();
    id_ = std::exchange(other.id_, 0);
    exit_code_ = std::exchange(other.exit_code_, std::nullopt);
  }
  return *this;
}

process::~process() { release(); }

void process::release() {
  if (id_ > 0 && !exit_code_) {
    int status;
    if (::waitpid(id_, &status, WNOHANG) == 0 && ::kill(id_, SIGKILL) == 0) {
      while (::waitpid(id_, &status, 0) == -1 && errno == EINTR) {
      }
    }
  }
  id_ = 0;
  exit_code_.reset();
}

bool process::is_open() const { return id_ > 0; }

bool process::running(std::error_code &ec) {
  ec.clear();
  if (exit_code_ || id_ <= 0) {
    return false;
  }
  int status;
  pid_t result;
  do {
    result = ::waitpid(id_, &status, WNOHANG);
  } while (result == -1 && errno == EINTR);
  if (result == 0) {
    return true;
  }
  if (result == -1) {
    ec = last_error();
    return false;
  }
  exit_code_ = evaluate_exit_status(status);
  return false;
}

void process::wait(std::error_code &ec) {
  ec.clear();
  if (exit_code_ || id_ <= 0) {
    return;
  }
  int status;
  while (::waitpid(id_, &status, 0) == -1) {
    if (errno != EINTR) {
      ec = last_error();
      return;
    }
  }
  exit_code_ = evaluate_exit_status(status);
}

void process::detach() {
  id_ = 0;
  exit_code_.reset();
}

namespace detail {

void close_native(native_handle_t handle) { ::close(handle); }

bool drain_until(std::vector<output_stream> &streams,
                 std::chrono::steady_clock::time_point deadline) {
  while (!streams.empty()) {
    std::vector<pollfd> fds;
    for (const auto &stream : streams) {
      fds.push_back({stream.source->native_handle(), POLLIN, 0});
    }
    const int ready = ::poll(fds.data(), static_cast<nfds_t>(fds.size()),
                             remaining_ms(deadline));
    if (ready == -1) {
      if (errno == EINTR) {
        continue;
      }
      throw_last_error("Reading helper output");
    }
    if (ready == 0) {
      return false;
    }
    for (size_t i = fds.size(); i-- > 0;) {
      if (fds[i].revents == 0) {
        continue;
      }
      char buffer[4096];
      const ssize_t count = ::read(fds[i].fd, buffer, sizeof(buffer));
      if (count > 0) {
        streams[i].sink->append(buffer, static_cast<size_t>(count));
      } else if (count == 0) {
        streams[i].source->close();
        streams.erase(streams.begin() + static_cast<std::ptrdiff_t>(i));
      } else if (errno != EINTR && errno != EAGAIN) {
        throw_last_error("Reading helper output");
      }
    }
    if (!streams.empty() && std::chrono::steady_clock::now() >= deadline) {
      return false;
    }
  }
  return true;
}

// The public running() and wait() would attribute an error to this file
// instead of the test's call site.
bool still_running(process &child) {
  std::error_code ec;
  const bool running = child.running(ec);
  if (ec) {
    throw std::system_error(ec, "Checking helper status");
  }
  return running;
}

void reap(process &child) {
  std::error_code ec;
  child.wait(ec);
  if (ec) {
    throw std::system_error(ec, "Waiting for helper exit");
  }
}

bool wait_until(process &child,
                std::chrono::steady_clock::time_point deadline) {
  using namespace std::chrono_literals;
  if (!still_running(child)) {
    return true;
  }
#ifdef SYS_pidfd_open
  const unique_fd pidfd(
      static_cast<int>(::syscall(SYS_pidfd_open, child.id(), 0)));
  if (pidfd.get() >= 0) {
    pollfd fd{pidfd.get(), POLLIN, 0};
    int ready;
    do {
      ready = ::poll(&fd, 1, remaining_ms(deadline));
    } while (ready == -1 && errno == EINTR);
    if (ready == -1) {
      throw_last_error("Waiting for helper exit");
    }
    if (ready == 0) {
      return false;
    }
    reap(child);
    return true;
  }
#endif
  while (still_running(child)) {
    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline) {
      return false;
    }
    std::this_thread::sleep_for(
        std::min<std::chrono::steady_clock::duration>(10ms, deadline - now));
  }
  return true;
}

void kill(process &child, std::error_code &ec) {
  ec.clear();
  if (::kill(child.id(), SIGKILL) == -1) {
    ec = last_error();
  }
}

} // namespace detail

} // namespace level_zero_tests

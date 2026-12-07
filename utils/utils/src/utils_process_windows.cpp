/*
 * Copyright (C) 2026 Intel Corporation
 * SPDX-License-Identifier: MIT
 */

#include "utils/utils_process.hpp"
#include "utils_platform_windows.hpp"
#include "utils_process_platform.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <limits>
#include <memory>
#include <random>
#include <utility>

namespace level_zero_tests {

namespace {

using detail::last_error;
using detail::throw_last_error;
using detail::to_wide;
using detail::unique_handle;

void append_quoted(std::wstring &command_line, const std::wstring &argument) {
  if (!argument.empty() &&
      argument.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
    command_line += argument;
    return;
  }
  command_line += L'"';
  size_t backslashes = 0;
  for (const wchar_t c : argument) {
    if (c == L'\\') {
      ++backslashes;
      continue;
    }
    if (c == L'"') {
      command_line.append(backslashes * 2 + 1, L'\\');
    } else {
      command_line.append(backslashes, L'\\');
    }
    backslashes = 0;
    command_line += c;
  }
  command_line.append(backslashes * 2, L'\\');
  command_line += L'"';
}

std::wstring make_command_line(const std::filesystem::path &executable,
                               const std::vector<std::string> &arguments) {
  std::wstring command_line = L"\"" + executable.native() + L"\"";
  for (const auto &argument : arguments) {
    command_line += L' ';
    append_quoted(command_line, to_wide(argument));
  }
  return command_line;
}

std::wstring
make_environment_block(const std::vector<std::string> &environment) {
  std::wstring block;
  for (const auto &entry : environment) {
    block += to_wide(entry);
    block += L'\0';
  }
  if (block.empty()) {
    block += L'\0';
  }
  block += L'\0';
  return block;
}

std::wstring unique_pipe_name() {
  static std::atomic<unsigned long> counter{0};
  static const unsigned long salt = std::random_device{}();
  return L"\\\\.\\pipe\\lzt-" + std::to_wstring(::GetCurrentProcessId()) +
         L"-" + std::to_wstring(salt) + L"-" + std::to_wstring(counter++);
}

struct pipe_ends {
  unique_handle parent;
  unique_handle child;
};

pipe_ends make_pipe(bool child_reads) {
  const std::wstring name = unique_pipe_name();
  const DWORD direction =
      child_reads ? PIPE_ACCESS_OUTBOUND : PIPE_ACCESS_INBOUND;
  unique_handle parent(::CreateNamedPipeW(
      name.c_str(),
      direction | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
      PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT |
          PIPE_REJECT_REMOTE_CLIENTS,
      1, 65536, 65536, 0, nullptr));
  if (parent.get() == INVALID_HANDLE_VALUE) {
    throw_last_error("Creating pipe");
  }
  SECURITY_ATTRIBUTES inheritable{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
  unique_handle child(::CreateFileW(
      name.c_str(), child_reads ? GENERIC_READ : GENERIC_WRITE, 0, &inheritable,
      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
  if (child.get() == INVALID_HANDLE_VALUE) {
    throw_last_error("Opening pipe");
  }
  return {std::move(parent), std::move(child)};
}

unique_handle inheritable_std_handle(DWORD which) {
  const HANDLE handle = ::GetStdHandle(which);
  if (!handle || handle == INVALID_HANDLE_VALUE) {
    return {};
  }
  HANDLE duplicate = nullptr;
  if (!::DuplicateHandle(::GetCurrentProcess(), handle, ::GetCurrentProcess(),
                         &duplicate, 0, TRUE, DUPLICATE_SAME_ACCESS)) {
    return {};
  }
  return unique_handle(duplicate);
}

class overlapped_io {
public:
  overlapped_io() {
    overlapped_.hEvent = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!overlapped_.hEvent) {
      throw_last_error("Creating event");
    }
  }
  overlapped_io(const overlapped_io &) = delete;
  overlapped_io &operator=(const overlapped_io &) = delete;
  ~overlapped_io() { ::CloseHandle(overlapped_.hEvent); }

  OVERLAPPED *get() { return &overlapped_; }
  HANDLE event() const { return overlapped_.hEvent; }
  void reset() {
    const HANDLE event = overlapped_.hEvent;
    overlapped_ = OVERLAPPED{};
    overlapped_.hEvent = event;
    ::ResetEvent(event);
  }

private:
  OVERLAPPED overlapped_{};
};

bool start_io(BOOL started) {
  return started || ::GetLastError() == ERROR_IO_PENDING;
}

DWORD remaining_ms(std::chrono::steady_clock::time_point deadline) {
  if (deadline == std::chrono::steady_clock::time_point::max()) {
    return INFINITE;
  }
  return static_cast<DWORD>(std::min<std::chrono::milliseconds::rep>(
      detail::remaining_until(deadline).count(), INFINITE - 1));
}

} // namespace

void writable_pipe::write(std::string_view data, source_location where) {
  return detail::located("lzt::writable_pipe::write", where, [&] {
    overlapped_io io;
    while (!data.empty()) {
      io.reset();
      DWORD count = 0;
      const DWORD size = static_cast<DWORD>(
          std::min<size_t>(data.size(), std::numeric_limits<DWORD>::max()));
      if (!start_io(::WriteFile(native_handle(), data.data(), size, nullptr,
                                io.get())) ||
          !::GetOverlappedResult(native_handle(), io.get(), &count, TRUE)) {
        throw_last_error("Writing to pipe");
      }
      data.remove_prefix(count);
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
    const std::array<DWORD, 3> std_handles{STD_INPUT_HANDLE, STD_OUTPUT_HANDLE,
                                           STD_ERROR_HANDLE};
    std::array<unique_handle, 3> child_ends;
    std::array<unique_handle, 3> parent_handles;
    for (size_t target = 0; target < parent_ends.size(); ++target) {
      if (parent_ends[target]) {
        auto ends = make_pipe(target == 0);
        child_ends[target] = std::move(ends.child);
        parent_handles[target] = std::move(ends.parent);
      } else {
        child_ends[target] = inheritable_std_handle(std_handles[target]);
      }
    }

    std::vector<HANDLE> inherited;
    for (const auto &child_end : child_ends) {
      if (child_end.get()) {
        inherited.push_back(child_end.get());
      }
    }

    SIZE_T attribute_size = 0;
    ::InitializeProcThreadAttributeList(nullptr, 1, 0, &attribute_size);
    std::vector<char> attribute_storage(attribute_size);
    auto attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(
        attribute_storage.data());
    if (!::InitializeProcThreadAttributeList(attributes, 1, 0,
                                             &attribute_size)) {
      throw_last_error("Launching " + executable.string());
    }
    struct attribute_list_guard {
      LPPROC_THREAD_ATTRIBUTE_LIST list;
      ~attribute_list_guard() { ::DeleteProcThreadAttributeList(list); }
    } attribute_guard{attributes};
    if (!inherited.empty() &&
        !::UpdateProcThreadAttribute(
            attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited.data(),
            inherited.size() * sizeof(HANDLE), nullptr, nullptr)) {
      throw_last_error("Launching " + executable.string());
    }

    STARTUPINFOEXW startup_info{};
    startup_info.StartupInfo.cb = sizeof(startup_info);
    startup_info.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup_info.StartupInfo.hStdInput = child_ends[0].get();
    startup_info.StartupInfo.hStdOutput = child_ends[1].get();
    startup_info.StartupInfo.hStdError = child_ends[2].get();
    startup_info.lpAttributeList = attributes;

    std::wstring command_line = make_command_line(executable, arguments);
    std::wstring environment_block;
    DWORD flags = EXTENDED_STARTUPINFO_PRESENT | options.creation_flags;
    if (options.environment) {
      environment_block = make_environment_block(*options.environment);
      flags |= CREATE_UNICODE_ENVIRONMENT;
    }

    PROCESS_INFORMATION process_info{};
    if (!::CreateProcessW(executable.c_str(), command_line.data(), nullptr,
                          nullptr, inherited.empty() ? FALSE : TRUE, flags,
                          options.environment ? environment_block.data()
                                              : nullptr,
                          nullptr, &startup_info.StartupInfo, &process_info)) {
      throw_last_error("Launching " + executable.string());
    }
    ::CloseHandle(process_info.hThread);
    handle_ = process_info.hProcess;
    id_ = process_info.dwProcessId;

    for (size_t target = 0; target < parent_ends.size(); ++target) {
      if (parent_ends[target]) {
        parent_ends[target]->close();
        parent_ends[target]->handle_ = parent_handles[target].release();
      }
    }
  });
}

process::process(process_id_t id, native_handle_t handle)
    : id_(id), handle_(handle) {}

process::process(process &&other) noexcept
    : id_(std::exchange(other.id_, 0)),
      handle_(std::exchange(other.handle_, nullptr)),
      exit_code_(std::exchange(other.exit_code_, std::nullopt)) {}

process &process::operator=(process &&other) noexcept {
  if (this != &other) {
    release();
    id_ = std::exchange(other.id_, 0);
    handle_ = std::exchange(other.handle_, nullptr);
    exit_code_ = std::exchange(other.exit_code_, std::nullopt);
  }
  return *this;
}

process::~process() { release(); }

void process::release() {
  if (handle_) {
    if (!exit_code_ && ::WaitForSingleObject(handle_, 0) == WAIT_TIMEOUT &&
        ::TerminateProcess(handle_, 1)) {
      ::WaitForSingleObject(handle_, INFINITE);
    }
    ::CloseHandle(handle_);
  }
  id_ = 0;
  handle_ = nullptr;
  exit_code_.reset();
}

bool process::is_open() const { return handle_ != nullptr; }

bool process::running(std::error_code &ec) {
  ec.clear();
  if (exit_code_ || !handle_) {
    return false;
  }
  const DWORD state = ::WaitForSingleObject(handle_, 0);
  if (state == WAIT_TIMEOUT) {
    return true;
  }
  DWORD code = 0;
  if (state != WAIT_OBJECT_0 || !::GetExitCodeProcess(handle_, &code)) {
    ec = last_error();
    return false;
  }
  exit_code_ = static_cast<int>(code);
  return false;
}

void process::wait(std::error_code &ec) {
  ec.clear();
  if (exit_code_ || !handle_) {
    return;
  }
  DWORD code = 0;
  if (::WaitForSingleObject(handle_, INFINITE) != WAIT_OBJECT_0 ||
      !::GetExitCodeProcess(handle_, &code)) {
    ec = last_error();
    return;
  }
  exit_code_ = static_cast<int>(code);
}

void process::detach() {
  if (handle_) {
    ::CloseHandle(handle_);
  }
  id_ = 0;
  handle_ = nullptr;
  exit_code_.reset();
}

namespace detail {

void close_native(native_handle_t handle) { ::CloseHandle(handle); }

namespace {

struct pending_read {
  output_stream stream;
  overlapped_io io;
  bool pending = false;
  char buffer[4096];
};

bool start_read(pending_read &read) {
  read.io.reset();
  if (start_io(::ReadFile(read.stream.source->native_handle(), read.buffer,
                          sizeof(read.buffer), nullptr, read.io.get()))) {
    read.pending = true;
    return true;
  }
  if (::GetLastError() == ERROR_BROKEN_PIPE) {
    return false;
  }
  throw_last_error("Reading helper output");
}

bool finish_read(pending_read &read) {
  read.pending = false;
  DWORD count = 0;
  if (::GetOverlappedResult(read.stream.source->native_handle(), read.io.get(),
                            &count, FALSE)) {
    read.stream.sink->append(read.buffer, count);
    return start_read(read);
  }
  if (::GetLastError() == ERROR_BROKEN_PIPE) {
    return false;
  }
  throw_last_error("Reading helper output");
}

void cancel_read(pending_read &read) {
  if (!read.pending) {
    return;
  }
  const HANDLE handle = read.stream.source->native_handle();
  ::CancelIoEx(handle, read.io.get());
  DWORD count = 0;
  if (::GetOverlappedResult(handle, read.io.get(), &count, TRUE)) {
    read.stream.sink->append(read.buffer, count);
  }
  read.pending = false;
}

} // namespace

bool drain_until(std::vector<output_stream> &streams,
                 std::chrono::steady_clock::time_point deadline) {
  std::vector<std::unique_ptr<pending_read>> reads;
  const auto cancel_all = [&reads] {
    for (auto &read : reads) {
      cancel_read(*read);
    }
  };

  try {
    for (const auto &stream : streams) {
      reads.push_back(std::make_unique<pending_read>());
      reads.back()->stream = stream;
      if (!start_read(*reads.back())) {
        stream.source->close();
        reads.pop_back();
      }
    }

    while (!reads.empty()) {
      std::vector<HANDLE> events;
      for (const auto &read : reads) {
        events.push_back(read->io.event());
      }
      const DWORD result = ::WaitForMultipleObjects(
          static_cast<DWORD>(events.size()), events.data(), FALSE,
          remaining_ms(deadline));
      if (result == WAIT_TIMEOUT) {
        cancel_all();
        return false;
      }
      if (result >= WAIT_OBJECT_0 + events.size()) {
        throw_last_error("Reading helper output");
      }
      const size_t index = result - WAIT_OBJECT_0;
      if (!finish_read(*reads[index])) {
        reads[index]->stream.source->close();
        reads.erase(reads.begin() + static_cast<std::ptrdiff_t>(index));
      }
      if (!reads.empty() && std::chrono::steady_clock::now() >= deadline) {
        cancel_all();
        return false;
      }
    }
  } catch (...) {
    cancel_all();
    throw;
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

bool wait_until(process &child,
                std::chrono::steady_clock::time_point deadline) {
  const DWORD result =
      ::WaitForSingleObject(child.native_handle(), remaining_ms(deadline));
  if (result == WAIT_TIMEOUT) {
    return false;
  }
  if (result != WAIT_OBJECT_0) {
    throw_last_error("Waiting for helper exit");
  }
  return !still_running(child);
}

void kill(process &child, std::error_code &ec) {
  ec.clear();
  if (!::TerminateProcess(child.native_handle(), 1)) {
    ec = last_error();
  }
}

} // namespace detail

} // namespace level_zero_tests

/*
 * Copyright (C) 2026 Intel Corporation
 * SPDX-License-Identifier: MIT
 */

#include "utils/utils.hpp"
#include "utils/utils_process.hpp"
#include "utils_process_helper.hpp"
#include "gtest/gtest.h"

#include <chrono>
#include <filesystem>
#include <stdexcept>
#include <system_error>

#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace lzt = level_zero_tests;
namespace helper = level_zero_tests::process_helper;
namespace mode = helper::mode;
using helper::exit_code;
using namespace std::chrono_literals;

namespace {

std::filesystem::path helper_path() {
  return lzt::find_helper_executable(
      "utils_process_test_helper",
      {lzt::current_executable_path().parent_path()});
}

lzt::process_output run_helper(const std::string &mode,
                               std::chrono::steady_clock::duration timeout) {
  return lzt::run_process_with_timeout(helper_path(), {mode},
                                       {std::nullopt, timeout});
}

LZT_TEST(ProcessTimeout, AllowsInitializationLongerThanFiveSeconds) {
  const auto result = run_helper(mode::slow, 15s);
  EXPECT_FALSE(result.timed_out);
  EXPECT_EQ(result.exit_code, helper::to_int(exit_code::success));
  EXPECT_EQ(result.output,
            std::string(helper::debug_line).append(helper::pass_result));
}

LZT_TEST(ProcessTimeout, DrainsOutputLargerThanPipeCapacity) {
  const auto result = run_helper(mode::large, 5s);
  EXPECT_FALSE(result.timed_out);
  EXPECT_EQ(result.exit_code, helper::to_int(exit_code::success));
  ASSERT_EQ(result.output.size(), helper::large_output_size);
  EXPECT_EQ(
      result.output.substr(result.output.size() - helper::pass_result.size()),
      helper::pass_result);
}

LZT_TEST(ProcessTimeout, PreservesFailureAndUnterminatedFinalLine) {
  const auto result = run_helper(mode::error, 5s);
  EXPECT_FALSE(result.timed_out);
  EXPECT_EQ(result.exit_code, helper::to_int(exit_code::initialization_failed));
  EXPECT_EQ(result.output,
            std::string(helper::fail_result).append(helper::fail_reason));
}

LZT_TEST(ProcessTimeout, AcceptsEmptyOutput) {
  const auto result = run_helper(mode::empty, 5s);
  EXPECT_FALSE(result.timed_out);
  EXPECT_EQ(result.exit_code, helper::to_int(exit_code::success));
  EXPECT_TRUE(result.output.empty());
}

LZT_TEST(ProcessTimeout, AcceptsMaximumTimeout) {
  const auto result =
      run_helper(mode::empty, std::chrono::steady_clock::duration::max());
  EXPECT_FALSE(result.timed_out);
  EXPECT_EQ(result.exit_code, helper::to_int(exit_code::success));
}

LZT_TEST(ProcessTimeout, TreatsNegativeTimeoutAsExpired) {
  const auto result =
      run_helper(mode::silent, std::chrono::steady_clock::duration::min());
  EXPECT_TRUE(result.timed_out);
}

LZT_TEST(ProcessTimeout, ClosesChildStdinAfterLaunch) {
  const auto result = run_helper(mode::read_stdin, 5s);
  EXPECT_FALSE(result.timed_out);
  EXPECT_EQ(result.exit_code, helper::to_int(exit_code::success));
}

LZT_TEST(ProcessTimeout, PassesChildEnvironment) {
  const auto result = lzt::run_process_with_timeout(
      helper_path(), {mode::environment},
      {lzt::child_environment({{helper::environment_variable, "override"}}),
       5s});
  EXPECT_FALSE(result.timed_out);
  EXPECT_EQ(result.exit_code, helper::to_int(exit_code::success));
  EXPECT_EQ(result.output, "override\n");
}

#ifndef _WIN32
LZT_TEST(ProcessLaunch, DoesNotLeakInheritableDescriptors) {
  const int low_fd = ::open("/dev/null", O_RDONLY);
  ASSERT_GE(low_fd, 0);
  const int high_fd = ::fcntl(low_fd, F_DUPFD, 1000);
  ASSERT_GE(high_fd, 0);
  const auto result = run_helper(mode::open_fds, 5s);
  ::close(high_fd);
  ::close(low_fd);
  EXPECT_FALSE(result.timed_out);
  EXPECT_EQ(result.exit_code, helper::to_int(exit_code::success));
  EXPECT_EQ(result.output, "");
}

int launch_failures_with_closed_stdio(const std::filesystem::path &helper,
                                      int closed_mask) {
  for (int fd = 0; fd < 3; ++fd) {
    if (closed_mask & (1 << fd)) {
      ::close(fd);
    }
  }
  const std::string expected_output =
      std::string(helper::fail_result).append(helper::fail_reason);
  const int expected_exit = helper::to_int(exit_code::initialization_failed);
  int failures = 0;
  try {
    const auto result = lzt::run_process_with_timeout(
        helper, {mode::error, helper::stderr_argument},
        {std::nullopt, 5s, lzt::process_stderr::capture});
    if (result.timed_out || result.exit_code != expected_exit ||
        result.output != expected_output ||
        result.stderr_output != helper::stderr_failure) {
      failures |= 1;
    }
  } catch (...) {
    failures |= 1;
  }
  try {
    const auto result = lzt::run_process_with_timeout(helper, {mode::error},
                                                      {std::nullopt, 5s});
    if (result.timed_out || result.exit_code != expected_exit ||
        result.output != expected_output) {
      failures |= 2;
    }
  } catch (...) {
    failures |= 2;
  }
  try {
    lzt::readable_pipe output;
    lzt::process_options options;
    options.stdout_pipe = &output;
    lzt::process child(helper, {mode::error}, options);
    const auto data = output.read_all();
    child.wait();
    if (child.exit_code() != expected_exit || data != expected_output) {
      failures |= 4;
    }
  } catch (...) {
    failures |= 4;
  }
  try {
    lzt::process missing(helper.parent_path() / "missing_helper", {});
    failures |= 8;
  } catch (const std::system_error &error) {
    if (error.code().value() != ENOENT) {
      failures |= 8;
    }
  } catch (...) {
    failures |= 8;
  }
  return failures;
}

LZT_TEST(ProcessLaunch, WorksWithClosedStandardDescriptors) {
  const auto helper = helper_path();
  for (int closed_mask = 1; closed_mask < 8; ++closed_mask) {
    SCOPED_TRACE("closed fd mask " + std::to_string(closed_mask));
    EXPECT_EXIT(
        std::_Exit(launch_failures_with_closed_stdio(helper, closed_mask)),
        testing::ExitedWithCode(0), "");
  }
}
#endif

LZT_TEST(PipeWrite, ReportsErrorWhenReaderHasExited) {
  lzt::writable_pipe input;
  lzt::process_options options;
  options.stdin_pipe = &input;
  lzt::process child(helper_path(), {mode::empty}, options);
  child.wait();
  try {
    input.write("Done\n");
    FAIL() << "write to an exited child succeeded";
  } catch (const std::system_error &error) {
#ifndef _WIN32
    EXPECT_EQ(error.code().value(), EPIPE);
#endif
  }
#ifndef _WIN32
  sigset_t pending;
  ASSERT_EQ(::sigpending(&pending), 0);
  EXPECT_FALSE(::sigismember(&pending, SIGPIPE));
  sigset_t mask;
  ASSERT_EQ(::pthread_sigmask(SIG_SETMASK, nullptr, &mask), 0);
  EXPECT_FALSE(::sigismember(&mask, SIGPIPE));
#endif
}

#ifndef _WIN32
LZT_TEST(PipeWrite, KeepsSigpipeThatWasAlreadyPending) {
  sigset_t sigpipe;
  ::sigemptyset(&sigpipe);
  ::sigaddset(&sigpipe, SIGPIPE);
  sigset_t previous;
  ASSERT_EQ(::pthread_sigmask(SIG_BLOCK, &sigpipe, &previous), 0);
  ASSERT_EQ(::pthread_kill(::pthread_self(), SIGPIPE), 0);

  lzt::writable_pipe input;
  lzt::process_options options;
  options.stdin_pipe = &input;
  lzt::process child(helper_path(), {mode::empty}, options);
  child.wait();
  EXPECT_THROW(input.write("Done\n"), std::system_error);

  sigset_t pending;
  ASSERT_EQ(::sigpending(&pending), 0);
  EXPECT_TRUE(::sigismember(&pending, SIGPIPE));
  sigset_t mask;
  ASSERT_EQ(::pthread_sigmask(SIG_SETMASK, nullptr, &mask), 0);
  EXPECT_TRUE(::sigismember(&mask, SIGPIPE));

  const timespec no_wait{};
  ::sigtimedwait(&sigpipe, nullptr, &no_wait);
  ASSERT_EQ(::pthread_sigmask(SIG_SETMASK, &previous, nullptr), 0);
}
#endif

LZT_TEST(ProcessOptions, RejectsOnePipeForStdoutAndStderr) {
  lzt::readable_pipe shared;
  lzt::process_options options;
  options.stdout_pipe = &shared;
  options.stderr_pipe = &shared;
  EXPECT_THROW(lzt::process(helper_path(), {mode::empty}, options),
               std::invalid_argument);
}

LZT_TEST(ProcessLaunch, ErrorNamesTheCallSite) {
  const auto missing = helper_path().parent_path() / "missing_helper";
  const int line = __LINE__ + 2;
  try {
    lzt::run_process_with_timeout(missing, {});
    FAIL() << "launching a missing helper succeeded";
  } catch (const lzt::located_error &error) {
    EXPECT_EQ(error.where().line, line);
    EXPECT_EQ(std::string(error.where().file), __FILE__);
  }
}

LZT_TEST(PipeReadAll, ThrowsOnUnconnectedPipe) {
  lzt::readable_pipe unconnected;
  EXPECT_THROW(unconnected.read_all(), std::system_error);
}

LZT_TEST(PipeReadAll, ReadsOutputLargerThanPipeCapacity) {
  lzt::readable_pipe output;
  lzt::process_options options;
  options.stdout_pipe = &output;
  lzt::process child(helper_path(), {mode::large}, options);
  const auto data = output.read_all();
  child.wait();
  EXPECT_EQ(child.exit_code(), helper::to_int(exit_code::success));
  ASSERT_EQ(data.size(), helper::large_output_size);
  EXPECT_EQ(data.substr(data.size() - helper::pass_result.size()),
            helper::pass_result);
}

LZT_TEST(ProcessExitCode, IsEmptyUntilReaped) {
  lzt::process child(helper_path(), {mode::empty});
  EXPECT_FALSE(child.exit_code().has_value());
  EXPECT_EQ(child.wait(), helper::to_int(exit_code::success));
  EXPECT_EQ(child.exit_code(), helper::to_int(exit_code::success));
}

LZT_TEST(ProcessExitCode, WaitThrowsWithoutChild) {
  lzt::process child;
  EXPECT_THROW(child.wait(), std::system_error);
  EXPECT_FALSE(child.exit_code().has_value());
}

LZT_TEST(ProcessTermination, AcceptsUnlaunchedProcess) {
  lzt::process child;
  EXPECT_NO_THROW(lzt::kill_process(child));
  EXPECT_NO_THROW(lzt::terminate_process(child));
}

LZT_TEST(ProcessTermination, PreservesNormalExitAndAllowsRepeatedCleanup) {
  lzt::process child(helper_path(), {mode::empty});
  child.wait();
  ASSERT_EQ(child.exit_code(), helper::to_int(exit_code::success));
  EXPECT_NO_THROW(lzt::kill_process(child));
  EXPECT_NO_THROW(lzt::terminate_process(child));
  EXPECT_NO_THROW(lzt::terminate_process(child));
  EXPECT_EQ(child.exit_code(), helper::to_int(exit_code::success));
}

LZT_TEST(ProcessTermination, KillsAndReapsLiveProcess) {
  lzt::process child(helper_path(), {mode::silent});
  lzt::terminate_process(child);
  EXPECT_FALSE(child.running());
  ASSERT_TRUE(child.exit_code().has_value());
  EXPECT_NE(*child.exit_code(), helper::to_int(exit_code::success));
  EXPECT_NO_THROW(lzt::terminate_process(child));
}

LZT_TEST(ProcessTermination, KillLeavesHandleAvailableForExplicitWait) {
  lzt::process child(helper_path(), {mode::silent});
  lzt::kill_process(child);
  EXPECT_TRUE(child.is_open());
  EXPECT_NE(child.wait(), helper::to_int(exit_code::success));
  EXPECT_FALSE(child.running());
}

#ifdef _WIN32
LZT_TEST(ProcessTermination, AcceptsNativeExitNotYetObserved) {
  lzt::process child(helper_path(), {mode::empty});
  ASSERT_EQ(WaitForSingleObject(child.native_handle(), 5000), WAIT_OBJECT_0);
  EXPECT_NO_THROW(lzt::terminate_process(child));
  EXPECT_EQ(child.exit_code(), helper::to_int(exit_code::success));
}

LZT_TEST(ProcessTermination, PreservesAccessDeniedForLiveProcess) {
  lzt::process child(helper_path(), {mode::silent});
  HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE,
                              FALSE, child.id());
  ASSERT_NE(handle, nullptr);
  lzt::process restricted(child.id(), handle);
  std::error_code ec;
  lzt::kill_process(restricted, ec);
  EXPECT_EQ(ec.value(), ERROR_ACCESS_DENIED);
  EXPECT_TRUE(child.running());
  lzt::terminate_process(child);
}

LZT_TEST(ProcessTermination, KillReturnsWithPendingWindowsDebugEvent) {
  lzt::process_options options;
  options.creation_flags = DEBUG_ONLY_THIS_PROCESS;
  lzt::process child(helper_path(), {mode::silent}, options);
  // Detach before the process destructor on assertion failure as well.
  struct debug_guard {
    DWORD pid;
    ~debug_guard() { DebugActiveProcessStop(pid); }
  } guard{child.id()};

  DEBUG_EVENT event{};
  ASSERT_TRUE(WaitForDebugEvent(&event, 5000));
  ASSERT_EQ(event.dwDebugEventCode, CREATE_PROCESS_DEBUG_EVENT);
  if (event.u.CreateProcessInfo.hFile) {
    CloseHandle(event.u.CreateProcessInfo.hFile);
  }

  // A blocking terminate() cannot return until the pending event is released.
  lzt::kill_process(child);
  ASSERT_TRUE(
      ContinueDebugEvent(event.dwProcessId, event.dwThreadId, DBG_CONTINUE));
  do {
    ASSERT_TRUE(WaitForDebugEvent(&event, 5000));
    if (event.dwDebugEventCode == LOAD_DLL_DEBUG_EVENT &&
        event.u.LoadDll.hFile) {
      CloseHandle(event.u.LoadDll.hFile);
    }
    ASSERT_TRUE(
        ContinueDebugEvent(event.dwProcessId, event.dwThreadId, DBG_CONTINUE));
  } while (event.dwDebugEventCode != EXIT_PROCESS_DEBUG_EVENT);
  EXPECT_NE(child.wait(), helper::to_int(exit_code::success));
}
#endif

class HungProcess : public testing::TestWithParam<const char *> {};

LZT_TEST_P(HungProcess, TerminatesAndReturnsWithinDeadline) {
  const auto start = std::chrono::steady_clock::now();
  const auto result = run_helper(GetParam(), 1s);
  const auto elapsed = std::chrono::steady_clock::now() - start;
  EXPECT_TRUE(result.timed_out);
  EXPECT_NE(result.exit_code, helper::to_int(exit_code::success));
  EXPECT_LT(elapsed, 5s);
  const std::string selected_mode = GetParam();
  if (selected_mode == mode::partial) {
    EXPECT_EQ(result.output, helper::partial_line);
  } else if (selected_mode == mode::result || selected_mode == mode::closed) {
    EXPECT_EQ(result.output, helper::pass_result);
  } else if (selected_mode == mode::continuous) {
    EXPECT_NE(result.output.find(helper::debug_line), std::string::npos);
  } else {
    EXPECT_TRUE(result.output.empty());
  }
}

LZT_TEST(ProcessTimeout, ExpiresWhileOutputIsAlwaysAvailable) {
  const auto start = std::chrono::steady_clock::now();
  const auto result = run_helper(mode::flood, 200ms);
  const auto elapsed = std::chrono::steady_clock::now() - start;
  EXPECT_TRUE(result.timed_out);
  EXPECT_NE(result.exit_code, helper::to_int(exit_code::success));
  EXPECT_FALSE(result.output.empty());
  EXPECT_LT(elapsed, 2s);
}

INSTANTIATE_TEST_SUITE_P(ProcessTimeout, HungProcess,
                         testing::Values(mode::silent, mode::partial,
                                         mode::result, mode::closed,
                                         mode::continuous));

lzt::process_output
run_with_stderr(const std::string &selected_mode,
                std::chrono::steady_clock::duration timeout) {
  return lzt::run_process_with_timeout(
      helper_path(), {selected_mode, helper::stderr_argument},
      {std::nullopt, timeout, lzt::process_stderr::capture});
}

LZT_TEST(ProcessStderr, AllowsSlowInitialization) {
  const auto result = run_with_stderr(mode::slow, 15s);
  EXPECT_FALSE(result.timed_out);
  EXPECT_EQ(result.exit_code, helper::to_int(exit_code::initialization_failed));
  EXPECT_EQ(result.output,
            std::string(helper::debug_line).append(helper::pass_result));
  EXPECT_EQ(result.stderr_output,
            std::string(helper::stderr_line).append(helper::stderr_failure));
}

LZT_TEST(ProcessStderr, DrainsBothStreamsBeyondPipeCapacity) {
  const auto result = run_with_stderr(mode::large, 5s);
  EXPECT_FALSE(result.timed_out);
  EXPECT_EQ(result.exit_code, helper::to_int(exit_code::success));
  EXPECT_EQ(result.output.size(), helper::large_output_size);
  EXPECT_EQ(
      result.stderr_output,
      std::string(helper::large_line_count * helper::large_line_length, 'E'));
}

LZT_TEST(ProcessStderr, PreservesFailureAndUnterminatedLines) {
  const auto result = run_with_stderr(mode::error, 5s);
  EXPECT_FALSE(result.timed_out);
  EXPECT_EQ(result.exit_code, helper::to_int(exit_code::initialization_failed));
  EXPECT_EQ(result.output,
            std::string(helper::fail_result).append(helper::fail_reason));
  EXPECT_EQ(result.stderr_output, helper::stderr_failure);
}

LZT_TEST(ProcessStderr, AcceptsEmptyOutput) {
  const auto result = run_with_stderr(mode::empty, 5s);
  EXPECT_FALSE(result.timed_out);
  EXPECT_EQ(result.exit_code, helper::to_int(exit_code::success));
  EXPECT_TRUE(result.output.empty());
  EXPECT_TRUE(result.stderr_output.empty());
}

LZT_TEST(ProcessStderr, PassesChildEnvironment) {
  const auto result = lzt::run_process_with_timeout(
      helper_path(), {mode::environment},
      {lzt::child_environment({{helper::environment_variable, "override"}}), 5s,
       lzt::process_stderr::capture});
  EXPECT_FALSE(result.timed_out);
  EXPECT_EQ(result.exit_code, helper::to_int(exit_code::success));
  EXPECT_EQ(result.output, "override\n");
}

LZT_TEST(ProcessStderr, TimeoutTerminatesAndReapsHelper) {
  const auto result = run_with_stderr(mode::pid, 1s);
  ASSERT_TRUE(result.timed_out);
  ASSERT_FALSE(result.output.empty());
  const auto pid = std::stoul(result.output);
#ifdef _WIN32
  HANDLE handle = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
  if (handle) {
    EXPECT_EQ(WaitForSingleObject(handle, 0), WAIT_OBJECT_0);
    CloseHandle(handle);
  } else {
    EXPECT_EQ(GetLastError(), ERROR_INVALID_PARAMETER);
  }
#else
  int status = 0;
  errno = 0;
  EXPECT_EQ(waitpid(static_cast<pid_t>(pid), &status, WNOHANG), -1);
  EXPECT_EQ(errno, ECHILD);
#endif
}

class HungProcessStderr : public testing::TestWithParam<const char *> {};

LZT_TEST_P(HungProcessStderr, DeadlineCoversBothStreamsAndExit) {
  const auto start = std::chrono::steady_clock::now();
  const auto result = run_with_stderr(GetParam(), 1s);
  EXPECT_TRUE(result.timed_out);
  EXPECT_NE(result.exit_code, helper::to_int(exit_code::success));
  EXPECT_LT(std::chrono::steady_clock::now() - start, 5s);
  const std::string selected_mode = GetParam();
  if (selected_mode == mode::partial) {
    EXPECT_EQ(result.output, helper::partial_line);
    EXPECT_EQ(result.stderr_output, helper::stderr_partial);
  } else if (selected_mode == mode::closed) {
    EXPECT_EQ(result.output, helper::pass_result);
    EXPECT_TRUE(result.stderr_output.empty());
  } else if (selected_mode == mode::stdout_closed) {
    EXPECT_TRUE(result.output.empty());
    EXPECT_EQ(result.stderr_output, helper::stderr_partial);
  } else if (selected_mode == mode::stderr_closed) {
    EXPECT_EQ(result.output, helper::partial_line);
    EXPECT_TRUE(result.stderr_output.empty());
  } else if (selected_mode == mode::continuous) {
    EXPECT_NE(result.output.find(helper::debug_line), std::string::npos);
    EXPECT_NE(result.stderr_output.find(helper::stderr_line),
              std::string::npos);
  } else {
    EXPECT_TRUE(result.output.empty());
    EXPECT_TRUE(result.stderr_output.empty());
  }
}

INSTANTIATE_TEST_SUITE_P(ProcessStderr, HungProcessStderr,
                         testing::Values(mode::silent, mode::partial,
                                         mode::continuous, mode::stdout_closed,
                                         mode::stderr_closed, mode::closed));

} // namespace

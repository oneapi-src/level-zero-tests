# Copyright (C) 2019-2026 Intel Corporation
# SPDX-License-Identifier: MIT

add_core_library(utils_string
  SOURCE
  "include/utils/utils_string.hpp"
  "src/utils_string.cpp"
  )
target_link_libraries(utils_string
  PUBLIC
  level_zero_tests::logging
  ${LZT_LEVEL_ZERO_TARGET}
  )

if(NOT BUILD_ZE_PERF_TESTS_ONLY)
  if(WIN32)
    set(UTILS_PROCESS_PLATFORM_SOURCE "src/utils_process_windows.cpp")
    set(UTILS_INTERPROCESS_PLATFORM_SOURCE "src/utils_interprocess_windows.cpp")
  else()
    set(UTILS_PROCESS_PLATFORM_SOURCE "src/utils_process_posix.cpp")
    set(UTILS_INTERPROCESS_PLATFORM_SOURCE "src/utils_interprocess_posix.cpp")
  endif()
  find_package(Threads REQUIRED)
  add_core_library(utils_error
    SOURCE
    "include/utils/utils_error.hpp"
    "src/utils_error.cpp"
  )
  add_core_library(utils_interprocess
    SOURCE
    "include/utils/utils_interprocess.hpp"
    "${UTILS_INTERPROCESS_PLATFORM_SOURCE}"
  )
  target_link_libraries(utils_interprocess
    PUBLIC
    level_zero_tests::utils_error
    Threads::Threads
    $<$<PLATFORM_ID:Linux>:rt>
  )
  add_core_library(utils
    SOURCE
    "include/utils/utils.hpp"
    "include/utils/utils_child.hpp"
    "include/utils/utils_command_bundle.hpp"
    "include/utils/utils_image.hpp"
    "include/utils/utils_loader.hpp"
    "include/utils/utils_process.hpp"
    "include/utils/utils_process_boost.hpp"
    "include/utils/utils_system.hpp"
    "src/utils_child.cpp"
    "src/utils_process.cpp"
    "src/utils_process_boost.cpp"
    "src/utils_process_platform.hpp"
    "${UTILS_PROCESS_PLATFORM_SOURCE}"
    "src/utils_system.cpp"
    "src/utils.cpp"
    "src/utils_command_bundle.cpp"
    "src/utils_image.cpp"
  )
  target_link_libraries(utils
    PUBLIC
    level_zero_tests::utils_string
    level_zero_tests::utils_interprocess
    level_zero_tests::test_harness
    level_zero_tests::system
  )
  add_core_library_test(utils
    SOURCE
    "test/main.cpp"
    "test/utils_unit_tests.cpp"
    "test/utils_integration_tests.cpp"
  )
  add_executable(utils_process_test_helper
    "test/utils_process_helper.hpp"
    "test/utils_process_helper.cpp"
  )
  target_link_libraries(utils_process_test_helper PRIVATE Threads::Threads)
  add_executable(utils_process_tests
    "test/main.cpp"
    "test/utils_process_helper.hpp"
    "test/utils_process_tests.cpp"
  )
  target_link_libraries(utils_process_tests PRIVATE
    level_zero_tests::utils
    GTest::GTest
  )
  add_dependencies(utils_process_tests utils_process_test_helper)
  add_test(NAME utils_process_tests COMMAND utils_process_tests)
  set_tests_properties(utils_process_tests PROPERTIES TIMEOUT 60)
  add_executable(utils_child_test_helper
    "test/utils_child_helper.hpp"
    "test/utils_child_helper.cpp"
  )
  target_link_libraries(utils_child_test_helper PRIVATE
    level_zero_tests::utils
    GTest::GTest
  )
  add_executable(utils_child_tests
    "test/main.cpp"
    "test/utils_child_helper.hpp"
    "test/utils_child_tests.cpp"
  )
  target_link_libraries(utils_child_tests PRIVATE
    level_zero_tests::utils
    GTest::GTest
  )
  add_dependencies(utils_child_tests utils_child_test_helper)
  add_test(NAME utils_child_tests COMMAND utils_child_tests)
  set_tests_properties(utils_child_tests PROPERTIES TIMEOUT 60)
  add_executable(utils_interprocess_test_helper
    "test/utils_interprocess_helper.hpp"
    "test/utils_interprocess_helper.cpp"
  )
  target_link_libraries(utils_interprocess_test_helper PRIVATE
    level_zero_tests::utils_interprocess
  )
  add_executable(utils_interprocess_tests
    "test/main.cpp"
    "test/utils_interprocess_helper.hpp"
    "test/utils_interprocess_tests.cpp"
  )
  target_link_libraries(utils_interprocess_tests PRIVATE
    level_zero_tests::utils
    GTest::GTest
  )
  add_dependencies(utils_interprocess_tests utils_interprocess_test_helper)
  add_test(NAME utils_interprocess_tests COMMAND utils_interprocess_tests)
  set_tests_properties(utils_interprocess_tests PROPERTIES TIMEOUT 60)
endif()

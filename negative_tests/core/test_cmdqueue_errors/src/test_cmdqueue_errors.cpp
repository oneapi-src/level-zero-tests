/*
 *
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "gtest/gtest.h"

#include "utils/utils.hpp"
#include "test_harness/test_harness.hpp"
#include "logging/logging.hpp"

namespace lzt = level_zero_tests;

#include <level_zero/ze_api.h>

namespace {

class CommandQueueCreateNegativeTests : public ::testing::Test {};

LZT_TEST_F(
    CommandQueueCreateNegativeTests,
    GivenInValidDeviceHandleWhenCreatingCommandQueueThenErrorInvalidNullHandleIsReturned) {

  ze_command_queue_desc_t descriptor = {};
  descriptor.flags = 0;
  descriptor.stype = ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC;

  descriptor.pNext = nullptr;
  descriptor.mode = ZE_COMMAND_QUEUE_MODE_DEFAULT;
  descriptor.priority = ZE_COMMAND_QUEUE_PRIORITY_NORMAL;
  ze_device_handle_t device = nullptr;

  ze_command_queue_handle_t command_queue = nullptr;
  EXPECT_EQ(ZE_RESULT_ERROR_INVALID_NULL_HANDLE,
            zeCommandQueueCreate(lzt::get_default_context(), device,
                                 &descriptor, &command_queue));
}

LZT_TEST_F(
    CommandQueueCreateNegativeTests,
    GivenInValidDescWhenCreatingCommandQueueThenErrorInvalidNullHandleIsReturned) {

  const ze_device_handle_t device = lzt::zeDevice::get_instance()->get_device();
  ze_command_queue_handle_t command_queue = nullptr;

  EXPECT_EQ(ZE_RESULT_ERROR_INVALID_NULL_POINTER,
            zeCommandQueueCreate(lzt::get_default_context(), device, nullptr,
                                 &command_queue));
}

LZT_TEST_F(
    CommandQueueCreateNegativeTests,
    GivenInValidOutputCmdQueueWhenCreatingCommandQueueThenErrorInvalidNullHandleIsReturned) {

  ze_command_queue_desc_t descriptor = {};
  descriptor.flags = 0;
  descriptor.stype = ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC;

  descriptor.pNext = nullptr;
  descriptor.mode = ZE_COMMAND_QUEUE_MODE_DEFAULT;
  descriptor.priority = ZE_COMMAND_QUEUE_PRIORITY_NORMAL;
  const ze_device_handle_t device = lzt::zeDevice::get_instance()->get_device();

  EXPECT_EQ(ZE_RESULT_ERROR_INVALID_NULL_POINTER,
            zeCommandQueueCreate(lzt::get_default_context(), device,
                                 &descriptor, nullptr));
}

class CommandQueueDestroyNegativeTests : public ::testing::Test {};

LZT_TEST_F(
    CommandQueueDestroyNegativeTests,
    GivenValidDeviceAndNonNullCommandQueueWhenDestroyingCommandQueueThenSuccessIsReturned) {
  EXPECT_EQ(ZE_RESULT_ERROR_INVALID_NULL_HANDLE,
            zeCommandQueueDestroy(nullptr));
}

class CommandQueueExecuteCommandListNegativeTests : public ::testing::Test {};

LZT_TEST_F(
    CommandQueueExecuteCommandListNegativeTests,
    GivenInvalidCommandQueueHandleWhenExecutingCommandListsThenInvalidNullHandleErrorIsReturned) {

  ze_command_list_handle_t command_list;

  command_list = lzt::create_command_list();
  lzt::close_command_list(command_list);

  EXPECT_EQ(
      ZE_RESULT_ERROR_INVALID_NULL_HANDLE,
      zeCommandQueueExecuteCommandLists(nullptr, 1, &command_list, nullptr));
  lzt::destroy_command_list(command_list);
}

LZT_TEST_F(
    CommandQueueExecuteCommandListNegativeTests,
    GivenInvalidCommandListPointerWhenExecutingCommandListsThenInvalidNullPointerErrorIsReturned) {
  ze_command_queue_handle_t command_queue = nullptr;
  command_queue = lzt::create_command_queue();

  EXPECT_EQ(
      ZE_RESULT_ERROR_INVALID_NULL_POINTER,
      zeCommandQueueExecuteCommandLists(command_queue, 1, nullptr, nullptr));
  lzt::destroy_command_queue(command_queue);
}

LZT_TEST_F(
    CommandQueueExecuteCommandListNegativeTests,
    GivenInvalidNumberOfCommandListWhenExecutingCommandListsThenInvalidSizeErrorIsReturned) {

  ze_command_list_handle_t command_list;
  ze_command_queue_handle_t command_queue = nullptr;
  command_queue = lzt::create_command_queue();
  command_list = lzt::create_command_list();
  lzt::close_command_list(command_list);

  EXPECT_EQ(ZE_RESULT_ERROR_INVALID_SIZE,
            zeCommandQueueExecuteCommandLists(command_queue, 0, &command_list,
                                              nullptr));
  lzt::destroy_command_list(command_list);
  lzt::destroy_command_queue(command_queue);
}

LZT_TEST_F(
    CommandQueueExecuteCommandListNegativeTests,
    GivenInvalidCommandQueueHandleWhenExecutingCommandQueueSynchronizeThenInvalidNullHandleErrorIsReturned) {
  ze_command_list_handle_t command_list;
  ze_command_queue_handle_t command_queue = nullptr;
  command_queue = lzt::create_command_queue();
  command_list = lzt::create_command_list();

  lzt::close_command_list(command_list);

  lzt::execute_command_lists(command_queue, 1, &command_list, nullptr);

  EXPECT_EQ(ZE_RESULT_ERROR_INVALID_NULL_HANDLE,
            zeCommandQueueSynchronize(nullptr, UINT64_MAX));

  lzt::destroy_command_list(command_list);
  lzt::destroy_command_queue(command_queue);
}

class CommandQueueGetDescriptorNegativeTests : public ::testing::Test {
protected:
  void SetUp() override {
    if (lzt::get_api_version(lzt::get_default_driver()) < ZE_API_VERSION_1_17) {
      GTEST_SKIP() << "zeCommandQueueGet* requires API version 1.17";
    }
    ASSERT_NE(nullptr, get_flags_)
        << "Driver supports API version 1.17 but the loader does not export "
           "zeCommandQueueGetFlags";
    ASSERT_NE(nullptr, get_mode_)
        << "Driver supports API version 1.17 but the loader does not export "
           "zeCommandQueueGetMode";
    ASSERT_NE(nullptr, get_priority_)
        << "Driver supports API version 1.17 but the loader does not export "
           "zeCommandQueueGetPriority";
    command_queue = lzt::create_command_queue();
  }

  void TearDown() override {
    if (command_queue != nullptr) {
      lzt::destroy_command_queue(command_queue);
    }
  }

  const decltype(&zeCommandQueueGetFlags) get_flags_ =
      LZT_LOADER_FUNCTION(zeCommandQueueGetFlags);
  const decltype(&zeCommandQueueGetMode) get_mode_ =
      LZT_LOADER_FUNCTION(zeCommandQueueGetMode);
  const decltype(&zeCommandQueueGetPriority) get_priority_ =
      LZT_LOADER_FUNCTION(zeCommandQueueGetPriority);
  ze_command_queue_handle_t command_queue = nullptr;
};

LZT_TEST_F(
    CommandQueueGetDescriptorNegativeTests,
    GivenInvalidCommandQueueHandleWhenGettingFlagsThenInvalidNullHandleErrorIsReturned) {
  ze_command_queue_flags_t flags = 0;
  EXPECT_EQ(ZE_RESULT_ERROR_INVALID_NULL_HANDLE, get_flags_(nullptr, &flags));
}

LZT_TEST_F(
    CommandQueueGetDescriptorNegativeTests,
    GivenInvalidFlagsPointerWhenGettingFlagsThenInvalidNullPointerErrorIsReturned) {
  EXPECT_EQ(ZE_RESULT_ERROR_INVALID_NULL_POINTER,
            get_flags_(command_queue, nullptr));
}

LZT_TEST_F(
    CommandQueueGetDescriptorNegativeTests,
    GivenInvalidCommandQueueHandleWhenGettingModeThenInvalidNullHandleErrorIsReturned) {
  ze_command_queue_mode_t mode = ZE_COMMAND_QUEUE_MODE_DEFAULT;
  EXPECT_EQ(ZE_RESULT_ERROR_INVALID_NULL_HANDLE, get_mode_(nullptr, &mode));
}

LZT_TEST_F(
    CommandQueueGetDescriptorNegativeTests,
    GivenInvalidModePointerWhenGettingModeThenInvalidNullPointerErrorIsReturned) {
  EXPECT_EQ(ZE_RESULT_ERROR_INVALID_NULL_POINTER,
            get_mode_(command_queue, nullptr));
}

LZT_TEST_F(
    CommandQueueGetDescriptorNegativeTests,
    GivenInvalidCommandQueueHandleWhenGettingPriorityThenInvalidNullHandleErrorIsReturned) {
  ze_command_queue_priority_t priority = ZE_COMMAND_QUEUE_PRIORITY_NORMAL;
  EXPECT_EQ(ZE_RESULT_ERROR_INVALID_NULL_HANDLE,
            get_priority_(nullptr, &priority));
}

LZT_TEST_F(
    CommandQueueGetDescriptorNegativeTests,
    GivenInvalidPriorityPointerWhenGettingPriorityThenInvalidNullPointerErrorIsReturned) {
  EXPECT_EQ(ZE_RESULT_ERROR_INVALID_NULL_POINTER,
            get_priority_(command_queue, nullptr));
}

} // namespace

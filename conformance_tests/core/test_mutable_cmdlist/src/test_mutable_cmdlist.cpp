/*
 *
 * Copyright (C) 2024-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "gtest/gtest.h"

#include "utils/utils.hpp"
#include "test_harness/test_harness.hpp"
#include "logging/logging.hpp"

#include <level_zero/ze_api.h>
#include <cstring>

namespace lzt = level_zero_tests;

namespace {

using lzt::to_u32;

class zeMutableCommandListTests : public ::testing::Test {
protected:
  void SetUp() override {
    driver = lzt::get_default_driver();
    if (!lzt::check_if_extension_supported(driver,
                                           ZE_MUTABLE_COMMAND_LIST_EXP_NAME)) {
      GTEST_SKIP() << "Extension " << ZE_MUTABLE_COMMAND_LIST_EXP_NAME
                   << " not supported";
    };

    context = lzt::create_context(driver);
    device = lzt::get_default_device(driver);
    queue = lzt::create_command_queue(context, device);
    EXPECT_ZE_RESULT_SUCCESS(

        zeCommandListCreate(context, device, &cmdListDesc, &mutableCmdList));

    module = lzt::create_module(device, "test_mutable_cmdlist.spv");

    deviceProps.pNext = &mutableCmdListProps;
    EXPECT_ZE_RESULT_SUCCESS(zeDeviceGetProperties(device, &deviceProps));
    kernelArgumentsSupport = mutableCmdListProps.mutableCommandFlags &
                             ZE_MUTABLE_COMMAND_EXP_FLAG_KERNEL_ARGUMENTS;
    groupCountSupport = mutableCmdListProps.mutableCommandFlags &
                        ZE_MUTABLE_COMMAND_EXP_FLAG_GROUP_COUNT;
    groupSizeSupport = mutableCmdListProps.mutableCommandFlags &
                       ZE_MUTABLE_COMMAND_EXP_FLAG_GROUP_SIZE;
    globalOffsetSupport = mutableCmdListProps.mutableCommandFlags &
                          ZE_MUTABLE_COMMAND_EXP_FLAG_GLOBAL_OFFSET;
    signalEventSupport = mutableCmdListProps.mutableCommandFlags &
                         ZE_MUTABLE_COMMAND_EXP_FLAG_SIGNAL_EVENT;
    waitEventsSupport = mutableCmdListProps.mutableCommandFlags &
                        ZE_MUTABLE_COMMAND_EXP_FLAG_WAIT_EVENTS;
    kernelInstructionSupport = mutableCmdListProps.mutableCommandFlags &
                               ZE_MUTABLE_COMMAND_EXP_FLAG_KERNEL_INSTRUCTION;
  }

  void TearDown() override {
    if (mutableCmdList) {
      lzt::destroy_command_list(mutableCmdList);
      lzt::destroy_module(module);
      lzt::destroy_command_queue(queue);
      lzt::destroy_context(context);
    }
  }

  bool CheckExtensionSupport(ze_mutable_command_list_exp_version_t version) {
    auto driver_extension_properties = lzt::get_extension_properties(driver);
    for (auto &extension : driver_extension_properties) {
      if (strcmp(extension.name, ZE_MUTABLE_COMMAND_LIST_EXP_NAME) == 0) {
        if (to_u32(version) <= extension.version) {
          LOG_INFO << "Detected extension version "
                   << ZE_MAJOR_VERSION(extension.version) << "."
                   << ZE_MINOR_VERSION(extension.version)
                   << " is equal or higher than required.";
          return true;
        } else {
          LOG_ERROR << "Detected extension version "
                    << ZE_MAJOR_VERSION(extension.version) << "."
                    << ZE_MINOR_VERSION(extension.version)
                    << " is lower than required.";
          return false;
        }
        break;
      }
    }
    LOG_ERROR << "Required extension " << ZE_MUTABLE_COMMAND_LIST_EXP_NAME
              << " not found";
    return false;
  }

  ze_driver_handle_t driver = nullptr;
  ze_context_handle_t context = nullptr;
  ze_device_handle_t device = nullptr;
  ze_module_handle_t module = nullptr;

  ze_command_queue_handle_t queue = nullptr;
  ze_command_list_handle_t mutableCmdList = nullptr;
  ze_mutable_command_list_exp_desc_t mutableCmdListExpDesc{
      ZE_STRUCTURE_TYPE_MUTABLE_COMMAND_LIST_EXP_DESC, nullptr, 0};
  ze_command_list_desc_t cmdListDesc = {ZE_STRUCTURE_TYPE_COMMAND_LIST_DESC,
                                        &mutableCmdListExpDesc, 0};

  bool kernelArgumentsSupport = false;
  bool groupCountSupport = false;
  bool groupSizeSupport = false;
  bool globalOffsetSupport = false;
  bool signalEventSupport = false;
  bool waitEventsSupport = false;
  bool kernelInstructionSupport = false;

  ze_mutable_command_list_exp_properties_t mutableCmdListProps = {
      ZE_STRUCTURE_TYPE_MUTABLE_COMMAND_LIST_EXP_PROPERTIES, nullptr, 0, 0};
  ze_device_properties_t deviceProps = {ZE_STRUCTURE_TYPE_DEVICE_PROPERTIES};
  ze_mutable_commands_exp_desc_t mutableCmdDesc = {
      ZE_STRUCTURE_TYPE_MUTABLE_COMMANDS_EXP_DESC};
  ze_mutable_command_id_exp_desc_t commandIdDesc = {
      ZE_STRUCTURE_TYPE_MUTABLE_COMMAND_ID_EXP_DESC};
};

LZT_TEST_F(
    zeMutableCommandListTests,
    GivenMutationOfKernelArgumentsWhenCommandListIsClosedThenArgumentsWereReplaced) {
  if (!kernelArgumentsSupport) {
    GTEST_SKIP() << "ZE_MUTABLE_COMMAND_EXP_FLAG_KERNEL_ARGUMENTS not "
                    "supported";
  }

  const int32_t bufferSize = 16384;
  const int32_t initBufferVal = 1111;
  const int32_t mutatedBufferVal = 2222;
  const int32_t initAddVal = 3333;
  const int32_t mutatedAddVal = 4444;
  int32_t *initBuffer = reinterpret_cast<int32_t *>(
      lzt::allocate_host_memory(bufferSize * sizeof(int32_t)));
  int32_t *mutatedBuffer = reinterpret_cast<int32_t *>(
      lzt::allocate_host_memory(bufferSize * sizeof(int32_t)));
  for (size_t i = 0; i < bufferSize; i++) {
    initBuffer[i] = initBufferVal;
    mutatedBuffer[i] = mutatedBufferVal;
  }

  ze_kernel_handle_t addKernel = lzt::create_function(module, "addValue");

  uint32_t groupSizeX = 0;
  uint32_t groupSizeY = 0;
  uint32_t groupSizeZ = 0;
  lzt::suggest_group_size(addKernel, bufferSize, 1, 1, groupSizeX, groupSizeY,
                          groupSizeZ);
  lzt::set_group_size(addKernel, groupSizeX, groupSizeY, groupSizeZ);
  lzt::set_argument_value(addKernel, 0, sizeof(void *), &initBuffer);
  lzt::set_argument_value(addKernel, 1, sizeof(initAddVal), &initAddVal);

  uint64_t commandId = 0;
  commandIdDesc.flags = ZE_MUTABLE_COMMAND_EXP_FLAG_KERNEL_ARGUMENTS;
  EXPECT_ZE_RESULT_SUCCESS(zeCommandListGetNextCommandIdExp(
      mutableCmdList, &commandIdDesc, &commandId));

  ze_group_count_t groupCount{bufferSize / groupSizeX, 1, 1};
  lzt::append_launch_function(mutableCmdList, addKernel, &groupCount, nullptr,
                              0, nullptr);
  lzt::close_command_list(mutableCmdList);
  lzt::execute_command_lists(queue, 1, &mutableCmdList, nullptr);
  lzt::synchronize(queue, std::numeric_limits<uint64_t>::max());

  for (size_t i = 0; i < bufferSize; i++) {
    EXPECT_EQ(initBuffer[i], initBufferVal + initAddVal);
  }

  ze_mutable_kernel_argument_exp_desc_t mutateBufferKernelArg{
      ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXP_DESC};
  mutateBufferKernelArg.commandId = commandId;
  mutateBufferKernelArg.argIndex = 0;
  mutateBufferKernelArg.argSize = sizeof(int32_t *);
  mutateBufferKernelArg.pArgValue = &mutatedBuffer;
  ze_mutable_kernel_argument_exp_desc_t mutateScalarKernelArg{
      ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXP_DESC};
  mutateScalarKernelArg.pNext = &mutateBufferKernelArg;
  mutateScalarKernelArg.commandId = commandId;
  mutateScalarKernelArg.argIndex = 1;
  mutateScalarKernelArg.argSize = sizeof(mutatedAddVal);
  mutateScalarKernelArg.pArgValue = &mutatedAddVal;
  mutableCmdDesc.pNext = &mutateScalarKernelArg;
  EXPECT_ZE_RESULT_SUCCESS(
      zeCommandListUpdateMutableCommandsExp(mutableCmdList, &mutableCmdDesc));

  lzt::close_command_list(mutableCmdList);
  lzt::execute_command_lists(queue, 1, &mutableCmdList, nullptr);
  lzt::synchronize(queue, std::numeric_limits<uint64_t>::max());

  for (size_t i = 0; i < bufferSize; i++) {
    EXPECT_EQ(mutatedBuffer[i], mutatedBufferVal + mutatedAddVal);
  }

  lzt::free_memory(initBuffer);
  lzt::free_memory(mutatedBuffer);
  lzt::destroy_function(addKernel);
}

class zeMutableCommandListSLMTests
    : public zeMutableCommandListTests,
      public ::testing::WithParamInterface<
          std::tuple<uint32_t, uint32_t, uint32_t>> {};

LZT_TEST_P(
    zeMutableCommandListSLMTests,
    GivenMutationOfSLMKernelArgumentsWhenCommandListIsClosedThenArgumentsWereReplaced) {
  if (!kernelArgumentsSupport || !groupSizeSupport) {
    GTEST_SKIP() << "Not all required extensions are supported";
  }
  uint32_t group_size_x = std::get<0>(GetParam());
  uint32_t mutated_group_size_x = std::get<1>(GetParam());
  uint32_t group_count_x = std::get<2>(GetParam());

  uint32_t global_size = group_size_x * group_count_x;
  uint32_t mutated_global_size = mutated_group_size_x * group_count_x;

  uint32_t verify_value = 21u;
  uint32_t *output = reinterpret_cast<uint32_t *>(
      lzt::allocate_host_memory(global_size * sizeof(uint32_t)));
  std::memset(output, 0, global_size * sizeof(uint32_t));

  ze_kernel_handle_t slm_kernel =
      lzt::create_function(module, "test_slm_mutation");

  lzt::set_group_size(slm_kernel, group_size_x, 1, 1);
  lzt::set_argument_value(slm_kernel, 0, sizeof(void *), &output);
  lzt::set_argument_value(slm_kernel, 1, group_size_x * sizeof(uint32_t),
                          nullptr);
  lzt::set_argument_value(slm_kernel, 2, group_size_x * sizeof(uint32_t),
                          nullptr);
  lzt::set_argument_value(slm_kernel, 3, sizeof(uint32_t), &verify_value);

  uint64_t command_id = 0;
  commandIdDesc.flags = ZE_MUTABLE_COMMAND_EXP_FLAG_KERNEL_ARGUMENTS |
                        ZE_MUTABLE_COMMAND_EXP_FLAG_GROUP_SIZE;
  EXPECT_ZE_RESULT_SUCCESS(zeCommandListGetNextCommandIdExp(
      mutableCmdList, &commandIdDesc, &command_id));
  ze_group_count_t group_count{group_count_x, 1, 1};
  lzt::append_launch_function(mutableCmdList, slm_kernel, &group_count, nullptr,
                              0, nullptr);
  lzt::close_command_list(mutableCmdList);
  lzt::execute_command_lists(queue, 1, &mutableCmdList, nullptr);
  lzt::synchronize(queue, std::numeric_limits<uint64_t>::max());

  for (uint32_t i = 0; i < global_size; i++) {
    EXPECT_EQ(output[i], global_size + verify_value * 2);
  }

  lzt::free_memory(output);
  output = reinterpret_cast<uint32_t *>(
      lzt::allocate_host_memory(mutated_global_size * sizeof(uint32_t)));
  std::memset(output, 0, mutated_global_size * sizeof(uint32_t));

  ze_mutable_kernel_argument_exp_desc_t mutate_kernel_slm_arg_2 = {
      ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXP_DESC};
  mutate_kernel_slm_arg_2.commandId = command_id;
  mutate_kernel_slm_arg_2.argIndex = 2;
  mutate_kernel_slm_arg_2.argSize = mutated_group_size_x * sizeof(uint32_t);
  mutate_kernel_slm_arg_2.pArgValue = nullptr;
  ze_mutable_kernel_argument_exp_desc_t mutate_kernel_slm_arg_1 = {
      ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXP_DESC};
  mutate_kernel_slm_arg_1.commandId = command_id;
  mutate_kernel_slm_arg_1.argIndex = 1;
  mutate_kernel_slm_arg_1.argSize = mutated_group_size_x * sizeof(uint32_t);
  mutate_kernel_slm_arg_1.pArgValue = nullptr;
  mutate_kernel_slm_arg_1.pNext = &mutate_kernel_slm_arg_2;
  ze_mutable_group_size_exp_desc_t mutate_group_size_desc = {
      ZE_STRUCTURE_TYPE_MUTABLE_GROUP_SIZE_EXP_DESC};
  mutate_group_size_desc.commandId = command_id;
  mutate_group_size_desc.groupSizeX = mutated_group_size_x;
  mutate_group_size_desc.groupSizeY = 1;
  mutate_group_size_desc.groupSizeZ = 1;
  mutate_group_size_desc.pNext = &mutate_kernel_slm_arg_1;
  mutableCmdDesc.pNext = &mutate_group_size_desc;

  EXPECT_ZE_RESULT_SUCCESS(
      zeCommandListUpdateMutableCommandsExp(mutableCmdList, &mutableCmdDesc));

  lzt::close_command_list(mutableCmdList);
  lzt::execute_command_lists(queue, 1, &mutableCmdList, nullptr);
  lzt::synchronize(queue, std::numeric_limits<uint64_t>::max());

  for (uint32_t i = 0; i < mutated_global_size; i++) {
    EXPECT_EQ(output[i], mutated_global_size + verify_value * 2);
  }

  lzt::free_memory(output);
  lzt::destroy_function(slm_kernel);
}

INSTANTIATE_TEST_SUITE_P(MutableCommandListSLMTests,
                         zeMutableCommandListSLMTests,
                         ::testing::Combine(::testing::Values(1, 16, 32, 64),
                                            ::testing::Values(1, 16, 32, 64),
                                            ::testing::Values(1, 2)));

LZT_TEST_F(
    zeMutableCommandListTests,
    GivenMutationOfGroupCountWhenCommandListIsClosedThenGlobalWorkSizeIsUpdated) {
  if (!groupCountSupport) {
    GTEST_SKIP() << "ZE_MUTABLE_COMMAND_EXP_FLAG_GROUP_COUNT not "
                    "supported";
  }

  const int32_t bufferSizeX = 128;
  const int32_t bufferSizeY = 32;
  const int32_t bufferSizeZ = 8;
  const int32_t bufferSize = bufferSizeX * bufferSizeY * bufferSizeZ;
  const int32_t dimensions = 3;

  int32_t *inOutBuffer = reinterpret_cast<int32_t *>(
      lzt::allocate_host_memory(bufferSize * sizeof(int32_t)));
  for (size_t i = 0; i < bufferSize; i++) {
    inOutBuffer[i] = 0;
  }
  int32_t *globalSizesBuffer = reinterpret_cast<int32_t *>(
      lzt::allocate_host_memory(dimensions * sizeof(int32_t)));
  for (size_t i = 0; i < dimensions; i++) {
    globalSizesBuffer[i] = 0;
  }

  ze_kernel_handle_t testGlobalSizesKernel =
      lzt::create_function(module, "testGlobalSizes");

  uint32_t groupSizeX = 0;
  uint32_t groupSizeY = 0;
  uint32_t groupSizeZ = 0;
  lzt::suggest_group_size(testGlobalSizesKernel, bufferSizeX, bufferSizeY,
                          bufferSizeZ, groupSizeX, groupSizeY, groupSizeZ);
  lzt::set_group_size(testGlobalSizesKernel, groupSizeX, groupSizeY,
                      groupSizeZ);
  lzt::set_argument_value(testGlobalSizesKernel, 0, sizeof(void *),
                          &inOutBuffer);
  lzt::set_argument_value(testGlobalSizesKernel, 1, sizeof(void *),
                          &globalSizesBuffer);

  uint64_t commandId = 0;
  commandIdDesc.flags = ZE_MUTABLE_COMMAND_EXP_FLAG_GROUP_COUNT;
  EXPECT_ZE_RESULT_SUCCESS(zeCommandListGetNextCommandIdExp(
      mutableCmdList, &commandIdDesc, &commandId));

  ze_group_count_t groupCount{bufferSizeX / groupSizeX,
                              bufferSizeY / groupSizeY,
                              bufferSizeZ / groupSizeZ};
  lzt::append_launch_function(mutableCmdList, testGlobalSizesKernel,
                              &groupCount, nullptr, 0, nullptr);
  lzt::close_command_list(mutableCmdList);
  lzt::execute_command_lists(queue, 1, &mutableCmdList, nullptr);
  lzt::synchronize(queue, std::numeric_limits<uint64_t>::max());

  for (size_t i = 0; i < bufferSize; i++) {
    EXPECT_EQ(inOutBuffer[i], i);
  }
  EXPECT_EQ(globalSizesBuffer[0], bufferSizeX);
  EXPECT_EQ(globalSizesBuffer[1], bufferSizeY);
  EXPECT_EQ(globalSizesBuffer[2], bufferSizeZ);

  ze_group_count_t mutatedGroupCount{1, 1, 1};
  ze_mutable_group_count_exp_desc_t mutateGroupCount{
      ZE_STRUCTURE_TYPE_MUTABLE_GROUP_COUNT_EXP_DESC};
  mutateGroupCount.commandId = commandId;
  mutateGroupCount.pGroupCount = &mutatedGroupCount;
  mutableCmdDesc.pNext = &mutateGroupCount;
  EXPECT_ZE_RESULT_SUCCESS(
      zeCommandListUpdateMutableCommandsExp(mutableCmdList, &mutableCmdDesc));

  lzt::close_command_list(mutableCmdList);
  lzt::execute_command_lists(queue, 1, &mutableCmdList, nullptr);
  lzt::synchronize(queue, std::numeric_limits<uint64_t>::max());

  uint32_t smallerBufferSize = groupSizeX * groupSizeY * groupSizeZ;
  for (uint32_t i = 0U; i < smallerBufferSize; i++) {
    EXPECT_EQ(inOutBuffer[i], i + i);
  }
  for (uint32_t i = smallerBufferSize; i < bufferSize; i++) {
    EXPECT_EQ(inOutBuffer[i], i);
  }
  EXPECT_EQ(globalSizesBuffer[0], groupSizeX);
  EXPECT_EQ(globalSizesBuffer[1], groupSizeY);
  EXPECT_EQ(globalSizesBuffer[2], groupSizeZ);

  lzt::free_memory(inOutBuffer);
  lzt::free_memory(globalSizesBuffer);
  lzt::destroy_function(testGlobalSizesKernel);
}

LZT_TEST_F(
    zeMutableCommandListTests,
    GivenMutationOfGroupSizeWhenCommandListIsClosedThenLocalWorkSizeIsUpdated) {
  if (!groupSizeSupport) {
    GTEST_SKIP() << "ZE_MUTABLE_COMMAND_EXP_FLAG_GROUP_SIZE not "
                    "supported";
  }

  const uint32_t bufferSizeX = 128;
  const uint32_t bufferSizeY = 32;
  const uint32_t bufferSizeZ = 8;
  const uint32_t bufferSize = bufferSizeX * bufferSizeY * bufferSizeZ;
  const uint32_t dimensions = 3;

  int32_t *inOutBuffer = reinterpret_cast<int32_t *>(
      lzt::allocate_host_memory(bufferSize * sizeof(int32_t)));
  for (uint32_t i = 0U; i < bufferSize; i++) {
    inOutBuffer[i] = 0;
  }
  int32_t *localSizesBuffer = reinterpret_cast<int32_t *>(
      lzt::allocate_host_memory(dimensions * sizeof(int32_t)));
  for (uint32_t i = 0U; i < dimensions; i++) {
    localSizesBuffer[i] = 0;
  }

  ze_kernel_handle_t testLocalSizesKernel =
      lzt::create_function(module, "testLocalSizes");

  uint32_t groupSizeX = 0;
  uint32_t groupSizeY = 0;
  uint32_t groupSizeZ = 0;
  lzt::suggest_group_size(testLocalSizesKernel, bufferSizeX, bufferSizeY,
                          bufferSizeZ, groupSizeX, groupSizeY, groupSizeZ);
  lzt::set_group_size(testLocalSizesKernel, groupSizeX, groupSizeY, groupSizeZ);
  lzt::set_argument_value(testLocalSizesKernel, 0, sizeof(void *),
                          &inOutBuffer);
  lzt::set_argument_value(testLocalSizesKernel, 1, sizeof(void *),
                          &localSizesBuffer);

  uint64_t commandId = 0;
  commandIdDesc.flags = ZE_MUTABLE_COMMAND_EXP_FLAG_GROUP_SIZE;
  EXPECT_ZE_RESULT_SUCCESS(zeCommandListGetNextCommandIdExp(
      mutableCmdList, &commandIdDesc, &commandId));

  ze_group_count_t groupCount{bufferSizeX / groupSizeX,
                              bufferSizeY / groupSizeY,
                              bufferSizeZ / groupSizeZ};
  lzt::append_launch_function(mutableCmdList, testLocalSizesKernel, &groupCount,
                              nullptr, 0, nullptr);
  lzt::close_command_list(mutableCmdList);
  lzt::execute_command_lists(queue, 1, &mutableCmdList, nullptr);
  lzt::synchronize(queue, std::numeric_limits<uint64_t>::max());

  for (uint32_t i = 0U; i < bufferSize; i++) {
    EXPECT_EQ(inOutBuffer[i], i);
  }
  EXPECT_EQ(localSizesBuffer[0], groupSizeX);
  EXPECT_EQ(localSizesBuffer[1], groupSizeY);
  EXPECT_EQ(localSizesBuffer[2], groupSizeZ);

  ze_mutable_group_size_exp_desc_t mutateGroupSize = {
      ZE_STRUCTURE_TYPE_MUTABLE_GROUP_SIZE_EXP_DESC};
  mutateGroupSize.commandId = commandId;
  mutateGroupSize.groupSizeX = groupSizeX / 2;
  mutateGroupSize.groupSizeY = groupSizeY;
  mutateGroupSize.groupSizeZ = groupSizeZ;
  mutableCmdDesc.pNext = &mutateGroupSize;
  EXPECT_ZE_RESULT_SUCCESS(
      zeCommandListUpdateMutableCommandsExp(mutableCmdList, &mutableCmdDesc));

  lzt::close_command_list(mutableCmdList);
  lzt::execute_command_lists(queue, 1, &mutableCmdList, nullptr);
  lzt::synchronize(queue, std::numeric_limits<uint64_t>::max());

  for (uint32_t i = 0U; i < bufferSize / 2; i++) {
    EXPECT_EQ(inOutBuffer[i], i + i);
  }
  for (uint32_t i = bufferSize / 2; i < bufferSize; i++) {
    EXPECT_EQ(inOutBuffer[i], i);
  }
  EXPECT_EQ(localSizesBuffer[0], groupSizeX / 2);
  EXPECT_EQ(localSizesBuffer[1], groupSizeY);
  EXPECT_EQ(localSizesBuffer[2], groupSizeZ);

  lzt::free_memory(inOutBuffer);
  lzt::free_memory(localSizesBuffer);
  lzt::destroy_function(testLocalSizesKernel);
}

LZT_TEST_F(
    zeMutableCommandListTests,
    GivenMutationOfGlobalOffsetWhenCommandListIsClosedThenGlobalOffsetIsUpdated) {
  if (!globalOffsetSupport) {
    GTEST_SKIP() << "ZE_MUTABLE_COMMAND_EXP_FLAG_GLOBAL_OFFSET not "
                    "supported";
  }

  const uint32_t dimensions = 3;
  uint32_t *globalOffsetsBuffer = reinterpret_cast<uint32_t *>(
      lzt::allocate_host_memory(dimensions * sizeof(uint32_t)));
  for (uint32_t i = 0U; i < dimensions; i++) {
    globalOffsetsBuffer[i] = 0;
  }

  ze_kernel_handle_t testGlobalOffsetKernel =
      lzt::create_function(module, "testGlobalOffset");

  uint32_t offsetX = 1;
  uint32_t offsetY = 2;
  uint32_t offsetZ = 3;
  EXPECT_ZE_RESULT_SUCCESS(zeKernelSetGlobalOffsetExp(
      testGlobalOffsetKernel, offsetX, offsetY, offsetZ));
  lzt::set_group_size(testGlobalOffsetKernel, 1, 1, 1);
  lzt::set_argument_value(testGlobalOffsetKernel, 0, sizeof(void *),
                          &globalOffsetsBuffer);

  uint64_t commandId = 0;
  commandIdDesc.flags = ZE_MUTABLE_COMMAND_EXP_FLAG_GLOBAL_OFFSET;
  EXPECT_ZE_RESULT_SUCCESS(zeCommandListGetNextCommandIdExp(
      mutableCmdList, &commandIdDesc, &commandId));

  ze_group_count_t groupCount{1, 1, 1};
  lzt::append_launch_function(mutableCmdList, testGlobalOffsetKernel,
                              &groupCount, nullptr, 0, nullptr);
  lzt::close_command_list(mutableCmdList);
  lzt::execute_command_lists(queue, 1, &mutableCmdList, nullptr);
  lzt::synchronize(queue, std::numeric_limits<uint64_t>::max());

  EXPECT_EQ(globalOffsetsBuffer[0], offsetX);
  EXPECT_EQ(globalOffsetsBuffer[1], offsetY);
  EXPECT_EQ(globalOffsetsBuffer[2], offsetZ);

  uint32_t mutatedOffsetX = 4;
  uint32_t mutatedOffsetY = 5;
  uint32_t mutatedOffsetZ = 6;
  ze_mutable_global_offset_exp_desc_t mutateGlobalOffset = {
      ZE_STRUCTURE_TYPE_MUTABLE_GLOBAL_OFFSET_EXP_DESC};
  mutateGlobalOffset.commandId = commandId;
  mutateGlobalOffset.offsetX = mutatedOffsetX;
  mutateGlobalOffset.offsetY = mutatedOffsetY;
  mutateGlobalOffset.offsetZ = mutatedOffsetZ;
  mutableCmdDesc.pNext = &mutateGlobalOffset;
  EXPECT_ZE_RESULT_SUCCESS(
      zeCommandListUpdateMutableCommandsExp(mutableCmdList, &mutableCmdDesc));

  lzt::close_command_list(mutableCmdList);
  lzt::execute_command_lists(queue, 1, &mutableCmdList, nullptr);
  lzt::synchronize(queue, std::numeric_limits<uint64_t>::max());

  EXPECT_EQ(globalOffsetsBuffer[0], offsetX + mutatedOffsetX);
  EXPECT_EQ(globalOffsetsBuffer[1], offsetY + mutatedOffsetY);
  EXPECT_EQ(globalOffsetsBuffer[2], offsetZ + mutatedOffsetZ);

  lzt::free_memory(globalOffsetsBuffer);
  lzt::destroy_function(testGlobalOffsetKernel);
}

LZT_TEST_F(
    zeMutableCommandListTests,
    GivenMutationOfKernelInstructionWhenCommandListIsClosedThenKernelIsReplaced) {
  if (!CheckExtensionSupport(ZE_MUTABLE_COMMAND_LIST_EXP_VERSION_1_1) ||
      !kernelInstructionSupport) {
    GTEST_SKIP() << "ZE_MUTABLE_COMMAND_EXP_FLAG_KERNEL_INSTRUCTION not "
                    "supported";
  }
  const int32_t bufferSize = 16384;
  const int32_t initBufferVal = 1111;
  const int32_t scalarVal = 3333;
  int32_t *inOutBuffer = reinterpret_cast<int32_t *>(
      lzt::allocate_host_memory(bufferSize * sizeof(int32_t)));
  for (size_t i = 0; i < bufferSize; i++) {
    inOutBuffer[i] = initBufferVal;
  }
  uint32_t groupSizeX = 0;
  uint32_t groupSizeY = 0;
  uint32_t groupSizeZ = 0;

  ze_kernel_handle_t addKernel = lzt::create_function(module, "addValue");
  ze_kernel_handle_t mulKernel = lzt::create_function(module, "mulValue");
  std::vector<ze_kernel_handle_t> kernels{addKernel, mulKernel};

  lzt::suggest_group_size(addKernel, bufferSize, 1, 1, groupSizeX, groupSizeY,
                          groupSizeZ);
  lzt::set_group_size(addKernel, groupSizeX, groupSizeY, groupSizeZ);
  lzt::set_argument_value(addKernel, 0, sizeof(void *), &inOutBuffer);
  lzt::set_argument_value(addKernel, 1, sizeof(scalarVal), &scalarVal);

  uint64_t mutableKernelCommandId = 0;
  commandIdDesc.flags = ZE_MUTABLE_COMMAND_EXP_FLAG_KERNEL_ARGUMENTS |
                        ZE_MUTABLE_COMMAND_EXP_FLAG_GROUP_COUNT |
                        ZE_MUTABLE_COMMAND_EXP_FLAG_GROUP_SIZE |
                        ZE_MUTABLE_COMMAND_EXP_FLAG_KERNEL_INSTRUCTION;
  EXPECT_ZE_RESULT_SUCCESS(zeCommandListGetNextCommandIdWithKernelsExp(
      mutableCmdList, &commandIdDesc, to_u32(kernels.size()), kernels.data(),
      &mutableKernelCommandId));

  ze_group_count_t groupCount{bufferSize / groupSizeX, 1, 1};
  lzt::append_launch_function(mutableCmdList, addKernel, &groupCount, nullptr,
                              0, nullptr);
  lzt::close_command_list(mutableCmdList);
  lzt::execute_command_lists(queue, 1, &mutableCmdList, nullptr);
  lzt::synchronize(queue, std::numeric_limits<uint64_t>::max());

  for (size_t i = 0; i < bufferSize; i++) {
    EXPECT_EQ(inOutBuffer[i], initBufferVal + scalarVal);
  }

  // Mutate kernel
  EXPECT_ZE_RESULT_SUCCESS(zeCommandListUpdateMutableCommandKernelsExp(
      mutableCmdList, 1, &mutableKernelCommandId, &mulKernel));

  // Mutate all invalidated data
  ze_mutable_group_count_exp_desc_t mutateGroupCount{
      ZE_STRUCTURE_TYPE_MUTABLE_GROUP_COUNT_EXP_DESC};
  mutateGroupCount.commandId = mutableKernelCommandId;
  mutateGroupCount.pGroupCount = &groupCount;
  ze_mutable_group_size_exp_desc_t mutateGroupSize{
      ZE_STRUCTURE_TYPE_MUTABLE_GROUP_SIZE_EXP_DESC};
  mutateGroupSize.commandId = mutableKernelCommandId;
  mutateGroupSize.groupSizeX = groupSizeX;
  mutateGroupSize.groupSizeY = groupSizeY;
  mutateGroupSize.groupSizeZ = groupSizeZ;
  mutateGroupSize.pNext = &mutateGroupCount;
  ze_mutable_kernel_argument_exp_desc_t mutateBufferKernelArg{
      ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXP_DESC};
  mutateBufferKernelArg.commandId = mutableKernelCommandId;
  mutateBufferKernelArg.argIndex = 0;
  mutateBufferKernelArg.argSize = sizeof(void *);
  mutateBufferKernelArg.pArgValue = &inOutBuffer;
  mutateBufferKernelArg.pNext = &mutateGroupSize;
  ze_mutable_kernel_argument_exp_desc_t mutateScalarKernelArg{
      ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXP_DESC};
  mutateScalarKernelArg.commandId = mutableKernelCommandId;
  mutateScalarKernelArg.argIndex = 1;
  mutateScalarKernelArg.argSize = sizeof(scalarVal);
  mutateScalarKernelArg.pArgValue = &scalarVal;
  mutateScalarKernelArg.pNext = &mutateBufferKernelArg;
  mutableCmdDesc.pNext = &mutateScalarKernelArg;
  EXPECT_ZE_RESULT_SUCCESS(
      zeCommandListUpdateMutableCommandsExp(mutableCmdList, &mutableCmdDesc));

  lzt::close_command_list(mutableCmdList);
  lzt::execute_command_lists(queue, 1, &mutableCmdList, nullptr);
  lzt::synchronize(queue, std::numeric_limits<uint64_t>::max());

  for (size_t i = 0; i < bufferSize; i++) {
    EXPECT_EQ(inOutBuffer[i], (initBufferVal + scalarVal) * scalarVal);
  }
  lzt::free_memory(inOutBuffer);
  lzt::destroy_function(addKernel);
  lzt::destroy_function(mulKernel);
}

LZT_TEST_F(
    zeMutableCommandListTests,
    GivenMutationOfKernelInstructionWithSignalEventWhenCommandListIsClosedThenKernelIsReplacedAndEventRemainsUnchanged) {
  if (!CheckExtensionSupport(ZE_MUTABLE_COMMAND_LIST_EXP_VERSION_1_1) ||
      !kernelInstructionSupport) {
    GTEST_SKIP() << "ZE_MUTABLE_COMMAND_EXP_FLAG_KERNEL_INSTRUCTION not "
                    "supported";
  }
  const int32_t bufferSize = 16384;
  const int32_t initBufferVal = 1111;
  const int32_t scalarVal = 3333;
  int32_t *inOutBuffer = reinterpret_cast<int32_t *>(
      lzt::allocate_host_memory(bufferSize * sizeof(int32_t)));
  for (size_t i = 0; i < bufferSize; i++) {
    inOutBuffer[i] = initBufferVal;
  }

  lzt::zeEventPool eventPool;
  const uint32_t eventsNumber = 1;
  std::vector<ze_event_handle_t> events(eventsNumber, nullptr);
  eventPool.InitEventPool(context, eventsNumber,
                          ZE_EVENT_POOL_FLAG_HOST_VISIBLE);
  eventPool.create_events(events, eventsNumber);

  uint32_t groupSizeX = 0;
  uint32_t groupSizeY = 0;
  uint32_t groupSizeZ = 0;

  ze_kernel_handle_t addKernel = lzt::create_function(module, "addValue");
  ze_kernel_handle_t mulKernel = lzt::create_function(module, "mulValue");
  std::vector<ze_kernel_handle_t> kernels{addKernel, mulKernel};

  lzt::suggest_group_size(addKernel, bufferSize, 1, 1, groupSizeX, groupSizeY,
                          groupSizeZ);
  lzt::set_group_size(addKernel, groupSizeX, groupSizeY, groupSizeZ);
  lzt::set_argument_value(addKernel, 0, sizeof(void *), &inOutBuffer);
  lzt::set_argument_value(addKernel, 1, sizeof(scalarVal), &scalarVal);

  uint64_t mutableKernelCommandId = 0;
  commandIdDesc.flags = ZE_MUTABLE_COMMAND_EXP_FLAG_KERNEL_ARGUMENTS |
                        ZE_MUTABLE_COMMAND_EXP_FLAG_GROUP_COUNT |
                        ZE_MUTABLE_COMMAND_EXP_FLAG_GROUP_SIZE |
                        ZE_MUTABLE_COMMAND_EXP_FLAG_KERNEL_INSTRUCTION;
  EXPECT_ZE_RESULT_SUCCESS(zeCommandListGetNextCommandIdWithKernelsExp(
      mutableCmdList, &commandIdDesc, to_u32(kernels.size()), kernels.data(),
      &mutableKernelCommandId));

  ze_group_count_t groupCount{bufferSize / groupSizeX, 1, 1};
  lzt::append_launch_function(mutableCmdList, addKernel, &groupCount, events[0],
                              0, nullptr);
  lzt::close_command_list(mutableCmdList);
  lzt::execute_command_lists(queue, 1, &mutableCmdList, nullptr);
  lzt::synchronize(queue, std::numeric_limits<uint64_t>::max());

  EXPECT_ZE_RESULT_SUCCESS(zeEventQueryStatus(events[0]));
  for (size_t i = 0; i < bufferSize; i++) {
    EXPECT_EQ(inOutBuffer[i], initBufferVal + scalarVal);
  }
  EXPECT_ZE_RESULT_SUCCESS(zeEventHostReset(events[0]));
  EXPECT_EQ(ZE_RESULT_NOT_READY, zeEventQueryStatus(events[0]));

  // Mutate kernel
  EXPECT_ZE_RESULT_SUCCESS(zeCommandListUpdateMutableCommandKernelsExp(
      mutableCmdList, 1, &mutableKernelCommandId, &mulKernel));

  // Mutate all invalidated data
  ze_mutable_group_count_exp_desc_t mutateGroupCount{
      ZE_STRUCTURE_TYPE_MUTABLE_GROUP_COUNT_EXP_DESC};
  mutateGroupCount.commandId = mutableKernelCommandId;
  mutateGroupCount.pGroupCount = &groupCount;
  ze_mutable_group_size_exp_desc_t mutateGroupSize{
      ZE_STRUCTURE_TYPE_MUTABLE_GROUP_SIZE_EXP_DESC};
  mutateGroupSize.commandId = mutableKernelCommandId;
  mutateGroupSize.groupSizeX = groupSizeX;
  mutateGroupSize.groupSizeY = groupSizeY;
  mutateGroupSize.groupSizeZ = groupSizeZ;
  mutateGroupSize.pNext = &mutateGroupCount;
  ze_mutable_kernel_argument_exp_desc_t mutateBufferKernelArg{
      ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXP_DESC};
  mutateBufferKernelArg.commandId = mutableKernelCommandId;
  mutateBufferKernelArg.argIndex = 0;
  mutateBufferKernelArg.argSize = sizeof(void *);
  mutateBufferKernelArg.pArgValue = &inOutBuffer;
  mutateBufferKernelArg.pNext = &mutateGroupSize;
  ze_mutable_kernel_argument_exp_desc_t mutateScalarKernelArg{
      ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXP_DESC};
  mutateScalarKernelArg.commandId = mutableKernelCommandId;
  mutateScalarKernelArg.argIndex = 1;
  mutateScalarKernelArg.argSize = sizeof(scalarVal);
  mutateScalarKernelArg.pArgValue = &scalarVal;
  mutateScalarKernelArg.pNext = &mutateBufferKernelArg;
  mutableCmdDesc.pNext = &mutateScalarKernelArg;
  EXPECT_ZE_RESULT_SUCCESS(
      zeCommandListUpdateMutableCommandsExp(mutableCmdList, &mutableCmdDesc));

  lzt::close_command_list(mutableCmdList);
  lzt::execute_command_lists(queue, 1, &mutableCmdList, nullptr);
  lzt::synchronize(queue, std::numeric_limits<uint64_t>::max());
  EXPECT_ZE_RESULT_SUCCESS(zeEventQueryStatus(events[0]));
  for (size_t i = 0; i < bufferSize; i++) {
    EXPECT_EQ(inOutBuffer[i], (initBufferVal + scalarVal) * scalarVal);
  }
  eventPool.destroy_events(events);
  lzt::free_memory(inOutBuffer);
  lzt::destroy_function(addKernel);
  lzt::destroy_function(mulKernel);
}

LZT_TEST_F(
    zeMutableCommandListTests,
    GivenMutationOfKernelInstructionWithWaitListWhenCommandListIsClosedThenKernelIsReplacedAndWaitListRemainsUnchanged) {
  if (!CheckExtensionSupport(ZE_MUTABLE_COMMAND_LIST_EXP_VERSION_1_1) ||
      !kernelInstructionSupport) {
    GTEST_SKIP() << "ZE_MUTABLE_COMMAND_EXP_FLAG_KERNEL_INSTRUCTION not "
                    "supported";
  }
  const int32_t bufferSize = 16384;
  const int32_t initBufferVal = 123;
  const int32_t addVal = 456;
  const int32_t mulVal = 789;
  const int32_t subVal = 321;

  int32_t *inOutBuffer = reinterpret_cast<int32_t *>(
      lzt::allocate_host_memory(bufferSize * sizeof(int32_t)));
  for (size_t i = 0; i < bufferSize; i++) {
    inOutBuffer[i] = initBufferVal;
  }

  lzt::zeEventPool eventPool;
  const uint32_t eventsNumber = 2;
  std::vector<ze_event_handle_t> events(eventsNumber, nullptr);
  eventPool.InitEventPool(context, eventsNumber,
                          ZE_EVENT_POOL_FLAG_HOST_VISIBLE);
  eventPool.create_events(events, eventsNumber);

  uint32_t groupSizeX = 0;
  uint32_t groupSizeY = 0;
  uint32_t groupSizeZ = 0;

  ze_kernel_handle_t addKernel = lzt::create_function(module, "addValue");
  ze_kernel_handle_t mulKernel = lzt::create_function(module, "mulValue");
  ze_kernel_handle_t subKernel = lzt::create_function(module, "subValue");
  std::vector<ze_kernel_handle_t> kernels{addKernel, mulKernel, subKernel};

  lzt::suggest_group_size(addKernel, bufferSize, 1, 1, groupSizeX, groupSizeY,
                          groupSizeZ);
  lzt::set_group_size(addKernel, groupSizeX, groupSizeY, groupSizeZ);
  lzt::set_argument_value(addKernel, 0, sizeof(void *), &inOutBuffer);
  lzt::set_argument_value(addKernel, 1, sizeof(addVal), &addVal);
  ze_group_count_t groupCount{bufferSize / groupSizeX, 1, 1};
  EXPECT_ZE_RESULT_SUCCESS(zeEventHostSignal(events[0]));
  lzt::append_launch_function(mutableCmdList, addKernel, &groupCount, events[1],
                              0, nullptr);

  lzt::set_group_size(mulKernel, groupSizeX, groupSizeY, groupSizeZ);
  lzt::set_argument_value(mulKernel, 0, sizeof(void *), &inOutBuffer);
  lzt::set_argument_value(mulKernel, 1, sizeof(mulVal), &mulVal);

  uint64_t mutableKernelCommandId = 0;
  commandIdDesc.flags = ZE_MUTABLE_COMMAND_EXP_FLAG_KERNEL_ARGUMENTS |
                        ZE_MUTABLE_COMMAND_EXP_FLAG_GROUP_COUNT |
                        ZE_MUTABLE_COMMAND_EXP_FLAG_GROUP_SIZE |
                        ZE_MUTABLE_COMMAND_EXP_FLAG_KERNEL_INSTRUCTION;
  EXPECT_ZE_RESULT_SUCCESS(zeCommandListGetNextCommandIdWithKernelsExp(
      mutableCmdList, &commandIdDesc, to_u32(kernels.size()), kernels.data(),
      &mutableKernelCommandId));

  lzt::append_launch_function(mutableCmdList, mulKernel, &groupCount, nullptr,
                              2, events.data());
  lzt::close_command_list(mutableCmdList);
  lzt::execute_command_lists(queue, 1, &mutableCmdList, nullptr);
  lzt::synchronize(queue, std::numeric_limits<uint64_t>::max());

  EXPECT_ZE_RESULT_SUCCESS(zeEventQueryStatus(events[0]));
  const uint32_t firstResult = (initBufferVal + addVal) * mulVal;
  for (size_t i = 0; i < bufferSize; i++) {
    EXPECT_EQ(inOutBuffer[i], firstResult);
  }

  EXPECT_ZE_RESULT_SUCCESS(zeEventHostReset(events[1]));
  EXPECT_EQ(ZE_RESULT_NOT_READY, zeEventQueryStatus(events[1]));

  // Mutate kernel
  EXPECT_ZE_RESULT_SUCCESS(zeCommandListUpdateMutableCommandKernelsExp(
      mutableCmdList, 1, &mutableKernelCommandId, &subKernel));

  // Mutate all invalidated data
  ze_mutable_group_count_exp_desc_t mutateGroupCount{
      ZE_STRUCTURE_TYPE_MUTABLE_GROUP_COUNT_EXP_DESC};
  mutateGroupCount.commandId = mutableKernelCommandId;
  mutateGroupCount.pGroupCount = &groupCount;
  ze_mutable_group_size_exp_desc_t mutateGroupSize{
      ZE_STRUCTURE_TYPE_MUTABLE_GROUP_SIZE_EXP_DESC};
  mutateGroupSize.commandId = mutableKernelCommandId;
  mutateGroupSize.groupSizeX = groupSizeX;
  mutateGroupSize.groupSizeY = groupSizeY;
  mutateGroupSize.groupSizeZ = groupSizeZ;
  mutateGroupSize.pNext = &mutateGroupCount;
  ze_mutable_kernel_argument_exp_desc_t mutateBufferKernelArg{
      ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXP_DESC};
  mutateBufferKernelArg.commandId = mutableKernelCommandId;
  mutateBufferKernelArg.argIndex = 0;
  mutateBufferKernelArg.argSize = sizeof(void *);
  mutateBufferKernelArg.pArgValue = &inOutBuffer;
  mutateBufferKernelArg.pNext = &mutateGroupSize;
  ze_mutable_kernel_argument_exp_desc_t mutateScalarKernelArg{
      ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXP_DESC};
  mutateScalarKernelArg.commandId = mutableKernelCommandId;
  mutateScalarKernelArg.argIndex = 1;
  mutateScalarKernelArg.argSize = sizeof(subVal);
  mutateScalarKernelArg.pArgValue = &subVal;
  mutateScalarKernelArg.pNext = &mutateBufferKernelArg;
  mutableCmdDesc.pNext = &mutateScalarKernelArg;
  EXPECT_ZE_RESULT_SUCCESS(
      zeCommandListUpdateMutableCommandsExp(mutableCmdList, &mutableCmdDesc));

  lzt::close_command_list(mutableCmdList);
  lzt::execute_command_lists(queue, 1, &mutableCmdList, nullptr);
  lzt::synchronize(queue, std::numeric_limits<uint64_t>::max());
  EXPECT_ZE_RESULT_SUCCESS(zeEventQueryStatus(events[1]));
  const uint32_t secondResult = firstResult + addVal - subVal;
  for (size_t i = 0; i < bufferSize; i++) {
    EXPECT_EQ(inOutBuffer[i], secondResult);
  }
  eventPool.destroy_events(events);
  lzt::free_memory(inOutBuffer);
  lzt::destroy_function(addKernel);
  lzt::destroy_function(mulKernel);
  lzt::destroy_function(subKernel);
}

LZT_TEST_F(
    zeMutableCommandListTests,
    GivenMutationOfMultipleKernelInstructionsAndEventsWhenCommandListIsClosedThenEverythingIsUpdatedCorrectly) {
  if (!CheckExtensionSupport(ZE_MUTABLE_COMMAND_LIST_EXP_VERSION_1_1) ||
      !signalEventSupport || !waitEventsSupport || !kernelInstructionSupport) {
    GTEST_SKIP() << "ZE_MUTABLE_COMMAND_EXP_FLAG_KERNEL_INSTRUCTION not "
                    "supported";
  }
  const int32_t bufferSize = 16384;
  const int32_t initBufferVal = 100;
  const int32_t addVal = 20;
  const int32_t mulVal = 30;
  const int32_t subVal = 40;
  const int32_t divVal = 4;

  lzt::zeEventPool eventPool;
  const uint32_t eventsNumber = 4;
  std::vector<ze_event_handle_t> events(eventsNumber, nullptr);
  eventPool.InitEventPool(context, eventsNumber,
                          ZE_EVENT_POOL_FLAG_HOST_VISIBLE);
  eventPool.create_events(events, eventsNumber);

  int32_t *inOutBuffer1 = reinterpret_cast<int32_t *>(
      lzt::allocate_host_memory(bufferSize * sizeof(int32_t)));
  int32_t *inOutBuffer2 = reinterpret_cast<int32_t *>(
      lzt::allocate_host_memory(bufferSize * sizeof(int32_t)));
  for (size_t i = 0; i < bufferSize; i++) {
    inOutBuffer1[i] = initBufferVal;
    inOutBuffer2[i] = initBufferVal;
  }

  uint32_t groupSizeX = 0;
  uint32_t groupSizeY = 0;
  uint32_t groupSizeZ = 0;

  ze_kernel_handle_t addKernel = lzt::create_function(module, "addValue");
  ze_kernel_handle_t mulKernel = lzt::create_function(module, "mulValue");
  ze_kernel_handle_t subKernel = lzt::create_function(module, "subValue");
  ze_kernel_handle_t divKernel = lzt::create_function(module, "divValue");

  uint64_t kernelCommandId1 = 0;
  uint64_t kernelCommandId2 = 0;
  uint64_t kernelCommandId3 = 0;
  std::vector<ze_kernel_handle_t> kernels{addKernel, mulKernel, subKernel,
                                          divKernel};
  commandIdDesc.flags = ZE_MUTABLE_COMMAND_EXP_FLAG_KERNEL_ARGUMENTS |
                        ZE_MUTABLE_COMMAND_EXP_FLAG_GROUP_COUNT |
                        ZE_MUTABLE_COMMAND_EXP_FLAG_GROUP_SIZE |
                        ZE_MUTABLE_COMMAND_EXP_FLAG_SIGNAL_EVENT |
                        ZE_MUTABLE_COMMAND_EXP_FLAG_WAIT_EVENTS |
                        ZE_MUTABLE_COMMAND_EXP_FLAG_KERNEL_INSTRUCTION;

  lzt::suggest_group_size(addKernel, bufferSize, 1, 1, groupSizeX, groupSizeY,
                          groupSizeZ);
  ze_group_count_t groupCount{bufferSize / groupSizeX, 1, 1};

  // 1 addKernel
  lzt::set_group_size(addKernel, groupSizeX, groupSizeY, groupSizeZ);
  lzt::set_argument_value(addKernel, 0, sizeof(void *), &inOutBuffer1);
  lzt::set_argument_value(addKernel, 1, sizeof(addVal), &addVal);
  EXPECT_ZE_RESULT_SUCCESS(zeCommandListGetNextCommandIdWithKernelsExp(
      mutableCmdList, &commandIdDesc, to_u32(kernels.size()), kernels.data(),
      &kernelCommandId1));
  lzt::append_launch_function(mutableCmdList, addKernel, &groupCount, events[0],
                              0, nullptr);
  // 2 mulKernel
  lzt::set_group_size(mulKernel, groupSizeX, groupSizeY, groupSizeZ);
  lzt::set_argument_value(mulKernel, 0, sizeof(void *), &inOutBuffer1);
  lzt::set_argument_value(mulKernel, 1, sizeof(mulVal), &mulVal);

  EXPECT_ZE_RESULT_SUCCESS(zeCommandListGetNextCommandIdWithKernelsExp(
      mutableCmdList, &commandIdDesc, to_u32(kernels.size()), kernels.data(),
      &kernelCommandId2));
  lzt::append_launch_function(mutableCmdList, mulKernel, &groupCount, events[1],
                              1, &events[0]);
  // 3 subKernel
  lzt::set_group_size(subKernel, groupSizeX, groupSizeY, groupSizeZ);
  lzt::set_argument_value(subKernel, 0, sizeof(void *), &inOutBuffer1);
  lzt::set_argument_value(subKernel, 1, sizeof(subVal), &subVal);

  EXPECT_ZE_RESULT_SUCCESS(zeCommandListGetNextCommandIdWithKernelsExp(
      mutableCmdList, &commandIdDesc, to_u32(kernels.size()), kernels.data(),
      &kernelCommandId3));
  lzt::append_launch_function(mutableCmdList, subKernel, &groupCount, nullptr,
                              2, &events[0]);

  lzt::close_command_list(mutableCmdList);
  lzt::execute_command_lists(queue, 1, &mutableCmdList, nullptr);
  lzt::synchronize(queue, std::numeric_limits<uint64_t>::max());

  EXPECT_ZE_RESULT_SUCCESS(zeEventQueryStatus(events[0]));
  EXPECT_ZE_RESULT_SUCCESS(zeEventQueryStatus(events[1]));
  EXPECT_ZE_RESULT_SUCCESS(zeEventHostReset(events[0]));
  EXPECT_ZE_RESULT_SUCCESS(zeEventHostReset(events[1]));
  const uint32_t firstResult = ((initBufferVal + addVal) * mulVal) - subVal;
  for (size_t i = 0; i < bufferSize; i++) {
    EXPECT_EQ(inOutBuffer1[i], firstResult);
  }

  // Update events
  EXPECT_ZE_RESULT_SUCCESS(zeCommandListUpdateMutableCommandSignalEventExp(
      mutableCmdList, kernelCommandId1, events[2]));
  EXPECT_ZE_RESULT_SUCCESS(zeCommandListUpdateMutableCommandSignalEventExp(
      mutableCmdList, kernelCommandId2, events[3]));
  EXPECT_ZE_RESULT_SUCCESS(zeCommandListUpdateMutableCommandWaitEventsExp(
      mutableCmdList, kernelCommandId2, 1, &events[2]));
  EXPECT_ZE_RESULT_SUCCESS(zeCommandListUpdateMutableCommandWaitEventsExp(
      mutableCmdList, kernelCommandId3, 2, &events[2]));

  // Change kernels sequence from add, mul, sub to mul, sub, div
  std::vector<uint64_t> commandIds{kernelCommandId1, kernelCommandId2,
                                   kernelCommandId3};
  std::vector<ze_kernel_handle_t> newSequenceOfKenrels{mulKernel, subKernel,
                                                       divKernel};

  EXPECT_ZE_RESULT_SUCCESS(zeCommandListUpdateMutableCommandKernelsExp(
      mutableCmdList, 3, commandIds.data(), newSequenceOfKenrels.data()));

  // Mutate invalidated data for kernel 1
  ze_mutable_group_count_exp_desc_t mutateGroupCount{
      ZE_STRUCTURE_TYPE_MUTABLE_GROUP_COUNT_EXP_DESC};
  mutateGroupCount.commandId = kernelCommandId1;
  mutateGroupCount.pGroupCount = &groupCount;
  ze_mutable_group_size_exp_desc_t mutateGroupSize{
      ZE_STRUCTURE_TYPE_MUTABLE_GROUP_SIZE_EXP_DESC};
  mutateGroupSize.commandId = kernelCommandId1;
  mutateGroupSize.groupSizeX = groupSizeX;
  mutateGroupSize.groupSizeY = groupSizeY;
  mutateGroupSize.groupSizeZ = groupSizeZ;
  mutateGroupSize.pNext = &mutateGroupCount;
  ze_mutable_kernel_argument_exp_desc_t mutateBufferKernelArg{
      ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXP_DESC};
  mutateBufferKernelArg.commandId = kernelCommandId1;
  mutateBufferKernelArg.argIndex = 0;
  mutateBufferKernelArg.argSize = sizeof(void *);
  mutateBufferKernelArg.pArgValue = &inOutBuffer2;
  mutateBufferKernelArg.pNext = &mutateGroupSize;
  ze_mutable_kernel_argument_exp_desc_t mutateScalarKernelArg{
      ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXP_DESC};
  mutateScalarKernelArg.commandId = kernelCommandId1;
  mutateScalarKernelArg.argIndex = 1;
  mutateScalarKernelArg.argSize = sizeof(mulVal);
  mutateScalarKernelArg.pArgValue = &mulVal;
  mutateScalarKernelArg.pNext = &mutateBufferKernelArg;

  // Mutate invalidated data for kernel 2
  ze_mutable_group_count_exp_desc_t mutateGroupCount2{
      ZE_STRUCTURE_TYPE_MUTABLE_GROUP_COUNT_EXP_DESC};
  mutateGroupCount2.commandId = kernelCommandId2;
  mutateGroupCount2.pGroupCount = &groupCount;
  mutateGroupCount2.pNext = &mutateScalarKernelArg;
  ze_mutable_group_size_exp_desc_t mutateGroupSize2{
      ZE_STRUCTURE_TYPE_MUTABLE_GROUP_SIZE_EXP_DESC};
  mutateGroupSize2.commandId = kernelCommandId2;
  mutateGroupSize2.groupSizeX = groupSizeX;
  mutateGroupSize2.groupSizeY = groupSizeY;
  mutateGroupSize2.groupSizeZ = groupSizeZ;
  mutateGroupSize2.pNext = &mutateGroupCount2;
  ze_mutable_kernel_argument_exp_desc_t mutateBufferKernelArg2{
      ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXP_DESC};
  mutateBufferKernelArg2.commandId = kernelCommandId2;
  mutateBufferKernelArg2.argIndex = 0;
  mutateBufferKernelArg2.argSize = sizeof(void *);
  mutateBufferKernelArg2.pArgValue = &inOutBuffer2;
  mutateBufferKernelArg2.pNext = &mutateGroupSize2;
  ze_mutable_kernel_argument_exp_desc_t mutateScalarKernelArg2{
      ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXP_DESC};
  mutateScalarKernelArg2.commandId = kernelCommandId2;
  mutateScalarKernelArg2.argIndex = 1;
  mutateScalarKernelArg2.argSize = sizeof(subVal);
  mutateScalarKernelArg2.pArgValue = &subVal;
  mutateScalarKernelArg2.pNext = &mutateBufferKernelArg2;

  // Mutate invalidated data for kernel 3
  ze_mutable_group_count_exp_desc_t mutateGroupCount3{
      ZE_STRUCTURE_TYPE_MUTABLE_GROUP_COUNT_EXP_DESC};
  mutateGroupCount3.commandId = kernelCommandId3;
  mutateGroupCount3.pGroupCount = &groupCount;
  mutateGroupCount3.pNext = &mutateScalarKernelArg2;
  ze_mutable_group_size_exp_desc_t mutateGroupSize3{
      ZE_STRUCTURE_TYPE_MUTABLE_GROUP_SIZE_EXP_DESC};
  mutateGroupSize3.commandId = kernelCommandId3;
  mutateGroupSize3.groupSizeX = groupSizeX;
  mutateGroupSize3.groupSizeY = groupSizeY;
  mutateGroupSize3.groupSizeZ = groupSizeZ;
  mutateGroupSize3.pNext = &mutateGroupCount3;
  ze_mutable_kernel_argument_exp_desc_t mutateBufferKernelArg3{
      ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXP_DESC};
  mutateBufferKernelArg3.commandId = kernelCommandId3;
  mutateBufferKernelArg3.argIndex = 0;
  mutateBufferKernelArg3.argSize = sizeof(void *);
  mutateBufferKernelArg3.pArgValue = &inOutBuffer2;
  mutateBufferKernelArg3.pNext = &mutateGroupSize3;
  ze_mutable_kernel_argument_exp_desc_t mutateScalarKernelArg3{
      ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXP_DESC};
  mutateScalarKernelArg3.commandId = kernelCommandId3;
  mutateScalarKernelArg3.argIndex = 1;
  mutateScalarKernelArg3.argSize = sizeof(divVal);
  mutateScalarKernelArg3.pArgValue = &divVal;
  mutateScalarKernelArg3.pNext = &mutateBufferKernelArg3;

  mutableCmdDesc.pNext = &mutateScalarKernelArg3;
  EXPECT_ZE_RESULT_SUCCESS(
      zeCommandListUpdateMutableCommandsExp(mutableCmdList, &mutableCmdDesc));

  lzt::close_command_list(mutableCmdList);
  lzt::execute_command_lists(queue, 1, &mutableCmdList, nullptr);
  lzt::synchronize(queue, std::numeric_limits<uint64_t>::max());

  EXPECT_EQ(ZE_RESULT_NOT_READY, zeEventQueryStatus(events[0]));
  EXPECT_EQ(ZE_RESULT_NOT_READY, zeEventQueryStatus(events[1]));
  EXPECT_ZE_RESULT_SUCCESS(zeEventQueryStatus(events[2]));
  EXPECT_ZE_RESULT_SUCCESS(zeEventQueryStatus(events[3]));
  const uint32_t secondResult = ((initBufferVal * mulVal) - subVal) / divVal;
  for (size_t i = 0; i < bufferSize; i++) {
    EXPECT_EQ(inOutBuffer2[i], secondResult);
  }

  eventPool.destroy_events(events);
  lzt::free_memory(inOutBuffer1);
  lzt::free_memory(inOutBuffer2);
  lzt::destroy_function(addKernel);
  lzt::destroy_function(mulKernel);
  lzt::destroy_function(subKernel);
  lzt::destroy_function(divKernel);
}

class zeMutableCommandListTestsEvents
    : public zeMutableCommandListTests,
      public ::testing::WithParamInterface<ze_event_pool_flags_t> {
protected:
  ze_event_pool_flags_t eventPoolFlags{};
  zeMutableCommandListTestsEvents() : eventPoolFlags(GetParam()) {}

  bool isTimestampEvent(ze_event_pool_flags_t flags) {
    return flags & ZE_EVENT_POOL_FLAG_KERNEL_TIMESTAMP ||
           flags & ZE_EVENT_POOL_FLAG_KERNEL_MAPPED_TIMESTAMP;
  }
  void verifyKernelTimestamp(ze_event_handle_t eventHandle) {
    ze_kernel_timestamp_result_t kernelTimestamp{};
    EXPECT_ZE_RESULT_SUCCESS(
        zeEventQueryKernelTimestamp(eventHandle, &kernelTimestamp));
    EXPECT_GT(kernelTimestamp.context.kernelEnd,
              kernelTimestamp.context.kernelStart);
  }
};

LZT_TEST_P(
    zeMutableCommandListTestsEvents,
    GivenMutationOfSignalEventWhenCommandListIsClosedThenSignalEventIsReplaced) {
  if (!signalEventSupport) {
    GTEST_SKIP() << "ZE_MUTABLE_COMMAND_EXP_FLAG_SIGNAL_EVENT not "
                    "supported";
  }

  const int32_t bufferSize = 16384;
  const int32_t initBufferVal = 1;
  const int32_t addVal = 2;
  int32_t *inOutBuffer = reinterpret_cast<int32_t *>(
      lzt::allocate_host_memory(bufferSize * sizeof(int32_t)));
  for (size_t i = 0; i < bufferSize; i++) {
    inOutBuffer[i] = initBufferVal;
  }

  ze_kernel_handle_t addKernel = lzt::create_function(module, "addValue");

  uint32_t groupSizeX = 0;
  uint32_t groupSizeY = 0;
  uint32_t groupSizeZ = 0;
  lzt::suggest_group_size(addKernel, bufferSize, 1, 1, groupSizeX, groupSizeY,
                          groupSizeZ);
  lzt::set_group_size(addKernel, groupSizeX, groupSizeY, groupSizeZ);
  lzt::set_argument_value(addKernel, 0, sizeof(void *), &inOutBuffer);
  lzt::set_argument_value(addKernel, 1, sizeof(addVal), &addVal);

  lzt::zeEventPool eventPool;
  const uint32_t eventsNumber = 2;
  std::vector<ze_event_handle_t> events(eventsNumber, nullptr);
  eventPool.InitEventPool(context, eventsNumber, eventPoolFlags);
  eventPool.create_events(events, eventsNumber);

  uint64_t commandId = 0;
  commandIdDesc.flags = ZE_MUTABLE_COMMAND_EXP_FLAG_SIGNAL_EVENT;
  EXPECT_ZE_RESULT_SUCCESS(zeCommandListGetNextCommandIdExp(
      mutableCmdList, &commandIdDesc, &commandId));

  ze_group_count_t groupCount{bufferSize / groupSizeX, 1, 1};
  lzt::append_launch_function(mutableCmdList, addKernel, &groupCount, events[0],
                              0, nullptr);
  lzt::close_command_list(mutableCmdList);
  lzt::execute_command_lists(queue, 1, &mutableCmdList, nullptr);
  lzt::synchronize(queue, std::numeric_limits<uint64_t>::max());

  EXPECT_ZE_RESULT_SUCCESS(zeEventQueryStatus(events[0]));
  EXPECT_EQ(ZE_RESULT_NOT_READY, zeEventQueryStatus(events[1]));
  if (isTimestampEvent(eventPoolFlags)) {
    verifyKernelTimestamp(events[0]);
  }
  for (size_t i = 0; i < bufferSize; i++) {
    EXPECT_EQ(inOutBuffer[i], initBufferVal + addVal);
  }

  for (size_t i = 0; i < events.size(); i++) {
    EXPECT_ZE_RESULT_SUCCESS(zeEventHostReset(events[i]));
  }

  EXPECT_ZE_RESULT_SUCCESS(zeCommandListUpdateMutableCommandSignalEventExp(
      mutableCmdList, commandId, events[1]));

  lzt::close_command_list(mutableCmdList);
  lzt::execute_command_lists(queue, 1, &mutableCmdList, nullptr);
  lzt::synchronize(queue, std::numeric_limits<uint64_t>::max());

  EXPECT_EQ(ZE_RESULT_NOT_READY, zeEventQueryStatus(events[0]));
  EXPECT_ZE_RESULT_SUCCESS(zeEventQueryStatus(events[1]));
  if (isTimestampEvent(eventPoolFlags)) {
    verifyKernelTimestamp(events[1]);
  }
  for (size_t i = 0; i < bufferSize; i++) {
    EXPECT_EQ(inOutBuffer[i], initBufferVal + addVal + addVal);
  }

  lzt::free_memory(inOutBuffer);
  eventPool.destroy_events(events);
  lzt::destroy_function(addKernel);
}

LZT_TEST_P(
    zeMutableCommandListTestsEvents,
    GivenMutationOfWaitListToNullPointerWhenCommandListIsClosedThenWaitListIsRemoved) {
  if (!waitEventsSupport) {
    GTEST_SKIP() << "ZE_MUTABLE_COMMAND_EXP_FLAG_WAIT_EVENTS not "
                    "supported";
  }

  const int32_t bufferSize = 16384;
  const int32_t initBufferVal = 1;
  const int32_t addVal = 2;
  int32_t *inOutBuffer = reinterpret_cast<int32_t *>(
      lzt::allocate_host_memory(bufferSize * sizeof(int32_t)));
  for (size_t i = 0; i < bufferSize; i++) {
    inOutBuffer[i] = initBufferVal;
  }

  ze_kernel_handle_t addKernel = lzt::create_function(module, "addValue");

  uint32_t groupSizeX = 0;
  uint32_t groupSizeY = 0;
  uint32_t groupSizeZ = 0;
  lzt::suggest_group_size(addKernel, bufferSize, 1, 1, groupSizeX, groupSizeY,
                          groupSizeZ);
  lzt::set_group_size(addKernel, groupSizeX, groupSizeY, groupSizeZ);
  lzt::set_argument_value(addKernel, 0, sizeof(void *), &inOutBuffer);
  lzt::set_argument_value(addKernel, 1, sizeof(addVal), &addVal);

  const int32_t eventsNumber = 3;
  lzt::zeEventPool eventPool;
  std::vector<ze_event_handle_t> events(eventsNumber, nullptr);
  eventPool.InitEventPool(context, eventsNumber, eventPoolFlags);
  eventPool.create_events(events, eventsNumber);

  ze_group_count_t groupCount{bufferSize / groupSizeX, 1, 1};
  for (size_t i = 0; i < events.size(); i++) {
    EXPECT_ZE_RESULT_SUCCESS(zeEventHostSignal(events[i]));
  }

  uint64_t commandId = 0;
  commandIdDesc.flags = ZE_MUTABLE_COMMAND_EXP_FLAG_WAIT_EVENTS;
  EXPECT_ZE_RESULT_SUCCESS(zeCommandListGetNextCommandIdExp(
      mutableCmdList, &commandIdDesc, &commandId));
  lzt::append_launch_function(mutableCmdList, addKernel, &groupCount, nullptr,
                              eventsNumber, &events[0]);
  lzt::close_command_list(mutableCmdList);
  lzt::execute_command_lists(queue, 1, &mutableCmdList, nullptr);
  lzt::synchronize(queue, std::numeric_limits<uint64_t>::max());

  for (size_t i = 0; i < bufferSize; i++) {
    EXPECT_EQ(inOutBuffer[i], initBufferVal + addVal);
  }
  for (size_t i = 0; i < events.size(); i++) {
    EXPECT_ZE_RESULT_SUCCESS(zeEventHostReset(events[i]));
  }

  std::vector<ze_event_handle_t> nullEvents(eventsNumber, nullptr);
  EXPECT_ZE_RESULT_SUCCESS(zeCommandListUpdateMutableCommandWaitEventsExp(
      mutableCmdList, commandId, 3, &nullEvents[0]));

  lzt::close_command_list(mutableCmdList);
  lzt::execute_command_lists(queue, 1, &mutableCmdList, nullptr);
  lzt::synchronize(queue, std::numeric_limits<uint64_t>::max());
  for (size_t i = 0; i < events.size(); i++) {
    EXPECT_EQ(ZE_RESULT_NOT_READY, zeEventQueryStatus(events[i]));
  }
  for (size_t i = 0; i < bufferSize; i++) {
    EXPECT_EQ(inOutBuffer[i], initBufferVal + addVal + addVal);
  }

  eventPool.destroy_events(events);
  lzt::free_memory(inOutBuffer);
  lzt::destroy_function(addKernel);
}

LZT_TEST_P(
    zeMutableCommandListTestsEvents,
    GivenMutationOfWaitListWithEventWhenCommandListIsClosedThenSignalEventInWaitListIsReplaced) {
  if (!waitEventsSupport) {
    GTEST_SKIP() << "ZE_MUTABLE_COMMAND_EXP_FLAG_WAIT_EVENTS not "
                    "supported";
  }

  const int32_t bufferSize = 16384;
  const int32_t initBufferVal = 1;
  const int32_t addVal = 2;
  const int32_t mulVal = 5;
  int32_t *inOutAddBuffer = reinterpret_cast<int32_t *>(
      lzt::allocate_host_memory(bufferSize * sizeof(int32_t)));
  int32_t *inOutMulBuffer = reinterpret_cast<int32_t *>(
      lzt::allocate_host_memory(bufferSize * sizeof(int32_t)));
  for (size_t i = 0; i < bufferSize; i++) {
    inOutAddBuffer[i] = initBufferVal;
    inOutMulBuffer[i] = initBufferVal;
  }

  ze_kernel_handle_t addKernel = lzt::create_function(module, "addValue");
  ze_kernel_handle_t mulKernel = lzt::create_function(module, "mulValue");

  uint32_t groupSizeX = 0;
  uint32_t groupSizeY = 0;
  uint32_t groupSizeZ = 0;
  lzt::suggest_group_size(addKernel, bufferSize, 1, 1, groupSizeX, groupSizeY,
                          groupSizeZ);
  lzt::set_group_size(addKernel, groupSizeX, groupSizeY, groupSizeZ);
  lzt::set_argument_value(addKernel, 0, sizeof(void *), &inOutAddBuffer);
  lzt::set_argument_value(addKernel, 1, sizeof(addVal), &addVal);

  lzt::suggest_group_size(mulKernel, bufferSize, 1, 1, groupSizeX, groupSizeY,
                          groupSizeZ);
  lzt::set_group_size(mulKernel, groupSizeX, groupSizeY, groupSizeZ);
  lzt::set_argument_value(mulKernel, 0, sizeof(void *), &inOutMulBuffer);
  lzt::set_argument_value(mulKernel, 1, sizeof(mulVal), &mulVal);

  const int32_t eventsNumber = 3;
  lzt::zeEventPool eventPool;
  std::vector<ze_event_handle_t> events(eventsNumber, nullptr);
  eventPool.InitEventPool(context, eventsNumber, eventPoolFlags);
  eventPool.create_events(events, eventsNumber);

  ze_group_count_t groupCount{bufferSize / groupSizeX, 1, 1};

  EXPECT_ZE_RESULT_SUCCESS(
      zeEventHostSignal(events[0])); // signal event 0 manually
  lzt::append_launch_function(mutableCmdList, addKernel, &groupCount,
                              events[2], // kernel event 2
                              0, nullptr);
  lzt::append_launch_function(mutableCmdList, mulKernel, &groupCount,
                              events[1], // kernel event 1
                              0, nullptr);
  uint64_t commandId = 0;
  commandIdDesc.flags = ZE_MUTABLE_COMMAND_EXP_FLAG_WAIT_EVENTS;
  EXPECT_ZE_RESULT_SUCCESS(zeCommandListGetNextCommandIdExp(
      mutableCmdList, &commandIdDesc, &commandId));
  lzt::append_launch_function(mutableCmdList, mulKernel, &groupCount, nullptr,
                              2, &events[0]); // wait for 0 and 1
  lzt::close_command_list(mutableCmdList);
  lzt::execute_command_lists(queue, 1, &mutableCmdList, nullptr);
  lzt::synchronize(queue, std::numeric_limits<uint64_t>::max());

  for (size_t i = 0; i < events.size(); i++) {
    EXPECT_ZE_RESULT_SUCCESS(zeEventQueryStatus(events[i]));
  }

  int32_t addResult = initBufferVal + addVal;
  int32_t mulResult = initBufferVal * mulVal * mulVal;
  for (size_t i = 0; i < bufferSize; i++) {
    EXPECT_EQ(inOutAddBuffer[i], addResult);
    EXPECT_EQ(inOutMulBuffer[i], mulResult);
  }

  for (size_t i = 0; i < events.size(); i++) {
    EXPECT_ZE_RESULT_SUCCESS(zeEventHostReset(events[i])); // reset all events
  }

  EXPECT_ZE_RESULT_SUCCESS(zeCommandListUpdateMutableCommandWaitEventsExp(
      mutableCmdList, commandId, 2,
      &events[1])); // wait for 1 and 2 instead

  lzt::close_command_list(mutableCmdList);
  lzt::execute_command_lists(queue, 1, &mutableCmdList, nullptr);
  lzt::synchronize(queue, std::numeric_limits<uint64_t>::max());

  EXPECT_EQ(ZE_RESULT_NOT_READY, zeEventQueryStatus(events[0]));
  EXPECT_ZE_RESULT_SUCCESS(zeEventQueryStatus(events[1]));
  EXPECT_ZE_RESULT_SUCCESS(zeEventQueryStatus(events[2]));
  for (size_t i = 0; i < bufferSize; i++) {
    EXPECT_EQ(inOutAddBuffer[i], addResult + addVal);
    EXPECT_EQ(inOutMulBuffer[i], mulResult * mulVal * mulVal);
  }

  lzt::free_memory(inOutAddBuffer);
  lzt::free_memory(inOutMulBuffer);
  eventPool.destroy_events(events);
  lzt::destroy_function(addKernel);
  lzt::destroy_function(mulKernel);
}

LZT_TEST_F(
    zeMutableCommandListTests,
    GivenMutationOfMultipleKernelCapabilitiesAndEventsWhenCommandListIsClosedThenEverythingIsUpdatedCorrectly) {
  if (!CheckExtensionSupport(ZE_MUTABLE_COMMAND_LIST_EXP_VERSION_1_1) ||
      !signalEventSupport || !waitEventsSupport || !kernelInstructionSupport ||
      !globalOffsetSupport || !groupCountSupport || !groupSizeSupport ||
      !kernelArgumentsSupport) {
    GTEST_SKIP() << "Not all required extensions are supported";
  }

  const int32_t buffer_size = 16384;
  const int32_t init_buffer_val = 100;
  const int32_t add_val = 20;
  const int32_t mul_val = 30;
  const int32_t sub_val = 40;
  const int32_t div_val = 4;
  const int32_t global_offset_x = 5;
  const int32_t mutated_global_offset_x = 5;
  const int32_t mutated_mul_val = 60;
  const int32_t mutated_sub_val = 80;
  const int32_t part_of_buffer_to_fill_1 = 2;
  const int32_t part_of_buffer_to_fill_2 = 8;

  lzt::zeEventPool event_pool;
  const uint32_t events_number = 4;
  std::vector<ze_event_handle_t> events(events_number, nullptr);
  event_pool.InitEventPool(context, events_number,
                           ZE_EVENT_POOL_FLAG_HOST_VISIBLE);
  event_pool.create_events(events, events_number);

  int32_t *in_out_buffer_1 = reinterpret_cast<int32_t *>(
      lzt::allocate_host_memory(buffer_size * sizeof(int32_t)));
  int32_t *in_out_buffer_2 = reinterpret_cast<int32_t *>(
      lzt::allocate_host_memory(buffer_size * sizeof(int32_t)));
  for (size_t i = 0; i < buffer_size; i++) {
    in_out_buffer_1[i] = init_buffer_val;
    in_out_buffer_2[i] = init_buffer_val;
  }

  uint32_t group_size_x = 0;
  uint32_t group_size_y = 0;
  uint32_t group_size_z = 0;

  ze_kernel_handle_t add_kernel = lzt::create_function(module, "addValue");
  ze_kernel_handle_t mul_kernel = lzt::create_function(module, "mulValue");
  ze_kernel_handle_t sub_kernel = lzt::create_function(module, "subValue");
  ze_kernel_handle_t div_kernel = lzt::create_function(module, "divValue");

  uint64_t kernel_command_id_1 = 0;
  uint64_t kernel_command_id_2 = 0;
  uint64_t kernel_command_id_3 = 0;
  std::vector<ze_kernel_handle_t> kernels{add_kernel, mul_kernel, sub_kernel,
                                          div_kernel};
  commandIdDesc.flags = ZE_MUTABLE_COMMAND_EXP_FLAG_KERNEL_ARGUMENTS |
                        ZE_MUTABLE_COMMAND_EXP_FLAG_GROUP_COUNT |
                        ZE_MUTABLE_COMMAND_EXP_FLAG_GROUP_SIZE |
                        ZE_MUTABLE_COMMAND_EXP_FLAG_SIGNAL_EVENT |
                        ZE_MUTABLE_COMMAND_EXP_FLAG_WAIT_EVENTS |
                        ZE_MUTABLE_COMMAND_EXP_FLAG_KERNEL_INSTRUCTION |
                        ZE_MUTABLE_COMMAND_EXP_FLAG_GLOBAL_OFFSET;

  lzt::suggest_group_size(add_kernel, buffer_size, 1, 1, group_size_x,
                          group_size_y, group_size_z);
  const uint32_t mutated_group_size_x = group_size_x / 2;

  ze_group_count_t group_count{
      buffer_size / group_size_x / part_of_buffer_to_fill_1, 1, 1};
  ze_group_count_t mutated_group_count{
      buffer_size / mutated_group_size_x / part_of_buffer_to_fill_2, 1, 1};

  // 1 add_kernel
  EXPECT_ZE_RESULT_SUCCESS(
      zeKernelSetGlobalOffsetExp(add_kernel, global_offset_x, 0, 0));
  lzt::set_group_size(add_kernel, group_size_x, group_size_y, group_size_z);
  lzt::set_argument_value(add_kernel, 0, sizeof(void *), &in_out_buffer_1);
  lzt::set_argument_value(add_kernel, 1, sizeof(add_val), &add_val);
  EXPECT_ZE_RESULT_SUCCESS(zeCommandListGetNextCommandIdWithKernelsExp(
      mutableCmdList, &commandIdDesc, to_u32(kernels.size()), kernels.data(),
      &kernel_command_id_1));
  lzt::append_launch_function(mutableCmdList, add_kernel, &group_count,
                              events[0], 0, nullptr);
  // 2 mul_kernel
  EXPECT_ZE_RESULT_SUCCESS(
      zeKernelSetGlobalOffsetExp(mul_kernel, global_offset_x, 0, 0));
  lzt::set_group_size(mul_kernel, group_size_x, group_size_y, group_size_z);
  lzt::set_argument_value(mul_kernel, 0, sizeof(void *), &in_out_buffer_1);
  lzt::set_argument_value(mul_kernel, 1, sizeof(mul_val), &mul_val);

  EXPECT_ZE_RESULT_SUCCESS(zeCommandListGetNextCommandIdWithKernelsExp(
      mutableCmdList, &commandIdDesc, to_u32(kernels.size()), kernels.data(),
      &kernel_command_id_2));
  lzt::append_launch_function(mutableCmdList, mul_kernel, &group_count,
                              events[1], 1, &events[0]);
  // 3 sub_kernel
  EXPECT_ZE_RESULT_SUCCESS(
      zeKernelSetGlobalOffsetExp(sub_kernel, global_offset_x, 0, 0));
  lzt::set_group_size(sub_kernel, group_size_x, group_size_y, group_size_z);
  lzt::set_argument_value(sub_kernel, 0, sizeof(void *), &in_out_buffer_1);
  lzt::set_argument_value(sub_kernel, 1, sizeof(sub_val), &sub_val);

  EXPECT_ZE_RESULT_SUCCESS(zeCommandListGetNextCommandIdWithKernelsExp(
      mutableCmdList, &commandIdDesc, to_u32(kernels.size()), kernels.data(),
      &kernel_command_id_3));
  lzt::append_launch_function(mutableCmdList, sub_kernel, &group_count, nullptr,
                              2, &events[0]);

  lzt::close_command_list(mutableCmdList);
  lzt::execute_command_lists(queue, 1, &mutableCmdList, nullptr);
  lzt::synchronize(queue, std::numeric_limits<uint64_t>::max());

  EXPECT_ZE_RESULT_SUCCESS(zeEventQueryStatus(events[0]));
  EXPECT_ZE_RESULT_SUCCESS(zeEventQueryStatus(events[1]));
  EXPECT_ZE_RESULT_SUCCESS(zeEventHostReset(events[0]));
  EXPECT_ZE_RESULT_SUCCESS(zeEventHostReset(events[1]));
  const uint32_t first_result =
      ((init_buffer_val + add_val) * mul_val) - sub_val;
  for (size_t i = 0; i < global_offset_x; i++) {
    EXPECT_EQ(in_out_buffer_1[i], init_buffer_val);
  }
  for (size_t i = global_offset_x;
       i < buffer_size / part_of_buffer_to_fill_1 + global_offset_x; i++) {
    EXPECT_EQ(in_out_buffer_1[i], first_result);
  }
  for (size_t i = buffer_size / part_of_buffer_to_fill_1 + global_offset_x;
       i < buffer_size; i++) {
    EXPECT_EQ(in_out_buffer_1[i], init_buffer_val);
  }

  // Update events
  EXPECT_ZE_RESULT_SUCCESS(zeCommandListUpdateMutableCommandSignalEventExp(
      mutableCmdList, kernel_command_id_1, events[2]));
  EXPECT_ZE_RESULT_SUCCESS(zeCommandListUpdateMutableCommandSignalEventExp(
      mutableCmdList, kernel_command_id_2, events[3]));
  EXPECT_ZE_RESULT_SUCCESS(zeCommandListUpdateMutableCommandWaitEventsExp(
      mutableCmdList, kernel_command_id_2, 1, &events[2]));
  EXPECT_ZE_RESULT_SUCCESS(zeCommandListUpdateMutableCommandWaitEventsExp(
      mutableCmdList, kernel_command_id_3, 2, &events[2]));

  // Change kernels sequence from add, mul, sub to mul, sub, div
  std::vector<uint64_t> commandIds{kernel_command_id_1, kernel_command_id_2,
                                   kernel_command_id_3};
  std::vector<ze_kernel_handle_t> newSequenceOfKernels{mul_kernel, sub_kernel,
                                                       div_kernel};

  EXPECT_ZE_RESULT_SUCCESS(zeCommandListUpdateMutableCommandKernelsExp(
      mutableCmdList, 3, commandIds.data(), newSequenceOfKernels.data()));

  // Mutate invalidated data for kernel 1
  ze_mutable_global_offset_exp_desc_t mutate_global_offset = {
      ZE_STRUCTURE_TYPE_MUTABLE_GLOBAL_OFFSET_EXP_DESC};
  mutate_global_offset.commandId = kernel_command_id_1;
  mutate_global_offset.offsetX = mutated_global_offset_x;
  mutate_global_offset.offsetY = 0;
  mutate_global_offset.offsetZ = 0;
  mutate_global_offset.pNext = nullptr;
  ze_mutable_group_count_exp_desc_t mutate_group_count{
      ZE_STRUCTURE_TYPE_MUTABLE_GROUP_COUNT_EXP_DESC};
  mutate_group_count.commandId = kernel_command_id_1;
  mutate_group_count.pGroupCount = &mutated_group_count;
  mutate_group_count.pNext = &mutate_global_offset;
  ze_mutable_group_size_exp_desc_t mutate_group_size{
      ZE_STRUCTURE_TYPE_MUTABLE_GROUP_SIZE_EXP_DESC};
  mutate_group_size.commandId = kernel_command_id_1;
  mutate_group_size.groupSizeX = mutated_group_size_x;
  mutate_group_size.groupSizeY = group_size_y;
  mutate_group_size.groupSizeZ = group_size_z;
  mutate_group_size.pNext = &mutate_group_count;
  ze_mutable_kernel_argument_exp_desc_t mutate_buffer_kernel_arg{
      ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXP_DESC};
  mutate_buffer_kernel_arg.commandId = kernel_command_id_1;
  mutate_buffer_kernel_arg.argIndex = 0;
  mutate_buffer_kernel_arg.argSize = sizeof(void *);
  mutate_buffer_kernel_arg.pArgValue = &in_out_buffer_2;
  mutate_buffer_kernel_arg.pNext = &mutate_group_size;
  ze_mutable_kernel_argument_exp_desc_t mutate_scalar_kernel_arg{
      ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXP_DESC};
  mutate_scalar_kernel_arg.commandId = kernel_command_id_1;
  mutate_scalar_kernel_arg.argIndex = 1;
  mutate_scalar_kernel_arg.argSize = sizeof(mutated_mul_val);
  mutate_scalar_kernel_arg.pArgValue = &mutated_mul_val;
  mutate_scalar_kernel_arg.pNext = &mutate_buffer_kernel_arg;

  // Mutate invalidated data for kernel 2
  ze_mutable_global_offset_exp_desc_t mutate_global_offset_2 = {
      ZE_STRUCTURE_TYPE_MUTABLE_GLOBAL_OFFSET_EXP_DESC};
  mutate_global_offset_2.commandId = kernel_command_id_2;
  mutate_global_offset_2.offsetX = mutated_global_offset_x;
  mutate_global_offset_2.offsetY = 0;
  mutate_global_offset_2.offsetZ = 0;
  mutate_global_offset_2.pNext = &mutate_scalar_kernel_arg;
  ze_mutable_group_count_exp_desc_t mutate_group_count_2{
      ZE_STRUCTURE_TYPE_MUTABLE_GROUP_COUNT_EXP_DESC};
  mutate_group_count_2.commandId = kernel_command_id_2;
  mutate_group_count_2.pGroupCount = &mutated_group_count;
  mutate_group_count_2.pNext = &mutate_global_offset_2;
  ze_mutable_group_size_exp_desc_t mutate_group_size_2{
      ZE_STRUCTURE_TYPE_MUTABLE_GROUP_SIZE_EXP_DESC};
  mutate_group_size_2.commandId = kernel_command_id_2;
  mutate_group_size_2.groupSizeX = mutated_group_size_x;
  mutate_group_size_2.groupSizeY = group_size_y;
  mutate_group_size_2.groupSizeZ = group_size_z;
  mutate_group_size_2.pNext = &mutate_group_count_2;
  ze_mutable_kernel_argument_exp_desc_t mutate_buffer_kernel_arg_2{
      ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXP_DESC};
  mutate_buffer_kernel_arg_2.commandId = kernel_command_id_2;
  mutate_buffer_kernel_arg_2.argIndex = 0;
  mutate_buffer_kernel_arg_2.argSize = sizeof(void *);
  mutate_buffer_kernel_arg_2.pArgValue = &in_out_buffer_2;
  mutate_buffer_kernel_arg_2.pNext = &mutate_group_size_2;
  ze_mutable_kernel_argument_exp_desc_t mutate_scalar_kernel_arg_2{
      ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXP_DESC};
  mutate_scalar_kernel_arg_2.commandId = kernel_command_id_2;
  mutate_scalar_kernel_arg_2.argIndex = 1;
  mutate_scalar_kernel_arg_2.argSize = sizeof(mutated_sub_val);
  mutate_scalar_kernel_arg_2.pArgValue = &mutated_sub_val;
  mutate_scalar_kernel_arg_2.pNext = &mutate_buffer_kernel_arg_2;

  // Mutate invalidated data for kernel 3
  ze_mutable_global_offset_exp_desc_t mutate_global_offset_3 = {
      ZE_STRUCTURE_TYPE_MUTABLE_GLOBAL_OFFSET_EXP_DESC};
  mutate_global_offset_3.commandId = kernel_command_id_3;
  mutate_global_offset_3.offsetX = mutated_global_offset_x;
  mutate_global_offset_3.offsetY = 0;
  mutate_global_offset_3.offsetZ = 0;
  mutate_global_offset_3.pNext = &mutate_scalar_kernel_arg_2;
  ze_mutable_group_count_exp_desc_t mutate_group_count_3{
      ZE_STRUCTURE_TYPE_MUTABLE_GROUP_COUNT_EXP_DESC};
  mutate_group_count_3.commandId = kernel_command_id_3;
  mutate_group_count_3.pGroupCount = &mutated_group_count;
  mutate_group_count_3.pNext = &mutate_global_offset_3;
  ze_mutable_group_size_exp_desc_t mutate_group_size_3{
      ZE_STRUCTURE_TYPE_MUTABLE_GROUP_SIZE_EXP_DESC};
  mutate_group_size_3.commandId = kernel_command_id_3;
  mutate_group_size_3.groupSizeX = mutated_group_size_x;
  mutate_group_size_3.groupSizeY = group_size_y;
  mutate_group_size_3.groupSizeZ = group_size_z;
  mutate_group_size_3.pNext = &mutate_group_count_3;
  ze_mutable_kernel_argument_exp_desc_t mutate_buffer_kernel_arg_3{
      ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXP_DESC};
  mutate_buffer_kernel_arg_3.commandId = kernel_command_id_3;
  mutate_buffer_kernel_arg_3.argIndex = 0;
  mutate_buffer_kernel_arg_3.argSize = sizeof(void *);
  mutate_buffer_kernel_arg_3.pArgValue = &in_out_buffer_2;
  mutate_buffer_kernel_arg_3.pNext = &mutate_group_size_3;
  ze_mutable_kernel_argument_exp_desc_t mutate_scalar_kernel_arg_3{
      ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXP_DESC};
  mutate_scalar_kernel_arg_3.commandId = kernel_command_id_3;
  mutate_scalar_kernel_arg_3.argIndex = 1;
  mutate_scalar_kernel_arg_3.argSize = sizeof(div_val);
  mutate_scalar_kernel_arg_3.pArgValue = &div_val;
  mutate_scalar_kernel_arg_3.pNext = &mutate_buffer_kernel_arg_3;

  mutableCmdDesc.pNext = &mutate_scalar_kernel_arg_3;
  EXPECT_ZE_RESULT_SUCCESS(
      zeCommandListUpdateMutableCommandsExp(mutableCmdList, &mutableCmdDesc));

  lzt::close_command_list(mutableCmdList);
  lzt::execute_command_lists(queue, 1, &mutableCmdList, nullptr);
  lzt::synchronize(queue, std::numeric_limits<uint64_t>::max());

  EXPECT_EQ(ZE_RESULT_NOT_READY, zeEventQueryStatus(events[0]));
  EXPECT_EQ(ZE_RESULT_NOT_READY, zeEventQueryStatus(events[1]));
  EXPECT_ZE_RESULT_SUCCESS(zeEventQueryStatus(events[2]));
  EXPECT_ZE_RESULT_SUCCESS(zeEventQueryStatus(events[3]));
  const uint32_t second_result =
      ((init_buffer_val * mutated_mul_val) - mutated_sub_val) / div_val;
  for (size_t i = 0; i < mutated_global_offset_x; i++) {
    EXPECT_EQ(in_out_buffer_2[i], init_buffer_val);
  }
  for (size_t i = mutated_global_offset_x;
       i < buffer_size / part_of_buffer_to_fill_2 + mutated_global_offset_x;
       i++) {
    EXPECT_EQ(in_out_buffer_2[i], second_result);
  }
  for (size_t i =
           buffer_size / part_of_buffer_to_fill_2 + mutated_global_offset_x;
       i < buffer_size; i++) {
    EXPECT_EQ(in_out_buffer_2[i], init_buffer_val);
  }

  event_pool.destroy_events(events);
  lzt::free_memory(in_out_buffer_1);
  lzt::free_memory(in_out_buffer_2);
  lzt::destroy_function(add_kernel);
  lzt::destroy_function(mul_kernel);
  lzt::destroy_function(sub_kernel);
  lzt::destroy_function(div_kernel);
}

INSTANTIATE_TEST_SUITE_P(
    zeMutableCommandListTests, zeMutableCommandListTestsEvents,
    testing::Values(ZE_EVENT_POOL_FLAG_HOST_VISIBLE,
                    ZE_EVENT_POOL_FLAG_HOST_VISIBLE | ZE_EVENT_POOL_FLAG_IPC,
                    ZE_EVENT_POOL_FLAG_HOST_VISIBLE |
                        ZE_EVENT_POOL_FLAG_KERNEL_TIMESTAMP,
                    ZE_EVENT_POOL_FLAG_HOST_VISIBLE |
                        ZE_EVENT_POOL_FLAG_KERNEL_MAPPED_TIMESTAMP));

LZT_TEST_F(
    zeMutableCommandListTests,
    GivenRegularAndMutableCommandListsExecutedViaCommandListImmediateAppendCommandListsExpThenVerifyBuffersValid) {
  if (!kernelArgumentsSupport) {
    GTEST_SKIP() << "ZE_MUTABLE_COMMAND_EXP_FLAG_KERNEL_ARGUMENTS not "
                    "supported";
  }

  auto cmd_bundle =
      lzt::create_command_bundle<lzt::command_list_mode_t::immediate>(context,
                                                                      device);
  auto cmd_list = lzt::create_command_list(context, device, false);
  lzt::zeEventPool ep;
  ze_event_handle_t event = nullptr;
  ep.create_event(event, ZE_EVENT_SCOPE_FLAG_HOST, 0);

  uint32_t buffer_size = 1024;

  const uint32_t fill_value_1 = 0xA0A0A0A0;
  const uint32_t fill_value_2 = 0xB0B0B0B0;

  const uint32_t add_value_1 = 0x0A0A0A0A;
  const uint32_t add_value_2 = 0x0B0B0B0B;

  uint32_t *buffer = reinterpret_cast<uint32_t *>(lzt::allocate_shared_memory(
      buffer_size * sizeof(uint32_t), sizeof(uint32_t), 0, 0, device, context));
  uint32_t *mutated_buffer = reinterpret_cast<uint32_t *>(
      lzt::allocate_shared_memory(buffer_size * sizeof(uint32_t),
                                  sizeof(uint32_t), 0, 0, device, context));
  std::memset(buffer, 0, buffer_size * sizeof(uint32_t));
  std::memset(mutated_buffer, 0, buffer_size * sizeof(uint32_t));

  std::vector<ze_command_list_handle_t> tested_cmd_lists;
  tested_cmd_lists.push_back(cmd_list);
  tested_cmd_lists.push_back(mutableCmdList);

  ze_kernel_handle_t add_kernel = lzt::create_function(module, "addValue");

  uint32_t group_size_x = 0;
  uint32_t group_size_y = 0;
  uint32_t group_size_z = 0;
  lzt::suggest_group_size(add_kernel, buffer_size, 1, 1, group_size_x,
                          group_size_y, group_size_z);
  lzt::set_group_size(add_kernel, group_size_x, group_size_y, group_size_z);
  lzt::set_argument_value(add_kernel, 0, sizeof(void *), &buffer);
  lzt::set_argument_value(add_kernel, 1, sizeof(add_value_1), &add_value_1);

  uint64_t command_id = 0;
  commandIdDesc.flags = ZE_MUTABLE_COMMAND_EXP_FLAG_KERNEL_ARGUMENTS;
  EXPECT_ZE_RESULT_SUCCESS(zeCommandListGetNextCommandIdExp(
      mutableCmdList, &commandIdDesc, &command_id));

  ze_group_count_t group_count{buffer_size / group_size_x, 1, 1};
  lzt::append_memory_fill(cmd_list, buffer, &fill_value_1, sizeof(fill_value_1),
                          buffer_size * sizeof(uint32_t), event);
  lzt::append_launch_function(mutableCmdList, add_kernel, &group_count, nullptr,
                              1, &event);
  lzt::append_reset_event(mutableCmdList, event);
  lzt::close_command_list(cmd_list);
  lzt::close_command_list(mutableCmdList);

  lzt::append_command_lists_immediate_exp(cmd_bundle.record_list(), 2,
                                          tested_cmd_lists.data(), nullptr, 0,
                                          nullptr);

  lzt::execute_and_sync_command_bundle(cmd_bundle,
                                       std::numeric_limits<uint64_t>::max());
  lzt::reset_command_list(cmd_list);

  for (size_t i = 0; i < buffer_size; i++) {
    EXPECT_EQ(buffer[i], 0xAAAAAAAA);
  }

  ze_mutable_kernel_argument_exp_desc_t mutate_buffer_kernel_arg{
      ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXP_DESC};
  mutate_buffer_kernel_arg.commandId = command_id;
  mutate_buffer_kernel_arg.argIndex = 0;
  mutate_buffer_kernel_arg.argSize = sizeof(uint32_t *);
  mutate_buffer_kernel_arg.pArgValue = &mutated_buffer;
  ze_mutable_kernel_argument_exp_desc_t mutate_scalar_kernel_arg{
      ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXP_DESC};
  mutate_scalar_kernel_arg.pNext = &mutate_buffer_kernel_arg;
  mutate_scalar_kernel_arg.commandId = command_id;
  mutate_scalar_kernel_arg.argIndex = 1;
  mutate_scalar_kernel_arg.argSize = sizeof(add_value_2);
  mutate_scalar_kernel_arg.pArgValue = &add_value_2;
  mutableCmdDesc.pNext = &mutate_scalar_kernel_arg;
  EXPECT_ZE_RESULT_SUCCESS(
      zeCommandListUpdateMutableCommandsExp(mutableCmdList, &mutableCmdDesc));
  lzt::close_command_list(mutableCmdList);

  lzt::append_memory_fill(cmd_list, mutated_buffer, &fill_value_2,
                          sizeof(fill_value_2), buffer_size * sizeof(uint32_t),
                          event);
  lzt::close_command_list(cmd_list);

  lzt::append_command_lists_immediate_exp(cmd_bundle.record_list(), 2,
                                          tested_cmd_lists.data(), nullptr, 0,
                                          nullptr);

  lzt::execute_and_sync_command_bundle(cmd_bundle,
                                       std::numeric_limits<uint64_t>::max());

  for (size_t i = 0; i < buffer_size; i++) {
    EXPECT_EQ(mutated_buffer[i], 0xBBBBBBBB);
  }

  lzt::destroy_function(add_kernel);
  lzt::destroy_event(event);
  lzt::destroy_command_list(cmd_list);
  lzt::destroy_command_bundle(cmd_bundle);
  lzt::free_memory(buffer);
  lzt::free_memory(mutated_buffer);
}

enum class IsMutableApi { Exp, Ext };

class zeMutableCommandListIsMutableTests
    : public ::testing::TestWithParam<IsMutableApi> {
protected:
  void SetUp() override {
    const char *extension_name = nullptr;
    ze_api_version_t min_api_version = {};
    switch (GetParam()) {
    case IsMutableApi::Exp:
      extension_name = ZE_MUTABLE_COMMAND_LIST_EXP_NAME;
      min_api_version = ZE_API_VERSION_1_17;
      is_mutable_ = LZT_LOADER_FUNCTION(zeCommandListIsMutableExp);
      break;
    case IsMutableApi::Ext:
      extension_name = ZE_MUTABLE_COMMAND_LIST_EXT_NAME;
      min_api_version = ZE_API_VERSION_1_20;
      is_mutable_ = LZT_LOADER_FUNCTION(zeCommandListIsMutableExt);
      break;
    }
    if (lzt::get_api_version(lzt::get_default_driver()) < min_api_version) {
      GTEST_SKIP() << "Requires API version "
                   << ZE_MAJOR_VERSION(min_api_version) << "."
                   << ZE_MINOR_VERSION(min_api_version);
    }
    if (!lzt::check_if_extension_supported(lzt::get_default_driver(),
                                           extension_name)) {
      GTEST_SKIP() << "Extension " << extension_name << " not supported";
    }
    ASSERT_NE(nullptr, is_mutable_)
        << "Driver supports " << extension_name
        << " but the loader does not export its IsMutable function";
  }

  decltype(&zeCommandListIsMutableExt) is_mutable_ = nullptr;
};

LZT_TEST_P(zeMutableCommandListIsMutableTests,
           GivenMutableCommandListWhenCheckingIsMutableThenTrueIsReturned) {
  ze_mutable_command_list_exp_desc_t exp_desc = {
      ZE_STRUCTURE_TYPE_MUTABLE_COMMAND_LIST_EXP_DESC, nullptr, 0};
  ze_mutable_command_list_ext_desc_t ext_desc = {
      ZE_STRUCTURE_TYPE_MUTABLE_COMMAND_LIST_EXT_DESC, nullptr, 0};
  const void *mutable_desc = GetParam() == IsMutableApi::Exp
                                 ? static_cast<const void *>(&exp_desc)
                                 : &ext_desc;
  auto command_list = lzt::create_command_list(
      lzt::get_default_context(), lzt::zeDevice::get_instance()->get_device(),
      mutable_desc, 0, 0);
  ASSERT_NE(nullptr, command_list);
  ze_bool_t is_mutable = false;
  EXPECT_ZE_RESULT_SUCCESS(is_mutable_(command_list, &is_mutable));
  EXPECT_TRUE(is_mutable);
  lzt::destroy_command_list(command_list);
}

LZT_TEST_P(
    zeMutableCommandListIsMutableTests,
    GivenCommandListCreatedWithoutMutableExtensionWhenCheckingIsMutableThenFalseIsReturned) {
  auto command_list = lzt::create_command_list();
  ze_bool_t is_mutable = true;
  EXPECT_ZE_RESULT_SUCCESS(is_mutable_(command_list, &is_mutable));
  EXPECT_FALSE(is_mutable);
  lzt::destroy_command_list(command_list);
}

INSTANTIATE_TEST_SUITE_P(
    zeMutableCommandListIsMutableTests, zeMutableCommandListIsMutableTests,
    ::testing::Values(IsMutableApi::Exp, IsMutableApi::Ext),
    [](const ::testing::TestParamInfo<IsMutableApi> &info) {
      return std::string(info.param == IsMutableApi::Exp ? "Exp" : "Ext");
    });

} // namespace

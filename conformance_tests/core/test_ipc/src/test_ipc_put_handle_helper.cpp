/*
 *
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "utils/utils.hpp"
#include "utils/utils_child.hpp"
#include "test_harness/test_harness.hpp"
#include "logging/logging.hpp"
#include "test_ipc_put_handle.hpp"
#include "net/test_ipc_comm.hpp"

#include "utils/utils_interprocess.hpp"

#include <level_zero/ze_api.h>

#ifdef __linux__
template <lzt::command_list_mode_t Mode>
static void child_put_device_test(size_t size, ze_ipc_memory_flags_t flags) {
  auto driver = lzt::get_default_driver();
  auto context = lzt::create_context(driver);
  auto device = lzt::zeDevice::get_instance()->get_device();
  auto cmd_bundle = lzt::create_command_bundle<Mode>(context, device);
  ze_ipc_mem_handle_t ipc_handle;
  void *memory = nullptr;

  lzt::receive_and_open_ipc_handle(
      ipc_handle, [&](const ze_ipc_mem_handle_t &handle) {
        return zeMemOpenIpcHandle(context, device, handle, flags, &memory);
      });
  if (memory == nullptr) {
    return;
  }

  void *buffer = lzt::allocate_host_memory(size, 1, context);
  memset(buffer, 0, size);
  lzt::append_memory_copy(cmd_bundle.record_list(), buffer, memory, size);
  lzt::execute_and_sync_command_bundle(cmd_bundle,
                                       std::numeric_limits<uint64_t>::max());

  LOG_DEBUG << "[Child] Validating buffer received correctly";
  lzt::validate_data_pattern(buffer, size, 1);

  ASSERT_ZE_RESULT_SUCCESS(zeMemCloseIpcHandle(context, memory));
  lzt::free_memory(context, buffer);
  lzt::destroy_command_bundle(cmd_bundle);
  lzt::destroy_context(context);
}

template <lzt::command_list_mode_t Mode>
static void child_put_subdevice_test(size_t size, ze_ipc_memory_flags_t flags) {
  auto driver = lzt::get_default_driver();
  auto context = lzt::create_context(driver);
  auto device = lzt::zeDevice::get_instance()->get_device();
  auto sub_devices = lzt::get_ze_sub_devices(device);

  size_t sub_device_count = sub_devices.size();

  ze_ipc_mem_handle_t ipc_handle;
  void *memory = nullptr;

  // Open IPC buffer with root device
  lzt::receive_and_open_ipc_handle(
      ipc_handle, [&](const ze_ipc_mem_handle_t &handle) {
        return zeMemOpenIpcHandle(context, device, handle, flags, &memory);
      });
  if (memory == nullptr) {
    return;
  }

  void *buffer = lzt::allocate_host_memory(size, 1, context);
  memset(buffer, 0, size);

  // For each sub device found, use IPC buffer in a copy operation and validate
  for (size_t i = 0U; i < sub_device_count; i++) {
    auto cmd_bundle = lzt::create_command_bundle<Mode>(context, sub_devices[i]);

    lzt::append_memory_copy(cmd_bundle.record_list(), buffer, memory, size);
    lzt::execute_and_sync_command_bundle(cmd_bundle,
                                         std::numeric_limits<uint64_t>::max());

    LOG_DEBUG << "[Child] Validating buffer received correctly";
    lzt::validate_data_pattern(buffer, size, 1);
    lzt::destroy_command_bundle(cmd_bundle);
  }

  ASSERT_ZE_RESULT_SUCCESS(zeMemCloseIpcHandle(context, memory));
  lzt::free_memory(context, buffer);
  lzt::destroy_context(context);
}

static void run_helper() {
  ze_result_t result = zeInit(0);
  if (result != ZE_RESULT_SUCCESS) {
    throw std::runtime_error("Child zeInit failed: " +
                             level_zero_tests::to_string(result));
  }
  LOG_INFO << "[Child] Driver initialized\n";

  shared_data_t shared_data;
  auto region =
      lzt::shared_memory::open("ipc_put_handle_test", sizeof(shared_data_t));

  std::memcpy(&shared_data, region.data(), sizeof(shared_data_t));

  switch (shared_data.test_type) {
  case TEST_PUT_DEVICE_ACCESS:
    if (shared_data.mode == lzt::command_list_mode_t::immediate) {
      child_put_device_test<lzt::command_list_mode_t::immediate>(
          shared_data.size, shared_data.flags);
    } else {
      child_put_device_test<lzt::command_list_mode_t::regular>(
          shared_data.size, shared_data.flags);
    }
    break;
  case TEST_PUT_SUBDEVICE_ACCESS:
    if (shared_data.mode == lzt::command_list_mode_t::immediate) {
      child_put_subdevice_test<lzt::command_list_mode_t::immediate>(
          shared_data.size, shared_data.flags);
    } else {
      child_put_subdevice_test<lzt::command_list_mode_t::regular>(
          shared_data.size, shared_data.flags);
    }
    break;
  default:
    throw std::runtime_error(
        "Unrecognized test case " +
        std::to_string(static_cast<int>(shared_data.test_type)));
  }
}

int main() { return lzt::run_child(run_helper); }
#else // Windows
int main() { exit(0); }
#endif

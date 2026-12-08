/*
 *
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "utils/utils.hpp"
#include "test_harness/test_harness.hpp"
#include "logging/logging.hpp"
#include "test_ipc_memory.hpp"
#include "net/test_ipc_comm.hpp"

#include "utils/utils_child.hpp"
#include "utils/utils_interprocess.hpp"

#include <level_zero/ze_api.h>

#ifdef __linux__
template <lzt::command_list_mode_t Mode>
static void child_device_access_test(size_t size, ze_ipc_memory_flags_t flags) {
  auto driver = lzt::get_default_driver();
  auto context = lzt::create_context(driver);
  auto device = lzt::zeDevice::get_instance()->get_device();
  auto cmd_bundle = lzt::create_command_bundle<Mode>(context, device);
  ze_ipc_mem_handle_t ipc_handle;
  void *memory = nullptr;

  auto semaphore = lzt::named_semaphore::open("ipc_memory_test_semaphore");
  // Signal parent to send IPC handle
  semaphore.post();

  lzt::receive_and_open_ipc_handle(
      ipc_handle, [&](const ze_ipc_mem_handle_t &handle) {
        return zeMemOpenIpcHandle(context, device, handle, flags, &memory);
      });

  void *buffer = lzt::allocate_host_memory(size, 1, context);
  memset(buffer, 0, size);
  lzt::append_memory_copy(cmd_bundle.record_list(), buffer, memory, size);
  lzt::execute_and_sync_command_bundle(cmd_bundle,
                                       std::numeric_limits<uint64_t>::max());

  LOG_DEBUG << "[Child] Validating buffer received correctly";
  lzt::validate_data_pattern(buffer, size, 1);

  EXPECT_ZE_RESULT_SUCCESS(zeMemCloseIpcHandle(context, memory));
  lzt::free_memory(context, buffer);
  lzt::destroy_command_bundle(cmd_bundle);
  lzt::destroy_context(context);
}

template <lzt::command_list_mode_t Mode>
static void child_subdevice_access_test(size_t size,
                                        ze_ipc_memory_flags_t flags) {
  auto driver = lzt::get_default_driver();
  auto context = lzt::create_context(driver);
  auto device = lzt::zeDevice::get_instance()->get_device();
  auto sub_devices = lzt::get_ze_sub_devices(device);

  size_t sub_device_count = sub_devices.size();

  ze_ipc_mem_handle_t ipc_handle;
  void *memory = nullptr;

  auto semaphore = lzt::named_semaphore::open("ipc_memory_test_semaphore");
  // Signal parent to send IPC handle
  semaphore.post();

  // Open IPC buffer with root device
  lzt::receive_and_open_ipc_handle(
      ipc_handle, [&](const ze_ipc_mem_handle_t &handle) {
        return zeMemOpenIpcHandle(context, device, handle, flags, &memory);
      });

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

  EXPECT_ZE_RESULT_SUCCESS(zeMemCloseIpcHandle(context, memory));
  lzt::free_memory(context, buffer);
  lzt::destroy_context(context);
}
#endif

template <lzt::command_list_mode_t Mode>
static void child_device_access_test_opaque(size_t size,
                                            ze_ipc_memory_flags_t flags,
                                            ze_ipc_mem_handle_t ipc_handle,
                                            bool use_copy_engine) {
  auto driver = lzt::get_default_driver();
  auto context = lzt::create_context(driver);
  auto device = lzt::zeDevice::get_instance()->get_device();

  uint32_t ordinal = 0;
  if (use_copy_engine) {
    auto cmd_queue_group_props =
        lzt::get_command_queue_group_properties(device);
    auto copy_ordinal = lzt::get_queue_ordinal(
        cmd_queue_group_props, ZE_COMMAND_QUEUE_GROUP_PROPERTY_FLAG_COPY,
        ZE_COMMAND_QUEUE_GROUP_PROPERTY_FLAG_COMPUTE);
    if (!copy_ordinal.has_value()) {
      lzt::destroy_context(context);
      lzt::skip_child("No copy-only engine available");
    }
    ordinal = *copy_ordinal;
  }

  auto cmd_bundle =
      use_copy_engine
          ? lzt::create_command_bundle<Mode>(context, device, 0u, ordinal)
          : lzt::create_command_bundle<Mode>(context, device);
  void *memory = nullptr;

  EXPECT_ZE_RESULT_SUCCESS(
      zeMemOpenIpcHandle(context, device, ipc_handle, flags, &memory));

  void *buffer = lzt::allocate_host_memory(size, 1, context);
  memset(buffer, 0, size);
  lzt::append_memory_copy(cmd_bundle.record_list(), buffer, memory, size);
  lzt::execute_and_sync_command_bundle(cmd_bundle,
                                       std::numeric_limits<uint64_t>::max());

  LOG_DEBUG << "[Child] Validating buffer received correctly";
  lzt::validate_data_pattern(buffer, size, 1);

  EXPECT_ZE_RESULT_SUCCESS(zeMemCloseIpcHandle(context, memory));
  lzt::free_memory(context, buffer);
  lzt::destroy_command_bundle(cmd_bundle);
  lzt::destroy_context(context);
}

template <lzt::command_list_mode_t Mode>
static void child_subdevice_access_test_opaque(size_t size,
                                               ze_ipc_memory_flags_t flags,
                                               ze_ipc_mem_handle_t ipc_handle,
                                               bool use_copy_engine) {
  auto driver = lzt::get_default_driver();
  auto context = lzt::create_context(driver);
  auto device = lzt::zeDevice::get_instance()->get_device();
  auto sub_devices = lzt::get_ze_sub_devices(device);

  size_t sub_device_count = sub_devices.size();

  auto cmd_bundle = lzt::create_command_bundle<Mode>(context, device);
  void *memory = nullptr;

  EXPECT_ZE_RESULT_SUCCESS(
      zeMemOpenIpcHandle(context, device, ipc_handle, flags, &memory));

  void *buffer = lzt::allocate_host_memory(size, 1, context);
  memset(buffer, 0, size);
  // For each sub device found, use IPC buffer in a copy operation and validate
  for (size_t i = 0U; i < sub_device_count; i++) {
    uint32_t ordinal = 0;
    ze_device_handle_t sub_device = sub_devices[i];
    if (use_copy_engine) {
      auto cmd_queue_group_props =
          lzt::get_command_queue_group_properties(sub_device);
      auto copy_ordinal = lzt::get_queue_ordinal(
          cmd_queue_group_props, ZE_COMMAND_QUEUE_GROUP_PROPERTY_FLAG_COPY,
          ZE_COMMAND_QUEUE_GROUP_PROPERTY_FLAG_COMPUTE);
      if (!copy_ordinal.has_value()) {
        LOG_WARNING << "[Child] No copy-only engine on sub-device " << i
                    << ". Skipping sub-device.";
        continue;
      }
      ordinal = *copy_ordinal;
    }

    auto sub_bundle =
        use_copy_engine
            ? lzt::create_command_bundle<Mode>(context, sub_device, 0u, ordinal)
            : lzt::create_command_bundle<Mode>(context, sub_device);

    lzt::append_memory_copy(sub_bundle.record_list(), buffer, memory, size);
    lzt::execute_and_sync_command_bundle(sub_bundle,
                                         std::numeric_limits<uint64_t>::max());

    LOG_DEBUG << "[Child] Validating buffer received correctly";
    lzt::validate_data_pattern(buffer, size, 1);
    lzt::destroy_command_bundle(sub_bundle);
  }

  EXPECT_ZE_RESULT_SUCCESS(zeMemCloseIpcHandle(context, memory));
  lzt::free_memory(context, buffer);
  lzt::destroy_command_bundle(cmd_bundle);
  lzt::destroy_context(context);
}

static void child_host_access_test_opaque(size_t size,
                                          ze_ipc_memory_flags_t flags,
                                          ze_ipc_mem_handle_t ipc_handle) {
  auto driver = lzt::get_default_driver();
  auto context = lzt::create_context(driver);
  auto device = lzt::zeDevice::get_instance()->get_device();
  void *buffer = nullptr;

  EXPECT_ZE_RESULT_SUCCESS(
      zeMemOpenIpcHandle(context, device, ipc_handle, flags, &buffer));

  LOG_DEBUG << "[Child] Validating buffer received correctly";
  lzt::validate_data_pattern(buffer, size, 1);

  EXPECT_ZE_RESULT_SUCCESS(zeMemCloseIpcHandle(context, buffer));
  lzt::destroy_context(context);
}

template <lzt::command_list_mode_t Mode>
static void child_multidevice_access_test_opaque(
    size_t size, ze_ipc_memory_flags_t flags, ze_ipc_mem_handle_t ipc_handle,
    uint32_t device_id_parent, uint32_t device_id_child, bool use_copy_engine) {
  auto driver = lzt::get_default_driver();
  auto context = lzt::create_context(driver);
  auto devices = lzt::get_ze_devices(driver);

  if (devices.size() <= device_id_child || devices.size() <= device_id_parent) {
    lzt::destroy_context(context);
    FAIL() << "Device indices out of range. Required devices: "
           << device_id_parent << " and " << device_id_child
           << ", available: " << devices.size();
  }

  // Use the device specified by parent for accessing memory
  auto device = devices[device_id_child];

  uint32_t ordinal = 0;
  if (use_copy_engine) {
    auto cmd_queue_group_props =
        lzt::get_command_queue_group_properties(device);
    auto copy_ordinal = lzt::get_queue_ordinal(
        cmd_queue_group_props, ZE_COMMAND_QUEUE_GROUP_PROPERTY_FLAG_COPY,
        ZE_COMMAND_QUEUE_GROUP_PROPERTY_FLAG_COMPUTE);
    if (!copy_ordinal.has_value()) {
      lzt::destroy_context(context);
      lzt::skip_child("No copy-only engine available on device " +
                      std::to_string(device_id_child));
    }
    ordinal = *copy_ordinal;
  }

  auto cmd_bundle =
      use_copy_engine
          ? lzt::create_command_bundle<Mode>(context, device, 0u, ordinal)
          : lzt::create_command_bundle<Mode>(context, device);
  void *memory = nullptr;

  EXPECT_ZE_RESULT_SUCCESS(
      zeMemOpenIpcHandle(context, device, ipc_handle, flags, &memory));

  void *buffer = lzt::allocate_host_memory(size, 1, context);
  memset(buffer, 0, size);
  lzt::append_memory_copy(cmd_bundle.record_list(), buffer, memory, size);
  lzt::execute_and_sync_command_bundle(cmd_bundle,
                                       std::numeric_limits<uint64_t>::max());

  LOG_DEBUG << "[Child] Validating buffer received correctly on device "
            << device_id_child;
  lzt::validate_data_pattern(buffer, size, 1);

  EXPECT_ZE_RESULT_SUCCESS(zeMemCloseIpcHandle(context, memory));
  lzt::free_memory(context, buffer);
  lzt::destroy_command_bundle(cmd_bundle);
  lzt::destroy_context(context);
}

// Child side of the IPC loop test.
// Phase 1: open all IPC handles simultaneously (accumulate remote pointers).
// Phase 2: for each iteration, copy device memory to a host buffer and verify
//          that every int32_t element equals the iteration index.
// Phase 3: close all handles in one batch – this exercises the driver's
//          ability to sustain many concurrently open IPC handles.
// Child side of the physical-mem IPC test.
// The parent created a ze_physical_mem_handle_t with no virtual mapping and
// obtained an opaque IPC handle from it via zeMemGetIpcHandleWithProperties.
// The child opens the IPC handle (establishing a virtual mapping in this
// process), writes a known data pattern to the device memory via GPU commands,
// reads it back to verify the write succeeded, then closes the handle.
// The parent will subsequently map the same physical memory and verify the
// child's writes are visible.
template <lzt::command_list_mode_t Mode>
static void child_physical_mem_ipc_test_opaque(size_t size,
                                               ze_ipc_memory_flags_t flags,
                                               ze_ipc_mem_handle_t ipc_handle) {
  auto driver = lzt::get_default_driver();
  auto context = lzt::create_context(driver);
  auto device = lzt::zeDevice::get_instance()->get_device();
  void *memory = nullptr;

  EXPECT_ZE_RESULT_SUCCESS(
      zeMemOpenIpcHandle(context, device, ipc_handle, flags, &memory));

  // Write a known data pattern into the IPC-opened device memory.
  void *write_buf = lzt::allocate_host_memory(size, 1, context);
  lzt::write_data_pattern(write_buf, size, 1);

  auto write_bundle = lzt::create_command_bundle<Mode>(context, device);
  lzt::append_memory_copy(write_bundle.record_list(), memory, write_buf, size);
  lzt::execute_and_sync_command_bundle(write_bundle, UINT64_MAX);
  lzt::destroy_command_bundle(write_bundle);

  // Read back from device to host and verify the write succeeded in the child.
  void *read_buf = lzt::allocate_host_memory(size, 1, context);
  memset(read_buf, 0, size);

  auto read_bundle = lzt::create_command_bundle<Mode>(context, device);
  lzt::append_memory_copy(read_bundle.record_list(), read_buf, memory, size);
  lzt::execute_and_sync_command_bundle(read_bundle, UINT64_MAX);
  lzt::destroy_command_bundle(read_bundle);

  LOG_DEBUG << "[Child] Validating write/read of IPC-opened physical memory";
  lzt::validate_data_pattern(read_buf, size, 1);

  EXPECT_ZE_RESULT_SUCCESS(zeMemCloseIpcHandle(context, memory));
  lzt::free_memory(context, write_buf);
  lzt::free_memory(context, read_buf);
  lzt::destroy_context(context);
}

template <lzt::command_list_mode_t Mode>
static void child_device_access_loop_test(const shared_data_loop_t &loop_data) {
  auto driver = lzt::get_default_driver();
  auto context = lzt::create_context(driver);
  auto device = lzt::zeDevice::get_instance()->get_device();

  const uint32_t n = loop_data.num_iterations;
  std::vector<void *> remote_ptrs(n, nullptr);

  // Phase 1: open all IPC handles (keep them all resident simultaneously)
  for (uint32_t i = 0; i < n; i++) {
    EXPECT_ZE_RESULT_SUCCESS(
        zeMemOpenIpcHandle(context, device, loop_data.ipc_handles[i],
                           loop_data.flags, &remote_ptrs[i]));
    LOG_DEBUG << "[Child] Opened IPC handle " << i;
  }

  // Phase 2: copy each remote buffer to host and verify the data pattern
  for (uint32_t i = 0; i < n; i++) {
    if (remote_ptrs[i] == nullptr) {
      continue;
    }
    auto cmd_bundle = lzt::create_command_bundle<Mode>(context, device);
    void *buffer = lzt::allocate_host_memory(loop_data.size, 1, context);
    memset(buffer, 0, loop_data.size);
    lzt::append_memory_copy(cmd_bundle.record_list(), buffer, remote_ptrs[i],
                            loop_data.size);
    lzt::execute_and_sync_command_bundle(cmd_bundle,
                                         std::numeric_limits<uint64_t>::max());

    const int32_t *ptr = static_cast<const int32_t *>(buffer);
    bool match = true;
    for (size_t j = 0; j < loop_data.size / sizeof(int32_t); j++) {
      if (ptr[j] != static_cast<int32_t>(i)) {
        LOG_DEBUG << "[Child] Data mismatch at iteration " << i << " index "
                  << j << ": got " << ptr[j] << " expected " << i;
        match = false;
        break;
      }
    }
    EXPECT_TRUE(match) << "[Child] Data mismatch at loop iteration " << i;

    lzt::free_memory(context, buffer);
    lzt::destroy_command_bundle(cmd_bundle);
  }

  // Phase 3: close all handles in a batch (the key robustness check)
  LOG_DEBUG << "[Child] Closing all " << n << " IPC handles";
  for (uint32_t i = 0; i < n; i++) {
    if (remote_ptrs[i] != nullptr) {
      EXPECT_ZE_RESULT_SUCCESS(zeMemCloseIpcHandle(context, remote_ptrs[i]));
    }
  }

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
      lzt::shared_memory::open("ipc_memory_test", sizeof(shared_data_t));

  std::memcpy(&shared_data, region.data(), sizeof(shared_data_t));

  switch (shared_data.test_type) {
  case TEST_DEVICE_ACCESS:
    if (shared_data.test_sock_type == TEST_NONSOCK) {
      if (shared_data.mode == lzt::command_list_mode_t::immediate) {
        child_device_access_test_opaque<lzt::command_list_mode_t::immediate>(
            shared_data.size, shared_data.flags, shared_data.ipc_handle,
            shared_data.use_copy_engine);
      } else {
        child_device_access_test_opaque<lzt::command_list_mode_t::regular>(
            shared_data.size, shared_data.flags, shared_data.ipc_handle,
            shared_data.use_copy_engine);
      }
#ifdef __linux__
    } else {
      if (shared_data.mode == lzt::command_list_mode_t::immediate) {
        child_device_access_test<lzt::command_list_mode_t::immediate>(
            shared_data.size, shared_data.flags);
      } else {
        child_device_access_test<lzt::command_list_mode_t::regular>(
            shared_data.size, shared_data.flags);
      }
#endif
    }
    break;
  case TEST_SUBDEVICE_ACCESS:
    if (shared_data.test_sock_type == TEST_NONSOCK) {
      if (shared_data.mode == lzt::command_list_mode_t::immediate) {
        child_subdevice_access_test_opaque<lzt::command_list_mode_t::immediate>(
            shared_data.size, shared_data.flags, shared_data.ipc_handle,
            shared_data.use_copy_engine);
      } else {
        child_subdevice_access_test_opaque<lzt::command_list_mode_t::regular>(
            shared_data.size, shared_data.flags, shared_data.ipc_handle,
            shared_data.use_copy_engine);
      }
    } else {
      break; // Currently supporting only device access test scenario
    }
    break;
  case TEST_MULTIDEVICE_ACCESS:
    if (shared_data.test_sock_type == TEST_NONSOCK) {
      if (shared_data.mode == lzt::command_list_mode_t::immediate) {
        child_multidevice_access_test_opaque<
            lzt::command_list_mode_t::immediate>(
            shared_data.size, shared_data.flags, shared_data.ipc_handle,
            shared_data.device_id_parent, shared_data.device_id_child,
            shared_data.use_copy_engine);
      } else {
        child_multidevice_access_test_opaque<lzt::command_list_mode_t::regular>(
            shared_data.size, shared_data.flags, shared_data.ipc_handle,
            shared_data.device_id_parent, shared_data.device_id_child,
            shared_data.use_copy_engine);
      }
    } else {
      break; // Currently supporting only opaque test scenario
    }
    break;
  case TEST_HOST_ACCESS:
    child_host_access_test_opaque(shared_data.size, shared_data.flags,
                                  shared_data.ipc_handle);
    break;
  case TEST_PHYSICAL_MEM_ACCESS:
    if (shared_data.mode == lzt::command_list_mode_t::immediate) {
      child_physical_mem_ipc_test_opaque<lzt::command_list_mode_t::immediate>(
          shared_data.size, shared_data.flags, shared_data.ipc_handle);
    } else {
      child_physical_mem_ipc_test_opaque<lzt::command_list_mode_t::regular>(
          shared_data.size, shared_data.flags, shared_data.ipc_handle);
    }
    break;
  case TEST_LOOP_ACCESS: {
    // Open the secondary shared memory that carries all IPC handles
    auto region_loop = lzt::shared_memory::open("ipc_memory_loop_handles",
                                                sizeof(shared_data_loop_t));
    const shared_data_loop_t *loop_data_ptr =
        static_cast<const shared_data_loop_t *>(region_loop.data());
    if (loop_data_ptr->mode == lzt::command_list_mode_t::immediate) {
      child_device_access_loop_test<lzt::command_list_mode_t::immediate>(
          *loop_data_ptr);
    } else {
      child_device_access_loop_test<lzt::command_list_mode_t::regular>(
          *loop_data_ptr);
    }
    break;
  }
  default:
    throw std::runtime_error(
        "Unrecognized test case " +
        std::to_string(static_cast<int>(shared_data.test_type)));
  }
}

int main() { return lzt::run_child(run_helper); }

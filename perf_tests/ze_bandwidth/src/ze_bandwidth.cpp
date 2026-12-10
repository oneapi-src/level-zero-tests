/*
 *
 * Copyright (C) 2019-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include <level_zero/ze_api.h>

#include "../../common/include/common.hpp"
#include "ze_app.hpp"
#include "ze_bandwidth.hpp"

#include <assert.h>
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>

#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#endif

//---------------------------------------------------------------------
// Where the device sits on the host, read from sysfs through its PCI
// address. Reported so that a host side asymmetry between sockets shows up
// in the output instead of having to be inferred from the bandwidth: host
// allocations carry no NUMA hint, so a device on a remote node crosses the
// interconnect on every transfer.
//---------------------------------------------------------------------
struct DeviceLocation {
  std::string pci_address;
  int numa_node;
};

static DeviceLocation device_location(ze_device_handle_t device) {
  DeviceLocation location = {"", -1};

#ifdef __linux__
  ze_pci_ext_properties_t pci = {};
  pci.stype = ZE_STRUCTURE_TYPE_PCI_EXT_PROPERTIES;
  if (zeDevicePciGetPropertiesExt(device, &pci) != ZE_RESULT_SUCCESS) {
    return location;
  }

  char address[16] = {};
  std::snprintf(address, sizeof(address), "%04x:%02x:%02x.%x",
                pci.address.domain, pci.address.bus, pci.address.device,
                pci.address.function);
  location.pci_address = address;

  const std::string path =
      "/sys/bus/pci/devices/" + location.pci_address + "/numa_node";
  std::ifstream node_file(path);
  int node = -1;
  if (node_file >> node) {
    location.numa_node = node;
  }
#else
  (void)device;
#endif

  return location;
}

// Leave room for the driver's own allocations rather than filling the device.
static const uint64_t device_memory_headroom_percent = 80;

//---------------------------------------------------------------------
// Queue group classification. These mirror the rule already used by the
// engine listing below: a group advertising compute is a CCS, a group
// advertising copy without compute is a BCS.
//---------------------------------------------------------------------
static bool queue_is_ccs(ze_command_queue_group_property_flags_t flags) {
  return (flags & ZE_COMMAND_QUEUE_GROUP_PROPERTY_FLAG_COMPUTE) != 0;
}

static bool queue_is_bcs(ze_command_queue_group_property_flags_t flags) {
  return (flags & ZE_COMMAND_QUEUE_GROUP_PROPERTY_FLAG_COMPUTE) == 0 &&
         (flags & ZE_COMMAND_QUEUE_GROUP_PROPERTY_FLAG_COPY) != 0;
}

//---------------------------------------------------------------------
// Flatten every usable queue of every usable group into a named list, so
// that CCS0/BCS1 style names can be mapped to an ordinal and index pair.
//---------------------------------------------------------------------
static std::vector<EngineId> enumerate_engines(
    const std::vector<ze_command_queue_group_properties_t> &properties) {
  std::vector<EngineId> engines;
  uint32_t ccs_count = 0;
  uint32_t bcs_count = 0;

  for (uint32_t ordinal = 0; ordinal < properties.size(); ordinal++) {
    const bool is_ccs = queue_is_ccs(properties[ordinal].flags);
    const bool is_bcs = queue_is_bcs(properties[ordinal].flags);
    if (!is_ccs && !is_bcs) {
      continue;
    }

    for (uint32_t index = 0; index < properties[ordinal].numQueues; index++) {
      uint32_t &counter = is_ccs ? ccs_count : bcs_count;
      EngineId engine = {(is_ccs ? "CCS" : "BCS") + std::to_string(counter),
                         ordinal, index};
      engines.push_back(engine);
      counter++;
    }
  }

  return engines;
}

static std::string to_upper(const std::string &text) {
  std::string result = text;
  for (auto &character : result) {
    character =
        static_cast<char>(std::toupper(static_cast<unsigned char>(character)));
  }
  return result;
}

static void print_engine_list(const std::vector<EngineId> &engines) {
  std::cerr << " available engines:";
  for (const auto &engine : engines) {
    std::cerr << " " << engine.name;
  }
  std::cerr << std::endl;
}

//---------------------------------------------------------------------
// Accepts bcs, bcs0, BCS1, ccs0 and so on. A bare class name selects the
// first engine of that class.
//---------------------------------------------------------------------
static bool find_engine(const std::string &name,
                        const std::vector<EngineId> &engines, uint32_t &ordinal,
                        uint32_t &index) {
  std::string wanted = to_upper(name);
  if (wanted == "BCS" || wanted == "CCS") {
    wanted += "0";
  }

  for (const auto &engine : engines) {
    if (engine.name == wanted) {
      ordinal = engine.ordinal;
      index = engine.index;
      return true;
    }
  }

  return false;
}

static bool default_engine_pair_of(const std::vector<EngineId> &engines,
                                   EngineId &h2d, EngineId &d2h) {
  const EngineId *bcs0 = nullptr;
  const EngineId *bcs1 = nullptr;
  const EngineId *ccs0 = nullptr;
  for (const auto &engine : engines) {
    if (engine.name == "BCS0") {
      bcs0 = &engine;
    } else if (engine.name == "BCS1") {
      bcs1 = &engine;
    } else if (engine.name == "CCS0") {
      ccs0 = &engine;
    }
  }
  const EngineId *second = (bcs1 != nullptr) ? bcs1 : ccs0;
  if (bcs0 == nullptr || second == nullptr) {
    return false;
  }
  h2d = *bcs0;
  d2h = *second;
  return true;
}

static bool same_slot(const EngineId &a, const EngineId &b) {
  return a.ordinal == b.ordinal && a.index == b.index;
}

static bool
on_every_device(const EngineId &engine,
                const std::vector<std::vector<EngineId>> &other_devices) {
  for (const auto &engines : other_devices) {
    bool found = false;
    for (const auto &other : engines) {
      if (other.name == engine.name && same_slot(other, engine)) {
        found = true;
        break;
      }
    }
    if (!found) {
      return false;
    }
  }
  return true;
}

//---------------------------------------------------------------------
// The engine for the unnamed direction of a two engine test: its engine of
// the default pair, then the other engine of the pair, then any other engine,
// skipping the named one and any engine that is not on every selected device.
//---------------------------------------------------------------------
static bool
pick_other_engine(const std::vector<EngineId> &engines,
                  const std::vector<std::vector<EngineId>> &other_devices,
                  const EngineId &named, bool for_h2d, uint32_t &ordinal,
                  uint32_t &index) {
  std::vector<EngineId> candidates;
  EngineId h2d, d2h;
  if (default_engine_pair_of(engines, h2d, d2h)) {
    candidates.push_back(for_h2d ? h2d : d2h);
    candidates.push_back(for_h2d ? d2h : h2d);
  }
  candidates.insert(candidates.end(), engines.begin(), engines.end());

  for (const auto &candidate : candidates) {
    if (same_slot(candidate, named) ||
        !on_every_device(candidate, other_devices)) {
      continue;
    }
    ordinal = candidate.ordinal;
    index = candidate.index;
    return true;
  }
  return false;
}

static std::string engine_label(const std::vector<EngineId> &engines,
                                uint32_t ordinal, uint32_t index) {
  for (const auto &engine : engines) {
    if (engine.ordinal == ordinal && engine.index == index) {
      return engine.name;
    }
  }
  return "unknown";
}

ZeBandwidth::ZeBandwidth() {
  benchmark = new ZeApp();

  benchmark->allDevicesInit();
}

ZeBandwidth::~ZeBandwidth() {
  if (!query_engines) {
    for (auto device_id : device_ids) {
      if (device_id < command_list_setup.size() &&
          command_list_setup[device_id]) {
        benchmark->commandListDestroy(command_list_setup[device_id]);
      }
      if (device_id < command_queue_setup.size() &&
          command_queue_setup[device_id]) {
        benchmark->commandQueueDestroy(command_queue_setup[device_id]);
      }
    }
    for (auto device_id : device_ids) {
      if (command_list[device_id]) {
        benchmark->commandListDestroy(command_list[device_id]);
      }
      if (command_list1[device_id]) {
        benchmark->commandListDestroy(command_list1[device_id]);
      }
      if (command_queue[device_id]) {
        benchmark->commandQueueDestroy(command_queue[device_id]);
      }
      if (command_queue1[device_id]) {
        benchmark->commandQueueDestroy(command_queue1[device_id]);
      }

      SUCCESS_OR_TERMINATE(zeEventDestroy(event[device_id]));
      SUCCESS_OR_TERMINATE(zeEventDestroy(event1[device_id]));
      SUCCESS_OR_TERMINATE(zeEventPoolDestroy(event_pools[device_id]));
    }

    for (auto wait_event : unique_wait_events) {
      SUCCESS_OR_TERMINATE(zeEventDestroy(wait_event));
    }
    for (auto wait_event_pool : wait_event_pools) {
      SUCCESS_OR_TERMINATE(zeEventPoolDestroy(wait_event_pool));
    }
  }

  benchmark->singleDeviceCleanup();

  delete benchmark;
}

//---------------------------------------------------------------------
// Host buffer placement. The driver takes the pages of a host allocation from
// the NUMA node of the first device in the context, so with one context per
// device every device's host buffers come from its own node. A node of the
// user's choosing cannot be expressed that way, so --hostNuma=N places the
// memory itself and maps it into each device's context.
//---------------------------------------------------------------------
void ZeBandwidth::resolve_host_placement(void) {
  host_numa_nodes.assign(benchmark->_devices.size(), std::nullopt);
  const std::vector<int> &nodes = numa_support::online_nodes();

  switch (host_numa) {
  case host_numa_mode::none:
    note_shared_context_placement();
    return;

  case host_numa_mode::automatic: {
    // On a single node there is nothing to balance, so the shared context
    // stays.
    if (nodes.size() < 2) {
      if (host_numa_explicit) {
        std::cerr << "NOTE: the host reports "
                  << (nodes.empty() ? "no NUMA nodes" : "a single NUMA node")
                  << ", so --hostNuma=auto keeps one shared context\n";
      }
      return;
    }

    benchmark->createContextPerDevice();
    host_buffers_from = host_buffer_source::per_device_context;
    std::vector<uint32_t> unknown;
    for (auto device_id : device_ids) {
      const int node =
          device_location(benchmark->_devices[device_id]).numa_node;
      if (node >= 0) {
        host_numa_nodes[device_id] = node;
      } else {
        unknown.push_back(device_id);
      }
    }
    if (!unknown.empty()) {
      const bool several = unknown.size() > 1;
      std::cerr << "WARNING: device" << (several ? "s" : "");
      for (auto device_id : unknown) {
        std::cerr << " " << device_id;
      }
      std::cerr << (several ? " report" : " reports")
                << " no NUMA node: a context of its own is kept, but the "
                   "submitting thread is not pinned for "
                << (several ? "them" : "it") << "\n";
    }
    break;
  }

  case host_numa_mode::fixed:
    for (auto device_id : device_ids) {
      host_numa_nodes[device_id] = host_numa_fixed_node;
    }
    // The driver maps external memory for the first device of the context
    // only, so the mapping needs a context per device.
    if (benchmark->hostMemoryMapSupported()) {
      benchmark->createContextPerDevice();
      host_buffers_from = host_buffer_source::placed;
    } else {
      std::cerr << "WARNING: the driver does not report "
                   "ZE_extension_external_memmap_sysmem, so host buffers "
                   "cannot be placed on node "
                << *host_numa_fixed_node
                << " and come from the node of device 0; only the "
                   "submitting thread is pinned\n";
    }
    break;
  }

  if (!run_all_host && !submission_node() && device_ids.size() > 1) {
    std::cerr << "NOTE: the selected devices take their host buffers from "
                 "different NUMA nodes, so the submitting thread is not "
                 "pinned\n";
  }
}

// In a shared context every host buffer comes from the node of the first
// device of the context, device 0. Name the selected devices that sit on
// another node, so that a figure crossing the interconnect says so.
void ZeBandwidth::note_shared_context_placement(void) {
  if (numa_support::online_nodes().size() < 2) {
    return;
  }
  const int first_node = device_location(benchmark->_devices[0]).numa_node;
  if (first_node < 0) {
    return;
  }

  std::vector<uint32_t> remote;
  for (auto device_id : device_ids) {
    const int node = device_location(benchmark->_devices[device_id]).numa_node;
    if (node >= 0 && node != first_node) {
      remote.push_back(device_id);
    }
  }
  if (remote.empty()) {
    return;
  }

  const bool several = remote.size() > 1;
  std::cerr << "NOTE: device" << (several ? "s" : "");
  for (auto device_id : remote) {
    std::cerr << " " << device_id;
  }
  std::cerr << (several ? " take their" : " takes its")
            << " host buffers from NUMA node " << first_node
            << ", the node of device 0, so " << (several ? "their" : "its")
            << " transfers cross the interconnect; --hostNuma=auto gives "
               "each device host buffers on its own node\n";
}

void ZeBandwidth::print_host_placement(void) {
  info() << "Host NUMA placement: mode=";
  switch (host_numa) {
  case host_numa_mode::automatic:
    info() << "auto";
    break;
  case host_numa_mode::none:
    info() << "none";
    break;
  case host_numa_mode::fixed:
    info() << "node " << *host_numa_fixed_node;
    break;
  }

  info() << ", host buffers=";
  switch (host_buffers_from) {
  case host_buffer_source::shared_context: {
    const int first_node = device_location(benchmark->_devices[0]).numa_node;
    info() << "shared context";
    if (first_node >= 0 && numa_support::online_nodes().size() >= 2) {
      info() << ", all from node " << first_node << " (device 0)";
    }
    break;
  }
  case host_buffer_source::per_device_context:
  case host_buffer_source::placed:
    info() << (host_buffers_from == host_buffer_source::placed
                   ? "placed, per-device context"
                   : "per-device context");
    for (auto device_id : device_ids) {
      info() << ", device " << device_id << " -> ";
      if (host_numa_nodes[device_id]) {
        info() << "node " << *host_numa_nodes[device_id];
      } else {
        info() << "node unknown";
      }
    }
    break;
  }
  info() << "\n";
}

constexpr int host_buffer_fill_byte = 0x5a;

// Timed host buffers only; staging and verification buffers come straight
// from the device's context. The CPU writes every timed host buffer, so no
// copy reads memory the application never wrote.
void ZeBandwidth::allocate_host_buffer(uint32_t device_id, size_t size,
                                       void **ptr) {
  allocate_host_buffer_memory(device_id, size, ptr);
  std::memset(*ptr, host_buffer_fill_byte, size);
  flush_host_buffer(*ptr, size);
}

// Some hosts serve device reads of lines still held in the CPU caches far
// below the link rate, so every CPU write of a timed host buffer is followed
// by a flush and the copies read it from memory.
void ZeBandwidth::flush_host_buffer(const void *ptr, size_t size) {
#if defined(__x86_64__) || defined(_M_X64)
  constexpr uintptr_t cache_line = 64;
  const uintptr_t begin = reinterpret_cast<uintptr_t>(ptr) & ~(cache_line - 1);
  const uintptr_t end = reinterpret_cast<uintptr_t>(ptr) + size;
  for (uintptr_t line = begin; line < end; line += cache_line) {
    _mm_clflush(reinterpret_cast<const void *>(line));
  }
  _mm_mfence();
#else
  (void)ptr;
  (void)size;
#endif
}

constexpr size_t device_fill_chunk = 64 * 1024 * 1024;

// Every timed device buffer gets the ramp that -v writes, before any copy, so
// a Device->Host copy never reads memory nothing wrote and moves the same data
// with or without -v.
void ZeBandwidth::allocate_device_buffer(uint32_t device_id, size_t size,
                                         void **ptr) {
  benchmark->memoryAlloc(device_id, size, ptr);
  write_device_ramp(device_id, *ptr, size, false);
}

// The chunk is a multiple of the ramp period, so copying it to every chunk
// offset writes one continuous ramp. A verified Host->Device destination gets
// the complement, so a copy that never lands fails the check.
void ZeBandwidth::write_device_ramp(uint32_t device_id, void *buffer,
                                    size_t size, bool complement) {
  const size_t chunk = std::min(size, device_fill_chunk);
  void *staging = nullptr;
  benchmark->memoryAllocHost(device_id, chunk, &staging);
  unsigned char *staging_bytes = static_cast<unsigned char *>(staging);
  for (size_t offset = 0; offset < chunk; offset++) {
    staging_bytes[offset] =
        static_cast<unsigned char>(complement ? ~offset : offset);
  }

  char *device_bytes = static_cast<char *>(buffer);
  for (size_t offset = 0; offset < size; offset += chunk) {
    run_setup_copy(device_id, device_bytes + offset, staging,
                   std::min(chunk, size - offset));
  }
  benchmark->memoryFree(staging);
}

void ZeBandwidth::allocate_host_buffer_memory(uint32_t device_id, size_t size,
                                              void **ptr) {
  if (host_buffers_from == host_buffer_source::placed) {
    std::string error;
    size_t mapped_bytes = 0;
    void *system_memory = numa_support::allocate_on_node(
        size, *host_numa_fixed_node, mapped_bytes, error);
    if (system_memory != nullptr) {
      const ze_result_t result = benchmark->memoryAllocHostMapped(
          device_id, system_memory, mapped_bytes, ptr);
      if (result == ZE_RESULT_SUCCESS) {
        placed_host_buffers[*ptr] = mapped_bytes;
        return;
      }
      numa_support::free_on_node(system_memory, mapped_bytes);
      std::ostringstream message;
      message << "zeMemAllocHost refused the mapping (0x" << std::hex
              << static_cast<uint32_t>(result) << ")";
      error = message.str();
    }
    if (!host_placement_failure_reported) {
      host_placement_failure_reported = true;
      std::cerr << "WARNING: a host buffer of device " << device_id
                << " could not be placed on NUMA node " << *host_numa_fixed_node
                << " (" << error
                << ") and comes from the device's own node instead; further "
                   "failures are not reported\n";
    }
  }
  benchmark->memoryAllocHost(device_id, size, ptr);
}

void ZeBandwidth::free_host_buffer(void *ptr) {
  // The mapped memory has to outlive the host allocation made from it.
  benchmark->memoryFree(ptr);
  const auto placed = placed_host_buffers.find(ptr);
  if (placed != placed_host_buffers.end()) {
    numa_support::free_on_node(ptr, placed->second);
    placed_host_buffers.erase(placed);
  }
}

std::optional<int> ZeBandwidth::submission_node(void) const {
  std::optional<int> node;
  for (auto device_id : device_ids) {
    const std::optional<int> &device_node = host_numa_nodes[device_id];
    if (!device_node || (node && *device_node != *node)) {
      return std::nullopt;
    }
    node = device_node;
  }
  return node;
}

void ZeBandwidth::report_cpu_bind(const numa_support::ScopedCpuBind &bind,
                                  const std::optional<int> &node) {
  if (!node || bind.active() || cpu_bind_failure_reported) {
    return;
  }
  cpu_bind_failure_reported = true;
  std::cerr << "NOTE: the submitting thread could not be pinned to NUMA node "
            << *node << ": " << bind.error() << "\n";
}

void ZeBandwidth::signal_wait_events(void) {
  for (auto wait_event : unique_wait_events) {
    SUCCESS_OR_TERMINATE(zeEventHostSignal(wait_event));
  }
}

// Releases first_device before the others, so that a host timer started for
// it does not include the signals of the other contexts.
void ZeBandwidth::signal_wait_events(uint32_t first_device) {
  const ze_event_handle_t first = wait_events[first_device];
  SUCCESS_OR_TERMINATE(zeEventHostSignal(first));
  for (auto wait_event : unique_wait_events) {
    if (wait_event != first) {
      SUCCESS_OR_TERMINATE(zeEventHostSignal(wait_event));
    }
  }
}

void ZeBandwidth::reset_wait_events(void) {
  for (auto wait_event : unique_wait_events) {
    SUCCESS_OR_TERMINATE(zeEventHostReset(wait_event));
  }
}

bool ZeBandwidth::any_kernel_test(void) const {
  return run_host2dev_kernel || run_dev2host_kernel ||
         run_bidirectional_kernel || (run_all_host && all_host_use_kernel);
}

//---------------------------------------------------------------------
// GPU timestamp helpers. timerResolution is nanoseconds per cycle for
// ZE_STRUCTURE_TYPE_DEVICE_PROPERTIES, which is the stype requested in
// ze_bandwidth_query_engines(); ZE_STRUCTURE_TYPE_DEVICE_PROPERTIES_1_2
// reports cycles per second instead and would need a division here.
//---------------------------------------------------------------------
long double ZeBandwidth::ticks_to_nsec(uint64_t ticks, uint32_t device_id) {
  return static_cast<long double>(ticks) *
         static_cast<long double>(device_properties[device_id].timerResolution);
}

long double ZeBandwidth::timestamp_delta_nsec(uint64_t start, uint64_t end,
                                              uint32_t device_id) {
  const uint32_t valid_bits =
      device_properties[device_id].kernelTimestampValidBits;
  const uint64_t max_value =
      (valid_bits >= 64) ? ~0ULL : ~(~0ULL << valid_bits);
  const uint64_t ticks =
      (end >= start) ? (end - start) : ((max_value - start) + end + 1);

  return ticks_to_nsec(ticks, device_id);
}

void ZeBandwidth::event_timestamps(ze_event_handle_t event_handle,
                                   uint64_t &start, uint64_t &end) {
  ze_kernel_timestamp_result_t timestamp = {};
  SUCCESS_OR_TERMINATE(zeEventQueryKernelTimestamp(event_handle, &timestamp));

  // The global domain is a free running device clock, so it is the only one
  // comparable between two different engines.
  start = timestamp.global.kernelStart;
  end = timestamp.global.kernelEnd;
}

//---------------------------------------------------------------------
// How long two operations on one device were in flight together. Both
// timestamps must come from the same device: the global domain is a free
// running per device clock, so spans from different devices cannot be
// compared and cross device interference cannot be measured this way.
//---------------------------------------------------------------------
long double ZeBandwidth::event_overlap_nsec(ze_event_handle_t first,
                                            ze_event_handle_t second,
                                            uint32_t device_id) {
  uint64_t start0 = 0;
  uint64_t end0 = 0;
  uint64_t start1 = 0;
  uint64_t end1 = 0;
  event_timestamps(first, start0, end0);
  event_timestamps(second, start1, end1);

  const int64_t end0_offset = tick_offset(end0, start0, device_id);
  const int64_t start1_offset = tick_offset(start1, start0, device_id);
  const int64_t end1_offset = tick_offset(end1, start0, device_id);

  // A pair the device could not have produced is dropped, not guessed.
  if (end0_offset < 0 || end1_offset < start1_offset) {
    return 0.0L;
  }

  const int64_t zero = 0;
  const int64_t overlap = std::max(zero, std::min(end0_offset, end1_offset) -
                                             std::max(zero, start1_offset));
  return ticks_to_nsec(static_cast<uint64_t>(overlap), device_id);
}

long double ZeBandwidth::event_time_nsec(ze_event_handle_t event_handle,
                                         uint32_t device_id) {
  uint64_t start = 0;
  uint64_t end = 0;
  event_timestamps(event_handle, start, end);
  return timestamp_delta_nsec(start, end, device_id);
}

void ZeBandwidth::calculate_metrics(
    long double total_time_nsec,     /* Units in nanoseconds */
    long double total_data_transfer, /* Units in bytes */
    long double &total_bandwidth, long double &total_latency,
    uint32_t iterations) {
  long double total_time_s;
  const uint32_t divisor = (iterations > 0) ? iterations : number_iterations;

  total_time_s = total_time_nsec / 1e9;
  total_bandwidth = (total_data_transfer / total_time_s) / ONE_GB;
  total_latency = total_time_nsec / (1e3 * divisor);
}

std::ostream &ZeBandwidth::info(void) {
  return csv_output ? std::cerr : std::cout;
}

void ZeBandwidth::print_csv_header(const char *extra_column) {
  csv_extra_column = (extra_column != nullptr);

  std::cout << "Transfer_size,Bandwidth_(GBPS),Latency_(usec)";
  if (csv_extra_column) {
    std::cout << "," << extra_column;
  }
  std::cout << std::endl;
}

void ZeBandwidth::print_results(size_t buffer_size, long double total_bandwidth,
                                long double total_latency,
                                std::string direction_string,
                                const char *extra_label,
                                long double extra_value,
                                const char *direction_label) {
  if (number_samples <= 1) {
    write_results(buffer_size, total_bandwidth, total_latency, direction_string,
                  extra_label, extra_value, direction_label);
    return;
  }

  SampleRow &row =
      sample_row(buffer_size, direction_string, extra_label, direction_label);
  row.bandwidth.push_back(total_bandwidth);
  row.latency.push_back(total_latency);
  row.extra.push_back(extra_value);
}

//---------------------------------------------------------------------
// A line with no value in a sample, such as a device whose iterations were all
// dropped, keeps its place, and its median is over the samples it has a value
// in.
//---------------------------------------------------------------------
void ZeBandwidth::skip_results(size_t buffer_size,
                               const std::string &direction_string) {
  if (number_samples > 1) {
    sample_row(buffer_size, direction_string, nullptr, nullptr);
  }
}

ZeBandwidth::SampleRow &
ZeBandwidth::sample_row(size_t buffer_size, const std::string &direction_string,
                        const char *extra_label, const char *direction_label) {
  const std::string label = (direction_label != nullptr) ? direction_label : "";
  auto row = std::find_if(
      sample_rows.begin(), sample_rows.end(), [&](const SampleRow &candidate) {
        return candidate.buffer_size == buffer_size &&
               candidate.direction_string == direction_string &&
               candidate.direction_label == label;
      });
  if (row == sample_rows.end()) {
    sample_rows.push_back(
        {buffer_size, direction_string, extra_label, label, {}, {}, {}});
    return sample_rows.back();
  }
  if (row->extra_label == nullptr) {
    row->extra_label = extra_label;
  }
  return *row;
}

static long double median(std::vector<long double> values) {
  std::sort(values.begin(), values.end());
  const size_t middle = values.size() / 2;
  return (values.size() % 2) ? values[middle]
                             : (values[middle - 1] + values[middle]) / 2;
}

void ZeBandwidth::print_sample_medians(void) {
  for (const SampleRow &row : sample_rows) {
    if (row.bandwidth.empty()) {
      continue;
    }
    write_results(row.buffer_size, median(row.bandwidth), median(row.latency),
                  row.direction_string, row.extra_label, median(row.extra),
                  row.direction_label.empty() ? nullptr
                                              : row.direction_label.c_str());
  }
  sample_rows.clear();
}

void ZeBandwidth::write_results(size_t buffer_size, long double total_bandwidth,
                                long double total_latency,
                                const std::string &direction_string,
                                const char *extra_label,
                                long double extra_value,
                                const char *direction_label) {
  if (csv_output) {
    std::cout << buffer_size << "," << std::setprecision(6) << total_bandwidth
              << "," << std::setprecision(2) << total_latency;
    // Keep the column count fixed: rows with no value for the extra column
    // still emit the separator so that positional parsers stay aligned.
    if (csv_extra_column) {
      std::cout << ",";
      if (extra_label != nullptr) {
        std::cout << std::setprecision(3) << extra_value;
      } else if (direction_label != nullptr) {
        std::cout << direction_label;
      }
    }
    std::cout << std::endl;
  } else {
    std::cout << direction_string << std::fixed << std::setw(10) << buffer_size
              << "]:  BW = " << std::setw(9) << std::setprecision(6)
              << total_bandwidth << " GBPS  Latency = " << std::setw(9)
              << std::setprecision(2) << total_latency << " usec";
    if (extra_label != nullptr) {
      std::cout << "  " << extra_label << " = " << std::setprecision(3)
                << extra_value;
    }
    if (direction_label != nullptr) {
      std::cout << "  " << direction_label;
    }
    std::cout << std::endl;
  }
}

//---------------------------------------------------------------------
// Stages one copy through the setup bundle of the device that owns the
// memory. Every setup and verification copy goes through here, so none of
// them can end up issuing a copy on another device's engine.
//---------------------------------------------------------------------
void ZeBandwidth::run_setup_copy(uint32_t device_id, void *destination,
                                 void *source, size_t bytes) {
  ze_command_list_handle_t list = command_list_setup[device_id];
  ze_command_queue_handle_t queue = command_queue_setup[device_id];

  SUCCESS_OR_TERMINATE(zeCommandListAppendMemoryCopy(
      list, destination, source, bytes, nullptr, 0, nullptr));
  benchmark->commandListClose(list);
  benchmark->commandQueueExecuteCommandList(queue, 1, &list);
  benchmark->commandQueueSynchronize(queue);
  benchmark->commandListReset(list);
}

void ZeBandwidth::transfer_size_test(
    size_t size, std::vector<void *> &destination_buffer,
    std::vector<void *> &source_buffer,
    std::vector<long double> &device_times_nsec, long double &total_time_nsec,
    bool use_h2d_slot, uint32_t warmup) {
  size_t element_size = sizeof(uint8_t);
  size_t buffer_size = element_size * size;

  // The measured direction picks the slot, so --h2dEngine and --d2hEngine
  // always name the engine that carries the copy they are named for.
  auto &queue = use_h2d_slot ? command_queue : command_queue1;
  auto &list = use_h2d_slot ? command_list : command_list1;

  if (use_immediate_command_list == false) {
    for (auto device_id : device_ids) {
      SUCCESS_OR_TERMINATE(zeCommandListAppendMemoryCopy(
          list[device_id], destination_buffer[device_id],
          source_buffer[device_id], buffer_size,
          use_event_timer ? event[device_id] : nullptr, 1,
          &wait_events[device_id]));
    }

    for (auto device_id : device_ids) {
      benchmark->commandListClose(list[device_id]);
    }

    // warm-up
    for (uint32_t i = 0; i < warmup; i++) {
      for (auto device_id : device_ids) {
        if (use_event_timer) {
          SUCCESS_OR_TERMINATE(zeEventHostReset(event[device_id]));
        }
        benchmark->commandQueueExecuteCommandList(queue[device_id], 1,
                                                  &list[device_id]);
      }

      signal_wait_events();

      for (auto device_id : device_ids) {
        benchmark->commandQueueSynchronize(queue[device_id]);
      }

      reset_wait_events();
    }

    Timer<std::chrono::nanoseconds::period> timer;
    std::vector<Timer<std::chrono::nanoseconds::period>> timers(
        benchmark->_devices.size());

    timer.start();
    for (uint32_t i = 0; i < number_iterations; i++) {
      for (auto device_id : device_ids) {
        // A timestamp event re-signalled without a reset reports a stale
        // value, so it has to be cleared on every iteration.
        if (use_event_timer) {
          SUCCESS_OR_TERMINATE(zeEventHostReset(event[device_id]));
        }
        benchmark->commandQueueExecuteCommandList(queue[device_id], 1,
                                                  &list[device_id]);
      }

      for (auto device_id : device_ids) {
        timers[device_id].start();
      }

      signal_wait_events();

      for (auto device_id : device_ids) {
        benchmark->commandQueueSynchronize(queue[device_id]);

        timers[device_id].end();
        if (use_event_timer) {
          device_times_nsec[device_id] +=
              event_time_nsec(event[device_id], device_id);
        } else {
          device_times_nsec[device_id] +=
              timers[device_id].period_minus_overhead();
        }
      }

      reset_wait_events();
    }
    timer.end();

    total_time_nsec = timer.period_minus_overhead();

    for (auto device_id : device_ids) {
      benchmark->commandListReset(list[device_id]);
    }
  } else {
    // warm-up
    for (uint32_t i = 0; i < warmup; i++) {
      for (auto device_id : device_ids) {
        SUCCESS_OR_TERMINATE(zeEventHostReset(event[device_id]));
        SUCCESS_OR_TERMINATE(zeCommandListAppendMemoryCopy(
            list[device_id], destination_buffer[device_id],
            source_buffer[device_id], buffer_size, event[device_id], 1,
            &wait_events[device_id]));
      }

      signal_wait_events();

      for (auto device_id : device_ids) {
        SUCCESS_OR_TERMINATE(
            zeEventHostSynchronize(event[device_id], UINT64_MAX));
      }

      reset_wait_events();
    }

    Timer<std::chrono::nanoseconds::period> timer;
    std::vector<Timer<std::chrono::nanoseconds::period>> timers(
        benchmark->_devices.size());

    timer.start();
    for (uint32_t i = 0; i < number_iterations; i++) {
      for (auto device_id : device_ids) {
        SUCCESS_OR_TERMINATE(zeEventHostReset(event[device_id]));
        SUCCESS_OR_TERMINATE(zeCommandListAppendMemoryCopy(
            list[device_id], destination_buffer[device_id],
            source_buffer[device_id], buffer_size, event[device_id], 1,
            &wait_events[device_id]));
      }

      for (auto device_id : device_ids) {
        timers[device_id].start();
      }

      signal_wait_events();

      for (auto device_id : device_ids) {
        SUCCESS_OR_TERMINATE(
            zeEventHostSynchronize(event[device_id], UINT64_MAX));

        timers[device_id].end();
        if (use_event_timer) {
          device_times_nsec[device_id] +=
              event_time_nsec(event[device_id], device_id);
        } else {
          device_times_nsec[device_id] +=
              timers[device_id].period_minus_overhead();
        }
      }

      reset_wait_events();
    }
    timer.end();

    total_time_nsec = timer.period_minus_overhead();
  }
}

// A host buffer is usable only in its own context, so every device gets its
// own copy of the pattern. A host source is written by the CPU, as in an
// unverified run.
void ZeBandwidth::copy_fill_pattern(size_t size,
                                    std::vector<void *> &source_buffer,
                                    bool source_is_host,
                                    std::vector<void *> &verify_pattern) {
  for (auto device_id : device_ids) {
    benchmark->memoryAllocHost(device_id, size, &verify_pattern[device_id]);
    char *pattern = static_cast<char *>(verify_pattern[device_id]);
    for (size_t i = 0; i < size; i++) {
      pattern[i] = static_cast<char>(i);
    }
    if (source_is_host) {
      std::memcpy(source_buffer[device_id], pattern, size);
      flush_host_buffer(source_buffer[device_id], size);
    } else {
      run_setup_copy(device_id, source_buffer[device_id], pattern, size);
    }
  }
}

void ZeBandwidth::copy_check_pattern(size_t size,
                                     std::vector<void *> &destination_buffer,
                                     std::vector<void *> &verify_pattern) {
  size_t number_of_errors = 0;

  for (auto device_id : device_ids) {
    void *readback = nullptr;
    benchmark->memoryAllocHost(device_id, size, &readback);
    run_setup_copy(device_id, readback, destination_buffer[device_id], size);

    const char *readback_char = static_cast<const char *>(readback);
    const char *pattern = static_cast<const char *>(verify_pattern[device_id]);
    for (size_t i = 0; i < size; i++) {
      if (readback_char[i] != pattern[i]) {
        number_of_errors++;
      }
    }

    benchmark->memoryFree(readback);
    benchmark->memoryFree(verify_pattern[device_id]);
    verify_pattern[device_id] = nullptr;
  }

  if (number_of_errors > 0) {
    throw std::runtime_error("Host memory verification failed ");
  }
  info() << "Verification successful\n";
}

//---------------------------------------------------------------------
// Iterations that survived the wrap check, reporting any that did not.
// Deriving a figure from a short set of iterations against the full iteration
// count would raise the reported bandwidth for every one thrown away.
//---------------------------------------------------------------------
uint32_t ZeBandwidth::report_dropped_iterations(const BidirTimings &timings,
                                                uint32_t device_id) {
  const uint32_t kept = timings.kept_iterations[device_id];
  if (kept < number_iterations) {
    std::cerr << "\tNOTE: [Device " << device_id << "] "
              << (number_iterations - kept) << " of " << number_iterations
              << " iterations were dropped on a wrapped timestamp\n";
  }
  return kept;
}

//---------------------------------------------------------------------
// A tick expressed relative to a reference tick from the same device. The
// counter is kernelTimestampValidBits wide and wraps; a single iteration lasts
// milliseconds against a wrap period of minutes, so every true difference
// within one iteration is far below half the counter range. Reading the modular
// difference as signed therefore recovers the correct order and magnitude
// even when the counter rolled over between the two operations, which a raw
// comparison of two individually unwrapped intervals cannot do.
//---------------------------------------------------------------------
int64_t ZeBandwidth::tick_offset(uint64_t tick, uint64_t reference,
                                 uint32_t device_id) {
  const uint32_t valid_bits =
      device_properties[device_id].kernelTimestampValidBits;
  if (valid_bits == 0 || valid_bits >= 64) {
    return static_cast<int64_t>(tick - reference);
  }

  const uint64_t range = 1ULL << valid_bits;
  const uint64_t difference = (tick - reference) & (range - 1);
  return (difference > (range >> 1)) ? -static_cast<int64_t>(range - difference)
                                     : static_cast<int64_t>(difference);
}

void ZeBandwidth::accumulate_bidir_iteration(
    uint32_t device_id, Timer<std::chrono::nanoseconds::period> &timer0,
    Timer<std::chrono::nanoseconds::period> &timer1, BidirTimings &timings) {
  if (use_event_timer) {
    uint64_t start0 = 0;
    uint64_t end0 = 0;
    uint64_t start1 = 0;
    uint64_t end1 = 0;
    event_timestamps(event[device_id], start0, end0);
    event_timestamps(event1[device_id], start1, end1);

    // Everything is measured from direction 0's start, so a rollover anywhere
    // inside the iteration cancels instead of producing a span close to the
    // width of the counter.
    const int64_t end0_offset = tick_offset(end0, start0, device_id);
    const int64_t start1_offset = tick_offset(start1, start0, device_id);
    const int64_t end1_offset = tick_offset(end1, start0, device_id);

    // Neither direction can end before it started. Anything else is a
    // timestamp pair the device could not have produced, so the whole iteration
    // is dropped rather than guessed.
    if (end0_offset < 0 || end1_offset < start1_offset) {
      return;
    }

    const int64_t zero = 0;
    const int64_t span =
        std::max(end0_offset, end1_offset) - std::min(zero, start1_offset);
    const int64_t overlap = std::max(zero, std::min(end0_offset, end1_offset) -
                                               std::max(zero, start1_offset));

    timings.direction0_nsec[device_id] +=
        ticks_to_nsec(static_cast<uint64_t>(end0_offset), device_id);
    timings.direction1_nsec[device_id] += ticks_to_nsec(
        static_cast<uint64_t>(end1_offset - start1_offset), device_id);
    timings.overlap_nsec[device_id] +=
        ticks_to_nsec(static_cast<uint64_t>(overlap), device_id);
    timings.span_nsec[device_id] +=
        ticks_to_nsec(static_cast<uint64_t>(span), device_id);
    timings.kept_iterations[device_id]++;
  } else {
    const long double time0 = timer0.period_minus_overhead();
    const long double time1 = timer1.period_minus_overhead();

    timings.direction0_nsec[device_id] += time0;
    timings.direction1_nsec[device_id] += time1;
    timings.span_nsec[device_id] += std::max(time0, time1);
    timings.kept_iterations[device_id]++;
  }
}

void ZeBandwidth::transfer_bidir_size_test(
    size_t size, size_t size1, std::vector<void *> &destination_buffer,
    std::vector<void *> &source_buffer,
    std::vector<void *> &destination_buffer1,
    std::vector<void *> &source_buffer1, BidirTimings &timings,
    long double &total_time_nsec, bool use_h2d_slot, uint32_t warmup) {
  size_t element_size = sizeof(uint8_t);
  size_t buffer_size = element_size * size;
  size_t buffer_size1 = element_size * size1;

  // Direction 0 is the measured one, so it takes the slot named for its
  // direction and the interfering copy takes the other. Events stay bound to
  // the direction rather than to the slot: accumulate_bidir_iteration reads
  // event/event1 as direction 0/1.
  auto &queue = use_h2d_slot ? command_queue : command_queue1;
  auto &list = use_h2d_slot ? command_list : command_list1;
  auto &queue_interfering = use_h2d_slot ? command_queue1 : command_queue;
  auto &list_interfering = use_h2d_slot ? command_list1 : command_list;

  // Direction 1 carries the interfering traffic and is never shorter than
  // direction 0, so draining direction 0 first keeps its timer honest.
  if (use_immediate_command_list == false) {
    for (auto device_id : device_ids) {
      SUCCESS_OR_TERMINATE(zeCommandListAppendMemoryCopy(
          list[device_id], destination_buffer[device_id],
          source_buffer[device_id], buffer_size,
          use_event_timer ? event[device_id] : nullptr, 1,
          &wait_events[device_id]));
    }

    for (auto device_id : device_ids) {
      benchmark->commandListClose(list[device_id]);
    }

    for (auto device_id : device_ids) {
      SUCCESS_OR_TERMINATE(zeCommandListAppendMemoryCopy(
          list_interfering[device_id], destination_buffer1[device_id],
          source_buffer1[device_id], buffer_size1,
          use_event_timer ? event1[device_id] : nullptr, 1,
          &wait_events[device_id]));
    }

    for (auto device_id : device_ids) {
      benchmark->commandListClose(list_interfering[device_id]);
    }

    // warm-up
    for (uint32_t i = 0; i < warmup; i++) {
      for (auto device_id : device_ids) {
        if (use_event_timer) {
          SUCCESS_OR_TERMINATE(zeEventHostReset(event[device_id]));
          SUCCESS_OR_TERMINATE(zeEventHostReset(event1[device_id]));
        }
        benchmark->commandQueueExecuteCommandList(queue[device_id], 1,
                                                  &list[device_id]);
        benchmark->commandQueueExecuteCommandList(
            queue_interfering[device_id], 1, &list_interfering[device_id]);
      }

      signal_wait_events();

      for (auto device_id : device_ids) {
        benchmark->commandQueueSynchronize(queue[device_id]);
        benchmark->commandQueueSynchronize(queue_interfering[device_id]);
      }

      reset_wait_events();
    }

    Timer<std::chrono::nanoseconds::period> timer;
    std::vector<Timer<std::chrono::nanoseconds::period>> timers(
        benchmark->_devices.size());
    std::vector<Timer<std::chrono::nanoseconds::period>> timers1(
        benchmark->_devices.size());

    timer.start();
    for (uint32_t i = 0; i < number_iterations; i++) {
      for (auto device_id : device_ids) {
        if (use_event_timer) {
          SUCCESS_OR_TERMINATE(zeEventHostReset(event[device_id]));
          SUCCESS_OR_TERMINATE(zeEventHostReset(event1[device_id]));
        }
        benchmark->commandQueueExecuteCommandList(queue[device_id], 1,
                                                  &list[device_id]);
        benchmark->commandQueueExecuteCommandList(
            queue_interfering[device_id], 1, &list_interfering[device_id]);
      }

      for (auto device_id : device_ids) {
        timers[device_id].start();
        timers1[device_id].start();
      }

      signal_wait_events();

      for (auto device_id : device_ids) {
        benchmark->commandQueueSynchronize(queue[device_id]);
        timers[device_id].end();
        benchmark->commandQueueSynchronize(queue_interfering[device_id]);
        timers1[device_id].end();

        accumulate_bidir_iteration(device_id, timers[device_id],
                                   timers1[device_id], timings);
      }

      reset_wait_events();
    }
    timer.end();

    total_time_nsec = timer.period_minus_overhead();

    for (auto device_id : device_ids) {
      benchmark->commandListReset(list[device_id]);
      benchmark->commandListReset(list_interfering[device_id]);
    }
  } else {
    // warm-up
    for (uint32_t i = 0; i < warmup; i++) {
      for (auto device_id : device_ids) {
        SUCCESS_OR_TERMINATE(zeEventHostReset(event[device_id]));
        SUCCESS_OR_TERMINATE(zeEventHostReset(event1[device_id]));
        SUCCESS_OR_TERMINATE(zeCommandListAppendMemoryCopy(
            list[device_id], destination_buffer[device_id],
            source_buffer[device_id], buffer_size, event[device_id], 1,
            &wait_events[device_id]));
        SUCCESS_OR_TERMINATE(zeCommandListAppendMemoryCopy(
            list_interfering[device_id], destination_buffer1[device_id],
            source_buffer1[device_id], buffer_size1, event1[device_id], 1,
            &wait_events[device_id]));
      }

      signal_wait_events();

      for (auto device_id : device_ids) {
        SUCCESS_OR_TERMINATE(
            zeEventHostSynchronize(event[device_id], UINT64_MAX));
        SUCCESS_OR_TERMINATE(
            zeEventHostSynchronize(event1[device_id], UINT64_MAX));
      }

      reset_wait_events();
    }

    Timer<std::chrono::nanoseconds::period> timer;
    std::vector<Timer<std::chrono::nanoseconds::period>> timers(
        benchmark->_devices.size());
    std::vector<Timer<std::chrono::nanoseconds::period>> timers1(
        benchmark->_devices.size());

    timer.start();
    for (uint32_t i = 0; i < number_iterations; i++) {
      for (auto device_id : device_ids) {
        SUCCESS_OR_TERMINATE(zeEventHostReset(event[device_id]));
        SUCCESS_OR_TERMINATE(zeEventHostReset(event1[device_id]));
        SUCCESS_OR_TERMINATE(zeCommandListAppendMemoryCopy(
            list[device_id], destination_buffer[device_id],
            source_buffer[device_id], buffer_size, event[device_id], 1,
            &wait_events[device_id]));
        SUCCESS_OR_TERMINATE(zeCommandListAppendMemoryCopy(
            list_interfering[device_id], destination_buffer1[device_id],
            source_buffer1[device_id], buffer_size1, event1[device_id], 1,
            &wait_events[device_id]));
      }

      for (auto device_id : device_ids) {
        timers[device_id].start();
        timers1[device_id].start();
      }

      signal_wait_events();

      for (auto device_id : device_ids) {
        SUCCESS_OR_TERMINATE(
            zeEventHostSynchronize(event[device_id], UINT64_MAX));
        timers[device_id].end();
        SUCCESS_OR_TERMINATE(
            zeEventHostSynchronize(event1[device_id], UINT64_MAX));
        timers1[device_id].end();

        accumulate_bidir_iteration(device_id, timers[device_id],
                                   timers1[device_id], timings);
      }

      reset_wait_events();
    }
    timer.end();

    total_time_nsec = timer.period_minus_overhead();
  }
}

void ZeBandwidth::test_host2device(void) {
  long double total_bandwidth = 0.0;
  long double total_latency = 0.0;

  info() << std::endl;
  info() << "HOST-TO-DEVICE BANDWIDTH AND LATENCY" << std::endl;
  if (csv_output) {
    print_csv_header(nullptr);
  }

  for (auto size : transfer_size) {
    std::vector<std::vector<long double>> device_times_nsec(
        number_samples,
        std::vector<long double>(benchmark->_devices.size(), 0.0L));
    std::vector<long double> total_time_nsec(number_samples, 0.0L);

    if (!device_size_fits(size, size, std::to_string(size).c_str()) ||
        !host_size_fits(
            (verify ? 2 * device_ids.size() + 1 : device_ids.size()) * size,
            std::to_string(size).c_str())) {
      continue;
    }

    for (auto device_id : device_ids) {
      allocate_device_buffer(device_id, size, &device_buffers[device_id]);
      allocate_host_buffer(device_id, size, &host_buffers[device_id]);
    }

    std::vector<void *> verify_pattern(benchmark->_devices.size(), nullptr);
    if (verify) {
      copy_fill_pattern(size, host_buffers, true, verify_pattern);
      for (auto device_id : device_ids) {
        write_device_ramp(device_id, device_buffers[device_id], size, true);
      }
    }

    for (uint32_t sample = 0; sample < number_samples; sample++) {
      transfer_size_test(size, device_buffers, host_buffers,
                         device_times_nsec[sample], total_time_nsec[sample],
                         true, sample_warmup(sample));
    }

    if (verify) {
      copy_check_pattern(size, device_buffers, verify_pattern);
    }

    info() << "-----------------------------------------------------"
              "---------------------------\n";
    info() << "Host->Device\n";
    for (auto device_id : device_ids) {
      benchmark->memoryFree(device_buffers[device_id]);
      free_host_buffer(host_buffers[device_id]);
    }

    for (uint32_t sample = 0; sample < number_samples; sample++) {
      for (auto device_id : device_ids) {
        calculate_metrics(device_times_nsec[sample][device_id],
                          static_cast<long double>(size * number_iterations),
                          total_bandwidth, total_latency);
        print_results(size, total_bandwidth, total_latency,
                      "\t[Device " + std::to_string(device_id) + " ");
      }

      calculate_metrics(total_time_nsec[sample],
                        static_cast<long double>(device_ids.size() * size *
                                                 number_iterations),
                        total_bandwidth, total_latency);
      print_results(size * device_ids.size(), total_bandwidth, total_latency,
                    "[Total    ");
    }
    print_sample_medians();
    info() << "-----------------------------------------------------"
              "---------------------------\n";
  }
}

void ZeBandwidth::test_device2host(void) {
  long double total_bandwidth = 0.0;
  long double total_latency = 0.0;

  info() << std::endl;
  info() << "DEVICE-TO-HOST BANDWIDTH AND LATENCY" << std::endl;
  if (csv_output) {
    print_csv_header(nullptr);
  }

  for (auto size : transfer_size) {
    std::vector<std::vector<long double>> device_times_nsec(
        number_samples,
        std::vector<long double>(benchmark->_devices.size(), 0.0L));
    std::vector<long double> total_time_nsec(number_samples, 0.0L);

    if (!device_size_fits(size, size, std::to_string(size).c_str()) ||
        !host_size_fits(
            (verify ? 2 * device_ids.size() + 1 : device_ids.size()) * size,
            std::to_string(size).c_str())) {
      continue;
    }

    for (auto device_id : device_ids) {
      allocate_device_buffer(device_id, size, &device_buffers[device_id]);
      allocate_host_buffer(device_id, size, &host_buffers[device_id]);
    }

    std::vector<void *> verify_pattern(benchmark->_devices.size(), nullptr);
    if (verify) {
      copy_fill_pattern(size, device_buffers, false, verify_pattern);
    }

    for (uint32_t sample = 0; sample < number_samples; sample++) {
      transfer_size_test(size, host_buffers, device_buffers,
                         device_times_nsec[sample], total_time_nsec[sample],
                         false, sample_warmup(sample));
    }

    if (verify) {
      copy_check_pattern(size, host_buffers, verify_pattern);
    }

    info() << "-----------------------------------------------------"
              "---------------------------\n";
    info() << "Device->Host\n";
    for (auto device_id : device_ids) {
      benchmark->memoryFree(device_buffers[device_id]);
      free_host_buffer(host_buffers[device_id]);
    }

    for (uint32_t sample = 0; sample < number_samples; sample++) {
      for (auto device_id : device_ids) {
        calculate_metrics(device_times_nsec[sample][device_id],
                          static_cast<long double>(size * number_iterations),
                          total_bandwidth, total_latency);
        print_results(size, total_bandwidth, total_latency,
                      "\t[Device " + std::to_string(device_id) + " ");
      }

      calculate_metrics(total_time_nsec[sample],
                        static_cast<long double>(device_ids.size() * size *
                                                 number_iterations),
                        total_bandwidth, total_latency);
      print_results(size * device_ids.size(), total_bandwidth, total_latency,
                    "[Total    ");
    }
    print_sample_medians();
    info() << "-----------------------------------------------------"
              "---------------------------\n";
  }
}

//---------------------------------------------------------------------
// Whether a per-device allocation fits, leaving room for the driver's own
// allocations rather than filling the device. A size that does not fit is
// skipped with the budget printed, rather than failing in the allocator part
// way through a size ladder.
//---------------------------------------------------------------------
bool ZeBandwidth::device_size_fits(size_t largest_allocation,
                                   size_t device_bytes, const char *what) {
  // Total memory is not the only limit: a driver caps a single allocation
  // well below it, and that cap is what a doubled interference buffer hits
  // first. Checking only the total lets the run reach the allocator and abort.
  for (auto device_id : device_ids) {
    const uint64_t cap = device_properties[device_id].maxMemAllocSize;
    if (static_cast<uint64_t>(largest_allocation) > cap) {
      std::cerr << "\t[skipped " << what << ": one allocation of "
                << (largest_allocation >> 20) << " MB exceeds the "
                << (cap >> 20) << " MB single allocation limit of device "
                << device_id << "]\n";
      size_skipped = true;
      return false;
    }
  }

  uint64_t smallest = UINT64_MAX;
  for (auto device_id : device_ids) {
    smallest = std::min(smallest, device_memory_size[device_id]);
  }

  const uint64_t budget = (smallest / 100) * device_memory_headroom_percent;
  if (static_cast<uint64_t>(device_bytes) <= budget) {
    return true;
  }

  std::cerr << "\t[skipped " << what << ": needs " << (device_bytes >> 20)
            << " MB on a device, budget is " << (budget >> 20) << " MB of "
            << (smallest >> 20) << " MB]\n";
  size_skipped = true;
  return false;
}

//---------------------------------------------------------------------
// Whether the summed host allocation fits in what the host has left. The
// multi device tests pin a host buffer per device, so the host side grows
// with the device count and can run out long before device memory does.
// MemAvailable is the kernel's own estimate of what can be handed out
// without swapping, which is the closest thing to the right budget here.
//---------------------------------------------------------------------
bool ZeBandwidth::host_size_fits(size_t host_bytes, const char *what) {
#ifdef __linux__
  std::ifstream meminfo("/proc/meminfo");
  std::string key;
  uint64_t available_kb = 0;

  while (meminfo >> key) {
    if (key == "MemAvailable:") {
      if (!(meminfo >> available_kb)) {
        available_kb = 0;
      }
      break;
    }
  }

  if (available_kb == 0) {
    return true;
  }

  const uint64_t budget =
      ((available_kb * 1024) / 100) * device_memory_headroom_percent;
  if (static_cast<uint64_t>(host_bytes) <= budget) {
    return true;
  }

  std::cerr << "\t[skipped " << what << ": needs " << (host_bytes >> 20)
            << " MB of host memory, budget is " << (budget >> 20) << " MB]\n";
  size_skipped = true;
  return false;
#else
  (void)host_bytes;
  (void)what;
  return true;
#endif
}

void ZeBandwidth::test_bidir(void) {
  long double total_bandwidth = 0.0;
  long double total_latency = 0.0;

  info() << std::endl;
  info() << "BIDIRECTIONAL HOST-TO-DEVICE/DEVICE-TO-HOST BANDWIDTH AND LATENCY"
         << std::endl;
  if (csv_output) {
    print_csv_header(use_event_timer ? "Overlap" : nullptr);
  }

  for (auto size : transfer_size) {
    if (!device_size_fits(size, 2 * size, std::to_string(size).c_str()) ||
        !host_size_fits(2 * size * device_ids.size(),
                        std::to_string(size).c_str())) {
      continue;
    }
    std::vector<BidirTimings> timings(number_samples);
    std::vector<long double> total_time_nsec(number_samples, 0.0L);

    for (auto device_id : device_ids) {
      allocate_device_buffer(device_id, size, &device_buffers[device_id]);
      allocate_host_buffer(device_id, size, &host_buffers[device_id]);
      allocate_device_buffer(device_id, size, &device_buffers_bidir[device_id]);
      allocate_host_buffer(device_id, size, &host_buffers_bidir[device_id]);
    }

    for (uint32_t sample = 0; sample < number_samples; sample++) {
      timings[sample].reset(benchmark->_devices.size());
      transfer_bidir_size_test(size, size, device_buffers, host_buffers,
                               host_buffers_bidir, device_buffers_bidir,
                               timings[sample], total_time_nsec[sample], true,
                               sample_warmup(sample));
    }

    info() << "-----------------------------------------------------"
              "---------------------------\n";
    info() << "Host<->Device\n";
    for (auto device_id : device_ids) {
      benchmark->memoryFree(device_buffers[device_id]);
      free_host_buffer(host_buffers[device_id]);
      benchmark->memoryFree(device_buffers_bidir[device_id]);
      free_host_buffer(host_buffers_bidir[device_id]);
    }

    for (uint32_t sample = 0; sample < number_samples; sample++) {
      for (auto device_id : device_ids) {
        const uint32_t kept =
            report_dropped_iterations(timings[sample], device_id);
        if (kept == 0) {
          std::cerr << "\t[Device " << device_id
                    << " has no result: every iteration was dropped]\n";
          skip_results(size, "\t[Device " + std::to_string(device_id) + " ");
          continue;
        }
        calculate_metrics(timings[sample].span_nsec[device_id],
                          static_cast<long double>(2 * size) * kept,
                          total_bandwidth, total_latency, kept);
        long double overlap = 0.0L;
        if (timings[sample].span_nsec[device_id] > 0.0L) {
          overlap = timings[sample].overlap_nsec[device_id] /
                    timings[sample].span_nsec[device_id];
        }
        print_results(size, total_bandwidth, total_latency,
                      "\t[Device " + std::to_string(device_id) + " ",
                      use_event_timer ? "overlap" : nullptr, overlap);
        if (use_event_timer && overlap < 0.90L) {
          std::cerr << "\tWARNING: the two directions overlapped for only "
                    << std::setprecision(3) << overlap
                    << " of the run, the aggregate figure is not full duplex\n";
        }
      }

      calculate_metrics(total_time_nsec[sample],
                        static_cast<long double>(device_ids.size() * 2 * size *
                                                 number_iterations),
                        total_bandwidth, total_latency);
      print_results(size * device_ids.size(), total_bandwidth, total_latency,
                    "[Total    ");
    }
    print_sample_medians();
    info() << "-----------------------------------------------------"
              "---------------------------\n";
  }
}

//---------------------------------------------------------------------
// Bidirectional run where only one direction is reported. The interfering
// copy is twice the size so that it outlives the measured copy, otherwise
// the tail of the measured copy would run unopposed.
//---------------------------------------------------------------------
void ZeBandwidth::test_bidir_measured(bool measure_h2d) {
  long double total_bandwidth = 0.0;
  long double total_latency = 0.0;
  const char *measured_name = measure_h2d ? "HOST-TO-DEVICE" : "DEVICE-TO-HOST";
  const char *interfering_name =
      measure_h2d ? "DEVICE-TO-HOST" : "HOST-TO-DEVICE";

  info() << std::endl;
  info() << "BIDIRECTIONAL " << measured_name
         << " BANDWIDTH AND LATENCY (measured while " << interfering_name
         << " runs at twice the size)" << std::endl;
  if (csv_output) {
    print_csv_header(use_event_timer ? "Coverage" : nullptr);
  }

  for (auto size : transfer_size) {
    const size_t size_interference = 2 * size;
    if (!device_size_fits(size_interference, size + size_interference,
                          std::to_string(size).c_str()) ||
        !host_size_fits((size + size_interference) * device_ids.size(),
                        std::to_string(size).c_str())) {
      continue;
    }
    std::vector<BidirTimings> timings(number_samples);
    long double total_time_nsec = 0;

    for (auto device_id : device_ids) {
      allocate_device_buffer(device_id, size, &device_buffers[device_id]);
      allocate_host_buffer(device_id, size, &host_buffers[device_id]);
      allocate_device_buffer(device_id, size_interference,
                             &device_buffers_bidir[device_id]);
      allocate_host_buffer(device_id, size_interference,
                           &host_buffers_bidir[device_id]);
    }

    for (uint32_t sample = 0; sample < number_samples; sample++) {
      timings[sample].reset(benchmark->_devices.size());
      if (measure_h2d) {
        transfer_bidir_size_test(size, size_interference, device_buffers,
                                 host_buffers, host_buffers_bidir,
                                 device_buffers_bidir, timings[sample],
                                 total_time_nsec, true, sample_warmup(sample));
      } else {
        transfer_bidir_size_test(size, size_interference, host_buffers,
                                 device_buffers, device_buffers_bidir,
                                 host_buffers_bidir, timings[sample],
                                 total_time_nsec, false, sample_warmup(sample));
      }
    }

    info() << "-----------------------------------------------------"
              "---------------------------\n";
    info() << (measure_h2d ? "Host->Device" : "Device->Host")
           << " (bidirectional)\n";
    for (auto device_id : device_ids) {
      benchmark->memoryFree(device_buffers[device_id]);
      free_host_buffer(host_buffers[device_id]);
      benchmark->memoryFree(device_buffers_bidir[device_id]);
      free_host_buffer(host_buffers_bidir[device_id]);
    }

    for (uint32_t sample = 0; sample < number_samples; sample++) {
      const BidirTimings &sample_timings = timings[sample];
      for (auto device_id : device_ids) {
        const uint32_t kept =
            report_dropped_iterations(sample_timings, device_id);
        if (kept == 0) {
          std::cerr << "\t[Device " << device_id
                    << " has no result: every iteration was dropped]\n";
          skip_results(size, "\t[Device " + std::to_string(device_id) + " ");
          continue;
        }
        calculate_metrics(sample_timings.direction0_nsec[device_id],
                          static_cast<long double>(size) * kept,
                          total_bandwidth, total_latency, kept);

        // The interfering copy is deliberately longer, so the useful figure is
        // how much of the measured copy was contended, not the union overlap.
        long double coverage = 0.0L;
        if (sample_timings.direction0_nsec[device_id] > 0.0L) {
          coverage = sample_timings.overlap_nsec[device_id] /
                     sample_timings.direction0_nsec[device_id];
        }
        print_results(size, total_bandwidth, total_latency,
                      "\t[Device " + std::to_string(device_id) + " ",
                      use_event_timer ? "coverage" : nullptr, coverage);
        if (use_event_timer && coverage < 0.95L) {
          std::cerr << "\tWARNING: the measured copy was contended for only "
                    << std::setprecision(3) << coverage << " of its duration\n";
        }
      }
    }
    print_sample_medians();
    info() << "-----------------------------------------------------"
              "---------------------------\n";
  }
}

//---------------------------------------------------------------------
// Engine validation. Out of range selections are rejected rather than
// clamped: silently falling back to the first engine would report a single
// engine used twice as if it were two engines running in parallel.
//---------------------------------------------------------------------
bool ZeBandwidth::resolve_engine_names(
    const std::vector<EngineId> &engines,
    const std::vector<std::vector<EngineId>> &other_devices) {
  bool resolved = true;

  if (!h2d_engine_name.empty() &&
      !find_engine(h2d_engine_name, engines, command_queue_group_ordinal,
                   command_queue_index)) {
    std::cerr << "Unknown engine '" << h2d_engine_name << "' for --h2dEngine\n";
    resolved = false;
  }

  if (!d2h_engine_name.empty() &&
      !find_engine(d2h_engine_name, engines, command_queue_group_ordinal1,
                   command_queue_index1)) {
    std::cerr << "Unknown engine '" << d2h_engine_name << "' for --d2hEngine\n";
    resolved = false;
  }

  if (!resolved || (!h2d_engine_name.empty() && !d2h_engine_name.empty())) {
    return resolved;
  }

  // A test that drives one engine takes it from whichever name was given, so
  // that naming only the direction it measures is enough. A test that drives
  // two moves the unnamed direction to a different engine, so that naming one
  // direction does not serialise the run. Naming both runs them as named.
  const bool h2d_named = !h2d_engine_name.empty();
  if (!uses_two_engines()) {
    if (h2d_named) {
      command_queue_group_ordinal1 = command_queue_group_ordinal;
      command_queue_index1 = command_queue_index;
    } else {
      command_queue_group_ordinal = command_queue_group_ordinal1;
      command_queue_index = command_queue_index1;
    }
  } else if (h2d_named) {
    pick_other_engine(
        engines, other_devices,
        {h2d_engine_name, command_queue_group_ordinal, command_queue_index},
        false, command_queue_group_ordinal1, command_queue_index1);
  } else {
    pick_other_engine(
        engines, other_devices,
        {d2h_engine_name, command_queue_group_ordinal1, command_queue_index1},
        true, command_queue_group_ordinal, command_queue_index);
  }

  return resolved;
}

bool ZeBandwidth::uses_two_engines(void) const {
  return run_bidirectional || run_bidir_h2d || run_bidir_d2h ||
         (run_all_host && all_host_bidirectional && !all_host_use_kernel);
}

//---------------------------------------------------------------------
// Two directions on one engine serialise, so the result is not full duplex.
// The run is still allowed, because it is the control case that shows the
// overlap metric collapsing to zero, but it has to say so unprompted: the
// overlap and coverage columns only appear under --useEvents, and without
// them nothing else distinguishes this from a real bidirectional figure.
//---------------------------------------------------------------------
void ZeBandwidth::warn_if_directions_share_engine(
    const std::string &engine_label) {
  if (!uses_two_engines() ||
      command_queue_group_ordinal != command_queue_group_ordinal1 ||
      command_queue_index != command_queue_index1) {
    return;
  }

  if (copy_offload_hint(command_queue_group_ordinal)) {
    std::cerr << "NOTE: both directions use " << engine_label
              << ", so the driver decides which copy engines they run on;\n"
                 "      --useEvents reports whether they overlapped.\n";
    return;
  }

  std::cerr << "WARNING: both directions were placed on " << engine_label
            << ", so they serialise and the reported figure is not full "
               "duplex.\n         Name a second engine to measure both "
               "directions at once, for example --h2dEngine=bcs0 "
               "--d2hEngine=ccs0.\n";
}

std::vector<ze_command_queue_group_properties_t>
ZeBandwidth::queue_group_properties(uint32_t device_id) {
  uint32_t num_queue_groups = 0;
  benchmark->deviceGetCommandQueueGroupProperties(device_id, &num_queue_groups,
                                                  nullptr);
  std::vector<ze_command_queue_group_properties_t> properties(
      num_queue_groups,
      {ZE_STRUCTURE_TYPE_COMMAND_QUEUE_GROUP_PROPERTIES, nullptr});
  benchmark->deviceGetCommandQueueGroupProperties(device_id, &num_queue_groups,
                                                  properties.data());
  return properties;
}

//---------------------------------------------------------------------
// With the default engines, a test that drives two engines puts
// Host-to-Device on the first copy engine and Device-to-Host on the second
// one, or on the compute engine when the device has a single copy engine, so
// the two directions do not serialise on one engine. Every selected device
// must expose both engines at the same queues, otherwise the run keeps the
// first engine of group 0 with the copy offload hint.
//---------------------------------------------------------------------
void ZeBandwidth::select_default_engine_pair(
    const std::vector<EngineId> &engines,
    const std::vector<std::vector<EngineId>> &other_devices) {
  if (!uses_two_engines() || enable_engine_names ||
      enable_fixed_ordinal_index) {
    return;
  }

  EngineId h2d, d2h;
  if (!default_engine_pair_of(engines, h2d, d2h) ||
      !on_every_device(h2d, other_devices) ||
      !on_every_device(d2h, other_devices)) {
    return;
  }

  command_queue_group_ordinal = h2d.ordinal;
  command_queue_index = h2d.index;
  command_queue_group_ordinal1 = d2h.ordinal;
  command_queue_index1 = d2h.index;
  default_engine_pair = true;
}

//---------------------------------------------------------------------
// With the default engines, copies on compute command lists carry the copy
// offload hint, so the driver may route them to copy engines. Named engines
// and the default pair of a two engine test run as selected.
//---------------------------------------------------------------------
bool ZeBandwidth::copy_offload_hint(uint32_t ordinal) const {
  return !any_kernel_test() && !enable_engine_names &&
         !enable_fixed_ordinal_index && !default_engine_pair &&
         queue_is_ccs(queueProperties[ordinal].flags);
}

void ZeBandwidth::create_command_list(uint32_t device_id, uint32_t ordinal,
                                      ze_command_list_handle_t *list) {
  ze_command_list_desc_t command_list_description{};
  command_list_description.stype = ZE_STRUCTURE_TYPE_COMMAND_LIST_DESC;
  command_list_description.commandQueueGroupOrdinal = ordinal;
  command_list_description.flags = ZE_COMMAND_LIST_FLAG_IN_ORDER;
  if (copy_offload_hint(ordinal)) {
    command_list_description.flags |= ZE_COMMAND_LIST_FLAG_COPY_OFFLOAD_HINT;
  }

  SUCCESS_OR_TERMINATE(zeCommandListCreate(benchmark->deviceContext(device_id),
                                           benchmark->_devices[device_id],
                                           &command_list_description, list));
}

void ZeBandwidth::validate_numeric_engines(uint32_t num_queue_groups) {
  bool valid = true;

  if (command_queue_group_ordinal >= num_queue_groups ||
      command_queue_group_ordinal1 >= num_queue_groups) {
    std::cerr << "Command queue group out of range, the device exposes "
              << num_queue_groups << " groups\n";
    valid = false;
  } else {
    if (command_queue_index >=
        queueProperties[command_queue_group_ordinal].numQueues) {
      std::cerr << "Command queue index " << command_queue_index
                << " is not valid for group " << command_queue_group_ordinal
                << ", which has "
                << queueProperties[command_queue_group_ordinal].numQueues
                << " queues\n";
      valid = false;
    }
    if (command_queue_index1 >=
        queueProperties[command_queue_group_ordinal1].numQueues) {
      std::cerr << "Command queue index " << command_queue_index1
                << " is not valid for group " << command_queue_group_ordinal1
                << ", which has "
                << queueProperties[command_queue_group_ordinal1].numQueues
                << " queues\n";
      valid = false;
    }
  }

  if (!valid) {
    exit(-1);
  }
}

//---------------------------------------------------------------------
// The kernel driven tests append a launch, which a copy only queue group
// cannot execute.
//---------------------------------------------------------------------
bool ZeBandwidth::h2d_slot_needs_compute(void) const {
  return run_host2dev_kernel || run_bidirectional_kernel ||
         (run_all_host && all_host_use_kernel &&
          all_host_measures_on_h2d_slot());
}

bool ZeBandwidth::d2h_slot_needs_compute(void) const {
  return run_dev2host_kernel || (run_all_host && all_host_use_kernel &&
                                 !all_host_measures_on_h2d_slot());
}

void ZeBandwidth::validate_compute_engines(
    const std::vector<EngineId> &engines) {
  bool valid = true;

  if (h2d_slot_needs_compute() &&
      !queue_is_ccs(queueProperties[command_queue_group_ordinal].flags)) {
    std::cerr << "Test requires a compute engine but "
              << engine_label(engines, command_queue_group_ordinal,
                              command_queue_index)
              << " was selected for the Host-to-Device direction\n";
    valid = false;
  }

  if (d2h_slot_needs_compute() &&
      !queue_is_ccs(queueProperties[command_queue_group_ordinal1].flags)) {
    std::cerr << "Test requires a compute engine but "
              << engine_label(engines, command_queue_group_ordinal1,
                              command_queue_index1)
              << " was selected for the Device-to-Host direction\n";
    valid = false;
  }

  // The split direction kernel is one dispatch on one queue, so a second
  // engine cannot be honoured. Accepting it silently would report a single
  // engine result as though two engines had been used.
  const bool single_engine_kernel =
      run_bidirectional_kernel ||
      (run_all_host && all_host_use_kernel && all_host_bidirectional);

  if (single_engine_kernel &&
      (command_queue_group_ordinal != command_queue_group_ordinal1 ||
       command_queue_index != command_queue_index1)) {
    std::cerr << "This test issues a single kernel that carries both "
                 "directions, so it runs on one engine, but "
              << engine_label(engines, command_queue_group_ordinal,
                              command_queue_index)
              << " and "
              << engine_label(engines, command_queue_group_ordinal1,
                              command_queue_index1)
              << " were selected. Name one engine, or use a copy engine test "
                 "for two engines.\n";
    valid = false;
  }

  if (!valid) {
    print_engine_list(engines);
    exit(-1);
  }
}

//---------------------------------------------------------------------
// Engines are resolved once, from the first selected device. Every other
// selected device is then checked against that choice, because a host may
// mix devices with different queue group layouts and the multi device tests
// take every enumerated device by default. Without this the mismatch would
// surface as a bare abort inside zeCommandQueueCreate, naming no device.
//---------------------------------------------------------------------
void ZeBandwidth::validate_additional_devices(void) {
  bool valid = true;

  for (size_t i = 1; i < device_ids.size(); i++) {
    const uint32_t device_id = device_ids[i];

    const std::vector<ze_command_queue_group_properties_t> properties =
        queue_group_properties(device_id);
    const uint32_t num_queue_groups = static_cast<uint32_t>(properties.size());

    auto check_slot = [&](uint32_t ordinal, uint32_t index, bool needs_compute,
                          const char *direction) {
      if (ordinal >= num_queue_groups) {
        std::cerr << "[Device " << device_id << "] group " << ordinal
                  << " selected for the " << direction
                  << " direction does not exist, the device exposes "
                  << num_queue_groups << " groups\n";
        valid = false;
        return;
      }
      if (index >= properties[ordinal].numQueues) {
        std::cerr << "[Device " << device_id << "] queue index " << index
                  << " selected for the " << direction
                  << " direction is not valid for group " << ordinal
                  << ", which has " << properties[ordinal].numQueues
                  << " queues\n";
        valid = false;
        return;
      }
      if (needs_compute && !queue_is_ccs(properties[ordinal].flags)) {
        std::cerr << "[Device " << device_id << "] group " << ordinal
                  << " selected for the " << direction
                  << " direction is not a compute group, which the kernel "
                     "driven tests require\n";
        valid = false;
      }
    };

    check_slot(command_queue_group_ordinal, command_queue_index,
               h2d_slot_needs_compute(), "Host-to-Device");
    check_slot(command_queue_group_ordinal1, command_queue_index1,
               d2h_slot_needs_compute(), "Device-to-Host");
  }

  if (!valid) {
    std::cerr << "Engines are selected once and used on every device, so pass "
                 "-d to restrict the run to devices that share a layout.\n";
    exit(-1);
  }
}

//---------------------------------------------------------------------
// Utility function to query queue group properties
//---------------------------------------------------------------------
void ZeBandwidth::ze_bandwidth_query_engines() {
  // Engine naming and validation are driven by the first selected device.
  // They must not be repeated per device, or a value rejected for one device
  // would already have been overwritten by the time the next is checked.
  uint32_t numQueueGroups = 0;
  benchmark->deviceGetCommandQueueGroupProperties(device_ids[0],
                                                  &numQueueGroups, nullptr);

  if (numQueueGroups == 0) {
    info() << " No queue groups found\n" << std::endl;
    exit(0);
  }

  queueProperties.assign(
      numQueueGroups,
      {ZE_STRUCTURE_TYPE_COMMAND_QUEUE_GROUP_PROPERTIES, nullptr});
  benchmark->deviceGetCommandQueueGroupProperties(
      device_ids[0], &numQueueGroups, queueProperties.data());

  const std::vector<EngineId> engines = enumerate_engines(queueProperties);

  for (uint32_t i = 0; i < numQueueGroups; i++) {
    const bool is_ccs = queue_is_ccs(queueProperties[i].flags);
    const bool is_bcs = queue_is_bcs(queueProperties[i].flags);
    if (!is_ccs && !is_bcs) {
      continue;
    }

    info() << " Group " << i << (is_ccs ? " (compute): " : " (copy): ")
           << queueProperties[i].numQueues << " queues ->";
    for (const auto &engine : engines) {
      if (engine.ordinal == i) {
        info() << " " << engine.name;
      }
    }
    info() << "\n";
  }

  std::vector<std::vector<EngineId>> other_devices;
  for (size_t i = 1; i < device_ids.size(); i++) {
    other_devices.push_back(
        enumerate_engines(queue_group_properties(device_ids[i])));
  }

  select_default_engine_pair(engines, other_devices);

  if (enable_engine_names) {
    if (!resolve_engine_names(engines, other_devices)) {
      print_engine_list(engines);
      exit(-1);
    }
  } else {
    validate_numeric_engines(numQueueGroups);
  }

  if (any_kernel_test()) {
    validate_compute_engines(engines);
  }

  validate_additional_devices();

  warn_if_directions_share_engine(
      engine_label(engines, command_queue_group_ordinal, command_queue_index));

  const std::string h2d_offload = copy_offload_hint(command_queue_group_ordinal)
                                      ? " with copy offload"
                                      : "";
  const std::string d2h_offload =
      copy_offload_hint(command_queue_group_ordinal1) ? " with copy offload"
                                                      : "";

  resolve_host_placement();

  device_properties.resize(benchmark->_devices.size());
  device_memory_size.resize(benchmark->_devices.size());

  for (auto device_id : device_ids) {
    const std::vector<EngineId> device_engines =
        (device_id == device_ids[0])
            ? engines
            : enumerate_engines(queue_group_properties(device_id));
    const std::string h2d_label =
        engine_label(device_engines, command_queue_group_ordinal,
                     command_queue_index) +
        h2d_offload;
    const std::string d2h_label =
        engine_label(device_engines, command_queue_group_ordinal1,
                     command_queue_index1) +
        d2h_offload;

    const DeviceLocation location =
        device_location(benchmark->_devices[device_id]);
    if (!location.pci_address.empty()) {
      info() << "[Device " << device_id << "] PCI " << location.pci_address
             << ", NUMA node ";
      if (location.numa_node >= 0) {
        info() << location.numa_node;
      } else {
        info() << "unknown";
      }
      info() << "\n";
    }

    const bool all_host_one_way = run_all_host && !all_host_bidirectional;
    const bool all_host_split_kernel =
        run_all_host && all_host_bidirectional && all_host_use_kernel;
    if (run_host2dev || run_host2dev_kernel ||
        (all_host_one_way && all_host_source_is_host)) {
      info() << "[Device " << device_id << "] Running H2D with " << h2d_label
             << " (" << command_queue_group_ordinal << ","
             << command_queue_index << ")\n";
    }
    if (run_dev2host || run_dev2host_kernel ||
        (all_host_one_way && !all_host_source_is_host)) {
      info() << "[Device " << device_id << "] Running D2H with " << d2h_label
             << " (" << command_queue_group_ordinal1 << ","
             << command_queue_index1 << ")\n";
    }
    if (uses_two_engines()) {
      info() << "[Device " << device_id << "] Running H2D with " << h2d_label
             << " (" << command_queue_group_ordinal << ","
             << command_queue_index << ") and D2H with " << d2h_label << " ("
             << command_queue_group_ordinal1 << "," << command_queue_index1
             << ")\n";
    }
    if (run_bidirectional_kernel || all_host_split_kernel) {
      info() << "[Device " << device_id
             << "] Running bidirectional split kernel with " << h2d_label
             << " (" << command_queue_group_ordinal << ","
             << command_queue_index << ")\n";
    }

    device_properties[device_id] = {};
    device_properties[device_id].stype = ZE_STRUCTURE_TYPE_DEVICE_PROPERTIES;
    SUCCESS_OR_TERMINATE(zeDeviceGetProperties(benchmark->_devices[device_id],
                                               &device_properties[device_id]));

    uint32_t memory_count = 0;
    SUCCESS_OR_TERMINATE(zeDeviceGetMemoryProperties(
        benchmark->_devices[device_id], &memory_count, nullptr));
    std::vector<ze_device_memory_properties_t> memory_properties(
        memory_count, {ZE_STRUCTURE_TYPE_DEVICE_MEMORY_PROPERTIES, nullptr});
    SUCCESS_OR_TERMINATE(
        zeDeviceGetMemoryProperties(benchmark->_devices[device_id],
                                    &memory_count, memory_properties.data()));

    device_memory_size[device_id] = 0;
    for (const auto &memory : memory_properties) {
      device_memory_size[device_id] += memory.totalSize;
    }

    if (use_immediate_command_list == false) {
      benchmark->commandQueueCreate(device_id, command_queue_group_ordinal,
                                    command_queue_index,
                                    &command_queue[device_id]);
      create_command_list(device_id, command_queue_group_ordinal,
                          &command_list[device_id]);

      benchmark->commandQueueCreate(device_id, command_queue_group_ordinal1,
                                    command_queue_index1,
                                    &command_queue1[device_id]);
      create_command_list(device_id, command_queue_group_ordinal1,
                          &command_list1[device_id]);
    } else {
      ze_command_queue_desc_t command_queue_description{};
      command_queue_description.stype = ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC;
      command_queue_description.pNext = nullptr;
      command_queue_description.ordinal = command_queue_group_ordinal;
      command_queue_description.index = command_queue_index;
      command_queue_description.mode = ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS;
      const auto immediate_flags = [this](uint32_t ordinal) {
        ze_command_queue_flags_t flags = ZE_COMMAND_QUEUE_FLAG_IN_ORDER;
        if (copy_offload_hint(ordinal)) {
          flags |= ZE_COMMAND_QUEUE_FLAG_COPY_OFFLOAD_HINT;
        }
        return flags;
      };
      command_queue_description.flags =
          immediate_flags(command_queue_group_ordinal);

      SUCCESS_OR_TERMINATE(zeCommandListCreateImmediate(
          benchmark->deviceContext(device_id), benchmark->_devices[device_id],
          &command_queue_description, &command_list[device_id]));

      command_queue_description.ordinal = command_queue_group_ordinal1;
      command_queue_description.index = command_queue_index1;
      command_queue_description.flags =
          immediate_flags(command_queue_group_ordinal1);
      SUCCESS_OR_TERMINATE(zeCommandListCreateImmediate(
          benchmark->deviceContext(device_id), benchmark->_devices[device_id],
          &command_queue_description, &command_list1[device_id]));
    }
  }

  print_host_placement();

  command_queue_setup.resize(benchmark->_devices.size());
  command_list_setup.resize(benchmark->_devices.size());
  for (auto device_id : device_ids) {
    benchmark->commandQueueCreate(device_id, 0, 0,
                                  &command_queue_setup[device_id]);
    benchmark->commandListCreate(device_id, 0, &command_list_setup[device_id]);
  }

  // The measurement events live in their own pool because requesting kernel
  // timestamps leaves an event duration undefined, while a wait event is only
  // ever used as a host controlled release gate.
  ze_event_pool_desc_t event_pool_desc = {ZE_STRUCTURE_TYPE_EVENT_POOL_DESC};
  event_pool_desc.count = 2;
  event_pool_desc.flags = ZE_EVENT_POOL_FLAG_HOST_VISIBLE;
  if (use_event_timer) {
    event_pool_desc.flags |= ZE_EVENT_POOL_FLAG_KERNEL_TIMESTAMP;
  }

  ze_event_pool_desc_t wait_event_pool_desc = {
      ZE_STRUCTURE_TYPE_EVENT_POOL_DESC};
  wait_event_pool_desc.count = 1;
  wait_event_pool_desc.flags = ZE_EVENT_POOL_FLAG_HOST_VISIBLE;

  ze_event_desc_t event_desc = {ZE_STRUCTURE_TYPE_EVENT_DESC};
  ze_event_desc_t wait_event_desc = {ZE_STRUCTURE_TYPE_EVENT_DESC};
  wait_event_desc.signal = ZE_EVENT_SCOPE_FLAG_HOST;
  wait_event_desc.wait = ZE_EVENT_SCOPE_FLAG_DEVICE;

  event_pools.assign(benchmark->_devices.size(), nullptr);
  wait_events.assign(benchmark->_devices.size(), nullptr);

  for (auto device_id : device_ids) {
    const ze_context_handle_t device_context =
        benchmark->deviceContext(device_id);

    SUCCESS_OR_TERMINATE(zeEventPoolCreate(device_context, &event_pool_desc, 1,
                                           &benchmark->_devices[device_id],
                                           &event_pools[device_id]));
    event_desc.signal = ZE_EVENT_SCOPE_FLAG_DEVICE;
    event_desc.wait = ZE_EVENT_SCOPE_FLAG_HOST;
    event_desc.index = 0;
    SUCCESS_OR_TERMINATE(
        zeEventCreate(event_pools[device_id], &event_desc, &event[device_id]));
    event_desc.index = 1;
    SUCCESS_OR_TERMINATE(
        zeEventCreate(event_pools[device_id], &event_desc, &event1[device_id]));

    // Devices that share a context share its wait event too, so that a shared
    // context keeps a single release gate.
    for (auto other_id : device_ids) {
      if (other_id == device_id) {
        break;
      }
      if (benchmark->deviceContext(other_id) == device_context) {
        wait_events[device_id] = wait_events[other_id];
        break;
      }
    }
    if (wait_events[device_id] == nullptr) {
      const bool shared_context = (device_context == benchmark->context);
      ze_event_pool_handle_t wait_event_pool = nullptr;
      SUCCESS_OR_TERMINATE(zeEventPoolCreate(
          device_context, &wait_event_pool_desc,
          shared_context ? static_cast<uint32_t>(benchmark->_devices.size())
                         : 1,
          shared_context ? benchmark->_devices.data()
                         : &benchmark->_devices[device_id],
          &wait_event_pool));
      SUCCESS_OR_TERMINATE(zeEventCreate(wait_event_pool, &wait_event_desc,
                                         &wait_events[device_id]));
      wait_event_pools.push_back(wait_event_pool);
      unique_wait_events.push_back(wait_events[device_id]);
    }
  }
}

int main(int argc, char **argv) {
  ZeBandwidth bw;
  size_t default_size;
  srand(1);

  bw.parse_arguments(argc, argv);

  bw.command_queue.resize(bw.benchmark->_devices.size());
  bw.command_queue1.resize(bw.benchmark->_devices.size());
  bw.command_list.resize(bw.benchmark->_devices.size());
  bw.command_list1.resize(bw.benchmark->_devices.size());
  bw.event.resize(bw.benchmark->_devices.size());
  bw.event1.resize(bw.benchmark->_devices.size());

  // The multi device tests are only meaningful across every device, so they
  // opt in to all of them unless -d says otherwise.
  if (bw.device_ids.empty()) {
    if (bw.run_all_host && !bw.device_ids_explicit) {
      for (uint32_t i = 0; i < bw.benchmark->_devices.size(); i++) {
        bw.device_ids.push_back(i);
      }
    } else {
      bw.device_ids.push_back(0);
    }
  }

  bw.ze_bandwidth_query_engines();

  const std::optional<int> submission_node = bw.submission_node();
  const numa_support::ScopedCpuBind submission_bind(submission_node);
  bw.report_cpu_bind(submission_bind, submission_node);

  if (!bw.query_engines) {
    default_size = bw.transfer_lower_limit;
    while (default_size < bw.transfer_upper_limit) {
      bw.transfer_size.push_back(default_size);
      default_size <<= 1;
    }
    bw.transfer_size.push_back(bw.transfer_upper_limit);

    bw.info() << std::endl
              << "Iterations per transfer size = " << bw.number_iterations
              << std::endl;
    if (bw.number_samples > 1) {
      bw.info() << "Samples per transfer size = " << bw.number_samples
                << ", each value printed is the median of the samples"
                << std::endl;
    }

    bw.device_buffers.resize(bw.benchmark->_devices.size());
    bw.device_buffers_bidir.resize(bw.benchmark->_devices.size());
    bw.host_buffers.resize(bw.benchmark->_devices.size());
    bw.host_buffers_bidir.resize(bw.benchmark->_devices.size());

    if (bw.any_kernel_test()) {
      bw.kernel_init();
    }

    if (bw.run_host2dev) {
      bw.test_host2device();
    }

    if (bw.run_dev2host) {
      bw.test_device2host();
    }

    if (bw.run_bidirectional) {
      bw.test_bidir();
    }

    if (bw.run_bidir_h2d) {
      bw.test_bidir_measured(true);
    }

    if (bw.run_bidir_d2h) {
      bw.test_bidir_measured(false);
    }

    if (bw.run_host2dev_kernel) {
      bw.test_host2device_kernel();
    }

    if (bw.run_dev2host_kernel) {
      bw.test_device2host_kernel();
    }

    if (bw.run_bidirectional_kernel) {
      bw.test_bidir_kernel();
    }

    if (bw.run_all_host) {
      bw.test_all_host();
    }

    if (bw.any_kernel_test()) {
      bw.kernel_cleanup();
    }

    bw.info() << std::endl;

    std::cout << std::flush;
  }
  return bw.size_skipped ? 1 : 0;
}

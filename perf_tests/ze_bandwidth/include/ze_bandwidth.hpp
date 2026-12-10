/*
 *
 * Copyright (C) 2019-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include <chrono>
#include <map>
#include <optional>
#include <string>
#include <level_zero/ze_api.h>
#include "../../common/include/common.hpp"
#include "numa_support.hpp"
#include "ze_app.hpp"

// --hostNuma: automatic gives every device a context of its own, none keeps
// one shared context, fixed places every host buffer on one node.
enum class host_numa_mode { automatic, none, fixed };

// Where the timed host buffers come from.
enum class host_buffer_source { shared_context, per_device_context, placed };

// Level Zero has no name for a queue group, so one is derived from the group
// flags and from the queue index within the group.
struct EngineId {
  std::string name;
  uint32_t ordinal;
  uint32_t index;
};

// Per-device timings collected by a bidirectional run. Direction 0 is the
// measured direction, direction 1 carries the interfering traffic.
struct BidirTimings {
  std::vector<long double> direction0_nsec;
  std::vector<long double> direction1_nsec;
  std::vector<long double> overlap_nsec;
  std::vector<long double> span_nsec;
  // Iterations that contributed to overlap_nsec and span_nsec. A wrapped
  // timestamp drops an iteration, and the data volume has to shrink with it or
  // the reported bandwidth rises for every iteration that was thrown away.
  std::vector<uint32_t> kept_iterations;

  void reset(size_t count) {
    direction0_nsec.assign(count, 0.0L);
    direction1_nsec.assign(count, 0.0L);
    overlap_nsec.assign(count, 0.0L);
    span_nsec.assign(count, 0.0L);
    kept_iterations.assign(count, 0);
  }
};

class ZeBandwidth {
public:
  ZeBandwidth();
  ~ZeBandwidth();
  int parse_arguments(int argc, char **argv);
  void test_host2device(void);
  void test_device2host(void);
  void test_bidir(void);
  void test_bidir_measured(bool measure_h2d);
  void test_host2device_kernel(void);
  void test_device2host_kernel(void);
  void test_bidir_kernel(void);
  void test_all_host(void);
  void kernel_init(void);
  void kernel_cleanup(void);
  void ze_bandwidth_query_engines();
  bool any_kernel_test(void) const;
  // Commentary stream: stdout normally, stderr under --csv, so that stdout
  // carries nothing but the header and the data rows.
  std::ostream &info(void);

  std::vector<size_t> transfer_size;
  std::vector<uint32_t> device_ids{};
  size_t transfer_lower_limit = 1;
  size_t transfer_upper_limit = (1 << 28);
  bool verify = false;
  bool run_host2dev = true;
  bool run_dev2host = true;
  bool run_bidirectional = false;
  bool run_bidir_h2d = false;
  bool run_bidir_d2h = false;
  bool run_host2dev_kernel = false;
  bool run_dev2host_kernel = false;
  bool run_bidirectional_kernel = false;
  bool run_all_host = false;
  bool all_host_source_is_host = false;
  bool all_host_bidirectional = false;
  bool all_host_use_kernel = false;
  bool device_ids_explicit = false;
  bool use_immediate_command_list = false;
  bool use_event_timer = false;
  uint32_t number_iterations = 500;
  uint32_t warmup_iterations = 100;
  // --samples: the -i iterations are measured this many times after one
  // warmup, and every printed value is the median of its samples.
  uint32_t number_samples = 1;
  bool query_engines = false;
  bool enable_fixed_ordinal_index = false;
  bool enable_engine_names = false;
  bool default_engine_pair = false;
  std::string h2d_engine_name;
  std::string d2h_engine_name;
  uint32_t command_queue_group_ordinal = 0;
  uint32_t command_queue_index = 0;
  uint32_t command_queue_group_ordinal1 = 0;
  uint32_t command_queue_index1 = 0;
  bool csv_output = false;
  bool size_skipped = false;

  // The all-host kernel tests copy twice the size on the interfering devices.
  size_t largest_kernel_buffer(void) const {
    return (run_all_host ? 2 : 1) * transfer_upper_limit;
  }
  host_numa_mode host_numa = host_numa_mode::automatic;
  std::optional<int> host_numa_fixed_node;
  bool host_numa_explicit = false;
  std::vector<ze_event_pool_handle_t> event_pools{};
  // Host controlled release gate, one per context: an event cannot be waited
  // on outside its context.
  std::vector<ze_event_pool_handle_t> wait_event_pools{};
  std::vector<ze_event_handle_t> wait_events{};

  std::vector<ze_event_handle_t> event{};
  std::vector<ze_event_handle_t> event1{};

  std::vector<void *> device_buffers;
  std::vector<void *> device_buffers_bidir;
  std::vector<void *> host_buffers;
  std::vector<void *> host_buffers_bidir;

  std::vector<ze_command_queue_handle_t> command_queue{};
  std::vector<ze_command_queue_handle_t> command_queue1{};
  std::vector<ze_command_list_handle_t> command_list{};
  std::vector<ze_command_list_handle_t> command_list1{};

  std::vector<ze_module_handle_t> module_handle{};
  std::vector<ze_kernel_handle_t> kernel_striding{};
  std::vector<ze_kernel_handle_t> kernel_split{};
  std::vector<ze_device_properties_t> device_properties{};

  // The measured direction decides which engine slot carries it, so that
  // --h2dEngine and --d2hEngine always name the engine they say they do. The
  // split direction kernel is a single dispatch and both slots are required to
  // resolve to the same engine, so it can use either.
  bool all_host_measures_on_h2d_slot(void) const {
    return all_host_source_is_host ||
           (all_host_bidirectional && all_host_use_kernel);
  }

  std::vector<uint64_t> device_memory_size{};

  ZeApp *benchmark;

  // Node the submitting thread is pinned to for the whole run: the node all
  // selected devices take their host buffers from, if they share one.
  std::optional<int> submission_node(void) const;
  void report_cpu_bind(const numa_support::ScopedCpuBind &bind,
                       const std::optional<int> &node);

private:
  void resolve_host_placement(void);
  void note_shared_context_placement(void);
  void print_host_placement(void);
  void allocate_host_buffer(uint32_t device_id, size_t size, void **ptr);
  void allocate_device_buffer(uint32_t device_id, size_t size, void **ptr);
  void write_device_ramp(uint32_t device_id, void *buffer, size_t size,
                         bool complement);
  void allocate_host_buffer_memory(uint32_t device_id, size_t size, void **ptr);
  static void flush_host_buffer(const void *ptr, size_t size);
  void free_host_buffer(void *ptr);
  void signal_wait_events(void);
  void signal_wait_events(uint32_t first_device);
  void reset_wait_events(void);

  void transfer_size_test(size_t size, std::vector<void *> &destination_buffer,
                          std::vector<void *> &source_buffer,
                          std::vector<long double> &device_times_nsec,
                          long double &total_time_nsec, bool use_h2d_slot,
                          uint32_t warmup);
  void copy_fill_pattern(size_t size, std::vector<void *> &source_buffer,
                         bool source_is_host,
                         std::vector<void *> &verify_pattern);
  void copy_check_pattern(size_t size, std::vector<void *> &destination_buffer,
                          std::vector<void *> &verify_pattern);
  void transfer_bidir_size_test(size_t size, size_t size1,
                                std::vector<void *> &destination_buffer,
                                std::vector<void *> &source_buffer,
                                std::vector<void *> &destination_buffer1,
                                std::vector<void *> &source_buffer1,
                                BidirTimings &timings,
                                long double &total_time_nsec, bool use_h2d_slot,
                                uint32_t warmup);
  void kernel_transfer_test(size_t size, bool split_direction, void *buffer_a,
                            void *buffer_b, uint32_t device_id,
                            bool use_h2d_slot, uint32_t warmup,
                            size_t &bytes_moved, long double &device_time_nsec);
  bool kernel_launch_config(uint32_t device_id, bool split_direction,
                            size_t size, ze_kernel_handle_t &kernel,
                            ze_group_count_t &group_count,
                            uint32_t &total_threads, uint32_t &chunk_elements,
                            size_t &bytes_moved);
  size_t append_kernel_copy(ze_command_list_handle_t list, uint32_t device_id,
                            bool split_direction, void *buffer_a,
                            void *buffer_b, size_t size,
                            ze_event_handle_t signal_event);
  void allocate_all_host_buffers(size_t size, uint32_t target,
                                 bool second_pair);
  void free_all_host_buffers(bool second_pair);
  bool all_host_size_fits(size_t size, bool second_pair);
  void all_host_verify_target(uint32_t target, size_t bytes_moved,
                              bool split_kernel, bool source_is_host);
  void kernel_verify_split(size_t bytes_moved, void *host_buffer,
                           void *device_buffer, uint32_t device_id);
  void kernel_fill_pattern(uint32_t device_id, void *buffer, size_t bytes,
                           bool buffer_is_host);
  void kernel_fill_split_patterns(uint32_t device_id, void *host_buffer,
                                  void *device_buffer, size_t bytes);
  void kernel_check_pattern(uint32_t device_id, void *buffer, size_t bytes);
  void print_results(size_t buffer_size, long double total_bandwidth,
                     long double total_latency, std::string direction_string,
                     const char *extra_label = nullptr,
                     long double extra_value = 0.0L,
                     const char *direction_label = nullptr);
  void write_results(size_t buffer_size, long double total_bandwidth,
                     long double total_latency,
                     const std::string &direction_string,
                     const char *extra_label, long double extra_value,
                     const char *direction_label);
  void print_split_directions(size_t bytes_moved, long double time_nsec,
                              const std::string &direction_string);
  void skip_results(size_t buffer_size, const std::string &direction_string);
  void print_sample_medians(void);
  uint32_t sample_warmup(uint32_t sample) const {
    return (sample == 0) ? warmup_iterations : 0;
  }
  void print_csv_header(const char *extra_column);
  void calculate_metrics(long double total_time_nsec, /* Units in nanoseconds */
                         long double total_data_transfer, /* Units in bytes */
                         long double &total_bandwidth,
                         long double &total_latency, uint32_t iterations = 0);
  uint32_t report_dropped_iterations(const BidirTimings &timings,
                                     uint32_t device_id);
  bool device_size_fits(size_t largest_allocation, size_t device_bytes,
                        const char *what);
  bool host_size_fits(size_t host_bytes, const char *what);

  void accumulate_bidir_iteration(
      uint32_t device_id, Timer<std::chrono::nanoseconds::period> &timer0,
      Timer<std::chrono::nanoseconds::period> &timer1, BidirTimings &timings);
  long double ticks_to_nsec(uint64_t ticks, uint32_t device_id);
  int64_t tick_offset(uint64_t tick, uint64_t reference, uint32_t device_id);
  long double timestamp_delta_nsec(uint64_t start, uint64_t end,
                                   uint32_t device_id);
  void event_timestamps(ze_event_handle_t event_handle, uint64_t &start,
                        uint64_t &end);
  long double event_time_nsec(ze_event_handle_t event_handle,
                              uint32_t device_id);
  long double event_overlap_nsec(ze_event_handle_t first,
                                 ze_event_handle_t second, uint32_t device_id);

  bool
  resolve_engine_names(const std::vector<EngineId> &engines,
                       const std::vector<std::vector<EngineId>> &other_devices);
  void validate_numeric_engines(uint32_t num_queue_groups);
  void validate_compute_engines(const std::vector<EngineId> &engines);
  void validate_additional_devices(void);
  void warn_if_directions_share_engine(const std::string &engine_label);
  std::vector<ze_command_queue_group_properties_t>
  queue_group_properties(uint32_t device_id);
  void select_default_engine_pair(
      const std::vector<EngineId> &engines,
      const std::vector<std::vector<EngineId>> &other_devices);
  bool uses_two_engines(void) const;
  bool h2d_slot_needs_compute(void) const;
  bool d2h_slot_needs_compute(void) const;
  bool copy_offload_hint(uint32_t ordinal) const;
  void create_command_list(uint32_t device_id, uint32_t ordinal,
                           ze_command_list_handle_t *list);

  bool csv_extra_column = false;

  // With --samples, the values of every result line in each sample, printed
  // as medians after the last sample.
  struct SampleRow {
    size_t buffer_size;
    std::string direction_string;
    const char *extra_label;
    std::string direction_label;
    std::vector<long double> bandwidth;
    std::vector<long double> latency;
    std::vector<long double> extra;
  };
  std::vector<SampleRow> sample_rows{};
  SampleRow &sample_row(size_t buffer_size, const std::string &direction_string,
                        const char *extra_label, const char *direction_label);

  // One bundle per device: a copy is issued on the queue of the device that
  // owns the memory, so setup and verification work for any device in -d.
  std::vector<ze_command_queue_handle_t> command_queue_setup{};
  std::vector<ze_command_list_handle_t> command_list_setup{};
  void run_setup_copy(uint32_t device_id, void *destination, void *source,
                      size_t bytes);
  std::vector<ze_command_queue_group_properties_t> queueProperties;

  // NUMA node the host buffers of each device come from, empty when the
  // devices share a context or the node is unknown.
  std::vector<std::optional<int>> host_numa_nodes{};
  host_buffer_source host_buffers_from = host_buffer_source::shared_context;
  // Host buffers placed with --hostNuma=N, with the mapped length to release
  // once the driver has let go of them.
  std::map<const void *, size_t> placed_host_buffers{};
  bool host_placement_failure_reported = false;
  std::vector<ze_event_handle_t> unique_wait_events{};
  bool cpu_bind_failure_reported = false;
};

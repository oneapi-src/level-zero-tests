/*
 *
 * Copyright (C) 2019-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */
#include "ze_peer.h"

#include <cerrno>
#include <limits>

const std::string version = "2.0";

// clang-format off
static const char *usage_str = R"HELP(
ze_peer: Level Zero microbenchmark to analyze the P2P performance
of a multi-GPU system.

To execute: ze_peer [OPTIONS]

By default, unidirectional transfer bandwidth and latency tests
are executed, for sizes between 8 B and 256 MB, for write and read
operations, between all devices detected in the system, using the
first compute engine in the device.


 OPTIONS:
  -b                          run bidirectional mode. Default: Not set.
  -c                          run continuously until hitting CTRL+C. Default: Not set.
  -i                          number of iterations to run. Default: 50.
  -w                          number of warmup iterations, run once per size before
                              the first sample. -v runs no warmup and ignores -w.
                              Default: -i / 5.
  --samples                   number of samples, each of -i iterations. Every result
                              line is the median of its own values in the samples, so
                              a total line is not recomputed from the other medians.
                              At most 1000. Not supported by the --parallel_* tests.
                              Default: 1.
  -z                          size to run in bytes. Default: 8 B to 268435456 (256 MB)
  -v                          validate data (only 1 iteration is executed). A mismatch
                              makes ze_peer exit with 1. Default: Not set.
  -t                          type of transfer to measure
      transfer_bw             run transfer bandwidth test
      latency                 run latency test
  -o                          operation to perform
      read                    read from remote
      write                   write to remote

 Engine selection:

  -q                          query for number of engines available
  -u                          engine to use (use -q option to see available values).
                              Accepts a comma-separated list of engines when running
                              parallel tests with multiple targets.
 Device selection:

  -d                          comma separated list of destination devices
  -s                          comma separated list of source devices

 Tests:
  --parallel_single_target    Divide the buffer into the number of engines passed
                              with option -u, and perform parallel copies using those
                              engines from the source passed with option -s to a single
                              target specified with option -d.
                              By default, copy is made from device 0 to device 1 using
                              all available engines, copy engines included.
                              Extra options: -x

  --parallel_multiple_targets Perform parallel copies from the source passed with option -s
                              to the targets specified with option -d, each one using a
                              separate engine specified with option -u.
                              By default, copy is made from device 0 to all other devices,
                              using all available engines, copy engines included.
                              Extra options: -x, --divide_buffers

  --parallel_pair_targets     (Experimental) Perform parallel copies from pairs of source
                              and targets each one using a separate engine specified with
                              option -u. Accepts a comma-separated list of pair devices,
                              with source and destination pairs defined with a colon.
                              Example pair list: src1:dst1,src2:dst2
                              Extra options: -x, --divide_buffers

  --all_to_one                For every device as the one device, all other devices
                              copy to it (-o write) or from it (-o read) at the same
                              time, each copy with its own buffers and command list.
                              Bandwidth only. Prints the total of all copies, timed
                              from their common start until the last one completes,
                              and with --useEvents also each copy, timed with GPU
                              timestamps. Extra options: -u, --kernel, --useEvents

  --one_to_all                Like --all_to_one, but the one device copies to (-o write)
                              or from (-o read) every other device. Its copies use
                              the engines passed with -u in turn.

  --divide_buffers            for parallel multiple targets test, divide buffers across available
                              engines specified with option -u.

  -x                          for unidirectional parallel tests, select where to place the queue
      src                     use queue in source
      dst                     use queue in destination

  --ipc                       perform a copy between two devices, specified by options -s and -d,
                              with each device being managed by a separate process.

  --regular_cmdlist           use regular command list instead of immediate

  --kernel                    copy with a kernel that loads from and stores to the
                              buffers, instead of zeCommandListAppendMemoryCopy.
                              The kernel runs on the device that submits the copy:
                              read loads from the remote device, write stores to it.
                              On CRI, bidirectional writes use a throttled kernel.
                              Needs an engine with compute capability (see -q).
                              Unidirectional, bidirectional, IPC, all to one and
                              one to all tests only.
                              Default: Not set.

  --useEvents                 measure with GPU timestamps of the copy instead of the
                              host timer, so submission and host synchronization are
                              not counted. With -b, each direction is timed on its own
                              device and reported on its own line. Bandwidth tests
                              print first the data of both copies divided by the
                              time of the slower one.
                              Single pair, IPC, all to one and one to all tests only.
                              Default: Not set.

  --version                   display version
  -h, --help                  display help message
)HELP";
// clang-format on

// Defaults
bool ZePeer::use_queue_in_destination = false;
bool ZePeer::run_continuously = false;
bool ZePeer::bidirectional = false;
bool ZePeer::validate_results = false;
bool ZePeer::parallel_copy_to_single_target = false;
bool ZePeer::parallel_copy_to_multiple_targets = false;
bool ZePeer::parallel_copy_to_pair_targets = false;
bool ZePeer::parallel_divide_buffers = false;
bool ZePeer::use_immediate_cmdlist = true;
bool ZePeer::use_event_timer = false;
bool ZePeer::use_kernel = false;
bool ZePeer::all_to_one = false;
bool ZePeer::one_to_all = false;
uint32_t ZePeer::number_iterations = 50;
uint32_t ZePeer::number_samples = 1;
bool ZePeer::warm_up_iterations_set = false;
uint32_t ZePeer::number_warm_up_iterations = 0;

const size_t max_elems = 268435456; /* 256 MB */

// A size in bytes: digits only, no trailing characters, not zero, and within
// size_t. Anything else stops the run, so a size is never silently changed.
size_t parse_size(const char *option, int i, int argc, char **argv) {
  const char *value = (i + 1 < argc) ? argv[i + 1] : "";
  char *end = nullptr;
  errno = 0;
  const unsigned long long size = isdigit(static_cast<unsigned char>(value[0]))
                                      ? strtoull(value, &end, 10)
                                      : 0;
  if (size == 0 || end == nullptr || *end != '\0' || errno == ERANGE ||
      size > std::numeric_limits<size_t>::max()) {
    std::cerr << "[ERROR] " << option << ": '" << value
              << "' is not a valid size in bytes (a whole number greater "
                 "than 0)\n";
    exit(-1);
  }
  return static_cast<size_t>(size);
}

uint32_t parse_count(const char *option, int i, int argc, char **argv,
                     uint32_t max_count) {
  const char *value = (i + 1 < argc) ? argv[i + 1] : "";
  char *end = nullptr;
  errno = 0;
  const unsigned long long count = isdigit(static_cast<unsigned char>(value[0]))
                                       ? strtoull(value, &end, 10)
                                       : 0;
  if (count == 0 || end == nullptr || *end != '\0' || errno == ERANGE ||
      count > max_count) {
    std::cerr << "[ERROR] " << option << ": '" << value
              << "' is not a whole number from 1 to " << max_count << "\n";
    exit(-1);
  }
  return static_cast<uint32_t>(count);
}

template <typename T> inline constexpr uint32_t to_u32(T val) {
  return static_cast<uint32_t>(val);
}
template <> inline uint32_t to_u32<const char *>(const char *str) {
  return static_cast<uint32_t>(atoi(str));
}
template <> inline uint32_t to_u32<char *>(char *str) {
  return static_cast<uint32_t>(atoi(str));
}

void stress_handler(int signal) { exit(1); }

void print_results_header(
    std::vector<uint32_t> remote_device_ids,
    std::vector<uint32_t> local_device_ids,
    std::vector<std::pair<uint32_t, uint32_t>> &pair_device_ids,
    peer_test_t test_type, peer_transfer_t transfer_type) {

  std::string test_type_string = "Bandwidth";
  if (test_type == PEER_LATENCY) {
    test_type_string = "Latency";
  }

  std::string transfer_type_string = "Read";
  std::string test_arrow = "<-";
  if (transfer_type == PEER_WRITE) {
    transfer_type_string = "Write";
    test_arrow = "->";
  }
  if (ZePeer::bidirectional) {
    test_arrow = "<->";
  }

  std::stringstream output_stream;
  output_stream << test_type_string << " " << transfer_type_string << " : ";

  if (ZePeer::parallel_copy_to_pair_targets) {
    for (auto pair_device_id : pair_device_ids) {
      output_stream << " (" << pair_device_id.first << ")";
      output_stream << test_arrow;
      output_stream << "(" << pair_device_id.second << ")";
    }
    output_stream << "\n";
  } else {
    output_stream << "Device( ";
    for (auto local_device_id : local_device_ids) {
      output_stream << local_device_id << " ";
    }
    output_stream << ")" << test_arrow;

    output_stream << "Device( ";
    for (auto remote_device_id : remote_device_ids) {
      output_stream << remote_device_id << " ";
    }
    output_stream << ")\n";
  }

  std::cout << output_stream.str();
}

bool run_ipc_test(size_t size_to_run, uint32_t remote_device_id,
                  uint32_t local_device_id, uint32_t queue,
                  peer_test_t test_type, peer_transfer_t transfer_type) {

  if (ZePeer::bidirectional) {
    std::cerr << "[ERROR] Bidirectional mode with IPC tests not implemented\n";
    return false;
  }

  bool passed = true;
  pid_t pid;
  int sv[2];
  if (socketpair(PF_UNIX, SOCK_STREAM, 0, sv) < 0) {
    perror("socketpair");
    exit(1);
  }

  std::vector<uint32_t> remote_device_ids{remote_device_id};
  std::vector<uint32_t> local_device_ids{local_device_id};
  std::vector<std::pair<uint32_t, uint32_t>> pair_device_ids{};
  std::vector<uint32_t> queues{queue};
  print_results_header(remote_device_ids, local_device_ids, pair_device_ids,
                       test_type, transfer_type);

  for (size_t num_elems = 8; num_elems <= max_elems; num_elems *= 2) {
    if (size_to_run != 0) {
      num_elems = size_to_run;
    }
    pid = fork();
    if (pid == 0) {
      pid_t test_pid = fork();
      if (test_pid == 0) {
        ZePeer peer(remote_device_ids, local_device_ids, pair_device_ids,
                    queues);
        if (ZePeer::validate_results) {
          peer.warm_up_iterations = 0;
          peer.number_iterations = 1;
        }

        peer.bandwidth_latency_ipc(test_type, transfer_type,
                                   false /* is_server */, sv[1], num_elems,
                                   local_device_id, remote_device_id);
      } else {
        ZePeer peer(remote_device_ids, local_device_ids, pair_device_ids,
                    queues);
        if (ZePeer::validate_results) {
          peer.warm_up_iterations = 0;
          peer.number_iterations = 1;
        }

        peer.bandwidth_latency_ipc(test_type, transfer_type,
                                   true /* is_server */, sv[0], num_elems,
                                   remote_device_id, local_device_id);
      }
    } else {
      int child_status;
      pid_t child_pid = wait(&child_status);
      if (child_pid <= 0) {
        std::cerr << "Client terminated abruptly with error code "
                  << strerror(errno) << "\n";
        std::terminate();
      }
      if (!WIFEXITED(child_status) || WEXITSTATUS(child_status) != 0) {
        passed = false;
      }
    }
    if (size_to_run != 0) {
      break;
    }
  }
  std::cout << std::endl;

  close(sv[0]);
  close(sv[1]);

  return passed;
}

bool run_test(size_t size_to_run, std::vector<uint32_t> &remote_device_ids,
              std::vector<uint32_t> &local_device_ids,
              std::vector<std::pair<uint32_t, uint32_t>> &pair_device_ids,
              std::vector<uint32_t> &queues, peer_test_t test_type,
              peer_transfer_t transfer_type) {
  print_results_header(remote_device_ids, local_device_ids, pair_device_ids,
                       test_type, transfer_type);

  bool passed = true;

  for (size_t num_elems = 8; num_elems <= max_elems; num_elems *= 2) {
    if (size_to_run != 0) {
      num_elems = size_to_run;
    }
    ZePeer peer(remote_device_ids, local_device_ids, pair_device_ids, queues);
    if (ZePeer::validate_results) {
      peer.warm_up_iterations = 0;
      peer.number_iterations = 1;
    }

    if (peer.run_continuously) {
      struct sigaction sigIntHandler;
      sigIntHandler.sa_handler = stress_handler;
      sigemptyset(&sigIntHandler.sa_mask);
      sigIntHandler.sa_flags = 0;
      sigaction(SIGINT, &sigIntHandler, NULL);
    }

    if (ZePeer::parallel_copy_to_multiple_targets == false &&
        ZePeer::parallel_copy_to_pair_targets == false &&
        ZePeer::parallel_copy_to_single_target == false) {
      if (ZePeer::bidirectional) {
        if (!peer.bidirectional_bandwidth_latency(
                test_type, transfer_type, num_elems, remote_device_ids.front(),
                local_device_ids.front(), queues.front())) {
          passed = false;
        }
      } else {
        if (!peer.bandwidth_latency(test_type, transfer_type, num_elems,
                                    remote_device_ids.front(),
                                    local_device_ids.front(), queues.front())) {
          passed = false;
        }
      }
    } else {
      if (ZePeer::parallel_copy_to_multiple_targets) {
        if (ZePeer::parallel_divide_buffers && queues.size() != 1 &&
            queues.size() % 2) {
          std::cerr
              << "[ERROR] Number of engines passed with option -u needs to be "
              << "divisible by 2 for parallel_multiple_targets test when using"
              << "-l option\n";
          return false;
        }
        if (!peer.bandwidth_latency_parallel_to_multiple_targets(
                test_type, transfer_type, num_elems, remote_device_ids,
                local_device_ids, ZePeer::parallel_divide_buffers)) {
          passed = false;
        }
      } else if (ZePeer::parallel_copy_to_pair_targets) {
        if (ZePeer::parallel_divide_buffers && queues.size() != 1 &&
            queues.size() % 2) {
          std::cerr
              << "[ERROR] Number of engines passed with option -u needs to be "
              << "divisible by 2 for parallel_pair_targets test when using"
              << "-l option\n";
          return false;
        }
        if (!peer.bandwidth_latency_parallel_to_pair_targets(
                test_type, transfer_type, num_elems, pair_device_ids,
                ZePeer::parallel_divide_buffers)) {
          passed = false;
        }
      } else if (ZePeer::parallel_copy_to_single_target) {
        if (remote_device_ids.size() > 1) {
          std::cerr << "[ERROR] Number of dst devices needs to be one "
                    << "for parallel_single_target test\n";
          return false;
        }
        if (local_device_ids.size() > 1) {
          std::cerr << "[ERROR] Number of src devices needs to be one "
                    << "for parallel_single_target test\n";
          return false;
        }
        if (queues.size() != 1 && queues.size() % 2) {
          std::cerr
              << "[ERROR] Number of engines passed with option -u needs to be "
              << "divisible by 2 for parallel_single_target test\n";
          return false;
        }
        if (!peer.bandwidth_latency_parallel_to_single_target(
                test_type, transfer_type, num_elems, remote_device_ids.front(),
                local_device_ids.front())) {
          passed = false;
        }
      }
    }
    if (size_to_run != 0) {
      break;
    }
  }
  std::cout << std::endl;
  return passed;
}

int main(int argc, char **argv) {
  bool run_ipc = false;
  bool queue_placement_set = false;
  std::vector<uint32_t> remote_device_ids{};
  std::vector<uint32_t> local_device_ids{};
  std::vector<std::pair<uint32_t, uint32_t>> pair_device_ids{};
  std::vector<uint32_t> queues{};
  size_t size_to_run = 0;
  peer_transfer_t transfer_type_to_run = PEER_TRANSFER_MAX;
  peer_test_t test_type_to_run = PEER_TEST_MAX;
  uint32_t num_devices = 32;
  bool tests_passed = true;

  auto parse_and_insert = [&](std::string &s,
                              std::vector<uint32_t> &vector_of_indexes) {
    if (isdigit(s[0])) {
      vector_of_indexes.push_back(to_u32(s.c_str()));
    } else {
      std::cerr << usage_str;
      exit(-1);
    }
  };

  auto parse_and_insert_pairs =
      [&](std::string &s,
          std::vector<std::pair<uint32_t, uint32_t>> &vector_of_indexes) {
        size_t pos = 0;
        size_t start = 0;
        const std::string colon = ":";
        std::string device_id_string = "";
        uint32_t local_device_id;
        uint32_t remote_device_id;

        if ((pos = s.find(colon, start)) != std::string::npos) {
          device_id_string = s.substr(start, pos);
          if (isdigit(device_id_string[0])) {
            local_device_id = to_u32(device_id_string.c_str());
          } else {
            std::cerr << usage_str;
            exit(-1);
          }

          start = pos + 1;
          device_id_string = s.substr(start, s.length());
          if (isdigit(device_id_string[0])) {
            remote_device_id = to_u32(device_id_string.c_str());
            vector_of_indexes.push_back(
                std::make_pair(local_device_id, remote_device_id));
          } else {
            std::cerr << usage_str;
            exit(-1);
          }
        } else {
          std::cerr << usage_str;
          exit(-1);
        }
      };

  for (int i = 1; i < argc; i++) {
    if ((strcmp(argv[i], "-h") == 0) || (strcmp(argv[i], "--help") == 0)) {
      std::cout << usage_str;
      exit(0);
    } else if (strcmp(argv[i], "--version") == 0) {
      std::cout << "ze_peer v" << version.c_str() << "\n";
      exit(0);
    } else if ((strcmp(argv[i], "-q") == 0)) {
      ZePeer peer(&num_devices);
      peer.query_engines();
      exit(0);
    } else if ((strcmp(argv[i], "-i") == 0)) {
      if (isdigit(argv[i + 1][0])) {
        ZePeer::number_iterations = to_u32(argv[i + 1]);
      } else {
        std::cout << usage_str;
        exit(-1);
      }
      i++;
    } else if ((strcmp(argv[i], "-w") == 0)) {
      if ((i + 1) < argc &&
          isdigit(static_cast<unsigned char>(argv[i + 1][0]))) {
        ZePeer::number_warm_up_iterations = to_u32(argv[i + 1]);
        ZePeer::warm_up_iterations_set = true;
      } else {
        std::cout << usage_str;
        exit(-1);
      }
      i++;
    } else if ((strcmp(argv[i], "-t") == 0)) {
      if ((i + 1) >= argc) {
        std::cout << usage_str;
        exit(-1);
      }
      if (strcmp(argv[i + 1], "transfer_bw") == 0) {
        test_type_to_run = PEER_BANDWIDTH;
        i++;
      } else if (strcmp(argv[i + 1], "latency") == 0) {
        test_type_to_run = PEER_LATENCY;
        i++;
      } else {
        std::cout << usage_str;
        exit(-1);
      }
    } else if ((strcmp(argv[i], "-o") == 0)) {
      if ((i + 1) >= argc) {
        std::cout << usage_str;
        exit(-1);
      }
      if (strcmp(argv[i + 1], "read") == 0) {
        transfer_type_to_run = PEER_READ;
        i++;
      } else if (strcmp(argv[i + 1], "write") == 0) {
        transfer_type_to_run = PEER_WRITE;
        i++;
      } else {
        std::cout << usage_str;
        exit(-1);
      }
    } else if (strcmp(argv[i], "-c") == 0) {
      ZePeer::run_continuously = true;
    } else if (strcmp(argv[i], "-b") == 0) {
      ZePeer::bidirectional = true;
    } else if ((strcmp(argv[i], "--parallel_single_target") == 0)) {
      ZePeer::parallel_copy_to_single_target = true;
    } else if (strcmp(argv[i], "--parallel_multiple_targets") == 0) {
      ZePeer::parallel_copy_to_multiple_targets = true;
    } else if (strcmp(argv[i], "--parallel_pair_targets") == 0) {
      ZePeer::parallel_copy_to_pair_targets = true;
      std::string pair_device_ids_string = argv[i + 1];
      const std::string comma = ",";

      size_t pos = 0;
      size_t start = 0;
      std::string pair_device_id_string = "";
      while ((pos = pair_device_ids_string.find(comma, start)) !=
             std::string::npos) {
        pair_device_id_string = pair_device_ids_string.substr(start, pos);
        start = pos + 1;
        parse_and_insert_pairs(pair_device_id_string, pair_device_ids);
      }
      pair_device_id_string =
          pair_device_ids_string.substr(start, pair_device_ids_string.length());
      parse_and_insert_pairs(pair_device_id_string, pair_device_ids);
      i++;
    } else if (strcmp(argv[i], "--divide_buffers") == 0) {
      ZePeer::parallel_divide_buffers = true;
    } else if (strcmp(argv[i], "--ipc") == 0) {
      run_ipc = true;
    } else if ((strcmp(argv[i], "-x") == 0)) {
      if ((i + 1) >= argc) {
        std::cout << usage_str;
        exit(-1);
      }
      queue_placement_set = true;
      if (strcmp(argv[i + 1], "src") == 0) {
        ZePeer::use_queue_in_destination = false;
        i++;
      } else if (strcmp(argv[i + 1], "dst") == 0) {
        ZePeer::use_queue_in_destination = true;
        i++;
      } else {
        std::cout << usage_str;
        exit(-1);
      }
    } else if (strcmp(argv[i], "-d") == 0) {
      std::string remote_device_ids_string = argv[i + 1];
      const std::string comma = ",";

      size_t pos = 0;
      size_t start = 0;
      std::string device_id_string = "";
      while ((pos = remote_device_ids_string.find(comma, start)) !=
             std::string::npos) {
        device_id_string = remote_device_ids_string.substr(start, pos);
        start = pos + 1;
        parse_and_insert(device_id_string, remote_device_ids);
      }
      device_id_string = remote_device_ids_string.substr(
          start, remote_device_ids_string.length());
      parse_and_insert(device_id_string, remote_device_ids);
      i++;
    } else if (strcmp(argv[i], "-s") == 0) {
      std::string local_device_ids_string = argv[i + 1];
      const std::string comma = ",";

      size_t pos = 0;
      size_t start = 0;
      std::string device_id_string = "";
      while ((pos = local_device_ids_string.find(comma, start)) !=
             std::string::npos) {
        device_id_string = local_device_ids_string.substr(start, pos);
        start = pos + 1;
        parse_and_insert(device_id_string, local_device_ids);
      }
      device_id_string = local_device_ids_string.substr(
          start, local_device_ids_string.length());
      parse_and_insert(device_id_string, local_device_ids);
      i++;
    } else if (strcmp(argv[i], "-u") == 0) {
      std::string local_queues_string = argv[i + 1];
      const std::string comma = ",";

      size_t pos = 0;
      size_t start = 0;
      std::string queue_string = "";
      while ((pos = local_queues_string.find(comma, start)) !=
             std::string::npos) {
        queue_string = local_queues_string.substr(start, pos);
        start = pos + 1;
        parse_and_insert(queue_string, queues);
      }
      queue_string =
          local_queues_string.substr(start, local_queues_string.length());
      parse_and_insert(queue_string, queues);

      i++;
    } else if (strcmp(argv[i], "-z") == 0) {
      size_to_run = parse_size("-z", i, argc, argv);
      i++;
    } else if (strcmp(argv[i], "-v") == 0) {
      ZePeer::validate_results = true;
    } else if (strcmp(argv[i], "--regular_cmdlist") == 0) {
      ZePeer::use_immediate_cmdlist = false;
    } else if (strcmp(argv[i], "--useEvents") == 0) {
      ZePeer::use_event_timer = true;
    } else if (strcmp(argv[i], "--samples") == 0) {
      ZePeer::number_samples = parse_count("--samples", i, argc, argv, 1000);
      i++;
    } else if (strcmp(argv[i], "--kernel") == 0) {
      ZePeer::use_kernel = true;
    } else if (strcmp(argv[i], "--all_to_one") == 0) {
      ZePeer::all_to_one = true;
    } else if (strcmp(argv[i], "--one_to_all") == 0) {
      ZePeer::one_to_all = true;
    } else {
      std::cout << usage_str;
      exit(-1);
    }
  }

  if (ZePeer::use_event_timer && (ZePeer::parallel_copy_to_single_target ||
                                  ZePeer::parallel_copy_to_multiple_targets ||
                                  ZePeer::parallel_copy_to_pair_targets)) {
    std::cerr << "[ERROR] --useEvents supports only single pair, IPC, all "
                 "to one and one to all tests\n";
    exit(-1);
  }

  if (ZePeer::number_samples > 1 &&
      (ZePeer::parallel_copy_to_single_target ||
       ZePeer::parallel_copy_to_multiple_targets ||
       ZePeer::parallel_copy_to_pair_targets)) {
    std::cerr << "[ERROR] --samples is not supported by the --parallel_* "
                 "tests\n";
    exit(-1);
  }

  if (ZePeer::use_kernel && (ZePeer::parallel_copy_to_single_target ||
                             ZePeer::parallel_copy_to_multiple_targets ||
                             ZePeer::parallel_copy_to_pair_targets)) {
    std::cerr << "[ERROR] --kernel supports only unidirectional, "
                 "bidirectional, IPC, all to one and one to all tests\n";
    exit(-1);
  }

  if (ZePeer::all_to_one || ZePeer::one_to_all) {
    if ((ZePeer::all_to_one && ZePeer::one_to_all) || ZePeer::bidirectional ||
        run_ipc || ZePeer::parallel_copy_to_single_target ||
        ZePeer::parallel_copy_to_multiple_targets ||
        ZePeer::parallel_copy_to_pair_targets ||
        !ZePeer::use_immediate_cmdlist || test_type_to_run == PEER_LATENCY ||
        !local_device_ids.empty() || !remote_device_ids.empty() ||
        queue_placement_set || ZePeer::parallel_divide_buffers) {
      std::cerr << "[ERROR] --all_to_one and --one_to_all run alone, with "
                   "immediate command lists, on all devices, bandwidth "
                   "only. Options: -o, -z, -i, -w, --samples, -c, -v, -u, "
                   "--kernel, --useEvents\n";
      exit(-1);
    }
    ZePeer peerQueryDevices(&num_devices);
    if (queues.empty()) {
      queues.push_back(0);
    }
    for (uint32_t transfer_type = 0;
         transfer_type < static_cast<uint32_t>(PEER_TRANSFER_MAX);
         transfer_type++) {
      if (transfer_type_to_run != PEER_TRANSFER_MAX &&
          static_cast<peer_transfer_t>(transfer_type) != transfer_type_to_run) {
        continue;
      }
      for (uint32_t one = 0; one < num_devices; one++) {
        std::vector<uint32_t> one_device_ids{one};
        std::vector<uint32_t> all_device_ids;
        for (uint32_t device_id = 0; device_id < num_devices; device_id++) {
          if (device_id != one) {
            all_device_ids.push_back(device_id);
          }
        }
        std::stringstream all_devices;
        for (auto device_id : all_device_ids) {
          all_devices << device_id << " ";
        }
        const bool write = transfer_type == PEER_WRITE;
        std::cout << "-----------------------------------------------------"
                     "---------------------------\n"
                  << "Bandwidth " << (write ? "Write" : "Read") << " "
                  << (ZePeer::all_to_one ? "all to one" : "one to all")
                  << " : Device( " << all_devices.str() << ")"
                  << (ZePeer::all_to_one == write ? "->" : "<-") << "Device( "
                  << one << " )\n";
        for (size_t num_elems = 8; num_elems <= max_elems; num_elems *= 2) {
          if (size_to_run != 0) {
            num_elems = size_to_run;
          }
          ZePeer peer(one_device_ids, all_device_ids, pair_device_ids, queues);
          if (ZePeer::validate_results) {
            peer.warm_up_iterations = 0;
            peer.number_iterations = 1;
          }
          if (!peer.bandwidth_all_to_one(
                  static_cast<peer_transfer_t>(transfer_type), num_elems, one,
                  all_device_ids)) {
            tests_passed = false;
          }
          if (size_to_run != 0) {
            break;
          }
        }
      }
    }
    return tests_passed ? 0 : 1;
  }

  if (run_ipc == false) {
    // Detect number of devices
    ZePeer peerQueryDevices(&num_devices);
  }

  if (run_ipc) {
    std::cout << "============================================================="
                 "===================\n"
              << "IPC tests\n"
              << "============================================================="
                 "===================\n";
  }

  std::cout << "============================================================="
               "===================\n"
            << "Single Process "
            << ((ZePeer::bidirectional == 0) ? "Unidirectional "
                                             : "Bidirectional ")
            << "tests\n"
            << "============================================================="
               "===================\n";

  if (ZePeer::parallel_copy_to_multiple_targets ||
      ZePeer::parallel_copy_to_pair_targets ||
      ZePeer::parallel_copy_to_single_target) {

    // set default source devices
    if (local_device_ids.empty()) {
      local_device_ids.push_back(0u);
    }

    // set default destination devices
    if (remote_device_ids.empty()) {
      if (ZePeer::parallel_copy_to_single_target) {
        const uint32_t other_device = local_device_ids[0] == 0u ? 1u : 0u;
        remote_device_ids.push_back(num_devices > 1 ? other_device : 0u);
      } else if (ZePeer::parallel_copy_to_multiple_targets) {
        for (uint32_t remote_device_id = 0; remote_device_id < num_devices;
             remote_device_id++) {
          remote_device_ids.push_back(remote_device_id);
        }
      }
    }

    if (ZePeer::parallel_copy_to_pair_targets && pair_device_ids.empty()) {
      for (uint32_t remote_device_id = 0; remote_device_id < num_devices;
           remote_device_id++) {
        pair_device_ids.push_back(std::make_pair(0u, remote_device_id));
      }
    }

    for (uint32_t test_type = 0;
         test_type < static_cast<uint32_t>(PEER_TEST_MAX); test_type++) {
      if (test_type_to_run != PEER_TEST_MAX &&
          static_cast<peer_test_t>(test_type) != test_type_to_run) {
        continue;
      }
      for (uint32_t transfer_type = 0;
           transfer_type < static_cast<uint32_t>(PEER_TRANSFER_MAX);
           transfer_type++) {
        if (transfer_type_to_run != PEER_TRANSFER_MAX &&
            static_cast<peer_transfer_t>(transfer_type) !=
                transfer_type_to_run) {
          continue;
        }
        std::cout << "-----------------------------------------------------"
                     "---------------------------\n";
        if (!run_test(size_to_run, remote_device_ids, local_device_ids,
                      pair_device_ids, queues,
                      static_cast<peer_test_t>(test_type),
                      static_cast<peer_transfer_t>(transfer_type))) {
          tests_passed = false;
        }
        std::cout << "-----------------------------------------------------"
                     "---------------------------\n";
      }
    }
  } else {
    // set default source devices
    if (local_device_ids.empty()) {
      for (uint32_t local_device_id = 0; local_device_id < num_devices;
           local_device_id++) {
        local_device_ids.push_back(local_device_id);
      }
    }

    // set default destination devices
    if (remote_device_ids.empty()) {
      for (uint32_t remote_device_id = 0; remote_device_id < num_devices;
           remote_device_id++) {
        remote_device_ids.push_back(remote_device_id);
      }
    }

    // set default queue
    if (queues.empty()) {
      queues.push_back(0);
    }

    uint32_t current_queue_index = 0;

    for (auto local_device_id : local_device_ids) {
      for (auto remote_device_id : remote_device_ids) {
        if (local_device_id == remote_device_id) {
          continue;
        }
        for (uint32_t test_type = 0;
             test_type < static_cast<uint32_t>(PEER_TEST_MAX); test_type++) {
          if (test_type_to_run != PEER_TEST_MAX &&
              static_cast<peer_test_t>(test_type) != test_type_to_run) {
            continue;
          }
          for (uint32_t transfer_type = 0;
               transfer_type < static_cast<uint32_t>(PEER_TRANSFER_MAX);
               transfer_type++) {
            if (transfer_type_to_run != PEER_TRANSFER_MAX &&
                static_cast<peer_transfer_t>(transfer_type) !=
                    transfer_type_to_run) {
              continue;
            }
            std::cout << "-----------------------------------------------------"
                         "---------------------------\n";
            if (run_ipc) {
              if (!run_ipc_test(size_to_run, remote_device_id, local_device_id,
                                queues[current_queue_index %
                                       static_cast<uint32_t>(queues.size())],
                                static_cast<peer_test_t>(test_type),
                                static_cast<peer_transfer_t>(transfer_type))) {
                tests_passed = false;
              }
            } else {
              std::vector<uint32_t> tmp_remote_device_ids{remote_device_id};
              std::vector<uint32_t> tmp_local_device_ids{local_device_id};
              std::vector<uint32_t> tmp_queues{
                  queues[current_queue_index %
                         static_cast<uint32_t>(queues.size())]};
              if (!run_test(size_to_run, tmp_remote_device_ids,
                            tmp_local_device_ids, pair_device_ids, tmp_queues,
                            static_cast<peer_test_t>(test_type),
                            static_cast<peer_transfer_t>(transfer_type))) {
                tests_passed = false;
              }
            }
            std::cout << "-----------------------------------------------------"
                         "---------------------------\n";
          }
        }
        current_queue_index++;
      }
    }
  }

  return tests_passed ? 0 : 1;
}

ZePeer::ZePeer(uint32_t *num_devices) {

  benchmark = new ZeApp();

  this->device_count = benchmark->allDevicesInit();
  if (num_devices) {
    *num_devices = device_count;
  }

  if (this->device_count <= 1) {
    std::cerr << "ERROR: More than 1 device needed" << std::endl;
    std::terminate();
  }
}

ZePeer::ZePeer(std::vector<uint32_t> &remote_device_ids,
               std::vector<uint32_t> &local_device_ids,
               std::vector<std::pair<uint32_t, uint32_t>> &pair_device_ids,
               std::vector<uint32_t> &queues) {

  benchmark = new ZeApp();

  this->device_count = benchmark->allDevicesInit();

  if (this->device_count <= 1) {
    std::cerr << "ERROR: More than 1 device needed" << std::endl;
    std::terminate();
  }

  if (ZePeer::parallel_copy_to_pair_targets) {
    for (auto pair_device_id : pair_device_ids) {
      if (benchmark->_devices.size() <
          std::max(pair_device_id.second + 1, pair_device_id.first + 1)) {
        std::cout << "ERROR: Number for source or destination device not "
                  << "available: Only " << benchmark->_devices.size()
                  << " devices "
                  << "detected" << std::endl;
        std::terminate();
      }

      if (!benchmark->canAccessPeer(pair_device_id.second,
                                    pair_device_id.first)) {
        std::cerr << "Devices " << pair_device_id.first << " and "
                  << pair_device_id.second << " do not have P2P capabilities "
                  << std::endl;
        std::terminate();
      }
    }
  } else {
    for (auto dst_device_id : remote_device_ids) {
      for (auto src_device_id : local_device_ids) {
        if (benchmark->_devices.size() <
            std::max(dst_device_id + 1, src_device_id + 1)) {
          std::cout << "ERROR: Number for source or destination device not "
                    << "available: Only " << benchmark->_devices.size()
                    << " devices "
                    << "detected" << std::endl;
          std::terminate();
        }

        if (!benchmark->canAccessPeer(dst_device_id, src_device_id)) {
          std::cerr << "Devices " << src_device_id << " and " << dst_device_id
                    << " do not have P2P capabilities " << std::endl;
          std::terminate();
        }
      }
    }
  }

  ze_peer_devices.resize(benchmark->_devices.size());
  copy_modules.resize(benchmark->_devices.size());
  copy_kernels.resize(benchmark->_devices.size());
  copy_kernel_group_count.resize(benchmark->_devices.size());
  copy_kernel_group_size.resize(benchmark->_devices.size());
  throttled_copy_kernels.resize(benchmark->_devices.size());
  throttled_kernel_copy.resize(benchmark->_devices.size());

  ze_buffers.resize(benchmark->_devices.size());
  ze_src_buffers.resize(benchmark->_devices.size());
  ze_dst_buffers.resize(benchmark->_devices.size());
  ze_ipc_buffers.resize(benchmark->_devices.size());

  this->queues = queues;

  for (uint32_t d = 0; d < benchmark->_devices.size(); d++) {
    uint32_t numQueueGroups = 0;
    benchmark->deviceGetCommandQueueGroupProperties(d, &numQueueGroups,
                                                    nullptr);

    if (numQueueGroups == 0) {
      std::cout << " No queue groups found\n" << std::endl;
      std::terminate();
    }

    std::vector<ze_command_queue_group_properties_t> queueProperties(
        numQueueGroups);
    for (auto &queueProperty : queueProperties) {
      queueProperty = {ZE_STRUCTURE_TYPE_COMMAND_QUEUE_GROUP_PROPERTIES,
                       nullptr};
    }
    benchmark->deviceGetCommandQueueGroupProperties(d, &numQueueGroups,
                                                    queueProperties.data());

    bool option_u_empty = this->queues.empty();
    uint32_t engineIndex = 0;
    for (uint32_t g = 0; g < numQueueGroups; g++) {
      for (uint32_t q = 0; q < queueProperties[g].numQueues; q++) {
        std::pair<ze_command_queue_handle_t, ze_command_list_handle_t>
            enginePair;
        if (ZePeer::use_immediate_cmdlist) {
          ze_command_list_handle_t command_list;

          if (engineIndex == 0 && option_u_empty) {
            benchmark->immediateCommandListCreate(d, &command_list);
          } else {
            benchmark->immediateCommandListCreate(d, g, q, &command_list);
          }

          enginePair = std::make_pair(nullptr, command_list);
        } else {
          ze_command_queue_handle_t command_queue;
          benchmark->commandQueueCreate(d, g, q, &command_queue);

          ze_command_list_handle_t command_list;
          benchmark->commandListCreate(d, g, &command_list);

          enginePair = std::make_pair(command_queue, command_list);
        }

        ze_peer_devices[d].engines.push_back(enginePair);
        ze_peer_devices[d].engine_ordinals.push_back(std::make_pair(g, q));
        ze_peer_devices[d].compute_engines.push_back(
            (queueProperties[g].flags &
             ZE_COMMAND_QUEUE_GROUP_PROPERTY_FLAG_COMPUTE) != 0);
        if (option_u_empty) {
          this->queues.push_back(engineIndex);
        }

        engineIndex++;
      }
    }
  }

  ze_event_pool_desc_t event_pool_desc = {ZE_STRUCTURE_TYPE_EVENT_POOL_DESC};
  event_pool_desc.count = 1;
  event_pool_desc.flags = {};
  SUCCESS_OR_TERMINATE(zeEventPoolCreate(benchmark->context, &event_pool_desc,
                                         0, nullptr, &event_pool));

  ze_event_desc_t event_desc = {ZE_STRUCTURE_TYPE_EVENT_DESC};
  event_desc.signal = ZE_EVENT_SCOPE_FLAG_HOST;
  SUCCESS_OR_TERMINATE(zeEventCreate(event_pool, &event_desc, &event));
}

ZePeer::~ZePeer() {
  for (auto &device : ze_peer_devices) {
    for (auto enginePair : device.engines) {
      if (enginePair.first) {
        benchmark->commandQueueDestroy(enginePair.first);
      }
      benchmark->commandListDestroy(enginePair.second);
    }
  }
  if (event) {
    SUCCESS_OR_TERMINATE(zeEventDestroy(event));
    SUCCESS_OR_TERMINATE(zeEventPoolDestroy(event_pool));
  }
  for (auto kernel : copy_kernels) {
    if (kernel) {
      SUCCESS_OR_TERMINATE(zeKernelDestroy(kernel));
    }
  }
  for (auto kernel : throttled_copy_kernels) {
    if (kernel) {
      SUCCESS_OR_TERMINATE(zeKernelDestroy(kernel));
    }
  }
  for (auto module : copy_modules) {
    if (module) {
      SUCCESS_OR_TERMINATE(zeModuleDestroy(module));
    }
  }
  benchmark->allDevicesCleanup();
  delete benchmark;
}

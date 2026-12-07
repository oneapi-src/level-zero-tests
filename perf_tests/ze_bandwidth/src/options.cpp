/*
 *
 * Copyright (C) 2019-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "ze_bandwidth.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>

// clang-format off
static const char *usage_str = R"HELP(
 ze_bandwidth [OPTIONS]

 OPTIONS:
  -t, string               run a particular test [default:h2d, d2h]:
      h2d or H2D                       run only Host-to-Device tests
      d2h or D2H                       run only Device-to-Host tests 
      bidir                            run only bidirectional tests 
      bidir_h2d                        bidirectional, report Host-to-Device only, 
                                       interfering copy runs at twice the size
      bidir_d2h                        bidirectional, report Device-to-Host only, 
                                       interfering copy runs at twice the size
      h2d_kernel                       Host-to-Device driven by a compute kernel
      d2h_kernel                       Device-to-Host driven by a compute kernel
      bidir_kernel                     bidirectional through a single kernel that 
                                       alternates direction across stripes,
                                       aggregate then one line per direction
      all_to_host                      Device-to-Host on one device while every 
                                       other device interferes, reported per device
      host_to_all                      Host-to-Device on one device while every 
                                       other device interferes, reported per device
      all_to_host_bidir                as all_to_host, with bidirectional traffic
      host_to_all_bidir                as host_to_all, with bidirectional traffic
      all_to_host_kernel               kernel driven variants of the above;
      host_to_all_kernel               these default to every device, override
      host_to_all_bidir_kernel         with -d. the split kernel is symmetric,
                                       so there is no all_to_host variant of it:
                                       host_to_all_bidir_kernel reports both
                                       directions, aggregate and each one
  -v                       check the data once, after the timed
                            iterations; -i, -w and --samples still apply
                            [default:  disabled]
  -i                       set number of iterations per transfer
                            [default:  500]
  -w                       set number of warmup iterations
                            [default:  100]
  --samples N              measure the -i iterations N times after one
                            warmup; every value printed is the median of
                            its own N values. 1 to 1000
                            [default:  1]
  -s                       select only one transfer size (bytes, 64-bit,
                            for example 4294967296 for 4 GB)
  -sb                      select beginning transfer size (bytes)
                            [default:  1]
  -se                      select ending transfer size (bytes)
                            [default: 2^28]
  -q                       query for number of engines available
  -d                       comma separated list of devices; the copy tests
                            run them at the same time, h2d_kernel, d2h_kernel
                            and bidir_kernel one after another (default: 0;
                            the all_to_host and host_to_all tests default to
                            every device)
  -g, group                select engine group (default: 0).
                            when using bidir tests, a comma-separated list 
                            of engine groups may be passed, for h2d and d2h
  -n, number               select engine index (default: 0)
                            when using bidir tests, a comma-separated list 
                            of engine indices may be passed, for h2d and d2h.
                            a single -g / -n value selects the same engine
                            for both directions
  --h2dEngine name         engine used for the Host-to-Device direction,
                            e.g. bcs0, bcs1, ccs0. mutually exclusive with -g / -n
  --d2hEngine name         engine used for the Device-to-Host direction,
                            e.g. bcs0, bcs1, ccs0. mutually exclusive with -g / -n
                            in a test that drives two engines, naming one
                            direction moves the other to a different engine;
                            naming both runs them as named
  --useEvents              measure with GPU timestamps instead of the host timer
                            [default:  host timer]
  --immediate              use immediate command lists (default: disabled)
  --hostNuma mode          where host buffers come from on a NUMA host:
                            auto  each device in a context of its own, so its
                                  host buffers come from its own node, and the
                                  submitting thread pinned to that node
                            none  one context for every device, host buffers
                                  from the node of the first device
                            N     every host buffer placed on node N, and the
                                  submitting thread pinned to node N
                            [default:  auto]
  --csv                    output in csv format (default: disabled)
  -h, --help               display help message
)HELP";
// clang-format on

//---------------------------------------------------------------------
// One parser for every numeric argument. strtoul reported a non-numeric
// input as zero without setting errno, so "-i abc" ran zero iterations and
// reported nan, and "-i 12abc" silently became 12. Anything that is not a
// whole valid number is now rejected where it is given.
//---------------------------------------------------------------------
static uint32_t parse_u32(const std::string &value) {
  try {
    size_t parsed = 0;
    const unsigned long number = std::stoul(value, &parsed, 0);

    if (parsed != value.size() || number > UINT32_MAX) {
      throw std::out_of_range("not an unsigned 32-bit integer");
    }

    return static_cast<uint32_t>(number);
  } catch (const std::exception &) {
    std::cerr << "'" << value << "' is not a valid unsigned 32-bit integer\n";
    exit(-1);
  }
}

static constexpr uint32_t max_samples = 1000;

static uint32_t parse_samples(const std::string &value) {
  char *end = nullptr;
  errno = 0;
  const unsigned long long count =
      std::isdigit(static_cast<unsigned char>(value[0]))
          ? std::strtoull(value.c_str(), &end, 10)
          : 0;
  if (count == 0 || end == nullptr || *end != '\0' || errno == ERANGE ||
      count > max_samples) {
    std::cerr << "--samples takes a whole number from 1 to " << max_samples
              << ", not '" << value << "'\n";
    exit(-1);
  }
  return static_cast<uint32_t>(count);
}

//---------------------------------------------------------------------
// Transfer sizes are 64-bit, so sizes of 4 GB and above can be given.
//---------------------------------------------------------------------
static size_t parse_size(const std::string &value) {
  try {
    size_t parsed = 0;
    const unsigned long long number = std::stoull(value, &parsed, 0);

    if (parsed != value.size() || value[0] == '-' ||
        number > (std::numeric_limits<size_t>::max() >> 1)) {
      throw std::out_of_range("not a size");
    }

    return static_cast<size_t>(number);
  } catch (const std::exception &) {
    std::cerr << "'" << value << "' is not a valid size in bytes\n";
    exit(-1);
  }
}

//---------------------------------------------------------------------
// Splits a comma separated argument. An empty token is rejected rather than
// parsed as zero, so a leading, repeated or trailing comma fails. The
// previous hand written split passed an absolute position where a length was
// expected, which only worked because atoi stopped at the comma.
//---------------------------------------------------------------------
static std::vector<std::string> split_csv(const std::string &value) {
  std::vector<std::string> tokens;
  size_t begin = 0;

  while (true) {
    const size_t end = value.find(',', begin);
    const std::string token = value.substr(begin, end - begin);

    if (token.empty()) {
      std::cerr << "Empty token in comma separated argument '" << value
                << "'\n";
      exit(-1);
    }

    tokens.push_back(token);
    if (end == std::string::npos) {
      return tokens;
    }

    begin = end + 1;
  }
}

//---------------------------------------------------------------------
// Utility function which parses the arguments to ze_peak and
// sets the test parameters accordingly for main to execute the tests
// with the correct environment.
//---------------------------------------------------------------------
int ZeBandwidth::parse_arguments(int argc, char **argv) {
  const std::vector<std::string> args(argv + 1, argv + argc);

  auto require_value = [&](size_t index) {
    if ((index + 1) >= args.size()) {
      std::cout << usage_str;
      exit(-1);
    }
  };

  auto parse_and_insert = [&](const std::string &token,
                              std::vector<uint32_t> &vector_of_indexes) {
    const uint32_t device_index = parse_u32(token);

    if (device_index >= benchmark->_devices.size()) {
      std::cerr << "Device " << device_index
                << " does not exist, the host enumerates 0 to "
                << (benchmark->_devices.size() - 1) << "\n";
      exit(-1);
    }

    // A repeated id would allocate twice into the same buffer slot, leaking
    // the first allocation and freeing the second one twice.
    if (std::find(vector_of_indexes.begin(), vector_of_indexes.end(),
                  device_index) != vector_of_indexes.end()) {
      std::cerr << "Device " << device_index
                << " listed more than once, ignoring the duplicate\n";
      return;
    }

    vector_of_indexes.push_back(device_index);
  };

  // The engine slots take one value shared by both directions, or two given
  // as a pair. Any other count is a request the tool cannot honour.
  auto parse_engine_pair = [&](const std::string &value, const char *option,
                               uint32_t &first, uint32_t &second) {
    const std::vector<std::string> tokens = split_csv(value);

    if (tokens.size() > 2) {
      std::cerr << option << " takes one value for both directions or two for "
                << "Host-to-Device and Device-to-Host, but " << tokens.size()
                << " were given\n";
      exit(-1);
    }

    first = parse_u32(tokens[0]);
    second = (tokens.size() == 2) ? parse_u32(tokens[1]) : first;
  };

  // Accepts both "--option value" and "--option=value".
  auto parse_named_value = [&](std::string_view option, size_t &index,
                               std::string &value) {
    const std::string &argument = args[index];

    if (argument == option) {
      require_value(index);
      value = args[++index];
      return true;
    }

    const std::string prefix = std::string(option) + "=";
    if (argument.compare(0, prefix.size(), prefix) == 0) {
      value = argument.substr(prefix.size());
      if (value.empty()) {
        std::cout << usage_str;
        exit(-1);
      }
      return true;
    }

    return false;
  };

  std::string host_numa_value;
  std::string samples_value;

  for (size_t i = 0; i < args.size(); i++) {
    const std::string &argument = args[i];

    if (argument == "-h" || argument == "--help") {
      std::cout << usage_str;
      exit(0);
    } else if (argument == "-v") {
      verify = true;
    } else if (argument == "-i") {
      require_value(i);
      number_iterations = parse_u32(args[++i]);
    } else if (argument == "-w") {
      require_value(i);
      warmup_iterations = parse_u32(args[++i]);
    } else if (argument == "-s") {
      require_value(i);
      transfer_lower_limit = parse_size(args[++i]);
      transfer_upper_limit = transfer_lower_limit;
    } else if (argument == "-sb") {
      require_value(i);
      transfer_lower_limit = parse_size(args[++i]);
    } else if (argument == "-se") {
      require_value(i);
      transfer_upper_limit = parse_size(args[++i]);
    } else if (argument == "-q") {
      query_engines = true;
    } else if (parse_named_value("--h2dEngine", i, h2d_engine_name)) {
      enable_engine_names = true;
    } else if (parse_named_value("--d2hEngine", i, d2h_engine_name)) {
      enable_engine_names = true;
    } else if (parse_named_value("--hostNuma", i, host_numa_value)) {
      host_numa_explicit = true;
      host_numa_fixed_node.reset();
      if (host_numa_value == "auto") {
        host_numa = host_numa_mode::automatic;
      } else if (host_numa_value == "none") {
        host_numa = host_numa_mode::none;
      } else if (host_numa_value.find_first_not_of("0123456789") ==
                 std::string::npos) {
        const uint32_t node = parse_u32(host_numa_value);
        if (node > INT32_MAX ||
            !numa_support::node_online(static_cast<int>(node))) {
          std::cerr << "--hostNuma: NUMA node " << host_numa_value
                    << " is not online, the host reports";
          if (numa_support::online_nodes().empty()) {
            std::cerr << " none";
          }
          for (const int online : numa_support::online_nodes()) {
            std::cerr << " " << online;
          }
          std::cerr << "\n";
          exit(-1);
        }
        host_numa = host_numa_mode::fixed;
        host_numa_fixed_node = static_cast<int>(node);
      } else {
        std::cerr << "--hostNuma takes auto, none or a NUMA node id, not '"
                  << host_numa_value << "'\n";
        exit(-1);
      }
    } else if (parse_named_value("--samples", i, samples_value)) {
      number_samples = parse_samples(samples_value);
    } else if (argument == "--useEvents") {
      use_event_timer = true;
    } else if (argument == "--csv") {
      csv_output = true;
    } else if (argument == "--immediate") {
      use_immediate_command_list = true;
    } else if (argument == "-g") {
      require_value(i);
      enable_fixed_ordinal_index = true;
      parse_engine_pair(args[++i], "-g", command_queue_group_ordinal,
                        command_queue_group_ordinal1);
    } else if (argument == "-n") {
      require_value(i);
      enable_fixed_ordinal_index = true;
      parse_engine_pair(args[++i], "-n", command_queue_index,
                        command_queue_index1);
    } else if (argument == "-d") {
      require_value(i);
      for (const std::string &token : split_csv(args[++i])) {
        parse_and_insert(token, device_ids);
      }
      device_ids_explicit = true;
    } else if (argument == "-t") {
      require_value(i);
      const std::string test = args[++i];

      // Every selector is cleared, not only the three original ones, so that
      // a repeated -t replaces the previous choice instead of adding to it.
      run_host2dev = false;
      run_dev2host = false;
      run_bidirectional = false;
      run_bidir_h2d = false;
      run_bidir_d2h = false;
      run_host2dev_kernel = false;
      run_dev2host_kernel = false;
      run_bidirectional_kernel = false;
      run_all_host = false;

      if (test == "h2d" || test == "H2D") {
        run_host2dev = true;
      } else if (test == "d2h" || test == "D2H") {
        run_dev2host = true;
      } else if (test == "bidir") {
        run_bidirectional = true;
      } else if (test == "bidir_h2d") {
        run_bidir_h2d = true;
      } else if (test == "bidir_d2h") {
        run_bidir_d2h = true;
      } else if (test == "h2d_kernel") {
        run_host2dev_kernel = true;
      } else if (test == "d2h_kernel") {
        run_dev2host_kernel = true;
      } else if (test == "bidir_kernel") {
        run_bidirectional_kernel = true;
      } else if (test == "all_to_host" || test == "all_to_host_kernel" ||
                 test == "all_to_host_bidir" || test == "host_to_all" ||
                 test == "host_to_all_kernel" || test == "host_to_all_bidir" ||
                 test == "host_to_all_bidir_kernel") {
        run_all_host = true;
        all_host_source_is_host = (test.rfind("host_to_all", 0) == 0);
        all_host_bidirectional = (test.find("_bidir") != std::string::npos);
        all_host_use_kernel = (test.find("_kernel") != std::string::npos);
      } else if (test == "all_to_host_bidir_kernel") {
        std::cerr << "all_to_host_bidir_kernel was removed: the split "
                     "direction kernel is symmetric, so it measured exactly "
                     "what host_to_all_bidir_kernel measures. Use that "
                     "instead.\n";
        exit(-1);
      } else {
        std::cout << usage_str;
        exit(-1);
      }
    } else {
      std::cout << usage_str;
      exit(-1);
    }
  }

  if (transfer_lower_limit == 0 || transfer_upper_limit == 0) {
    std::cerr << "Transfer size must be greater than zero\n";
    exit(-1);
  }

  // The copy kernels index uint4 elements with 32-bit counters.
  constexpr size_t kernel_max_size = (static_cast<size_t>(UINT32_MAX) + 1) * 16;
  if (any_kernel_test() && largest_kernel_buffer() >= kernel_max_size) {
    std::cerr << "Kernel tests support buffers below " << kernel_max_size
              << " bytes; the all-host kernel tests use twice the transfer "
                 "size\n";
    exit(-1);
  }

  if (transfer_lower_limit > transfer_upper_limit) {
    std::cerr << "Transfer size range is inverted: -sb " << transfer_lower_limit
              << " is greater than -se " << transfer_upper_limit
              << ", so the range would collapse to a single size\n";
    exit(-1);
  }

  // test_all_host closes, executes and resets its command lists, none of
  // which is valid on an immediate command list.
  if (run_all_host && use_immediate_command_list) {
    std::cerr << "--immediate is not supported by the multi device tests\n";
    exit(-1);
  }

  if (verify && (run_bidirectional || run_bidir_h2d || run_bidir_d2h)) {
    std::cerr << "NOTE: the bidirectional copy tests do not verify their "
                 "transfers, -v has no effect on them\n";
  }

  if (enable_engine_names && enable_fixed_ordinal_index) {
    std::cerr << "--h2dEngine/--d2hEngine cannot be combined with -g or -n\n";
    std::cout << usage_str;
    exit(-1);
  }

  return 0;
}

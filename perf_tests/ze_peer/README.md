# Description
ze_peer is a performance benchmark suite for measuing peer-to-peer bandwidth
and latency.


# How to Run it
To run, use the following command options.
```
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
                              the first sample. Default: -i / 5.
  --samples                   number of samples, each of -i iterations. Every result
                              line is the median of its own values in the samples, so
                              a total line is not recomputed from the other medians.
                              At most 1000. Not supported by the --parallel_* tests.
                              Default: 1.
  -z                          size to run in bytes. Default: 8 B to 268435456 (256 MB)
  -v                          validate data once, after the timed iterations, so -i,
                              -w and --samples still apply. A mismatch makes ze_peer
                              exit with 1. Default: Not set.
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
  ```

# Sample commands

Query for engines available in the devices. Numbers under
the `-u` column can be used to select a set of engines. In
sample below, two devides were discovered, each one having
5 engines: 4 with compute and copy capabilities, and 1 with
only copy capabilities.

```
 ./ze_peer -q
====================================================
 Device 0
        1400 MHz
----------------------------------------------------
| Group  | Number of Queues | Compute | Copy |  -u |
====================================================
|   0    |         1        |    X    |   X  |     |
|        |                  |         |      |   0 |
|        |                  |         |      |   1 |
|        |                  |         |      |   2 |
|        |                  |         |      |   3 |
----------------------------------------------------
|   1    |         1        |         |   X  |     |
|        |                  |         |      |   4 |
====================================================
====================================================
 Device 1
        1400 MHz
----------------------------------------------------
| Group  | Number of Queues | Compute | Copy |  -u |
====================================================
|   0    |         4        |    X    |   X  |     |
|        |                  |         |      |   0 |
|        |                  |         |      |   1 |
|        |                  |         |      |   2 |
|        |                  |         |      |   3 |
----------------------------------------------------
|   1    |         1        |         |   X  |     |
|        |                  |         |      |   4 |
====================================================
```

Run default, with BW and latency results, between all available devices, using first engine present.
```
./ze_peer
```

Run BW test, for only 256 MB
```
./ze_peer -t transfer_bw -z 268435456
```

Run bidirectional BW test, for 4 GB. A size that does not fit in device memory,
or is larger than the single allocation limit of a device (`maxMemAllocSize`),
stops the run with an error and a non-zero exit status.
```
./ze_peer -t transfer_bw -b -z 4294967296 -s 0 -d 1
```

Run latency tests, for 64B, between devices 1 and 3 (assuming the system has such devices).
```
./ze_peer -t latency -z 64 -s 1 -d 3
```

Run parallel_single_target test, between devices 0 and 1, using engines 2 and 3, for a size of
256 MB. In this case, the buffer is divided into the number of engines (2), for a resulting
chunk size of 128MB. Then, two copies are submitted in parallel, per chunk, and per engine.
```
./ze_peer --parallel_single_target -t transfer_bw -z 268435456 -s 0 -d 1 -u 2,3
```

Run parallel_multiple_targets test, with source device as 1, and destination devices 2 and 3,
using engines 0 and 1, for a 256MB buffer. In this case, two allocations of such size are created.
Then, two copies are submitted in parallel, one /between devices 1 and 2, and other between
devices 1 and 3, using engines 0 and 1, respectively.
```
 ./ze_peer --parallel_multiple_targets -t transfer_bw -z 268435456 -s 1 -d 2,3 -u 0,1
```

Same as above, but bidirectional. In this case, two additional copies are submitted from
devices 2 and 3, in addition to those in device 1. All copies are done in parallel.
```
./ze_peer --parallel_multiple_targets -t transfer_bw -z 268435456 -s 1 -d 2,3 -u 0,1 -b
```

## Kernel copy

With `--kernel`, the copy is done by the `copy_peer` kernel from
`ze_peer_benchmarks.cl` instead of zeCommandListAppendMemoryCopy. The kernel
copies 16 bytes per work-item and loops over the buffer, with one work-group
of up to 512 work-items per subslice. It is built from OpenCL C source, so run
ze_peer from its install directory. Kernel write and read between devices 0
and 1, 512 MB, on a compute engine, timed with GPU timestamps:
```
./ze_peer -t transfer_bw -o write -s 0 -d 1 -z 536870912 --kernel --useEvents
./ze_peer -t transfer_bw -o read -s 0 -d 1 -z 536870912 --kernel --useEvents
```

## Throttled kernel copy on CRI

On CRI (device ID 0x674C to 0x6751), bidirectional (`-b`) `--kernel` writes,
where both devices write to the memory of the other, use the
`copy_peer_throttled` kernel from `ze_peer_benchmarks.cl` instead of
`copy_peer`, at every size. After each 1 KB block per work-group, one
work-item pauses the EU thread and the work-group waits on a barrier; the
fixed launch of 44 work-groups of 64 work-items sets the write rate. Reads,
unidirectional and IPC writes, and the all to one and one to all tests use
`copy_peer`. ze_peer prints a line when it first uses the throttled kernel.
```
./ze_peer -t transfer_bw -o write -b -s 0 -d 1 -z 536870912 --kernel --useEvents
```

## Bidirectional results per direction

With `-b --useEvents`, each copy is timed with GPU timestamps on the device
that submits it. Each direction is printed on its own line. Bandwidth tests
print before them the combined bandwidth: the data of both copies divided by
the time of the slower copy. One gate event releases both copies, so this
assumes that they run at the same time:
```
./ze_peer -t transfer_bw -o write -b -s 0 -d 1 -z 536870912 --useEvents
BW [GBPS]:  512 MB:    78.58
BW [GBPS]:  512 MB:    39.29 Device( 0 )->Device( 1 )
BW [GBPS]:  512 MB:    39.29 Device( 1 )->Device( 0 )
```

## All to one and one to all

`--all_to_one` runs once for every device as the one device: all other
devices copy to it (`-o write`) or read from it (`-o read`) at the same time.
`--one_to_all` makes the one device write to or read from every other device
at the same time. Every copy has its own source and destination buffers and
its own immediate command list. Copies submitted by the same device take the
engines passed with `-u` in turn (default: engine 0). Copies that end up on
the same engine may run one after another, as copy engine copies do on some
devices, so the total shows the bandwidth of one engine; or at the same time,
as `--kernel` copies on a compute engine do, sharing it. The first line is the
total of all copies, timed with the host clock from releasing the copies
together until the last one completes. With `--useEvents`, every copy follows
on its own line, timed with GPU timestamps. Use `ZE_AFFINITY_MASK` to limit
the devices.
```
./ze_peer --all_to_one -o write -z 536870912 --useEvents
./ze_peer --one_to_all -o read -z 536870912 --useEvents --kernel
```

## Samples

`--samples N` repeats the measurement of `-i` iterations N times and prints
the median of the N results of every line. Each line takes its own median, so
the total line of a bidirectional test is not recomputed from the medians of
the two directions. A run with 512 MB copies, 16 copies per sample
(`-i 16`) and the median of 3 samples (`--samples 3`):
```
./ze_peer -t transfer_bw -o write -s 0 -d 1 -z 536870912 -i 16 --samples 3 --useEvents
```

## Warmup

`-w N` runs N untimed copies once for every size, before its first sample.
The default is one fifth of `-i`. A read of 512 MB, with 100 untimed copies and then 4
samples of 16 copies each:
```
./ze_peer -t transfer_bw -o read -s 0 -d 1 -z 536870912 -i 16 --samples 4 -w 100 --useEvents
```

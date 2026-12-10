# Description
ze_bandwidth is a performance micro benchmark suite for measuring bandwidth and latency 
for transfers between Host memory and GPU Device memory.

ze_bandwidth measures the following:
* Host->Device Memory transfer bandwidth in GigaBytes Per Second 
* Host->Device Memory transfer latency in microseconds
* Device->Host Memory transfer bandwidth in GigaBytes Per Second
* Device->Host Memory transfer latency in microseconds
* Bidirectional Host<->Device transfer bandwidth, driven either by two copy
  engines, by a copy engine paired with a compute engine, or by a single
  compute kernel that alternates direction internally

# Features
* Configurable range of transfer size measurements
* Configurable number of iterations per transfer size
* Optional repeated samples of those iterations, reported as the median
* Optional user flag enables verification of every byte of the measured transfer, checked once
  after the timed iterations (not applied to the bidirectional copy tests)
* Engine selection by name (`bcs0`, `ccs0`, ...) per direction
* Optional GPU timestamp based timing
* Compute kernel driven transfers as an alternative to copy engine transfers

# How to Run it
To run all benchmarks using the default settings: 
```
Default Settings:
* Both Host->Device and Device->Host memory transfer measurments performed
* Verification option disabled
* iterations per transfer size = 500
* warmup iterations per transfer size = 100
* transfer size range:  1 byte up to 2^28 bytes, with doubling in size per test case
* timing taken with the host timer

To use command line option features:
 ze_bandwidth [OPTIONS]

 OPTIONS:
  -t, string               selectively run a particular test:
      h2d or H2D                       run only Host-to-Device tests
      d2h or D2H                       run only Device-to-Host tests
      bidir                            both directions at once, aggregate figure
      bidir_h2d                        both directions, report Host-to-Device only
      bidir_d2h                        both directions, report Device-to-Host only
      h2d_kernel                       Host-to-Device driven by a compute kernel
      d2h_kernel                       Device-to-Host driven by a compute kernel
      bidir_kernel                     both directions through a single kernel,
                                       aggregate then one line per direction
      all_to_host                      Device-to-Host on one device while every
                                       other device interferes, per device
      host_to_all                      Host-to-Device on one device while every
                                       other device interferes, per device
      all_to_host_bidir                as all_to_host, with bidirectional traffic
      host_to_all_bidir                as host_to_all, with bidirectional traffic
      all_to_host_kernel               kernel driven variants of the above;
      host_to_all_kernel               these default to every device, override
      host_to_all_bidir_kernel         with -d; it also covers the
                                       all_to_host direction, see below
                            [default:  h2d and d2h]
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
  -g, group                select engine group (default: 0)
  -n, number               select engine index (default: 0); a single
                            -g / -n value selects the same engine for both
                            directions
  --h2dEngine name         engine used for the Host-to-Device direction
  --d2hEngine name         engine used for the Device-to-Host direction;
                            in a test that drives two engines, naming one
                            direction moves the other to a different engine
  --useEvents              measure with GPU timestamps instead of the host timer
  --immediate              use immediate command lists (default: disabled)
  --hostNuma mode          host buffers from each device's own NUMA node
                            (auto), from the first device's (none), or
                            placed on node N (N)
                            [default:  auto]
  --csv                    output in csv format (default: disabled)
  -h, --help               display help message

For example to run a single Host->Device test for transfer_size = 300 bytes, 100 iterations, verification enabled:

 ./ze_bandwidth -t h2d -s 300 -i 100 -v
```

# Transfer sizes above 4 GB

Sizes are 64-bit. A size that does not fit in device or host memory, or is
larger than the single allocation limit of the device (`maxMemAllocSize`), is
skipped with the reason printed, and ze_bandwidth then exits with a non-zero
status. The kernel tests support sizes below 64 GB, the all-host kernel tests
below 32 GB.

```
./ze_bandwidth -t h2d -d 0 -s 4294967296 --hostNuma auto --csv
```

# What each test measures

| Test | Reported | Traffic at the same time | Devices by default |
|---|---|---|---|
| `h2d`, `d2h` | that direction per device, and the total | the same copy on every other `-d` device | 0 |
| `bidir` | both directions together per device, and the total | the same pair on every other `-d` device | 0 |
| `bidir_h2d` | Host-to-Device per device | Device-to-Host on the same device, at twice the size, and the same pair on every other `-d` device | 0 |
| `bidir_d2h` | Device-to-Host per device | Host-to-Device on the same device, at twice the size, and the same pair on every other `-d` device | 0 |
| `h2d_kernel`, `d2h_kernel` | that direction per device, copied by a compute kernel | none, the `-d` devices run one after another | 0 |
| `bidir_kernel` | both directions together, then each one | none, both directions run in the one kernel | 0 |
| `host_to_all` | Host-to-Device of the measured device, one device at a time | Host-to-Device on every other device | all |
| `all_to_host` | Device-to-Host of the measured device, one device at a time | Device-to-Host on every other device | all |
| `host_to_all_bidir` | Host-to-Device of the measured device | Device-to-Host on the measured device, both directions on every other device | all |
| `all_to_host_bidir` | Device-to-Host of the measured device | Host-to-Device on the measured device, both directions on every other device | all |
| `host_to_all_kernel`, `all_to_host_kernel` | as `host_to_all`, `all_to_host`, copied by a compute kernel | as `host_to_all`, `all_to_host` | all |
| `host_to_all_bidir_kernel` | both directions of the measured device together, then each one | both directions on every other device | all |

The interfering copies of the multi device tests also run at twice the size,
see [Multi device host transfers](#multi-device-host-transfers).

# Which options apply to which test

`-i`, `-w`, `--samples`, `-s`, `-sb`, `-se`, `-d`, `--hostNuma` and `--csv`
apply to every test. `-q` lists
the engines and exits without running anything. The rest differ per test:

| Test | `-v` | `--h2dEngine` (`-g`/`-n` first value) | `--d2hEngine` (`-g`/`-n` second value) | `--useEvents` | `--immediate` |
|---|---|---|---|---|---|
| `h2d` | yes | the measured copy | unused | yes | yes |
| `d2h` | yes | unused | the measured copy | yes | yes |
| `bidir` | **no**, a note says so | the H2D copy | the D2H copy | yes, adds `overlap` | yes |
| `bidir_h2d` | **no**, a note says so | the measured copy | the interfering copy | yes, adds `coverage` | yes |
| `bidir_d2h` | **no**, a note says so | the interfering copy | the measured copy | yes, adds `coverage` | yes |
| `h2d_kernel` | yes | the kernel, must be compute | unused | yes | yes |
| `d2h_kernel` | yes | unused | the kernel, must be compute | yes | yes |
| `bidir_kernel` | yes | the kernel, must be compute | must name the same engine | yes | yes |
| `all_to_host`, `all_to_host_kernel` | measured device only | unused | the measured copy | yes | **rejected** |
| `host_to_all`, `host_to_all_kernel` | measured device only | the measured copy | unused | yes | **rejected** |
| `all_to_host_bidir` | measured device only | the opposite direction | the measured copy | yes, adds `coverage` | **rejected** |
| `host_to_all_bidir` | measured device only | the measured copy | the opposite direction | yes, adds `coverage` | **rejected** |
| `host_to_all_bidir_kernel` | measured device only | the kernel, must be compute | must name the same engine | yes | **rejected** |

Notes on the table:

* An engine listed as unused is not selected away from its default, it simply
  carries no traffic in that test, so naming it changes nothing.
* A test that drives one engine accepts either name, so naming only the
  direction it measures is enough. A test that drives two takes each direction
  from its own name. When only one direction is named, the other moves to a
  different engine: its engine of the default pair, or the other engine of the
  pair when that is the named one, so `-t bidir --h2dEngine=ccs0` runs
  Device-to-Host on `BCS1`, or on `BCS0` on a device with a single copy
  engine. When both are named they run as named, even on one engine.
* Where a test names a compute engine, a copy only engine is rejected rather
  than substituted.
* Every timed host buffer is written by the CPU right after allocation, before
  any copy, so a Host->Device copy never reads memory nothing wrote. The buffer
  is then flushed from the CPU caches (x86 hosts), so the copies read it from
  memory on every host.
* Every timed device buffer gets the byte ramp that `-v` writes, through one
  copy before any timed copy, so a Device->Host copy never reads memory
  nothing wrote and moves the same data with or without `-v`.
* `-v` writes a known pattern into the source before the timed copies and
  checks the destination after them, so `-i`, `-w` and `--samples` apply as in
  an unverified run. A host source gets the pattern from the CPU and is flushed
  from the CPU caches, as in an unverified run. A device destination first
  gets the pattern's complement, so a copy that never lands fails the check.
* `-v` is accepted but not acted on by `bidir`, `bidir_h2d` and `bidir_d2h`;
  the run prints a note saying so.
* `--useEvents` reports an extra column only where a second timed operation
  exists to compare against. The kernel driven tests are a single dispatch, so
  they gain accuracy from `--useEvents` but no extra column.

# Selecting engines

`-q` lists the queue groups a device exposes together with the engine name of
every queue in them:

```
$ ./ze_bandwidth -q
 Group 0 (compute): 1 queues -> CCS0
 Group 1 (copy):    2 queues -> BCS0, BCS1
```

An engine may then be chosen per direction by name. Both `--h2dEngine bcs0` and
`--h2dEngine=bcs0` are accepted, and a bare class name means the first engine of
that class, so `ccs` is the same as `ccs0`:

```
 ./ze_bandwidth -t bidir_h2d --h2dEngine=bcs0 --d2hEngine=bcs1
 ./ze_bandwidth -t bidir_h2d --h2dEngine=bcs0 --d2hEngine=ccs0
```

The numeric `-g` / `-n` form still works and selects the same engines by queue
group ordinal and queue index; the two forms cannot be mixed in one invocation.
An engine that the device does not expose is rejected, it is not replaced by a
default. On a part with a single copy engine, `--d2hEngine=bcs1` therefore fails
rather than quietly running both directions on `BCS0` and reporting the result as
though two engines had been used.

Every test runs its measured transfer on the engine named for the direction it
measures, so `-t d2h --d2hEngine=bcs1` measures on `BCS1` and `--h2dEngine` has
no effect on it. The banner printed at start-up names the engine each direction
will use; check it against the table above when a result looks unexpected.

Naming assumes that where a device splits copy engines across several queue
groups, the main copy group carries the lower ordinal. Check `-q` before relying
on `bcs1` and above.

The kernel driven tests (`h2d_kernel`, `d2h_kernel`, `bidir_kernel`) need a compute engine,
because a copy only queue group cannot run a kernel.

All command lists are in-order, regular lists and `--immediate` lists alike.

# Copy offload

The copy tests create their command lists on a compute engine with the copy
offload hint, `ZE_COMMAND_LIST_FLAG_COPY_OFFLOAD_HINT` for regular lists and
`ZE_COMMAND_QUEUE_FLAG_COPY_OFFLOAD_HINT` for `--immediate` lists, both
in-order. The hint lets the driver route the copies to copy engines; it is
only a hint, and the driver may run a copy on the compute engine instead.
The hint is used with the default engines, the first engine of group 0 (the
compute engine on current GPUs), and ze_bandwidth then prints
`with copy offload` after the engine name. The tests that drive two engines
(`bidir`, `bidir_h2d`, `bidir_d2h`, `all_to_host_bidir`, `host_to_all_bidir`)
use it only as a fallback: with one hinted engine the driver can run both
directions on the same engine, where they serialise. With the default engines
they run Host-to-Device on `BCS0` and Device-to-Host on `BCS1`, or on `CCS0`
when the device has a single copy engine, without the hint. Only when the
device has no copy engine, or the selected devices do not all place that pair
on the same queues, do both directions stay on the hinted first engine of
group 0. When an engine is selected with `--h2dEngine` / `--d2hEngine` or
`-g` / `-n`, both directions run without the hint, on the engines as selected,
so `--h2dEngine=ccs0` times copies on the compute engine. The kernel driven
tests never use the hint.

```
 ./ze_bandwidth -t h2d --immediate --useEvents
 ./ze_bandwidth -t h2d --immediate --useEvents --h2dEngine=bcs0
```

# Bidirectional tests

Both directions are enqueued behind a single event that the host signals once
everything is submitted, so they are released together and no submission cost
lands inside the measured window.

`bidir` runs both directions at the same transfer size and reports the aggregate.

`bidir_h2d` and `bidir_d2h` report one direction only and run the other as
interfering traffic at **twice** the size, so that the interference outlives the
measured copy. Without that, the interfering copy finishes first and the tail of
the measured copy runs unopposed, which inflates the result while still looking
like a bidirectional measurement.

With `--useEvents` these tests also report how well the two directions actually
overlapped, and warn when they did not:

* `bidir` reports `overlap`, the overlapping fraction of the combined span. It
  should approach 1.0.
* `bidir_h2d` and `bidir_d2h` report `coverage`, the fraction of the measured
  copy that was contended. It should approach 1.0. The combined-span fraction is
  about 0.5 here by construction, because the interfering copy is twice as long,
  so `coverage` rather than `overlap` is the meaningful number.

A low value means the two directions did not run concurrently for the whole
measurement, and the reported bandwidth is not full duplex. The two common causes
are different:

* Both directions were placed on the same engine, in which case they serialise
  completely and the metric reads 0. Two copies on one copy engine, or the
  measured and interfering copy on one engine, both produce this.
* The device has a single path to host memory, as an integrated GPU does. There
  the two directions contend for one memory controller, so a value below the
  threshold is expected rather than a misconfiguration.

With the default engines the two directions run on different engines:
Host-to-Device on `BCS0` and Device-to-Host on `BCS1`, or on `CCS0` when the
device has a single copy engine (see [Copy offload](#copy-offload)). A device
without a copy engine, or a set of devices whose queue groups differ, runs both
directions on `CCS0` with the copy offload hint, so the driver decides which
engines they run on, and ze_bandwidth prints a note at start-up instead:

```
NOTE: both directions use CCS0, so the driver decides which copy engines they run on;
      --useEvents reports whether they overlapped.
```

When both directions are placed on the same named engine, for example
`--h2dEngine=bcs0 --d2hEngine=bcs0`, the placement is reported at start-up,
before any measurement and whether or not `--useEvents` was passed:

```
WARNING: both directions were placed on BCS0, so they serialise and the reported
         figure is not full duplex.
         Name a second engine to measure both directions at once, for example
         --h2dEngine=bcs0 --d2hEngine=ccs0.
```

The run still proceeds, because a deliberate same-engine run is the control that
shows the overlap metric collapsing to 0. A part with one copy engine can still
measure genuine bidirectional traffic by pairing it with the compute engine.

# Kernel driven transfers

`h2d_kernel` and `d2h_kernel` copy with a kernel instead of a copy engine. Each thread
moves several 16 byte elements with a software pipeline of loads issued before
the first store.

`bidir_kernel` uses a single kernel that alternates copy direction across fixed
512 byte stripes, so one dispatch on one queue produces traffic in both
directions at once. This is the only way to obtain bidirectional traffic over the
EUs on a part that exposes a single compute engine.

Notes on interpreting `bidir_kernel`:

* The first line of each device is the **aggregate** of both directions. It is
  followed by one line per direction, labelled `Host->Device` and
  `Device->Host`, each with the bytes that direction moved:

  ```
  ./ze_bandwidth -t bidir_kernel -s 536870912 --useEvents --h2dEngine ccs0
  	[Device 0  536870912]:  BW = 81.685386 GBPS  Latency =   6572.42 usec
  	[Device 0  268435456]:  BW = 40.842693 GBPS  Latency =   6572.42 usec  Host->Device
  	[Device 0  268435456]:  BW = 40.842693 GBPS  Latency =   6572.42 usec  Device->Host
  ```

  Compare a per direction figure of another tool against these lines, not
  against the aggregate, which is about twice as large.
* A single dispatch yields a single pair of timestamps, so each direction is its
  own bytes divided by the time of the whole kernel. The directions alternate
  every stripe across the work items, so they run at the same time, but a
  direction that finished early would not show on its own line.
* Transfers are a whole number of stripe pairs, so the two directions move the
  same number of bytes, half of the aggregate each.
* With `--csv` these tests add a `Direction` column: empty on the aggregate
  row, `Host->Device` or `Device->Host` on the others.
* Transfer sizes are rounded down to a whole number of stripe pairs, and sizes
  below one stripe pair (1024 bytes) are skipped with a message naming the size.
  The size printed on each result line is the number of bytes actually moved.
* `-v` for this test compares against the stripe pattern rather than expecting a
  plain copy. The kernel is a bandwidth generator: odd stripes move the device
  buffer into the host buffer while even stripes move the host buffer into the
  device buffer, so afterwards both buffers hold the same value in each stripe
  and which of the two fill patterns that is depends on the stripe parity.

The kernel is built from `ze_bandwidth_copy.cl` at run time, which is installed
next to the binary; run the benchmark from its install directory. Building
OpenCL C directly is a driver extension, so on a driver without it the module
creation fails and the build log is printed.

# Multi device host transfers

`all_to_host` and `host_to_all` measure one device at a time while every other
device generates interfering traffic in the same direction, and report the
measured device's bandwidth per device. The interfering copies run at twice the
size so that they outlive the measured copy.

`all_to_host_bidir` and `host_to_all_bidir` add traffic in the opposite
direction, on the measured device and on every interfering device.

The `_kernel` variants drive the same topologies with a compute kernel instead
of a copy engine. `host_to_all_bidir_kernel` uses the split direction kernel,
so each device needs only one queue and one buffer pair. As for
`bidir_kernel`, each device prints the aggregate of both directions followed
by its `Host->Device` and `Device->Host` lines.

There is deliberately no `all_to_host_bidir_kernel`. The split direction kernel
is symmetric, so it would have been the same measurement under a second name;
passing that token reports where it went rather than silently aliasing it. Use
`host_to_all_bidir_kernel` for it: its `Device->Host` line is the device to
host direction of a bidirectional kernel run on every device.

The measured direction runs on the engine named for it, so `all_to_host*` takes
its engine from `--d2hEngine` and `host_to_all*` from `--h2dEngine`. The
bidirectional variants run the opposite direction on the other engine.

These tests use every enumerated device by default. Pass `-d` to restrict them
to a subset; with a single device there is no interfering traffic and the test
degenerates to the corresponding single device measurement, which the output
notes.

With `--useEvents`, `all_to_host_bidir` and `host_to_all_bidir` also report
`coverage`: the fraction of the measured copy during which the opposite
direction on the *same* device was also in flight. It should approach 1.0, and
a low value means the two directions serialised on one engine.

Coverage deliberately says nothing about the interfering traffic on the other
devices. Each device timestamps against its own free running clock, so spans
from different devices cannot be compared and cross device interference cannot
be measured this way. To confirm the interference is biting, compare a run
against the same test with `-d` restricted to one device.

A transfer size is skipped, with a message naming the shortfall, when the
interfering devices would not fit their buffers in device memory. `-v` checks
the measured device only; the interfering devices move data but are not
verified. `--immediate` is not supported by these tests.


# Host buffer placement

`zeMemAllocHost` takes no device. The driver creates a host allocation through
the first device of the context, and the kernel takes its pages from the NUMA
node of that device. On a multi socket host, with every device in one context,
all host buffers therefore come from the node of device 0, and the devices on
the other socket reach host memory across the socket link: a figure such as
`host_to_all` then measures the CPU interconnect rather than the device.
`numactl` does not change this, because the pages are taken by the kernel
driver, not faulted in by the process.

`--hostNuma` decides where the host buffers of the timed transfers come from
and which CPUs submit the work:

| value | contexts | host buffers | submitting thread |
| --- | --- | --- | --- |
| `auto` (default) | one per device | from each device's own node | pinned to the node of the measured device |
| `none` | one shared context | all from the node of device 0 | not pinned |
| `N` | one per device | placed on node `N` | pinned to node `N` |

`auto` keeps one shared context on a host with a single NUMA node, where there
is nothing to balance, and says so when it was asked for explicitly. A device
whose node is unknown still gets its own context, with a warning naming it,
but the thread is not pinned for it. A node `N` that is not online is rejected.

The pinning uses only CPUs that the process affinity already allows, so a run
started under `taskset` stays on the CPUs it was given; when none of them
belongs to the node the thread is left alone and a note says so. The multi
device tests re-pin for each measured device, the other tests pin only when
all selected devices share a node.

## How each mode places the buffers

With a context per device (`auto` and `N`) every buffer, queue, command list,
event and kernel of a device is created in that device's context. An event
cannot be waited on outside its context, so the host controlled gate that
releases every device at once is one event per context, signalled in a loop;
measured on a four GPU host, that loop takes 1.3 to 2.3 us (median of four
runs), against transfers of milliseconds. A shared context keeps its single
event.

`auto` uses plain `zeMemAllocHost` in each device's context, so the buffers
are the driver's own allocations, as with `none`, and only their node changes.

`N` cannot be expressed as a context arrangement, so the tool places the
memory itself: it maps anonymous memory, binds it to node `N` with `mbind`,
faults it in there, checks the node of the first and last page, and maps it
into the device's context with `zeMemAllocHost` and
`ze_external_memmap_sysmem_ext_desc_t` (`ZE_extension_external_memmap_sysmem`).
The result is a host USM allocation, so the kernel driven tests use it too.
The driver maps such memory for the first device of a context only, which is
why this mode also needs a context per device. Without the extension, or when
a buffer cannot be placed, the buffer comes from the device's own context
instead and a warning says so. Buffers of 2 MB and more are 2 MB aligned and
advised for transparent huge pages.

## Which placement a run used

The start-up banner prints one line, for example:

```
Host NUMA placement: mode=auto, host buffers=per-device context, device 0 -> node 0, device 2 -> node 1
```

`host buffers=` is `shared context`, `per-device context` or `placed,
per-device context`. The line goes to the commentary stream, which is stderr
under `--csv`, so the CSV output on stdout stays unchanged.

With `--hostNuma=none` on a multi node host, a note names the selected devices
that take their host buffers from another node than their own:

```
NOTE: devices 2 3 take their host buffers from NUMA node 0, the node of device 0, so their transfers cross the interconnect; --hostNuma=auto gives each device host buffers on its own node
```

## Reading the numbers

`auto` and `none` use the same kind of allocation, so comparing them shows the
effect of placement alone. `N` uses memory of the application mapped by the
driver, which is a different allocation from the driver's own: to isolate a
NUMA effect with it, compare two placed runs, for example `--hostNuma=0`
against `--hostNuma=1` on a device that sits on node 0, rather than a placed
run against `none`.

Whether placement moves a figure at all is a property of the part and of the
direction. Where the link saturates well below host memory bandwidth, local
and remote nodes measure the same.

# Samples

`--samples N` runs the `-w` warmup once and then measures the `-i` iterations
N times in the same process, with the same buffers and engines. Every result
line is printed once, after the last sample, and each value on it (bandwidth,
latency, and `overlap` or `coverage` where present) is the median of its own
N values. The `[Total` line is a line of its own, so it is not recomputed from
the medians of the per device lines. With an even N the median is the mean of
the two middle values. The default, 1, prints every result as measured.

Notes printed per measurement, such as a dropped iteration or a low coverage,
are printed for each sample before the medians. A device whose iterations were
all dropped in one sample keeps its place and takes its median over the samples
it has a value in.

A run with 512 MB copies, 16 copies per sample (`-i 16`) and the median of 3
samples, timed with GPU timestamps:

```
./ze_bandwidth -t h2d -s 536870912 -i 16 --samples 3 --useEvents --h2dEngine bcs0
```

# Getting stable numbers

* Each device's PCI address and NUMA node are printed at start-up. Per-device
  figures under `-d` frequently split along the topology, and knowing which
  devices share a socket or an upstream port tells you whether a slow device is
  actually slow or merely sharing a saturated path with its neighbour. Compare
  each device alone against pairs before reading a split as a device
  difference. Use `--hostNuma` rather than `numactl` to test placement
  effects: `numactl` does not reach host allocations made by the driver.
* On parts whose GPU frequency ramps under load, the default `-w 100` may
  still not be enough and run to run means can differ by more than 1.5x. Use a
  much larger warmup, for example `-w 500`, for any figure that will be
  reported.
* On Linux, set the CPU frequency governor to `performance`. A `powersave`
  governor is frequently the dominant source of run to run variance.
* Pinning away from the CPU core that services the GPU interrupt has been
  measured to matter little for this benchmark: on a PTL part whose `xe`
  interrupt is bound to a single core, running there cost 0.6% at a 128 MB
  transfer and 3.4% at a 4 KB transfer. Transfers of this size are bound by the
  device, not by submission latency. Pin with `taskset` away from the core listed
  in `/proc/interrupts` if chasing small differences, but do not expect it to
  change a bandwidth figure.
* `--useEvents` excludes submission and synchronisation cost, so it is the better
  choice with `--immediate`, where the copy is appended inside the timing loop,
  and for `bidir_h2d` / `bidir_d2h`, where it also reports the coverage.
* `--useEvents` changes the per device figures only. The `[Total` line stays on
  the host timer, because timestamps taken on different devices come from
  different clocks and cannot be combined into one span.

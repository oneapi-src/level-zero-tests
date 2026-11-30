/*
 *
 * Copyright (C) 2019-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

__kernel void copy_peer(__global const uint4 *src, __global uint4 *dst,
                        ulong size) {
  const ulong count = size / sizeof(uint4);
  for (ulong i = get_global_id(0); i < count; i += get_global_size(0)) {
    dst[i] = src[i];
  }

  if (get_global_id(0) == 0) {
    __global const uchar *src_bytes = (__global const uchar *)src;
    __global uchar *dst_bytes = (__global uchar *)dst;
    for (ulong i = count * sizeof(uint4); i < size; i++) {
      dst_bytes[i] = src_bytes[i];
    }
  }
}

#ifdef COPY_PEER_THROTTLED
#define MAX_EU_THREAD_PAUSE 32

void __attribute__((overloadable)) intel_eu_thread_pause(uint value);

// Each work-group copies one block per iteration, then one work-item pauses
// the EU thread and the work-group waits on a barrier. The number of
// work-groups per launch sets the write rate.
__attribute__((intel_reqd_sub_group_size(16))) __kernel void
copy_peer_throttled(__global const uint4 *src, __global uint4 *dst,
                    ulong size) {
  const ulong count = size / sizeof(uint4);
  const ulong lid = get_local_id(0);

  for (ulong base = get_group_id(0) * get_local_size(0); base < count;
       base += get_global_size(0)) {
    const ulong idx = base + lid;
    if (idx < count) {
      dst[idx] = src[idx];
    }
    if (lid == 0) {
      intel_eu_thread_pause(MAX_EU_THREAD_PAUSE);
    }
    barrier(CLK_LOCAL_MEM_FENCE);
  }

  if (get_global_id(0) == 0) {
    __global const uchar *src_bytes = (__global const uchar *)src;
    __global uchar *dst_bytes = (__global uchar *)dst;
    for (ulong i = count * sizeof(uint4); i < size; i++) {
      dst_bytes[i] = src_bytes[i];
    }
  }
}
#endif

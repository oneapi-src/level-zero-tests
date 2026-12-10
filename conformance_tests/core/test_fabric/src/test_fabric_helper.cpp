/*
 *
 * Copyright (C) 2022 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "utils/utils_child.hpp"
#include "test_harness/test_harness.hpp"
#include "logging/logging.hpp"

namespace lzt = level_zero_tests;

int main(int argc, char **argv) {
  return lzt::run_child([] {
    ASSERT_ZE_RESULT_SUCCESS(zeInit(0));
    auto vertices = lzt::get_ze_fabric_vertices();
    ASSERT_EQ(vertices.size(), 1u);

    auto sub_vertices = lzt::get_ze_fabric_sub_vertices(vertices[0]);
    EXPECT_LE(sub_vertices.size(), 1u);
  });
}

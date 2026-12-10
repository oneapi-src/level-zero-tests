/*
 * Copyright (C) 2026 Intel Corporation
 * SPDX-License-Identifier: MIT
 */

#include "utils/utils_child.hpp"
#include "utils/utils_interprocess.hpp"
#include "utils_child_helper.hpp"

#include <stdexcept>
#include <string>

#include <gtest/gtest.h>

#include "utils/utils_gtest_helper.hpp"
#include "utils/utils_string.hpp"

namespace lzt = level_zero_tests;
namespace mode = level_zero_tests::child_helper::mode;

namespace {

ze_result_t zeFailingCall(int, void *) { return ZE_RESULT_ERROR_DEVICE_LOST; }

ze_result_t zeUnknownResultCall(int) {
  return static_cast<ze_result_t>(0x7ffffff0);
}

} // namespace

int main(int argc, char **argv) {
  const std::string selected = argc > 1 ? argv[1] : "";
  return lzt::run_child([&] {
    if (selected == mode::skip) {
      lzt::skip_child("nothing to test");
    } else if (selected == mode::check_fails) {
      EXPECT_EQ(1, 2);
    } else if (selected == mode::fails_then_skips) {
      EXPECT_EQ(1, 2);
      lzt::skip_child("nothing left to test");
    } else if (selected == mode::throws) {
      throw std::runtime_error("helper threw");
    } else if (selected == mode::ze_check_fails) {
      EXPECT_ZE_RESULT_SUCCESS(zeFailingCall(1, nullptr));
    } else if (selected == mode::ze_check_unknown_result) {
      EXPECT_ZE_RESULT_SUCCESS(zeUnknownResultCall(1));
    } else if (selected == mode::ze_check_numeric_result) {
      // How a check reads in a file that does not include utils_string.hpp.
      ADD_FAILURE() << "Expected equality of these values:\n"
                       "  ZE_RESULT_SUCCESS\n"
                       "    Which is: 0\n"
                       "  lzt_expect_ze_result_success_macro\n"
                       "    Which is: 1879048193\n"
                       " --> zeFailingCall(1, nullptr)";
    } else if (selected == mode::ze_check_unusable_results) {
      for (const char *value :
           {"-1", "4294967295", "4-byte object <01-00 00-70>"}) {
        ADD_FAILURE() << "    Which is: " << value
                      << "\n --> zeFailingCall(1, nullptr)";
      }
    } else if (selected == mode::many_failures) {
      lzt::failure_record record;
      record.message =
          std::string(lzt::child_helper::failure_message_size, 'x') + " end";
      for (int i = 0; i < lzt::child_helper::failure_count; ++i) {
        lzt::record_failure(record);
      }
      throw std::runtime_error("done");
    } else if (selected == mode::os_error) {
      lzt::shared_memory::open(lzt::child_helper::missing_shared_memory, 8);
    } else if (selected != mode::pass) {
      throw std::invalid_argument("unknown mode " + selected);
    }
  });
}

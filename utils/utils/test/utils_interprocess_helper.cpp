/*
 * Copyright (C) 2026 Intel Corporation
 * SPDX-License-Identifier: MIT
 */

#include "utils/utils_interprocess.hpp"
#include "utils_interprocess_helper.hpp"

#include <string>
#include <system_error>

namespace lzt = level_zero_tests;
namespace helper = level_zero_tests::interprocess_helper;
using helper::exit_code;

namespace {

int run_shared_memory(const std::string &name) {
  lzt::shared_memory memory;
  try {
    memory = lzt::shared_memory::open(name, sizeof(helper::shared_block));
  } catch (const std::system_error &) {
    return helper::to_int(exit_code::open_failed);
  }
  auto *block = static_cast<helper::shared_block *>(memory.data());
  if (block->parent_value != helper::parent_value) {
    return helper::to_int(exit_code::unexpected_contents);
  }
  block->child_value = helper::child_value;
  return helper::to_int(exit_code::success);
}

int run_semaphore(const std::string &name) {
  try {
    auto semaphore = lzt::named_semaphore::open(name);
    semaphore.post();
  } catch (const std::system_error &) {
    return helper::to_int(exit_code::open_failed);
  }
  return helper::to_int(exit_code::success);
}

} // namespace

int main(int argc, char **argv) {
  if (argc != 3) {
    return helper::to_int(exit_code::bad_arguments);
  }
  const std::string selected_mode = argv[1];
  const std::string name = argv[2];
  if (selected_mode == helper::mode::shared_memory) {
    return run_shared_memory(name);
  }
  if (selected_mode == helper::mode::semaphore) {
    return run_semaphore(name);
  }
  return helper::to_int(exit_code::unknown_mode);
}

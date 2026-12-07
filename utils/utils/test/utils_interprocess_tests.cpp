/*
 * Copyright (C) 2026 Intel Corporation
 * SPDX-License-Identifier: MIT
 */

#include "utils/utils_gtest_helper.hpp"
#include "utils/utils_interprocess.hpp"
#include "utils/utils_process.hpp"
#include "utils/utils_system.hpp"
#include "utils_interprocess_helper.hpp"
#include "gtest/gtest.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <future>
#include <string>
#include <system_error>
#include <utility>

namespace lzt = level_zero_tests;
namespace helper = level_zero_tests::interprocess_helper;
using helper::exit_code;
using namespace std::chrono_literals;

namespace {

std::string unique_name(const std::string &suffix) {
  return "lzt_interprocess_test_" + std::to_string(lzt::get_process_id()) +
         "_" + suffix;
}

template <typename Object> class scoped_name {
public:
  explicit scoped_name(const std::string &suffix) : name_(unique_name(suffix)) {
    Object::remove(name_);
  }
  ~scoped_name() { Object::remove(name_); }

  const std::string &get() const { return name_; }

private:
  std::string name_;
};

using scoped_shared_memory_name = scoped_name<lzt::shared_memory>;
using scoped_semaphore_name = scoped_name<lzt::named_semaphore>;

int run_helper(const std::string &mode, const std::string &name) {
  const auto helper_path = lzt::find_helper_executable(
      "utils_interprocess_test_helper",
      {lzt::current_executable_path().parent_path()});
  lzt::process child(helper_path, {mode, name});
  return child.wait();
}

LZT_TEST(SharedMemory, CreatedMemoryIsZeroed) {
  scoped_shared_memory_name name("zeroed");
  constexpr std::size_t size = 4096;
  auto memory = lzt::shared_memory::create(name.get(), size);
  ASSERT_NE(memory.data(), nullptr);
  ASSERT_EQ(memory.size(), size);
  const auto *bytes = static_cast<const unsigned char *>(memory.data());
  for (std::size_t i = 0; i < size; ++i) {
    ASSERT_EQ(bytes[i], 0u) << "at offset " << i;
  }
}

LZT_TEST(SharedMemory, OpenedMappingSharesContentsWithCreator) {
  scoped_shared_memory_name name("shares");
  auto created = lzt::shared_memory::create(name.get(), sizeof(std::uint64_t));
  auto opened = lzt::shared_memory::open(name.get(), sizeof(std::uint64_t));
  ASSERT_NE(created.data(), opened.data());

  *static_cast<std::uint64_t *>(created.data()) = helper::parent_value;
  EXPECT_EQ(*static_cast<std::uint64_t *>(opened.data()), helper::parent_value);

  *static_cast<std::uint64_t *>(opened.data()) = helper::child_value;
  EXPECT_EQ(*static_cast<std::uint64_t *>(created.data()), helper::child_value);
}

LZT_TEST(SharedMemory, CreateFailsWhenNameExists) {
  scoped_shared_memory_name name("exists");
  auto memory = lzt::shared_memory::create(name.get(), 64);
  EXPECT_THROW(lzt::shared_memory::create(name.get(), 64), std::system_error);
}

LZT_TEST(SharedMemory, OpenFailsWhenNameIsMissing) {
  scoped_shared_memory_name name("missing");
  EXPECT_THROW(lzt::shared_memory::open(name.get(), 64), std::system_error);
}

LZT_TEST(SharedMemory, OpenErrorNamesTheCallSite) {
  scoped_shared_memory_name name("missing_site");
  const int line = __LINE__ + 2;
  try {
    lzt::shared_memory::open(name.get(), 64);
    FAIL() << "opening a missing name succeeded";
  } catch (const lzt::located_error &error) {
    EXPECT_EQ(error.where().line, line);
    const std::string message = error.what();
    EXPECT_NE(message.find("lzt::shared_memory::open at "), std::string::npos)
        << message;
    EXPECT_NE(message.find(__FILE__ ":" + std::to_string(line)),
              std::string::npos)
        << message;
  }
}

LZT_TEST(SharedMemory, NameCanBeCreatedAgainAfterRemove) {
  scoped_shared_memory_name name("recreate");
  {
    auto memory = lzt::shared_memory::create(name.get(), 64);
    *static_cast<unsigned char *>(memory.data()) = 0xab;
  }
  lzt::shared_memory::remove(name.get());
  auto memory = lzt::shared_memory::create(name.get(), 64);
  EXPECT_EQ(*static_cast<unsigned char *>(memory.data()), 0u);
}

LZT_TEST(SharedMemory, MoveTransfersMapping) {
  scoped_shared_memory_name name("move");
  auto source = lzt::shared_memory::create(name.get(), 64);
  void *const data = source.data();

  lzt::shared_memory moved(std::move(source));
  EXPECT_EQ(source.data(), nullptr);
  EXPECT_EQ(source.size(), 0u);
  EXPECT_EQ(moved.data(), data);
  EXPECT_EQ(moved.size(), 64u);

  lzt::shared_memory assigned;
  assigned = std::move(moved);
  EXPECT_EQ(moved.data(), nullptr);
  EXPECT_EQ(assigned.data(), data);
  *static_cast<unsigned char *>(assigned.data()) = 1;
}

LZT_TEST(SharedMemory, ChildProcessReadsAndWritesContents) {
  scoped_shared_memory_name name("child");
  auto memory =
      lzt::shared_memory::create(name.get(), sizeof(helper::shared_block));
  auto *block = static_cast<helper::shared_block *>(memory.data());
  block->parent_value = helper::parent_value;

  EXPECT_EQ(run_helper(helper::mode::shared_memory, name.get()),
            helper::to_int(exit_code::success));
  EXPECT_EQ(block->child_value, helper::child_value);
}

LZT_TEST(SharedMemory, ContentsOutliveCreatorMappingUntilRemove) {
  scoped_shared_memory_name name("outlive");
  {
    auto memory =
        lzt::shared_memory::create(name.get(), sizeof(helper::shared_block));
    static_cast<helper::shared_block *>(memory.data())->parent_value =
        helper::parent_value;
  }

  ASSERT_EQ(run_helper(helper::mode::shared_memory, name.get()),
            helper::to_int(exit_code::success));
  auto memory =
      lzt::shared_memory::open(name.get(), sizeof(helper::shared_block));
  EXPECT_EQ(static_cast<helper::shared_block *>(memory.data())->child_value,
            helper::child_value);
}

LZT_TEST(SharedMemory, ChildProcessFailsToOpenMissingName) {
  scoped_shared_memory_name name("child_missing");
  EXPECT_EQ(run_helper(helper::mode::shared_memory, name.get()),
            helper::to_int(exit_code::open_failed));
}

LZT_TEST(NamedSemaphore, InitialCountAllowsThatManyWaits) {
  scoped_semaphore_name name("initial");
  auto semaphore = lzt::named_semaphore::create(name.get(), 2);
  semaphore.wait();
  semaphore.wait();
  semaphore.post();
  semaphore.wait();
}

LZT_TEST(NamedSemaphore, PostThroughOpenedHandleReleasesWaiter) {
  scoped_semaphore_name name("post");
  auto created = lzt::named_semaphore::create(name.get(), 0);
  auto waiter = std::async(std::launch::async, [&created] { created.wait(); });
  EXPECT_EQ(waiter.wait_for(100ms), std::future_status::timeout);

  auto opened = lzt::named_semaphore::open(name.get());
  opened.post();
  EXPECT_EQ(waiter.wait_for(10s), std::future_status::ready);
  waiter.get();
}

LZT_TEST(NamedSemaphore, CreateFailsWhenNameExists) {
  scoped_semaphore_name name("exists");
  auto semaphore = lzt::named_semaphore::create(name.get(), 0);
  EXPECT_THROW(lzt::named_semaphore::create(name.get(), 0), std::system_error);
}

LZT_TEST(NamedSemaphore, OpenFailsWhenNameIsMissing) {
  scoped_semaphore_name name("missing");
  EXPECT_THROW(lzt::named_semaphore::open(name.get()), std::system_error);
}

LZT_TEST(NamedSemaphore, MoveTransfersHandle) {
  scoped_semaphore_name name("move");
  auto source = lzt::named_semaphore::create(name.get(), 1);
  lzt::named_semaphore moved(std::move(source));
  moved.wait();

  lzt::named_semaphore assigned;
  assigned = std::move(moved);
  assigned.post();
  assigned.wait();
}

LZT_TEST(NamedSemaphore, ChildProcessPostReleasesParent) {
  scoped_semaphore_name name("child");
  auto semaphore = lzt::named_semaphore::create(name.get(), 0);
  ASSERT_EQ(run_helper(helper::mode::semaphore, name.get()),
            helper::to_int(exit_code::success));
  semaphore.wait();
}

LZT_TEST(NamedSemaphore, CountOutlivesCreatorHandleUntilRemove) {
  scoped_semaphore_name name("outlive");
  { auto semaphore = lzt::named_semaphore::create(name.get(), 0); }

  ASSERT_EQ(run_helper(helper::mode::semaphore, name.get()),
            helper::to_int(exit_code::success));
  auto semaphore = lzt::named_semaphore::open(name.get());
  semaphore.wait();
}

LZT_TEST(NamedSemaphore, ChildProcessFailsToOpenMissingName) {
  scoped_semaphore_name name("child_missing");
  EXPECT_EQ(run_helper(helper::mode::semaphore, name.get()),
            helper::to_int(exit_code::open_failed));
}

} // namespace

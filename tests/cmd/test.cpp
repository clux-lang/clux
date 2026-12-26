// Description: Unit tests for src/cmd/test.c: the test subcommand stub
//              dispatches to cmd_not_implemented (exit 1) and registers
//              the --backend option (default "c") and --keep-c flag.
// Create: 2026-12-26
#include "cmd/test.h"

#include <cstdlib>
#include <initializer_list>
#include <vector>

#include <gtest/gtest.h>

namespace {

size_t live_blocks = 0;

void *counting_alloc(size_t size) {
  void *ptr = std::malloc(size);
  if (ptr != nullptr) {
    ++live_blocks;
  }
  return ptr;
}

void counting_free(void *ptr) {
  if (ptr != nullptr) {
    --live_blocks;
  }
  std::free(ptr);
}

std::vector<char *> make_argv(std::initializer_list<const char *> args) {
  std::vector<char *> argv;
  for (const char *arg : args) {
    argv.push_back(const_cast<char *>(arg));
  }
  return argv;
}

} // namespace

class TestCmdTest : public ::testing::Test {
protected:
  allocator_t *allocator = nullptr;
  cmdline_t *parser = nullptr;

  void SetUp() override {
    live_blocks = 0;
    allocator = create_allocator(counting_alloc, counting_free);
    parser = create_cmdline(allocator, "clux", "Clux.");
    cmd_test_register(parser, allocator);
  }

  void TearDown() override {
    delete_cmdline(&parser);
    delete_allocator(&allocator);
    EXPECT_EQ(live_blocks, 0u);
  }
};

/**
 * Scene: "clux test main.cx".
 * Expect: exit 1 from the not-implemented stub.
 */
TEST_F(TestCmdTest, TestStubReturnsOne) {
  std::vector<char *> argv = make_argv({"clux", "test", "main.cx"});
  EXPECT_EQ(cmdline_run(parser, static_cast<int>(argv.size()), argv.data()),
            1);
}

/**
 * Scene: parse-level check of the test option table.
 * Expect: --keep-c parses, and the --backend default "c" is pre-parsed
 *         and queryable without being supplied.
 */
TEST_F(TestCmdTest, TestParsesBackendDefaultAndKeepC) {
  std::vector<char *> argv = make_argv({"clux", "test", "--keep-c"});
  cmdline_options_t *options = cmdline_parse(
      parser, static_cast<int>(argv.size()), argv.data(), nullptr);
  ASSERT_NE(options, nullptr);
  EXPECT_TRUE(cmdline_options_get_flag(options, "keep-c"));
  EXPECT_STREQ(cmdline_options_get_string(options, "backend"), "c");
  delete_cmdline_options(&options);
}

// Description: Unit tests for src/cmd/format.c: the format subcommand
//              stub dispatches to cmd_not_implemented (exit 1) and
//              registers the -o/--output option.
// Create: 2026-12-26
#include "cmd/common.h"
#include "cmd/format.h"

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

class TestCmdFormat : public ::testing::Test {
protected:
  allocator_t *allocator = nullptr;
  cmdline_t *parser = nullptr;

  void SetUp() override {
    live_blocks = 0;
    allocator = create_allocator(counting_alloc, counting_free);
    parser = create_cmdline(allocator, "clux", "Clux.");
    cmd_format_register(parser, allocator);
  }

  void TearDown() override {
    delete_cmdline(&parser);
    delete_allocator(&allocator);
    EXPECT_EQ(live_blocks, 0u);
  }

  int run(std::initializer_list<const char *> args) {
    std::vector<char *> argv = make_argv(args);
    return cmdline_run(parser, static_cast<int>(argv.size()), argv.data());
  }
};

/**
 * Scene: "clux format main.cx" and bare "clux format".
 * Expect: both dispatch to the not-implemented stub and exit 1, with
 *         and without an input name.
 */
TEST_F(TestCmdFormat, FormatStubReturnsOneWithAndWithoutInput) {
  EXPECT_EQ(run({"clux", "format", "main.cx"}), 1);
  EXPECT_EQ(run({"clux", "format"}), 1);
}

/**
 * Scene: parse-level check of the format option table.
 * Expect: the -o/--output string option carries the given value.
 */
TEST_F(TestCmdFormat, FormatParsesOutputOption) {
  std::vector<char *> argv = make_argv({"clux", "format", "-o", "f.cx"});
  cmdline_options_t *options = cmdline_parse(
      parser, static_cast<int>(argv.size()), argv.data(), nullptr);
  ASSERT_NE(options, nullptr);
  EXPECT_STREQ(cmdline_options_get_string(options, "output"), "f.cx");
  delete_cmdline_options(&options);
}

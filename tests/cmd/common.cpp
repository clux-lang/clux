// Description: Unit tests for src/cmd/common.c: first-positional access
//              and the not-implemented stub helper.
// Create: 2026-12-26
#include "cmd/common.h"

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

class TestCmdCommon : public ::testing::Test {
protected:
  allocator_t *allocator = nullptr;
  cmdline_t *parser = nullptr;

  void SetUp() override {
    live_blocks = 0;
    allocator = create_allocator(counting_alloc, counting_free);
    parser = create_cmdline(allocator, "prog", "Prog.");
    cmdline_command_spec_t spec = {};
    spec.name = "run";
    EXPECT_TRUE(cmdline_add_command(parser, &spec));
  }

  void TearDown() override {
    delete_cmdline(&parser);
    delete_allocator(&allocator);
    EXPECT_EQ(live_blocks, 0u);
  }

  // Parses argv against the registered "run" command; asserts success
  // and returns the caller-owned options.
  cmdline_options_t *parse_ok(const std::vector<char *> &argv) {
    cmdline_options_t *options = cmdline_parse(
        parser, static_cast<int>(argv.size()),
        const_cast<char **>(argv.data()), nullptr);
    EXPECT_NE(options, nullptr);
    return options;
  }
};

/**
 * Scene: options carrying one positional.
 * Expect: cmd_first_positional returns positional 0 verbatim.
 */
TEST_F(TestCmdCommon, FirstPositionalReturnsPositionalZero) {
  std::vector<char *> argv = make_argv({"prog", "run", "main.cx"});
  cmdline_options_t *options = parse_ok(argv);
  ASSERT_NE(options, nullptr);
  EXPECT_STREQ(cmd_first_positional(options), "main.cx");
  delete_cmdline_options(&options);
}

/**
 * Scene: no positional given and NULL options.
 * Expect: cmd_first_positional yields NULL in both cases.
 */
TEST_F(TestCmdCommon, FirstPositionalIsNullWithoutPositional) {
  std::vector<char *> argv = make_argv({"prog", "run"});
  cmdline_options_t *options = parse_ok(argv);
  ASSERT_NE(options, nullptr);
  EXPECT_EQ(cmd_first_positional(options), nullptr);
  EXPECT_EQ(cmd_first_positional(nullptr), nullptr);
  delete_cmdline_options(&options);
}

/**
 * Scene: cmd_not_implemented with and without an input name (prints to
 *        stderr — asserted through the documented return value).
 * Expect: both variants return 1.
 */
TEST_F(TestCmdCommon, NotImplementedReturnsOneWithAndWithoutInput) {
  EXPECT_EQ(cmd_not_implemented("format", "main.cx"), 1);
  EXPECT_EQ(cmd_not_implemented("install", nullptr), 1);
}

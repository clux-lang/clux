// Description: Unit tests for src/cmd/version.c: the "version" subcommand
//              registers a callback that prints "clux 0.1.0-dev" and
//              returns 0. Printed bytes go to the real stdout (per the
//              core/cmdline.cpp convention we assert exit codes and
//              parse-level state, not the printed stream).
// Create: 2026-12-26
#include "cmd/version.h"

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

class TestCmdVersion : public ::testing::Test {
protected:
  allocator_t *allocator = nullptr;
  cmdline_t *parser = nullptr;

  void SetUp() override {
    live_blocks = 0;
    allocator = create_allocator(counting_alloc, counting_free);
    parser = create_cmdline(allocator, "clux", "Clux.");
    cmd_version_register(parser, allocator);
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
 * Scene: "clux version" dispatched through cmdline_run.
 * Expect: the callback prints "clux 0.1.0-dev" to stdout and returns 0.
 */
TEST_F(TestCmdVersion, VersionCommandReturnsZero) {
  EXPECT_EQ(run({"clux", "version"}), 0);
}

/**
 * Scene: parse-level access to the registered version command.
 * Expect: parse succeeds, the command name is "version", and it holds no
 *         positionals.
 */
TEST_F(TestCmdVersion, VersionParsesWithoutOptions) {
  std::vector<char *> argv = make_argv({"clux", "version"});
  cmdline_options_t *options = cmdline_parse(
      parser, static_cast<int>(argv.size()), argv.data(), nullptr);
  ASSERT_NE(options, nullptr);
  EXPECT_STREQ(cmdline_options_get_command(options), "version");
  EXPECT_EQ(cmdline_options_get_positional_count(options), 0u);
  delete_cmdline_options(&options);
}

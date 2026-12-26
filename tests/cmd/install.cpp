// Description: Unit tests for src/cmd/install.c: the install subcommand
//              stub dispatches to cmd_not_implemented (exit 1) and
//              registers its three flags.
// Create: 2026-12-26
#include "cmd/install.h"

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

class TestCmdInstall : public ::testing::Test {
protected:
  allocator_t *allocator = nullptr;
  cmdline_t *parser = nullptr;

  void SetUp() override {
    live_blocks = 0;
    allocator = create_allocator(counting_alloc, counting_free);
    parser = create_cmdline(allocator, "clux", "Clux.");
    cmd_install_register(parser, allocator);
  }

  void TearDown() override {
    delete_cmdline(&parser);
    delete_allocator(&allocator);
    EXPECT_EQ(live_blocks, 0u);
  }
};

/**
 * Scene: "clux install" (positional-free by design).
 * Expect: exit 1 from the not-implemented stub.
 */
TEST_F(TestCmdInstall, InstallStubReturnsOne) {
  std::vector<char *> argv = make_argv({"clux", "install"});
  EXPECT_EQ(cmdline_run(parser, static_cast<int>(argv.size()), argv.data()),
            1);
}

/**
 * Scene: parse-level check of the install option table.
 * Expect: all three flags survive parsing.
 */
TEST_F(TestCmdInstall, InstallParsesAllFlags) {
  std::vector<char *> argv =
      make_argv({"clux", "install", "--allow-scripts", "--force", "--locked"});
  cmdline_options_t *options = cmdline_parse(
      parser, static_cast<int>(argv.size()), argv.data(), nullptr);
  ASSERT_NE(options, nullptr);
  EXPECT_TRUE(cmdline_options_get_flag(options, "allow-scripts"));
  EXPECT_TRUE(cmdline_options_get_flag(options, "force"));
  EXPECT_TRUE(cmdline_options_get_flag(options, "locked"));
  delete_cmdline_options(&options);
}

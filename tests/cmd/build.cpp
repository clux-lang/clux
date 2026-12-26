// Description: Unit tests for src/cmd/build.c: the build subcommand's
//              missing-positional exit code, the six-option table, and
//              the --perf -> g_perf_report_enabled global wiring.
//              stderr text is asserted through exit codes only.
// Create: 2026-12-26
#include "cmd/build.h"
#include "cmd/common.h"
#include "cmd/perf.h"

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

class TestCmdBuild : public ::testing::Test {
protected:
  allocator_t *allocator = nullptr;
  cmdline_t *parser = nullptr;

  void SetUp() override {
    live_blocks = 0;
    allocator = create_allocator(counting_alloc, counting_free);
    parser = create_cmdline(allocator, "clux", "Clux.");
    cmd_build_register(parser, allocator);
    // Shared perf global: reset so tests are order-independent.
    g_perf_report_enabled = false;
  }

  void TearDown() override {
    delete_cmdline(&parser);
    delete_allocator(&allocator);
    g_perf_report_enabled = false;
    EXPECT_EQ(live_blocks, 0u);
  }

  int run(std::initializer_list<const char *> args) {
    std::vector<char *> argv = make_argv(args);
    return cmdline_run(parser, static_cast<int>(argv.size()), argv.data());
  }
};

/**
 * Scene: "clux build" without a positional.
 * Expect: parse succeeds, the callback reports the error on stderr and
 *         returns exit code 2.
 */
TEST_F(TestCmdBuild, BuildWithoutPositionalReturnsTwo) {
  EXPECT_EQ(run({"clux", "build"}), 2);
  EXPECT_FALSE(g_perf_report_enabled);
}

/**
 * Scene: "clux build main.cx" with the debug defaults.
 * Expect: exit code 0 from the (stub) pipeline and the perf report left
 *         disabled.
 */
TEST_F(TestCmdBuild, BuildWithPositionalReturnsZero) {
  EXPECT_EQ(run({"clux", "build", "main.cx"}), 0);
  EXPECT_FALSE(g_perf_report_enabled);
}

/**
 * Scene: "clux build main.cx --emit-ast" dispatches to the AST emitter
 *        stub instead of the pipeline.
 * Expect: exit code 0 from the stub emitter.
 */
TEST_F(TestCmdBuild, BuildWithEmitAstReturnsZero) {
  EXPECT_EQ(run({"clux", "build", "main.cx", "--emit-ast"}), 0);
  EXPECT_FALSE(g_perf_report_enabled);
}

/**
 * Scene: "clux build main.cx --emit-c" dispatches to the C emitter stub
 *        instead of the pipeline.
 * Expect: exit code 0 from the stub emitter.
 */
TEST_F(TestCmdBuild, BuildWithEmitCReturnsZero) {
  EXPECT_EQ(run({"clux", "build", "main.cx", "--emit-c"}), 0);
  EXPECT_FALSE(g_perf_report_enabled);
}

/**
 * Scene: "clux build main.cx --perf".
 * Expect: exit code 0 and g_perf_report_enabled flipped to true.
 */
TEST_F(TestCmdBuild, BuildWithPerfFlagEnablesPerfReport) {
  EXPECT_EQ(run({"clux", "build", "main.cx", "--perf"}), 0);
  EXPECT_TRUE(g_perf_report_enabled);
}

/**
 * Scene: parse-level check of the six-option build table.
 * Expect: every flag survives parsing, -o carries its value, and the
 *         positional stays accessible.
 */
TEST_F(TestCmdBuild, BuildParsesAllSixOptions) {
  std::vector<char *> argv = make_argv({"clux", "build", "main.cx", "--perf",
                                        "--emit-ast", "--emit-c",
                                        "--release", "--locked",
                                        "-o", "outdir"});
  cmdline_options_t *options = cmdline_parse(
      parser, static_cast<int>(argv.size()), argv.data(), nullptr);
  ASSERT_NE(options, nullptr);
  EXPECT_TRUE(cmdline_options_get_flag(options, "perf"));
  EXPECT_TRUE(cmdline_options_get_flag(options, "emit-ast"));
  EXPECT_TRUE(cmdline_options_get_flag(options, "emit-c"));
  EXPECT_TRUE(cmdline_options_get_flag(options, "release"));
  EXPECT_TRUE(cmdline_options_get_flag(options, "locked"));
  EXPECT_STREQ(cmdline_options_get_string(options, "output"), "outdir");
  EXPECT_STREQ(cmd_first_positional(options), "main.cx");
  delete_cmdline_options(&options);
}

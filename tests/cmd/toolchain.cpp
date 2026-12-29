// Description: Unit tests for the cmd toolchain layer (src/cmd/toolchain.c):
//              MSVC-style name detection, compile-command assembly,
//              Windows CRT-quoting join, argv/destroy ownership, injected
//              candidate probing, CC env wiring, and subprocess spawning.
// Create: 2026-12-26
#include "cmd/toolchain.h"
#include "core/allocator.h"
#include "core/vec.h"

#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

// Counting malloc/free hooks: _live proves every test released all memory
// the toolchain layer allocated (err messages, cc_path copies, argv
// elements, joined lines).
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

// Builds a vec of borrowed string literals (spawn/probe never take
// ownership of argv elements, so literals are fine).
vec_t *make_argv_vec(allocator_t *allocator,
                     std::initializer_list<const char *> args) {
  vec_t *argv = create_vec(allocator);
  for (const char *arg : args) {
    vec_push(argv, const_cast<char *>(arg));
  }
  return argv;
}

// Builds a vec of allocator-owned copies (the shape
// toolchain_build_compile_cmd produces and toolchain_argv_free expects).
vec_t *make_owned_argv_vec(allocator_t *allocator,
                           std::initializer_list<const char *> args) {
  vec_t *argv = create_vec(allocator);
  for (const char *arg : args) {
    char *copy = (char *)allocator_alloc(allocator, std::strlen(arg) + 1);
    std::memcpy(copy, arg, std::strlen(arg) + 1);
    vec_push(argv, copy);
  }
  return argv;
}

// Sets an environment variable from a "NAME=value" string, with the MSVC
// _putenv semantics that an empty value removes the variable. Uses the
// native CRT call on Windows and the POSIX setenv/unsetenv pair elsewhere,
// so the CC-wiring tests build and run on both platforms.
void set_env_var(const char *name_value) {
  ASSERT_NE(name_value, nullptr);
#ifdef _WIN32
  ASSERT_EQ(_putenv(name_value), 0);
#else
  const char *eq = std::strchr(name_value, '=');
  ASSERT_NE(eq, nullptr) << "expected NAME=value, got: " << name_value;
  std::string name(name_value, eq - name_value);
  const char *value = eq + 1;
  if (value[0] == '\0') {
    ASSERT_EQ(unsetenv(name.c_str()), 0);
  } else {
    ASSERT_EQ(setenv(name.c_str(), value, 1), 0);
  }
#endif
}

} // namespace

class TestToolchain : public ::testing::Test {
protected:
  allocator_t *allocator = nullptr;

  void SetUp() override {
    live_blocks = 0;
    allocator = create_allocator(counting_alloc, counting_free);
  }

  void TearDown() override {
    delete_allocator(&allocator);
    EXPECT_EQ(live_blocks, 0u);
  }

  // Joins argv through the production join and returns the result as a
  // std::string, releasing the allocator-owned copy.
  std::string join(vec_t *argv) {
    char *line = toolchain_join_argv_windows(allocator, argv);
    EXPECT_NE(line, nullptr);
    std::string result(line != nullptr ? line : "");
    allocator_free(allocator, (void **)&line);
    return result;
  }

  // Fills a compile-command argv for the given cfg helper values.
  void build_cmd(const char *cc_path,
                 bool release,
                 const char *cflags_env,
                 std::initializer_list<const char *> src_files,
                 vec_t *argv) {
    toolchain_t tc = {};
    tc.cc_path = const_cast<char *>(cc_path);
    tc.is_windows = false;
    vec_t *srcs = make_argv_vec(allocator, src_files);
    build_compile_cfg_t cfg = {};
    cfg.mode = BUILD_MODE_BIN;
    cfg.release = release;
    cfg.out_dir = "out";
    cfg.stem = "app";
    cfg.src_files = srcs;
    cfg.cflags_env = cflags_env;
    toolchain_build_compile_cmd(allocator, &tc, &cfg, argv);
    delete_vec(&srcs);
  }

  // Byte-exact argv comparison against an expected literal list.
  void expect_argv(vec_t *argv,
                   std::initializer_list<const char *> expected) {
    ASSERT_EQ(vec_get_size(argv), expected.size());
    size_t i = 0;
    for (const char *want : expected) {
      EXPECT_STREQ((const char *)vec_get(argv, i), want) << "at index " << i;
      i++;
    }
  }

#ifdef _WIN32
  static constexpr const char *kExeSuffix = ".exe";
#else
  static constexpr const char *kExeSuffix = "";
#endif
};

// ---------------------------------------------------------------------------
// toolchain_is_msvc_name
// ---------------------------------------------------------------------------

/**
 * Scene: known MSVC driver basenames with paths and extensions.
 * Expect: exact basename cl/clang-cl matches case-insensitively after
 *         stripping the path (both separators) and the extension.
 */
TEST_F(TestToolchain, IsMsvcNameMatchesClBasenameVariants) {
  EXPECT_TRUE(toolchain_is_msvc_name("cl"));
  EXPECT_TRUE(toolchain_is_msvc_name("cl.exe"));
  EXPECT_TRUE(toolchain_is_msvc_name("CL.EXE"));
  EXPECT_TRUE(toolchain_is_msvc_name("Clang-CL"));
  EXPECT_TRUE(toolchain_is_msvc_name("clang-cl.exe"));
  EXPECT_TRUE(toolchain_is_msvc_name("C:/VS/bin/cl.exe"));
  EXPECT_TRUE(toolchain_is_msvc_name("C:\\VS\\bin\\clang-cl"));
}

/**
 * Scene: any "msvc" substring, regardless of basename or case.
 * Expect: substring detection fires anywhere in the string.
 */
TEST_F(TestToolchain, IsMsvcNameMatchesMsvcSubstringAnywhere) {
  EXPECT_TRUE(toolchain_is_msvc_name("msvc"));
  EXPECT_TRUE(toolchain_is_msvc_name("MSVC"));
  EXPECT_TRUE(toolchain_is_msvc_name("xmsvcx"));
  EXPECT_TRUE(toolchain_is_msvc_name("LLVM-MSVC/bin/clang.exe"));
  EXPECT_TRUE(toolchain_is_msvc_name("tool-msvc-wrapper"));
}

/**
 * Scene: non-MSVC names, including near-miss traps.
 * Expect: no basename match without the dash, no accidental substring.
 */
TEST_F(TestToolchain, IsMsvcNameRejectsNonMsvcNames) {
  EXPECT_FALSE(toolchain_is_msvc_name(nullptr));
  EXPECT_FALSE(toolchain_is_msvc_name(""));
  EXPECT_FALSE(toolchain_is_msvc_name("gcc"));
  EXPECT_FALSE(toolchain_is_msvc_name("cc"));
  EXPECT_FALSE(toolchain_is_msvc_name("clang"));
  EXPECT_FALSE(toolchain_is_msvc_name("clangcl"));
  EXPECT_FALSE(toolchain_is_msvc_name("clang-clc"));
  EXPECT_FALSE(toolchain_is_msvc_name("clear"));
  EXPECT_FALSE(toolchain_is_msvc_name("clean"));
  EXPECT_FALSE(toolchain_is_msvc_name("clux"));
  EXPECT_FALSE(toolchain_is_msvc_name("/usr/bin/gcc"));
}

// ---------------------------------------------------------------------------
// toolchain_build_compile_cmd
// ---------------------------------------------------------------------------

/**
 * Scene: debug profile, no CFLAGS, two sources.
 * Expect: exact argv order <cc> -g -O0 -Wall -Wextra -std=c11 -I<out>
 *         -o <out>/<stem><suffix> <srcs...>.
 */
TEST_F(TestToolchain, BuildCompileCmdAssemblesDebugProfileInOrder) {
  vec_t *argv = create_vec(allocator);
  build_cmd("cc", false, nullptr, {"a.c", "b.c"}, argv);
  expect_argv(argv,
              {"cc", "-g", "-O0", "-Wall", "-Wextra", "-std=c11", "-Iout",
               "-o", std::string("out/app").append(kExeSuffix).c_str(),
               "a.c", "b.c"});
  toolchain_argv_free(allocator, argv);
  delete_vec(&argv);
}

/**
 * Scene: release profile.
 * Expect: -O2 replaces -g -O0, warning flags still present, order fixed.
 */
TEST_F(TestToolchain, BuildCompileCmdAssemblesReleaseProfile) {
  vec_t *argv = create_vec(allocator);
  build_cmd("gcc", true, nullptr, {"one.c"}, argv);
  expect_argv(argv,
              {"gcc", "-O2", "-Wall", "-Wextra", "-std=c11", "-Iout", "-o",
               std::string("out/app").append(kExeSuffix).c_str(), "one.c"});
  toolchain_argv_free(allocator, argv);
  delete_vec(&argv);
}

/**
 * Scene: CFLAGS with runs of spaces and tabs, plus NULL and empty values.
 * Expect: whitespace runs split into single separators; NULL and ""
 *         contribute nothing; tokens land between profile and fatal args.
 */
TEST_F(TestToolchain, BuildCompileCmdSplitsCflagsOnWhitespaceRuns) {
  vec_t *argv = create_vec(allocator);
  build_cmd("cc", false, "  -DFOO\t\t-DBAR=2  ", {"a.c"}, argv);
  expect_argv(argv,
              {"cc", "-g", "-O0", "-Wall", "-Wextra", "-DFOO", "-DBAR=2",
               "-std=c11", "-Iout", "-o",
               std::string("out/app").append(kExeSuffix).c_str(), "a.c"});
  toolchain_argv_free(allocator, argv);
  delete_vec(&argv);

  // NULL and empty CFLAGS skip the slot entirely.
  argv = create_vec(allocator);
  build_cmd("cc", false, nullptr, {}, argv);
  expect_argv(argv,
              {"cc", "-g", "-O0", "-Wall", "-Wextra", "-std=c11", "-Iout",
               "-o", std::string("out/app").append(kExeSuffix).c_str()});
  toolchain_argv_free(allocator, argv);
  delete_vec(&argv);

  argv = create_vec(allocator);
  build_cmd("cc", false, "", {}, argv);
  expect_argv(argv,
              {"cc", "-g", "-O0", "-Wall", "-Wextra", "-std=c11", "-Iout",
               "-o", std::string("out/app").append(kExeSuffix).c_str()});
  toolchain_argv_free(allocator, argv);
  delete_vec(&argv);
}

/**
 * Scene: CFLAGS tries to override the fatal -std=c11 with -std=c99.
 * Expect: the CFLAGS token is appended at its position and the fatal
 *         -std=c11 still appears after it (last one wins).
 */
TEST_F(TestToolchain, BuildCompileCmdKeepsFatalArgsAfterCflags) {
  vec_t *argv = create_vec(allocator);
  build_cmd("cc", false, "-std=c99", {"a.c"}, argv);
  size_t n = vec_get_size(argv);
  size_t c99 = n, c11 = n;
  for (size_t i = 0; i < n; i++) {
    const char *arg = (const char *)vec_get(argv, i);
    if (std::strcmp(arg, "-std=c99") == 0) c99 = i;
    if (std::strcmp(arg, "-std=c11") == 0) c11 = i;
  }
  EXPECT_LT(c99, n) << "CFLAGS token -std=c99 missing";
  EXPECT_LT(c11, n) << "fatal -std=c11 missing";
  EXPECT_LT(c99, c11) << "fatal -std=c11 must come after the CFLAGS copy";
  toolchain_argv_free(allocator, argv);
  delete_vec(&argv);
}

/**
 * Scene: several source files.
 * Expect: input order is preserved at the tail of the command.
 */
TEST_F(TestToolchain, BuildCompileCmdPreservesSrcFileOrder) {
  vec_t *argv = create_vec(allocator);
  build_cmd("cc", false, nullptr, {"z.c", "a.c", "m.c", "runtime/cluxrt.c"},
            argv);
  size_t n = vec_get_size(argv);
  ASSERT_EQ(n, 13u);
  EXPECT_STREQ((const char *)vec_get(argv, n - 4), "z.c");
  EXPECT_STREQ((const char *)vec_get(argv, n - 3), "a.c");
  EXPECT_STREQ((const char *)vec_get(argv, n - 2), "m.c");
  EXPECT_STREQ((const char *)vec_get(argv, n - 1), "runtime/cluxrt.c");
  toolchain_argv_free(allocator, argv);
  delete_vec(&argv);
}

// ---------------------------------------------------------------------------
// toolchain_join_argv_windows (MSVC CRT quoting rules)
// ---------------------------------------------------------------------------

/**
 * Scene: plain args and empty arg.
 * Expect: no quoting unless needed; the empty arg becomes "".
 */
TEST_F(TestToolchain, JoinArgvPlainAndEmptyArgs) {
  vec_t *argv = make_argv_vec(allocator, {"cc", "-O2", "file.c"});
  EXPECT_EQ(join(argv), "cc -O2 file.c");
  delete_vec(&argv);

  argv = make_argv_vec(allocator, {""});
  EXPECT_EQ(join(argv), "\"\"");
  delete_vec(&argv);

  argv = make_argv_vec(allocator, {});
  EXPECT_EQ(join(argv), "");
  delete_vec(&argv);
}

/**
 * Scene: whitespace-containing args.
 * Expect: wrapped in quotes, inner content untouched.
 */
TEST_F(TestToolchain, JoinArgvQuotesWhitespaceArgs) {
  vec_t *argv = make_argv_vec(allocator, {"a b"});
  EXPECT_EQ(join(argv), "\"a b\"");
  delete_vec(&argv);

  argv = make_argv_vec(allocator, {"out dir/app.exe", "a\tb"});
  EXPECT_EQ(join(argv), "\"out dir/app.exe\" \"a\tb\"");
  delete_vec(&argv);
}

/**
 * Scene: bare and escaped quotes inside single args.
 * Expect: n backslashes before a quote become 2n+1 backslashes + quote,
 *         per the MSVC parsing rules.
 */
TEST_F(TestToolchain, JoinArgvEscapesQuotesPerMsvcRules) {
  // A bare quote: 0 backslashes -> 1 backslash + quote.
  vec_t *argv = make_argv_vec(allocator, {"\""});
  EXPECT_EQ(join(argv), "\"\\\"\"");
  delete_vec(&argv);

  // \" : 1 backslash -> 3 backslashes + quote.
  argv = make_argv_vec(allocator, {"\\\""});
  EXPECT_EQ(join(argv), "\"\\\\\\\"\"");
  delete_vec(&argv);

  // a" : plain char then quote -> a + 1 backslash + quote.
  argv = make_argv_vec(allocator, {"a\""});
  EXPECT_EQ(join(argv), "\"a\\\"\"");
  delete_vec(&argv);

  // a\" : 1 backslash before the quote -> a + 3 backslashes + quote.
  argv = make_argv_vec(allocator, {"a\\\""});
  EXPECT_EQ(join(argv), "\"a\\\\\\\"\"");
  delete_vec(&argv);

  // \\" : 2 backslashes before the quote -> 5 backslashes + quote.
  argv = make_argv_vec(allocator, {"\\\\\""});
  EXPECT_EQ(join(argv), "\"\\\\\\\\\\\"\"");
  delete_vec(&argv);
}

/**
 * Scene: backslashes not adjacent to a quote.
 * Expect: passed through unchanged (a\ has no whitespace so it is not
 *         even quoted; inside a quoted arg lone backslashes stay lone).
 */
TEST_F(TestToolchain, JoinArgvKeepsLoneBackslashes) {
  vec_t *argv = make_argv_vec(allocator, {"a\\"});
  EXPECT_EQ(join(argv), "a\\");
  delete_vec(&argv);

  argv = make_argv_vec(allocator, {"a\\ b"});
  EXPECT_EQ(join(argv), "\"a\\ b\"");
  delete_vec(&argv);

  argv = make_argv_vec(allocator, {"a\\\" b"});
  EXPECT_EQ(join(argv), "\"a\\\\\\\" b\"");
  delete_vec(&argv);
}

/**
 * Scene: trailing backslashes at the very end of a quoted arg.
 * Expect: doubled before the closing quote — except when the run is
 *         directly adjacent to a quote already handled by the forward
 *         scan (then not doubled again).
 */
TEST_F(TestToolchain, JoinArgvDoublesTrailingBackslashes) {
  // "a b\" ends with a backslash run not adjacent to a quote: doubled.
  vec_t *argv = make_argv_vec(allocator, {"a b\\\\"});
  EXPECT_EQ(join(argv), "\"a b\\\\\\\\\"");
  delete_vec(&argv);

  // Arg ends with a quote: the adjacent backslash run was already
  // handled; no extra doubling.
  argv = make_argv_vec(allocator, {"a \"b\""});
  EXPECT_EQ(join(argv), "\"a \\\"b\\\"\"");
  delete_vec(&argv);
}

/**
 * Scene: mixed realistic command line.
 * Expect: quoting decisions are per-arg; separators are single spaces.
 */
TEST_F(TestToolchain, JoinArgvMixedCommandLine) {
  vec_t *argv = make_argv_vec(allocator,
                              {"clang-cl", "/Foout dir\\a.obj", "-DNAME=\"x\"",
                               "src file.c"});
  // The single backslash before 'a' is neither adjacent to a quote nor
  // trailing, so it passes through undoubled.
  EXPECT_EQ(join(argv),
            "clang-cl \"/Foout dir\\a.obj\" \"-DNAME=\\\"x\\\"\" "
            "\"src file.c\"");
  delete_vec(&argv);
}

// ---------------------------------------------------------------------------
// toolchain_argv_free / toolchain_destroy
// ---------------------------------------------------------------------------

/**
 * Scene: a vec of allocator-owned argv elements.
 * Expect: every element is freed and the vec is empty but still usable
 *         with delete_vec afterwards.
 */
TEST_F(TestToolchain, ArgvFreeEmptiesVecAndKeepsItDeletable) {
  vec_t *argv = make_owned_argv_vec(allocator, {"a", "b", "c"});
  ASSERT_EQ(vec_get_size(argv), 3u);
  toolchain_argv_free(allocator, argv);
  EXPECT_EQ(vec_get_size(argv), 0u);
  toolchain_argv_free(allocator, argv); // idempotent on an empty vec
  EXPECT_EQ(vec_get_size(argv), 0u);
  delete_vec(&argv);
  EXPECT_EQ(argv, nullptr);
}

/**
 * Scene: destroy after a successful probe-shaped fill, and destroy with
 *        NULL tc.
 * Expect: cc_path block released and pointer nulled; NULL tolerated.
 */
TEST_F(TestToolchain, DestroyFreesCcPathAndToleratesNull) {
  toolchain_t tc = {};
  tc.cc_path = (char *)allocator_alloc(allocator, 4);
  std::memcpy(tc.cc_path, "cc", 3);
  toolchain_destroy(allocator, &tc);
  EXPECT_EQ(tc.cc_path, nullptr);
  toolchain_destroy(allocator, nullptr); // must not crash
}

// ---------------------------------------------------------------------------
// toolchain_probe_candidates
// ---------------------------------------------------------------------------

// A candidate whose --version surely exits 0: cmake ships with every
// configured build environment. A surely-missing name stands in for a
// broken toolchain.
const char *const kGood = "cmake";
const char *const kMissing = "no-such-compiler-xyz";

/**
 * Scene: cc_env set to a working program; a candidate list also present.
 * Expect: cc_env wins, candidates are never tried (they are ignored).
 */
TEST_F(TestToolchain, ProbeCandidatesCcEnvIsExclusiveOnSuccess) {
  toolchain_t tc;
  char *err = (char *)0x1; // guard: must be overwritten with NULL
  const char *const candidates[] = {kMissing};
  ASSERT_TRUE(toolchain_probe_candidates(
      allocator, kGood, candidates, 1, &tc, &err));
  EXPECT_EQ(err, nullptr);
  EXPECT_STREQ(tc.cc_path, kGood);
#ifdef _WIN32
  EXPECT_TRUE(tc.is_windows);
#endif
  toolchain_destroy(allocator, &tc);
}

/**
 * Scene: cc_env set to a missing program; a working candidate exists.
 * Expect: failure WITHOUT fallback, error names the CC value only.
 */
TEST_F(TestToolchain, ProbeCandidatesCcEnvFailureDoesNotFallBack) {
  toolchain_t tc;
  char *err = nullptr;
  const char *const candidates[] = {kGood};
  EXPECT_FALSE(toolchain_probe_candidates(
      allocator, kMissing, candidates, 1, &tc, &err));
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(
      err,
      "no C compiler found: tried no-such-compiler-xyz "
      "(set CC to another compiler)");
  allocator_free(allocator, (void **)&err);
  EXPECT_EQ(tc.cc_path, nullptr);
}

/**
 * Scene: empty cc_env behaves like unset; candidates drive the search.
 * Expect: first working candidate wins.
 */
TEST_F(TestToolchain, ProbeCandidatesEmptyCcEnvFallsToCandidates) {
  toolchain_t tc;
  char *err = nullptr;
  const char *const candidates[] = {kMissing, kGood};
  ASSERT_TRUE(toolchain_probe_candidates(
      allocator, "", candidates, 2, &tc, &err));
  EXPECT_EQ(err, nullptr);
  EXPECT_STREQ(tc.cc_path, kGood);
  toolchain_destroy(allocator, &tc);

  // NULL cc_env: same candidate-driven path.
  err = nullptr;
  ASSERT_TRUE(
      toolchain_probe_candidates(allocator, nullptr, candidates, 2, &tc, &err));
  EXPECT_EQ(err, nullptr);
  EXPECT_STREQ(tc.cc_path, kGood);
  toolchain_destroy(allocator, &tc);
}

/**
 * Scene: MSVC-style names, via cc_env and via the candidate list.
 * Expect: rejected up front; an MSVC candidate aborts the loop even
 *         though a later candidate would work.
 */
TEST_F(TestToolchain, ProbeCandidatesRejectsMsvcNames) {
  toolchain_t tc;
  char *err = nullptr;
  // cc_env is MSVC-style: rejected without probing anything.
  const char *const candidates[] = {kGood};
  EXPECT_FALSE(toolchain_probe_candidates(
      allocator, "clang-cl", candidates, 1, &tc, &err));
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err, "MSVC-style compilers are not supported yet");
  allocator_free(allocator, (void **)&err);
  EXPECT_EQ(tc.cc_path, nullptr);

  // An MSVC candidate aborts the loop: the trailing good candidate is
  // never reached.
  err = nullptr;
  const char *const candidates2[] = {"cl.exe", kGood};
  EXPECT_FALSE(toolchain_probe_candidates(
      allocator, nullptr, candidates2, 2, &tc, &err));
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err, "MSVC-style compilers are not supported yet");
  allocator_free(allocator, (void **)&err);
  EXPECT_EQ(tc.cc_path, nullptr);
}

/**
 * Scene: every candidate fails to run.
 * Expect: error lists all tried candidates plus the CC override hint.
 */
TEST_F(TestToolchain, ProbeCandidatesAllFailListsTriedCandidates) {
  toolchain_t tc;
  char *err = nullptr;
  const char *const candidates[] = {"no-such-a", "no-such-b", "no-such-c"};
  EXPECT_FALSE(toolchain_probe_candidates(
      allocator, nullptr, candidates, 3, &tc, &err));
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err,
               "no C compiler found: tried no-such-a, no-such-b, no-such-c "
               "(set CC to override)");
  allocator_free(allocator, (void **)&err);
  EXPECT_EQ(tc.cc_path, nullptr);
}

// ---------------------------------------------------------------------------
// toolchain_spawn
// ---------------------------------------------------------------------------

#ifdef _WIN32

/**
 * Scene: spawn cmd /c exit 0 with a NULL toolchain (probe reuse path).
 * Expect: true with no error message.
 */
TEST_F(TestToolchain, SpawnSucceedsOnZeroExitCode) {
  vec_t *argv = make_argv_vec(allocator, {"cmd", "/c", "exit 0"});
  char *err = (char *)0x1;
  EXPECT_TRUE(toolchain_spawn(allocator, nullptr, argv, false, "stage", &err));
  EXPECT_EQ(err, nullptr);
  delete_vec(&argv);
}

/**
 * Scene: child exits non-zero.
 * Expect: false, error contains the stage description and the code.
 */
TEST_F(TestToolchain, SpawnReportsNonZeroExitCode) {
  vec_t *argv = make_argv_vec(allocator, {"cmd", "/c", "exit 5"});
  char *err = nullptr;
  EXPECT_FALSE(
      toolchain_spawn(allocator, nullptr, argv, false, "compile", &err));
  ASSERT_NE(err, nullptr);
  EXPECT_NE(std::strstr(err, "compile failed with exit code 5"), nullptr);
  allocator_free(allocator, (void **)&err);
  delete_vec(&argv);
}

/**
 * Scene: argv[0] names a binary that does not exist.
 * Expect: false with a "failed to start" message, distinct from a
 *         non-zero exit.
 */
TEST_F(TestToolchain, SpawnReportsStartFailure) {
  vec_t *argv = make_argv_vec(allocator, {"definitely-missing-bin-xyz"});
  char *err = nullptr;
  EXPECT_FALSE(toolchain_spawn(
      allocator, nullptr, argv, false, "probe", &err));
  ASSERT_NE(err, nullptr);
  EXPECT_NE(std::strstr(err, "failed to start"), nullptr);
  allocator_free(allocator, (void **)&err);
  delete_vec(&argv);
}

/**
 * Scene: silence_stdout=true redirects the child's stdout to NUL.
 * Expect: the spawn still succeeds (stdout content itself is not
 *         observable in-process; success of the silenced path is).
 */
TEST_F(TestToolchain, SpawnSilencesStdoutOnSuccess) {
  vec_t *argv = make_argv_vec(allocator, {"cmd", "/c", "exit 0"});
  char *err = nullptr;
  EXPECT_TRUE(toolchain_spawn(allocator, nullptr, argv, true, "probe", &err));
  EXPECT_EQ(err, nullptr);
  delete_vec(&argv);
}

#endif // _WIN32

// ---------------------------------------------------------------------------
// toolchain_probe (real CC env wiring)
// ---------------------------------------------------------------------------

/**
 * Scene: CC=cmake set through the CRT environment.
 * Expect: probe returns true with cc_path "cmake" — proves the
 *         CC-exclusive wiring through the built-in defaults.
 */
TEST_F(TestToolchain, ProbeHonoursCcEnv) {
  const char *saved = std::getenv("CC");
  std::string restore = saved != nullptr ? saved : "";
  set_env_var("CC=cmake");

  toolchain_t tc;
  char *err = nullptr;
  bool ok = toolchain_probe(allocator, &tc, &err);
  if (ok) {
    EXPECT_EQ(err, nullptr);
    EXPECT_STREQ(tc.cc_path, "cmake");
    toolchain_destroy(allocator, &tc);
  } else {
    // cmake --version must exit 0 here, so a failure is a contract break.
    FAIL() << "CC=cmake probe failed: " << (err != nullptr ? err : "");
  }

  // Restore: re-set the original or remove the variable entirely.
  if (!restore.empty()) {
    std::string back = "CC=" + restore;
    set_env_var(back.c_str());
  } else {
    set_env_var("CC=");
  }
}

/**
 * Scene: CC unset — the built-in defaults {clang, gcc, cc} are probed.
 * Expect: PATH-dependent result; either a success (some default exists)
 *         or the "no C compiler found" error listing the defaults.
 */
TEST_F(TestToolchain, ProbeFallsBackToDefaultsWithoutCc) {
  const char *saved = std::getenv("CC");
  std::string restore = saved != nullptr ? saved : "";
  set_env_var("CC="); // unset

  toolchain_t tc;
  char *err = nullptr;
  bool ok = toolchain_probe(allocator, &tc, &err);
  if (ok) {
    EXPECT_EQ(err, nullptr);
    ASSERT_NE(tc.cc_path, nullptr);
    // The winner must be one of the built-in defaults (PATH-dependent).
    EXPECT_TRUE(std::strcmp(tc.cc_path, "clang") == 0 ||
                std::strcmp(tc.cc_path, "gcc") == 0 ||
                std::strcmp(tc.cc_path, "cc") == 0)
        << "unexpected cc_path: " << tc.cc_path;
    toolchain_destroy(allocator, &tc);
  } else {
    EXPECT_NE(err, nullptr);
    EXPECT_NE(std::strstr(err, "no C compiler found: tried clang, gcc, cc"),
              nullptr);
    allocator_free(allocator, (void **)&err);
  }

  if (!restore.empty()) {
    std::string back = "CC=" + restore;
    set_env_var(back.c_str());
  } else {
    set_env_var("CC=");
  }
}

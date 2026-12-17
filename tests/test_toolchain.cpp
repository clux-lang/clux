#include <gtest/gtest.h>
#include "cmd/toolchain.h"
#include "core/allocator.h"
#include "core/vec.h"
#include <string.h>
#include <string>

/* ---- 工具链层白盒单测（US202612170003 T1.5，delta-design §2.7） ----
   全部纯函数/注入式探测断言，零真实编译器调用：嗅探探针注入伪候选
   走"启动失败=不可执行"路径（无子进程成功启动）；spawn 真实执行
   协议（启动成功/退出码透传）由批 T3 build 冒烟门禁终验。
   验收：MSVC 两级判别、CC 独占不回退、argv 顺序（致命项后置）、
   档位项永不 -Werror、Windows CRT 转义 join、诊断文案精确断言。 */

namespace {

static void *tc_test_alloc(size_t size) { return malloc(size); }
static void tc_test_free(void *ptr) { free(ptr); }

class ToolchainTest : public ::testing::Test {
protected:
  allocator_t *allocator_ = nullptr;

  void SetUp() override {
    allocator_ = create_allocator(tc_test_alloc, tc_test_free);
    ASSERT_NE(allocator_, nullptr);
  }
  void TearDown() override { delete_allocator(&allocator_); }

  /* 逐项断言 argv 内容与顺序（元素顺序=构造顺序=设计 §2.4 固定序）。 */
  void ExpectArgv(vec_t *argv, const char *const *expected, size_t count) {
    ASSERT_EQ(vec_get_size(argv), count);
    for (size_t i = 0; i < count; i++) {
      EXPECT_STREQ((const char *)vec_get(argv, i), expected[i])
          << "argv[" << i << "]";
    }
  }
};

size_t tc_index_of(vec_t *argv, const char *s) {
  size_t n = vec_get_size(argv);
  for (size_t i = 0; i < n; i++) {
    if (strcmp((const char *)vec_get(argv, i), s) == 0) return i;
  }
  return (size_t)-1;
}

bool tc_contains(vec_t *argv, const char *s) {
  return tc_index_of(argv, s) != (size_t)-1;
}

} /* namespace */

/* ---- MSVC 两级判别（规则 8）：基名短路 + msvc 三元组子串 ---- */

TEST_F(ToolchainTest, MsvcNameBasenames) {
  EXPECT_TRUE(toolchain_is_msvc_name("cl"));
  EXPECT_TRUE(toolchain_is_msvc_name("cl.exe"));
  EXPECT_TRUE(toolchain_is_msvc_name("CL.EXE"));
  EXPECT_TRUE(toolchain_is_msvc_name("C:\\tools\\cl.exe"));
  EXPECT_TRUE(toolchain_is_msvc_name("/usr/bin/clang-cl"));
  EXPECT_TRUE(toolchain_is_msvc_name("clang-cl.exe"));
}

TEST_F(ToolchainTest, MsvcNameTripletSubstring) {
  EXPECT_TRUE(toolchain_is_msvc_name("x86_64-pc-windows-msvc"));
  EXPECT_TRUE(toolchain_is_msvc_name("CC=msvc-pc-windows"));
}

TEST_F(ToolchainTest, NonMsvcNamesRejected) {
  EXPECT_FALSE(toolchain_is_msvc_name("clang"));
  EXPECT_FALSE(toolchain_is_msvc_name("clang.exe"));
  EXPECT_FALSE(toolchain_is_msvc_name("gcc"));
  EXPECT_FALSE(toolchain_is_msvc_name("cc"));
  EXPECT_FALSE(toolchain_is_msvc_name("/usr/bin/gcc"));
  EXPECT_FALSE(toolchain_is_msvc_name("client")); /* 前缀 cl 但非全等 */
  EXPECT_FALSE(toolchain_is_msvc_name(nullptr));
}

/* ---- 注入式嗅探（规则 1）：CC 独占不回退 + 候选序全失败诊断 ---- */

TEST_F(ToolchainTest, ProbeAllCandidatesFail) {
  const char *const candidates[] = {"no-such-cc-alpha", "no-such-cc-beta"};
  toolchain_t tc;
  char *err = nullptr;
  EXPECT_FALSE(toolchain_probe_candidates(
      allocator_, nullptr, candidates, 2, &tc, &err));
  EXPECT_NE(err, nullptr);
  EXPECT_STREQ(err,
               "no C compiler found: tried no-such-cc-alpha, no-such-cc-beta "
               "(set CC to override)");
  EXPECT_EQ(tc.cc_path, nullptr);
  allocator_free(allocator_, (void **)&err);
}

TEST_F(ToolchainTest, ProbeExplicitCcFailureDoesNotFallback) {
  /* CC 显式设置但不可用：独占语义——直接报错，不回退 PATH 候选
     （候选即使可用也不被尝试；err 文案为 CC 专属形态）。 */
  const char *const candidates[] = {"no-such-cc-alpha"};
  toolchain_t tc;
  char *err = nullptr;
  EXPECT_FALSE(toolchain_probe_candidates(
      allocator_, "no-such-cc-explicit", candidates, 1, &tc, &err));
  EXPECT_NE(err, nullptr);
  EXPECT_STREQ(err,
               "no C compiler found: tried no-such-cc-explicit "
               "(set CC to another compiler)");
  EXPECT_EQ(tc.cc_path, nullptr);
  allocator_free(allocator_, (void **)&err);
}

TEST_F(ToolchainTest, ProbeExplicitCcMsvcRejected) {
  const char *const candidates[] = {"clang"};
  toolchain_t tc;
  char *err = nullptr;
  EXPECT_FALSE(
      toolchain_probe_candidates(allocator_, "cl", candidates, 1, &tc, &err));
  EXPECT_NE(err, nullptr);
  EXPECT_STREQ(err, "MSVC-style compilers are not supported yet");
  allocator_free(allocator_, (void **)&err);

  err = nullptr;
  EXPECT_FALSE(toolchain_probe_candidates(
      allocator_, "x86_64-pc-windows-msvc", candidates, 1, &tc, &err));
  EXPECT_NE(err, nullptr);
  EXPECT_STREQ(err, "MSVC-style compilers are not supported yet");
  allocator_free(allocator_, (void **)&err);
}

TEST_F(ToolchainTest, ProbeMsvcCandidateRejected) {
  /* PATH 候选基名固定不触发 MSVC，但注入候选命中即拒绝（两级判别
     的第一级短路在探测之前）。 */
  const char *const candidates[] = {"clang-cl"};
  toolchain_t tc;
  char *err = nullptr;
  EXPECT_FALSE(toolchain_probe_candidates(
      allocator_, nullptr, candidates, 1, &tc, &err));
  EXPECT_NE(err, nullptr);
  EXPECT_STREQ(err, "MSVC-style compilers are not supported yet");
  allocator_free(allocator_, (void **)&err);
}

/* ---- 命令组装（规则 2/3/4）：argv 顺序固定，致命项后置 ---- */

TEST_F(ToolchainTest, CompileCmdDebugProfile) {
  toolchain_t tc;
  tc.cc_path = (char *)"clang";
  tc.is_windows = false;

  vec_t *sources = create_vec(allocator_);
  vec_push(sources, (void *)"out/src/main.c");
  vec_push(sources, (void *)"out/runtime/cluxrt.c");
  build_compile_cfg_t cfg;
  cfg.mode = BUILD_MODE_BIN;
  cfg.release = false; /* debug 档位 */
  cfg.out_dir = "out";
  cfg.stem = "app";
  cfg.src_files = sources;
  cfg.cflags_env = nullptr;

  vec_t *argv = create_vec(allocator_);
  toolchain_build_compile_cmd(allocator_, &tc, &cfg, argv);

#ifdef _WIN32
  const char *const expected[] = {"clang",
                                  "-g",
                                  "-O0",
                                  "-Wall",
                                  "-Wextra",
                                  "-std=c11",
                                  "-Iout",
                                  "-o",
                                  "out/app.exe",
                                  "out/src/main.c",
                                  "out/runtime/cluxrt.c"};
#else
  const char *const expected[] = {"clang",
                                  "-g",
                                  "-O0",
                                  "-Wall",
                                  "-Wextra",
                                  "-std=c11",
                                  "-Iout",
                                  "-o",
                                  "out/app",
                                  "out/src/main.c",
                                  "out/runtime/cluxrt.c"};
#endif
  ExpectArgv(argv, expected, sizeof(expected) / sizeof(expected[0]));
  EXPECT_FALSE(tc_contains(argv, "-Werror"));
  toolchain_argv_free(allocator_, argv);
  EXPECT_EQ(vec_get_size(argv), 0); /* argv_free 清空全部元素 */
  delete_vec(&argv);
  delete_vec(&sources);
}

TEST_F(ToolchainTest, CompileCmdReleaseProfile) {
  toolchain_t tc;
  tc.cc_path = (char *)"gcc";
  tc.is_windows = false;

  vec_t *sources = create_vec(allocator_);
  vec_push(sources, (void *)"out/runtime/cluxrt.c");
  build_compile_cfg_t cfg;
  cfg.mode = BUILD_MODE_BIN;
  cfg.release = true; /* release 档位 */
  cfg.out_dir = "out";
  cfg.stem = "app";
  cfg.src_files = sources;
  cfg.cflags_env = nullptr;

  vec_t *argv = create_vec(allocator_);
  toolchain_build_compile_cmd(allocator_, &tc, &cfg, argv);
  EXPECT_TRUE(tc_contains(argv, "-O2"));
  EXPECT_FALSE(tc_contains(argv, "-g"));
  EXPECT_FALSE(tc_contains(argv, "-O0"));
  EXPECT_TRUE(tc_contains(argv, "-Wall"));
  EXPECT_TRUE(tc_contains(argv, "-Wextra"));
  EXPECT_FALSE(tc_contains(argv, "-Werror"));
  toolchain_argv_free(allocator_, argv);
  delete_vec(&argv);
  delete_vec(&sources);
}

TEST_F(ToolchainTest, CompileCmdCflagsSplitAndFatalTail) {
  /* 规则 2 验收条件：CFLAGS="-std=c99" 时 -std=c11 仍生效——
     CFLAGS 拆分项在档位项之后、致命项 -std=c11 之前（后项覆盖）。 */
  toolchain_t tc;
  tc.cc_path = (char *)"cc";
  tc.is_windows = false;

  vec_t *sources = create_vec(allocator_);
  vec_push(sources, (void *)"out/src/main.c");
  build_compile_cfg_t cfg;
  cfg.mode = BUILD_MODE_BIN;
  cfg.release = true;
  cfg.out_dir = "out";
  cfg.stem = "app";
  cfg.src_files = sources;
  cfg.cflags_env = "-std=c99   -DNDEBUG"; /* 连续空白=一个分隔符 */

  vec_t *argv = create_vec(allocator_);
  toolchain_build_compile_cmd(allocator_, &tc, &cfg, argv);
  ASSERT_TRUE(tc_contains(argv, "-std=c99"));
  ASSERT_TRUE(tc_contains(argv, "-DNDEBUG"));
  ASSERT_TRUE(tc_contains(argv, "-std=c11"));
  EXPECT_LT(tc_index_of(argv, "-std=c99"), tc_index_of(argv, "-std=c11"));
  EXPECT_LT(tc_index_of(argv, "-std=c11"), tc_index_of(argv, "-o"));
  /* -o 目标在致命项之后、输入集合之前。 */
  size_t o_pos = tc_index_of(argv, "out/src/main.c");
  EXPECT_LT(tc_index_of(argv, "-o"), o_pos);
  EXPECT_LT(tc_index_of(argv, "-std=c11"), tc_index_of(argv, "-Iout"));
  EXPECT_LT(tc_index_of(argv, "-std=c11"), o_pos);
  toolchain_argv_free(allocator_, argv);
  delete_vec(&argv);
  delete_vec(&sources);
}

/* ---- Windows CRT 转义 join（MSVC 命令行解析规则单点） ---- */

TEST_F(ToolchainTest, JoinArgvPlainArguments) {
  vec_t *argv = create_vec(allocator_);
  vec_push(argv, (void *)"cc");
  vec_push(argv, (void *)"-std=c11");
  char *line = toolchain_join_argv_windows(allocator_, argv);
  ASSERT_NE(line, nullptr);
  EXPECT_STREQ(line, "cc -std=c11"); /* 无特殊字符：原样不包引号 */
  allocator_free(allocator_, (void **)&line);
  delete_vec(&argv);
}

TEST_F(ToolchainTest, JoinArgvSpacesQuoted) {
  vec_t *argv = create_vec(allocator_);
  vec_push(argv, (void *)"cc");
  vec_push(argv, (void *)"out dir/app.c"); /* 含空格：整体包引号 */
  char *line = toolchain_join_argv_windows(allocator_, argv);
  ASSERT_NE(line, nullptr);
  EXPECT_STREQ(line, "cc \"out dir/app.c\"");
  allocator_free(allocator_, (void **)&line);
  delete_vec(&argv);
}

TEST_F(ToolchainTest, JoinArgvEmbeddedQuoteEscaped) {
  vec_t *argv = create_vec(allocator_);
  vec_push(argv, (void *)"he\"llo");
  char *line = toolchain_join_argv_windows(allocator_, argv);
  ASSERT_NE(line, nullptr);
  EXPECT_STREQ(line, "\"he\\\"llo\"");
  allocator_free(allocator_, (void **)&line);
  delete_vec(&argv);
}

TEST_F(ToolchainTest, JoinArgvTrailingBackslashDoubled) {
  /* 含空白触发引号包裹且以反斜杠结尾：尾反斜杠在闭合引号前加倍
     （MSVC 规则）。纯尾反斜杠（无空白/引号）不包引号原样直传。 */
  vec_t *argv = create_vec(allocator_);
  vec_push(argv, (void *)"a b\\"); /* a b\ ：空白包裹 + 尾反斜杠 */
  char *line = toolchain_join_argv_windows(allocator_, argv);
  ASSERT_NE(line, nullptr);
  EXPECT_STREQ(line, "\"a b\\\\\"");
  allocator_free(allocator_, (void **)&line);

  while (vec_get_size(argv) > 0)
    (void)vec_pop(argv);
  vec_push(argv, (void *)"dir\\"); /* 无特殊字符：原样直传不加倍 */
  line = toolchain_join_argv_windows(allocator_, argv);
  ASSERT_NE(line, nullptr);
  EXPECT_STREQ(line, "dir\\");
  allocator_free(allocator_, (void **)&line);
  delete_vec(&argv);
}

TEST_F(ToolchainTest, JoinArgvEmptyArgument) {
  vec_t *argv = create_vec(allocator_);
  vec_push(argv, (void *)"");
  char *line = toolchain_join_argv_windows(allocator_, argv);
  ASSERT_NE(line, nullptr);
  EXPECT_STREQ(line, "\"\"");
  allocator_free(allocator_, (void **)&line);
  delete_vec(&argv);
}

TEST_F(ToolchainTest, JoinArgvBackslashRunBeforeQuote) {
  /* 2n 个反斜杠后跟引号：加倍 + 转义引号（MSVC 规则）。 */
  vec_t *argv = create_vec(allocator_);
  vec_push(argv, (void *)"a\\\\\"b");
  char *line = toolchain_join_argv_windows(allocator_, argv);
  ASSERT_NE(line, nullptr);
  EXPECT_STREQ(line, "\"a\\\\\\\\\\\"b\"");
  allocator_free(allocator_, (void **)&line);
  delete_vec(&argv);
}

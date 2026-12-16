#include <gtest/gtest.h>
#include "core/allocator.h"
#include "core/program.h"
#include "engine/context.h"
#include "engine/diag.h"
#include "module/orchestrate.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

/* ---- 多模块编排器骨架（US202612160001 T1.5，delta-design §2.3/§2.4） ----
   项目根=执行目录：测试 chdir 进 CLUX_TEST_TMP_DIR 独立子目录后用相对
   entry 编排（同 test_module_graph.cpp 协议），TearDown 还原工作目录。
   验收：单文件特例等价直通链路；双模块拓扑序 = program 列表序；
   任一模块失败整体快速失败不级联。 */

namespace {

void orch_chdir(const char *path) {
#ifdef _WIN32
  _chdir(path);
#else
  chdir(path);
#endif
}

void orch_mkdir(const char *path) {
#ifdef _WIN32
  _mkdir(path);
#else
  mkdir(path, 0755);
#endif
}

void orch_getcwd(char *buf, size_t cap) {
#ifdef _WIN32
  _getcwd(buf, (int)cap);
#else
  getcwd(buf, cap);
#endif
}

} /* namespace */

class ModuleOrchestrateTest : public ::testing::Test {
protected:
  allocator_t *a = nullptr;
  clux_context_t *ctx = nullptr;
  char saved_cwd[1024];

  void SetUp() override {
    a = create_allocator(malloc, free);
    ctx = create_clux_context(a);
    orch_getcwd(saved_cwd, sizeof(saved_cwd));
  }
  void TearDown() override {
    orch_chdir(saved_cwd);
    delete_clux_context(&ctx);
    delete_allocator(&a);
  }

  /* 建用例独占目录并切入（CLUX_TEST_TMP_DIR 下）。 */
  void enter_case_dir(const char *name) {
    char dir[1024];
    snprintf(dir, sizeof(dir), "%s/%s", CLUX_TEST_TMP_DIR, name);
    orch_mkdir(dir);
    orch_chdir(dir);
  }

  bool write_file(const char *name, const char *text) {
    FILE *file = fopen(name, "wb");
    if (!file) {
      return false;
    }
    fputs(text, file);
    fclose(file);
    return true;
  }

  /* 按下标取诊断消息文本（诊断链：diag -> error -> message）。 */
  const char *diag_message(size_t idx) {
    const clux_diag_t *d = clux_context_get_diag(ctx, idx);
    if (!d) {
      return nullptr;
    }
    return error_get_message((clux_error_t *)clux_diag_get_error(d));
  }

  /* 释放 program 列表（program 归调用方）。 */
  void delete_programs(vec_t **programs) {
    if (!programs || !*programs) {
      return;
    }
    for (size_t i = 0; i < vec_get_size(*programs); i++) {
      program_t *program = (program_t *)vec_get(*programs, i);
      delete_program(&program);
    }
    delete_vec(programs);
  }
};

/* 验收①单文件特例：单节点单 program，stem 命名，与直通链路等价。 */
TEST_F(ModuleOrchestrateTest, SingleFileEntry) {
  enter_case_dir("orch_single");
  ASSERT_TRUE(
      write_file("main.cx", "var x: i32 = 1;\nfunc f(): i32 { return 2; }\n"));
  vec_t *programs = nullptr;
  ASSERT_EQ(module_orchestrate(a, ctx, "main.cx", &programs), 0);
  ASSERT_NE(programs, nullptr);
  ASSERT_EQ(vec_get_size(programs), 1u);
  program_t *program = (program_t *)vec_get(programs, 0);
  ASSERT_NE(program, nullptr);
  EXPECT_STREQ(program_get_module_name(program), "main");
  EXPECT_NE(program_get_decls(program), nullptr);
  delete_programs(&programs);
}

/* 验收②双模块：拓扑序编译顺序，program 列表序 = 拓扑序（lib 先 main 后）。 */
TEST_F(ModuleOrchestrateTest, TwoModulesTopoOrder) {
  enter_case_dir("orch_two");
  ASSERT_TRUE(write_file(
      "main.cx", "import helper from \"./helper.cx\";\nvar x: i32 = 1;\n"));
  ASSERT_TRUE(write_file("helper.cx", "func g(): i32 { return 7; }\n"));
  vec_t *programs = nullptr;
  ASSERT_EQ(module_orchestrate(a, ctx, "main.cx", &programs), 0);
  ASSERT_NE(programs, nullptr);
  ASSERT_EQ(vec_get_size(programs), 2u);
  /* 叶子先行：helper 先产出，入口 main 殿后。 */
  program_t *first = (program_t *)vec_get(programs, 0);
  program_t *second = (program_t *)vec_get(programs, 1);
  EXPECT_STREQ(program_get_module_name(first), "helper");
  EXPECT_STREQ(program_get_module_name(second), "main");
  /* 预创建模块以 stem 注册进 context（装配段）。 */
  EXPECT_NE(clux_context_get_module(ctx, "helper"), nullptr);
  EXPECT_NE(clux_context_get_module(ctx, "main"), nullptr);
  delete_programs(&programs);
}

/* 验收③快速失败：前序模块语义错误 → 整体失败，后续模块不编译不级联。
   c 先编译成功，b 语义错误中止，main 不再进入 pipeline。 */
TEST_F(ModuleOrchestrateTest, FailFastNoCascade) {
  enter_case_dir("orch_fail");
  ASSERT_TRUE(
      write_file("main.cx", "import b from \"./b.cx\";\nvar m: i32 = 1;\n"));
  ASSERT_TRUE(write_file("b.cx",
                         "import c from \"./c.cx\";\n"
                         "func bad(): i32 { return \"not an i32\"; }\n"));
  ASSERT_TRUE(write_file("c.cx", "var v: i32 = 3;\n"));
  vec_t *programs = (vec_t *)0xdeadbeef;
  EXPECT_NE(module_orchestrate(a, ctx, "main.cx", &programs), 0);
  EXPECT_EQ(programs, (vec_t *)0xdeadbeef); /* 失败不写 out 参 */
  EXPECT_TRUE(clux_context_diag_has_error(ctx));
  EXPECT_GE(clux_context_diag_count(ctx), 1u);
  /* 不级联：main 未编译——诊断全部来自 b（类型错误），无 main 域错误。 */
  for (size_t i = 0; i < clux_context_diag_count(ctx); i++) {
    const char *msg = diag_message(i);
    ASSERT_NE(msg, nullptr);
    EXPECT_EQ(strstr(msg, "main"), nullptr);
  }
  /* c 编译成功：已注册无残留失败面（module 在 context 上存活）。 */
  EXPECT_NE(clux_context_get_module(ctx, "c"), nullptr);
}

/* 同 stem 撞名拒绝（T1.1 裁决①：context 层 name key，编排器诊断 duplicate）。 */
TEST_F(ModuleOrchestrateTest, DuplicateStemRejected) {
  enter_case_dir("orch_dup");
  orch_mkdir("x");
  orch_mkdir("y");
  ASSERT_TRUE(write_file(
      "main.cx",
      "import u from \"./x/util.cx\";\nimport v from \"./y/util.cx\";\n"));
  ASSERT_TRUE(write_file("x/util.cx", "var a: i32 = 1;\n"));
  ASSERT_TRUE(write_file("y/util.cx", "var b: i32 = 2;\n"));
  vec_t *programs = nullptr;
  EXPECT_NE(module_orchestrate(a, ctx, "main.cx", &programs), 0);
  EXPECT_EQ(programs, nullptr);
  bool found = false;
  for (size_t i = 0; i < clux_context_diag_count(ctx); i++) {
    const char *msg = diag_message(i);
    if (msg && strstr(msg, "duplicate module name: 'util'")) {
      found = true;
    }
  }
  EXPECT_TRUE(found);
}

/* 建图失败透传（四类 import 诊断在编排边界快速失败）。 */
TEST_F(ModuleOrchestrateTest, GraphFailurePropagates) {
  enter_case_dir("orch_missing");
  ASSERT_TRUE(write_file("main.cx", "import m from \"./missing.cx\";\n"));
  vec_t *programs = nullptr;
  EXPECT_NE(module_orchestrate(a, ctx, "main.cx", &programs), 0);
  EXPECT_EQ(programs, nullptr);
  const char *msg = diag_message(0);
  ASSERT_NE(msg, nullptr);
  EXPECT_NE(strstr(msg, "module not found: 'missing'"), nullptr);
}

/* 参数防线：NULL/空串快速失败，不触文件系统。 */
TEST_F(ModuleOrchestrateTest, InvalidArgs) {
  vec_t *programs = nullptr;
  EXPECT_EQ(module_orchestrate(nullptr, ctx, "a.cx", &programs), 1);
  EXPECT_EQ(module_orchestrate(a, nullptr, "a.cx", &programs), 1);
  EXPECT_EQ(module_orchestrate(a, ctx, nullptr, &programs), 1);
  EXPECT_EQ(module_orchestrate(a, ctx, "", &programs), 1);
  EXPECT_EQ(module_orchestrate(a, ctx, "a.cx", nullptr), 1);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
}

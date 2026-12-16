#include <gtest/gtest.h>
#include "core/allocator.h"
#include "core/program.h"
#include "core/vec.h"
#include "engine/context.h"
#include "engine/diag.h"
#include "engine/module.h"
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

/* ---- T1.7 sema 跨模块符号解析（US202612160001，delta-spec §5.21）----
   生产端：orchestrate 登记模块导出名表（globals 全量 / exports 导出）；
   消费端：`mod::name` 经 exports 门禁取值。六类导出符号（struct/
   class/type alias/var/func/interface）逐一消费。 */

/* 名字是否在模块名表 vec 中（globals/exports 均为字符串指针表）。 */
static bool module_name_listed(vec_t *names, const char *target) {
  for (size_t i = 0; i < vec_get_size(names); i++) {
    if (strcmp((const char *)vec_get(names, i), target) == 0) {
      return true;
    }
  }
  return false;
}

/* 验收①：lib 六类导出符号 + main 函数体内逐一消费，编排成功。 */
TEST_F(ModuleOrchestrateTest, CrossModuleSixExportedKinds) {
  enter_case_dir("orch_t17_six");
  ASSERT_TRUE(
      write_file("mylib.cx",
                 "export struct P { x: i32; }\n"
                 "export class C { y: i32; }\n"
                 "export type Alias = i32;\n"
                 "export var gv: i32 = 5;\n"
                 "export func add(a: i32, b: i32): i32 { return a + b; }\n"
                 "export interface Sized { func tag(self: *C): i32; }\n"));
  ASSERT_TRUE(write_file("main.cx",
                         "import mylib from \"./mylib.cx\";\n"
                         "func main(): i32 {\n"
                         "  var p: mylib::P = undefined;\n"
                         "  var c: mylib::C = undefined;\n"
                         "  var al: mylib::Alias = 3;\n"
                         "  var v: i32 = mylib::gv;\n"
                         "  var s: *mylib::Sized = undefined;\n"
                         "  return mylib::add(1, 2) + al + v;\n"
                         "}\n"));
  vec_t *programs = nullptr;
  ASSERT_EQ(module_orchestrate(a, ctx, "main.cx", &programs), 0);
  ASSERT_NE(programs, nullptr);
  /* 生产端登记面：六名齐进 exports。 */
  clux_module_t *lib = clux_context_get_module(ctx, "mylib");
  ASSERT_NE(lib, nullptr);
  EXPECT_TRUE(module_name_listed(clux_module_get_exports(lib), "P"));
  EXPECT_TRUE(module_name_listed(clux_module_get_exports(lib), "C"));
  EXPECT_TRUE(module_name_listed(clux_module_get_exports(lib), "Alias"));
  EXPECT_TRUE(module_name_listed(clux_module_get_exports(lib), "gv"));
  EXPECT_TRUE(module_name_listed(clux_module_get_exports(lib), "add"));
  EXPECT_TRUE(module_name_listed(clux_module_get_exports(lib), "Sized"));
  delete_programs(&programs);
}

/* 验收②：未导出符号 / 完全缺失符号经 `mod::` 访问均被拒绝。
   hidden 在 globals 不在 exports → not exported；nope 两表皆无 →
   has no symbol。 */
TEST_F(ModuleOrchestrateTest, CrossModuleNotExportedRejected) {
  enter_case_dir("orch_t17_hidden");
  ASSERT_TRUE(write_file("mylib.cx",
                         "export func shown(): i32 { return 1; }\n"
                         "func hidden(): i32 { return 2; }\n"));
  ASSERT_TRUE(write_file("main.cx",
                         "import mylib from \"./mylib.cx\";\n"
                         "func main(): i32 {\n"
                         "  var a: i32 = mylib::hidden();\n"
                         "  var b: i32 = mylib::nope();\n"
                         "  return a + b;\n"
                         "}\n"));
  vec_t *programs = nullptr;
  EXPECT_NE(module_orchestrate(a, ctx, "main.cx", &programs), 0);
  EXPECT_EQ(programs, nullptr);
  bool hit_not_exported = false;
  bool hit_no_symbol = false;
  for (size_t i = 0; i < clux_context_diag_count(ctx); i++) {
    const char *msg = diag_message(i);
    if (msg &&
        strstr(msg, "symbol 'hidden' is not exported by module 'mylib'")) {
      hit_not_exported = true;
    }
    if (msg && strstr(msg, "module 'mylib' has no symbol 'nope'")) {
      hit_no_symbol = true;
    }
  }
  EXPECT_TRUE(hit_not_exported);
  EXPECT_TRUE(hit_no_symbol);
  /* 生产端登记面：hidden 进 globals、不进 exports。 */
  clux_module_t *lib = clux_context_get_module(ctx, "mylib");
  ASSERT_NE(lib, nullptr);
  EXPECT_TRUE(module_name_listed(clux_module_get_globals(lib), "hidden"));
  EXPECT_FALSE(module_name_listed(clux_module_get_exports(lib), "hidden"));
  EXPECT_TRUE(module_name_listed(clux_module_get_exports(lib), "shown"));
}

/* 验收③：跨模块 interface 作泛型约束（T extends mylib::Sized），
   实参类型 mylib::Host 经 exports 门禁解析，编排成功零诊断。 */
TEST_F(ModuleOrchestrateTest, CrossModuleInterfaceConstraint) {
  enter_case_dir("orch_t17_iface");
  ASSERT_TRUE(write_file(
      "mylib.cx",
      "export class Host { func tag(self: Host): i32 { return 42; } }\n"
      "export interface Sized { func tag(self: *Host): i32; }\n"));
  ASSERT_TRUE(
      write_file("main.cx",
                 "import mylib from \"./mylib.cx\";\n"
                 "func g[T extends mylib::Sized](t: *T): i32 { return 0; }\n"
                 "func main(): i32 {\n"
                 "  var h: mylib::Host = undefined;\n"
                 "  return g[h.&]();\n"
                 "}\n"));
  vec_t *programs = nullptr;
  ASSERT_EQ(module_orchestrate(a, ctx, "main.cx", &programs), 0);
  ASSERT_NE(programs, nullptr);
  EXPECT_FALSE(clux_context_diag_has_error(ctx));
  delete_programs(&programs);
}

/* 验收①：裸名消费导出符号（缺 `mylib::` 限定）报 undefined 拒绝——
   import 不注入被导出符号的裸名可见性，禁止绕过 exports 门禁的旁路
   （delta-spec §5.21 规则 6）。 */
TEST_F(ModuleOrchestrateTest, BareImportedSymbolRejected) {
  enter_case_dir("orch_t18_bare_sym");
  ASSERT_TRUE(
      write_file("mylib.cx", "export func shown(): i32 { return 1; }\n"));
  ASSERT_TRUE(write_file("main.cx",
                         "import mylib from \"./mylib.cx\";\n"
                         "func main(): i32 { return shown(); }\n"));
  vec_t *programs = nullptr;
  EXPECT_NE(module_orchestrate(a, ctx, "main.cx", &programs), 0);
  EXPECT_EQ(programs, nullptr);
  bool hit = false;
  for (size_t i = 0; i < clux_context_diag_count(ctx); i++) {
    const char *msg = diag_message(i);
    if (msg && strstr(msg, "undefined name 'shown'")) {
      hit = true;
    }
  }
  EXPECT_TRUE(hit);
  /* 对比锚：同一符号经 `mod::name` 限定链消费成功（收紧只针对裸名，
     限定链通道不受影响——验收②回归面见 T1.7 九用例）。 */
  clux_context_t *ctx2 = create_clux_context(a);
  vec_t *programs2 = nullptr;
  ASSERT_TRUE(write_file("ok.cx",
                         "import mylib from \"./mylib.cx\";\n"
                         "func main(): i32 { return mylib::shown(); }\n"));
  ASSERT_EQ(module_orchestrate(a, ctx2, "ok.cx", &programs2), 0);
  ASSERT_NE(programs2, nullptr);
  EXPECT_FALSE(clux_context_diag_has_error(ctx2));
  delete_programs(&programs2);
  delete_clux_context(&ctx2);
}

/* 裸名消费 import alias 本体（alias 仅作 `mod::name` 链模块名，非值）
   ——同样 undefined 拒绝（flowcheck 层 T1.8 兜底登记拆除）。 */
TEST_F(ModuleOrchestrateTest, BareAliasAsValueRejected) {
  enter_case_dir("orch_t18_bare_alias");
  ASSERT_TRUE(
      write_file("mylib.cx", "export func shown(): i32 { return 1; }\n"));
  ASSERT_TRUE(
      write_file("main.cx",
                 "import mylib from \"./mylib.cx\";\n"
                 "func main(): i32 { var v: i32 = mylib; return v; }\n"));
  vec_t *programs = nullptr;
  EXPECT_NE(module_orchestrate(a, ctx, "main.cx", &programs), 0);
  EXPECT_EQ(programs, nullptr);
  bool hit = false;
  for (size_t i = 0; i < clux_context_diag_count(ctx); i++) {
    const char *msg = diag_message(i);
    if (msg && strstr(msg, "undefined name 'mylib'")) {
      hit = true;
    }
  }
  EXPECT_TRUE(hit);
}

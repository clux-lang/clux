#include <gtest/gtest.h>
#include "core/allocator.h"
#include "core/location.h"
#include "core/program.h"
#include "core/string.h"
#include "core/vec.h"
#include "engine/context.h"
#include "engine/diag.h"
#include "engine/module.h"
#include "module/orchestrate.h"
#include "parser/node_program.h"
#include "parser/node_stmt_struct.h"
#include "parser/unparse.h"
#include "parser/node_struct_decl.h"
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

/* ---- T2.2 跨模块泛型实例化路由（US202612160001，delta-design §7③）----
   阶段1 截断收集 cross_requests → 阶段2 路由不动点（种子→复跑截断→
   declare 扩导出面）→ 阶段3 全量跑改写 mod::InstName。验收：全链路 /
   多级链跨轮收敛 / 同实例多请求去重 / 物化体归属定义方。 */

/* 数 program 顶层 STMT_STRUCT 中名字等于 target 的个数（物化体归属断言
   的计数通道：实例名 = 模板名$实参）。 */
static size_t
orch_count_struct_decl(allocator_t *a, program_t *program, const char *target) {
  node_t *decls = program_get_decls(program);
  if (!decls) {
    return 0;
  }
  size_t count = 0;
  for (size_t i = 0; i < program_node_get_stmt_count(decls); i++) {
    node_t *stmt = program_node_get_stmt(decls, i);
    if (!stmt || node_get_kind(stmt) != CLUX_NODE_STMT_STRUCT) {
      continue;
    }
    node_t *decl = stmt_struct_node_get_struct_decl(stmt);
    node_t *name = decl ? struct_decl_node_get_name(decl) : nullptr;
    if (!name) {
      continue;
    }
    char *text = location_get(node_get_location(name), a);
    if (text) {
      if (strcmp(text, target) == 0) {
        count++;
      }
      allocator_free(a, (void **)&text);
    }
  }
  return count;
}

/* 按模块名从 program 列表取 program（列表序 = 拓扑序）。 */
static program_t *orch_find_program(vec_t *programs, const char *module) {
  for (size_t i = 0; i < vec_get_size(programs); i++) {
    program_t *program = (program_t *)vec_get(programs, i);
    if (program && strcmp(program_get_module_name(program), module) == 0) {
      return program;
    }
  }
  return nullptr;
}

/* 验收①：shapes::Box[i32] 全链路——请求收集→路由种子→定义方物化→
   导出面扩充→使用方 fold 改写 mod::Box$i32，编排成功零错误。 */
TEST_F(ModuleOrchestrateTest, CrossModuleGenericInstantiation) {
  enter_case_dir("orch_t22_full");
  ASSERT_TRUE(write_file("shapes.cx", "export struct Box[T] { value: T; }\n"));
  ASSERT_TRUE(write_file("main.cx",
                         "import shapes from \"./shapes.cx\";\n"
                         "func main(): i32 {\n"
                         "  var b: shapes::Box[i32] = undefined;\n"
                         "  return 3;\n"
                         "}\n"));
  vec_t *programs = nullptr;
  ASSERT_EQ(module_orchestrate(a, ctx, "main.cx", &programs), 0);
  ASSERT_NE(programs, nullptr);
  EXPECT_FALSE(clux_context_diag_has_error(ctx));
  /* 验收④物化体归属：Box$i32 落定义方 shapes，使用方 main 零拷贝。 */
  program_t *shapes = orch_find_program(programs, "shapes");
  program_t *main = orch_find_program(programs, "main");
  ASSERT_NE(shapes, nullptr);
  ASSERT_NE(main, nullptr);
  EXPECT_EQ(orch_count_struct_decl(a, shapes, "Box$i32"), 1u);
  EXPECT_EQ(orch_count_struct_decl(a, main, "Box$i32"), 0u);
  /* 路由轮导出面扩充：实例名进 exports（原始 AST 无此名）。 */
  clux_module_t *mod = clux_context_get_module(ctx, "shapes");
  ASSERT_NE(mod, nullptr);
  EXPECT_TRUE(module_name_listed(clux_module_get_exports(mod), "Box$i32"));
  delete_programs(&programs);
}

/* 验收②：多级链拓扑序收敛——main 用 shapes::Box[i32]，Box 物化体内
   p: geom::Point[T] 代换后产生新跨模块请求，第二轮路由物化 Point$i32
   进 geom。跨轮导出面扩充后全部命中。 */
TEST_F(ModuleOrchestrateTest, CrossModuleNestedChainConverges) {
  enter_case_dir("orch_t22_chain");
  ASSERT_TRUE(write_file("geom.cx", "export struct Point[T] { x: T; }\n"));
  ASSERT_TRUE(write_file("shapes.cx",
                         "import geom from \"./geom.cx\";\n"
                         "export struct Box[T] { p: geom::Point[T]; }\n"));
  ASSERT_TRUE(write_file("main.cx",
                         "import shapes from \"./shapes.cx\";\n"
                         "func main(): i32 {\n"
                         "  var b: shapes::Box[i32] = undefined;\n"
                         "  return 3;\n"
                         "}\n"));
  vec_t *programs = nullptr;
  ASSERT_EQ(module_orchestrate(a, ctx, "main.cx", &programs), 0);
  ASSERT_NE(programs, nullptr);
  EXPECT_FALSE(clux_context_diag_has_error(ctx));
  program_t *geom = orch_find_program(programs, "geom");
  program_t *shapes = orch_find_program(programs, "shapes");
  ASSERT_NE(geom, nullptr);
  ASSERT_NE(shapes, nullptr);
  EXPECT_EQ(orch_count_struct_decl(a, shapes, "Box$i32"), 1u);
  EXPECT_EQ(orch_count_struct_decl(a, geom, "Point$i32"), 1u);
  clux_module_t *geom_mod = clux_context_get_module(ctx, "geom");
  ASSERT_NE(geom_mod, nullptr);
  EXPECT_TRUE(
      module_name_listed(clux_module_get_exports(geom_mod), "Point$i32"));
  delete_programs(&programs);
}

/* 验收③：fixpoint 重入收敛——同实例多使用点只物化一次（种子按名查重
   + materialized_names 幂等），定义方本地实例（Box[f32]）与跨模块实例
   共存互不干扰；本地实例不进 exports（无 declare 通道）。 */
TEST_F(ModuleOrchestrateTest, CrossModuleSeedDedupAndLocalCoexist) {
  enter_case_dir("orch_t22_dedup");
  ASSERT_TRUE(write_file("shapes.cx",
                         "export struct Box[T] { value: T; }\n"
                         "var local: Box[f32] = undefined;\n"));
  ASSERT_TRUE(write_file("main.cx",
                         "import shapes from \"./shapes.cx\";\n"
                         "func main(): i32 {\n"
                         "  var a: shapes::Box[i32] = undefined;\n"
                         "  var b: shapes::Box[i32] = undefined;\n"
                         "  return 3;\n"
                         "}\n"));
  vec_t *programs = nullptr;
  ASSERT_EQ(module_orchestrate(a, ctx, "main.cx", &programs), 0);
  ASSERT_NE(programs, nullptr);
  EXPECT_FALSE(clux_context_diag_has_error(ctx));
  program_t *shapes = orch_find_program(programs, "shapes");
  ASSERT_NE(shapes, nullptr);
  EXPECT_EQ(orch_count_struct_decl(a, shapes, "Box$i32"), 1u);
  EXPECT_EQ(orch_count_struct_decl(a, shapes, "Box$f32"), 1u);
  clux_module_t *mod = clux_context_get_module(ctx, "shapes");
  ASSERT_NE(mod, nullptr);
  EXPECT_TRUE(module_name_listed(clux_module_get_exports(mod), "Box$i32"));
  EXPECT_FALSE(module_name_listed(clux_module_get_exports(mod), "Box$f32"));
  delete_programs(&programs);
}

/* 失败面：未注册模块的跨模块实例化——路由轮报 unknown module 快速失败，
   不进阶段3。 */
TEST_F(ModuleOrchestrateTest, CrossModuleUnknownModuleRejected) {
  enter_case_dir("orch_t22_unknown_mod");
  ASSERT_TRUE(write_file("shapes.cx", "export struct Box[T] { value: T; }\n"));
  ASSERT_TRUE(write_file("main.cx",
                         "import shapes from \"./shapes.cx\";\n"
                         "func main(): i32 {\n"
                         "  var b: nosuch::Box[i32] = undefined;\n"
                         "  return 3;\n"
                         "}\n"));
  vec_t *programs = nullptr;
  EXPECT_NE(module_orchestrate(a, ctx, "main.cx", &programs), 0);
  EXPECT_EQ(programs, nullptr);
  bool hit = false;
  for (size_t i = 0; i < clux_context_diag_count(ctx); i++) {
    const char *msg = diag_message(i);
    if (msg && strstr(msg,
                      "cross-module instantiation references unknown module "
                      "'nosuch'")) {
      hit = true;
    }
  }
  EXPECT_TRUE(hit);
}

/* 失败面：实参数不匹配——种子消费在定义方严格 arity 校验报错。 */
TEST_F(ModuleOrchestrateTest, CrossModuleArityMismatchRejected) {
  enter_case_dir("orch_t22_arity");
  ASSERT_TRUE(write_file("shapes.cx", "export struct Box[T] { value: T; }\n"));
  ASSERT_TRUE(write_file("main.cx",
                         "import shapes from \"./shapes.cx\";\n"
                         "func main(): i32 {\n"
                         "  var b: shapes::Box[i32, f32] = undefined;\n"
                         "  return 3;\n"
                         "}\n"));
  vec_t *programs = nullptr;
  EXPECT_NE(module_orchestrate(a, ctx, "main.cx", &programs), 0);
  EXPECT_EQ(programs, nullptr);
  bool hit = false;
  for (size_t i = 0; i < clux_context_diag_count(ctx); i++) {
    const char *msg = diag_message(i);
    if (msg && strstr(msg, "expects 1 type arguments, got 2")) {
      hit = true;
    }
  }
  EXPECT_TRUE(hit);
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

/* ---- T2.3 reexport 传递闭包（US202612160001 F-04，delta-design §7③）----
   验收①：main 经 `b::x` / `b::Alias` 消费 c 的导出——b reexport c，
   装配期导出面合并（阶段1）+ 值借用登记（阶段3）让消费链零改写命中。 */
TEST_F(ModuleOrchestrateTest, ReexportChainTransitive) {
  enter_case_dir("orch_t23_chain");
  ASSERT_TRUE(
      write_file("c.cx", "export var x: i32 = 5;\nexport type Alias = i32;\n"));
  ASSERT_TRUE(write_file("b.cx", "export * from \"./c.cx\";\n"));
  ASSERT_TRUE(write_file("main.cx",
                         "import b from \"./b.cx\";\n"
                         "func main(): i32 {\n"
                         "  var al: b::Alias = 3;\n"
                         "  var v: i32 = b::x;\n"
                         "  return al + v;\n"
                         "}\n"));
  vec_t *programs = nullptr;
  ASSERT_EQ(module_orchestrate(a, ctx, "main.cx", &programs), 0);
  ASSERT_NE(programs, nullptr);
  ASSERT_EQ(vec_get_size(programs), 3u);
  EXPECT_FALSE(clux_context_diag_has_error(ctx));
  /* 阶段1 面合并：c 的导出名并入 b 的导出面（闭包一轮成型）。 */
  clux_module_t *mid = clux_context_get_module(ctx, "b");
  ASSERT_NE(mid, nullptr);
  EXPECT_TRUE(module_name_listed(clux_module_get_exports(mid), "x"));
  EXPECT_TRUE(module_name_listed(clux_module_get_exports(mid), "Alias"));
  delete_programs(&programs);
}

/* 验收②：reexport 缺失目标——module not found + 回溯链。 */
TEST_F(ModuleOrchestrateTest, ReexportMissingTargetRejected) {
  enter_case_dir("orch_t23_missing");
  ASSERT_TRUE(write_file("b.cx", "export * from \"./nope.cx\";\n"));
  ASSERT_TRUE(write_file("main.cx", "import b from \"./b.cx\";\n"));
  vec_t *programs = nullptr;
  EXPECT_NE(module_orchestrate(a, ctx, "main.cx", &programs), 0);
  EXPECT_EQ(programs, nullptr);
  bool hit = false;
  for (size_t i = 0; i < clux_context_diag_count(ctx); i++) {
    const char *msg = diag_message(i);
    if (msg && strstr(msg, "module not found: 'nope'")) {
      hit = true;
    }
  }
  EXPECT_TRUE(hit);
}

/* 验收②：reexport 路径形态非法（无 ./ 前缀）——与 import 同款诊断。 */
TEST_F(ModuleOrchestrateTest, ReexportPathFormRejected) {
  enter_case_dir("orch_t23_form");
  ASSERT_TRUE(write_file("b.cx", "export * from \"c.cx\";\n"));
  ASSERT_TRUE(write_file("main.cx", "import b from \"./b.cx\";\n"));
  vec_t *programs = nullptr;
  EXPECT_NE(module_orchestrate(a, ctx, "main.cx", &programs), 0);
  EXPECT_EQ(programs, nullptr);
  bool hit = false;
  for (size_t i = 0; i < clux_context_diag_count(ctx); i++) {
    const char *msg = diag_message(i);
    if (msg && strstr(msg, "import path form invalid: 'c.cx'")) {
      hit = true;
    }
  }
  EXPECT_TRUE(hit);
}

/* 验收②：reexport 逃逸项目根——与 import 同款诊断。 */
TEST_F(ModuleOrchestrateTest, ReexportEscapesRootRejected) {
  enter_case_dir("orch_t23_escape");
  ASSERT_TRUE(write_file("b.cx", "export * from \"../../outside.cx\";\n"));
  ASSERT_TRUE(write_file("main.cx", "import b from \"./b.cx\";\n"));
  vec_t *programs = nullptr;
  EXPECT_NE(module_orchestrate(a, ctx, "main.cx", &programs), 0);
  EXPECT_EQ(programs, nullptr);
  bool hit = false;
  for (size_t i = 0; i < clux_context_diag_count(ctx); i++) {
    const char *msg = diag_message(i);
    if (msg &&
        strstr(msg, "import path escapes project root: '../../outside.cx'")) {
      hit = true;
    }
  }
  EXPECT_TRUE(hit);
}

/* 验收②：reexport 循环（main <-> helper 互 reexport）——circular import。 */
TEST_F(ModuleOrchestrateTest, ReexportCircularRejected) {
  enter_case_dir("orch_t23_cycle");
  ASSERT_TRUE(write_file("main.cx", "export * from \"./helper.cx\";\n"));
  ASSERT_TRUE(write_file("helper.cx", "export * from \"./main.cx\";\n"));
  vec_t *programs = nullptr;
  EXPECT_NE(module_orchestrate(a, ctx, "main.cx", &programs), 0);
  EXPECT_EQ(programs, nullptr);
  bool hit = false;
  for (size_t i = 0; i < clux_context_diag_count(ctx); i++) {
    const char *msg = diag_message(i);
    if (msg && strstr(msg, "circular import")) {
      hit = true;
    }
  }
  EXPECT_TRUE(hit);
}

/* ---- T3.1 e2e 真值：跨模块 comptime CTFE（US202612170001，delta-design
   §2.5）----
   main 的 comptime var 初值 `shapes::scale(2)` 触发 exec-1 跨模块导出物
   消费——模块名经会话级共享的 modules 表路由（T2.1），从 shapes 模块
   scope 借取函数值真实调用。断言编译期真实计算结果（值断言 4，非仅
   无诊断）：comptime var x 摘除 + 引用点折叠产物为 var y: i32 = 4i32。 */
TEST_F(ModuleOrchestrateTest, ComptimeConsumesCrossModuleExport) {
  enter_case_dir("orch_t31_ctfe");
  orch_mkdir("lib");
  ASSERT_TRUE(write_file("lib/shapes.cx",
                         "export func scale(n: i32): i32 { return n * 2; }\n"));
  ASSERT_TRUE(write_file("main.cx",
                         "import shapes from \"./lib/shapes.cx\";\n"
                         "comptime var x = shapes::scale(2);\n"
                         "export var y = x;\n"));
  vec_t *programs = nullptr;
  int rc = module_orchestrate(a, ctx, "main.cx", &programs);
  for (size_t i = 0; i < clux_context_diag_count(ctx); i++) {
    ADD_FAILURE() << "diag[" << i << "]: " << diag_message(i);
  }
  ASSERT_EQ(rc, 0);
  ASSERT_NE(programs, nullptr);
  EXPECT_FALSE(clux_context_diag_has_error(ctx));
  program_t *main = orch_find_program(programs, "main");
  ASSERT_NE(main, nullptr);
  /* 值断言：scale(2) = 2 * 2 = 4——exec-1 经共享表消费 shapes 导出物
     的编译期真实计算值。import 语句为管线终态保留形态（不摘除），
     期望按固化树全量两行。 */
  string_t *text = node_unparse(program_get_decls(main), a, nullptr);
  ASSERT_NE(text, nullptr);
  EXPECT_STREQ(
      string_get_data(text),
      "import shapes from \"./lib/shapes.cx\";\nexport var y: i32 = 4i32;\n");
  delete_string(&text);
  delete_programs(&programs);
}

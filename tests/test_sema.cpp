#include <gtest/gtest.h>
#include "core/allocator.h"
#include "core/location.h"
#include "core/program.h"
#include "core/string.h"
#include "core/vec.h"
#include "engine/context.h"
#include "engine/diag.h"
#include "parser/node.h"
#include "parser/node_assign.h"
#include "parser/node_builtin.h"
#include "parser/node_binary.h"
#include "parser/node_call.h"
#include "parser/node_construct.h"
#include "parser/node_field.h"
#include "parser/node_func_decl.h"
#include "parser/node_program.h"
#include "parser/node_stmt_block.h"
#include "parser/node_stmt_expr.h"
#include "parser/node_stmt_for.h"
#include "parser/node_stmt_func.h"
#include "parser/node_stmt_return.h"
#include "parser/node_stmt_struct.h"
#include "parser/node_stmt_type.h"
#include "parser/node_stmt_var.h"
#include "parser/node_struct_decl.h"
#include "parser/node_struct_member.h"
#include "parser/node_subscript.h"
#include "parser/parser.h"
#include "parser/program.h"
#include "parser/unparse.h"
#include "sema/sema.h"
#include <stdlib.h>
#include <string.h>

static node_t *parse_clux(allocator_t *a, parser_t **p, const char *src) {
  *p = create_parser(a, "test.clux", src);
  return parser_read_program(a, *p);
}

/* Phase 1 骨架的正路径：干净程序 walk 无错，emit 产出主模块 program_t，
   幂等（两次 emit 产出独立集合），产物可独立销毁。 */
TEST(SemaTest, CleanProgramWalksAndEmits) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "var x: i32 = 1;\n"
                           "func f(): void { return; }\n"
                           "struct S { a: i32; }\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_FALSE(sema_has_error(sema));
  program_t *program = sema_emit(sema);
  ASSERT_NE(program, nullptr);
  EXPECT_STREQ(program_get_module_name(program), "main");
  /* emit 纯克隆幂等：第二次产出独立 program_t。 */
  program_t *again = sema_emit(sema);
  ASSERT_NE(again, nullptr);
  EXPECT_STREQ(program_get_module_name(again), "main");
  delete_program(&again);
  delete_program(&program);
  sema_destroy(&sema);
  EXPECT_EQ(sema, nullptr);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 模块级判重（5.14 规则 2 + 5.12 规则 1）：同通道（var 值通道）重复
   定义逐条报 "duplicate declaration"；跨通道同名（struct x over var x）
   按种类分派共存不报。判重在检查期 flowcheck Phase 1 模块表完成。 */
TEST(SemaTest, DuplicateDeclarationsAreAllCollected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "var x: i32 = 1;\n"
                           "var x: i32 = 2;\n"
                           "var x: i32 = 3;\n"
                           "func f(): void { return; }\n"
                           "struct x { a: i32; }\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  EXPECT_TRUE(sema_has_error(sema));
  EXPECT_EQ(clux_context_diag_count(ctx), 2u);
  const clux_diag_t *first = clux_context_get_diag(ctx, 0);
  ASSERT_NE(first, nullptr);
  EXPECT_EQ(clux_diag_get_level(first), CLUX_DIAG_ERROR);
  string_t *text = clux_diag_to_string((clux_diag_t *)first, a);
  EXPECT_NE(strstr(string_get_data(text), "duplicate declaration 'x'"),
            nullptr);
  delete_string(&text);
  /* 错误即终止：不 emit。 */
  EXPECT_EQ(sema_emit(sema), nullptr);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 不同名字不互扰；五类类型声明各异名共存零诊断（5.12 规则 1：
   判重按通道进行，类型族五亚种各占一名不构成重复）。enum 底层
   类型必填（白皮书 §3.6），variant 值显式给出。 */
TEST(SemaTest, DistinctNamesAcrossKindsDoNotConflict) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "type T = i32;\n"
                           "enum E: u8 { A = 0 }\n"
                           "union U { a: i32; }\n"
                           "interface I { func g(): void; }\n"
                           "bitfield B: u8 { f: 1; }\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_FALSE(sema_has_error(sema));
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 非 PROGRAM 节点拒收：结构错误也是 diag，不返回半成品。 */
TEST(SemaTest, WalkRejectsNonProgramNode) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  node_t *not_program = create_node(a, CLUX_NODE_STMT_BLOCK);
  EXPECT_EQ(sema_walk(sema, not_program), -1);
  EXPECT_TRUE(sema_has_error(sema));
  EXPECT_EQ(clux_context_diag_count(ctx), 1u);
  EXPECT_EQ(sema_emit(sema), nullptr);
  /* walk 只允许一次：结构失败后再次 walk 也拒绝。 */
  parser_t *p;
  node_t *ast = parse_clux(a, &p, "var x: i32 = 1;");
  EXPECT_EQ(sema_walk(sema, ast), -1);
  EXPECT_EQ(clux_context_diag_count(ctx), 2u);
  /* 第二次 walk 在 walked 守卫处被拒（未触及管线），ast 未被消耗。 */
  delete_node(&ast);
  delete_parser(&p);
  delete_node(&not_program);
  sema_destroy(&sema);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 未 walk 不 emit：阶段二的执行以阶段一完成为前置。 */
TEST(SemaTest, EmitRequiresWalkFirst) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  EXPECT_EQ(sema_emit(sema), nullptr);
  sema_destroy(&sema);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* NULL 契约：与 engine 侧 API 同风格，NULL 一律安全返回。 */
TEST(SemaTest, NullArgumentsAreSafe) {
  EXPECT_EQ(sema_create(nullptr, nullptr), nullptr);
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  EXPECT_EQ(sema_create(ctx, nullptr), nullptr);
  EXPECT_EQ(sema_create(nullptr, a), nullptr);
  EXPECT_EQ(sema_walk(nullptr, nullptr), -1);
  EXPECT_FALSE(sema_has_error(nullptr));
  EXPECT_EQ(sema_emit(nullptr), nullptr);
  sema_destroy(nullptr);
  sema_destroy((clux_sema_t **)nullptr);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* helper：取声明语句名节点的当前文本（克隆树的提升名即区间内容）。 */
static char *node_text(allocator_t *a, node_t *node) {
  return node ? location_get(node_get_location(node), a) : NULL;
}

static node_t *func_body_of(node_t *stmt) {
  node_t *decl = stmt_func_node_get_func_decl(stmt);
  return decl ? func_decl_node_get_body(decl) : NULL;
}

/* 块内计数/取位跳过 STMT_EMPTY：分号是独立合法空语句（§4.14），
   不参与提升摘除后的业务断言排序。 */
static size_t body_stmt_count(node_t *body) {
  size_t count = 0;
  for (size_t idx = 0; idx < stmt_block_node_get_stmt_count(body); idx++) {
    node_t *stmt = stmt_block_node_get_stmt(body, idx);
    if (stmt && node_get_kind(stmt) != CLUX_NODE_STMT_EMPTY) {
      count++;
    }
  }
  return count;
}

static node_t *body_nth_stmt(node_t *body, size_t nth) {
  size_t seen = 0;
  for (size_t idx = 0; idx < stmt_block_node_get_stmt_count(body); idx++) {
    node_t *stmt = stmt_block_node_get_stmt(body, idx);
    if (stmt && node_get_kind(stmt) != CLUX_NODE_STMT_EMPTY) {
      if (seen == nth) {
        return stmt;
      }
      seen++;
    }
  }
  return NULL;
}

/* 顶层定位：分号空语句（STMT_EMPTY）混在 program stmts 中，
   按 kind 扫描取第 nth 条业务语句。 */
static node_t *decls_nth_of_kind(node_t *decls, node_kind_t kind, size_t nth) {
  size_t seen = 0;
  for (size_t idx = 0; idx < program_node_get_stmt_count(decls); idx++) {
    node_t *stmt = program_node_get_stmt(decls, idx);
    if (stmt && node_get_kind(stmt) == kind) {
      if (seen == nth) {
        return stmt;
      }
      seen++;
    }
  }
  return NULL;
}

/* ---- Phase 3：常量回填（§2.1）+ 推断显式化（§2.8） ---- */

/* comptime var 求值后定义语句摘除、引用点折叠为字面量；
   未经类型注解的 var 同时完成推断显式化（TYPE 槽回填）。 */
/* 推断显式化（§2.8）：var a = 1 → var a: i32 = 1i32；
   布尔推导为 bool 且文本不补后缀。fixture 带 export（USE_EXEMPT_EXPORT
   豁免面）：模块级 var 无消费方会被 prune 层（19）按死根剪除，export
   保活断言对象（US202612180001 T3.2 归因）。 */
TEST(SemaTest, InferenceExplicitizesUnsuffixedLiterals) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(
      a, &p, "export var a = 1;\nexport var b = true;\nexport var f = 1.5f64;\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_FALSE(sema_has_error(sema));
  program_t *program = sema_emit(sema);
  ASSERT_NE(program, nullptr);
  node_t *decls = program_get_decls(program);
  node_t *a_var = decls_nth_of_kind(decls, CLUX_NODE_STMT_VAR, 0);
  ASSERT_NE(a_var, nullptr);
  char *text = node_text(a, stmt_var_node_get_type(a_var));
  EXPECT_STREQ(text, "i32");
  allocator_free(a, (void **)&text);
  text = node_text(a, stmt_var_node_get_value(a_var));
  EXPECT_STREQ(text, "1i32");
  allocator_free(a, (void **)&text);
  node_t *b_var = decls_nth_of_kind(decls, CLUX_NODE_STMT_VAR, 1);
  ASSERT_NE(b_var, nullptr);
  text = node_text(a, stmt_var_node_get_type(b_var));
  EXPECT_STREQ(text, "bool");
  allocator_free(a, (void **)&text);
  text = node_text(a, stmt_var_node_get_value(b_var));
  EXPECT_STREQ(text, "true");
  allocator_free(a, (void **)&text);
  /* 后缀字面量直接定类型，文本不再补。 */
  node_t *f_var = decls_nth_of_kind(decls, CLUX_NODE_STMT_VAR, 2);
  ASSERT_NE(f_var, nullptr);
  text = node_text(a, stmt_var_node_get_type(f_var));
  EXPECT_STREQ(text, "f64");
  allocator_free(a, (void **)&text);
  text = node_text(a, stmt_var_node_get_value(f_var));
  EXPECT_STREQ(text, "1.5f64");
  allocator_free(a, (void **)&text);
  delete_program(&program);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 显式 TYPE 不回填、已带后缀的 VALUE 文本不动（§2.8 只补缺失）。 */
TEST(SemaTest, InferenceDoesNotTouchExplicitTypes) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  /* export 保活死根（prune 层剪除归因，同 InferenceExplicitizes 注记）。 */
  node_t *ast =
      parse_clux(a, &p, "export var x: i32 = 1;\nexport var y: i64 = 2i64;\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_FALSE(sema_has_error(sema));
  program_t *program = sema_emit(sema);
  ASSERT_NE(program, nullptr);
  node_t *decls = program_get_decls(program);
  node_t *x_var = decls_nth_of_kind(decls, CLUX_NODE_STMT_VAR, 0);
  ASSERT_NE(x_var, nullptr);
  char *text = node_text(a, stmt_var_node_get_value(x_var));
  EXPECT_STREQ(text, "1");
  allocator_free(a, (void **)&text);
  node_t *y_var = decls_nth_of_kind(decls, CLUX_NODE_STMT_VAR, 1);
  ASSERT_NE(y_var, nullptr);
  text = node_text(a, stmt_var_node_get_value(y_var));
  EXPECT_STREQ(text, "2i64");
  allocator_free(a, (void **)&text);
  delete_program(&program);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* ---- Phase 4：defer 脱糖（§2.4）+ comptime if 剪枝（§2.5）+
   comptime foreach 展开（§2.6）+ foreach 脱糖（§2.7） ---- */

/* comptime if 剪枝：真臂保留为块、假臂无 else 整条摘除、
   假臂有 else 替换为 else 块（块语句位，不残留 COMPTIME_IF）。 */
TEST(SemaTest, ComptimeIfPrunesToSelectedArm) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  /* export 保活死根（prune 层剪除归因，同 InferenceExplicitizes 注记）。 */
  node_t *ast =
      parse_clux(a,
                 &p,
                 "export func f(): void {\n"
                 "  comptime if (true) { var a = 1; }\n"
                 "  comptime if (false) { var b = 2; }\n"
                 "  comptime if (false) { var c = 3; } else { var d = 4; }\n"
                 "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_FALSE(sema_has_error(sema));
  program_t *program = sema_emit(sema);
  ASSERT_NE(program, nullptr);
  node_t *decls = program_get_decls(program);
  node_t *f_clone = decls_nth_of_kind(decls, CLUX_NODE_STMT_FUNC, 0);
  ASSERT_NE(f_clone, nullptr);
  node_t *body = func_body_of(f_clone);
  /* 假臂无 else 整条摘除：只剩两个臂块。 */
  ASSERT_EQ(body_stmt_count(body), 2u);
  node_t *arm0 = body_nth_stmt(body, 0);
  ASSERT_EQ(node_get_kind(arm0), CLUX_NODE_STMT_BLOCK);
  ASSERT_EQ(body_stmt_count(arm0), 1u);
  node_t *a_var = body_nth_stmt(arm0, 0);
  ASSERT_EQ(node_get_kind(a_var), CLUX_NODE_STMT_VAR);
  char *text = node_text(a, stmt_var_node_get_name(a_var));
  EXPECT_STREQ(text, "a");
  allocator_free(a, (void **)&text);
  text = node_text(a, stmt_var_node_get_value(a_var));
  EXPECT_STREQ(text, "1i32");
  allocator_free(a, (void **)&text);
  node_t *arm1 = body_nth_stmt(body, 1);
  ASSERT_EQ(node_get_kind(arm1), CLUX_NODE_STMT_BLOCK);
  node_t *d_var = body_nth_stmt(arm1, 0);
  ASSERT_EQ(node_get_kind(d_var), CLUX_NODE_STMT_VAR);
  text = node_text(a, stmt_var_node_get_name(d_var));
  EXPECT_STREQ(text, "d");
  allocator_free(a, (void **)&text);
  delete_program(&program);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* else-if 链：外假 → ELSE 槽嵌套 comptime if（真）→ 最终选中第二臂。 */
TEST(SemaTest, ComptimeIfElseIfChainSelectsInnerArm) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "export func f(): void {\n"
                           "  comptime if (false) { var a = 1; }"
                           " else comptime if (true) { var b = 2; }"
                           " else { var c = 3; }\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_FALSE(sema_has_error(sema));
  program_t *program = sema_emit(sema);
  ASSERT_NE(program, nullptr);
  node_t *decls = program_get_decls(program);
  node_t *f_clone = decls_nth_of_kind(decls, CLUX_NODE_STMT_FUNC, 0);
  ASSERT_NE(f_clone, nullptr);
  node_t *body = func_body_of(f_clone);
  ASSERT_EQ(body_stmt_count(body), 1u);
  node_t *arm = body_nth_stmt(body, 0);
  ASSERT_EQ(node_get_kind(arm), CLUX_NODE_STMT_BLOCK);
  ASSERT_EQ(body_stmt_count(arm), 1u);
  node_t *b_var = body_nth_stmt(arm, 0);
  ASSERT_EQ(node_get_kind(b_var), CLUX_NODE_STMT_VAR);
  char *text = node_text(a, stmt_var_node_get_name(b_var));
  EXPECT_STREQ(text, "b");
  allocator_free(a, (void **)&text);
  delete_program(&program);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 顶层 comptime if：选中臂是块，声明逐条拼进 PROGRAM（升为模块级）；
   假臂无 else 整条消失。 */
TEST(SemaTest, TopLevelComptimeIfSplicesArmToProgram) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "comptime if (true) { struct S { a: i32; } }\n"
                           "comptime if (false) { var dead = 1; }\n"
                           /* export 保活 live（prune 层剪除归因）。 */
                           "export var live = 2i32;\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_FALSE(sema_has_error(sema));
  program_t *program = sema_emit(sema);
  ASSERT_NE(program, nullptr);
  node_t *decls = program_get_decls(program);
  node_t *s_clone = decls_nth_of_kind(decls, CLUX_NODE_STMT_STRUCT, 0);
  ASSERT_NE(s_clone, nullptr);
  char *text = node_text(
      a, struct_decl_node_get_name(stmt_struct_node_get_struct_decl(s_clone)));
  EXPECT_STREQ(text, "S");
  allocator_free(a, (void **)&text);
  /* dead 不存在，业务 var 只剩 live。 */
  node_t *live_var = decls_nth_of_kind(decls, CLUX_NODE_STMT_VAR, 0);
  ASSERT_NE(live_var, nullptr);
  text = node_text(a, stmt_var_node_get_name(live_var));
  EXPECT_STREQ(text, "live");
  allocator_free(a, (void **)&text);
  EXPECT_EQ(decls_nth_of_kind(decls, CLUX_NODE_STMT_VAR, 1), nullptr);
  delete_program(&program);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* foreach 裸名未在外层定义 = 硬错误：名字解析 diag（裸名前提是已有绑定）。 */
TEST(SemaTest, ForeachBareNameRequiresExistingBinding) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "var items: [3]i32 = <0, 0, 0>;\n"
                           "func f(): void {\n"
                           "  foreach (x of items) { var y = x; }\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  EXPECT_TRUE(sema_has_error(sema));
  ASSERT_GE(clux_context_diag_count(ctx), 1u);
  string_t *text =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(ctx, 0), a);
  EXPECT_NE(strstr(string_get_data(text), "undefined"), nullptr);
  delete_string(&text);
  EXPECT_EQ(sema_emit(sema), nullptr);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* comptime foreach 展开（§2.6）：元组字面按元素逐份拷贝 body，
   迭代变量引用替换为元素克隆（§2.8 联动回填类型）。 */
TEST(SemaTest, ComptimeForeachExpandsTupleWithSubstitution) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast =
      parse_clux(a,
                 &p,
                 "export func f(): void {\n" /* export 保活（prune 剪除归因） */
                 "  comptime foreach (var x of <1, 2>) { var y = x; }\n"
                 "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_FALSE(sema_has_error(sema));
  program_t *program = sema_emit(sema);
  ASSERT_NE(program, nullptr);
  node_t *decls = program_get_decls(program);
  node_t *f_clone = decls_nth_of_kind(decls, CLUX_NODE_STMT_FUNC, 0);
  ASSERT_NE(f_clone, nullptr);
  node_t *body = func_body_of(f_clone);
  /* 两份 body 展开块。 */
  ASSERT_EQ(body_stmt_count(body), 2u);
  const char *expected[] = {"1i32", "2i32"};
  for (size_t idx = 0; idx < 2; idx++) {
    node_t *copy = body_nth_stmt(body, idx);
    ASSERT_EQ(node_get_kind(copy), CLUX_NODE_STMT_BLOCK);
    ASSERT_EQ(body_stmt_count(copy), 1u);
    node_t *y_var = body_nth_stmt(copy, 0);
    ASSERT_EQ(node_get_kind(y_var), CLUX_NODE_STMT_VAR);
    char *text = node_text(a, stmt_var_node_get_name(y_var));
    EXPECT_STREQ(text, "y");
    allocator_free(a, (void **)&text);
    /* 迭代变量 x 已替换为元素字面量并回填 i32。 */
    text = node_text(a, stmt_var_node_get_value(y_var));
    EXPECT_STREQ(text, expected[idx]);
    allocator_free(a, (void **)&text);
    text = node_text(a, stmt_var_node_get_type(y_var));
    EXPECT_STREQ(text, "i32");
    allocator_free(a, (void **)&text);
  }
  delete_program(&program);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* comptime foreach 的 iterable 非元组字面 = 硬错误：ERROR diag，emit 阻断。 */
TEST(SemaTest, ComptimeForeachNonTupleIterableIsDiagnosed) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast =
      parse_clux(a,
                 &p,
                 "func f(): void {\n"
                 "  comptime foreach (var x of items) { var y = x; }\n"
                 "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  EXPECT_TRUE(sema_has_error(sema));
  ASSERT_GE(clux_context_diag_count(ctx), 1u);
  string_t *text =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(ctx, 0), a);
  EXPECT_NE(strstr(string_get_data(text),
                   "comptime foreach requires a tuple literal"),
            nullptr);
  delete_string(&text);
  EXPECT_EQ(sema_emit(sema), nullptr);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* ---- Phase 5：泛型实例化完整版（§2.3） ---- */

/* 泛型定义不进输出，尾部追加代换后的实例声明；同组合多使用点只产
   一个实例体；GENERICS 槽摘除。 */
/* 实参数与形参数不一致 = 硬错误：ERROR diag，emit 阻断。缺参且无默认值
   报 "missing generic argument"（§8.9 P13：消息对齐 exec generic.c）。 */
TEST(SemaTest, GenericInstanceArityMismatchIsDiagnosed) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a, &p, "type P[A, B] = [4]A;\nvar v: P[i32];\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  EXPECT_TRUE(sema_has_error(sema));
  ASSERT_GE(clux_context_diag_count(ctx), 1u);
  string_t *text =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(ctx, 0), a);
  EXPECT_NE(strstr(string_get_data(text), "missing generic argument 'B'"),
            nullptr);
  delete_string(&text);
  EXPECT_EQ(sema_emit(sema), nullptr);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* ---- Phase 5：匿名构造具名化（§2.9） ---- */

/* 匿名构造点 TYPE 槽回填合成名，尾部追加 struct nonamed$1，字段类型
   按字面量推断（无后缀整数默认 i32）。 */
/* 多个匿名构造按发现序递增编号，各构造点指向各自合成名；布尔字段
   推断 bool，带后缀数值以后缀定类型。 */
TEST(SemaTest, MultipleAnonConstructsIncrementCounter) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  /* export 保活 x/y（prune 层 19 剪除归因）。 */
  node_t *ast = parse_clux(
      a, &p,
      "export var x = .{ .a = 1 };\n"
      "export var y = .{ .b = true, .c = 2u32 };\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_FALSE(sema_has_error(sema));
  program_t *program = sema_emit(sema);
  ASSERT_NE(program, nullptr);
  node_t *decls = program_get_decls(program);
  node_t *x_var = decls_nth_of_kind(decls, CLUX_NODE_STMT_VAR, 0);
  node_t *y_var = decls_nth_of_kind(decls, CLUX_NODE_STMT_VAR, 1);
  ASSERT_NE(x_var, nullptr);
  ASSERT_NE(y_var, nullptr);
  char *text =
      node_text(a, construct_node_get_type(stmt_var_node_get_value(x_var)));
  EXPECT_STREQ(text, "nonamed$1");
  allocator_free(a, (void **)&text);
  text = node_text(a, construct_node_get_type(stmt_var_node_get_value(y_var)));
  EXPECT_STREQ(text, "nonamed$2");
  allocator_free(a, (void **)&text);
  /* 合成体：nonamed$1（a:i32）与 nonamed$2（b:bool、c:u32）。 */
  node_t *first = decls_nth_of_kind(decls, CLUX_NODE_STMT_STRUCT, 0);
  node_t *second = decls_nth_of_kind(decls, CLUX_NODE_STMT_STRUCT, 1);
  ASSERT_NE(first, nullptr);
  ASSERT_NE(second, nullptr);
  node_t *first_members =
      struct_decl_node_get_body(stmt_struct_node_get_struct_decl(first));
  node_t *second_members =
      struct_decl_node_get_body(stmt_struct_node_get_struct_decl(second));
  ASSERT_EQ(struct_members_node_get_member_count(first_members), 1u);
  ASSERT_EQ(struct_members_node_get_member_count(second_members), 2u);
  text = node_text(
      a, field_node_get_type(struct_members_node_get_member(first_members, 0)));
  EXPECT_STREQ(text, "i32");
  allocator_free(a, (void **)&text);
  text = node_text(
      a,
      field_node_get_type(struct_members_node_get_member(second_members, 0)));
  EXPECT_STREQ(text, "bool");
  allocator_free(a, (void **)&text);
  text = node_text(
      a,
      field_node_get_type(struct_members_node_get_member(second_members, 1)));
  EXPECT_STREQ(text, "u32");
  allocator_free(a, (void **)&text);
  delete_program(&program);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 位置元素（非 CONSTRUCT_FIELD）不进 struct 形态：合成体零字段，
   构造点仍具名化。 */
TEST(SemaTest, PositionalAnonConstructSynthesizesZeroFieldStruct) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  /* export 保活（prune 层 19 剪除归因）。 */
  node_t *ast = parse_clux(a, &p, "export var q = .{ 1, 2 };\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_FALSE(sema_has_error(sema));
  program_t *program = sema_emit(sema);
  ASSERT_NE(program, nullptr);
  node_t *decls = program_get_decls(program);
  node_t *q_var = decls_nth_of_kind(decls, CLUX_NODE_STMT_VAR, 0);
  ASSERT_NE(q_var, nullptr);
  char *text =
      node_text(a, construct_node_get_type(stmt_var_node_get_value(q_var)));
  EXPECT_STREQ(text, "nonamed$1");
  allocator_free(a, (void **)&text);
  node_t *synth = decls_nth_of_kind(decls, CLUX_NODE_STMT_STRUCT, 0);
  ASSERT_NE(synth, nullptr);
  node_t *members =
      struct_decl_node_get_body(stmt_struct_node_get_struct_decl(synth));
  ASSERT_NE(members, nullptr);
  EXPECT_EQ(struct_members_node_get_member_count(members), 0u);
  delete_program(&program);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 端到端文本→文本：src → parse → sema（walk+emit，必须无错误）
   → unparse → 与手写期望精确比较；附加断言（roundtrip=true 时）：
   unparse 输出可零错误再解析且再 unparse 幂等。
   已知缺口（roundtrip=false 佐证用例）：sema 合成混名列（f$Foo、
   List$i32、nonamed$1、AAA$count 等）含 '$'，lexer 不接受 '$'，
   unparse 输出无法零错误再解析——记录缺口交由主线定夺，主断言
   （手写期望文本精确比较）不受影响。输入必须是零解析错误的合法源
   （无初始化式 var 不是合法语法——初值必须显式给出），helper 强制
   门禁输入侧 parse 错误。 */
static void
expect_sema_text(const char *src, const char *expect, bool roundtrip = true) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a, &p, src);
  ASSERT_NE(ast, nullptr) << "src=" << src;
  EXPECT_EQ(vec_get_size(parser_get_error(p)), 0u) << "src=" << src;
  /* walk 消耗输入树，语义错误 fail-fast 返回 -1（delta-design §5）；
     失败路径集中打印首条 diag 文本：sema 错误的定位利器。 */
  sema_walk(sema, ast);
  if (sema_has_error(sema)) {
    ASSERT_GE(clux_context_diag_count(ctx), 1u) << "src=" << src;
    string_t *diag =
        clux_diag_to_string((clux_diag_t *)clux_context_get_diag(ctx, 0), a);
    ADD_FAILURE() << "sema diag: " << string_get_data(diag) << "\nsrc=" << src;
    delete_string(&diag);
    sema_destroy(&sema);
    delete_parser(&p);
    delete_clux_context(&ctx);
    delete_allocator(&a);
    return;
  }
  program_t *program = sema_emit(sema);
  ASSERT_NE(program, nullptr) << "src=" << src;
  string_t *text = program_unparse(program, a, nullptr);
  ASSERT_NE(text, nullptr);
  EXPECT_STREQ(string_get_data(text), expect) << "src=" << src;
  /* 附加：unparse 输出可再解析且幂等。 */
  if (roundtrip) {
    parser_t *rt_p = create_parser(a, "rt.clux", string_get_data(text));
    node_t *rt_ast = parser_read_program(a, rt_p);
    ASSERT_NE(rt_ast, nullptr) << "unparsed output must re-parse";
    ASSERT_EQ(vec_get_size(parser_get_error(rt_p)), 0u);
    string_t *rt_text = node_unparse(rt_ast, a, nullptr);
    ASSERT_NE(rt_text, nullptr);
    EXPECT_STREQ(string_get_data(rt_text), expect);
    delete_string(&rt_text);
    delete_node(&rt_ast);
    delete_parser(&rt_p);
  }
  delete_string(&text);
  delete_program(&program);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

TEST(SemaTest, InferenceExplicitizesUnsuffixedLiteralsAsNormalizedText) {
  /* export 保活 a/b/f（prune 层 19 剪除归因）。 */
  expect_sema_text(
      "export var a = 1;\nexport var b = true;\nexport var f = 1.5f64;\n",
      "export var a: i32 = 1i32;\n"
      "export var b: bool = true;\n"
      "export var f: f64 = 1.5f64;\n");
}

/* §4.17 禁令（#424 统一 trivial，2026-12-05 裁决）：全局/模块级 var 禁
   非平凡（无作用域出口，RAII 无插入点）。判定走 trivial 正交字段——
   无显式 __dispose__ 的 class 一律非平凡（#410 默认合成钩子），同拒。 */
TEST(SemaTest, RaiiRejectsModuleLevelNonTrivialVar) {
  const char *src = "class Res {\n"
                    "  v: i32;\n"
                    "  func __dispose__(self: *Res): void { return; }\n"
                    "}\n"
                    "class Plain {\n"
                    "  v: i32;\n"
                    "}\n"
                    "var g: Res = .Res{ 1 };\n"
                    "var h: Plain = .Plain{ 2 };\n";
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a, &p, src);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  EXPECT_TRUE(sema_has_error(sema));
  ASSERT_EQ(clux_context_diag_count(ctx), 2u);
  const clux_diag_t *global_diag = clux_context_get_diag(ctx, 0);
  EXPECT_EQ(clux_diag_get_level(global_diag), CLUX_DIAG_ERROR);
  string_t *text = clux_diag_to_string((clux_diag_t *)global_diag, a);
  EXPECT_NE(strstr(string_get_data(text),
                   "module-level variable 'g' has a non-trivial type "
                   "(RAII); use a local variable or #dispose"),
            nullptr);
  delete_string(&text);
  const clux_diag_t *plain_diag = clux_context_get_diag(ctx, 1);
  EXPECT_EQ(clux_diag_get_level(plain_diag), CLUX_DIAG_ERROR);
  text = clux_diag_to_string((clux_diag_t *)plain_diag, a);
  EXPECT_NE(strstr(string_get_data(text),
                   "module-level variable 'h' has a non-trivial type "
                   "(RAII); use a local variable or #dispose"),
            nullptr);
  delete_string(&text);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §4.17（批 3 #420 改写）：cunion 成员禁 disposable（无 vtable，析构
   无法分派）。struct 纯化后 struct 不再携带钩子——disposable 谓词只
   绑定 class，cunion 的 class 值形态成员被 #414/#415 non-trivial 域
   门禁拒绝（见 test_sema_check.cpp cunion 系用例），trivial struct
   成员照常放行。本例改写为现行语义：纯数据 struct 成员在 cunion 中
   全管线零诊断。 */
TEST(SemaTest, RaiiRejectsCunionDisposableField) {
  const char *src = "struct Res {\n"
                    "  v: i32;\n"
                    "}\n"
                    "cunion U {\n"
                    "  r: Res;\n"
                    "  n: i32;\n"
                    "}\n";
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a, &p, src);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_FALSE(sema_has_error(sema));
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §1.3 三分法：'$' 为编译器保留（$ 前缀合成符号 / $ 中缀连接符）。
   用户声明名含 '$' 报 ERROR 并引导改名（报错后照常登记防级联）；
   物化实例名（List$i32 等）为编译器产物，豁免由既有泛型测试覆盖。 */
TEST(SemaTest, DollarReservedRejectsUserDeclaredNames) {
  const char *src = "var foo$bar: i32 = 1;\n"
                    "func f$x(): void { return; }\n"
                    "func g(): void { var y$z: i32 = 2; }\n";
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a, &p, src);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  EXPECT_TRUE(sema_has_error(sema));
  EXPECT_EQ(clux_context_diag_count(ctx), 3u);
  for (size_t idx = 0; idx < clux_context_diag_count(ctx); idx++) {
    const clux_diag_t *diag = clux_context_get_diag(ctx, idx);
    EXPECT_EQ(clux_diag_get_level(diag), CLUX_DIAG_ERROR);
    string_t *text = clux_diag_to_string((clux_diag_t *)diag, a);
    EXPECT_NE(strstr(string_get_data(text),
                     "contains '$', which is reserved for "
                     "compiler-generated symbols; rename without '$'"),
              nullptr);
    delete_string(&text);
  }
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §4.17.6 FFI 边界禁令（#424 统一 trivial，2026-12-05 裁决）：extern
   cfunc 形参/返回类型与 extern var 类型禁非平凡——C ABI 无法搬运 clux
   对象；诊断提示 *T 借用与 *void 通道。*Res 指针恒平凡放行（内部实现
   不禁止——包装函数体内操作非平凡走本地用例）。 */
TEST(SemaTest, RaiiFfiBoundaryRejectsNonTrivialTypes) {
  const char *src = "class Res {\n"
                    "  v: i32;\n"
                    "  func __dispose__(self: *Res): void { return; }\n"
                    "}\n"
                    "extern cfunc m::register_c(g: Res): void;\n"
                    "extern cfunc m::make_r(): Res;\n"
                    "extern cfunc m::ok(p: *Res): void;\n"
                    "extern cfunc m::ok_v(p: *void): void;\n"
                    "extern var m::g: Res;\n";
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a, &p, src);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  EXPECT_TRUE(sema_has_error(sema));
  EXPECT_EQ(clux_context_diag_count(ctx), 3u);
  for (size_t idx = 0; idx < 3u; idx++) {
    const clux_diag_t *diag = clux_context_get_diag(ctx, idx);
    EXPECT_EQ(clux_diag_get_level(diag), CLUX_DIAG_ERROR);
    string_t *text = clux_diag_to_string((clux_diag_t *)diag, a);
    EXPECT_NE(strstr(string_get_data(text),
                     "FFI boundary rejects non-trivial type 'Res': "
                     "C ABI cannot move clux objects; pass '*Res' or use "
                     "the '*void' channel instead"),
              nullptr);
    delete_string(&text);
  }
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §4.17.6 `*void`/`*T` 指针通道（#424）：指针恒平凡——cfunc 形参/返回
   与 extern var 用 *T 或 *void 全部合法，全管线零诊断。堆上 class 对象
   跨 FFI 边界的显式通道即此（白皮书 §4.17.6 malloc→as *T→手工钩子）。 */
TEST(SemaTest, RaiiFfiPointerChannelAllowsBorrowedNonTrivial) {
  const char *src = "class Res {\n"
                    "  v: i32;\n"
                    "  func __dispose__(self: *Res): void { return; }\n"
                    "}\n"
                    "extern cfunc m::register_c(g: *Res): void;\n"
                    "extern cfunc m::make_r(): *Res;\n"
                    "extern cfunc m::opaque(p: *void): void;\n"
                    "extern cfunc m::back(): *void;\n"
                    "extern var m::g: *Res;\n"
                    "extern var m::h: *void;\n";
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a, &p, src);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_FALSE(sema_has_error(sema));
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §4.17.6 内部实现不禁止（#424 裁决）：FFI 只是公开签名门禁——clux 侧
   包装函数体内构造/析构非平凡对象合法。包装层收发走 *Res。 */
TEST(SemaTest, RaiiFfiWrapperBodyAllowsNonTrivialOps) {
  const char *src =
      "class Res {\n"
      "  v: i32;\n"
      "  func __init__(self: *out Res, n: i32): void { self.v = n; "
      "return; }\n"
      "  func __dispose__(self: *Res): void { return; }\n"
      "}\n"
      "extern cfunc m::register_c(g: *Res): void;\n"
      "export func wrap(n: i32): void {\n"
      "  var r: Res = .Res{ n };\n"
      "  register_c(r.&);\n"
      "  return;\n"
      "}\n";
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a, &p, src);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_FALSE(sema_has_error(sema));
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

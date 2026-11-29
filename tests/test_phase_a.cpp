/* 语义期 phase_a 专属单测（US202611280001 T2，delta-design 2.2）。
   覆盖：comptime var 定义摘除 + 引用点折叠（数值/布尔/字符串/函数
   调用初值）/ 普通 var 引用报错语义保持 / 构造值不可字面量化报错 /
   无初值 comptime var 报错 / 折叠节点 synthetic 来源标记 / 定义
   摘除后 verify 边界契约（pass_verify(1) 无 comptime 残留）。
   文本→文本 golden 走 sema_golden.h（roundtrip 幂等内建）。 */
#include "sema_golden.h"

#include "core/location.h"
#include "parser/node_program.h"
#include "sema/verify.h"
#include <gtest/gtest.h>

/* ---- 折叠 golden（comptime var 求值 + 定义摘除 + 引用折叠） ---- */

TEST(PhaseAGoldenTest, FoldsNumericComptimeVar) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(
      &env, "comptime var x = 1 + 2;\nvar y = x;\n", "var y = 3i32;\n", 1);
  golden_env_destroy(&env);
}

TEST(PhaseAGoldenTest, FoldsBooleanComptimeVar) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "comptime var b = true;\nvar z = b;\nvar w = false;\n",
              "var z = true;\nvar w = false;\n",
              1);
  golden_env_destroy(&env);
}

TEST(PhaseAGoldenTest, FoldsStringComptimeVar) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(
      &env, "comptime var s = \"hi\";\nvar t = s;\n", "var t = \"hi\";\n", 1);
  golden_env_destroy(&env);
}

TEST(PhaseAGoldenTest, FoldsFuncCallComptimeVar) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "func two(): i32 { return 2; }\ncomptime var v = two();\n"
              "var w = v;\n",
              "func two(): i32 {\n  return 2;\n}\nvar w = 2i32;\n",
              1);
  golden_env_destroy(&env);
}

/* 后定义引用先定义：exec-1 作用域链承载源码序。 */
TEST(PhaseAGoldenTest, FoldsChainedComptimeVars) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "comptime var a = 2;\ncomptime var b = a * 3;\nvar c = b;\n",
              "var c = 6i32;\n",
              1);
  golden_env_destroy(&env);
}

/* 普通 var/函数体不折叠：名字不在常量表的原样保留。 */
TEST(PhaseAGoldenTest, KeepsNonComptimeNames) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "var keep = 1;\nfunc f(p: i32): i32 { return p; }\n",
              "var keep = 1;\nfunc f(p: i32): i32 {\n  return p;\n}\n",
              1);
  golden_env_destroy(&env);
}

/* ---- 错误通道（semantics 保持 + 语义期快速失败） ---- */

/* comptime 引用普通 var：未安装进 exec-1，报 undeclared（旧语义保持）。 */
TEST(PhaseAErrorTest, RejectsNormalVarReference) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p = create_parser(a, "e.clux", "var q = 1;\ncomptime var r = q;\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_run_upto(env.sema, ast, 1), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  EXPECT_GE(clux_context_diag_count(env.ctx), 1u);
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  EXPECT_NE(diag, nullptr);
  if (diag) {
    EXPECT_NE(strstr(string_get_data(diag), "q"), nullptr);
    delete_string(&diag);
  }
  delete_parser(&p); /* ast 已被失败路径消耗 */
  golden_env_destroy(&env);
}

/* 构造值不可字面量化：折叠点报 cannot fold。 */
TEST(PhaseAErrorTest, RejectsNonLiteralComptimeValue) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p = create_parser(
      a,
      "e.clux",
      "struct P { x: i32 }\ncomptime var p = P { x: 1 };\nvar u = p;\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_run_upto(env.sema, ast, 1), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  EXPECT_NE(diag, nullptr);
  if (diag) {
    EXPECT_NE(strstr(string_get_data(diag), "cannot fold"), nullptr);
    delete_string(&diag);
  }
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* 无初值 comptime var：语义期直接报错（旧 sema 同文案语义）。 */
TEST(PhaseAErrorTest, RejectsInitializerlessComptimeVar) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p = create_parser(a, "e.clux", "comptime var n;\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_run_upto(env.sema, ast, 1), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  EXPECT_NE(diag, nullptr);
  if (diag) {
    EXPECT_NE(strstr(string_get_data(diag), "initializer"), nullptr);
    delete_string(&diag);
  }
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* ---- 产物结构（synthetic 标记 + verify 契约 + 父指针） ---- */

/* 折叠产的字面量节点：synthetic 标记 + loc 区间指向 arena 文本
   （unparse 原文输出）+ parent 关联完整；同时全树无 comptime
   残留（pass 1 契约直接可验）。 */
static node_t *find_first_synthetic_literal(node_t *node) {
  if (!node) {
    return nullptr;
  }
  node_kind_t kind = node_get_kind(node);
  if ((kind == CLUX_NODE_LITERAL_NUMERIC || kind == CLUX_NODE_LITERAL_BOOLEAN ||
       kind == CLUX_NODE_LITERAL_STRING) &&
      location_is_synthetic(node_get_location(node))) {
    return node;
  }
  vec_t *children = node_get_children(node);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    node_t *hit =
        find_first_synthetic_literal((node_t *)vec_get(children, idx));
    if (hit) {
      return hit;
    }
  }
  return nullptr;
}

TEST(PhaseAProductTest, FoldedLiteralIsSyntheticAndContractClean) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p = create_parser(a, "p.clux", "comptime var x = 1;\nvar y = x;\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  node_t *out = pipeline_run_upto(env.sema, ast, 1);
  ASSERT_NE(out, nullptr);
  EXPECT_EQ(pass_verify(1, out), PASS_VERIFY_OK);  /* 无 comptime 残留 */
  EXPECT_EQ(program_node_get_stmt_count(out), 1u); /* 定义已摘除 */
  node_t *lit = find_first_synthetic_literal(out);
  ASSERT_NE(lit, nullptr) << "x 折叠点应为带 synthetic 标记的字面量";
  EXPECT_NE(node_get_parent(lit), nullptr);
  /* loc 区间文本可读（指向 arena 文本，unparse 原文输出通道）。 */
  const location_t *loc = node_get_location(lit);
  EXPECT_NE(loc->begin.offset, nullptr);
  EXPECT_GE(loc->end.offset, loc->begin.offset);
  delete_parser(&p); /* ast 已消耗、out 归 final arena */
  golden_env_destroy(&env);
}

/* 折叠期望：var y = 1i32;（数值字面量带类型后缀，render 算法） */
TEST(PhaseAProductTest, FoldedNumericHasTypeSuffix) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env, "comptime var x = 1;\nvar y = x;\n", "var y = 1i32;\n", 1);
  golden_env_destroy(&env);
}

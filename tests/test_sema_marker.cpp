/* sema 标记内建拦截单测（US202612180001 v2 D1，T1.2）。
   覆盖：[[#keep()]]/[[#name("...")]] 装饰器在 decorate 段求值前被拦截
   消费——标记落 FUNC_DECL 具名槽（ANNOTATION_KEEP/ORIG_NAME）+ 装饰器
   壳摘除（children 尾区截断回 FIRST_DECORATOR）；非标记装饰器不动。
   错误面（英文 diag）：非函数目标 / keep 带参 / name 非字符串字面量
   （零参/标识符/双参）/ 重复标记 ×2。槽位不进 unparse，落标断言直接
   遍历出树（run 到 "decorate" 层，产物归 sema arena 不逐节点释放）。 */
#include "sema_golden.h"

#include "core/error.h"
#include "core/location.h"
#include "parser/node.h"
#include "parser/node_builtin.h"
#include "parser/node_func_decl.h"
#include "parser/node_stmt_func.h"
#include <gtest/gtest.h>
#include <string.h>

namespace {

/* src → parse（零错误门禁）→ run 到 decorate 层。失败返回 nullptr
   （diag 或 parse 错误，调用方自行区分断言粒度）。 */
node_t *run_to_decorate(golden_env_t *env, const char *src) {
  parser_t *p = create_parser(env->a, "marker.clux", src);
  node_t *ast = parser_read_program(env->a, p);
  if (!ast || vec_get_size(parser_get_error(p)) != 0u) {
    delete_node(&ast);
    delete_parser(&p);
    return nullptr;
  }
  node_t *out = pipeline_onion_run(env->sema, ast, "decorate");
  delete_parser(&p); /* ast 已被链消耗；out 归 sema arena 不释放 */
  return out;
}

/* 递归找首个 STMT_FUNC。 */
node_t *find_stmt_func(node_t *node) {
  if (!node) {
    return nullptr;
  }
  if (node_get_kind(node) == CLUX_NODE_STMT_FUNC) {
    return node;
  }
  vec_t *children = node_get_children(node);
  for (size_t i = 0; i < vec_get_size(children); i++) {
    node_t *hit = find_stmt_func((node_t *)vec_get(children, i));
    if (hit) {
      return hit;
    }
  }
  return nullptr;
}

/* 首条 diag 文本（英文错误面断言用）。 */
std::string first_diag(golden_env_t *env) {
  string_t *diag = clux_diag_to_string(
      (clux_diag_t *)clux_context_get_diag(env->ctx, 0), env->a);
  if (!diag) {
    return "";
  }
  std::string text(string_get_data(diag));
  delete_string(&diag);
  return text;
}

} // namespace

/* ---- 落标面（标记消费 + 壳摘除） ---- */

TEST(MarkerBuiltinTest, KeepMarkerLandsInFuncDecl) {
  golden_env_t env;
  golden_env_create(&env);
  node_t *out =
      run_to_decorate(&env, "[[#keep()]] func f(): i32 { return 1; }\n");
  ASSERT_NE(out, nullptr);
  node_t *stmt = find_stmt_func(out);
  ASSERT_NE(stmt, nullptr);
  node_t *decl = stmt_func_node_get_func_decl(stmt);
  ASSERT_NE(decl, nullptr);
  node_t *keep = func_decl_node_get_annotation_keep(decl);
  ASSERT_NE(keep, nullptr);
  EXPECT_EQ(node_get_kind(keep), CLUX_NODE_EXPR_BUILTIN);
  EXPECT_EQ(func_decl_node_get_orig_name(decl), nullptr);
  /* 装饰器壳已消费：children 截断回固定槽位。 */
  EXPECT_EQ(vec_get_size(node_get_children(stmt)),
            (size_t)CLUX_STMT_FUNC_FIRST_DECORATOR);
  golden_env_destroy(&env);
}

TEST(MarkerBuiltinTest, NameMarkerLandsInFuncDecl) {
  golden_env_t env;
  golden_env_create(&env);
  node_t *out = run_to_decorate(
      &env, "[[#name(\"orig\")]] func f(): i32 { return 1; }\n");
  ASSERT_NE(out, nullptr);
  node_t *stmt = find_stmt_func(out);
  ASSERT_NE(stmt, nullptr);
  node_t *decl = stmt_func_node_get_func_decl(stmt);
  ASSERT_NE(decl, nullptr);
  node_t *orig = func_decl_node_get_orig_name(decl);
  ASSERT_NE(orig, nullptr);
  EXPECT_EQ(node_get_kind(orig), CLUX_NODE_LITERAL_STRING);
  EXPECT_TRUE(location_is(node_get_location(orig), "\"orig\""));
  EXPECT_EQ(func_decl_node_get_annotation_keep(decl), nullptr);
  EXPECT_EQ(vec_get_size(node_get_children(stmt)),
            (size_t)CLUX_STMT_FUNC_FIRST_DECORATOR);
  golden_env_destroy(&env);
}

TEST(MarkerBuiltinTest, BothMarkersCoexist) {
  golden_env_t env;
  golden_env_create(&env);
  node_t *out = run_to_decorate(
      &env, "[[#keep()]] [[#name(\"orig\")]] func f(): i32 { return 1; }\n");
  ASSERT_NE(out, nullptr);
  node_t *stmt = find_stmt_func(out);
  ASSERT_NE(stmt, nullptr);
  node_t *decl = stmt_func_node_get_func_decl(stmt);
  ASSERT_NE(decl, nullptr);
  EXPECT_NE(func_decl_node_get_annotation_keep(decl), nullptr);
  EXPECT_NE(func_decl_node_get_orig_name(decl), nullptr);
  EXPECT_EQ(vec_get_size(node_get_children(stmt)),
            (size_t)CLUX_STMT_FUNC_FIRST_DECORATOR);
  golden_env_destroy(&env);
}

/* 非标记函数装饰器不落标记槽：[[meta]] 经 install 层正常求值通道
   消费（壳截断回固定槽位），marker_builtin_kind 不误判为 keep/name
   ——标记两槽恒 NULL。装饰器须为可求值 comptime 函数应用
   （conformance/09 惯例）。 */
TEST(MarkerBuiltinTest, KeepsNonMarkerDecoratorUntouched) {
  golden_env_t env;
  golden_env_create(&env);
  node_t *out = run_to_decorate(
      &env,
      "comptime func meta(f: func() -> i32): func() -> i32 { return f; }\n"
      "[[meta]] func f(): i32 { return 1; }\n");
  ASSERT_NE(out, nullptr);
  node_t *stmt = find_stmt_func(out);
  ASSERT_NE(stmt, nullptr);
  node_t *decl = stmt_func_node_get_func_decl(stmt);
  ASSERT_NE(decl, nullptr);
  EXPECT_EQ(func_decl_node_get_annotation_keep(decl), nullptr);
  EXPECT_EQ(func_decl_node_get_orig_name(decl), nullptr);
  EXPECT_EQ(vec_get_size(node_get_children(stmt)),
            (size_t)CLUX_STMT_FUNC_FIRST_DECORATOR);
  golden_env_destroy(&env);
}

/* ---- 错误面（英文 diag + 快速失败） ---- */

TEST(MarkerBuiltinTest, RejectsMarkerOnNonFunctionTarget) {
  golden_env_t env;
  golden_env_create(&env);
  EXPECT_EQ(run_to_decorate(&env, "[[#keep()]] var x = 1;\n"), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  EXPECT_NE(first_diag(&env).find("applies to functions only"),
            std::string::npos);
  golden_env_destroy(&env);
}

TEST(MarkerBuiltinTest, RejectsNameMarkerOnNonFunctionTarget) {
  golden_env_t env;
  golden_env_create(&env);
  EXPECT_EQ(run_to_decorate(&env, "[[#name(\"x\")]] var y = 1;\n"), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  EXPECT_NE(first_diag(&env).find("applies to functions only"),
            std::string::npos);
  golden_env_destroy(&env);
}

TEST(MarkerBuiltinTest, RejectsKeepWithArguments) {
  golden_env_t env;
  golden_env_create(&env);
  EXPECT_EQ(run_to_decorate(&env, "[[#keep(1)]] func f(): i32 { return 1; }\n"),
            nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  EXPECT_NE(first_diag(&env).find("takes no arguments"), std::string::npos);
  golden_env_destroy(&env);
}

TEST(MarkerBuiltinTest, RejectsNamelessArgNameMarker) {
  golden_env_t env;
  golden_env_create(&env);
  EXPECT_EQ(run_to_decorate(&env, "[[#name()]] func f(): i32 { return 1; }\n"),
            nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  EXPECT_NE(
      first_diag(&env).find("requires exactly one string literal argument"),
      std::string::npos);
  golden_env_destroy(&env);
}

TEST(MarkerBuiltinTest, RejectsNonLiteralNameArgument) {
  golden_env_t env;
  golden_env_create(&env);
  EXPECT_EQ(
      run_to_decorate(&env, "[[#name(42)]] func f(): i32 { return 1; }\n"),
      nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  EXPECT_NE(
      first_diag(&env).find("requires exactly one string literal argument"),
      std::string::npos);
  golden_env_destroy(&env);
}

TEST(MarkerBuiltinTest, RejectsDuplicateKeepMarker) {
  golden_env_t env;
  golden_env_create(&env);
  EXPECT_EQ(run_to_decorate(
                &env, "[[#keep()]] [[#keep()]] func f(): i32 { return 1; }\n"),
            nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  EXPECT_NE(first_diag(&env).find("duplicate '#keep()'"), std::string::npos);
  golden_env_destroy(&env);
}

TEST(MarkerBuiltinTest, RejectsDuplicateNameMarker) {
  golden_env_t env;
  golden_env_create(&env);
  EXPECT_EQ(
      run_to_decorate(
          &env,
          "[[#name(\"a\")]] [[#name(\"b\")]] func f(): i32 { return 1; }\n"),
      nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  EXPECT_NE(first_diag(&env).find("duplicate '#name()'"), std::string::npos);
  golden_env_destroy(&env);
}

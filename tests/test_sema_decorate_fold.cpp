/* 装饰器 C 通道白盒单测（US202612190001 D1，T0/T1.3）。
   覆盖三面：
   - 模块级被饰 var 折叠收窄：decorate 层材质化 CALL 后经 exec-1 invoke
     链求值最终值 → solidify_render_literal 收窄 VALUE 槽为字面量
     （[[twice]] var x = 21 → VALUE = 字面量 42）；
   - 局部 var 装饰器不收窄：函数体内 CALL 合法（运行期表达式渲染），
     维持材质化形态零变动；
   - 收窄失败报错：模块级被饰初始化器折叠结果不可字面量化（func 值
     包装）→ ERROR diag 英文报错（含变量名与「编译期常量」引导）。
   探针形态断言直接遍历出树（run 到 "decorate" 层，产物归 sema arena，
   经 pipeline.c 入口承载 arena 注记由调用方 delete_node 消耗）。 */
#include "sema_golden.h"

#include "core/location.h"
#include "parser/node.h"
#include "parser/node_call.h"
#include "parser/node_stmt_var.h"
#include <gtest/gtest.h>
#include <string.h>

namespace {

/* src → parse（零错误门禁）→ run 到 decorate 层。失败返回 nullptr。 */
node_t *run_to_decorate(golden_env_t *env, const char *src) {
  parser_t *p = create_parser(env->a, "decorate_fold.clux", src);
  node_t *ast = parser_read_program(env->a, p);
  if (!ast || vec_get_size(parser_get_error(p)) != 0u) {
    delete_node(&ast);
    delete_parser(&p);
    return nullptr;
  }
  node_t *out = pipeline_onion_run(env->sema, ast, "decorate");
  delete_parser(&p); /* ast 已被链消耗 */
  return out;
}

/* 递归找源码名文本匹配的 STMT_VAR。 */
node_t *
find_stmt_var_by_name(golden_env_t *env, node_t *node, const char *name_text) {
  if (!node) {
    return nullptr;
  }
  if (node_get_kind(node) == CLUX_NODE_STMT_VAR) {
    node_t *name = stmt_var_node_get_name(node);
    if (name && location_is(node_get_location(name), name_text)) {
      return node;
    }
  }
  vec_t *children = node_get_children(node);
  for (size_t i = 0; i < vec_get_size(children); i++) {
    node_t *hit =
        find_stmt_var_by_name(env, (node_t *)vec_get(children, i), name_text);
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

const char *kTwiceSrc = "comptime func twice(n: i32): i32 {\n"
                        "    return n * 2;\n"
                        "}\n"
                        "[[twice]] var decorated_var: i32 = 21;\n";

} // namespace

/* ---- T0/面 1：模块级被饰 var 折叠收窄（D1 终态） ---- */

TEST(DecorateFoldTest, ModuleLevelDecoratedVarFoldsToLiteral) {
  golden_env_t env;
  golden_env_create(&env);
  node_t *out = run_to_decorate(&env, kTwiceSrc);
  ASSERT_NE(out, nullptr);
  node_t *var = find_stmt_var_by_name(&env, out, "decorated_var");
  ASSERT_NE(var, nullptr);
  /* 装饰器壳全消费：children 截断回固定槽位。 */
  EXPECT_EQ(vec_get_size(node_get_children(var)),
            (size_t)CLUX_STMT_VAR_FIRST_DECORATOR);
  /* D1 折叠收窄：VALUE 槽 = 字面量 42（不再是 synthetic CALL）。 */
  node_t *value = stmt_var_node_get_value(var);
  ASSERT_NE(value, nullptr);
  EXPECT_EQ(node_get_kind(value), CLUX_NODE_LITERAL_NUMERIC);
  /* solidify_render_int 带类型后缀（"42i32"）。 */
  EXPECT_TRUE(location_is(node_get_location(value), "42i32"));
  delete_node(&out);
  golden_env_destroy(&env);
}

/* ---- 面 2：局部 var 装饰器不收窄（材质化 CALL 形态零变动） ---- */

TEST(DecorateFoldTest, LocalDecoratedVarKeepsMaterializedCall) {
  golden_env_t env;
  golden_env_create(&env);
  node_t *out = run_to_decorate(&env,
                                "comptime func twice(n: i32): i32 {\n"
                                "    return n * 2;\n"
                                "}\n"
                                "func f(): i32 {\n"
                                "    [[twice]] var local_var: i32 = 21;\n"
                                "    return local_var;\n"
                                "}\n");
  ASSERT_NE(out, nullptr);
  node_t *var = find_stmt_var_by_name(&env, out, "local_var");
  ASSERT_NE(var, nullptr);
  EXPECT_EQ(vec_get_size(node_get_children(var)),
            (size_t)CLUX_STMT_VAR_FIRST_DECORATOR);
  /* 函数体内 CALL 合法：维持材质化形态（VALUE = CALL(callee, 21)）。 */
  node_t *value = stmt_var_node_get_value(var);
  ASSERT_NE(value, nullptr);
  EXPECT_EQ(node_get_kind(value), CLUX_NODE_EXPR_CALL);
  node_t *callee = call_node_get_callee(value);
  ASSERT_NE(callee, nullptr);
  EXPECT_TRUE(location_is(node_get_location(callee), "twice"));
  EXPECT_EQ(call_node_get_arg_count(value), (size_t)1);
  EXPECT_TRUE(
      location_is(node_get_location(call_node_get_arg(value, 0)), "21"));
  delete_node(&out);
  golden_env_destroy(&env);
}

/* ---- 面 3：模块级收窄失败 → ERROR diag（英文，含变量名） ---- */

TEST(DecorateFoldTest, ModuleLevelNonFoldableInitializerRejects) {
  golden_env_t env;
  golden_env_create(&env);
  /* 装饰器返回闭包：折叠结果为 func 值，不可字面量化。 */
  node_t *out = run_to_decorate(&env,
                                "comptime func wrap(v: i32): func() -> i32 {\n"
                                "    return func(): i32 { return v; };\n"
                                "}\n"
                                "[[wrap]] var fn_val = 21;\n");
  EXPECT_EQ(out, nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  std::string text = first_diag(&env);
  EXPECT_NE(text.find("fn_val"), std::string::npos)
      << "诊断须含被饰变量名: " << text;
  EXPECT_NE(text.find("compile-time constant"), std::string::npos)
      << "诊断须含编译期常量引导: " << text;
  golden_env_destroy(&env);
}

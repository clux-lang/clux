/* reach 层白盒单测（US202612180001 v2 D5，T2.3）。
   四面 golden：警告面（未引用手写函数恰 1 warning + 1 note、orig 名、
   has_error false、unused_funcs 报根登记）/ keep 面（[[#keep()]] 及其
   引用闭包零警告）/ 级联面（A 仅被死 B 引用只报 B；死互递归按源码序
   取首个；死自递归算根）/ 只读面（classdown 截断 vs reach 截断 unparse
   零 diff）。带错免检：ERROR 存在时 WARNING 数为 0。
   产物树归 sema arena 不逐节点释放；诊断断言走 clux_diag_to_string
   文本包含。 */
#include "sema_golden.h"

#include "core/location.h"
#include "parser/node.h"
#include "parser/node_func_decl.h"
#include <gtest/gtest.h>
#include <string.h>

namespace {

/* src → parse（零错误门禁）→ run 到指定层。
   失败返回 nullptr（diag 或 parse 错误，调用方按断言粒度区分）。 */
node_t *run_to_layer(golden_env_t *env, const char *src, const char *layer) {
  parser_t *p = create_parser(env->a, "reach.clux", src);
  node_t *ast = parser_read_program(env->a, p);
  if (!ast || vec_get_size(parser_get_error(p)) != 0u) {
    delete_node(&ast);
    delete_parser(&p);
    return nullptr;
  }
  node_t *out = pipeline_onion_run(env->sema, ast, layer);
  delete_parser(&p); /* ast 已被链消耗；out 归 sema arena 不释放 */
  return out;
}

node_t *run_to_reach(golden_env_t *env, const char *src) {
  return run_to_layer(env, src, "reach");
}

/* 递归找 orig 名为指定源码文本的 FUNC_DECL（install 自动附着 orig
   为源码名裸文本叶）。 */
node_t *find_func_decl_by_orig(node_t *node, const char *orig_text) {
  if (!node) {
    return nullptr;
  }
  if (node_get_kind(node) == CLUX_NODE_EXPR_FUNC_DECL) {
    node_t *orig = func_decl_node_get_orig_name(node);
    if (orig && location_is(node_get_location(orig), orig_text)) {
      return node;
    }
  }
  vec_t *children = node_get_children(node);
  for (size_t i = 0; i < vec_get_size(children); i++) {
    node_t *hit =
        find_func_decl_by_orig((node_t *)vec_get(children, i), orig_text);
    if (hit) {
      return hit;
    }
  }
  return nullptr;
}

/* 指定级别诊断计数。 */
size_t count_diags(golden_env_t *env, clux_diag_level_t level) {
  size_t count = 0;
  size_t total = clux_context_diag_count(env->ctx);
  for (size_t i = 0; i < total; i++) {
    if (clux_diag_get_level(
            (clux_diag_t *)clux_context_get_diag(env->ctx, i)) == level) {
      count++;
    }
  }
  return count;
}

/* 第 idx 条指定级别诊断文本。 */
std::string
diag_text_at(golden_env_t *env, clux_diag_level_t level, size_t idx) {
  size_t seen = 0;
  size_t total = clux_context_diag_count(env->ctx);
  for (size_t i = 0; i < total; i++) {
    clux_diag_t *diag = (clux_diag_t *)clux_context_get_diag(env->ctx, i);
    if (clux_diag_get_level(diag) != level) {
      continue;
    }
    if (seen == idx) {
      string_t *text = clux_diag_to_string(diag, env->a);
      std::string result(text ? string_get_data(text) : "");
      delete_string(&text);
      return result;
    }
    seen++;
  }
  return "";
}

} // namespace

/* ---- 警告面：未引用未 keep 手写函数恰一条 warning + note ---- */

TEST(PassReachTest, WarnsOnUnusedFuncWithOrigName) {
  golden_env_t env;
  golden_env_create(&env);
  node_t *out =
      run_to_reach(&env,
                   "func f(): i32 { return 1; }\n"
                   "func g(): i32 { return 2; }\n"
                   "export func main(args: []str): i32 { return f(); }\n");
  ASSERT_NE(out, nullptr);
  EXPECT_FALSE(clux_context_diag_has_error(env.ctx));
  ASSERT_EQ(count_diags(&env, CLUX_DIAG_WARNING), 1u);
  ASSERT_EQ(count_diags(&env, CLUX_DIAG_NOTE), 1u);
  EXPECT_NE(diag_text_at(&env, CLUX_DIAG_WARNING, 0).find("'g'"),
            std::string::npos);
  EXPECT_NE(diag_text_at(&env, CLUX_DIAG_WARNING, 0).find("is never used"),
            std::string::npos);
  EXPECT_NE(diag_text_at(&env, CLUX_DIAG_NOTE, 0).find("[[#keep()]]"),
            std::string::npos);
  /* 报根登记：unused_funcs 恰一条且与出树 g 的 FUNC_DECL 同指针。 */
  ASSERT_EQ(vec_get_size(env.sema->unused_funcs), 1u);
  node_t *decl = find_func_decl_by_orig(out, "g");
  ASSERT_NE(decl, nullptr);
  EXPECT_EQ((node_t *)vec_get(env.sema->unused_funcs, 0), decl);
  golden_env_destroy(&env);
}

/* ---- keep 面：[[#keep()]] 及其引用闭包零警告 ---- */

TEST(PassReachTest, KeepExemptsFuncAndClosure) {
  golden_env_t env;
  golden_env_create(&env);
  node_t *out = run_to_reach(&env,
                             "[[#keep()]] func f(): i32 { return g(); }\n"
                             "func g(): i32 { return 2; }\n"
                             "[[#keep()]] func k(): i32 { return 9; }\n");
  ASSERT_NE(out, nullptr);
  EXPECT_FALSE(clux_context_diag_has_error(env.ctx));
  EXPECT_EQ(count_diags(&env, CLUX_DIAG_WARNING), 0u);
  EXPECT_EQ(vec_get_size(env.sema->unused_funcs), 0u);
  golden_env_destroy(&env);
}

/* ---- 级联面：A 仅被死 B 引用只报 B ---- */

TEST(PassReachTest, CascadeReportsRootOnly) {
  golden_env_t env;
  golden_env_create(&env);
  node_t *out =
      run_to_reach(&env,
                   "func f(): i32 { return 1; }\n"
                   "func b(): i32 { return a(); }\n"
                   "func a(): i32 { return 2; }\n"
                   "export func main(args: []str): i32 { return f(); }\n");
  ASSERT_NE(out, nullptr);
  ASSERT_EQ(count_diags(&env, CLUX_DIAG_WARNING), 1u);
  const std::string warning = diag_text_at(&env, CLUX_DIAG_WARNING, 0);
  EXPECT_NE(warning.find("'b'"), std::string::npos);
  EXPECT_EQ(warning.find("'a'"), std::string::npos);
  ASSERT_EQ(vec_get_size(env.sema->unused_funcs), 1u);
  node_t *decl = find_func_decl_by_orig(out, "b");
  ASSERT_NE(decl, nullptr);
  EXPECT_EQ((node_t *)vec_get(env.sema->unused_funcs, 0), decl);
  golden_env_destroy(&env);
}

/* ---- 级联面：死互递归环报源码序首个 ---- */

TEST(PassReachTest, DeadMutualRecursionReportsSourceOrderFirst) {
  golden_env_t env;
  golden_env_create(&env);
  node_t *out =
      run_to_reach(&env,
                   "func f(): i32 { return 1; }\n"
                   "func p(): i32 { return q(); }\n"
                   "func q(): i32 { return p(); }\n"
                   "export func main(args: []str): i32 { return f(); }\n");
  ASSERT_NE(out, nullptr);
  ASSERT_EQ(count_diags(&env, CLUX_DIAG_WARNING), 1u);
  const std::string warning = diag_text_at(&env, CLUX_DIAG_WARNING, 0);
  EXPECT_NE(warning.find("'p'"), std::string::npos);
  EXPECT_EQ(warning.find("'q'"), std::string::npos);
  golden_env_destroy(&env);
}

/* ---- 级联面：死自递归（自环）算根 ---- */

TEST(PassReachTest, DeadSelfRecursionIsRoot) {
  golden_env_t env;
  golden_env_create(&env);
  node_t *out =
      run_to_reach(&env,
                   "func s(): i32 { return s(); }\n"
                   "export func main(args: []str): i32 { return 0; }\n");
  ASSERT_NE(out, nullptr);
  ASSERT_EQ(count_diags(&env, CLUX_DIAG_WARNING), 1u);
  EXPECT_NE(diag_text_at(&env, CLUX_DIAG_WARNING, 0).find("'s'"),
            std::string::npos);
  golden_env_destroy(&env);
}

/* ---- 只读面：classdown 截断 vs reach 截断 unparse 零 diff ---- */

TEST(PassReachTest, ReachLeavesTreeStructureUnchanged) {
  const char *src = "func f(): i32 { return 1; }\n"
                    "func g(): i32 { return 2; }\n"
                    "export func main(args: []str): i32 { return f(); }\n";
  golden_env_t env_a;
  golden_env_create(&env_a);
  node_t *before = run_to_layer(&env_a, src, "classdown");
  ASSERT_NE(before, nullptr);
  string_t *text_a = node_unparse(before, env_a.a, nullptr);
  ASSERT_NE(text_a, nullptr);

  golden_env_t env_b;
  golden_env_create(&env_b);
  node_t *after = run_to_reach(&env_b, src);
  ASSERT_NE(after, nullptr);
  string_t *text_b = node_unparse(after, env_b.a, nullptr);
  ASSERT_NE(text_b, nullptr);

  EXPECT_STREQ(string_get_data(text_b), string_get_data(text_a));
  delete_string(&text_b);
  delete_string(&text_a);
  golden_env_destroy(&env_b);
  golden_env_destroy(&env_a);
}

/* ---- 带错免检：ERROR 存在时 WARNING 数为 0 ---- */

TEST(PassReachTest, ErrorGateSuppressesWarnings) {
  golden_env_t env;
  golden_env_create(&env);
  /* [[#keep()]] var 报 ERROR "applies to functions only"（T1.2 错误面），
     reach 带错门 identity 直通——不产生 WARNING/NOTE。 */
  run_to_reach(&env, "[[#keep()]] var x = 1;\n");
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  EXPECT_EQ(count_diags(&env, CLUX_DIAG_WARNING), 0u);
  EXPECT_EQ(count_diags(&env, CLUX_DIAG_NOTE), 0u);
  golden_env_destroy(&env);
}

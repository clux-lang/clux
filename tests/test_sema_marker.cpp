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
#include "parser/node_func_param.h"
#include "parser/node_stmt_func.h"
#include <gtest/gtest.h>
#include <string.h>

namespace {

/* src → parse（零错误门禁）→ run 到指定层。失败返回 nullptr
   （diag 或 parse 错误，调用方自行区分断言粒度）。 */
node_t *run_to_layer(golden_env_t *env, const char *src, const char *layer) {
  parser_t *p = create_parser(env->a, "marker.clux", src);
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

node_t *run_to_decorate(golden_env_t *env, const char *src) {
  return run_to_layer(env, src, "decorate");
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

/* 递归找 orig 名为指定源码文本的 FUNC_DECL。 */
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

/* 递归找声明 orig 名为指定源码文本的 STMT_FUNC。 */
node_t *find_stmt_func_by_orig(node_t *node, const char *orig_text) {
  if (!node) {
    return nullptr;
  }
  if (node_get_kind(node) == CLUX_NODE_STMT_FUNC) {
    node_t *decl = stmt_func_node_get_func_decl(node);
    node_t *orig = decl ? func_decl_node_get_orig_name(decl) : nullptr;
    if (orig && location_is(node_get_location(orig), orig_text)) {
      return node;
    }
  }
  vec_t *children = node_get_children(node);
  for (size_t i = 0; i < vec_get_size(children); i++) {
    node_t *hit =
        find_stmt_func_by_orig((node_t *)vec_get(children, i), orig_text);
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
  /* T1.3：无显式 #name → install sweep 自动附源码名 "f"。 */
  node_t *orig = func_decl_node_get_orig_name(decl);
  ASSERT_NE(orig, nullptr);
  EXPECT_TRUE(location_is(node_get_location(orig), "f"));
  /* 装饰器壳已消费：children 截断回固定槽位。 */
  EXPECT_EQ(vec_get_size(node_get_children(stmt)),
            (size_t)CLUX_STMT_FUNC_FIRST_DECORATOR);
  /* decorate 截断产物仍是 parser 树（未过 solidify，不归块表）：
     归调用方 delete_node 消耗（pipeline.c 入口承载 arena 注记）。 */
  delete_node(&out);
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
  /* decorate 截断产物归调用方消耗（同 KeepMarkerLandsInFuncDecl 注）。 */
  delete_node(&out);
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
  delete_node(&out); /* decorate 截断产物归调用方消耗 */
  golden_env_destroy(&env);
}

/* 非标记函数装饰器不落标记槽：[[meta]] 经 install 层 exec 求值通道
   消费（只消费语义不动树——decorate.c 头注：func 级声明装饰器不动树，
   切换批收编），marker_builtin_kind 不误判为 keep/name——标记槽恒不落。
   装饰器须为可求值 comptime 函数应用（conformance/09 惯例）。 */
TEST(MarkerBuiltinTest, KeepsNonMarkerDecoratorUntouched) {
  golden_env_t env;
  golden_env_create(&env);
  node_t *out = run_to_decorate(
      &env,
      "comptime func meta(f: func() -> i32): func() -> i32 { return f; }\n"
      "[[meta]] func f(): i32 { return 1; }\n");
  ASSERT_NE(out, nullptr);
  /* 按名定位 f：源码序首个 STMT_FUNC 是 comptime func meta。 */
  node_t *stmt = find_stmt_func_by_orig(out, "f");
  ASSERT_NE(stmt, nullptr);
  node_t *decl = stmt_func_node_get_func_decl(stmt);
  ASSERT_NE(decl, nullptr);
  EXPECT_EQ(func_decl_node_get_annotation_keep(decl), nullptr);
  /* T1.3：非标记函数同样自动附源码名。 */
  node_t *orig = func_decl_node_get_orig_name(decl);
  ASSERT_NE(orig, nullptr);
  EXPECT_TRUE(location_is(node_get_location(orig), "f"));
  /* 非标记装饰器壳不摘除（children = FIRST_DECORATOR + 1），与标记壳
     截断回固定槽位形成对照。 */
  EXPECT_EQ(vec_get_size(node_get_children(stmt)),
            (size_t)CLUX_STMT_FUNC_FIRST_DECORATOR + 1);
  delete_node(&out); /* decorate 截断产物归调用方消耗 */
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

/* ---- T1.3：orig 名自动附着 + pub/入口 keep 打标（US202612180001 v2
   D3/D4）---- */

/* 普通私有函数：自动附源码名（synthetic 标记），不打 keep。 */
TEST(MarkerBuiltinTest, AutoAttachesOrigSourceName) {
  golden_env_t env;
  golden_env_create(&env);
  node_t *out = run_to_decorate(&env, "func f(): i32 { return 1; }\n");
  ASSERT_NE(out, nullptr);
  node_t *decl = find_func_decl_by_orig(out, "f");
  ASSERT_NE(decl, nullptr);
  node_t *orig = func_decl_node_get_orig_name(decl);
  EXPECT_EQ(node_get_kind(orig), CLUX_NODE_LITERAL_STRING);
  EXPECT_TRUE(location_is_synthetic(node_get_location(orig)));
  EXPECT_EQ(func_decl_node_get_annotation_keep(decl), nullptr);
  delete_node(&out); /* decorate 截断产物归调用方消耗 */
  golden_env_destroy(&env);
}

/* main 入口协议函数：keep 自动打标（D4 表 #2）+ orig 附着。 */
TEST(MarkerBuiltinTest, MainEntryFuncGetsKeep) {
  golden_env_t env;
  golden_env_create(&env);
  node_t *out = run_to_decorate(&env, "func main(): i32 { return 0; }\n");
  ASSERT_NE(out, nullptr);
  node_t *decl = find_func_decl_by_orig(out, "main");
  ASSERT_NE(decl, nullptr);
  node_t *keep = func_decl_node_get_annotation_keep(decl);
  ASSERT_NE(keep, nullptr);
  EXPECT_EQ(node_get_kind(keep), CLUX_NODE_EXPR_BUILTIN);
  EXPECT_TRUE(location_is_synthetic(node_get_location(keep)));
  delete_node(&out); /* decorate 截断产物归调用方消耗 */
  golden_env_destroy(&env);
}

/* export 函数：keep 自动打标（D4 表 #1，导出即公开可达）。 */
TEST(MarkerBuiltinTest, ExportFuncGetsKeep) {
  golden_env_t env;
  golden_env_create(&env);
  node_t *out = run_to_decorate(&env, "export func f(): i32 { return 1; }\n");
  ASSERT_NE(out, nullptr);
  node_t *decl = find_func_decl_by_orig(out, "f");
  ASSERT_NE(decl, nullptr);
  EXPECT_NE(func_decl_node_get_annotation_keep(decl), nullptr);
  delete_node(&out); /* decorate 截断产物归调用方消耗 */
  golden_env_destroy(&env);
}

/* pub class 成员函数打 keep，私有成员函数不打（成员面 D4 表 #1）。 */
TEST(MarkerBuiltinTest, PubClassMemberFuncGetsKeep) {
  golden_env_t env;
  golden_env_create(&env);
  node_t *out = run_to_decorate(&env,
                                "class C {\n"
                                "  pub func m(): i32 { return 1; }\n"
                                "  func n(): i32 { return 2; }\n"
                                "}\n");
  ASSERT_NE(out, nullptr);
  node_t *pub = find_func_decl_by_orig(out, "m");
  ASSERT_NE(pub, nullptr);
  EXPECT_NE(func_decl_node_get_annotation_keep(pub), nullptr);
  node_t *priv = find_func_decl_by_orig(out, "n");
  ASSERT_NE(priv, nullptr);
  EXPECT_EQ(func_decl_node_get_annotation_keep(priv), nullptr);
  delete_node(&out); /* decorate 截断产物归调用方消耗 */
  golden_env_destroy(&env);
}

/* mangling 前后 orig 保留（tasks T1.3 验收）：install 段自动附着后经
   closure 退化（标记槽传播）与 lift 挂载——名叶换 $f$N 内部 id
   （fixpoint 协议），orig 仍是源码名 "inner"。 */
TEST(MarkerBuiltinTest, OrigSurvivesLiftMangling) {
  golden_env_t env;
  golden_env_create(&env);
  node_t *out = run_to_layer(&env,
                             "func main(): i32 {\n"
                             "  func inner(): i32 { return 1; }\n"
                             "  return inner();\n"
                             "}\n",
                             "lift");
  ASSERT_NE(out, nullptr);
  node_t *decl = find_func_decl_by_orig(out, "inner");
  ASSERT_NE(decl, nullptr);
  node_t *name = func_decl_node_get_name(decl);
  ASSERT_NE(name, nullptr);
  char *mangled = location_get(node_get_location(name), env.a);
  ASSERT_NE(mangled, nullptr);
  EXPECT_EQ(strncmp(mangled, "$f$", 3), 0) << "名叶已换内部 id: " << mangled;
  allocator_free(env.a, (void **)&mangled);
  golden_env_destroy(&env);
}

/* ---- T1.4：合成点打标清单接线（D4 核对表，六面验收）----
   run 到 classdown（表位 17，全合成层之后）：六面标记在终态树不丢。 */

/* 递归找 orig 名文本以指定前缀开头的 FUNC_DECL（$defer$N / $copy$T 等
   合成名尾缀免依赖，前缀即语义锚）。 */
node_t *find_func_decl_by_orig_prefix(golden_env_t *env,
                                      node_t *node,
                                      const char *prefix) {
  if (!node) {
    return nullptr;
  }
  if (node_get_kind(node) == CLUX_NODE_EXPR_FUNC_DECL) {
    node_t *orig = func_decl_node_get_orig_name(node);
    if (orig) {
      char *text = location_get(node_get_location(orig), env->a);
      if (text) {
        size_t len = strlen(prefix);
        int hit = strncmp(text, prefix, len) == 0;
        allocator_free(env->a, (void **)&text);
        if (hit) {
          return node;
        }
      }
    }
  }
  vec_t *children = node_get_children(node);
  for (size_t i = 0; i < vec_get_size(children); i++) {
    node_t *hit = find_func_decl_by_orig_prefix(
        env, (node_t *)vec_get(children, i), prefix);
    if (hit) {
      return hit;
    }
  }
  return nullptr;
}

/* 递归找闭包退化物（首参 $env 的 FUNC_DECL——closure 协议键）。 */
node_t *find_closure_callee_func_decl(node_t *node) {
  if (!node) {
    return nullptr;
  }
  if (node_get_kind(node) == CLUX_NODE_EXPR_FUNC_DECL) {
    node_t *params = func_decl_node_get_params(node);
    node_t *param0 = params && func_params_node_get_param_count(params) > 0
                         ? func_params_node_get_param(params, 0)
                         : nullptr;
    node_t *pname = param0 ? func_param_node_get_name(param0) : nullptr;
    if (pname && location_is(node_get_location(pname), "$env")) {
      return node;
    }
  }
  vec_t *children = node_get_children(node);
  for (size_t i = 0; i < vec_get_size(children); i++) {
    node_t *hit = find_closure_callee_func_decl((node_t *)vec_get(children, i));
    if (hit) {
      return hit;
    }
  }
  return nullptr;
}

/* 面 1（D4 #1）：export 函数 keep 到 classdown 不丢。 */
TEST(MarkerBuiltinTest, ExportFuncKeepSurvivesToClassdown) {
  golden_env_t env;
  golden_env_create(&env);
  node_t *out =
      run_to_layer(&env, "export func f(): i32 { return 1; }\n", "classdown");
  ASSERT_NE(out, nullptr);
  node_t *hit = find_func_decl_by_orig_prefix(&env, out, "f");
  ASSERT_NE(hit, nullptr);
  EXPECT_NE(func_decl_node_get_annotation_keep(hit), nullptr);
  golden_env_destroy(&env);
}

/* 面 2（D4 #2）：main 入口函数 keep 到 classdown 不丢。 */
TEST(MarkerBuiltinTest, MainEntryKeepSurvivesToClassdown) {
  golden_env_t env;
  golden_env_create(&env);
  node_t *out =
      run_to_layer(&env, "func main(): i32 { return 0; }\n", "classdown");
  ASSERT_NE(out, nullptr);
  node_t *hit = find_func_decl_by_orig_prefix(&env, out, "main");
  ASSERT_NE(hit, nullptr);
  EXPECT_NE(func_decl_node_get_annotation_keep(hit), nullptr);
  golden_env_destroy(&env);
}

/* 面 3（D4 #3）：classhook 合成钩子 + 显式用户钩子 keep 到 classdown。
   零显式钩子 class 触发四钩子合成（合成面）；仅显式 __dispose__ 触发
   显式分支打标（显式面——私有成员 sweep 不打，由 classhook 层补）。 */
TEST(MarkerBuiltinTest, ClasshookSynthAndExplicitKeepSurviveToClassdown) {
  golden_env_t env;
  golden_env_create(&env);
  node_t *out = run_to_layer(&env, "class C {\n  v: i32;\n}\n", "classdown");
  ASSERT_NE(out, nullptr);
  node_t *init = find_func_decl_by_orig_prefix(&env, out, "__init__");
  ASSERT_NE(init, nullptr) << "合成 __init__ 缺失";
  EXPECT_NE(func_decl_node_get_annotation_keep(init), nullptr);
  node_t *dispose = find_func_decl_by_orig_prefix(&env, out, "__dispose__");
  ASSERT_NE(dispose, nullptr) << "合成 __dispose__ 缺失";
  EXPECT_NE(func_decl_node_get_annotation_keep(dispose), nullptr);
  golden_env_destroy(&env);

  golden_env_create(&env);
  out = run_to_layer(&env,
                     "class C {\n"
                     "  func __dispose__(self: *C): void { return; }\n"
                     "}\n",
                     "classdown");
  ASSERT_NE(out, nullptr);
  node_t *explicit_hook =
      find_func_decl_by_orig_prefix(&env, out, "__dispose__");
  ASSERT_NE(explicit_hook, nullptr) << "显式 __dispose__ 缺失";
  EXPECT_NE(func_decl_node_get_annotation_keep(explicit_hook), nullptr);
  golden_env_destroy(&env);
}

/* 面 4（D4 #4）：defer 合成体 keep+orig 到 classdown（orig = 语义合成名
   $defer$N，lift 换内部 id 后仍保留）。 */
TEST(MarkerBuiltinTest, DeferSynthKeepSurvivesToClassdown) {
  golden_env_t env;
  golden_env_create(&env);
  node_t *out = run_to_layer(&env,
                             "func f(): void {\n"
                             "  defer { var a = 1; }\n"
                             "  return;\n"
                             "}\n",
                             "classdown");
  ASSERT_NE(out, nullptr);
  node_t *defer_fn = find_func_decl_by_orig_prefix(&env, out, "$defer");
  ASSERT_NE(defer_fn, nullptr) << "defer 合成体缺失或 orig 未附";
  EXPECT_NE(func_decl_node_get_annotation_keep(defer_fn), nullptr);
  golden_env_destroy(&env);
}

/* 面 5（D4 #5）：$copy$S/$assign$S/$dispose$S 生命周期合成体 keep+orig
   经 lifecycle 合成 + hoist 克隆产出（触发源同 test_raii #438 非平凡
   struct 场景）。注：不跑到 classdown——flowcheck 对 N5 合成体
   `self.c.&` 转传 *out 履约形态的 DFA 判定有独立缺口（与本批标记无
   关），归 T2 引用形态调研一并归因；标记经 hoist 层克隆传播仍在。 */
TEST(MarkerBuiltinTest, LifecycleSynthKeepSurvivesLiftAndHoist) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "class C {\n"
                    "  v: i32;\n"
                    "  func __init_copy__(self: *out C, o: *C): void {\n"
                    "    self.v = o.v;\n"
                    "    return;\n"
                    "  }\n"
                    "  func __assign__(self: *C, o: *C): void {\n"
                    "    self.v = o.v;\n"
                    "    return;\n"
                    "  }\n"
                    "  func __dispose__(self: *C): void { return; }\n"
                    "}\n"
                    "struct S {\n"
                    "  c: C;\n"
                    "  n: i32;\n"
                    "}\n"
                    "func f(a: S, b: S): void {\n"
                    "  var x: S = a;\n"
                    "  x = b;\n"
                    "  return;\n"
                    "}\n";
  node_t *out = run_to_layer(&env, src, "hoist");
  ASSERT_NE(out, nullptr);
  node_t *copy_fn = find_func_decl_by_orig_prefix(&env, out, "$copy$");
  ASSERT_NE(copy_fn, nullptr) << "$copy 合成体缺失或 orig 未附";
  EXPECT_NE(func_decl_node_get_annotation_keep(copy_fn), nullptr);
  node_t *assign_fn = find_func_decl_by_orig_prefix(&env, out, "$assign$");
  ASSERT_NE(assign_fn, nullptr) << "$assign 合成体缺失或 orig 未附";
  EXPECT_NE(func_decl_node_get_annotation_keep(assign_fn), nullptr);
  node_t *dispose_fn = find_func_decl_by_orig_prefix(&env, out, "$dispose$");
  ASSERT_NE(dispose_fn, nullptr) << "$dispose 合成体缺失或 orig 未附";
  EXPECT_NE(func_decl_node_get_annotation_keep(dispose_fn), nullptr);
  golden_env_destroy(&env);
}

/* 面 6（D4 #6）：闭包退化物恒打 keep 到 classdown（带捕获必退化；源匿名
   函数无源码名可继承 orig，keep 由 closure 层兜底补打）。 */
TEST(MarkerBuiltinTest, ClosureDeferKeepSurvivesToClassdown) {
  golden_env_t env;
  golden_env_create(&env);
  node_t *out = run_to_layer(&env,
                             "func main(): i32 {\n"
                             "  var x = 1;\n"
                             "  var g = func|x|(): i32 { return x; };\n"
                             "  return g();\n"
                             "}\n",
                             "classdown");
  ASSERT_NE(out, nullptr);
  node_t *callee = find_closure_callee_func_decl(out);
  ASSERT_NE(callee, nullptr) << "闭包退化物缺失";
  EXPECT_NE(func_decl_node_get_annotation_keep(callee), nullptr);
  golden_env_destroy(&env);
}

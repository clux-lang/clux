/* decorate_func 物化趟白盒单测（US202612190002 T1，T1.2-T1.5 物化协议）。
   覆盖面（delta-design D2/D3/D4/D5）：
   - 模块级物化：壳保留体替换 + $decorated$ 改名实体前插（D2/D5）；
   - 局部面物化：函数体内同通道（T0.7 裁决放开，与模块级同构）；
   - 多装饰器叠放：逐轮物化，双实体链式引用（D5）；
   - 标记值透传：非 func 装饰器（type value）跳过物化仅消费；
   - 字面量捕获 inline：w 捕获字面量 → solidify_render_literal 内联（D4 分支二）；
   - 拒绝路径：泛型函数装饰器（T0.6）/ 旁路 func 捕获 / 非编译期可知捕获
     （D4 分支三）→ ERROR diag 英文断言。
   探针形态断言直接遍历出树（run 到 "decorate" 层，产物归 sema arena，
   由调用方 delete_node 消耗）。 */
#include "sema_golden.h"

#include "core/location.h"
#include "parser/node.h"
#include "parser/node_func_decl.h"
#include "parser/node_stmt_func.h"
#include <gtest/gtest.h>
#include <string.h>

namespace {

/* src → parse（零错误门禁）→ run 到 decorate 层。失败返回 nullptr。 */
node_t *run_to_decorate(golden_env_t *env, const char *src) {
  parser_t *p = create_parser(env->a, "decorate_func.clux", src);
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

/* 递归找 STMT_FUNC 壳：其 FUNC_DECL 名叶文本精确匹配 name_text。 */
node_t *find_stmt_func_by_name(node_t *node, const char *name_text) {
  if (!node) {
    return nullptr;
  }
  if (node_get_kind(node) == CLUX_NODE_STMT_FUNC) {
    node_t *decl = stmt_func_node_get_func_decl(node);
    node_t *name = decl ? func_decl_node_get_name(decl) : nullptr;
    if (name && location_is(node_get_location(name), name_text)) {
      return node;
    }
  }
  vec_t *children = node_get_children(node);
  for (size_t i = 0; i < vec_get_size(children); i++) {
    node_t *hit =
        find_stmt_func_by_name((node_t *)vec_get(children, i), name_text);
    if (hit) {
      return hit;
    }
  }
  return nullptr;
}

/* 递归探测子树是否含指定文本的 LITERAL_IDENTIFIER 叶。 */
bool subtree_has_ident(node_t *node, const char *text) {
  if (!node) {
    return false;
  }
  if (node_get_kind(node) == CLUX_NODE_LITERAL_IDENTIFIER &&
      location_is(node_get_location(node), text)) {
    return true;
  }
  vec_t *children = node_get_children(node);
  for (size_t i = 0; i < vec_get_size(children); i++) {
    if (subtree_has_ident((node_t *)vec_get(children, i), text)) {
      return true;
    }
  }
  return false;
}

/* 递归探测子树是否含指定 kind 且文本精确匹配的叶。 */
bool subtree_has_node_text(node_t *node, node_kind_t kind, const char *text) {
  if (!node) {
    return false;
  }
  if (node_get_kind(node) == kind &&
      location_is(node_get_location(node), text)) {
    return true;
  }
  vec_t *children = node_get_children(node);
  for (size_t i = 0; i < vec_get_size(children); i++) {
    if (subtree_has_node_text((node_t *)vec_get(children, i), kind, text)) {
      return true;
    }
  }
  return false;
}

/* STMT_FUNC 壳的 FUNC_DECL 体。 */
node_t *stmt_func_body(node_t *stmt) {
  node_t *decl = stmt_func_node_get_func_decl(stmt);
  return decl ? func_decl_node_get_body(decl) : nullptr;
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

/* 模块级 add100 装饰器（conformance/09-metadata.cx 同款源语料）。 */
const char *kAdd100Src = "comptime func add100(f: func(i32) -> i32): "
                         "func |f: func(i32) -> i32| (i32) -> i32 {\n"
                         "    return func |f| w(x: i32): i32 {\n"
                         "        return f(x) + 100;\n"
                         "    };\n"
                         "}\n"
                         "[[add100]] func raw(x: i32): i32 {\n"
                         "    return x;\n"
                         "}\n";

} // namespace

/* ---- 模块级物化：壳保留体替换 + $decorated$ 前插（D2/D5） ---- */

TEST(DecorateFuncTest, ModuleLevelMaterializesDualEntity) {
  golden_env_t env;
  golden_env_create(&env);
  node_t *out = run_to_decorate(&env, kAdd100Src);
  ASSERT_NE(out, nullptr);

  node_t *shell = find_stmt_func_by_name(out, "raw");
  ASSERT_NE(shell, nullptr);
  /* 装饰器壳全消费：children 截断回固定槽位。 */
  EXPECT_EQ(vec_get_size(node_get_children(shell)),
            (size_t)CLUX_STMT_FUNC_FIRST_DECORATOR);

  /* 前插改名实体：$decorated$raw$1，保当轮原体。 */
  node_t *orig = find_stmt_func_by_name(out, "$decorated$raw$1");
  ASSERT_NE(orig, nullptr);
  EXPECT_EQ(vec_get_size(node_get_children(orig)),
            (size_t)CLUX_STMT_FUNC_FIRST_DECORATOR);
  node_t *orig_body = stmt_func_body(orig);
  ASSERT_NE(orig_body, nullptr);
  /* 原体保留：body 仍是 return x; ——不含合成实体引用、不含捕获名 f。 */
  EXPECT_TRUE(subtree_has_ident(orig_body, "x"));
  EXPECT_FALSE(subtree_has_ident(orig_body, "$decorated$raw$1"));
  EXPECT_FALSE(subtree_has_ident(orig_body, "f"));

  /* 壳体替换（D2）：BODY = 克隆的包装闭包体，捕获 f 静态化为实体名引用。 */
  node_t *shell_body = stmt_func_body(shell);
  ASSERT_NE(shell_body, nullptr);
  EXPECT_TRUE(subtree_has_ident(shell_body, "$decorated$raw$1"));
  EXPECT_FALSE(subtree_has_ident(shell_body, "f"));
  /* 包装体源文案保留（+100 常量在克隆体内）。 */
  EXPECT_TRUE(subtree_has_ident(shell_body, "x"));

  /* 兄弟序：实体前插在壳之前（声明序先于壳体引用）。 */
  vec_t *children = node_get_children(out);
  size_t orig_idx = SIZE_MAX;
  size_t shell_idx = SIZE_MAX;
  for (size_t i = 0; i < vec_get_size(children); i++) {
    node_t *child = (node_t *)vec_get(children, i);
    if (child == orig) {
      orig_idx = i;
    }
    if (child == shell) {
      shell_idx = i;
    }
  }
  ASSERT_NE(orig_idx, SIZE_MAX);
  ASSERT_NE(shell_idx, SIZE_MAX);
  EXPECT_LT(orig_idx, shell_idx);
  delete_node(&out);
  golden_env_destroy(&env);
}

/* ---- 局部面物化：函数体内同通道（T0.7 裁决放开） ---- */

TEST(DecorateFuncTest, LocalFuncMaterializesInsideEnclosingBody) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "comptime func add100(f: func(i32) -> i32): "
                    "func |f: func(i32) -> i32| (i32) -> i32 {\n"
                    "    return func |f| w(x: i32): i32 {\n"
                    "        return f(x) + 100;\n"
                    "    };\n"
                    "}\n"
                    "func main(): i32 {\n"
                    "    [[add100]] func helper(x: i32): i32 {\n"
                    "        return x;\n"
                    "    }\n"
                    "    return helper(5);\n"
                    "}\n";
  node_t *out = run_to_decorate(&env, src);
  ASSERT_NE(out, nullptr);

  node_t *shell = find_stmt_func_by_name(out, "helper");
  ASSERT_NE(shell, nullptr);
  EXPECT_EQ(vec_get_size(node_get_children(shell)),
            (size_t)CLUX_STMT_FUNC_FIRST_DECORATOR);
  node_t *orig = find_stmt_func_by_name(out, "$decorated$helper$1");
  ASSERT_NE(orig, nullptr);
  node_t *shell_body = stmt_func_body(shell);
  ASSERT_NE(shell_body, nullptr);
  /* 与模块级同通道物化：壳体捕获静态化为局部实体引用。 */
  EXPECT_TRUE(subtree_has_ident(shell_body, "$decorated$helper$1"));
  EXPECT_FALSE(subtree_has_ident(shell_body, "f"));
  /* 消费点零改写：return helper(5); 维持原名调用。 */
  node_t *main = find_stmt_func_by_name(out, "main");
  ASSERT_NE(main, nullptr);
  EXPECT_TRUE(subtree_has_ident(stmt_func_body(main), "helper"));
  delete_node(&out);
  golden_env_destroy(&env);
}

/* ---- 多装饰器叠放：逐轮物化，双实体链式引用（D5） ---- */

TEST(DecorateFuncTest, MultipleDecoratorsChainEntities) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "type WrapperT = func |f: func(i32) -> i32| (i32) -> i32;\n"
                    "comptime func add1(f: func(i32) -> i32): WrapperT {\n"
                    "    return func |f| w(x: i32): i32 {\n"
                    "        return f(x) + 1;\n"
                    "    };\n"
                    "}\n"
                    "comptime func mul2(f: WrapperT): "
                    "func |f: WrapperT| (i32) -> i32 {\n"
                    "    return func |f| w(x: i32): i32 {\n"
                    "        return f(x) * 2;\n"
                    "    };\n"
                    "}\n"
                    "[[add1]] [[mul2]] func raw(x: i32): i32 {\n"
                    "    return x;\n"
                    "}\n";
  node_t *out = run_to_decorate(&env, src);
  ASSERT_NE(out, nullptr);

  /* 轮 1（add1）：实体 = 原体；轮 2（mul2）：实体 = 轮 1 产物壳克隆。 */
  node_t *orig1 = find_stmt_func_by_name(out, "$decorated$raw$1");
  node_t *orig2 = find_stmt_func_by_name(out, "$decorated$raw$2");
  node_t *shell = find_stmt_func_by_name(out, "raw");
  ASSERT_NE(orig1, nullptr);
  ASSERT_NE(orig2, nullptr);
  ASSERT_NE(shell, nullptr);
  EXPECT_EQ(vec_get_size(node_get_children(shell)),
            (size_t)CLUX_STMT_FUNC_FIRST_DECORATOR);

  /* 链式引用：原体无实体引用；轮 2 实体引轮 1 实体；壳体引轮 2 实体。 */
  node_t *body1 = stmt_func_body(orig1);
  node_t *body2 = stmt_func_body(orig2);
  node_t *body_s = stmt_func_body(shell);
  ASSERT_NE(body1, nullptr);
  ASSERT_NE(body2, nullptr);
  ASSERT_NE(body_s, nullptr);
  EXPECT_FALSE(subtree_has_ident(body1, "$decorated$raw$"));
  EXPECT_TRUE(subtree_has_ident(body2, "$decorated$raw$1"));
  EXPECT_TRUE(subtree_has_ident(body_s, "$decorated$raw$2"));
  /* 捕获名 f 全链静态化零残留。 */
  EXPECT_FALSE(subtree_has_ident(body2, "f"));
  EXPECT_FALSE(subtree_has_ident(body_s, "f"));
  /* 无捕获引用悬空：壳体不得再引轮 1 实体。 */
  EXPECT_FALSE(subtree_has_ident(body_s, "$decorated$raw$1"));

  /* 兄弟序：实体逐轮前插在壳之前，轮序保持（orig1 先于 orig2 先于壳）。 */
  vec_t *children = node_get_children(out);
  size_t idx[3] = {SIZE_MAX, SIZE_MAX, SIZE_MAX};
  for (size_t i = 0; i < vec_get_size(children); i++) {
    node_t *child = (node_t *)vec_get(children, i);
    if (child == orig1) {
      idx[0] = i;
    }
    if (child == orig2) {
      idx[1] = i;
    }
    if (child == shell) {
      idx[2] = i;
    }
  }
  ASSERT_NE(idx[0], SIZE_MAX);
  ASSERT_NE(idx[1], SIZE_MAX);
  ASSERT_NE(idx[2], SIZE_MAX);
  EXPECT_LT(idx[0], idx[1]);
  EXPECT_LT(idx[1], idx[2]);
  delete_node(&out);
  golden_env_destroy(&env);
}

/* ---- 标记值透传：非 func 装饰器跳过物化仅消费 ---- */

TEST(DecorateFuncTest, TypeValueDecoratorPassesThrough) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "[[i32]] func raw(x: i32): i32 {\n"
                    "    return x;\n"
                    "}\n";
  node_t *out = run_to_decorate(&env, src);
  ASSERT_NE(out, nullptr);

  node_t *shell = find_stmt_func_by_name(out, "raw");
  ASSERT_NE(shell, nullptr);
  /* 装饰器消费（children 截断），体零改写。 */
  EXPECT_EQ(vec_get_size(node_get_children(shell)),
            (size_t)CLUX_STMT_FUNC_FIRST_DECORATOR);
  node_t *body = stmt_func_body(shell);
  ASSERT_NE(body, nullptr);
  EXPECT_TRUE(subtree_has_ident(body, "x"));
  /* 无物化实体产生。 */
  EXPECT_EQ(find_stmt_func_by_name(out, "$decorated$raw$1"), nullptr);
  delete_node(&out);
  golden_env_destroy(&env);
}

/* ---- 字面量捕获 inline：w 捕获字面量 → 渲染内联（D4 分支二） ---- */

TEST(DecorateFuncTest, LiteralCaptureInlinesIntoBody) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "comptime func addk(f: func(i32) -> i32): "
                    "func |f: func(i32) -> i32, k: i32| (i32) -> i32 {\n"
                    "    var k: i32 = 5;\n"
                    "    return func |f, k| w(x: i32): i32 {\n"
                    "        return f(x) + k;\n"
                    "    };\n"
                    "}\n"
                    "[[addk]] func raw(x: i32): i32 {\n"
                    "    return x;\n"
                    "}\n";
  node_t *out = run_to_decorate(&env, src);
  ASSERT_NE(out, nullptr);

  node_t *shell = find_stmt_func_by_name(out, "raw");
  ASSERT_NE(shell, nullptr);
  node_t *body = stmt_func_body(shell);
  ASSERT_NE(body, nullptr);
  /* 捕获 f → 实体引用；捕获 k → 字面量 inline（带类型后缀 5i32）。 */
  EXPECT_TRUE(subtree_has_ident(body, "$decorated$raw$1"));
  EXPECT_TRUE(subtree_has_node_text(body, CLUX_NODE_LITERAL_NUMERIC, "5i32"))
      << "captured literal k must inline as 5i32";
  /* 捕获名 k 静态化零残留。 */
  EXPECT_FALSE(subtree_has_ident(body, "k"));
  EXPECT_FALSE(subtree_has_ident(body, "f"));
  delete_node(&out);
  golden_env_destroy(&env);
}

/* ---- 方法面物化（D6，T2）：orig 前插宿主语句序列 + 宿主壳原位 ---- */

/* 方法面 add100 源语料：签名带显式 self（member_call 前置接收者）。 */
const char *kMethodAdd100Src =
    "class Calc {\n"
    "    pub [[add100]]\n"
    "    func raw(self: *Calc, x: i32): i32 {\n"
    "        return x + 1;\n"
    "    }\n"
    "}\n"
    "comptime func add100(f: func(*Calc, i32) -> i32): "
    "func |f: func(*Calc, i32) -> i32| (*Calc, i32) -> i32 {\n"
    "    return func |f| w(self: *Calc, x: i32): i32 {\n"
    "        return f(self, x) + 100;\n"
    "    };\n"
    "}\n";

TEST(DecorateFuncTest, MethodFaceMaterializesOrigBeforeHostClass) {
  golden_env_t env;
  golden_env_create(&env);
  node_t *out = run_to_decorate(&env, kMethodAdd100Src);
  ASSERT_NE(out, nullptr);

  /* 宿主壳原位：raw 仍在 class 体内（find 递归命中）。 */
  node_t *shell = find_stmt_func_by_name(out, "raw");
  ASSERT_NE(shell, nullptr);
  EXPECT_EQ(vec_get_size(node_get_children(shell)),
            (size_t)CLUX_STMT_FUNC_FIRST_DECORATOR);

  /* orig 以普通函数前插宿主语句序列（模块级直接子级）。 */
  node_t *orig = find_stmt_func_by_name(out, "$decorated$raw$1");
  ASSERT_NE(orig, nullptr);
  node_t *orig_body = stmt_func_body(orig);
  ASSERT_NE(orig_body, nullptr);
  /* 原体保留：return x + 1;，零捕获残留。 */
  EXPECT_TRUE(subtree_has_ident(orig_body, "x"));
  EXPECT_FALSE(subtree_has_ident(orig_body, "$decorated$raw$1"));
  EXPECT_FALSE(subtree_has_ident(orig_body, "f"));

  /* 壳体替换：捕获 f 静态化为实体名引用。 */
  node_t *shell_body = stmt_func_body(shell);
  ASSERT_NE(shell_body, nullptr);
  EXPECT_TRUE(subtree_has_ident(shell_body, "$decorated$raw$1"));
  EXPECT_FALSE(subtree_has_ident(shell_body, "f"));

  /* 兄弟序：orig 前插在宿主 class stmt 之前（声明序先于壳体引用，
     层序事实：typecheck 位 7 先于 method 全局化位 11）。 */
  vec_t *children = node_get_children(out);
  size_t orig_idx = SIZE_MAX;
  size_t class_idx = SIZE_MAX;
  for (size_t i = 0; i < vec_get_size(children); i++) {
    node_t *child = (node_t *)vec_get(children, i);
    if (child == orig) {
      orig_idx = i;
    }
    if (node_get_kind(child) == CLUX_NODE_STMT_CLASS) {
      class_idx = i;
    }
  }
  ASSERT_NE(orig_idx, SIZE_MAX) << "orig 须为宿主语句序列直接子级";
  ASSERT_NE(class_idx, SIZE_MAX);
  EXPECT_LT(orig_idx, class_idx);
  delete_node(&out);
  golden_env_destroy(&env);
}

/* ---- 方法面多装饰器：逐轮物化，双实体链式前插宿主之前（D5×D6） ---- */

TEST(DecorateFuncTest, MethodFaceMultipleDecoratorsChainEntities) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src =
      "class Calc {\n"
      "    pub [[add1]] [[mul2]]\n"
      "    func raw(self: *Calc, x: i32): i32 {\n"
      "        return x;\n"
      "    }\n"
      "}\n"
      "type WrapperT = func |f: func(*Calc, i32) -> i32| "
      "(*Calc, i32) -> i32;\n"
      "comptime func add1(f: func(*Calc, i32) -> i32): WrapperT {\n"
      "    return func |f| w(self: *Calc, x: i32): i32 {\n"
      "        return f(self, x) + 1;\n"
      "    };\n"
      "}\n"
      "comptime func mul2(f: WrapperT): "
      "func |f: WrapperT| (*Calc, i32) -> i32 {\n"
      "    return func |f| w(self: *Calc, x: i32): i32 {\n"
      "        return f(self, x) * 2;\n"
      "    };\n"
      "}\n";
  node_t *out = run_to_decorate(&env, src);
  ASSERT_NE(out, nullptr);

  node_t *orig1 = find_stmt_func_by_name(out, "$decorated$raw$1");
  node_t *orig2 = find_stmt_func_by_name(out, "$decorated$raw$2");
  node_t *shell = find_stmt_func_by_name(out, "raw");
  ASSERT_NE(orig1, nullptr);
  ASSERT_NE(orig2, nullptr);
  ASSERT_NE(shell, nullptr);

  /* 链式引用：原体无实体引用；轮 2 实体引轮 1；壳体仅引轮 2。 */
  node_t *body1 = stmt_func_body(orig1);
  node_t *body2 = stmt_func_body(orig2);
  node_t *body_s = stmt_func_body(shell);
  ASSERT_NE(body1, nullptr);
  ASSERT_NE(body2, nullptr);
  ASSERT_NE(body_s, nullptr);
  EXPECT_FALSE(subtree_has_ident(body1, "$decorated$raw$"));
  EXPECT_TRUE(subtree_has_ident(body2, "$decorated$raw$1"));
  EXPECT_TRUE(subtree_has_ident(body_s, "$decorated$raw$2"));
  EXPECT_FALSE(subtree_has_ident(body_s, "$decorated$raw$1"));
  EXPECT_FALSE(subtree_has_ident(body2, "f"));
  EXPECT_FALSE(subtree_has_ident(body_s, "f"));

  /* 兄弟序：两实体均在宿主之前，轮序保持。 */
  vec_t *children = node_get_children(out);
  size_t idx[3] = {SIZE_MAX, SIZE_MAX, SIZE_MAX};
  for (size_t i = 0; i < vec_get_size(children); i++) {
    node_t *child = (node_t *)vec_get(children, i);
    if (child == orig1) {
      idx[0] = i;
    }
    if (child == orig2) {
      idx[1] = i;
    }
    if (node_get_kind(child) == CLUX_NODE_STMT_CLASS) {
      idx[2] = i;
    }
  }
  ASSERT_NE(idx[0], SIZE_MAX);
  ASSERT_NE(idx[1], SIZE_MAX);
  ASSERT_NE(idx[2], SIZE_MAX);
  EXPECT_LT(idx[0], idx[1]);
  EXPECT_LT(idx[1], idx[2]);
  delete_node(&out);
  golden_env_destroy(&env);
}

/* ---- classflat/method 零特判穿透：方法面语料越过两层无诊断（D6 佐证） ---- */

TEST(DecorateFuncTest, MethodFacePassesThroughClassflatAndMethodLayers) {
  golden_env_t env;
  golden_env_create(&env);
  parser_t *p = create_parser(env.a, "decorate_method.clux", kMethodAdd100Src);
  node_t *ast = parser_read_program(env.a, p);
  ASSERT_NE(ast, nullptr);
  ASSERT_EQ(vec_get_size(parser_get_error(p)), 0u);
  node_t *out = pipeline_onion_run(env.sema, ast, "method");
  delete_parser(&p); /* ast 已被链消耗 */
  ASSERT_NE(out, nullptr);
  EXPECT_FALSE(clux_context_diag_has_error(env.ctx));
  /* orig 是模块级普通函数，两层零特判穿过；壳经 classflat/method 全局化
     后名叶形态变化，仅以零诊断 + orig 存活断言穿透事实。 */
  EXPECT_NE(find_stmt_func_by_name(out, "$decorated$raw$1"), nullptr);
  delete_node(&out);
  golden_env_destroy(&env);
}

/* ---- T4.1 终态零残留不变式：全链出树零 DECORATOR 挂接扫描 ---- */

/* 递归统计子树内指定 kind 节点数。 */
static size_t count_node_kind(node_t *node, node_kind_t kind) {
  if (!node) {
    return 0;
  }
  size_t count = node_get_kind(node) == kind ? 1 : 0;
  vec_t *children = node_get_children(node);
  for (size_t i = 0; i < vec_get_size(children); i++) {
    count += count_node_kind((node_t *)vec_get(children, i), kind);
  }
  return count;
}

/* 递归统计 STMT_FUNC 壳上仍挂装饰器的节点数（children 越过首装饰器位）。 */
static size_t count_stmt_func_with_decorators(node_t *node) {
  if (!node) {
    return 0;
  }
  size_t count = 0;
  if (node_get_kind(node) == CLUX_NODE_STMT_FUNC &&
      vec_get_size(node_get_children(node)) >
          (size_t)CLUX_STMT_FUNC_FIRST_DECORATOR) {
    count = 1;
  }
  vec_t *children = node_get_children(node);
  for (size_t i = 0; i < vec_get_size(children); i++) {
    count += count_stmt_func_with_decorators((node_t *)vec_get(children, i));
  }
  return count;
}

/* src → parse（零错误门禁）→ run 到指定层。失败返回 nullptr。 */
static node_t *run_to_layer(golden_env_t *env, const char *src,
                            const char *layer) {
  parser_t *p = create_parser(env->a, "decorate_func.clux", src);
  node_t *ast = parser_read_program(env->a, p);
  if (!ast || vec_get_size(parser_get_error(p)) != 0u) {
    delete_node(&ast);
    delete_parser(&p);
    return nullptr;
  }
  node_t *out = pipeline_onion_run(env->sema, ast, layer);
  delete_parser(&p); /* ast 已被链消耗 */
  return out;
}

TEST(DecorateFuncTest, FinalTreeZeroDecoratorResidualInvariant) {
  golden_env_t env;
  golden_env_create(&env);
  /* func 面 + 方法面双形态组合语料（装饰器不同名避免重定义）。 */
  const char *src =
      "comptime func add100(f: func(i32) -> i32): "
      "func |f: func(i32) -> i32| (i32) -> i32 {\n"
      "    return func |f| w(x: i32): i32 {\n"
      "        return f(x) + 100;\n"
      "    };\n"
      "}\n"
      "[[add100]] func raw(x: i32): i32 {\n"
      "    return x;\n"
      "}\n"
      "class Calc {\n"
      "    pub [[mul10]]\n"
      "    func m(self: *Calc, x: i32): i32 {\n"
      "        return x + 1;\n"
      "    }\n"
      "}\n"
      "comptime func mul10(f: func(*Calc, i32) -> i32): "
      "func |f: func(*Calc, i32) -> i32| (*Calc, i32) -> i32 {\n"
      "    return func |f| v(self: *Calc, x: i32): i32 {\n"
      "        return f(self, x) * 10;\n"
      "    };\n"
      "}\n";
  node_t *out = run_to_layer(&env, src, "reach");
  ASSERT_NE(out, nullptr);

  /* D8 前置不变式：全链（至 reach 终态）出树零 DECORATOR 节点挂接；
     STMT_FUNC 壳零装饰器槽残留——下游 cbe tr_func 防御位正常编译流
     不可达的出树保证。 */
  EXPECT_EQ(count_node_kind(out, CLUX_NODE_DECORATOR), 0u);
  EXPECT_EQ(count_stmt_func_with_decorators(out), 0u);
  EXPECT_FALSE(clux_context_diag_has_error(env.ctx));
  delete_node(&out);
  golden_env_destroy(&env);
}

/* ---- 拒绝路径：泛型函数装饰器（T0.6 裁决） ---- */

TEST(DecorateFuncTest, GenericDecoratedFuncRejects) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "comptime func add100(f: func(i32) -> i32): "
                    "func |f: func(i32) -> i32| (i32) -> i32 {\n"
                    "    return func |f| w(x: i32): i32 {\n"
                    "        return f(x) + 100;\n"
                    "    };\n"
                    "}\n"
                    "[[add100]] func gid[T](x: T): T {\n"
                    "    return x;\n"
                    "}\n";
  node_t *out = run_to_decorate(&env, src);
  EXPECT_EQ(out, nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  std::string text = first_diag(&env);
  EXPECT_NE(text.find("decorators on generic functions are not supported"),
            std::string::npos)
      << "诊断须为泛型函数装饰器拒绝: " << text;
  golden_env_destroy(&env);
}

/* ---- 拒绝路径：旁路 func 捕获（D4 分支一指针判等失败） ---- */

TEST(DecorateFuncTest, BypassFuncCaptureRejects) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src =
      "comptime func other(x: i32): i32 {\n"
      "    return x;\n"
      "}\n"
      "comptime func bypass(f: func(i32) -> i32): "
      "func |f: func(i32) -> i32, other: func(i32) -> i32| (i32) -> i32 {\n"
      "    return func |f, other| w(x: i32): i32 {\n"
      "        return f(x) + other(x);\n"
      "    };\n"
      "}\n"
      "[[bypass]] func raw(x: i32): i32 {\n"
      "    return x;\n"
      "}\n";
  node_t *out = run_to_decorate(&env, src);
  EXPECT_EQ(out, nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  std::string text = first_diag(&env);
  EXPECT_NE(text.find("must reference the decorated function"),
            std::string::npos)
      << "诊断须为旁路 func 捕获拒绝: " << text;
  EXPECT_NE(text.find("other"), std::string::npos)
      << "诊断须含旁路捕获名: " << text;
  golden_env_destroy(&env);
}

/* ---- 拒绝路径：非编译期可知捕获（D4 分支三，字面量化失败） ---- */

TEST(DecorateFuncTest, NonLiteralCaptureRejects) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "comptime func addptr(f: func(i32) -> i32): "
                    "func |f: func(i32) -> i32, p: *i32| (i32) -> i32 {\n"
                    "    var q: i32 = 3;\n"
                    "    var p: *i32 = q.&;\n"
                    "    return func |f, p| w(x: i32): i32 {\n"
                    "        return f(x);\n"
                    "    };\n"
                    "}\n"
                    "[[addptr]] func raw(x: i32): i32 {\n"
                    "    return x;\n"
                    "}\n";
  node_t *out = run_to_decorate(&env, src);
  EXPECT_EQ(out, nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  std::string text = first_diag(&env);
  EXPECT_NE(text.find("must be a compile-time known value"), std::string::npos)
      << "诊断须为编译期可知性拒绝: " << text;
  EXPECT_NE(text.find("p"), std::string::npos) << "诊断须含捕获名: " << text;
  golden_env_destroy(&env);
}

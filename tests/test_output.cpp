/* 输出期 pass_output 端到端单测（US202611280001 T11，delta-design
   2.5/6.5 + delta-spec 5.15.1.6）。覆盖：
   - 全管线（pass 1..7）→ pipeline_output → program_t：模块名 "main"、
     decls 纯克隆、unparse 精确文本（var 显式化形态 + 字面量后缀经
     synthetic 叶 re-own 自持产物字符串表）；
   - $f$ id 叶消解：模块级函数定义名/定义点 var/引用点回写原名
     （fixpoint 表 display 优先、key 尾段回退），产物文本不含 "$f$"；
   - 带错守卫：检查期诊断中止管线后 pipeline_output 拒绝产出。
   不在文本用例范围：$t$ 逃逸快败与 $f$ 未登记 internal error——
   构造需对固化树做 id 叶手术（防御面），unparse 前置断言已由
   golden 基建覆盖。final 树归 final_arena 不消耗（生命周期延至
   sema_destroy），program_t 归 out_allocator 由调用方释放。 */
#include "sema_golden.h"

#include "parser/node_stmt_expr.h"
#include <string.h>
#include <gtest/gtest.h>

/* parse 强制零错误门禁（golden_pass 同款纪律，不跑管线供 pass_output
   用例复用）。parser 生命周期归调用方（ast loc 借 src 字面量缓冲，
   本文件 src 恒为字面量，helper 闭合删除）。 */
static node_t *po_parse(golden_env_t *env, const char *src) {
  parser_t *p = create_parser(env->a, "out.clux", src);
  EXPECT_NE(p, nullptr);
  if (!p) {
    return nullptr;
  }
  node_t *ast = parser_read_program(env->a, p);
  EXPECT_NE(ast, nullptr) << "src=" << src;
  EXPECT_EQ(vec_get_size(parser_get_error(p)), 0u) << "src=" << src;
  delete_parser(&p);
  return ast;
}

/* 全管线 + 输出期：program_t 产物（失败返 NULL）。 */
static program_t *po_run_output(golden_env_t *env, const char *src) {
  node_t *ast = po_parse(env, src);
  if (!ast) {
    return nullptr;
  }
  node_t *final = pipeline_run(env->sema, ast);
  if (!final) {
    return nullptr;
  }
  return pipeline_output(env->sema, final);
}

/* ---- 端到端 golden：var 显式化形态 + re-own 文本 ---- */

TEST(PassOutputTest, VarOnlyEndToEndGolden) {
  golden_env_t env;
  golden_env_create(&env);
  /* export 保活（prune 层 19 剪除归因），期望同步 export 前缀。 */
  program_t *program = po_run_output(&env, "export var x = 1;\n");
  ASSERT_NE(program, nullptr);
  EXPECT_STREQ(program_get_module_name(program), "main");
  node_t *decls = program_get_decls(program);
  ASSERT_NE(decls, nullptr);
  EXPECT_EQ(node_get_kind(decls), CLUX_NODE_PROGRAM);
  string_t *text = node_unparse(decls, env.a, nullptr);
  ASSERT_NE(text, nullptr);
  EXPECT_STREQ(string_get_data(text), "export var x: i32 = 1i32;\n");
  delete_string(&text);
  delete_program(&program);
  golden_env_destroy(&env);
}

/* ---- 模块 id 短 hash 锚定（D3）：八位十六进制 + 重跑幂等 ---- */
TEST(PassOutputTest, ModuleIdHashAnchoredAndStable) {
  golden_env_t env;
  golden_env_create(&env);
  program_t *first = po_run_output(&env, "var x = 1;\n");
  ASSERT_NE(first, nullptr);
  const char *hash = program_get_module_hash(first);
  ASSERT_NE(hash, nullptr);
  EXPECT_EQ(strlen(hash), 8u) << "hash must be fixed-width 8 hex digits";
  for (size_t i = 0; i < 8; ++i) {
    EXPECT_TRUE((hash[i] >= '0' && hash[i] <= '9') ||
                (hash[i] >= 'a' && hash[i] <= 'f'))
        << "hash must be lowercase hex: " << hash;
  }
  /* 重跑幂等：hash 输入仅模块 id 与固定盐。 */
  program_t *second = po_run_output(&env, "var y = 2;\n");
  ASSERT_NE(second, nullptr);
  EXPECT_STREQ(program_get_module_hash(second), hash)
      << "same module must anchor the same hash across runs";
  delete_program(&first);
  delete_program(&second);
  golden_env_destroy(&env);
}

/* ---- $f$ id 叶消解：原名还原 ---- */

/* 模块级 func 定义经 closure 闭包退化：定义名/定义点 var/$callee 引用均
   为 $f$ id 叶 → fixpoint 表消解回写 "f"（display 未定夺走 key 尾段
   ——模块级键即原名）。协议残留（$closure$N/$env/$callee）非 $f$ id，
   按合成叶文本 re-own 原样保留（消解归后续批次）。 */
TEST(PassOutputTest, FuncIdLeavesResolvedToOriginalName) {
  golden_env_t env;
  golden_env_create(&env);
  /* 非 export 函数才走闭包退化产出 $f$ id 叶；f 须经 main 消费存活
     （prune 层 19 剪除归因），main 入口豁免。export 函数保持声明
     形态不退化，不产 id 叶。 */
  program_t *program = po_run_output(&env,
                                     "func f(): void { return; }\n"
                                     "func main(): void {\n"
                                     "  f();\n"
                                     "  return;\n"
                                     "}\n");
  ASSERT_NE(program, nullptr);
  EXPECT_FALSE(clux_context_diag_has_error(env.ctx));
  node_t *decls = program_get_decls(program);
  ASSERT_NE(decls, nullptr);
  string_t *text = node_unparse(decls, env.a, nullptr);
  ASSERT_NE(text, nullptr);
  const char *data = string_get_data(text);
  EXPECT_NE(strstr(data, "var f: "), nullptr)
      << "definition-site var must carry the original name";
  EXPECT_NE(strstr(data, "func f("), nullptr)
      << "function declaration name must be resolved from the $f$ id leaf";
  EXPECT_EQ(strstr(data, "$f$"), nullptr)
      << "no $f$ id leaf may survive into the output program";
  delete_string(&text);
  delete_program(&program);
  golden_env_destroy(&env);
}

/* ---- 带错守卫 ---- */

/* comptime 折叠 + 泛型物化的输出期形态：折叠字面量（3i32）与物化
   实例名叶（Pair$i32）文本经 mount_arena 跨 pass 存活（语义期 产树
   arena 链交替即销毁，树上 loc 借用文本不可落 pass arena——乱码
   回归锚点），final 树与产物两态一致。 */
TEST(PassOutputTest, ComptimeFoldAndGenericMaterializationGolden) {
  golden_env_t env;
  golden_env_create(&env);
  /* export 保活 p/use（prune 层 19 剪除归因），期望同步 export 前缀。 */
  node_t *ast = po_parse(&env,
                         "comptime var LIMIT = 3;\n"
                         "type Pair[T] = [2]T;\n"
                         "export var p: Pair[i32] = .{ 1, 2 };\n"
                         "export var use = LIMIT;\n");
  ASSERT_NE(ast, nullptr);
  node_t *final = pipeline_run(env.sema, ast);
  ASSERT_NE(final, nullptr);
  static const char *kExpected = "export var p: Pair$i32 = .nonamed$1{1, 2};\n"
                                 "export var use: i32 = 3i32;\n"
                                 "type Pair$i32 = [2]i32;\n"
                                 "struct nonamed$1 {\n"
                                 "}\n";
  string_t *final_text = node_unparse(final, env.a, nullptr);
  ASSERT_NE(final_text, nullptr);
  EXPECT_STREQ(string_get_data(final_text), kExpected);
  delete_string(&final_text);
  program_t *program = pipeline_output(env.sema, final);
  ASSERT_NE(program, nullptr);
  node_t *decls = program_get_decls(program);
  ASSERT_NE(decls, nullptr);
  string_t *text = node_unparse(decls, env.a, nullptr);
  ASSERT_NE(text, nullptr);
  EXPECT_STREQ(string_get_data(text), kExpected);
  delete_string(&text);
  delete_program(&program);
  golden_env_destroy(&env);
}

/* 检查期诊断中止管线（final=NULL + has_error）→ 输出期拒绝产出坏树。 */
TEST(PassOutputTest, RejectsOutputAfterFailedPipeline) {
  golden_env_t env;
  golden_env_create(&env);
  node_t *ast = po_parse(&env, "func f(): void {\n  break;\n}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_run(env.sema, ast), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  EXPECT_EQ(pipeline_output(env.sema, nullptr), nullptr);
  EXPECT_EQ(pipeline_output(env.sema, ast), nullptr)
      << "the error guard must reject output even for a non-NULL tree";
  golden_env_destroy(&env);
}

/* ---- US202612170002 T2.3：STMT_DISCARD 产物形态 ---- */

/* 递归统计子树中目标 kind 的节点数。 */
static size_t po_count_kind(node_t *node, node_kind_t kind) {
  if (!node) {
    return 0;
  }
  size_t total = node_get_kind(node) == kind ? 1 : 0;
  vec_t *children = node_get_children(node);
  for (size_t idx = 0; children && idx < vec_get_size(children); idx++) {
    total += po_count_kind((node_t *)vec_get(children, idx), kind);
  }
  return total;
}

/* 递归查找子树中首个目标 kind 节点。 */
static node_t *po_find_kind(node_t *node, node_kind_t kind) {
  if (!node) {
    return nullptr;
  }
  if (node_get_kind(node) == kind) {
    return node;
  }
  vec_t *children = node_get_children(node);
  for (size_t idx = 0; children && idx < vec_get_size(children); idx++) {
    node_t *found = po_find_kind((node_t *)vec_get(children, idx), kind);
    if (found) {
      return found;
    }
  }
  return nullptr;
}

/* 语句级 `_ = e` 在输出期转写为 STMT_DISCARD（US202612170002 T2.2，
   parser 永不产出本 kind）：产物恰一个 STMT_DISCARD，单 value 子节点；
   源 `_ =` 赋值对不再以 STMT_EXPR(EXPR_ASSIGN) 形态残留。unparse 渲染
   回源形 `_ = e;` 文本（value 取非调用表达式，避开模块级函数闭包退化
   的 $callee 改写干扰文本断言）。 */
TEST(PassOutputTest, DiscardAssignRewrittenToStmtDiscard) {
  golden_env_t env;
  golden_env_create(&env);
  /* export 保活（prune 层 19 剪除归因）。 */
  program_t *program = po_run_output(&env,
                                     "export func g(): void {\n"
                                     "  _ = 1 + 2;\n"
                                     "  return;\n"
                                     "}\n");
  ASSERT_NE(program, nullptr);
  node_t *decls = program_get_decls(program);
  ASSERT_NE(decls, nullptr);
  EXPECT_EQ(po_count_kind(decls, CLUX_NODE_STMT_DISCARD), 1u);
  node_t *discard = po_find_kind(decls, CLUX_NODE_STMT_DISCARD);
  ASSERT_NE(discard, nullptr);
  EXPECT_EQ(vec_get_size(node_get_children(discard)), 1u);
  node_t *value = stmt_discard_node_get_value(discard);
  ASSERT_NE(value, nullptr);
  EXPECT_EQ(node_get_kind(value), CLUX_NODE_EXPR_BINARY);
  /* 文本回源形：STMT_DISCARD unparse 为 `_ = <value>;`。 */
  string_t *text = node_unparse(decls, env.a, nullptr);
  ASSERT_NE(text, nullptr);
  EXPECT_NE(strstr(string_get_data(text), "_ = 1 + 2;"), nullptr)
      << "actual: " << string_get_data(text);
  delete_string(&text);
  delete_program(&program);
  golden_env_destroy(&env);
}

/* 非丢弃赋值不转写：具名赋值 `x = e` 保持 STMT_EXPR(EXPR_ASSIGN) 形态
   （po_is_discard_assign 只认 `_` 名字叶 + 纯 `=` 符号）。 */
TEST(PassOutputTest, NamedAssignIsNotRewrittenToDiscard) {
  golden_env_t env;
  golden_env_create(&env);
  program_t *program = po_run_output(&env,
                                     "func main(): void {\n"
                                     "  var x: i32 = 0;\n"
                                     "  x = 1;\n"
                                     "  return;\n"
                                     "}\n");
  ASSERT_NE(program, nullptr);
  node_t *decls = program_get_decls(program);
  ASSERT_NE(decls, nullptr);
  EXPECT_EQ(po_count_kind(decls, CLUX_NODE_STMT_DISCARD), 0u);
  EXPECT_GE(po_count_kind(decls, CLUX_NODE_EXPR_ASSIGN), 1u);
  delete_program(&program);
  golden_env_destroy(&env);
}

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
  program_t *program = po_run_output(&env, "var x = 1;\n");
  ASSERT_NE(program, nullptr);
  EXPECT_STREQ(program_get_module_name(program), "main");
  node_t *decls = program_get_decls(program);
  ASSERT_NE(decls, nullptr);
  EXPECT_EQ(node_get_kind(decls), CLUX_NODE_PROGRAM);
  string_t *text = node_unparse(decls, env.a, nullptr);
  ASSERT_NE(text, nullptr);
  EXPECT_STREQ(string_get_data(text), "var x: i32 = 1i32;\n");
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
  program_t *program = po_run_output(&env, "func f(): void { return; }\n");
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
  node_t *ast = po_parse(&env,
                         "comptime var LIMIT = 3;\n"
                         "type Pair[T] = [2]T;\n"
                         "var p: Pair[i32] = .{ 1, 2 };\n"
                         "var use = LIMIT;\n");
  ASSERT_NE(ast, nullptr);
  node_t *final = pipeline_run(env.sema, ast);
  ASSERT_NE(final, nullptr);
  static const char *kExpected = "var p: Pair$i32 = .nonamed$1{1, 2};\n"
                                 "var use: i32 = 3i32;\n"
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

/* sema 归一化管线 per-pass golden 测试 helper（US202611280001 B0）。
   T11 前管线未接线 sema_walk/emit，golden 用例经管线层名截断入口
   （T3.2 起为 pipeline_onion_run，sema_internal.h 收编——表位族
   pipeline_run_upto/pass_count/pass_name 已退役）驱动到 S_last，
   unparse 双快照精确断言（EXPECT_STREQ 纪律：
   防 unparse fallback 掩盖漏分派 kind）。

   B0（identity 阶段）语义锚：S1..S8 占位 pass 直接移交输入树。
   T2 起语义期 实装：pass 消耗输入树（无论成败）并经
   arena 门面产固化新树（返回树 != 输入树），产物生命周期归
   sema final arena 槽——调用方对输入树与产物树均不再负所有权
   责任，golden_pass 只做文本断言与 roundtrip；后续批实装的
   desugar..hoist/检查期沿用同一所有权协议。 */
#ifndef CLUX_TESTS_SEMA_GOLDEN_H_
#define CLUX_TESTS_SEMA_GOLDEN_H_

#include "core/allocator.h"
#include "core/program.h"
#include "core/string.h"
#include "engine/context.h"
#include "engine/diag.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/program.h"
#include "parser/unparse.h"
#include "sema/pipeline.h"
#include "sema/sema.h"
#include "sema/sema_internal.h"
#include <stdlib.h>
#include <string.h>
#include <gtest/gtest.h>

/* golden 环境：allocator / engine / sema 三件套 + RAII 式销毁。 */
typedef struct {
  allocator_t *a;
  clux_context_t *ctx;
  clux_sema_t *sema;
} golden_env_t;

[[maybe_unused]] static void golden_env_create(golden_env_t *env) {
  env->a = create_allocator(malloc, free);
  env->ctx = create_clux_context(env->a);
  env->sema = sema_create(env->ctx, env->a);
}

[[maybe_unused]] static void golden_env_destroy(golden_env_t *env) {
  sema_destroy(&env->sema);
  delete_clux_context(&env->ctx);
  delete_allocator(&env->a);
}

/* src → parse（强制零解析错误门禁）→ 跑管线至 S_last →
   产物树断言（T2 起 语义期 产新树：out != ast）→ unparse 精确
   比对 expect → roundtrip=true 时再解析 + 幂等比对。失败路径
   附带首条管线 diag 文本定位。
   所有权：语义期 无论成败消耗输入树（ast 不可再释放），成功
   产物归 sema final arena（out 不可逐节点释放）。
   [[maybe_unused]]：非全量复用（如 pass_output 用例只借 env helper）。 */
[[maybe_unused]] static void golden_pass(golden_env_t *env,
                                         const char *src,
                                         const char *expect,
                                         const char *last_layer,
                                         bool roundtrip = true) {
  allocator_t *a = env->a;
  parser_t *p = create_parser(a, "golden.clux", src);
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr) << "src=" << src;
  ASSERT_EQ(vec_get_size(parser_get_error(p)), 0u) << "src=" << src;
  node_t *out = pipeline_onion_run(env->sema, ast, last_layer);
  if (!out) {
    ASSERT_TRUE(clux_context_diag_has_error(env->ctx)) << "src=" << src;
    string_t *diag = clux_diag_to_string(
        (clux_diag_t *)clux_context_get_diag(env->ctx, 0), a);
    ADD_FAILURE() << "pipeline diag: " << (diag ? string_get_data(diag) : "?")
                  << "\nsrc=" << src;
    delete_string(&diag);
    delete_parser(&p);
    return; /* 失败路径：输入树已被 pass 链消耗，不可再释放 */
  }
  /* T2 起 语义期 ⑥ 深克隆产固化新树，"产新树"契约由 runner 逐 pass
     的 out != cur 分流保证（pipeline.c arena 链交替）。这里不再比较
     out != ast：ast 已被 语义期 收尾 delete_node 真实释放，desugar..hoist
     后续克隆走同一 malloc 通道，产物根偶发复用 ast 原地址会造成
     use-after-free 指针值的假失败（RerunKeepsSameText 第二轮复跑
     同一 env 时可复现）。产物正确性由下方精确文本 + roundtrip 承担。 */
  string_t *text = node_unparse(out, a, nullptr);
  ASSERT_NE(text, nullptr) << "src=" << src;
  EXPECT_STREQ(string_get_data(text), expect) << "src=" << src;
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
  delete_parser(&p); /* ast 已被链消耗、out 归 final arena，均不释放 */
}

#endif /* CLUX_TESTS_SEMA_GOLDEN_H_ */

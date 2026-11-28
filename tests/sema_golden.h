/* sema 归一化管线 per-pass golden 测试 helper（US202611280001 B0）。
   T11 前管线未接线 sema_walk/emit，golden 用例经 pipeline_run_upto
   截断驱动到 S_last，unparse 双快照精确断言（EXPECT_STREQ 纪律：
   防 unparse fallback 掩盖漏分派 kind）。

   B0（identity 阶段）语义锚：S1..S8 占位 pass 直接移交输入树，
   故 golden_pass 断言返回树 == 输入树（指针级）、unparse 输出与
   手写期望一致；实装批（T2+）起 pass 产新树，指针断言自然失效
   ——届时删除指针断言、保留文本断言即可（各批 golden 期望文本
   随 delta-spec 6.7 契约表更新）。 */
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
#include <stdlib.h>
#include <string.h>
#include <gtest/gtest.h>

/* golden 环境：allocator / engine / sema 三件套 + RAII 式销毁。 */
typedef struct {
  allocator_t *a;
  clux_context_t *ctx;
  clux_sema_t *sema;
} golden_env_t;

static void golden_env_create(golden_env_t *env) {
  env->a = create_allocator(malloc, free);
  env->ctx = create_clux_context(env->a);
  env->sema = sema_create(env->ctx, env->a);
}

static void golden_env_destroy(golden_env_t *env) {
  sema_destroy(&env->sema);
  delete_clux_context(&env->ctx);
  delete_allocator(&env->a);
}

/* src → parse（强制零解析错误门禁）→ 跑管线至 S_last →
   identity 断言（返回树==输入树）→ unparse 精确比对 expect →
   roundtrip=true 时再解析 + 幂等比对。失败路径附带首条管线
   diag 文本定位。 */
static void golden_pass(golden_env_t *env,
                        const char *src,
                        const char *expect,
                        int last_pass_id,
                        bool roundtrip = true) {
  allocator_t *a = env->a;
  parser_t *p = create_parser(a, "golden.clux", src);
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr) << "src=" << src;
  ASSERT_EQ(vec_get_size(parser_get_error(p)), 0u) << "src=" << src;
  node_t *out = pipeline_run_upto(env->sema, ast, last_pass_id);
  if (!out) {
    ASSERT_TRUE(clux_context_diag_has_error(env->ctx)) << "src=" << src;
    string_t *diag = clux_diag_to_string(
        (clux_diag_t *)clux_context_get_diag(env->ctx, 0), a);
    ADD_FAILURE() << "pipeline diag: "
                  << (diag ? string_get_data(diag) : "?") << "\nsrc=" << src;
    delete_string(&diag);
    delete_node(&ast);
    delete_parser(&p);
    return;
  }
  /* identity 阶段：pass 直接移交输入树（B0 契约，实装批起移除）。 */
  EXPECT_EQ(out, ast) << "identity stage must hand over the input tree";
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
  /* identity 阶段 out==ast，仅销毁一次；实装批起输入树归 pass 链
     arena，此处改为只销毁 out。 */
  delete_node(&ast);
  delete_parser(&p);
}

#endif /* CLUX_TESTS_SEMA_GOLDEN_H_ */

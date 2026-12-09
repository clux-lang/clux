/* sema 端到端黑盒测试基建（US202612090001 批0 T0.1，delta-design §2.8）。

   纯黑盒纪律（delta-spec 5.18.4）：不 import sema 内部头、不引用
   pass 名——断言只含源码文本与 diag。两条通道：

   - e2e_expect_src（成功路径，稳定契约）：src → parser（零解析错误
     门禁）→ sema_walk 全管线 → sema_emit 输出 program_t → 输出树
     unparse → 与 expect 逐字节断言（EXPECT_STREC 纪律：防 unparse
     fallback 掩盖漏分派 kind）。
   - e2e_expect_diag（失败路径，亚稳定契约）：src → walk -1 →
     context 托管 diags 向量逐条 {级别, 文本, 行:列} 断言。文本断言
     用 strstr 子串（诊断文案演进不破用例）；位置断言精确到
     行:列。结构调整导致的合理位移经逐条归因后调整用例（输出
     快照通道不许漂）。

   复用 golden_env_t（sema_golden.h）：allocator / engine / sema
   三件套 + RAII 式销毁。 */
#ifndef CLUX_TESTS_SEMA_E2E_H_
#define CLUX_TESTS_SEMA_E2E_H_

#include "engine/diag.h"
#include "parser/parser.h"
#include "parser/program.h"
#include "parser/unparse.h"
#include "sema/sema.h"
#include "sema_golden.h"
#include <gtest/gtest.h>
#include <string.h>

/* 失败路径断言单元：级别 + 文本子串 + 位置（行:列，1 起）。 */
typedef struct {
  clux_diag_level_t level;
  const char *text;
  int line;
  int col;
} e2e_diag_t;

/* 成功路径：源码字符串进 → 归一化输出源码字符串出，逐字节断言。
   前置：解析零错误 + walk 成功 + emit 产出非空 program_t。
   所有权：walk 消耗输入树；program_t/delete_string 由本函数收口。 */
[[maybe_unused]] static void
e2e_expect_src(golden_env_t *env, const char *src, const char *expect) {
  allocator_t *a = env->a;
  parser_t *p = create_parser(a, "e2e.clux", src);
  ASSERT_NE(p, nullptr) << "src=" << src;
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr) << "src=" << src;
  ASSERT_EQ(vec_get_size(parser_get_error(p)), 0u)
      << "src 必须先过解析门禁, src=" << src;
  ASSERT_EQ(sema_walk(env->sema, ast), 0)
      << "黑盒成功路径要求 walk 全绿, src=" << src;
  program_t *program = sema_emit(env->sema);
  ASSERT_NE(program, nullptr) << "src=" << src;
  node_t *decls = program_get_decls(program);
  ASSERT_NE(decls, nullptr) << "src=" << src;
  string_t *text = node_unparse(decls, a, nullptr);
  ASSERT_NE(text, nullptr) << "src=" << src;
  EXPECT_STREQ(string_get_data(text), expect) << "src=" << src;
  delete_string(&text);
  delete_program(&program);
  delete_parser(&p); /* ast 已被 walk 消耗，不释放 */
}

/* 失败路径：walk 必须失败（-1），diags 向量与期望清单逐条比对
   （条数相等 + 级别/文本子串/行:列 精确）。 */
[[maybe_unused]] static void e2e_expect_diag(golden_env_t *env,
                                             const char *src,
                                             const e2e_diag_t *diags,
                                             int count) {
  allocator_t *a = env->a;
  parser_t *p = create_parser(a, "e2e.clux", src);
  ASSERT_NE(p, nullptr) << "src=" << src;
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr) << "src=" << src;
  ASSERT_EQ(vec_get_size(parser_get_error(p)), 0u)
      << "src 必须先过解析门禁, src=" << src;
  EXPECT_EQ(sema_walk(env->sema, ast), -1)
      << "黑盒失败路径要求 walk 报错, src=" << src;
  EXPECT_TRUE(clux_context_diag_has_error(env->ctx)) << "src=" << src;
  size_t got = clux_context_diag_count(env->ctx);
  EXPECT_EQ(got, (size_t)count)
      << "diag 条数不匹配, got=" << got << " want=" << count << ", src=" << src;
  for (int i = 0; i < count && (size_t)i < got; i++) {
    const clux_diag_t *d = clux_context_get_diag(env->ctx, (size_t)i);
    ASSERT_NE(d, nullptr) << "diag[" << i << "], src=" << src;
    EXPECT_EQ(clux_diag_get_level(d), diags[i].level)
        << "diag[" << i << "] 级别不匹配, src=" << src;
    const clux_error_t *e = clux_diag_get_error(d);
    ASSERT_NE(e, nullptr) << "diag[" << i << "], src=" << src;
    EXPECT_NE(strstr(error_get_message((clux_error_t *)e), diags[i].text),
              nullptr)
        << "diag[" << i << "] 文本不含 \"" << diags[i].text << "\", got=\""
        << error_get_message((clux_error_t *)e) << "\", src=" << src;
    const location_t *loc = error_get_location((clux_error_t *)e);
    ASSERT_NE(loc, nullptr) << "diag[" << i << "], src=" << src;
    EXPECT_EQ((int)loc->begin.line, diags[i].line)
        << "diag[" << i << "] 行号不匹配, src=" << src;
    EXPECT_EQ((int)loc->begin.column, diags[i].col)
        << "diag[" << i << "] 列号不匹配, src=" << src;
  }
  delete_parser(&p); /* ast 已被 walk 消耗（失败路径同样），不释放 */
}

#endif /* CLUX_TESTS_SEMA_E2E_H_ */

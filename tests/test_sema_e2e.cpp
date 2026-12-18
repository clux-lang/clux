/* sema 端到端黑盒冒烟（US202612090001 批0 T0.1）：走通
   e2e_expect_src / e2e_expect_diag 双通道。语料全量提炼在 T0.2/T0.3
   （81 处既有 golden/test_error 引用），本文件只固化通道自证的
   1-2 条冒烟（delta-design §2.8）。纯黑盒纪律：断言只含源码文本、
   归一化输出与 diag，不引用任何 pass 名/表位/内部结构。 */
#include "sema_e2e.h"

#include <gtest/gtest.h>

/* 成功路径冒烟：var 推断显式化 + 字面量后缀全链落盘
   （与 test_pass_output VarOnlyEndToEndGolden 同锚点，但经
   sema_walk/emit 全黑盒通道驱动）。US202612180001 T3.2：export
   保活（prune 剪除归因），期望同步 export 前缀。 */
TEST(SemaE2eTest, SrcChannelVarExplicitGolden) {
  golden_env_t env;
  golden_env_create(&env);
  e2e_expect_src(&env, "export var x = 1;\n", "export var x: i32 = 1i32;\n");
  golden_env_destroy(&env);
}

/* 失败路径冒烟：模块级同名重复声明逐条报错（级别/文本子串/行:列
   逐条精确；诊断文案属亚稳定通道，文本用子串断言）。 */
TEST(SemaE2eTest, DiagChannelDuplicateDeclarations) {
  golden_env_t env;
  golden_env_create(&env);
  /* 归因：duplicate 诊断定位在首次冲突声明的名字列（var 的 'x'
     处），非重复行的行首。 */
  const e2e_diag_t diags[] = {
      {CLUX_DIAG_ERROR, "duplicate declaration 'x'", 1, 5},
      {CLUX_DIAG_ERROR, "duplicate declaration 'x'", 2, 5},
  };
  e2e_expect_diag(&env,
                  "var x: i32 = 1;\n"
                  "var x: i32 = 2;\n"
                  "var x: i32 = 3;\n",
                  diags,
                  2);
  golden_env_destroy(&env);
}

/* T0.2 语料已固化至 test_sema_e2e_src.cpp（12 例全量快照），
   临时 E2eDump 已按计划删除。 */

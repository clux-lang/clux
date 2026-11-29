#include "sema/pass_ctx.h"

/* phase_c 检查期（identity 占位；delta-design 2.1 / delta-spec 6.7）
   实装批（T5/T11）：名字/类型/DFA 检查（check-2）。算法沿用现有
   sema_check_pass 重编排：物化/装饰器检查拆出（归语义期）、删
   逐块预扫描/frame_body_block、defer func 零特判（N1 已脱糖）；'$'
   名字检查面向用户源码 loc（synthetic 标记豁免编译器合成名）。产树
   写入 ctx->arena。 */
node_t *pass_phase_c(pass_ctx_t *ctx, node_t *tree_in) {
  (void)ctx;
  return tree_in;
}

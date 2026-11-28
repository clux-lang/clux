#include "sema/pass_ctx.h"

/* S4 check（B0 identity 占位；delta-design 2.1 / delta-spec 6.7）
   实装批（T5）：名字/类型/DFA 检查。算法沿用现有 sema_check_pass
   重编排：物化/装饰器检查拆出（归 S1/S2）、删逐块预扫描/
   frame_body_block、defer func 零特判（S3 已脱糖）；'$' 名字检查
   面向用户源码 loc（synthetic 标记豁免编译器合成名）。产树写入
   ctx->arena。 */
node_t *pass_s4_check(pass_ctx_t *ctx, node_t *tree_in) {
  (void)ctx;
  return tree_in;
}

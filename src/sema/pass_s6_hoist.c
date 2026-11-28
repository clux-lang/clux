#include "sema/pass_ctx.h"

/* S6 hoist（B0 identity 占位；delta-design 2.1 / delta-spec 6.7）
   实装批（T7）：局部提升 + mangling（含深块同名提升消歧）。产树
   写入 ctx->arena。 */
node_t *pass_s6_hoist(pass_ctx_t *ctx, node_t *tree_in) {
  (void)ctx;
  return tree_in;
}

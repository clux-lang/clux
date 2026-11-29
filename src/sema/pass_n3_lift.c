#include "sema/pass_ctx.h"

/* N3 lift（identity 占位；delta-design 2.1 / delta-spec 6.7）
   实装批（T8）：局部提升 + mangling（含深块同名提升消歧）。产树
   写入 ctx->arena。 */
node_t *pass_n3_lift(pass_ctx_t *ctx, node_t *tree_in) {
  (void)ctx;
  return tree_in;
}

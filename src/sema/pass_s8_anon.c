#include "sema/pass_ctx.h"

/* S8 anon（B0 identity 占位；delta-design 2.1 / delta-spec 6.7）
   实装批（T9）：匿名具名化 + RAII dispose/lift/unwind。产树写入
   ctx->arena。 */
node_t *pass_s8_anon(pass_ctx_t *ctx, node_t *tree_in) {
  (void)ctx;
  return tree_in;
}

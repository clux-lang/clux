#include "sema/pass_ctx.h"

/* N5 anon_raii（identity 占位；delta-design 2.1 / delta-spec 6.7）
   实装批（T9）：匿名具名化 + RAII dispose/lift/unwind。产树写入
   ctx->arena。 */
node_t *pass_n5_anon_raii(pass_ctx_t *ctx, node_t *tree_in) {
  (void)ctx;
  return tree_in;
}

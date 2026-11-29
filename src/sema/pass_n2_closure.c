#include "sema/pass_ctx.h"

/* N2 closure（identity 占位；delta-design 2.1 / delta-spec 6.7）
   实装批（T7）：闭包退化——$closure$f$N/$callee$f$N/$env 协议沿用，
   每 pass 独立计数器 + 语义域隔离。产树写入 ctx->arena。 */
node_t *pass_n2_closure(pass_ctx_t *ctx, node_t *tree_in) {
  (void)ctx;
  return tree_in;
}

#include "sema/pass_ctx.h"

/* N4 method（identity 占位；delta-design 2.1 / delta-spec 6.7）
   实装批（T9）：struct 方法全局化（member_call 消除前提）。产树
   写入 ctx->arena。 */
node_t *pass_n4_method(pass_ctx_t *ctx, node_t *tree_in) {
  (void)ctx;
  return tree_in;
}

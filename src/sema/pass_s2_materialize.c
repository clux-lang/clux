#include "sema/pass_ctx.h"

/* S2 materialize（B0 identity 占位；delta-design 2.1 / delta-spec 6.7）
   实装批（T3）：泛型物化——按实例展开泛型声明，泛型装饰器随实例
   求值。产树写入 ctx->arena。 */
node_t *pass_s2_materialize(pass_ctx_t *ctx, node_t *tree_in) {
  (void)ctx;
  return tree_in;
}

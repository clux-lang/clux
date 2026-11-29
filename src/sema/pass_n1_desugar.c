#include "sema/pass_ctx.h"

/* N1 desugar（identity 占位；delta-design 2.1 / delta-spec 6.7）
   实装批（T6）：控制流脱糖——defer 改写为普通 func 对象 + scope
   defer 栈两层循环退出点展开；foreach 改写为索引 for。产树写入
   ctx->arena。 */
node_t *pass_n1_desugar(pass_ctx_t *ctx, node_t *tree_in) {
  (void)ctx;
  return tree_in;
}

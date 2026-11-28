#include "sema/pass_ctx.h"

/* S1 comptime（B0 identity 占位；delta-design 2.1 / delta-spec 6.7）
   实装批（T2）：comptime var/if/foreach 求值与剪枝，非泛型装饰器
   求值在此完成（泛型装饰器按实例延迟到 S2）。产树写入 ctx->arena，
   合成名经 ctx 取号（synth_seq 每 pass 独立语义域）。 */
node_t *pass_s1_comptime(pass_ctx_t *ctx, node_t *tree_in) {
  (void)ctx;
  return tree_in;
}

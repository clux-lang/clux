#include "sema/pass_ctx.h"
#include "sema/pipeline.h"
#include "sema/sema.h"
#include "engine/diag.h"
#include "parser/node.h"

/* unused 检查层（US202612180001 delta-design §2.3 D3，表位 17，检查期
   收尾，PASS_IN_PLACE）：读引用登记表（ctx->uses，T1.1 基建）——
   use_registry_finalize 算活根可达闭包后：
   1. 死闭包按源码序报根 warning（实体名 + 引导动作，不阻断编译——
      纯 WARNING 不计 has_error，退出码与产物不受影响）；
   2. 可达函数未读形参 warning + 体内首插 `_ = <param>;` discard
      语句（#368 丢弃绑定通道）；合成函数 $ 前缀静默插不报；死函数
      形参不报不插。
   带错免检（delta-design §2.7 D7）：入口查 clux_context_diag_has_error
   ——上游任一层产出 ERROR 后本层 identity 直通（错误态下 warning 是
   二次噪声）。
   T2.1 骨架：层表占位 + identity（实装在 T2.3——warning + discard 插
   入）；T2.2 七层登记接线完成前登记表为空，finalize 空表 = 全体
   unreachable，实装必须晚于接线。 */

/* T2.2 白盒查询 seam（pipeline.h 注记）：生产恒 NULL。 */
static unused_use_probe_t g_use_probe = NULL;
static void *g_use_probe_user = NULL;

void pass_unused_set_probe(unused_use_probe_t probe, void *user) {
  g_use_probe = probe;
  g_use_probe_user = user;
}

node_t *pass_unused(pipe_ctx_t *ctx, node_t *tree_in) {
  if (!ctx || !ctx->arena || !ctx->engine || !tree_in) {
    return NULL;
  }
  /* T2.2 白盒查询 seam：登记接线断言通道（pipeline.h 注记）——带错
     免检分支之前回调，使带错态登记面同样可观测。生产恒 NULL 零开销。 */
  if (g_use_probe) {
    g_use_probe(ctx->uses, g_use_probe_user);
  }
  /* 带错免检放行（检查期收尾：上游诊断残留不放大为二次噪声；输出门
     sema_has_error 拦截产物）。 */
  if (clux_context_diag_has_error(ctx->engine)) {
    return tree_in;
  }
  if (node_get_kind(tree_in) != CLUX_NODE_PROGRAM) {
    clux_context_diag(ctx->engine,
                      CLUX_DIAG_ERROR,
                      node_get_location(tree_in),
                      "unused requires a program node");
    return NULL;
  }
  /* T2.1 骨架：identity 直通（T2.3 实装闭包计算 + warning + discard）。 */
  return tree_in;
}

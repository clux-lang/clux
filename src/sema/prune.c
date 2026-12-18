#include "sema/pass_ctx.h"
#include "sema/pipeline.h"
#include "sema/sema.h"
#include "sema/use_registry.h"
#include "engine/diag.h"
#include "parser/node.h"

/* prune 输出期剪枝层（US202612180001 delta-design §2.3 D3/§2.5 D5，
   表位 19，output 组首层，PASS_IN_PLACE）：读引用登记表——
   use_query_reachable 为 false 的死实体从 PROGRAM children 摘指针剔除
   （**不调 delete_node**——内存随包 arena 批回收，delta-design §2.5
   D5 硬规则）；类型声明（STMT_TYPE/ENUM/UNION/STRUCT/INTERFACE/
   CLASS）不剪；id 叶零改写；带错门 identity 直通（§2.7 D7：classdown
   报错场景下本层仍需独立门）。
   可达闭包在 unused 层（17）首次 finalize 后 reachable 位只读——本层
   零计算纯查询。
   T2.1 占位：层表占位 + identity（实装在 T3.2）；T2.1..T3.1期间
   登记表未实装 warning/prune 语义，identity 保证产物零变化。 */

node_t *pass_prune(pipe_ctx_t *ctx, node_t *tree_in) {
  if (!ctx || !ctx->arena || !ctx->engine || !tree_in) {
    return NULL;
  }
  /* 带错免检放行（段间独立门：unused 与 prune 分属两段，段间可能产生
     新 ERROR——classdown 报错场景下本层仍需自查）。 */
  if (clux_context_diag_has_error(ctx->engine)) {
    return tree_in;
  }
  if (node_get_kind(tree_in) != CLUX_NODE_PROGRAM) {
    clux_context_diag(ctx->engine,
                      CLUX_DIAG_ERROR,
                      node_get_location(tree_in),
                      "prune requires a program node");
    return NULL;
  }
  /* T2.1 占位：identity 直通（T3.2 实装死实体摘除）。 */
  return tree_in;
}

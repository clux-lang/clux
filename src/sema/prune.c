#include "sema/pass_ctx.h"
#include "sema/pipeline.h"
#include "sema/sema.h"
#include "sema/use_registry.h"
#include "engine/diag.h"
#include "parser/node.h"

#include "parser/node_func_decl.h"
#include "parser/node_stmt_func.h"
#include "parser/node_stmt_var.h"

/* prune 输出期剪枝层（US202612180001 delta-design §2.3 D3/§2.5 D5，
   表位 19，output 组首层，PASS_IN_PLACE）：读引用登记表——
   use_query_reachable 为 false 的死实体从 PROGRAM children 摘指针剔除
   （**不调 delete_node**——内存随包 arena 批回收，delta-design §2.5
   D5 硬规则：classdown REBUILD 产物树逐节点 delete 与 arena 批释放
   构成双重释放）；类型声明（STMT_TYPE/ENUM/UNION/STRUCT/INTERFACE/
   CLASS）不剪；id 叶零改写；带错门 identity 直通（§2.7 D7：classdown
   报错场景下本层仍需独立门）。
   可达闭包在 unused 层（17）首次 finalize 后 reachable 位只读——本层
   零计算纯查询（run_upto 点名到 prune 必经 unused，无跳层路径）。
   键协议（D2）：函数名叶文本 = $f$N（mount 取号 + use_alias 归并后
   canonical 键）；var 原名即键。未登记实体 = 无引用无豁免 = 不可达
   = 剪除候选（未消费合成体静默扫除，spec §5.30 规则 2）；豁免面
   （export/entry/magic/decorator/reflect）reachable 恒真零触碰。
   id 叶文本无 NUL 终止，经 location_get 复制到本 pass arena 门面
   （free no-op，随包批回收）。 */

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
  use_registry_t *uses = ctx->uses;
  if (!uses || !ctx->sema) {
    /* 登记表缺席（单测直调/嵌入场景）——无面可查，identity 直通。 */
    return tree_in;
  }
  allocator_t *scratch = pass_arena_facade(ctx->arena);
  if (!scratch) {
    clux_context_diag(ctx->engine, CLUX_DIAG_ERROR, NULL, "prune pass out of memory");
    return NULL;
  }
  /* 单遍原位剔除：摘指针不销毁（D5），i 不递进（vec_erase 反缩填位）。 */
  vec_t *children = node_get_children(tree_in);
  size_t idx = 0;
  while (idx < vec_get_size(children)) {
    node_t *stmt = (node_t *)vec_get(children, idx);
    if (!stmt) {
      idx++;
      continue;
    }
    node_kind_t kind = node_get_kind(stmt);
    node_t *name = NULL;
    if (kind == CLUX_NODE_STMT_FUNC) {
      node_t *decl = stmt_func_node_get_func_decl(stmt);
      name = decl ? func_decl_node_get_name(decl) : NULL;
    } else if (kind == CLUX_NODE_STMT_VAR) {
      name = stmt_var_node_get_name(stmt);
    } else {
      /* 类型声明/接口/import/extern/位域等非 registry 实体面——不剪。 */
      idx++;
      continue;
    }
    if (!name) {
      idx++;
      continue;
    }
    char *id = location_get(node_get_location(name), scratch);
    if (!id) {
      clux_context_diag(ctx->engine, CLUX_DIAG_ERROR, NULL, "prune pass out of memory");
      return NULL;
    }
    if (!use_query_reachable(uses, id)) {
      (void)vec_erase(children, idx); /* 摘指针；内存随包 arena 批回收 */
      continue;
    }
    idx++;
  }
  return tree_in;
}

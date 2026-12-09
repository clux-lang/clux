/* comptime 层（T2.2，US202612090001 delta-design §2.7.1 层表位 1）：
   语义期 comptime 归一——fixpoint 段收敛后首层（install/instantiate
   段层先于本表位安装，run_upto 计数天然包含）。编排三步，算法零改写
   自旧残段 pass_phase_a 前半部（实现留 semantic.c）：
   - 段收敛 prologue：实例体登记（pa_instance_bodies_register，T12
     修④，借用实参此时存活）→ 使用点折叠（pa_fold_sites，sites 指针
     即真相——收集后至折叠前树无结构变动）→ 被消费泛型定义摘除
     （pa_remove_consumed_defs，无实例模板保留供运行期兜底）→ 物化
     环境销毁摘空；
   - 步骤③：顶层 comptime var 定义摘除（倒序 vec_erase，语句整树即
     删）；
   - 步骤④ comptime 半部：嵌套位 comptime if 剪枝 / comptime foreach
     逐元素展开（phase_a_sweep_comptime，exec-1 环境完整后统一求值，
     匹配旧 walk 全量收集时序）。
   原位层（PASS_IN_PLACE，out == tree_in）：树归上游载体，本层新
   分配走 engine channel（与残段同通道，不依赖 pass arena）。失败自
   毁输入树返回 NULL；跨轮状态（genv/exec1/comptime 名表）失败交
   pass_phase_a_abort 单点回收（成功路径 genv 就地销毁摘空）。 */
#include "sema/pipeline.h"
#include "sema/sema_internal.h"

#include "engine/module.h"
#include "parser/node.h"
#include "parser/node_program.h"

node_t *pass_comptime(pipe_ctx_t *ctx, node_t *tree_in) {
  if (!ctx || !tree_in) {
    if (tree_in) {
      delete_node(&tree_in); /* 消耗输入树契约：失败路径同样销毁 */
    }
    return NULL;
  }
  clux_context_t *engine = ctx->engine;
  allocator_t *channel = clux_context_get_allocator(engine);
  clux_context_t *exec1 = ctx->exec1;
  pa_generic_env_t *genv = (pa_generic_env_t *)ctx->fixpoint;

  /* 段收敛三步 prologue：fixpoint 段（install/instantiate）出段即达
     ——旧轮循环收敛后三步同序迁入。失败时 genv 未销毁，交 abort
     单点回收（不在此双写清理路径）。 */
  if (pa_instance_bodies_register(ctx, genv) != 0) {
    delete_node(&tree_in);
    return NULL;
  }
  if (pa_fold_sites(genv, tree_in) != 0) {
    delete_node(&tree_in);
    return NULL;
  }
  pa_remove_consumed_defs(genv, tree_in);
  pa_generic_env_destroy(genv);
  allocator_free(channel, (void **)&genv);
  ctx->fixpoint = NULL;

  /* ③ comptime var 定义摘除：倒序 vec_erase（迭代器安全），语句
     整树即删。 */
  {
    vec_t *children = node_get_children(tree_in);
    for (size_t idx = vec_get_size(children); idx-- > 0;) {
      node_t *stmt = (node_t *)vec_get(children, idx);
      if (phase_a_is_comptime_var(stmt)) {
        node_t *removed = (node_t *)vec_erase(children, idx);
        delete_node(&removed);
      }
    }
  }

  /* ④ comptime 通道全树清扫（exec-1 环境已完整）：嵌套位 comptime
     if 统一剪枝 / 嵌套 comptime foreach 逐元素 body 块兄弟位展开。 */
  if (phase_a_sweep_comptime(ctx, exec1, channel, tree_in) != 0) {
    delete_node(&tree_in);
    return NULL;
  }
  return tree_in;
}

/* decorate 层（T2.2，US202612090001 delta-design §2.7.1 层表位 2）：
   步骤④ 装饰器半部——任意位置普通 var 装饰器材质化（func 值→value
   槽改写调用链、标记值→透传、TDZ 无初值→静默消费；func/type 级
   声明装饰器本批不动树，切换批收编）。旧单趟 sweep 已拆二（T2.2），
   本层只走 decorate 通道 walk（phase_a_sweep_decorate，算法零改写）；
   comptime var 跳过（恒顶层，comptime 层步骤③ 已摘除）。
   执行序重排注记：单趟 sweep 原在 classflat 之后，本层提前到其前
   ——decorate 只改 STMT_VAR 的 VALUE 槽（树结构不动），
   pa_lift_class_members 对 STMT_VAR 只改写 TYPE 槽（var 节点解壳
   平铺移动非克隆），作用对象不重叠，全树递归覆盖面等价（黑盒 e2e
   零 diff 裁断）。
   原位层（PASS_IN_PLACE，out == tree_in）：树归上游载体，本层新
   分配走 engine channel。失败自毁输入树返回 NULL；exec1 交 abort
   单点回收。 */
#include "sema/pipeline.h"
#include "sema/sema_internal.h"

#include "engine/module.h"
#include "parser/node.h"

node_t *pass_decorate(pipe_ctx_t *ctx, node_t *tree_in) {
  if (!ctx || !tree_in) {
    if (tree_in) {
      delete_node(&tree_in); /* 消耗输入树契约：失败路径同样销毁 */
    }
    return NULL;
  }
  allocator_t *channel = clux_context_get_allocator(ctx->engine);
  if (phase_a_sweep_decorate(ctx, ctx->exec1, channel, tree_in) != 0) {
    delete_node(&tree_in);
    return NULL;
  }
  return tree_in;
}

/* classflat 层（T2.2，US202612090001 delta-design §2.7.1 层表位 5）：
   步骤②e class 内部类型/属性平铺（#421q 退化第一步，实现见
   semantic.c，算法零改写）：class 体内 STMT_TYPE/STMT_VAR 解壳平铺为
   模块级声明（合成名 C$T/C$x，前插宿主 class 语句保
   declare-before-use），引用改写（类型位置裸名 + C.T/C::T/C.x/C::x
   限定形态）树上就地。泛型类留后续批次（对齐 ②d）。
   执行序重排注记：旧残段 ②e 在 ④ 装饰器材质化之后，T2.2 层序将
   decorate 层移到本层之前——decorate 只改 STMT_VAR 的 VALUE 槽、
   lift 只动 TYPE 槽并把 var 节点解壳移动（非克隆），作用对象不
   重叠（黑盒 e2e 零 diff 裁断）。
   原位层（PASS_IN_PLACE，out == tree_in）：新分配走 engine channel。
   失败自毁输入树返回 NULL；exec1 交 abort 单点回收。 */
#include "sema/pipeline.h"
#include "sema/sema_internal.h"

#include "engine/module.h"
#include "parser/node.h"

node_t *pass_classflat(pipe_ctx_t *ctx, node_t *tree_in) {
  if (!ctx || !tree_in) {
    if (tree_in) {
      delete_node(&tree_in); /* 消耗输入树契约：失败路径同样销毁 */
    }
    return NULL;
  }
  allocator_t *channel = clux_context_get_allocator(ctx->engine);
  if (phase_a_lift_class_members(ctx, channel, tree_in) != 0) {
    delete_node(&tree_in);
    return NULL;
  }
  return tree_in;
}

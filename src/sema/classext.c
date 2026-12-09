/* classext 层（T2.2，US202612090001 delta-design §2.7.1 层表位 3）：
   步骤②c extends 成员迁移展开（#409，delta-design §2.4）——仅
   class extends class：基类成员（含私有，pub 标志随 CLASS_MEMBER
   包装保留）深克隆前置拼进子类 BODY 头部，同名方法覆盖/同名属性
   遮罩（子类体后写者胜，类型可不同——属性是类型命名空间全局值，
   重写不触实例布局，2026-12-05 裁决）、同名字段/子类型报布局冲突、
   环检测按展开路径名字栈；展开前先递归展开基类（链式迁移），展开
   后清 EXTENDS 槽——固化树上无继承链信息（N1..N5/输出零感知）。
   语义期工作树原地改写，泛型收敛后（实例体不参与继承）。
   执行序重排注记：旧残段 ②b-门禁（gate_ctor_hooks）在本步骤之前，
   T2.2 层序将它移到 classhook 层（本层之后）——gate 是 fail-fast
   一次一条，declare-before-use 下基类总在子类前，首个违例仍命中
   原始声明，仅"前向 extends"罕见场景改判报错类名（黑盒 e2e 语料
   无此形态，零 diff 裁断）。
   原位层（PASS_IN_PLACE，out == tree_in）：实现见 semantic.c
   （phase_a_expand_extends，算法零改写），新分配走 engine channel。
   失败自毁输入树返回 NULL；exec1 交 abort 单点回收。 */
#include "sema/pipeline.h"
#include "sema/sema_internal.h"

#include "engine/module.h"
#include "parser/node.h"

node_t *pass_classext(pipe_ctx_t *ctx, node_t *tree_in) {
  if (!ctx || !tree_in) {
    if (tree_in) {
      delete_node(&tree_in); /* 消耗输入树契约：失败路径同样销毁 */
    }
    return NULL;
  }
  allocator_t *channel = clux_context_get_allocator(ctx->engine);
  if (phase_a_expand_extends(ctx, channel, tree_in) != 0) {
    delete_node(&tree_in);
    return NULL;
  }
  return tree_in;
}

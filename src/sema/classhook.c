/* classhook 层（T2.2，US202612090001 delta-design §2.7.1 层表位 4）：
   步骤②b-门禁 + ②d class 四钩子默认合成（实现见 semantic.c，算法
   零改写）：
   - gate（phase_a_gate_ctor_hooks）：构造钩子 __init__/__init_copy__/
     __assign__/__dispose__ 的 self 强制 out *T（批D 裁决 2026-12-09）
     ——fail-fast 一次一条。旧残段在 ②c 迁移之前执行（ extends 克隆
     副本带原 loc，事后扫描会双报）；T2.2 层序移到 classext 之后：
     declare-before-use 下基类总在子类前，首个违例仍命中原始声明，
     仅"前向 extends"罕见场景改判（黑盒 e2e 语料无此形态）；
   - synth（phase_a_synth_class_hooks，#410，delta-spec §5.16.1-3/4/5）：
     无显式 __init__ 合成默认构造（全字段含私有按声明序作参数 + 逐
     字段赋值）；无显式 __init_copy__/__assign__ 合成同体递归（逐字段
     self.f = o.f，全非 class 字段即 memcpy 等价的源头折算）；无显式
     __dispose__ 合成递归体（仅 class 值字段 #dispose(self.f)，全非
     class 字段退化空体）。显式定义覆盖（②c 迁入的继承方法天然按
     显式判定）；带 generics 的 class 不合成（实例体合成留后续批次）。
   原位层（PASS_IN_PLACE，out == tree_in）：新分配走 engine channel。
   失败自毁输入树返回 NULL；exec1 交 abort 单点回收。 */
#include "sema/pipeline.h"
#include "sema/sema_internal.h"

#include "engine/module.h"
#include "parser/node.h"

node_t *pass_classhook(pipe_ctx_t *ctx, node_t *tree_in) {
  if (!ctx || !tree_in) {
    if (tree_in) {
      delete_node(&tree_in); /* 消耗输入树契约：失败路径同样销毁 */
    }
    return NULL;
  }
  allocator_t *channel = clux_context_get_allocator(ctx->engine);
  if (phase_a_gate_ctor_hooks(ctx, channel, tree_in) != 0) {
    delete_node(&tree_in);
    return NULL;
  }
  if (phase_a_synth_class_hooks(ctx, channel, tree_in) != 0) {
    delete_node(&tree_in);
    return NULL;
  }
  return tree_in;
}

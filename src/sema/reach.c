/* reach 层——终态可达性分析（US202612180001 delta-design D5，表位 18，
   liveness 组，PASS_IN_PLACE）：classdown 之后、output 之前的终态树
   （类 C 形态：无 comptime/class/magic 派发/闭包退化物）上函数可达性
   分析——roots = keep 标记集合（D4 打标清单 + [[#keep()]] 用户标记），
   worklist BFS 传播 reachable，不可达 FUNC_DECL 报英文 WARNING（orig
   名，级联只报根）+ unused 标注；不剪枝（树结构零变化，D6 裁决）。

   本文件 T2.2 为骨架批：层表接入 + 带错门 identity 直通，分析实装
   随 T2.3 落地（roots/名表/BFS/标注全链）。带错免检门（D8）：入口查
   clux_context_diag_has_error——命中即 identity 直通（错树引用链不
   完整，可达性不可判，免检避免噪音诊断）。 */
#include "engine/context.h"
#include "sema/pipeline.h"

node_t *pass_reach(pipe_ctx_t *ctx, node_t *tree_in) {
  if (!ctx || !tree_in) {
    return tree_in;
  }
  /* D8 带错免检门：ERROR 级诊断已存在时 identity 直通——不报
     WARNING、不落标注；has_error 只数 ERROR 级（WARNING 天然不触发
     本门，D7 阻断语义）。 */
  if (clux_context_diag_has_error(ctx->engine)) {
    return tree_in;
  }
  /* T2.3 实装位：函数名表 + 引用邻接表（单遍扫树）→ roots BFS →
     不可达集合按源码序报根 + unused 标注。骨架批 identity。 */
  return tree_in;
}

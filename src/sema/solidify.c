/* solidify 层（T2.2，US202612090001 delta-design §2.7.1 层表位 6）：
   语义期收尾两步（实现见 semantic.c，算法零改写）：
   - ⑤ 全树按名折叠（solidify_fold_children）：命中 comptime 常量表的
     引用点替换为字面量（arena 终态节点，delete 工作树时 free 为
     no-op，归 arena destroy 批量释放）；
   - ⑥ 纯深克隆产固化树（solidify_clone_tree，零变换，经门面全部落
     进 work arena）+ 实例体固化树指针回填（T12 修④：克隆改变节点
     指针，物化体在固化树中的新指针按声明名匹配——拼名含 '$'，用户
     声明不可能撞名；匹配失败保持 NULL，约束判定按防御态跳过）；
   - 收尾：工作树销毁 + comptime 名表/exec-1 环境释放（T2.1 起三项
     跨轮状态由 install 层经 ctx 交付，本层消费后摘空；失败路径不
     清理，交 pass_semantic_abort 单点幂等回收）。
   重建层（PASS_REBUILD，out != tree_in）：shell 预建 work arena 挂
   ctx->arena，fold/clone 经 pass_arena_facade 全部落 work 随产物传
   下游；输入树由本层收尾自毁（shell 对输入包只批释放承载 arena，
   块表空无害）。
   T1.4 注记（US202612090001 §2.9）：⑦ typecheck 演算与 ⑧ T7a 收尾
   挂载已从旧 语义期 出列为管线第 7 表位 typecheck 层——调用点位
   等价平移（固化树产出之后、mount 挂载之前，下游 desugar 仍见 mount
   后树）。本层以固化树产物（⑥）收尾。 */
#include "sema/pipeline.h"
#include "sema/sema_internal.h"

#include "engine/module.h"
#include "parser/node.h"
#include "parser/node_program.h"

#include <string.h>

node_t *pass_solidify(pipe_ctx_t *ctx, node_t *tree_in) {
  if (!ctx || !tree_in) {
    if (tree_in) {
      delete_node(&tree_in); /* 消耗输入树契约：失败路径同样销毁 */
    }
    return NULL;
  }
  clux_context_t *engine = ctx->engine;
  allocator_t *channel = clux_context_get_allocator(engine);
  clux_context_t *exec1 = ctx->exec1;
  vec_t *names = ctx->comptime_names;
  /* ⑤ 折叠门面：字面量产物落 work arena（free no-op 协议）。 */
  allocator_t *facade = pass_arena_facade(ctx->arena);
  if (!facade) {
    clux_context_diag(engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    delete_node(&tree_in);
    return NULL;
  }
  if (solidify_fold_children(ctx, exec1, facade, names, tree_in) != 0) {
    delete_node(&tree_in);
    return NULL;
  }
  /* ⑥ 纯深克隆产固化树（零变换，经门面全部落进本 pass arena）。 */
  node_t *out = solidify_clone_tree(facade, tree_in);
  if (!out) {
    clux_context_diag(engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    delete_node(&tree_in);
    return NULL;
  }
  /* 实例体固化树指针回填（T12 修④）：克隆改变节点指针，物化体在固化
     树中的新指针按声明名匹配（拼名含 '$'，用户声明不可能撞名）；
     匹配失败保持 NULL（约束判定按防御态跳过）。 */
  {
    size_t top_count = program_node_get_stmt_count(out);
    for (size_t b = 0; b < vec_get_size(ctx->sema->instance_bodies); b++) {
      sema_instance_body_t *body =
          (sema_instance_body_t *)vec_get(ctx->sema->instance_bodies, b);
      body->inst_stmt = NULL;
      for (size_t t = 0; t < top_count && !body->inst_stmt; t++) {
        node_t *stmt = program_node_get_stmt(out, t);
        node_t *name_node = stmt ? sema_stmt_name_node(stmt) : NULL;
        if (!name_node) {
          continue;
        }
        char *text = location_get(node_get_location(name_node), channel);
        if (text && body->name && strcmp(text, body->name) == 0) {
          body->inst_stmt = stmt;
        }
        if (text) {
          allocator_free(channel, (void **)&text);
        }
      }
    }
  }
  /* 收尾：工作树销毁 + 名表/exec-1 释放。arena 替换节点（字面量）
     free 走门面 no-op 无泄漏，其内存归 arena destroy。三项跨轮状态
     由 install 层经 ctx 交付，此处消费后摘空（abort 单点幂等，防
     管线失败分支双重释放）。 */
  delete_node(&tree_in);
  for (size_t idx = 0; idx < vec_get_size(names); idx++) {
    char *name = (char *)vec_get(names, idx);
    allocator_free(channel, (void **)&name);
  }
  delete_vec(&names);
  ctx->comptime_names = NULL;
  delete_clux_context(&exec1);
  ctx->exec1 = NULL;
  return out;
}

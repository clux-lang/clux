#include "module/orchestrate.h"
#include "core/program.h"
#include "engine/context.h"
#include "engine/diag.h"
#include "module/graph.h"
#include "sema/pipeline.h"
#include "sema/sema.h"
#include "sema/sema_internal.h"
#include <string.h>

/* ---- 多模块编排器骨架（US202612160001 T1.5，delta-design §2.3/§2.4） ----
   建图 → 拓扑序逐模块三段（装配→编译→产 program）→ program 列表。
   pipeline 消耗输入树（含失败路径），故 AST 自图节点移交时摘除节点
   所有权（防图销毁 double free）；多模块 sema 用完即销毁（约束 8），
   program 于 out_allocator 独立存活。 */

int module_orchestrate(allocator_t *allocator,
                       clux_context_t *context,
                       const char *entry_path,
                       vec_t **out_programs) {
  if (!allocator || !context || !entry_path || !*entry_path || !out_programs) {
    return 1;
  }
  module_graph_t *graph = NULL;
  if (module_graph_build(allocator, context, entry_path, &graph) != 0) {
    return 1;
  }
  vec_t *order = module_graph_topo_order(graph);
  vec_t *programs = create_vec(allocator);
  if (!order || !programs) {
    clux_context_diag(
        context, CLUX_DIAG_ERROR, NULL, "orchestrator out of memory");
    delete_vec(&programs);
    delete_module_graph(&graph);
    return 1;
  }

  bool failed = false;
  for (size_t i = 0; i < vec_get_size(order) && !failed; i++) {
    module_node_t *node = vec_get(order, i);
    const char *stem = module_node_get_display_name(node);

    /* 装配段：预创建 engine module（stem 命名）挂 sema——同 stem 撞名
       诊断拒绝（T1.1 裁决①：context 层 create 同名返回 NULL，先显式查
       表给出语义化诊断而非 OOM 误报）。 */
    if (clux_context_get_module(context, stem)) {
      clux_context_diag(
          context, CLUX_DIAG_ERROR, NULL, "duplicate module name: '%s'", stem);
      failed = true;
      break;
    }
    clux_module_t *module = clux_context_create_module(context, stem, NULL);
    if (!module) {
      clux_context_diag(context,
                        CLUX_DIAG_ERROR,
                        NULL,
                        "failed to register module '%s'",
                        stem);
      failed = true;
      break;
    }
    clux_sema_t *sema = sema_create(context, allocator);
    if (!sema) {
      clux_context_diag(
          context, CLUX_DIAG_ERROR, NULL, "orchestrator out of memory");
      failed = true;
      break;
    }
    sema->module = module;

    /* AST 自图节点移交：pipeline 消耗输入树（含失败路径），摘除节点
       所有权防图销毁 double free（图销毁时该槽已空）。 */
    node_t *ast = module_node_get_ast(node);
    node->ast = NULL;
    if (!ast) {
      clux_context_diag(context,
                        CLUX_DIAG_ERROR,
                        NULL,
                        "module '%s' lacks a cached AST",
                        stem);
      sema_destroy(&sema);
      failed = true;
      break;
    }
    node_t *final = pipeline_run(sema, ast);
    if (!final || clux_context_diag_has_error(context)) {
      sema_destroy(&sema);
      failed = true;
      break;
    }
    program_t *program = pipeline_output(sema, final);
    /* sema 用完即销毁（约束 8）：program 于 out_allocator 独立存活，
       不借用 sema/final_arena/sema 状态。 */
    sema_destroy(&sema);
    if (!program) {
      failed = true;
      break;
    }
    program_set_module_name(program, stem);
    vec_push(programs, program);
  }

  delete_module_graph(&graph);
  if (failed) {
    /* 快速失败整体回收：已产出 program 逐个销毁，后续模块未编译（不
       级联二次错误）；诊断已在 context diag 表，由调用方统一打印。 */
    for (size_t i = 0; i < vec_get_size(programs); i++) {
      program_t *program = vec_get(programs, i);
      delete_program(&program);
    }
    delete_vec(&programs);
    return 1;
  }
  *out_programs = programs;
  return 0;
}

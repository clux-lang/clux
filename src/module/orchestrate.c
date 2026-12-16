#include "module/orchestrate.h"
#include "core/program.h"
#include "engine/context.h"
#include "engine/diag.h"
#include "engine/module.h"
#include "module/graph.h"
#include "parser/node_bitfield_decl.h"
#include "parser/node_class_decl.h"
#include "parser/node_enum_decl.h"
#include "parser/node_func_decl.h"
#include "parser/node_interface_decl.h"
#include "parser/node_stmt_bitfield.h"
#include "parser/node_stmt_class.h"
#include "parser/node_stmt_enum.h"
#include "parser/node_stmt_func.h"
#include "parser/node_stmt_interface.h"
#include "parser/node_stmt_struct.h"
#include "parser/node_stmt_type.h"
#include "parser/node_stmt_union.h"
#include "parser/node_stmt_var.h"
#include "parser/node_struct_decl.h"
#include "parser/node_union.h"
#include "sema/pipeline.h"
#include "sema/sema.h"
#include "sema/sema_internal.h"
#include <string.h>

/* ---- 多模块编排器骨架（US202612160001 T1.5，delta-design §2.3/§2.4） ----
   建图 → 拓扑序逐模块三段（装配→编译→产 program）→ program 列表。
   pipeline 消耗输入树（含失败路径），故 AST 自图节点移交时摘除节点
   所有权（防图销毁 double free）；多模块 sema 用完即销毁（约束 8），
   program 于 out_allocator 独立存活。 */

/* ---- T1.7 生产端：原始 AST 顶层声明名登记进 engine module ----
   exports/globals 名表供消费方 `mod::name` 门禁判别（值本体由各模块
   sema 管线登记进模块 scope 存活）。在 pipeline_run 之前用原始 AST
   登记：final 树已把函数名显式化为内部 id（$f$N），原始 AST 顶层
   名字才是用户名；VAR/TYPE/FUNC/STRUCT/UNION/ENUM/BITFIELD/CLASS/
   INTERFACE 九类覆盖顶层声明全集，export 访问器非 NULL 判导出。
   重复登记返回 false 无害。拓扑序保证先产后消——lib 完整登记后
   main 才开始编译。 */

static int orch_is_name_leaf(node_t *node) {
  return node && vec_get_size(node_get_children(node)) == 0 &&
         (node_get_kind(node) == CLUX_NODE_SYMBOL ||
          node_get_kind(node) == CLUX_NODE_LITERAL_IDENTIFIER);
}

static void orch_declare_symbols(allocator_t *allocator,
                                 clux_module_t *module,
                                 node_t *final) {
  for (size_t idx = 0; idx < vec_get_size(node_get_children(final)); idx++) {
    node_t *stmt = (node_t *)vec_get(node_get_children(final), idx);
    if (!stmt) {
      continue;
    }
    node_t *name = NULL;
    int exported = 0;
    switch (node_get_kind(stmt)) {
    case CLUX_NODE_STMT_TYPE:
      name = stmt_type_node_get_name(stmt);
      exported = stmt_type_node_get_export(stmt) != NULL;
      break;
    case CLUX_NODE_STMT_FUNC: {
      node_t *decl = stmt_func_node_get_func_decl(stmt);
      name = decl ? func_decl_node_get_name(decl) : NULL;
      exported = stmt_func_node_get_export(stmt) != NULL;
      break;
    }
    case CLUX_NODE_STMT_STRUCT: {
      node_t *decl = stmt_struct_node_get_struct_decl(stmt);
      name = decl ? struct_decl_node_get_name(decl) : NULL;
      exported = stmt_struct_node_get_export(stmt) != NULL;
      break;
    }
    case CLUX_NODE_STMT_CLASS: {
      node_t *decl = stmt_class_node_get_class_decl(stmt);
      name = decl ? class_decl_node_get_name(decl) : NULL;
      exported = stmt_class_node_get_export(stmt) != NULL;
      break;
    }
    case CLUX_NODE_STMT_UNION: {
      node_t *decl = stmt_union_node_get_union_decl(stmt);
      name = decl ? union_node_get_name(decl) : NULL;
      exported = stmt_union_node_get_export(stmt) != NULL;
      break;
    }
    case CLUX_NODE_STMT_ENUM: {
      node_t *decl = stmt_enum_node_get_enum_decl(stmt);
      name = decl ? enum_decl_node_get_name(decl) : NULL;
      exported = stmt_enum_node_get_export(stmt) != NULL;
      break;
    }
    case CLUX_NODE_STMT_BITFIELD: {
      node_t *decl = stmt_bitfield_node_get_bitfield_decl(stmt);
      name = decl ? bitfield_decl_node_get_name(decl) : NULL;
      exported = stmt_bitfield_node_get_export(stmt) != NULL;
      break;
    }
    case CLUX_NODE_STMT_INTERFACE: {
      node_t *decl = stmt_interface_node_get_interface_decl(stmt);
      name = decl ? interface_decl_node_get_name(decl) : NULL;
      exported = stmt_interface_node_get_export(stmt) != NULL;
      break;
    }
    case CLUX_NODE_STMT_VAR:
      name = stmt_var_node_get_name(stmt);
      exported = stmt_var_node_get_export(stmt) != NULL;
      break;
    default:
      break;
    }
    if (!orch_is_name_leaf(name)) {
      continue;
    }
    char *text = location_get(node_get_location(name), allocator);
    if (text) {
      clux_module_declare(module, text, exported ? true : false);
      allocator_free(allocator, (void **)&text);
    }
  }
}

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
    /* T1.7 生产端：原始 AST 顶层名登记（final 树已显式化为内部 id；
       拓扑序保证先于消费方编译）。 */
    orch_declare_symbols(allocator, module, ast);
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

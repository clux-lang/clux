/* sema 门面（T12 切换批重接线，codespec US202611280001 delta-design
   §2 四段模型）：sema_walk → pipeline_run（语义期 → 归一期
   desugar..hoist → 检查期 flowcheck），固化树存 sema->final_tree（final_arena
   持有，随 sema 销毁）；sema_emit → pipeline_output（输出期纯克隆，
   产全新 program_t）。旧 walk/emit 两阶段克隆器通道（hoist/per-site/
   closure/dispose 收集表体系）已随本批删除，收集/变换全部由管线各
   pass 在树内完成。 */
#include "sema/sema.h"
#include "engine/context.h"
#include "parser/node_bitfield_decl.h"
#include "parser/node_enum_decl.h"
#include "parser/node_func_decl.h"
#include "parser/node_interface_decl.h"
#include "parser/node_stmt_bitfield.h"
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
#include "sema/sema_internal.h"

clux_sema_t *sema_create(clux_context_t *ctx, allocator_t *out_allocator) {
  if (!ctx || !out_allocator) {
    return NULL;
  }
  allocator_t *allocator = clux_context_get_allocator(ctx);
  clux_sema_t *sema = allocator_alloc(allocator, sizeof(struct _clux_sema_t));
  sema->ctx = ctx;
  sema->out_allocator = out_allocator;
  sema->module = NULL;     /* runner 入口创建/复用 "main" 模块（pipeline.c） */
  sema->module_preset = 0; /* 仅编排器预绑模块置 1（orchestrate.c） */
  sema->walked = 0;
  sema->type_results = create_vec(allocator);
  sema->final_tree = NULL; /* pipeline_run 成功后由 final_arena 持有 */
  sema->return_type = NULL;
  sema->construct_in_var_value = 0;   /* typecheck 按槽位置位/清零（批F-2） */
  sema->construct_slot_target = NULL; /* 批F-3 到位判定：捕获即清 */
  sema->addr_of_out_slot = NULL; /* M2-1 改写门槽：实参位 *out 形参借
                                        用，实参演算完即清（typecheck.c） */
  sema->current_class_type = NULL; /* #412 可见性：方法体检查接入前恒 NULL */
  sema->dfa_entries = create_vec(allocator);
  sema->dfa_marks = create_vec(allocator);
  sema->dfa_frames = 0;
  sema->addr_of_exempt = 0; /* M1-4：check_expr 前后保存恢复配对 */
  sema_fixpoint_init(&sema->fixpoint, allocator); /* 不动点表（2.11） */
  sema->final_arena = NULL; /* 管线首次 run 后挂最终 arena（2.5） */
  sema->mount_arena = pass_arena_create(allocator, -1); /* 挂载文本通道
                                    （2.11）：串号 -1 不占 pass 建/销序 */
  /* 兼容表：generic_defs 恒空（新链路由 语义期 物化拼树处理，表不
     写入、循环零迭代）；const_defs 由 语义期 求值 comptime var 后写入
     （T12 修③——承载名字+类型供 typecheck 影子安装 / 初值合法性判别 /
     flowcheck 模块帧补收）；instance_bodies 由 语义期 物化收敛后写入
     （T12 修④——stmt/args 深克隆独立持有，供 typecheck §8.9 P12 约束
     判定 + 失败实例体剔除）。sema_destroy 逐条释放克隆。 */
  sema->generic_defs = create_vec(allocator);
  sema->const_defs = create_vec(allocator);
  sema->instance_bodies = create_vec(allocator);
  sema->out_gate_nodes = create_vec(allocator);
  sema->dead_disposes = create_vec(allocator);
  /* reach 层不可达报根表（US202612180001 v2 D5）：node_t* 纯借用、
     源码序、仅报根；reach 入口重建，destroy 只销壳。 */
  sema->unused_funcs = create_vec(allocator);
  /* T2.2（US202612160001）跨模块泛型实例化路由三表（收集请求/种子/
     已物化名登记），语义与所有权见 sema_internal.h 注记。 */
  sema->cross_requests = create_vec(allocator);
  sema->seed_instances = create_vec(allocator);
  sema->materialized_names = create_vec(allocator);
  if (!sema->mount_arena) {
    sema_destroy(&sema);
    return NULL;
  }
  return sema;
}

void sema_destroy(clux_sema_t **sema) {
  /* 生命周期链：sema 先于 ctx/engine 销毁（设计文档 §7.3），
     此处借用 ctx 的 allocator 释放本体依然安全。 */
  if (!sema || !*sema) {
    return;
  }
  clux_sema_t *self = *sema;
  allocator_t *allocator = clux_context_get_allocator(self->ctx);
  /* 管线最终 arena 先销毁：固化树（final_tree）归其批量释放
     （delta-design 2.5），不单独 free。挂载文本 arena 同批销毁。 */
  pass_arena_destroy(&self->final_arena);
  pass_arena_destroy(&self->mount_arena);
  /* 恒空兼容表：新链路不写入（防御性逐条释放链保留——若未来路径
     写入条目仍是正确的所有权语义）。 */
  for (size_t idx = 0; idx < vec_get_size(self->generic_defs); idx++) {
    sema_generic_def_t *def =
        (sema_generic_def_t *)vec_get(self->generic_defs, idx);
    allocator_free(allocator, (void **)&def->name);
    allocator_free(allocator, (void **)&def);
  }
  delete_vec(&self->generic_defs);
  for (size_t idx = 0; idx < vec_get_size(self->const_defs); idx++) {
    sema_const_def_t *def = (sema_const_def_t *)vec_get(self->const_defs, idx);
    allocator_free(allocator, (void **)&def->value.type_name);
    allocator_free(allocator, (void **)&def->name);
    allocator_free(allocator, (void **)&def);
  }
  delete_vec(&self->const_defs);
  for (size_t idx = 0; idx < vec_get_size(self->instance_bodies); idx++) {
    sema_instance_body_t *body =
        (sema_instance_body_t *)vec_get(self->instance_bodies, idx);
    if (body->stmt) {
      delete_node(&body->stmt); /* 泛型定义深克隆（T12 修④，独立持有） */
    }
    allocator_free(allocator, (void **)&body->base);
    allocator_free(allocator, (void **)&body->name);
    for (size_t p = 0; p < vec_get_size(body->param_names); p++) {
      char *param = (char *)vec_get(body->param_names, p);
      allocator_free(allocator, (void **)&param);
    }
    delete_vec(&body->param_names);
    for (size_t a = 0; a < vec_get_size(body->args); a++) {
      node_t *arg = (node_t *)vec_get(body->args, a);
      if (arg) {
        delete_node(&arg); /* 实参深克隆（T12 修④，独立持有） */
      }
    }
    delete_vec(&body->args);
    if (body->pack_arg) {
      delete_node(&body->pack_arg); /* 防御：语义期 不再填（恒 NULL） */
    }
    /* inst_stmt 借用固化树节点：final_arena 已于上方批量释放，
       不得触碰（防 use-after-free）。 */
    allocator_free(allocator, (void **)&body);
  }
  delete_vec(&self->instance_bodies);
  /* out 位置门禁已报节点表：纯借用（node 归固化树/arena），直接销壳 */
  delete_vec(&self->out_gate_nodes);
  /* M3-1 死析构表同款：条目纯借用，直接销壳 */
  delete_vec(&self->dead_disposes);
  /* reach 层不可达报根表同款（纯借用）：直接销壳 */
  delete_vec(&self->unused_funcs);
  /* T2.2 跨模块路由三表：请求条目双字符串独立持有；种子与已物化名
     条目为字符串本体，逐条释放后销壳（种子经 instantiate 消费清空，
     此处只兜底未消费残量）。 */
  for (size_t idx = 0; idx < vec_get_size(self->cross_requests); idx++) {
    sema_cross_request_t *req =
        (sema_cross_request_t *)vec_get(self->cross_requests, idx);
    allocator_free(allocator, (void **)&req->module_name);
    allocator_free(allocator, (void **)&req->inst_name);
    allocator_free(allocator, (void **)&req);
  }
  delete_vec(&self->cross_requests);
  for (size_t idx = 0; idx < vec_get_size(self->seed_instances); idx++) {
    char *seed = (char *)vec_get(self->seed_instances, idx);
    allocator_free(allocator, (void **)&seed);
  }
  delete_vec(&self->seed_instances);
  for (size_t idx = 0; idx < vec_get_size(self->materialized_names); idx++) {
    char *name = (char *)vec_get(self->materialized_names, idx);
    allocator_free(allocator, (void **)&name);
  }
  delete_vec(&self->materialized_names);
  /* 类型结果表条目全借用（node 归固化树/arena、type 归 context 托管），
     只释放外壳与条目本体 */
  for (size_t idx = 0; idx < vec_get_size(self->type_results); idx++) {
    sema_type_result_t *entry =
        (sema_type_result_t *)vec_get(self->type_results, idx);
    allocator_free(allocator, (void **)&entry);
  }
  delete_vec(&self->type_results);
  sema_fixpoint_destroy(&self->fixpoint); /* 不动点表（2.11） */
  /* DFA 条目（§8.6）：帧正常配对时已随帧清空，防御性兜底释放 */
  for (size_t idx = 0; idx < vec_get_size(self->dfa_entries); idx++) {
    sema_dfa_entry_t *entry =
        (sema_dfa_entry_t *)vec_get(self->dfa_entries, idx);
    allocator_free(allocator, (void **)&entry->name);
    allocator_free(allocator, (void **)&entry);
  }
  delete_vec(&self->dfa_entries);
  delete_vec(&self->dfa_marks);
  allocator_free(allocator, (void **)sema);
}

bool sema_has_error(const clux_sema_t *sema) {
  return sema ? clux_context_diag_has_error(sema->ctx) : false;
}

/* 不动点表访问器（2.11）：表内嵌 sema 生命周期，借用指针归 sema；
   语义期（typecheck 收尾挂载器）写入，closure/lift/method 与输出期消费。单测
   直测表 API 走此通道（可测试性接口授权）。 */
sema_fixpoint_t *sema_get_fixpoint(clux_sema_t *sema) {
  return sema ? &sema->fixpoint : NULL;
}

/* 固化树借用访问器（测试专用，可测试性接口授权）：类型结果表按固化
   树节点指针记录，emit 产物是纯克隆不进表——sema_get_node_type 断言
   须从固化树收集锚点。walk -1（含语义错误 fail-fast）返回 NULL，仅
   walk 成功后固化树非空。 */
node_t *sema_borrow_final_tree(clux_sema_t *sema) {
  return sema ? sema->final_tree : NULL;
}

void sema_record_node_type(clux_sema_t *sema, node_t *node, clux_type_t *type) {
  if (!sema || !node) {
    return;
  }
  for (size_t idx = 0; idx < vec_get_size(sema->type_results); idx++) {
    sema_type_result_t *entry =
        (sema_type_result_t *)vec_get(sema->type_results, idx);
    if (entry->node == node) {
      if (type) {
        entry->type = type;
      }
      return;
    }
  }
  allocator_t *allocator = clux_context_get_allocator(sema->ctx);
  sema_type_result_t *entry =
      allocator_alloc(allocator, sizeof(sema_type_result_t));
  entry->node = node;
  entry->type = type;
  (void)vec_push(sema->type_results, entry);
}

clux_type_t *sema_get_node_type(clux_sema_t *sema, node_t *node) {
  if (!sema || !node) {
    return NULL;
  }
  for (size_t idx = 0; idx < vec_get_size(sema->type_results); idx++) {
    sema_type_result_t *entry =
        (sema_type_result_t *)vec_get(sema->type_results, idx);
    if (entry->node == node) {
      return entry->type;
    }
  }
  return NULL;
}

/* 类型结果表按管线单轮生命周期治理（§8.5）：表键是节点指针，上一轮
   固化树释放后 malloc 地址复用会让残留表项假命中（同 sema 复跑管线
   时 mount 的 STMT_VAR TYPE 槽回填兜底由此读出上一轮的错误类型——
   RerunKeepsSameText 第 2 轮偶发 `var x: i32` 标注即此）。轮入口清
   表，表只描述本轮固化树；条目全借用，只释放条目本体。 */
void sema_clear_type_results(clux_sema_t *sema) {
  if (!sema) {
    return;
  }
  allocator_t *allocator = clux_context_get_allocator(sema->ctx);
  size_t size = vec_get_size(sema->type_results);
  while (size > 0) {
    sema_type_result_t *entry =
        (sema_type_result_t *)vec_erase(sema->type_results, size - 1);
    allocator_free(allocator, (void **)&entry);
    size--;
  }
  /* out 门禁已报节点表同理轮入口清空（同为节点指针键控的轮内状态，
     地址复用假命中会让本轮该报的门禁被跳过）；条目纯借用，直接弹出。 */
  size = vec_get_size(sema->out_gate_nodes);
  while (size > 0) {
    (void)vec_erase(sema->out_gate_nodes, size - 1);
    size--;
  }
  /* M3-1 死析构表同理（节点指针键控的轮内状态）：pipeline 每轮入口
     清空，条目纯借用直接弹出。 */
  size = vec_get_size(sema->dead_disposes);
  while (size > 0) {
    (void)vec_erase(sema->dead_disposes, size - 1);
    size--;
  }
  /* reach 层不可达报根表同理（final_tree 节点借用，旧树随轮销毁前
     悬空防读；reach 入口亦有重建，此处双保险）。 */
  size = vec_get_size(sema->unused_funcs);
  while (size > 0) {
    (void)vec_erase(sema->unused_funcs, size - 1);
    size--;
  }
}

/* ---- 声明元数据表（kind 为行、pass 为列） ----
   声明 kind 的元数据查询（名字槽/泛型槽）收敛为一张静态表：新增声明
   种类只填一行，漏填即查询返回 NULL（与原 switch default 等价），不会
   静默漂移。行 = node kind，列 = 各查询通道。name_of 同时是"已登记
   声明"判据（sema_decl_meta_of 据此筛掉非声明 kind）。 */
static node_t *sema_func_name_of(node_t *stmt) {
  node_t *decl = stmt_func_node_get_func_decl(stmt);
  return decl ? func_decl_node_get_name(decl) : NULL;
}

static node_t *sema_func_generics_of(node_t *stmt) {
  node_t *decl = stmt_func_node_get_func_decl(stmt);
  return decl ? func_decl_node_get_generics(decl) : NULL;
}

static node_t *sema_struct_name_of(node_t *stmt) {
  node_t *decl = stmt_struct_node_get_struct_decl(stmt);
  return decl ? struct_decl_node_get_name(decl) : NULL;
}

static node_t *sema_struct_generics_of(node_t *stmt) {
  node_t *decl = stmt_struct_node_get_struct_decl(stmt);
  return decl ? struct_decl_node_get_generics(decl) : NULL;
}

static node_t *sema_enum_name_of(node_t *stmt) {
  node_t *decl = stmt_enum_node_get_enum_decl(stmt);
  return decl ? enum_decl_node_get_name(decl) : NULL;
}

static node_t *sema_union_name_of(node_t *stmt) {
  node_t *decl = stmt_union_node_get_union_decl(stmt);
  return decl ? union_node_get_name(decl) : NULL;
}

static node_t *sema_union_generics_of(node_t *stmt) {
  node_t *decl = stmt_union_node_get_union_decl(stmt);
  return decl ? union_node_get_generics(decl) : NULL;
}

static node_t *sema_bitfield_name_of(node_t *stmt) {
  node_t *decl = stmt_bitfield_node_get_bitfield_decl(stmt);
  return decl ? bitfield_decl_node_get_name(decl) : NULL;
}

static node_t *sema_interface_name_of(node_t *stmt) {
  node_t *decl = stmt_interface_node_get_interface_decl(stmt);
  return decl ? interface_decl_node_get_name(decl) : NULL;
}

/* 泛型 interface 的 GENERICS 槽（§8.9 P17）：非空时走模板物化通道。 */
static node_t *sema_interface_generics_of(node_t *stmt) {
  node_t *decl = stmt_interface_node_get_interface_decl(stmt);
  return decl ? interface_decl_node_get_generics(decl) : NULL;
}

typedef struct {
  node_t *(*name_of)(node_t *stmt);
  node_t *(*generics_of)(node_t *stmt);
} sema_decl_meta_t;

/* VAR 是声明但无泛型，仅挂名通道。 */
static const sema_decl_meta_t g_sema_decl_meta[] = {
    [CLUX_NODE_STMT_VAR] = {stmt_var_node_get_name, NULL},
    [CLUX_NODE_STMT_TYPE] = {stmt_type_node_get_name,
                             stmt_type_node_get_generics},
    [CLUX_NODE_STMT_FUNC] = {sema_func_name_of, sema_func_generics_of},
    [CLUX_NODE_STMT_STRUCT] = {sema_struct_name_of, sema_struct_generics_of},
    [CLUX_NODE_STMT_ENUM] = {sema_enum_name_of, NULL},
    [CLUX_NODE_STMT_UNION] = {sema_union_name_of, sema_union_generics_of},
    [CLUX_NODE_STMT_BITFIELD] = {sema_bitfield_name_of, NULL},
    [CLUX_NODE_STMT_INTERFACE] = {sema_interface_name_of,
                                  sema_interface_generics_of},
};

/* 越界 / 未登记 kind 返回 NULL 行（等价于原 switch default）。 */
static const sema_decl_meta_t *sema_decl_meta_of(node_t *stmt) {
  node_kind_t kind = node_get_kind(stmt);
  if ((size_t)kind >= sizeof(g_sema_decl_meta) / sizeof(g_sema_decl_meta[0])) {
    return NULL;
  }
  return g_sema_decl_meta[kind].name_of ? &g_sema_decl_meta[kind] : NULL;
}

/* 按 node kind 分派取声明的泛型参数表（GENERIC_PARAMS），非泛型声明
   返回 NULL。typecheck 的 §8.9 约束检查按它对齐形参与实例实参。 */
node_t *sema_stmt_generics_node(node_t *stmt) {
  const sema_decl_meta_t *meta = sema_decl_meta_of(stmt);
  return meta && meta->generics_of ? meta->generics_of(stmt) : NULL;
}

int sema_walk(clux_sema_t *sema, node_t *program) {
  if (!sema) {
    return -1;
  }
  if (sema->walked) {
    clux_context_diag(
        sema->ctx, CLUX_DIAG_ERROR, NULL, "sema walk has already completed");
    return -1;
  }
  sema->walked = 1;
  if (!program || node_get_kind(program) != CLUX_NODE_PROGRAM) {
    clux_context_diag(sema->ctx,
                      CLUX_DIAG_ERROR,
                      program ? node_get_location(program) : NULL,
                      "sema walk requires a program node");
    return -1;
  }
  /* 本次 walk 的诊断从空表开始（sema 是 diag 通道的唯一写者；管线
     runner 不做 clear，由门面统一负责）。 */
  clux_context_clear_diags(sema->ctx);
  /* 管线全程（语义期 → 归一期 → 检查期）：runner 内部创建/复用
     "main" 模块、驱动全部 pass 并把最终固化树挂 final_arena。输入树
     被管线消耗（含失败路径），调用方不再负所有权责任。 */
  sema->final_tree = pipeline_run(sema, program);
  /* fail-fast（delta-design §5）：固化树缺失或任何 ERROR 级 diag
     即失败——旧"语义错误仍返回 0、由调用方查 has_error"协议废弃。 */
  if (!sema->final_tree || sema_has_error(sema)) {
    return -1;
  }
  return 0;
}

program_t *sema_emit(clux_sema_t *sema) {
  if (!sema || !sema->walked || sema_has_error(sema) || !sema->final_tree) {
    return NULL;
  }
  /* 输出期纯克隆：固化树 → 全新 program_t（out_allocator）。幂等——
     不消耗固化树，可重复调用，产物各自独立。 */
  return pipeline_output(sema, sema->final_tree);
}

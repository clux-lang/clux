#include "module/orchestrate.h"
#include "core/program.h"
#include "engine/context.h"
#include "engine/diag.h"
#include "engine/module.h"
#include "engine/scope.h"
#include "engine/value.h"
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

/* ---- T2.2 三阶段编排协议（delta-design §7①③） ----
   阶段1 拓扑序逐模块截断跑 pipeline_onion_run(.., "instantiate")：
   collect_cross_subscript 把 mod::Base[args] 未命中导出面的使用点登记
   进使用方 sema->cross_requests，树+sema 保留。
   阶段2 路由不动点（轮上限见 ORCH_ROUTING_MAX_ROUNDS）：聚合全部
   请求 → 目标模块 exports 无此实例名则造种子（按名查重）push 目标
   sema->seed_instances → 复跑目标截断至 instantiate（consume_seed_
   instances 物化 owned 实例 + inst_materialize 尾插物化体，归定义方）
   → clux_module_declare(target, inst_name, true) 扩充导出面 → 物化
   体内新跨模块请求并入下一轮。已满足请求零动作（消费方阶段3 全量跑
   时经 exports 命中建档 + fold 改写 mod::InstName）。
   阶段3 拓扑序逐模块全量 pipeline_run→pipeline_output→sema 销毁，
   program 独立存活。跨 run 幂等三面：const_defs 按名查重 /
   materialized_names 防物化体重复尾插 / exec-1 每轮重建。
   失败路径：截断/路由失败时树被管线消耗（slot.ast=NULL），未消耗树
   由 orch_slots_release 逐棵 delete；sema 随 slot 销毁。 */
#define ORCH_ROUTING_MAX_ROUNDS 64

typedef struct {
  clux_module_t *module;
  clux_sema_t *sema;
  node_t *ast; /* 存活树（管线消耗后置 NULL） */
} orch_slot_t;

/* 槽位整体回收（失败路径）：未消耗树逐棵销毁 + sema 销毁 + 壳释放。
   module 归 context 模块表，不在此销毁（同 T1.5 失败行为）。 */
static void orch_slots_release(allocator_t *allocator, vec_t **slots) {
  if (!slots || !*slots) {
    return;
  }
  vec_t *self = *slots;
  *slots = NULL;
  for (size_t i = 0; i < vec_get_size(self); i++) {
    orch_slot_t *slot = vec_get(self, i);
    if (slot->ast) {
      delete_node(&slot->ast);
    }
    if (slot->sema) {
      sema_destroy(&slot->sema);
    }
    allocator_free(allocator, (void **)&slot);
  }
  delete_vec(&self);
}

/* 按 engine module 名找槽（路由目标定位；模块全在槽表内，未知名在
   此报英文诊断）。失败返回 NULL（诊断已报/静默由 found 区分）。 */
static orch_slot_t *orch_slot_by_module(vec_t *slots, const char *name) {
  for (size_t i = 0; i < vec_get_size(slots); i++) {
    orch_slot_t *slot = vec_get(slots, i);
    if (strcmp(clux_module_get_name(slot->module), name) == 0) {
      return slot;
    }
  }
  return NULL;
}

/* ---- T2.3 reexport 传递闭包（F-04，delta-design §7③ 裁决③）----
   装配期导出面合并：装配 b 时把 reexport 目标 c 的 exports 并入 b 的
   exports/globals（两表同登走 clux_module_declare，幂等），`b::x`（x
   实为 c 导出、经 b reexport）在 b 的导出面自然命中，check 期
   check_module_member_value 零改动。门禁语义传递：只并导出面，c 未
   导出符号不进 b 面。拓扑序保证链式 reexport 传递闭包一轮成型——
   c 先装配、b 合并 c 面后 a 再合并 b 面即得 a→b→c 全闭包。 */

/* reexport 边的路径字面量（原始文本）取目标模块 stem：末段剥 .cx =
   目标 display_name（图内 stem 唯一，T1.1 裁决①，与 orch_slot_by_module
   的名键协议一致）。 */
static void orch_reexport_stem(char *out, size_t cap, const char *path) {
  const char *slash = strrchr(path, '/');
  const char *base = slash ? slash + 1 : path;
  size_t len = strlen(base);
  if (len > 3 && strcmp(base + len - 3, ".cx") == 0) {
    len -= 3;
  }
  if (len >= cap) {
    len = cap - 1;
  }
  memcpy(out, base, len);
  out[len] = '\0';
}

/* 阶段1 面合并：目标 exports 逐名 declare 进 b（本模块自有名登记在先，
   declare 重复无害；未命中槽位不可达——建图期已对缺失目标快速失败）。 */
static void orch_merge_reexport_faces(vec_t *slots,
                                      module_node_t *node,
                                      clux_module_t *module) {
  vec_t *edges = module_node_get_reexports(node);
  for (size_t e = 0; edges && e < vec_get_size(edges); e++) {
    module_reexport_edge_t *edge = vec_get(edges, e);
    char stem[256];
    orch_reexport_stem(stem, sizeof(stem), string_get_data(edge->path));
    orch_slot_t *target = orch_slot_by_module(slots, stem);
    if (!target) {
      continue;
    }
    vec_t *exports = clux_module_get_exports(target->module);
    for (size_t x = 0; exports && x < vec_get_size(exports); x++) {
      (void)clux_module_declare(
          module, (const char *)vec_get(exports, x), true);
    }
  }
}

/* 阶段3 值合并（裁决③"装配期"的时序修正：值由 check 层在全量跑才登记
   进模块 scope，故值借用登记只能在阶段3——目标全量跑之后、本模块全量
   跑之前；check/run 两侧仍共用合并后的单一面）。scope define 是所有权
   转移（delete_clux_scope 逐槽释放值），借用登记不可搬指针——按值形态
   重建副本：TYPE 值重建独立存储持有同一 clux_type_t*（context 级不朽
   对象、各值独立块无共享释放；raii 静态重放需 raw 解引用，shadow 副本
   会拿到 NULL）；其余 check 登记值天然 data==0 shadow，同型零存储重建。
   模板值跳过——AST 载荷借用目标模块已被全量跑消耗的树，跨模块泛型
   物化走 T2.2 路由面（泛型×reexport 不在本任务验收）。本模块自有名
   优先（scope 已有同名即跳过，不覆盖）。 */
static void orch_merge_reexport_values(vec_t *slots,
                                       module_node_t *node,
                                       clux_module_t *module,
                                       clux_context_t *context) {
  vec_t *edges = module_node_get_reexports(node);
  clux_scope_t *dst = clux_module_get_scope(module);
  if (!edges || !dst) {
    return;
  }
  clux_context_set_current_module(context, module); /* define 落 b 的 scope */
  for (size_t e = 0; e < vec_get_size(edges); e++) {
    module_reexport_edge_t *edge = vec_get(edges, e);
    char stem[256];
    orch_reexport_stem(stem, sizeof(stem), string_get_data(edge->path));
    orch_slot_t *target = orch_slot_by_module(slots, stem);
    if (!target) {
      continue;
    }
    clux_scope_t *src = clux_module_get_scope(target->module);
    vec_t *exports = clux_module_get_exports(target->module);
    for (size_t x = 0; exports && x < vec_get_size(exports); x++) {
      const char *name = (const char *)vec_get(exports, x);
      if (clux_scope_get(dst, name)) {
        continue;
      }
      clux_value_t *found = src ? clux_scope_get(src, name) : NULL;
      if (!found) {
        continue; /* 模板值等无 scope 值者不复制（面命中、值通道归 T2.2） */
      }
      clux_type_t *vt = clux_value_get_type(found);
      clux_type_kind_t kind = clux_type_get_kind(vt);
      if (kind == CLUX_TYPE_TYPE) {
        clux_type_t *described = *(clux_type_t **)clux_value_get_raw(found, 0);
        (void)clux_context_create_type_value(context, described, name, NULL);
      } else if (kind != CLUX_TYPE_TYPE_TEMPLATE &&
                 kind != CLUX_TYPE_FUNC_TEMPLATE) {
        (void)clux_context_create_value(context, vt, 0, name, NULL);
      }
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
  vec_t *slots = create_vec(allocator);
  if (!order || !programs || !slots) {
    clux_context_diag(
        context, CLUX_DIAG_ERROR, NULL, "orchestrator out of memory");
    delete_vec(&programs);
    delete_vec(&slots);
    delete_module_graph(&graph);
    return 1;
  }

  /* ---- 早期全量注册（US202612170001 §5.26 规则 2：注册与填充两阶段）
     ---- 图构建后、任何模块 pipeline 启动前，按槽位序遍历全图节点完成
     create_module 全量注册——此后任意时刻全模块名可解析（消费方
     `A::b` 不因使用方先于依赖方处理而 miss），同 stem 撞名在此立即
     诊断拒绝（诊断通道与文案不变，时机前移到图构建后）。注册只建
     名字→模块映射；内容填充（exports/scope/符号登记）仍随拓扑序
     阶段1 装配进行。 */
  bool failed = false;
  for (size_t i = 0; i < vec_get_size(order) && !failed; i++) {
    module_node_t *node = vec_get(order, i);
    const char *stem = module_node_get_display_name(node);
    if (clux_context_get_module(context, stem)) {
      clux_context_diag(
          context, CLUX_DIAG_ERROR, NULL, "duplicate module name: '%s'", stem);
      failed = true;
      break;
    }
    if (!clux_context_create_module(context, stem, NULL)) {
      clux_context_diag(context,
                        CLUX_DIAG_ERROR,
                        NULL,
                        "failed to register module '%s'",
                        stem);
      failed = true;
      break;
    }
  }
  if (failed) {
    /* 注册失败（撞名/OOM）：尚未建任何槽位，只回收图与容器。模块表
       归 context 持有，不在此销毁（同 T1.5 失败行为）。 */
    delete_module_graph(&graph);
    delete_vec(&programs);
    delete_vec(&slots);
    return 1;
  }

  /* ---- 阶段1：装配 + 截断跑到 instantiate 收集跨模块请求 ---- */
  for (size_t i = 0; i < vec_get_size(order) && !failed; i++) {
    module_node_t *node = vec_get(order, i);
    const char *stem = module_node_get_display_name(node);
    /* 注册已前移（图构建后全量完成）：装配循环改为取既有 module 做
       内容填充（sema 绑定/source_buf/符号登记/截断跑）。命中是
       注册循环的既定事实，miss 不可达——防御性诊断快速失败。 */
    clux_module_t *module = clux_context_get_module(context, stem);
    if (!module) {
      clux_context_diag(context,
                        CLUX_DIAG_ERROR,
                        NULL,
                        "module '%s' is not registered",
                        stem);
      failed = true;
      break;
    }
    clux_sema_t *sema = sema_create(context, allocator);
    orch_slot_t *slot =
        sema ? allocator_alloc(allocator, sizeof(orch_slot_t)) : NULL;
    if (!sema || !slot) {
      if (slot) {
        allocator_free(allocator, (void **)&slot);
      }
      if (sema) {
        sema_destroy(&sema);
      }
      clux_context_diag(
          context, CLUX_DIAG_ERROR, NULL, "orchestrator out of memory");
      failed = true;
      break;
    }
    sema->module = module;
    sema->module_preset = 1; /* 编排器预绑（US202612170001 T3.1）：
                                engine 侧模块值镜像只在编排器会话启用；
                                pipeline 惰性兜底路径保持 0 */
    /* T2.2 生命周期修复：program AST 的 location offset 指向源码缓冲，
       graph 销毁不得早于 program 消费——所有权移交 context 持有的
       module（生命周期覆盖 program 消费期），节点指针置空免遭
       delete_module_graph 二次释放。 */
    clux_module_set_source_buf(module, node->source_buf);
    node->source_buf = NULL;
    node_t *ast = module_node_get_ast(node);
    node->ast = NULL;
    if (!ast) {
      clux_context_diag(context,
                        CLUX_DIAG_ERROR,
                        NULL,
                        "module '%s' lacks a cached AST",
                        stem);
      sema_destroy(&sema);
      allocator_free(allocator, (void **)&slot);
      failed = true;
      break;
    }
    /* T1.7 生产端：原始 AST 顶层名登记（final 树已显式化为内部 id；
       拓扑序保证先于消费方编译）。本模块自有名登记在先，T2.3 面合并
       随后并入 reexport 目标导出面（闭包一轮成型）。 */
    orch_declare_symbols(allocator, module, ast);
    orch_merge_reexport_faces(slots, node, module);
    slot->module = module;
    slot->sema = sema;
    slot->ast = ast;
    vec_push(slots, slot); /* 先入表：失败路径统一由 orch_slots_release 回收 */
    node_t *truncated = pipeline_onion_run(sema, ast, "instantiate");
    if (!truncated || clux_context_diag_has_error(context)) {
      slot->ast = NULL; /* 失败路径树已由管线消耗 */
      failed = true;
      break;
    }
    slot->ast = truncated;
  }

  /* ---- 阶段2：跨模块实例化路由不动点 ---- */
  vec_t *round_seeded = create_vec(allocator);
  if (!round_seeded) {
    clux_context_diag(
        context, CLUX_DIAG_ERROR, NULL, "orchestrator out of memory");
    failed = true; /* 槽位由 orch_slots_release 统一回收 */
  }
  size_t seeded_base = 0; /* round_seeded 已消费水位（declare 起点） */
  for (size_t round = 0; !failed && round < ORCH_ROUTING_MAX_ROUNDS; round++) {
    int seeded = 0;
    for (size_t i = 0; i < vec_get_size(slots) && !failed; i++) {
      orch_slot_t *slot = vec_get(slots, i);
      for (size_t r = 0;
           r < vec_get_size(slot->sema->cross_requests) && !failed;
           r++) {
        sema_cross_request_t *req = vec_get(slot->sema->cross_requests, r);
        orch_slot_t *target = orch_slot_by_module(slots, req->module_name);
        if (!target) {
          clux_context_diag(context,
                            CLUX_DIAG_ERROR,
                            &req->loc,
                            "cross-module instantiation references unknown "
                            "module '%s'",
                            req->module_name);
          failed = true;
          break;
        }
        /* 已满足（导出面命中——此前路由轮已 declare）：零动作，消费方
           阶段3 全量跑时建档。 */
        int satisfied = 0;
        vec_t *exports = clux_module_get_exports(target->module);
        for (size_t e = 0; exports && e < vec_get_size(exports); e++) {
          if (strcmp((const char *)vec_get(exports, e), req->inst_name) == 0) {
            satisfied = 1;
            break;
          }
        }
        if (satisfied) {
          continue;
        }
        /* 种子按名查重（同实例多次请求/多轮重复路由只造一次）。 */
        int queued = 0;
        for (size_t s = 0; s < vec_get_size(target->sema->seed_instances);
             s++) {
          if (strcmp((const char *)vec_get(target->sema->seed_instances, s),
                     req->inst_name) == 0) {
            queued = 1;
            break;
          }
        }
        if (queued) {
          continue;
        }
        size_t len = strlen(req->inst_name) + 1;
        char *seed = allocator_alloc(allocator, len);
        if (!seed) {
          clux_context_diag(
              context, CLUX_DIAG_ERROR, NULL, "orchestrator out of memory");
          failed = true;
          break;
        }
        memcpy(seed, req->inst_name, len);
        vec_push(target->sema->seed_instances, seed);
        vec_push(round_seeded,
                 req); /* 本轮 seed 名单：declare 只认实际物化者 */
        seeded = 1;
      }
    }
    if (failed || !seeded) {
      break;
    }
    /* 本轮有新种子：对全部持有种子的目标复跑截断（拓扑序），消费后
       declare 实例名扩充导出面（claux_module_declare 重复返回 false
       无害）。物化体内新跨模块请求并入下一轮。 */
    for (size_t i = 0; i < vec_get_size(slots) && !failed; i++) {
      orch_slot_t *target = vec_get(slots, i);
      if (vec_get_size(target->sema->seed_instances) == 0) {
        continue;
      }
      node_t *truncated =
          pipeline_onion_run(target->sema, target->ast, "instantiate");
      if (!truncated || clux_context_diag_has_error(context)) {
        target->ast = NULL; /* 失败路径树已由管线消耗 */
        failed = true;
        break;
      }
      target->ast = truncated;
    }
    if (failed) {
      break;
    }
    /* 种子已被 consume 清空——只对本轮实际 seed 的组合扩导出面
       （clux_module_declare 幂等）。不能遍历全部请求：re-run 期间物化
       体内新登记的请求尚未 seed，提前 declare 会让下一轮 satisfied 判
       定命中空名——跳过物化，消费方阶段3 解析悬空。 */
    for (size_t s = seeded_base; s < vec_get_size(round_seeded); s++) {
      sema_cross_request_t *req = vec_get(round_seeded, s);
      orch_slot_t *target = orch_slot_by_module(slots, req->module_name);
      if (target) {
        (void)clux_module_declare(target->module, req->inst_name, true);
      }
    }
    seeded_base = vec_get_size(round_seeded);
  }
  delete_vec(&round_seeded);
  if (!failed) {
    /* 收敛校验：所有请求的导出面命中（路由轮上限或种子物化失败遗留）
       ——未命中即报英文诊断快速失败，不进阶段3 让下游产生二次错误。 */
    for (size_t i = 0; i < vec_get_size(slots) && !failed; i++) {
      orch_slot_t *slot = vec_get(slots, i);
      for (size_t r = 0; r < vec_get_size(slot->sema->cross_requests); r++) {
        sema_cross_request_t *req = vec_get(slot->sema->cross_requests, r);
        orch_slot_t *target = orch_slot_by_module(slots, req->module_name);
        int satisfied = 0;
        vec_t *exports =
            target ? clux_module_get_exports(target->module) : NULL;
        for (size_t e = 0; exports && e < vec_get_size(exports); e++) {
          if (strcmp((const char *)vec_get(exports, e), req->inst_name) == 0) {
            satisfied = 1;
            break;
          }
        }
        if (!satisfied) {
          clux_context_diag(context,
                            CLUX_DIAG_ERROR,
                            &req->loc,
                            "cross-module instantiation of '%s' in module "
                            "'%s' did not resolve",
                            req->inst_name,
                            req->module_name);
          failed = true;
          break;
        }
      }
    }
  }

  /* ---- 阶段3：拓扑序逐模块全量跑 + 输出 ---- */
  for (size_t i = 0; i < vec_get_size(slots) && !failed; i++) {
    orch_slot_t *slot = vec_get(slots, i);
    /* T2.3 值合并先于本模块全量跑：目标模块（reexport 上游）已跑完、
       值已落其 module scope（context 持有，sema 销毁不波及），本模块
       check 层消费 `b::x` 时经合并后的单一面命中。slots 下标与 order
       一一对应（阶段1 同循环入表）。 */
    orch_merge_reexport_values(slots, vec_get(order, i), slot->module, context);
    module_node_t *node = vec_get(order, i);
    node_t *final = pipeline_run(slot->sema, slot->ast);
    slot->ast = NULL; /* 全量跑消耗输入树（含失败路径） */
    if (!final || clux_context_diag_has_error(context)) {
      failed = true;
      break;
    }
    program_t *program = pipeline_output(slot->sema, final);
    /* sema 用完即销毁（约束 8）：program 于 out_allocator 独立存活，
       不借用 sema/final_arena/sema 状态。 */
    sema_destroy(&slot->sema);
    slot->sema = NULL;
    if (!program) {
      failed = true;
      break;
    }
    /* T3.4（US202612160001，delta-spec §5.25）：module_name 覆写为图
       节点 key（项目根相对源码树路径）——pass_output 默认锚 engine 模块
       名 stem（跨模块解析用），cbe 侧落盘路径（out/src 同构）与 include
       镜像翻译的 base 段按路径协议消费；hash 以同函数同步重锚（保持
       name/hash 同源，跨模块符号前缀消歧唯一）。slots 下标与 order
       一一对应（阶段1 同循环入表），图存活至本循环结束。 */
    program_set_module_name(program, module_node_get_key(node));
    sema_anchor_module_hash(program, module_node_get_key(node));
    vec_push(programs, program);
  }

  delete_module_graph(&graph);
  orch_slots_release(allocator, &slots);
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

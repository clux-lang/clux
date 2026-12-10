#include "sema/onion.h"
#include "core/vec.h"
#include <string.h>

/* 洋葱引擎实现（US202612090001 delta-design §2.1-§2.4/§5.1-§5.2）。
   引擎只做三件事：层表组合（install/wrap/fixpoint 哨兵）、嵌套执行
   （call_next 递归下行 + after 逆序回栈）、失败 unwind（PKG_NULL 直
   传 + verify 违约边界销毁）。诊断与契约表归 pipeline.c/verify.c 装
   配点，引擎不触碰 pipe_ctx_t 字段（5.18.2 规则 5）。 */

struct _onion_t {
  allocator_t *alloc; /* 借用：层表/描述子/快照的分配通道 */
  vec_t *layers;      /* layer_desc_t* 逐条：安装序 = 嵌套执行序
                          （首装最外层），run 时整体快照成连续数组 */
  int open_fixpoint;  /* 最近未闭合 fixpoint_begin 的下标；-1 = 无
                          （嵌套段不支持：现网语义期仅一段） */
};

onion_t *onion_create(allocator_t *alloc) {
  if (!alloc) {
    return NULL;
  }
  onion_t *onion = allocator_alloc(alloc, sizeof(onion_t));
  if (!onion) {
    return NULL;
  }
  onion->alloc = alloc;
  onion->layers = create_vec(alloc);
  onion->open_fixpoint = -1;
  return onion;
}

static int onion_layer_count(const onion_t *onion) {
  return onion->layers ? (int)vec_get_size(onion->layers) : 0;
}

static layer_desc_t *onion_layer_at(onion_t *onion, int index) {
  return (layer_desc_t *)vec_get(onion->layers, (size_t)index);
}

void onion_destroy(onion_t **onion) {
  if (!onion || !*onion) {
    return;
  }
  onion_t *self = *onion;
  *onion = NULL;
  for (size_t idx = 0; idx < vec_get_size(self->layers); idx++) {
    layer_desc_t *desc = (layer_desc_t *)vec_get(self->layers, idx);
    allocator_free(self->alloc, (void **)&desc);
  }
  delete_vec(&self->layers);
  allocator_free(self->alloc, (void **)&self);
}

/* ---- 组合 API（5.18.3） ---- */

/* 安装期分配失败兜底：allocator 通道自带内存预算守护（超限 panic），
   此处不可达；防御性丢弃描述子时 install 直接 no-op。 */
static layer_desc_t *onion_desc_new(onion_t *onion) {
  layer_desc_t *desc = allocator_alloc(onion->alloc, sizeof(layer_desc_t));
  if (!desc) {
    return NULL;
  }
  memset(desc, 0, sizeof(*desc));
  return desc;
}

void onion_install(onion_t *onion, const char *name, layer_fn fn) {
  if (!onion || !name || !fn) {
    return;
  }
  layer_desc_t *desc = onion_desc_new(onion);
  if (!desc) {
    return;
  }
  desc->name = name;
  desc->kind = LAYER_SIMPLE;
  desc->fn = fn;
  vec_push(onion->layers, desc);
}

void onion_wrap(onion_t *onion,
                const char *target,
                const char *name,
                layer_hook_t before,
                layer_hook_t after) {
  if (!onion || !target || !name) {
    return;
  }
  for (int idx = 0; idx < onion_layer_count(onion); idx++) {
    layer_desc_t *desc = onion_layer_at(onion, idx);
    if (strcmp(desc->name, target) != 0) {
      continue;
    }
    if (desc->kind != LAYER_SIMPLE && desc->kind != LAYER_WRAP) {
      return; /* 哨兵不可套皮：fixpoint 段界不是变换层 */
    }
    /* 原位改写 = 合成层：换名 + 加钩刀；fn 与 verify 保留——内层实现
       与契约继承，被包裹层零改动（5.18.3 规则 8）。 */
    desc->name = name;
    desc->kind = LAYER_WRAP;
    desc->before = before;
    desc->after = after;
    return;
  }
}

void onion_fixpoint_begin(onion_t *onion,
                          const char *label,
                          int max_rounds,
                          converge_fn converge) {
  if (!onion || !label) {
    return;
  }
  layer_desc_t *desc = onion_desc_new(onion);
  if (!desc) {
    return;
  }
  desc->name = label;
  desc->kind = LAYER_FIXPOINT_BEGIN;
  /* 段参数寄存于 BEGIN，end 复制定稿到 END（END 才是轮驱动点） */
  desc->max_rounds = max_rounds > 0 ? max_rounds : 1;
  desc->converge = converge;
  desc->fixpoint_begin = onion_layer_count(onion); /* 自身下标 */
  vec_push(onion->layers, desc);
  onion->open_fixpoint = desc->fixpoint_begin;
}

void onion_fixpoint_end(onion_t *onion) {
  if (!onion || onion->open_fixpoint < 0) {
    return; /* begin 缺席 = API 误用，no-op */
  }
  layer_desc_t *begin = onion_layer_at(onion, onion->open_fixpoint);
  layer_desc_t *desc = onion_desc_new(onion);
  if (!desc) {
    return;
  }
  desc->name = begin->name; /* 段界哨兵对共享段 label（诊断指名源） */
  desc->kind = LAYER_FIXPOINT_END;
  desc->fixpoint_begin = onion->open_fixpoint;
  desc->max_rounds = begin->max_rounds;
  desc->converge = begin->converge;
  vec_push(onion->layers, desc);
  onion->open_fixpoint = -1;
}

void onion_layer_set_verify(onion_t *onion,
                            const char *name,
                            layer_verify_fn verify) {
  if (!onion || !name) {
    return;
  }
  for (int idx = 0; idx < onion_layer_count(onion); idx++) {
    layer_desc_t *desc = onion_layer_at(onion, idx);
    if (strcmp(desc->name, name) == 0) {
      if (desc->kind == LAYER_SIMPLE || desc->kind == LAYER_WRAP) {
        desc->verify = verify;
      }
      return;
    }
  }
}

/* ---- 执行（§5.1-§5.2） ---- */

pkg_t onion_pkg_destroy(pipe_ctx_t *ctx, pkg_t pkg) {
  (void)ctx; /* 预留：final_arena 挂载等归装配点，引擎只销毁 */
  /* T2.6（US202612090001）：ext_ast 外树（入口 parser 树形态）本体
     不属任何块表，arena 批释放管不到——destroy 时逐树销毁；正常
     产物树归块表，随 arena 同灭（禁逐节点销毁）。T2.2 起 solidify
     接手消耗外树，ext 标志经 REBUILD 层摘除，此处不再遇悬垂。 */
  if (pkg.ext_ast && pkg.ast) {
    delete_node(&pkg.ast);
  }
  if (pkg.arena) {
    pass_arena_t *arena = pkg.arena;
    pass_arena_destroy(&arena); /* 树随块表整批释放，禁逐节点销毁 */
  }
  return PKG_NULL;
}

/* 层边界契约（5.18.2 规则 6）：PKG_NULL 直传 unwind（层已自毁持有包，
 * §5.2）；verify 缺省（缺契约）或违约 = 边界快速失败——销毁本边界产物
 * 后返回 PKG_NULL，诊断指名层归 verify 钩刀/装配点。 */
static pkg_t
onion_boundary(layer_next_t *next, const layer_desc_t *desc, pkg_t out) {
  if (pkg_is_null(out)) {
    return out;
  }
  if (!desc->verify || !desc->verify(next->ctx, desc->name, out)) {
    return onion_pkg_destroy(next->ctx, out);
  }
  return out;
}

/* fixpoint 轮驱动（§2.4）：END 哨兵调收敛谓词；未收敛以截断子游标回跳
 * 重走段体 [begin+1, end)——子游标 count 截到 END 下标，段尾层 call_next
 * 即耗尽直传，不重入 END。收敛则续走段外下游：END 经主游标派发（index
 * 已越至其后），onion_call_next 续上首个段外层（段外层所有权随产物交
 * 出，T2.1 语义期装配实测钉死）。段内失败出段中止；达轮上限销毁产物报
 * 收敛失败（诊断归装配点，引擎只中止）。
 * 注记：首轮段体经主游标嵌套下行，其层帧滞留至整链末层返回——段内层
 * 的 after 段在末轮产物上会经首轮帧多执行一次（语义期段内层均为 before
 * 型变换薄壳、after 段空，§2.9；段内层禁用 after 段是批2 拆层约束）。 */
static pkg_t
onion_fixpoint_round(layer_next_t *next, const layer_desc_t *desc, pkg_t in) {
  pipe_ctx_t *ctx = next->ctx;
  pkg_t cur = in;
  int round = 1;
  for (;;) {
    if (!desc->converge || desc->converge(ctx)) {
      return onion_call_next(next, cur); /* 收敛：产物续走段外下游层 */
    }
    if (round >= desc->max_rounds) {
      return onion_pkg_destroy(ctx, cur); /* 轮上限：收敛失败 */
    }
    round++;
    /* 子游标 count = END 自身下标：派发已消费 END（index 越至其后），
     * 回跳段体是 [begin+1, end)，段尾层 call_next 即耗尽直传不重入 END。 */
    layer_next_t sub = {
        next->layers, next->index - 1, desc->fixpoint_begin + 1, ctx};
    pkg_t again = onion_call_next(&sub, cur);
    if (pkg_is_null(again)) {
      return PKG_NULL; /* 段内失败：已被销毁，直传出段 */
    }
    cur = again;
  }
}

pkg_t onion_call_next(layer_next_t *next, pkg_t in) {
  if (!next) {
    return in;
  }
  /* unwind 与耗尽共用直传：PKG_NULL 不分派层（失败下游不执行，
   * 5.18.2 规则 6）；游标越界 = 链尾。 */
  if (pkg_is_null(in) || next->index >= next->count) {
    return in;
  }
  pipe_ctx_t *ctx = next->ctx;
  const layer_desc_t *desc = &next->layers[next->index++];
  switch (desc->kind) {
  case LAYER_SIMPLE: {
    pkg_t out = desc->fn(ctx, in, next);
    return onion_boundary(next, desc, out);
  }
  case LAYER_WRAP: {
    pkg_t mid = desc->before ? desc->before(ctx, in) : in;
    if (pkg_is_null(mid)) {
      return mid; /* before 失败：before 已自毁持有包 */
    }
    pkg_t inner = desc->fn(ctx, mid, next);
    if (pkg_is_null(inner)) {
      return inner; /* 内层失败：跳过 after（§5.2） */
    }
    pkg_t out = desc->after ? desc->after(ctx, inner) : inner;
    return onion_boundary(next, desc, out);
  }
  case LAYER_FIXPOINT_BEGIN:
    return onion_call_next(next, in); /* 直传进段，帧驻留至出段 */
  case LAYER_FIXPOINT_END:
    return onion_fixpoint_round(next, desc, in);
  }
  return PKG_NULL; /* 不可达：kind 枚举全覆盖 */
}

/* 运行公共体：层表快照前 count 截断（onion_run 全量；onion_run_upto
 * 点名截断到目标层含该层，§4.2 语义）。 */
static pkg_t
onion_run_count(onion_t *onion, pipe_ctx_t *ctx, pkg_t in, int count) {
  /* 层表快照：vec 中的 desc 指针拍平成连续数组——栈游标 layers 形态
   * （§3.1）同时隔离安装期改动（run 中无 install，串行保证）。 */
  layer_desc_t *snapshot =
      allocator_alloc(onion->alloc, sizeof(layer_desc_t) * (size_t)count);
  if (!snapshot) {
    return onion_pkg_destroy(ctx, in);
  }
  for (int idx = 0; idx < count; idx++) {
    snapshot[idx] = *onion_layer_at(onion, idx);
  }
  layer_next_t next = {snapshot, count, 0, ctx};
  pkg_t out = onion_call_next(&next, in);
  allocator_free(onion->alloc, (void **)&snapshot);
  return out;
}

pkg_t onion_run(onion_t *onion, pipe_ctx_t *ctx, pkg_t in) {
  if (!onion || pkg_is_null(in)) {
    return PKG_NULL;
  }
  int count = onion_layer_count(onion);
  if (count == 0) {
    return in; /* 空管线直传 */
  }
  return onion_run_count(onion, ctx, in, count);
}

pkg_t onion_run_upto(onion_t *onion,
                     pipe_ctx_t *ctx,
                     pkg_t in,
                     const char *layer_name) {
  if (!onion || pkg_is_null(in) || !layer_name) {
    return PKG_NULL; /* 参数缺席 = 拒绝，不消费输入 */
  }
  for (int idx = 0; idx < onion_layer_count(onion); idx++) {
    if (strcmp(onion_layer_at(onion, idx)->name, layer_name) == 0) {
      return onion_run_count(onion, ctx, in, idx + 1); /* 含目标层 */
    }
  }
  return PKG_NULL; /* 未知名 = 拒绝，输入所有权仍在调用方 */
}

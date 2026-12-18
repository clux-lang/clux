#include "sema/pipeline.h"
#include "engine/diag.h"
#include "parser/node.h"
#include "sema/onion.h"
#include "sema/sema_internal.h"
#include "sema/use_registry.h"
#include "sema/verify.h"
#include <stdio.h>
#include <string.h>

/* ---- pass arena（pass_ctx.h 声明，delta-design 2.2 链协议的实载体） ---- */

/* arena 分配门面的当前目标（前向声明：destroy 摘空判定先于实现使用；
   单目标全局指针，runner 串行保证同一时刻仅一个 pass 活跃）。 */
static pass_arena_t *g_arena_facade_target;

/* 洋葱薄壳层的工作 arena 取号（T1.3）：单次 onion 运行内 0.. 单调，
   等价旧 runner 的 serial 0..N 序列；入口清零（串行假设同门面目标）。 */
static int g_pass_arena_serial;

pass_arena_t *pass_arena_create(allocator_t *channel, int serial) {
  if (!channel) {
    return NULL;
  }
  pass_arena_t *arena = allocator_alloc(channel, sizeof(pass_arena_t));
  arena->channel = channel;
  arena->blocks = create_vec(channel);
  arena->serial = serial;
  return arena;
}

void pass_arena_destroy(pass_arena_t **arena) {
  if (!arena || !*arena) {
    return;
  }
  pass_arena_t *self = *arena;
  *arena = NULL;
  if (g_arena_facade_target == self) {
    g_arena_facade_target = NULL; /* 门面目标随 arena 死亡摘空 */
  }
  allocator_t *channel = self->channel;
  for (size_t idx = 0; idx < vec_get_size(self->blocks); idx++) {
    void *block = vec_get(self->blocks, idx);
    allocator_free(channel, &block);
  }
  delete_vec(&self->blocks);
  allocator_free(channel, (void **)&self);
}

void *pass_arena_alloc(pass_arena_t *arena, size_t size) {
  if (!arena || size == 0) {
    return NULL;
  }
  void *block = allocator_alloc(arena->channel, size);
  if (!block) {
    return NULL;
  }
  vec_push(arena->blocks, block);
  return block;
}

size_t pass_arena_block_count(const pass_arena_t *arena) {
  return arena && arena->blocks ? vec_get_size(arena->blocks) : 0;
}

int pass_arena_serial(const pass_arena_t *arena) {
  return arena ? arena->serial : -1;
}

/* ---- arena 分配门面（pass_ctx.h 声明，T2） ----
   pass 产树经 create_node/create_vec 等 allocator_t 协议基建分配，
   门面把该通道重定向进本 pass arena：alloc 逐块登记（销毁权归
   arena destroy 批量释放），free no-op——产物树永不逐节点销毁。
   runner 串行驱动 pass，同一时刻仅一个门面目标活跃（全局指针，
   destroy 时若仍是目标则摘空防悬空）。 */

static void *pass_arena_facade_alloc(size_t size) {
  if (size == 0) {
    size = 1; /* allocator_alloc 对 NULL abort；零长请求兜底为 1 字节 */
  }
  return pass_arena_alloc(g_arena_facade_target, size);
}

static void pass_arena_facade_free(void *ptr) {
  (void)ptr; /* no-op：块销毁权归 arena destroy */
}

allocator_t *pass_arena_facade(pass_arena_t *arena) {
  if (!arena) {
    return NULL;
  }
  g_arena_facade_target = arena;
  /* 门面本体经 alloc 通道登记进同一 arena（同生共死）；其 free 是
     no-op，destroy 时随块表一并释放。 */
  return create_allocator(pass_arena_facade_alloc, pass_arena_facade_free);
}

/* ---- 合成名渲染（pass_ctx.h 声明） ---- */

char *pass_synth_name(pipe_ctx_t *ctx, const char *prefix) {
  if (!ctx || !prefix) {
    return NULL;
  }
  char buf[64];
  int written = snprintf(buf, sizeof(buf), "%s$%zu", prefix, ++ctx->synth_seq);
  if (written <= 0 || (size_t)written >= sizeof(buf)) {
    return NULL;
  }
  /* 合成名文本被树上 loc 跨 pass 借用（desugar 产物叶等），pass arena 在
     链交替中被销毁 → 须投 mount_arena 跨 pass 存活至输出期消解
     （sema_ident_leaf 同款通道协议；ctx->sema 缺席时兜底本 pass arena）。 */
  pass_arena_t *text_arena = (ctx->sema && ctx->sema->mount_arena)
                                 ? ctx->sema->mount_arena
                                 : ctx->arena;
  char *name = pass_arena_alloc(text_arena, (size_t)written + 1);
  if (!name) {
    return NULL;
  }
  memcpy(name, buf, (size_t)written + 1);
  return name;
}

/* ---- pass 表（四段模型固定执行序，delta-design 2.1：语义期 →
   归一期 desugar..hoist → 检查期 → 标注擦除；输出期产物形态不同，走
   pipeline_output 独立入口不占表位。T2.2（US202612090001 delta-design
   §2.7.1 层表）起表位 14 条目：1..5 comptime/decorate/classext/
   classhook/classflat（语义期五原位层——旧残段 语义期 拆层）、
   6 solidify（语义期收尾重建层，产物止步 ⑥ 固化树，T1.4 出列注记
   见 solidify.c）、7 typecheck（typecheck 演算 + T7a 挂载，
   pass_typecheck）、8..11 desugar..method、12 raii_anon、13 raii_lifecycle、
   14 raii_hoist（T2.3-c 拆层：旧单趟 raii anon_raii 三趟线性化）、
   15 flowcheck、16 erase_out、17 unused、18 classdown、19 prune——typecheck
   从 语义期 内部直调出列为独立层（T5 编排遗留形态解除），执行序
   与旧直调逐字同序（批3 命名迁移）。表位 16 擦除趟
   （US202612080001 E-0，US202612150001 M1-2 收窄）：out 修饰仅
   typecheck/flowcheck 检查期存活，DFA 结束后整树擦除——检查后产物
   零 out 前缀残留（运行期零变化的编译期延伸；#out 内建已删除，残余
   '#out' 在 typecheck 走 unknown-builtin 报错）。表位 17 unused 检查层（US202612180001 delta-design §2.3 D3）：
   读引用登记表算活根可达闭包→死闭包报根 warning + 未读形参
   warning/discard（T2.1 骨架 identity，T2.2 登记接线/T2.3 实装）。
   表位 18 退化趟（#547 class 纯化，自 17 顺移语义不变）：固化后
   STMT_CLASS→STMT_STRUCT 机械性语法糖转写——产出树零 class 形态，
   cbe 消费面零 class 可见。表位 19 prune 输出期剪枝层（US202612180001
   §2.3 D3/§2.5 D5，T3.2 实装死实体摘除）。golden 截断位经 onion_run_upto
   点名截断落地（T1.6：层表恒全量安装，表位→层名映射后运行期截断，
   语义与旧安装期裁表逐字等价） ---- */

typedef enum {
  PASS_REBUILD, /* 重建层：自建新 work arena 产新树，输入包随层销毁 */
  PASS_IN_PLACE, /* 原位层：分配通道 = 输入包 arena，新分配随包传出
                    （T1.5 归属内化——旧 absorb 特判根除） */
} pass_mode_t;

typedef struct {
  int id;
  const char *name;
  pass_mode_t mode; /* T1.5 形态声明（delta-design §2.2 pkg 内存纪律） */
  pass_fn fn;       /* 契约本体（旧 runner 直调的 pass 实现） */
  layer_fn shell;   /* T1.3 薄壳（onion 装配层，delta-design §2.9） */
} pass_slot_t;

static pkg_t shell_comptime(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next);
static pkg_t shell_decorate(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next);
static pkg_t shell_classext(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next);
static pkg_t shell_classhook(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next);
static pkg_t shell_classflat(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next);
static pkg_t shell_solidify(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next);
static pkg_t shell_typecheck(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next);
static pkg_t shell_desugar(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next);
static pkg_t shell_closure(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next);
static pkg_t shell_lift(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next);
static pkg_t shell_method(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next);
static pkg_t shell_anon(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next);
static pkg_t shell_lifecycle(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next);
static pkg_t shell_hoist(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next);
static pkg_t shell_flowcheck(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next);
static pkg_t shell_erase_out(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next);
static pkg_t shell_unused(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next);
static pkg_t shell_classdown(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next);
static pkg_t shell_prune(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next);

static const pass_slot_t g_pipeline[] = {
    {1, "comptime", PASS_IN_PLACE, pass_comptime, shell_comptime},
    {2, "decorate", PASS_IN_PLACE, pass_decorate, shell_decorate},
    {3, "classext", PASS_IN_PLACE, pass_classext, shell_classext},
    {4, "classhook", PASS_IN_PLACE, pass_classhook, shell_classhook},
    {5, "classflat", PASS_IN_PLACE, pass_classflat, shell_classflat},
    {6, "solidify", PASS_REBUILD, pass_solidify, shell_solidify},
    {7, "typecheck", PASS_IN_PLACE, pass_typecheck, shell_typecheck},
    {8, "desugar", PASS_REBUILD, pass_desugar, shell_desugar},
    {9, "closure", PASS_REBUILD, pass_closure, shell_closure},
    {10, "lift", PASS_IN_PLACE, pass_lift, shell_lift},
    {11, "method", PASS_IN_PLACE, pass_method, shell_method},
    {12, "anon", PASS_IN_PLACE, pass_anon, shell_anon},
    {13, "lifecycle", PASS_REBUILD, pass_lifecycle, shell_lifecycle},
    {14, "hoist", PASS_REBUILD, pass_hoist, shell_hoist},
    {15, "flowcheck", PASS_IN_PLACE, pass_flowcheck, shell_flowcheck},
    {16, "erase_out", PASS_REBUILD, pass_erase_out, shell_erase_out},
    {17, "unused", PASS_IN_PLACE, pass_unused, shell_unused},
    {18, "classdown", PASS_REBUILD, pass_classdown, shell_classdown},
    {19, "prune", PASS_IN_PLACE, pass_prune, shell_prune},
};

/* ---- 洋葱装配（T1.3，delta-design §2.9） ----
   pipeline_run/run_upto 内部重接线为洋葱管线：诸 pass 经薄壳层装入
   onion（安装序 = 四段序），执行序与逐 pass 协议逐字保持旧 runner
   （快照等价由黑盒 e2e 语料零 diff 验收）。薄壳 = before 型变换：
   调原 pass 实现 → 按 §2.2 pkg 内存纪律分流 → after 空直传 next；
   旧 pass_verify 契约内化进 pass_shell 先行校验（严格旧 runner 时
   序），onion 边界挂恒真适配器（边界复检对平移期等价闸不适用，
   Option 2 裁决）。T1.5 删除旧 runner 测试 seam pipeline_run_seq：
   其 absorb/arena 链交替协议已内化进层（见 pass_shell）。 */

/* 薄壳通用体：单层协议 = pkg 内存纪律的层内实现（§2.2，T1.5）。
   每层按表声明形态二分：
   - PASS_REBUILD：建 work arena（serial 单调）→ ctx->arena=work →
     pass 产新树 → 毁输入包携 {out,work}；pass 亦可 identity 返回
     （closure 无条目等"无面"形态），此时本层全部分配（含门面等技术块）
     必须可废弃——毁 work 直传输入包，树上不得有本层分配残留
     （旧 absorb 保守搬运特判就此根除，违约由 ASAN 黑盒抓取）。
   - PASS_IN_PLACE：不建 work——ctx->arena 直接复用输入包 arena，
     本层新分配（lift/method 提升项、mount 挂载改写等）天然落存活载体
     随包传出；产物必须即输入树（原位层无旧包分离销毁通道，重建
     需求由表形态声明承接）。入口包无 arena 仅链首前可发生（表位 1
     恒 REBUILD 产新树），防御拒绝。
   公共协议：per-pass ctx 三字段逐层赋值（pass_id/synth_seq=0/arena）；
   失败：未自报才补诊断（锚输入根 loc 快照，防 UAF）→ 毁本层载体 +
   毁输入包 → PKG_NULL（onion 引擎直传出 unwind，无双重释放）；
   契约先行校验先于销毁（Option 2 时序）。 */
static pkg_t pass_shell(pipe_ctx_t *ctx,
                        layer_next_t *next,
                        pkg_t in,
                        const pass_slot_t *slot) {
  location_t in_loc = *node_get_location(in.ast);
  pass_arena_t *work = NULL;
  if (slot->mode == PASS_REBUILD) {
    allocator_t *channel = clux_context_get_allocator(ctx->engine);
    work = pass_arena_create(channel, g_pass_arena_serial++);
    if (!work) {
      clux_context_diag(
          ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
      /* 未摘 ext 标：外树尚存，destroy 逐树销毁之 */
      return onion_pkg_destroy(ctx, in);
    }
    ctx->arena = work;
    /* T2.6：REBUILD 层 pass 接手消耗输入树（solidify 收尾自毁外树；
       表位 7+ REBUILD 输入树归 in.arena 块表随毁批释）——摘外树
       标防 downstream destroy 对已毁树悬垂 delete。 */
    in.ext_ast = false;
  } else {
    if (!in.arena) {
      clux_context_diag(ctx->engine,
                        CLUX_DIAG_ERROR,
                        NULL,
                        "pipeline in-place layer %s lacks input arena",
                        slot->name);
      return onion_pkg_destroy(ctx, in);
    }
    ctx->arena = in.arena;
  }
  ctx->pass_id = slot->id;
  ctx->synth_seq = 0;
  node_t *out = slot->fn(ctx, in.ast);
  if (!out) {
    /* pass 未自报错误时补管线级诊断（anchor 取输入树根快照——面向
       用户源码）；已报（语义错误 fail-fast 中止）则不级联。 */
    if (!clux_context_diag_has_error(ctx->engine)) {
      clux_context_diag(ctx->engine,
                        CLUX_DIAG_ERROR,
                        &in_loc,
                        "pipeline pass %s failed",
                        slot->name);
    }
    /* T2.6：pass 失败即已消耗输入树（表位 1..6 外树契约逐树自毁；
       表位 7+ 树归 in.arena 块表随毁批释）——摘外树标防 destroy
       对已毁树悬垂 delete。 */
    in.ext_ast = false;
    if (work) {
      pass_arena_destroy(&work);
    }
    return onion_pkg_destroy(ctx, in);
  }
  /* 契约先行校验（Option 2，严格旧 runner 时序：pass 产物即时检查，
     先于销毁）：旧 pass_verify 契约是"本 pass 出口残留物清除"谓词，
     非下游产物上的单调不变量（raii 合成节点可带 comptime 槽残影，
     verify(1) 在下游产物上假阳性实测）。违约即失败，诊断文本与旧
     runner 逐字同源。 */
  int verdict = pass_verify(slot->id, out);
  if (verdict != PASS_VERIFY_OK) {
    clux_context_diag(ctx->engine,
                      CLUX_DIAG_ERROR,
                      node_get_location(out),
                      "%s at pass %s boundary",
                      pass_verify_message(verdict),
                      slot->name);
    if (work) {
      pass_arena_destroy(&work);
    }
    return onion_pkg_destroy(ctx, in);
  }
  pkg_t handoff;
  if (slot->mode == PASS_IN_PLACE) {
    if (out != in.ast) {
      /* 形态违约（内部一致性）：产物树亦落输入包 arena，随包销毁
         即净，快速失败防下游消化跨载体树。 */
      clux_context_diag(ctx->engine,
                        CLUX_DIAG_ERROR,
                        node_get_location(out),
                        "pipeline in-place layer %s rebuilt the tree",
                        slot->name);
      return onion_pkg_destroy(ctx, in);
    }
    handoff = in; /* 分配已随 ctx->arena=in.arena 落存活载体 */
  } else {
    handoff.ast = out;
    handoff.ext_ast = false; /* REBUILD 产物归 work 块表，外树标志不承继 */
    if (out != in.ast) {
      onion_pkg_destroy(ctx, in);
      handoff.arena = work;
    } else {
      /* 重建层动态 identity（"无面"形态）：本层分配全为可废弃技术
         块（含门面），树上零分配残留——毁壳直传。 */
      pass_arena_destroy(&work);
      handoff.arena = in.arena;
    }
  }
  return onion_call_next(next, handoff);
}

static pkg_t shell_comptime(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  return pass_shell(ctx, next, in, &g_pipeline[0]);
}

static pkg_t shell_decorate(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  return pass_shell(ctx, next, in, &g_pipeline[1]);
}

static pkg_t shell_classext(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  return pass_shell(ctx, next, in, &g_pipeline[2]);
}

static pkg_t shell_classhook(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  return pass_shell(ctx, next, in, &g_pipeline[3]);
}

static pkg_t shell_classflat(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  return pass_shell(ctx, next, in, &g_pipeline[4]);
}

static pkg_t shell_solidify(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  return pass_shell(ctx, next, in, &g_pipeline[5]);
}

static pkg_t shell_typecheck(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  return pass_shell(ctx, next, in, &g_pipeline[6]);
}

static pkg_t shell_desugar(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  return pass_shell(ctx, next, in, &g_pipeline[7]);
}

static pkg_t shell_closure(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  return pass_shell(ctx, next, in, &g_pipeline[8]);
}

static pkg_t shell_lift(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  return pass_shell(ctx, next, in, &g_pipeline[9]);
}

static pkg_t shell_method(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  return pass_shell(ctx, next, in, &g_pipeline[10]);
}

static pkg_t shell_anon(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  return pass_shell(ctx, next, in, &g_pipeline[11]);
}

static pkg_t shell_lifecycle(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  return pass_shell(ctx, next, in, &g_pipeline[12]);
}

static pkg_t shell_hoist(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  return pass_shell(ctx, next, in, &g_pipeline[13]);
}

static pkg_t shell_flowcheck(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  return pass_shell(ctx, next, in, &g_pipeline[14]);
}

static pkg_t shell_erase_out(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  return pass_shell(ctx, next, in, &g_pipeline[15]);
}

static pkg_t shell_unused(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  return pass_shell(ctx, next, in, &g_pipeline[16]);
}

static pkg_t shell_classdown(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  return pass_shell(ctx, next, in, &g_pipeline[17]);
}

static pkg_t shell_prune(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  return pass_shell(ctx, next, in, &g_pipeline[18]);
}

/* 引擎边界恒真适配器（Option 2 配套）：旧 pass_verify 契约已内化进
   pass_shell 先行校验（严格旧 runner 时序与诊断），onion_boundary 的
   unwind 逆序复检（每层对下游末层产物）在平移期等价性闸下不适用
   ——契约是本 pass 出口谓词而非末层产物上的单调不变量。引擎要求
   每层挂 verify（缺契约 = 违约快速失败），故挂恒真占位。 */
static bool
pass_layer_boundary_noop(pipe_ctx_t *ctx, const char *layer_name, pkg_t out) {
  (void)ctx;
  (void)layer_name;
  (void)out;
  return true;
}

/* 洋葱入口（对旧 runner 的逐段对齐）：
   - 根校验/模块建立/type_results 清空 = 旧 runner 入口逐字同序；
   - onion 每 run 创建销毁（生命周期归单次运行，私有契约）；
   - 入口 pkg {program, 承载 arena}：输入 parser 树不属任何 pass
     arena，承载 arena 仅为满足表位 1..5 语义期原位层的 IN_PLACE
     非空 arena 检查（块表恒空，详见下方 T2.2 注记）；输入树无论
     成败由 solidify 层消耗（同旧 runner 首轮 语义期 契约）；
   - 失败不触 sema->final_arena（旧值保留，同旧 runner）；
   - 成功：末 arena 挂 final_arena 槽（重复 run 先释放旧槽防泄漏）。
   T3.2（US202612090001 §4.2/§7）：签名表位→层名——last_layer 为
   g_pipeline 层名（含该层截断，经 onion_run_upto 点名），NULL = 全量
   （onion_run）；未知名在装配前对层表校验拒绝（不消耗树，诊断
   "unknown pipeline layer %s"）。golden seam 由此收编：声明在
   sema_internal.h（不对外安装），表位族 pipeline_run_upto/
   pass_count/pass_name 自产品头 pipeline.h 退役。 */
node_t *
pipeline_onion_run(clux_sema_t *sema, node_t *program, const char *last_layer) {
  if (!sema || !sema->ctx) {
    return NULL;
  }
  clux_context_t *engine = sema->ctx;
  if (!program || node_get_kind(program) != CLUX_NODE_PROGRAM) {
    clux_context_diag(engine,
                      CLUX_DIAG_ERROR,
                      node_get_location(program),
                      "pipeline requires a program node");
    return NULL;
  }
  clux_module_t *module = sema->module;
  if (!module) {
    /* T1.4（US202612170001 §2.4）：先查后建——单模块直走时表为空走
       create；编排器已预注册 "main"（注册前移）时命中复用，避免二次
       create 撞名误判失败。 */
    module = clux_context_get_module(engine, "main");
    if (!module) {
      module = clux_context_create_module(engine, "main", NULL);
      if (!module) {
        clux_context_diag(engine,
                          CLUX_DIAG_ERROR,
                          NULL,
                          "failed to register the main module");
        return NULL;
      }
    }
    sema->module = module;
  }
  clux_context_set_current_module(engine, module);
  sema_clear_type_results(sema);
  allocator_t *channel = clux_context_get_allocator(engine);
  /* T3.2：层名截断在装配前校验（层域 = g_pipeline 十六编排层，同旧
     表位 1..16 合法域）——未知名拒绝不消耗树；NULL = 全量。
     T2.2（US202612160001）：域放宽段内层名 "install"/"instantiate"——
     编排器跨模块路由按 T2.1 裁决批式粒度截断至 instantiate 收集请求，
     onion_run_upto 点名可命中段内真实层条目（装配序先于表位 1）。 */
  if (last_layer) {
    bool known = strcmp(last_layer, "install") == 0 ||
                 strcmp(last_layer, "instantiate") == 0;
    for (size_t idx = 0;
         !known && idx < sizeof(g_pipeline) / sizeof(g_pipeline[0]);
         idx++) {
      if (strcmp(g_pipeline[idx].name, last_layer) == 0) {
        known = true;
        break;
      }
    }
    if (!known) {
      clux_context_diag(engine,
                        CLUX_DIAG_ERROR,
                        node_get_location(program),
                        "unknown pipeline layer %s",
                        last_layer);
      return NULL;
    }
  }
  /* US202612180001 T3.1：test 块入口忽略前移——build/run 路径下顶层
     STMT_TEST 在管线入口整体丢弃，其引用不进引用登记表（仅被 test
     引用的函数自然 unused，prune 层输出期剪除=孤儿清扫）。此刻尚在
     parser 外树期（in.ast 未进 onion），delete_node 安全；位置在
     last_layer 校验后保证"未知名拒绝不消耗树"契约零变更（拒绝路径
     对调用方树零触碰）。orchestrator 跨模块路由经同一入口统一生效。
     test→export func 翻译契约（proposal §2.2 裁决 5）：test 路径由
     clux test 子命令在早期把 test 块改写翻译为 export func——导出即
     used，其引用的函数自然登记为 used 并保留可执行（另立项）。 */
  {
    vec_t *top = node_get_children(program);
    for (size_t i = 0; i < vec_get_size(top); i++) {
      node_t *stmt = (node_t *)vec_get(top, i);
      if (stmt && node_get_kind(stmt) == CLUX_NODE_STMT_TEST) {
        node_t *victim = (node_t *)vec_erase(top, i);
        delete_node(&victim);
        i--;
      }
    }
  }
  onion_t *onion = onion_create(channel);
  if (!onion) {
    clux_context_diag(engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return NULL;
  }
  for (size_t idx = 0; idx < sizeof(g_pipeline) / sizeof(g_pipeline[0]);
       idx++) {
    if (g_pipeline[idx].id == 1) {
      /* T2.1（US202612090001 §2.4/§2.7.1）：semantic 组 fixpoint 段
         ——install（源前缀安装 + comptime var 求值）与 instantiate
         （泛型收集→物化→拼体）两层装进 "generic" 段，收敛谓词读
         ctx->fixpoint_pending。轮上限诊断点位在 install 层头部（与旧
         while 循环顶部同点位同文案），引擎上限传 FIXPOINT_MAX_ROUNDS + 1
         使末轮可达——第 65 轮由 install 自报诊断后失败即返，引擎上限
         仅不可达 backstop。段内层为 before 型变换（尾 onion_call_next
         续链），verify 挂恒真占位（失败协议内化层内，同 Option 2
         裁决）；golden 截断名自 T2.2 起为层名 "comptime"（段层先于
         表位 1 安装，run_upto 计数天然包含段层）。 */
      onion_fixpoint_begin(
          onion, "generic", FIXPOINT_MAX_ROUNDS + 1, pass_generic_converged);
      onion_install(onion, "install", pass_install_layer);
      onion_layer_set_verify(onion, "install", pass_layer_boundary_noop);
      onion_install(onion, "instantiate", pass_instantiate_layer);
      onion_layer_set_verify(onion, "instantiate", pass_layer_boundary_noop);
      onion_fixpoint_end(onion);
    }
    onion_install(onion, g_pipeline[idx].name, g_pipeline[idx].shell);
    onion_layer_set_verify(
        onion, g_pipeline[idx].name, pass_layer_boundary_noop);
  }
  pipe_ctx_t ctx;
  memset(&ctx, 0, sizeof(ctx));
  ctx.engine = engine;
  ctx.sema = sema;
  g_pass_arena_serial = 0;
  /* T2.2 入口承载 arena：表位 1..5 语义期原位层经 pass_shell 的
     IN_PLACE 非空 arena 检查——入口建承载 arena 塞 in.arena。其块表
     恒空（五层新分配走 engine channel，树上零登记）：solidify
     （REBUILD）产新树后 shell 对输入包 onion_pkg_destroy 只批释放
     承载 arena（块表空无害），输入树本体由 solidify 层收尾自毁；
     截断于表位 1..5 的 golden 产物树（parser 树）归调用方
     delete_node 消耗，承载 arena 恒空释放。
     T2.6 补漏：输入 parser 树不归任何块表，早期失败（段层/表位
     1..5 层/verify 违约/solidify 前）下承载 arena 批释放够不着树
     本体——泄漏根因。ext_ast 外树标志随包声明此形态：onion_pkg_
     destroy 按标志逐树销毁；solidify（REBUILD）接手消耗时由
     pass_shell 摘标，下游不再遇悬垂指针。 */
  pkg_t in;
  in.ast = program;
  in.ext_ast = true; /* 入口 parser 外树：本体不属任何块表 */
  in.arena = pass_arena_create(channel, g_pass_arena_serial++);
  if (!in.arena) {
    clux_context_diag(engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    onion_destroy(&onion);
    return NULL;
  }
  /* US202612180001 T1.2：引用登记表挂 pipe_ctx——入口建、收尾销毁
     （成功/失败路径统一；空表透传行为无变化，T2.2 起七层登记接线）。
     pass_semantic_abort 无涉（uses 不属 fixpoint 段跨轮三态）。 */
  ctx.uses = use_registry_create(channel);
  if (!ctx.uses) {
    clux_context_diag(engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    pass_arena_destroy(&in.arena);
    onion_destroy(&onion);
    return NULL;
  }
  /* T2.2 桥接（sema_internal.h 字段注释）：typecheck_run 通道只带 sema，
     登记表借用挂 sema 供 check 帧上下文三字段消费；收尾 destroy 前清
     NULL（所有 return 点，sema_destroy 不碰借用指针）。 */
  sema->uses = ctx.uses;
  /* T1.6→T3.2：截断从安装期裁表移到运行期点名——层表恒全量安装，
     last_layer 已对层表校验必命中（onion_run_upto 点名含该层）；
     NULL = 全量（onion_run）。 */
  pkg_t out = last_layer ? onion_run_upto(onion, &ctx, in, last_layer)
                         : onion_run(onion, &ctx, in);
  onion_destroy(&onion);
  if (pkg_is_null(out)) {
    /* T2.1：fixpoint 段跨轮状态（genv/comptime 名表/exec-1）失败单点
       回收——残段与段内层的成功/失败路径已自行摘空，abort 幂等。 */
    pass_semantic_abort(&ctx);
    sema->uses = NULL;
    use_registry_destroy(&ctx.uses);
    return NULL;
  }
  /* T2.2：成功截断分支同样回收段跨轮三态（genv/names/exec-1）——截断
     在 comptime/solidify 之前的层时各层收尾消费点未达，ctx 栈局部滞留
     即泄漏；abort 幂等（残段路径已自行摘空时 no-op），不碰 out.ast。 */
  if (last_layer) {
    pass_semantic_abort(&ctx);
  }
  sema->uses = NULL;
  use_registry_destroy(&ctx.uses);
  if (sema->final_arena) {
    pass_arena_destroy(&sema->final_arena);
  }
  sema->final_arena = out.arena;
  return out.ast;
}

node_t *pipeline_run(clux_sema_t *sema, node_t *program) {
  return pipeline_onion_run(sema, program, NULL);
}

program_t *pipeline_output(clux_sema_t *sema, node_t *final) {
  if (!sema || sema_has_error(sema)) {
    return NULL;
  }
  /* 输出期（T11 实装）：final 树纯克隆 → program_t（零变换，内存来自
     out_allocator，decls + strings intern 合 delta-spec 6.5/5.15.1.6
     ——$f$ id 叶消解、$t$ 逃逸快败、synthetic 叶文本 re-own）。final
     树归 final_arena 不消耗（生命周期延至 sema_destroy）；带错守卫在
     入口先行。 */
  return pass_output(sema, final);
}

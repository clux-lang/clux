#include "sema/pipeline.h"
#include "engine/diag.h"
#include "parser/node.h"
#include "sema/onion.h"
#include "sema/sema_internal.h"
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

void pass_arena_absorb(pass_arena_t *dst, pass_arena_t *src) {
  if (!dst || !src || dst == src || !dst->blocks || !src->blocks) {
    return;
  }
  /* 尾部逐块摘出（vec_erase 尾端 O(1)，容器不持块所有权——仅移表，
     释放权归 dst destroy）；并入序倒置对批量释放无影响。 */
  while (vec_get_size(src->blocks) > 0) {
    void *block = vec_erase(src->blocks, vec_get_size(src->blocks) - 1);
    vec_push(dst->blocks, block);
  }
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
  /* 合成名文本被树上 loc 跨 pass 借用（N1 产物叶等），pass arena 在
     链交替中被销毁 → 须投 mount_arena 跨 pass 存活至输出期消解
     （pa_ident_leaf 同款通道协议；ctx->sema 缺席时兜底本 pass arena）。 */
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
   归一期 N1..N5 → 检查期 → 标注擦除；输出期产物形态不同，走
   pipeline_output 独立入口不占表位。T1.4（US202612090001 §2.9）起
   表位 9 条目：1 phase_a（产物止步 ⑥ 固化树）、2 typecheck（check-1
   演算 + T7a 挂载，pass_typecheck）、3..7 N1..N5、8 phase_c、
   9 erase_out——check-1 从 phase_a 内部直调出列为独立层（T5 编排
   遗留形态解除），执行序与旧直调逐字同序。表位 9 擦除趟
   （US202612080001 E-0）：out 修饰与 #out 仅 check-1/phase_c
   检查期存活，DFA 结束后整树擦除——检查后产物零 OUT/零 #out 残留
   （运行期零变化的编译期延伸）。golden 截断位 1..8 平移（T1.6 切
   onion_run_upto 点名截断） ---- */

typedef struct {
  int id;
  const char *name;
  pass_fn fn;     /* 契约本体（旧 runner 直调的 pass 实现） */
  layer_fn shell; /* T1.3 薄壳（onion 装配层，delta-design §2.9） */
} pass_slot_t;

static pkg_t shell_phase_a(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next);
static pkg_t shell_typecheck(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next);
static pkg_t shell_n1_desugar(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next);
static pkg_t shell_n2_closure(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next);
static pkg_t shell_n3_lift(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next);
static pkg_t shell_n4_method(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next);
static pkg_t shell_n5_anon_raii(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next);
static pkg_t shell_phase_c(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next);
static pkg_t shell_erase_out(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next);

static const pass_slot_t g_pipeline[] = {
    {1, "phase_a", pass_phase_a, shell_phase_a},
    {2, "typecheck", pass_typecheck, shell_typecheck},
    {3, "N1 desugar", pass_n1_desugar, shell_n1_desugar},
    {4, "N2 closure", pass_n2_closure, shell_n2_closure},
    {5, "N3 lift", pass_n3_lift, shell_n3_lift},
    {6, "N4 method", pass_n4_method, shell_n4_method},
    {7, "N5 anon_raii", pass_n5_anon_raii, shell_n5_anon_raii},
    {8, "phase_c", pass_phase_c, shell_phase_c},
    {9, "erase_out", pass_erase_out, shell_erase_out},
};

int pipeline_pass_count(void) {
  return (int)(sizeof(g_pipeline) / sizeof(g_pipeline[0]));
}

const char *pipeline_pass_name(int pass_id) {
  for (size_t idx = 0; idx < sizeof(g_pipeline) / sizeof(g_pipeline[0]);
       idx++) {
    if (g_pipeline[idx].id == pass_id) {
      return g_pipeline[idx].name;
    }
  }
  return NULL;
}

/* ---- runner 协议核心 ----
   T1.3 起正式执行通道重接线为洋葱管线（pipeline_onion_run），本函数
   保留为测试 seam（test_pipeline 骨架单测经自定义 pass 序列钉死
   serial/块数/synth 域隔离协议）；T1.5 随 absorb/arena 链删除评估退役。
   逐 pass：建本 pass arena（产树通道，serial 单调）→ 栈上 ctx →
   调 pass → pass_verify 边界契约 → 销毁前一 arena（链交替，峰值
   恒 2 arena）。任一 pass 返回 NULL 或 verify 违约即快速失败：
   pass 已报错则不级联补报，arena 链全部销毁后返回 NULL。
   B0 identity 占位阶段 pass 不产树——arena 恒为空壳，返回树仍是
   调用方输入（所有权不变）；实装批起 pass 产新树后，链上最后一个
   arena 持最终树，其生命周期延至 pipeline_output 收尾（B9a 接入，
   届时 sema 增挂 final arena 槽）。 */

/* 旧「语义错误中止时追加 pipeline aborted 级联诊断」已随 T12 切换批
   删除：check-1 的用户源码诊断即最终错误报告面，技术性中止消息只会
   污染诊断计数与消息断言。 */

node_t *pipeline_run_seq(clux_sema_t *sema,
                         node_t *program,
                         const int *pass_ids,
                         const pass_fn *pass_fns,
                         size_t count) {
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
  /* 入口主模块（旧 sema_walk 入口同构）：名字 Phase 1 固定 "main"；AST
     载荷传 NULL（管线树归 arena，所有权不随 module）。check-1（phase_a
     ⑥ 后）的名字登记演算依赖 current scope == module scope，故在 runner
     入口统一建模块并 set_current_module——与旧管线 check pass 的环境
     前提（walk 尾部、模块摘除前）逐字对齐。已有模块（同 sema 复跑，
     golden helper 复用 env 的合法形态）复用不重建，只重挂 current。
     出口不摘模块：检查期 phase_c（T11）仍需模块态，且 sema 生命周期内
     "main" 模块即演算环境本体。 */
  clux_module_t *module = sema->module;
  if (!module) {
    module = clux_context_create_module(engine, "main", NULL);
    if (!module) {
      clux_context_diag(
          engine, CLUX_DIAG_ERROR, NULL, "failed to register the main module");
      return NULL;
    }
    sema->module = module;
  }
  clux_context_set_current_module(engine, module);
  /* 类型结果表轮入口清空（§8.5 单轮生命周期）：表键是节点指针，上一
     轮固化树释放后新树节点 malloc 地址复用会让残留表项假命中（mount
     的 STMT_VAR TYPE 槽回填兜底读出上一轮类型）。清后表只描述本轮
     树；轮后查询（sema_borrow_final_tree 断言等）不受影响。 */
  sema_clear_type_results(sema);
  allocator_t *channel = clux_context_get_allocator(engine);
  pass_arena_t *prev = NULL;
  node_t *cur = program;
  int serial = 0;
  for (size_t idx = 0; idx < count; idx++) {
    pass_arena_t *next = pass_arena_create(channel, serial++);
    if (!next) {
      clux_context_diag(
          engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
      if (prev) {
        pass_arena_destroy(&prev);
      }
      return NULL;
    }
    pipe_ctx_t ctx;
    ctx.pass_id = pass_ids[idx];
    ctx.synth_seq = 0;
    ctx.arena = next;
    ctx.engine = engine;
    ctx.sema = sema;
    /* 输入根 loc 先行按值快照：实装 pass 无论成败消耗输入树，失败
       路径锚点不可再解引用 cur（UAF）。 */
    location_t in_loc = *node_get_location(cur);
    node_t *out = pass_fns[idx](&ctx, cur);
    const char *name = pipeline_pass_name(ctx.pass_id);
    if (!out) {
      /* pass 未自报错误时补一条管线级诊断（anchor 取该 pass 的输入
         树根——面向用户源码）；已报（语义错误 fail-fast 中止）则不
         级联——check-1 的用户源码诊断已是定位信息，技术性中止消息
         只会污染诊断计数与消息断言。 */
      if (!clux_context_diag_has_error(engine)) {
        clux_context_diag(engine,
                          CLUX_DIAG_ERROR,
                          &in_loc,
                          "pipeline pass %s failed",
                          name ? name : "?");
      }
      pass_arena_destroy(&next);
      if (prev) {
        pass_arena_destroy(&prev);
      }
      return NULL;
    }
    int verdict = pass_verify(ctx.pass_id, out);
    if (verdict != PASS_VERIFY_OK) {
      clux_context_diag(engine,
                        CLUX_DIAG_ERROR,
                        node_get_location(out),
                        "%s at pass %s boundary",
                        pass_verify_message(verdict),
                        name ? name : "?");
      pass_arena_destroy(&next);
      if (prev) {
        pass_arena_destroy(&prev);
      }
      return NULL;
    }
    /* arena 链交替（按产物所有权实况分流）：pass 产新树（out != cur）
       → 输入树已被消耗，销毁旧 arena、接管新 arena；identity 移交
       （out == cur）→ 树仍归旧 arena，但原位修改 pass 对输入树的
       扩容/追加分配走本 pass 门面落在 next（N4 方法追加触发 program
       children 扩容即此形态）——块表非空时须并入 prev 存活，销毁即
       树上悬空 UAF；空壳照旧即弃。prev 尚未建立（首个 pass 即
       identity 且有分配）时 next 升格为存活 arena。 */
    if (out != cur) {
      if (prev) {
        pass_arena_destroy(&prev);
      }
      prev = next;
    } else if (pass_arena_block_count(next) > 0) {
      if (prev) {
        pass_arena_absorb(prev, next);
        pass_arena_destroy(&next);
      } else {
        prev = next;
        next = NULL;
      }
    } else {
      pass_arena_destroy(&next);
    }
    cur = out;
  }
  /* 表位 1..7 完成。链上最后 arena 挂 sema final arena 槽（delta-design
     2.5）：实装批起其持最终固化树，生命周期延至 sema_destroy（重复
     run 先释放旧槽防泄漏）；identity 占位阶段 pass 不产树，挂上的恒
     为空壳，同样无害。 */
  if (sema->final_arena) {
    pass_arena_destroy(&sema->final_arena);
  }
  sema->final_arena = prev;
  return cur;
}

/* ---- 洋葱装配（T1.3，delta-design §2.9） ----
   pipeline_run/run_upto 内部重接线为洋葱管线：八 pass 经薄壳层装入
   onion（安装序 = 四段序），执行序与逐 pass 协议逐字保持旧 runner
   （快照等价由黑盒 e2e 语料零 diff 验收）。薄壳 = before 型变换：
   调原 pass 实现 → 旧 absorb 三分流内化 → after 空直传 next；
   旧 pass_verify 契约内化进 pass_shell 先行校验（严格旧 runner 时
   序），onion 边界挂恒真适配器（边界复检对平移期等价闸不适用，
   Option 2 裁决）。run_seq 保留为测试 seam。 */

/* 薄壳通用体：单层协议 = 旧 runner 单轮循环体的逐字内化。
   - 建 work arena（serial 单调同旧 runner 0..N）；
   - per-pass ctx 三字段逐层赋值（pass_id/synth_seq=0/arena）；
   - 失败：未自报才补诊断（锚输入根 loc 快照，防 UAF）→ 毁 work +
     毁输入包 → PKG_NULL（onion 引擎直传出 unwind，无双重释放）；
   - 成功三分流（旧 absorb 协议）：重建（out != 输入树）毁输入包携
     {out,work}；原位有新块吸收/升格（入包 arena 空时 work 升格为
     存活载体——入口 parser 树无 arena 形态）；零块 identity 弃壳。 */
static pkg_t pass_shell(pipe_ctx_t *ctx,
                        layer_next_t *next,
                        pkg_t in,
                        const pass_slot_t *slot) {
  allocator_t *channel = clux_context_get_allocator(ctx->engine);
  location_t in_loc = *node_get_location(in.ast);
  pass_arena_t *work = pass_arena_create(channel, g_pass_arena_serial++);
  if (!work) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return onion_pkg_destroy(ctx, in);
  }
  ctx->pass_id = slot->id;
  ctx->synth_seq = 0;
  ctx->arena = work;
  node_t *out = slot->fn(ctx, in.ast);
  if (!out) {
    if (!clux_context_diag_has_error(ctx->engine)) {
      clux_context_diag(ctx->engine,
                        CLUX_DIAG_ERROR,
                        &in_loc,
                        "pipeline pass %s failed",
                        slot->name);
    }
    pass_arena_destroy(&work);
    return onion_pkg_destroy(ctx, in);
  }
  /* 契约先行校验（Option 2，严格旧 runner 时序：pass 产物即时检查，
     先于 absorb/销毁）：旧 pass_verify 契约是"本 pass 出口残留物清除"
     谓词，非下游产物上的单调不变量（N5 合成节点可带 comptime 槽残影，
     verify(1) 在下游产物上假阳性实测）。违约即失败：毁 work + 输入
     包 → PKG_NULL。诊断文本与旧 runner 逐字同源。 */
  int verdict = pass_verify(slot->id, out);
  if (verdict != PASS_VERIFY_OK) {
    clux_context_diag(ctx->engine,
                      CLUX_DIAG_ERROR,
                      node_get_location(out),
                      "%s at pass %s boundary",
                      pass_verify_message(verdict),
                      slot->name);
    pass_arena_destroy(&work);
    return onion_pkg_destroy(ctx, in);
  }
  pkg_t handoff;
  handoff.ast = out;
  if (out != in.ast) {
    onion_pkg_destroy(ctx, in);
    handoff.arena = work;
  } else if (pass_arena_block_count(work) > 0) {
    if (in.arena) {
      pass_arena_absorb(in.arena, work);
      pass_arena_destroy(&work);
      handoff.arena = in.arena;
    } else {
      handoff.arena = work; /* 入口 identity 且有分配：work 升格 */
    }
  } else {
    pass_arena_destroy(&work);
    handoff.arena = in.arena;
  }
  return onion_call_next(next, handoff);
}

static pkg_t shell_phase_a(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  return pass_shell(ctx, next, in, &g_pipeline[0]);
}

static pkg_t shell_typecheck(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  return pass_shell(ctx, next, in, &g_pipeline[1]);
}

static pkg_t shell_n1_desugar(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  return pass_shell(ctx, next, in, &g_pipeline[2]);
}

static pkg_t shell_n2_closure(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  return pass_shell(ctx, next, in, &g_pipeline[3]);
}

static pkg_t shell_n3_lift(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  return pass_shell(ctx, next, in, &g_pipeline[4]);
}

static pkg_t shell_n4_method(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  return pass_shell(ctx, next, in, &g_pipeline[5]);
}

static pkg_t shell_n5_anon_raii(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  return pass_shell(ctx, next, in, &g_pipeline[6]);
}

static pkg_t shell_phase_c(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  return pass_shell(ctx, next, in, &g_pipeline[7]);
}

static pkg_t shell_erase_out(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  return pass_shell(ctx, next, in, &g_pipeline[8]);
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
   - 根校验/模块建立/type_results 清空 = run_seq 逐字拷贝；
   - onion 每 run 创建销毁（生命周期归单次运行，私有契约）；
   - 入口 pkg {program, NULL}：输入 parser 树不属任何 pass arena，
     phase_a 无论成败消耗之（同旧 runner 首轮）；
   - 失败不触 sema->final_arena（旧值保留，同旧 runner）；
   - 成功：末 arena 挂 final_arena 槽（重复 run 先释放旧槽防泄漏）。 */
static node_t *
pipeline_onion_run(clux_sema_t *sema, node_t *program, int last_pass_id) {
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
    module = clux_context_create_module(engine, "main", NULL);
    if (!module) {
      clux_context_diag(
          engine, CLUX_DIAG_ERROR, NULL, "failed to register the main module");
      return NULL;
    }
    sema->module = module;
  }
  clux_context_set_current_module(engine, module);
  sema_clear_type_results(sema);
  allocator_t *channel = clux_context_get_allocator(engine);
  onion_t *onion = onion_create(channel);
  if (!onion) {
    clux_context_diag(engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return NULL;
  }
  for (size_t idx = 0; idx < sizeof(g_pipeline) / sizeof(g_pipeline[0]);
       idx++) {
    if (g_pipeline[idx].id > last_pass_id) {
      continue;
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
  pkg_t in;
  in.ast = program;
  in.arena = NULL;
  pkg_t out = onion_run(onion, &ctx, in);
  onion_destroy(&onion);
  if (pkg_is_null(out)) {
    return NULL;
  }
  if (sema->final_arena) {
    pass_arena_destroy(&sema->final_arena);
  }
  sema->final_arena = out.arena;
  return out.ast;
}

node_t *
pipeline_run_upto(clux_sema_t *sema, node_t *program, int last_pass_id) {
  if (last_pass_id < 1 || last_pass_id > pipeline_pass_count()) {
    if (sema && sema->ctx) {
      clux_context_diag(sema->ctx,
                        CLUX_DIAG_ERROR,
                        NULL,
                        "pipeline pass id %d out of range",
                        last_pass_id);
    }
    return NULL;
  }
  return pipeline_onion_run(sema, program, last_pass_id);
}

node_t *pipeline_run(clux_sema_t *sema, node_t *program) {
  return pipeline_run_upto(sema, program, pipeline_pass_count());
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

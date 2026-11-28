#include "sema/pipeline.h"
#include "engine/diag.h"
#include "parser/node.h"
#include "sema/sema_internal.h"
#include "sema/verify.h"
#include <stdio.h>
#include <string.h>

/* ---- pass arena（pass_ctx.h 声明，delta-design 2.2 链协议的实载体） ---- */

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

/* ---- 合成名渲染（pass_ctx.h 声明） ---- */

char *pass_synth_name(pass_ctx_t *ctx, const char *prefix) {
  if (!ctx || !prefix) {
    return NULL;
  }
  char buf[64];
  int written = snprintf(buf, sizeof(buf), "%s$%zu", prefix, ++ctx->synth_seq);
  if (written <= 0 || (size_t)written >= sizeof(buf)) {
    return NULL;
  }
  char *name = pass_arena_alloc(ctx->arena, (size_t)written + 1);
  if (!name) {
    return NULL;
  }
  memcpy(name, buf, (size_t)written + 1);
  return name;
}

/* ---- pass 表（S1..S8 固定执行序；S9 产物形态不同，走独立入口） ---- */

typedef struct {
  int id;
  const char *name;
  pass_fn fn;
} pass_slot_t;

static const pass_slot_t g_pipeline[] = {
    {1, "S1 comptime", pass_s1_comptime},
    {2, "S2 materialize", pass_s2_materialize},
    {3, "S3 desugar", pass_s3_desugar},
    {4, "S4 check", pass_s4_check},
    {5, "S5 closure", pass_s5_closure},
    {6, "S6 hoist", pass_s6_hoist},
    {7, "S7 method", pass_s7_method},
    {8, "S8 anon", pass_s8_anon},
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
   逐 pass：建本 pass arena（产树通道，serial 单调）→ 栈上 ctx →
   调 pass → pass_verify 边界契约 → 销毁前一 arena（链交替，峰值
   恒 2 arena）。任一 pass 返回 NULL 或 verify 违约即快速失败：
   pass 已报错则不级联补报，arena 链全部销毁后返回 NULL。
   B0 identity 占位阶段 pass 不产树——arena 恒为空壳，返回树仍是
   调用方输入（所有权不变）；实装批起 pass 产新树后，链上最后一个
   arena 持最终树，其生命周期延至 pipeline_output 收尾（B9a 接入，
   届时 sema 增挂 final arena 槽）。 */

static node_t *pipeline_diag_first(clux_context_t *engine, clux_sema_t *sema,
                                   node_t *anchor) {
  string_t *diag = clux_diag_to_string(
      (clux_diag_t *)clux_context_get_diag(engine, 0),
      clux_context_get_allocator(engine));
  clux_context_diag(engine, CLUX_DIAG_ERROR, node_get_location(anchor),
                    "pipeline aborted before completion: %s",
                    diag ? string_get_data(diag) : "unknown error");
  if (diag) {
    delete_string(&diag);
  }
  (void)sema;
  return NULL;
}

node_t *pipeline_run_seq(clux_sema_t *sema, node_t *program,
                         const int *pass_ids, const pass_fn *pass_fns,
                         size_t count) {
  if (!sema || !sema->ctx) {
    return NULL;
  }
  clux_context_t *engine = sema->ctx;
  if (!program || node_get_kind(program) != CLUX_NODE_PROGRAM) {
    clux_context_diag(engine, CLUX_DIAG_ERROR, node_get_location(program),
                      "pipeline requires a program node");
    return NULL;
  }
  allocator_t *channel = clux_context_get_allocator(engine);
  pass_arena_t *prev = NULL;
  node_t *cur = program;
  int serial = 0;
  for (size_t idx = 0; idx < count; idx++) {
    pass_arena_t *next = pass_arena_create(channel, serial++);
    if (!next) {
      clux_context_diag(engine, CLUX_DIAG_ERROR, NULL,
                        "pipeline out of memory");
      if (prev) {
        pass_arena_destroy(&prev);
      }
      return NULL;
    }
    pass_ctx_t ctx;
    ctx.pass_id = pass_ids[idx];
    ctx.synth_seq = 0;
    ctx.arena = next;
    ctx.engine = engine;
    node_t *out = pass_fns[idx](&ctx, cur);
    const char *name = pipeline_pass_name(ctx.pass_id);
    if (!out) {
      /* pass 未自报错误时补一条管线级诊断（anchor 取该 pass 的输入
         树根——面向用户源码），已报则不级联。 */
      if (!clux_context_diag_has_error(engine)) {
        clux_context_diag(engine, CLUX_DIAG_ERROR, node_get_location(cur),
                          "pipeline pass %s failed", name ? name : "?");
      } else {
        pipeline_diag_first(engine, sema, cur);
      }
      pass_arena_destroy(&next);
      if (prev) {
        pass_arena_destroy(&prev);
      }
      return NULL;
    }
    int verdict = pass_verify(ctx.pass_id, out);
    if (verdict != PASS_VERIFY_OK) {
      clux_context_diag(engine, CLUX_DIAG_ERROR, node_get_location(out),
                        "%s at pass %s boundary",
                        pass_verify_message(verdict), name ? name : "?");
      pass_arena_destroy(&next);
      if (prev) {
        pass_arena_destroy(&prev);
      }
      return NULL;
    }
    /* arena 链交替：前一 pass 的树已被 out 取代（identity 移交时
       next 为空壳），销毁 prev、接管 next。 */
    if (prev) {
      pass_arena_destroy(&prev);
    }
    prev = next;
    cur = out;
  }
  /* S1..Sk 完成。B0 identity 阶段 prev 恒空壳（pass 未产树），直接
     销毁；返回树的所有权不因管线调用改变。实装批起 prev 持链上
     最终树：移交时机与销毁责任由 pipeline_output / sema 门面收口
     （B9a），此处保持"调用返回即链清空"的 B0 契约。 */
  if (prev) {
    pass_arena_destroy(&prev);
  }
  return cur;
}

node_t *pipeline_run_upto(clux_sema_t *sema, node_t *program,
                          int last_pass_id) {
  if (last_pass_id < 1 || last_pass_id > pipeline_pass_count()) {
    if (sema && sema->ctx) {
      clux_context_diag(sema->ctx, CLUX_DIAG_ERROR, NULL,
                        "pipeline pass id %d out of range", last_pass_id);
    }
    return NULL;
  }
  /* identity 占位阶段 pass 不产树，逐项借固定表驱动即可；实装批起
     pass 产树读输入，仍由统一 runner 协议承载（无特殊路径）。 */
  int ids[16];
  pass_fn fns[16];
  size_t used = 0;
  for (size_t idx = 0;
       idx < (size_t)pipeline_pass_count() && used < sizeof(ids) / sizeof(ids[0]);
       idx++) {
    if (g_pipeline[idx].id <= last_pass_id) {
      ids[used] = g_pipeline[idx].id;
      fns[used] = g_pipeline[idx].fn;
      used++;
    }
  }
  return pipeline_run_seq(sema, program, ids, fns, used);
}

node_t *pipeline_run(clux_sema_t *sema, node_t *program) {
  return pipeline_run_upto(sema, program, pipeline_pass_count());
}

program_t *pipeline_output(clux_sema_t *sema, node_t *final) {
  if (!sema || sema_has_error(sema)) {
    return NULL;
  }
  /* B0 占位：S9 纯克隆（final 树零变换 → program_t，内存来自
     out_allocator，decls + strings intern 合 delta-spec 6.5）在 B9a
     实装；实装完成后此处销毁最终 arena 并返回产物。T11 前管线未
     接线，本入口仅供形态占位与测试。 */
  return pass_s9_output(sema, final);
}

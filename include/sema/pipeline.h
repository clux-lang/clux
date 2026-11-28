#ifndef _H_SEMA_PIPELINE_
#define _H_SEMA_PIPELINE_
#include "core/program.h"
#include "sema/pass_ctx.h"
#include "sema/sema.h"
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
/* 归一化管线（codespec US202611280001 delta-design §2）：S1..S8 逐 pass
   把语言形态压平（一次克隆只做一个变换），S9 纯克隆输出 program_t。
   B0 骨架批：S1..S8 全为 identity 占位，管线未接线进 sema_walk/emit
   （T11 切换批重接线）。

   pass 统一接口：返回 NULL = 失败，runner 立即中止（失败即返）；
   诊断经 ctx->engine 上报，pass 已报错则 runner 不级联补报。

   生命周期契约（收口 child sema 销毁悬空 module_info 陷阱）：
   产物树、arena、pass 间状态全部归单次 pipeline_run 调用私有；
   跨 sema 借用禁止——child sema 的 types/module 数据归该 sema
   生命周期，sema 销毁后任何残留借用都是 UAF。多模块编译形态在
   门面接线批扩展时，module 侧数据必须归 ctx 持有的 module 本体，
   不得借用 sema 私有表。 */
typedef node_t *(*pass_fn)(pass_ctx_t *ctx, node_t *tree_in);

/* S1..S8 固定表编排（delta-design 2.1 执行序）。 */
node_t *pipeline_run(clux_sema_t *sema, node_t *program);

/* golden seam：跑到 S_last 为止（last_pass_id 1..8）——T11 前管线
   未接线，per-pass golden 测试（tests/test_pass_sN.cpp）经此驱动。 */
node_t *pipeline_run_upto(clux_sema_t *sema,
                          node_t *program,
                          int last_pass_id);

/* 测试 seam：自定义 pass 序列驱动 runner 协议（快速失败 / arena 链
   交替销毁的骨架单测通道）。pass_ids 与 pass_fns 一一对应。 */
node_t *pipeline_run_seq(clux_sema_t *sema,
                         node_t *program,
                         const int *pass_ids,
                         const pass_fn *pass_fns,
                         size_t count);

/* S9 入口：final 树纯克隆输出 program_t（out_allocator）；错误未清
   返回 NULL（同 sema_emit 现状）。B0 占位（B9a 实装纯克隆 + 销毁
   最终 arena）。 */
program_t *pipeline_output(clux_sema_t *sema, node_t *final);

/* pass 元信息（诊断文本 / 测试断言用）。 */
int pipeline_pass_count(void);
const char *pipeline_pass_name(int pass_id); /* 未知 id 返回 NULL */

/* 各 pass 入口：T2..T10 逐批实装（各 pass 语义锚见 delta-design
   2.3-2.10 与 delta-spec 6.7 契约表），B0 全为 identity 占位——
   读入树直接移交（不产树、不消耗 arena），实装后产树分配进
   ctx->arena。 */
node_t *pass_s1_comptime(pass_ctx_t *ctx, node_t *tree_in);
node_t *pass_s2_materialize(pass_ctx_t *ctx, node_t *tree_in);
node_t *pass_s3_desugar(pass_ctx_t *ctx, node_t *tree_in);
node_t *pass_s4_check(pass_ctx_t *ctx, node_t *tree_in);
node_t *pass_s5_closure(pass_ctx_t *ctx, node_t *tree_in);
node_t *pass_s6_hoist(pass_ctx_t *ctx, node_t *tree_in);
node_t *pass_s7_method(pass_ctx_t *ctx, node_t *tree_in);
node_t *pass_s8_anon(pass_ctx_t *ctx, node_t *tree_in);
program_t *pass_s9_output(clux_sema_t *sema, node_t *final);
#ifdef __cplusplus
}
#endif
#endif

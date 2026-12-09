#ifndef _H_SEMA_PIPELINE_
#define _H_SEMA_PIPELINE_
#include "core/program.h"
#include "sema/pass_ctx.h"
#include "sema/sema.h"
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
/* 归一化管线（codespec US202611280001 delta-design §2 四段模型）：
   语义期（check-1 & exec-1 交织至不动点）→ 归一期 N1..N5（纯形态
   线性 per-pass）→ 检查期（check-2 结构检查）→ 输出期（纯克隆产
   program_t）。管线表承载前三段；输出期产物形态不同（program_t），
   走 pipeline_output 独立入口。检查期后接 OUT/#out 标注擦除趟
   （US202612080001 E-0）：out 修饰与 #out 仅检查期存活，擦除后产物
   与无标注版本同构。
   T1.4（US202612090001 §2.9）起表位 9 条目：1 phase_a（语义期，
   产物止步固化树）、2 typecheck（check-1 演算 + T7a 挂载，
   pass_typecheck）、3..7 N1..N5、8 phase_c、9 erase_out；层名暂用
   旧名（批3 命名迁移）。verify 契约表（pass_verify）随表位平移为
   10 行（含输出期）。

   T1.3 起内部重接线为洋葱管线（US202612090001 delta-design §2.9）：
   诸 pass 经薄壳层装进 onion（安装序 = 表序，onion_install/
   set_verify 见 pipeline.c 装配点），执行序与逐 pass 协议（per-pass
   arena 链交替/合成名取号/契约边界/失败即返）逐字保持——快照等价由
   黑盒 e2e 语料零 diff 验收。pipeline_run_seq 保留为测试 seam（旧
   runner 协议驱动自定义 pass 序列，T1.5 随 absorb/arena 链删除评估
   退役）。

   pass 统一接口：返回 NULL = 失败，runner 立即中止（失败即返）；
   诊断经 ctx->engine 上报，pass 已报错则 runner 不级联补报。
   pass 消耗输入树（工作树原地修改 + 收敛后深克隆产固化树交付、
   输入树销毁），调用方对输入树不再负所有权责任。

   生命周期契约（收口 child sema 销毁悬空 module_info 陷阱）：
   产物树、arena、pass 间状态全部归单次 pipeline_run 调用私有；
   跨 sema 借用禁止——child sema 的 types/module 数据归该 sema
   生命周期，sema 销毁后任何残留借用都是 UAF。多模块编译形态在
   门面接线批扩展时，module 侧数据必须归 ctx 持有的 module 本体，
   不得借用 sema 私有表。 */
typedef node_t *(*pass_fn)(pipe_ctx_t *ctx, node_t *tree_in);

/* 四段固定表编排（delta-design 2.1 执行序）：语义期 → N1..N5 →
   检查期；输出期经 pipeline_output。 */
node_t *pipeline_run(clux_sema_t *sema, node_t *program);

/* golden seam：跑到 last_pass_id 为止（1..9，表位见上方 T1.4 注）——
   per-pass golden 测试（tests/test_pass_*.cpp）经此驱动。 */
node_t *pipeline_run_upto(clux_sema_t *sema, node_t *program, int last_pass_id);

/* 测试 seam：自定义 pass 序列驱动 runner 协议（快速失败 / arena 链
   交替销毁的骨架单测通道）。pass_ids 与 pass_fns 一一对应。 */
node_t *pipeline_run_seq(clux_sema_t *sema,
                         node_t *program,
                         const int *pass_ids,
                         const pass_fn *pass_fns,
                         size_t count);

/* 输出期入口：final 树纯克隆输出 program_t（out_allocator）；错误未清
   返回 NULL（同 sema_emit 现状）。占位（实装批随 T11 落地纯克隆并
   在此处销毁管线最终 arena）。 */
program_t *pipeline_output(clux_sema_t *sema, node_t *final);

/* pass 元信息（诊断文本 / 测试断言用）。 */
int pipeline_pass_count(void);
const char *pipeline_pass_name(int pass_id); /* 未知 id 返回 NULL */

/* 各段入口：逐批实装（各段语义锚见 delta-design 2.2-2.10 与
   delta-spec 6.7 契约表），未实装段落 identity 移交（不产树、不消耗
   arena），实装后产树分配进 ctx->arena（经 pass_arena_facade）。 */
node_t *pass_phase_a(pipe_ctx_t *ctx, node_t *tree_in);
/* T1.4（§2.9）：check-1 演算 + T7a 收尾挂载的 identity 复合层（实现
   在 check1.c）——phase_a 固化树产出后、归一期前，执行序与旧 phase_a
   内部直调逐字同序；mount 消费 check-1 的 type_results 故同层保序。 */
node_t *pass_typecheck(pipe_ctx_t *ctx, node_t *tree_in);
node_t *pass_n1_desugar(pipe_ctx_t *ctx, node_t *tree_in);
node_t *pass_n2_closure(pipe_ctx_t *ctx, node_t *tree_in);
node_t *pass_n3_lift(pipe_ctx_t *ctx, node_t *tree_in);
node_t *pass_n4_method(pipe_ctx_t *ctx, node_t *tree_in);
node_t *pass_n5_anon_raii(pipe_ctx_t *ctx, node_t *tree_in);
node_t *pass_phase_c(pipe_ctx_t *ctx, node_t *tree_in);
node_t *pass_erase_out(pipe_ctx_t *ctx, node_t *tree_in);
program_t *pass_output(clux_sema_t *sema, node_t *final);
#ifdef __cplusplus
}
#endif
#endif

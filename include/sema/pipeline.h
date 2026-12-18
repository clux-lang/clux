#ifndef _H_SEMA_PIPELINE_
#define _H_SEMA_PIPELINE_
#include "core/program.h"
#include "sema/onion.h"
#include "sema/pass_ctx.h"
#include "sema/sema.h"
#include "sema/use_registry.h"
#include <stdbool.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
/* 归一化管线（codespec US202611280001 delta-design §2 四段模型）：
   语义期（typecheck & exec-1 交织至不动点）→ 归一期 desugar..hoist（纯形态
   线性 per-pass）→ 检查期（check-2 结构检查）→ 输出期（纯克隆产
   program_t）。管线表承载前三段；输出期产物形态不同（program_t），
   走 pipeline_output 独立入口。检查期后接 OUT/#out 标注擦除趟
   （US202612080001 E-0）：out 修饰与 #out 仅检查期存活，擦除后产物
   与无标注版本同构。
   T2.2（US202612090001 delta-design §2.7.1 层表）起表位 14 条目：
   1..5 comptime/decorate/classext/classhook/classflat（语义期五
   原位层——旧残段 语义期 按设计层序拆出，实现散在 semantic.c）
   6 solidify（语义期收尾重建层，产物止步 ⑥ 固化树）、7 typecheck
   （typecheck 演算 + T7a 挂载，pass_typecheck，T1.4 出列）、8..12
   desugar..hoist、13 flowcheck、14 erase_out（批3 命名迁移）。verify 契约表
   （pass_verify）随表位平移为 15 行（含输出期）。

   T1.3 起内部重接线为洋葱管线（US202612090001 delta-design §2.9）：
   诸 pass 经薄壳层装进 onion（安装序 = 表序，onion_install/
   set_verify 见 pipeline.c 装配点），执行序与逐 pass 协议（合成名
   取号/契约边界/失败即返）逐字保持——快照等价由黑盒 e2e 语料零
   diff 验收。T1.5 起 pkg 内存纪律内化进层（delta-design §2.2）：
   每层按表声明形态走 REBUILD（自建新 arena 产新树、旧包随层销毁）
   或 IN_PLACE（分配通道 = 输入包 arena，随包传出）两分协议——
   旧 runner 的 per-pass arena 链交替与 absorb 特判（含测试 seam
   pipeline_run_seq）随之删除。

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

/* 不动点迭代轮次上限（防发散，自 旧语义期残段 迁出）。T2.1
   （US202612090001 §2.4）起兼作 onion fixpoint 段引擎轮上限 - 1：
   轮上限诊断点位保持在 install 层头部（与旧 语义期 while 循环顶部
   同点位同文案），装配点向引擎传 FIXPOINT_MAX_ROUNDS + 1 使末轮可达，
   引擎上限仅作不可达 backstop（详见 pipeline.c 装配点）。 */
#define FIXPOINT_MAX_ROUNDS 64

/* 四段固定表编排（delta-design 2.1 执行序）：语义期 → desugar..hoist →
   检查期；输出期经 pipeline_output。 */
node_t *pipeline_run(clux_sema_t *sema, node_t *program);

/* 输出期入口：final 树纯克隆输出 program_t（out_allocator）；错误未清
   返回 NULL（同 sema_emit 现状）。占位（实装批随 T11 落地纯克隆并
   在此处销毁管线最终 arena）。 */
program_t *pipeline_output(clux_sema_t *sema, node_t *final);

/* 各段入口：逐批实装（各段语义锚见 delta-design 2.2-2.10 与
   delta-spec 6.7 契约表），未实装段落 identity 移交（不产树、不消耗
   arena），实装后产树分配进 ctx->arena（经 pass_arena_facade）。 */
/* T2.2（US202612090001 delta-design §2.7.1 层表位 1..6）：旧残段
   语义期 按设计层序拆出的语义期六线性层（实现散在 semantic.c 共享
   助手 + 六层文件薄编排）。1..5 原位层 PASS_IN_PLACE（out ==
   tree_in，新分配走 engine channel）；6 solidify 重建层 PASS_REBUILD
   （fold/clone 经 work arena 门面产固化树，输入树层内自毁）。三层重
   排点的等价性论证见各层文件头注记；消耗输入树契约同上（失败路径
   同样销毁）。 */
node_t *pass_comptime(pipe_ctx_t *ctx, node_t *tree_in);
node_t *pass_decorate(pipe_ctx_t *ctx, node_t *tree_in);
node_t *pass_classext(pipe_ctx_t *ctx, node_t *tree_in);
node_t *pass_classhook(pipe_ctx_t *ctx, node_t *tree_in);
node_t *pass_classflat(pipe_ctx_t *ctx, node_t *tree_in);
node_t *pass_solidify(pipe_ctx_t *ctx, node_t *tree_in);
/* T2.1（§2.4/§2.7.1）：semantic 组 fixpoint 段层（实现散在
   旧语义期残段，装配点在 pipeline.c）。install = 旧安装段（声明入
   exec-1 + comptime var 求值，fixpoint_round==1 首轮门控，游标
   ctx->install_cursor 续跑；comptime if 拼接进 prog 的交织路径随层
   迁移）；instantiate = 旧收集段（泛型收集→物化→拼体，again 写
   ctx->fixpoint_pending）；两层经 onion_fixpoint_begin/end 装入
   "generic" 段，收敛谓词 pass_generic_converged 读 pending。段内
   层为 before 型变换，尾部 onion_call_next 续链；失败自毁持有包
   （parser 树无 arena，delete_node 整树）返回 PKG_NULL，跨轮状态
   exec1/comptime_names/物化环境由 pass_semantic_abort 统一回收。 */
pkg_t pass_install_layer(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next);
pkg_t pass_instantiate_layer(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next);
bool pass_generic_converged(pipe_ctx_t *ctx);
void pass_semantic_abort(pipe_ctx_t *ctx);
/* T1.4（§2.9）：typecheck 演算 + T7a 收尾挂载的 identity 复合层（实现
   在 typecheck.c）——语义期 固化树产出后、归一期前，执行序与旧 语义期
   内部直调逐字同序；mount 消费 typecheck 的 type_results 故同层保序。 */
node_t *pass_typecheck(pipe_ctx_t *ctx, node_t *tree_in);
node_t *pass_desugar(pipe_ctx_t *ctx, node_t *tree_in);
node_t *pass_closure(pipe_ctx_t *ctx, node_t *tree_in);
node_t *pass_lift(pipe_ctx_t *ctx, node_t *tree_in);
node_t *pass_method(pipe_ctx_t *ctx, node_t *tree_in);
/* T2.3-c（US202612090001 §2.7.1 层表）：raii 组三趟拆层——anon
   （匿名具名化，IN_PLACE）→ lifecycle（lc 退化/实参物化/#dispose
   脱糖，裸克隆）→ hoist（lift 提升/unwind/循环降维/三表收尾），
   执行序与旧单趟 n5 内部交织点逐字同序（黑盒零 diff 验收）。 */
node_t *pass_anon(pipe_ctx_t *ctx, node_t *tree_in);
node_t *pass_lifecycle(pipe_ctx_t *ctx, node_t *tree_in);
node_t *pass_hoist(pipe_ctx_t *ctx, node_t *tree_in);
node_t *pass_flowcheck(pipe_ctx_t *ctx, node_t *tree_in);
node_t *pass_erase_out(pipe_ctx_t *ctx, node_t *tree_in);
/* unused 检查层（US202612180001 delta-design §2.3 D3，表位 17，检查期
   收尾，PASS_IN_PLACE）：读引用登记表（ctx->uses）算活根可达闭包→
   死闭包源码序报根 warning + 可达函数未读形参 warning/discard 插入；
   带错 identity 直通。T2.1 骨架（实装 T2.3）。 */
node_t *pass_unused(pipe_ctx_t *ctx, node_t *tree_in);
/* T2.2 白盒查询 seam（US202612180001 tasks T2.2）：probe 非 NULL 时
   pass_unused 收到登记表指针即回调（ctx->uses 只读——此时仍在
   pipeline_onion_run 内，registry 收尾才销毁；probe 内同步查询断言，
   返回后勿持有）。测试外恒 NULL，生产路径零开销。 */
typedef void (*unused_use_probe_t)(use_registry_t *uses, void *user);
void pass_unused_set_probe(unused_use_probe_t probe, void *user);
/* classdown（#547 class 纯化单批，表位 18 自 17 顺移，语义不变）：
   固化后 class→struct 机械性语法糖转写——STMT_CLASS 逐槽重建为
   STMT_STRUCT（EXTENDS 丢弃、BODY 解壳 CLASS_MEMBER→FIELD、KEYWORD
   合成），产物零 class 形态（cbe 消费面零 class 可见；engine
   CLUX_TYPE_CLASS 永续保留供 exec-1 CTFE，批 D 撤销裁决）。 */
node_t *pass_classdown(pipe_ctx_t *ctx, node_t *tree_in);
/* prune 输出期剪枝层（US202612180001 delta-design §2.3 D3/§2.5 D5，
   表位 19，output 组首层，PASS_IN_PLACE）：读引用登记表剔除死实体
   （只摘 children 指针不逐节点销毁——随包 arena 批回收）；类型不剪；
   带错 identity 直通。T2.1 占位（实装 T3.2）。 */
node_t *pass_prune(pipe_ctx_t *ctx, node_t *tree_in);
program_t *pass_output(clux_sema_t *sema, node_t *final);
#ifdef __cplusplus
}
#endif
#endif

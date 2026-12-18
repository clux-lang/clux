#ifndef _H_SEMA_PASS_CTX_
#define _H_SEMA_PASS_CTX_
#include "core/allocator.h"
#include "core/vec.h"
#include "engine/context.h"
#include "parser/node.h"
#include "sema/use_registry.h"
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
/* pipe ctx（T1.2 显式化，US202612090001 §2.5）：归一化管线运行上下文
   pipe_ctx_t——演进终点为管线级单份（onion 层群共享，5.18.2 规则 5：
   层只经 ctx 显式字段读写跨层状态）。批1 平移期保留 per-pass 过渡字段
   （pass_id/arena），T1.3 起由薄壳层逐层赋值（语义同旧 runner 栈上
   ctx），T1.5 随旧 runner 退役评估退场；跨层状态字段
   （mount_arena/final_arena/type_results/dfa 等）现状仍由
   sema_t 承载（pipe_ctx_t.sema 借用通道），按 tasks.md 依赖图在
   T2.5 逐项迁入，不新增发明；install_cursor 已于 T2.0 迁入，
   fixpoint 段跨轮状态（round/pending/exec1/comptime_names/泛型
   物化环境）已于 T2.1 迁入。 */

/* pass arena：单 pass 产物树的分配通道（delta-design 2.2 per-pass
   arena 链）——pass N 读 arena_{N-1}、产树写 arena_N，pass 边界销毁
   arena_{N-1}（峰值恒 2 树）。B0 以"登记-逐释"实现：块内存逐块经
   allocator_t 统一通道分配（保持泄露检测完整性），destroy 时逐块
   释放；后续批次如需 chunk 化在实现内部替换，本接口不变。 */
typedef struct _pass_arena_t {
  allocator_t *channel; /* 块内存统一通道（ctx allocator，借用） */
  vec_t *blocks;        /* 本 arena 产出的块（destroy 逐块释放） */
  int serial;           /* 建/销序号（测试 seam：观测链交替协议） */
} pass_arena_t;

pass_arena_t *pass_arena_create(allocator_t *channel, int serial);
void pass_arena_destroy(pass_arena_t **arena);
void *pass_arena_alloc(pass_arena_t *arena, size_t size);
size_t pass_arena_block_count(const pass_arena_t *arena);
int pass_arena_serial(const pass_arena_t *arena);

/* arena 分配门面（T2）：create_node/create_vec 等基建按 allocator_t*
   协议分配，pass 产树须进本 pass arena 时经此门面——alloc 逐块经
   allocator_t 通道登记进 arena（泄露检测完整性保持），free 为 no-op
   （arena destroy 批量释放；产物树永不逐节点销毁）。门面本体亦登记
   进 arena，同生共死；同一时刻仅一个 pass 活跃（runner 串行）。 */
allocator_t *pass_arena_facade(pass_arena_t *arena);

/* 前向声明：pass 实现借主 sema 状态作演算环境（typecheck 的
   type_results/dfa 栈/return_type 字段），定义在 sema_internal.h。 */
struct _clux_sema_t;

typedef struct pipe_ctx_t {
  /* —— per-pass 过渡字段（批1 平移期保留；T1.3 起由薄壳层逐层赋值、
     批2 拆层废 pass_id 表位语义，T1.5 随旧 runner 退役评估退场） —— */
  int pass_id; /* 1..7 四段模型表位：1=语义期；2..6=归一期
                  desugar..hoist；7=检查期 flowcheck。输出期独立入口 pass_output
                  不占表位（产物形态不同，走 pipeline_output）。 */
  /* 本 pass 合成名自增 id：每 pass 从 0 独立起计数（先 ++ 再取号），
     语义域隔离防跨 pass 撞名（delta-spec 5.10.3 场景 3）。 */
  size_t synth_seq;
  pass_arena_t *arena;    /* 本 pass 产树 arena（runner 建/销） */
  clux_context_t *engine; /* ctx 借用：diag/类型表只读通道，错误经
                             clux_context_diag 上报 */
  struct _clux_sema_t *sema; /* 主 sema 借用（T5）：typecheck 演算载体——
                                type_results/dfa 栈/return_type 字段
                                与 ctx=engine 同旧管线环境。 */
  /* —— 跨层显式字段（批2 起自 sema/局部隐式通道收拢，§2.5）—— */
  size_t install_cursor; /* T2.0（US202612090001 §2.5/§2.7.3 风险 1）：
                            语义期安装段跨轮续跑的源前缀游标（原 语义期
                            安装段局部 idx 升格）——"游标即状态"：pkg 交接
                            后由后继层续读续跑；单次管线运行一份，pipeline
                            入口清零。T2.1 起在 fixpoint 段 install 层内
                            续跑（round=1 源前缀安装进度）。 */
  /* —— T2.1 fixpoint 段跨轮状态（US202612090001 §2.4/§2.5/§2.7.1）—— */
  size_t fixpoint_round; /* 段轮计数：install 层头部自增（首轮=1 即源前缀
                            安装趟）；超限报收敛失败——与旧 while 循环顶部
                            同点位同文案（FIXPOINT_MAX_ROUNDS 见 pipeline.h）。 */
  int fixpoint_pending; /* 收敛信号：instantiate 层唯一写者（materialize
                            的 again 出参），收敛谓词 pass_generic_converged
                            读；§2.4 段外其他层禁改。 */
  clux_context_t *exec1; /* exec-1 求值环境（与语义 ctx 完全隔离）：install
                            首轮建，残段 语义期残段 消费后销毁（成功路径
                            摘空防 abort 双重释放）。 */
  vec_t *comptime_names; /* comptime var 名表（借用顺序表）：install 首轮
                            建，残段折叠消费后逐条释放（同上摘空）。 */
  void *fixpoint;        /* generic_env_t* 泛型物化环境（类型归
                            旧语义期残段；T2.2 拆层随层文件升型）：install
                            首轮建，残段头部消费销毁（同上摘空）。 */
  /* —— US202612180001（delta-design §3.2）：引用登记表——sema 侧
     per-entity 引用状态唯一载体。pipeline 入口 use_registry_create
     （engine channel 统一分配）、成功/失败收尾 destroy（pass_semantic_
     abort 无涉——uses 直接 destroy）；T2.2 起七层登记接线写入，
     unused/prune 层只读。 */
  use_registry_t *uses;
} pipe_ctx_t;

/* 合成名渲染：prefix$N（'$' 中缀连接，名字合成三分法 §1.3）。N 走
   本 pass 独立 synth_seq。文本分配进本 pass arena（随 arena 生灭）；
   需要跨 arena 存活的永久名由 S9 纯克隆时 intern 进产物 program 的
   strings 表。返回 NULL = arena 分配失败。 */
char *pass_synth_name(pipe_ctx_t *ctx, const char *prefix);
#ifdef __cplusplus
}
#endif
#endif

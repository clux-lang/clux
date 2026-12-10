#ifndef _H_SEMA_ONION_
#define _H_SEMA_ONION_
#include "core/allocator.h"
#include "parser/node.h"
#include "sema/pass_ctx.h"
#include <stdbool.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
/* 洋葱管线引擎（US202612090001 delta-design §2.1-§2.4 / §3.1 / §4.1；
   delta-spec 5.18.1-5.18.3）。真运行时洋葱：每层
   layer(ctx, in_pkg, next)，层体 = before 处理 → next 前进 → after
   处理 → 返回；嵌套深度 = 安装层数，无堆分配调用链（5.18.2 规则 4）。
   三文件分立（§2.1）：本头（+onion.c）只做引擎；层安装序列（装配点）
   在 pipeline.c；按层名契约表在 verify.c。

   pkg 按值协议（5.18.1）：pkg 作为层输入传入即所有权转移、作为返回值
   传出即所有权交出；失败统一返回 PKG_NULL；free(in) = 包整体销毁
   （树随 arena 同灭，禁逐节点销毁）。层间禁止脱离 arena 交接裸 ast。
   唯一例外是入口包（T2.2/US202612090001）：输入 parser 树不属任何
   块表，与承载 arena（块表恒空）同包入管线——ext_ast 标志此形态，
   destroy 时本体逐树销毁（solidify 接手消耗后由 REBUILD 层摘标）。 */

/* 管线级共享上下文（5.18.2 规则 5）：单次管线运行的跨层持久状态。
   结构体由 T1.2（#466）在 pass_ctx.h 定稿；引擎只透传指针，不触碰
   字段。 */
typedef struct pipe_ctx_t pipe_ctx_t;

/* ---- pkg：树 + 产出块内存的不可分所有权包（5.18.1） ---- */

typedef struct pkg_t {
  node_t *ast;         /* 产物树根（层边界不允许空树） */
  pass_arena_t *arena; /* 产出该树的块内存（登记-逐释通道）；树随其同灭 */
  bool ext_ast; /* 外树标志：ast 本体不属 arena 块表（入口 parser
                           树形态），destroy 时逐树销毁；正常产物层恒
                           false（树随块表批释） */
} pkg_t;

/* PKG_NULL：失败哨兵（ast/arena 双空）。pkg_is_null 判别亦要求双空——
   半空（有树无 arena 等）是协议违约形态，不作为合法包流动。 */
static inline pkg_t pkg_null(void) {
  pkg_t pkg;
  pkg.ast = NULL;
  pkg.arena = NULL;
  pkg.ext_ast = false;
  return pkg;
}
#define PKG_NULL (pkg_null())
static inline bool pkg_is_null(pkg_t pkg) {
  return pkg.ast == NULL && pkg.arena == NULL;
}

/* ---- 层描述子（安装表条目，§3.1） ---- */

typedef enum {
  LAYER_SIMPLE,         /* onion_install 尾装的普通层 */
  LAYER_WRAP,           /* onion_wrap 套皮生成的合成层（继承内层契约） */
  LAYER_FIXPOINT_BEGIN, /* fixpoint 段开始哨兵 */
  LAYER_FIXPOINT_END, /* fixpoint 段结束哨兵（调收敛谓词/驱动回跳；
                            收敛后经主游标续走段外下游层） */
} layer_kind_t;

struct layer_next_t;
typedef struct layer_next_t layer_next_t;

/* 层签名（§4.1）：in 传入即所有权转移；返回值传出即所有权交出；
   返回 PKG_NULL = 失败（层须先销毁自己持有的 pkg，§5.2）。next 是
   栈帧值，层内有效、禁逃逸（5.18.2 规则 4）。 */
typedef pkg_t (*layer_fn)(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next);

/* wrap 前置/后置钩刀：同 pkg 所有权协议；返回 PKG_NULL = 失败。 */
typedef pkg_t (*layer_hook_t)(pipe_ctx_t *ctx, pkg_t in);

/* fixpoint 收敛谓词：读 ctx 侧信号（fixpoint_pending，仅 instantiate
   层置位）；true = 收敛，false = 未收敛继续下一轮。 */
typedef bool (*converge_fn)(pipe_ctx_t *ctx);

/* 层产物形态契约（5.18.2 规则 6）：按层名分派；wrap 合成层自动继承
   （onion_wrap 原位改写同一描述子）。返回 true = 通过；desc.verify
   缺省 NULL = 缺契约 = 违约（delta-design §6 风险 3 缓解：防漏挂
   静默通过），边界即快速失败。 */
typedef bool (*layer_verify_fn)(pipe_ctx_t *ctx,
                                const char *layer_name,
                                pkg_t out);

typedef struct layer_desc_t {
  const char *name; /* 借用：编译期字面量（与契约表键同源），不拷贝 */
  layer_kind_t kind;
  layer_fn fn;            /* SIMPLE 本体 / WRAP 内层实现 */
  layer_hook_t before;    /* 仅 WRAP：前置钩刀 */
  layer_hook_t after;     /* 仅 WRAP：后置钩刀 */
  layer_verify_fn verify; /* 层产物契约（装配点经 set_verify 接线） */
  /* 仅 FIXPOINT_END：段回跳与收敛参数（onion_fixpoint_end 从段首
     BEGIN 描述子复制定稿） */
  int fixpoint_begin;   /* 回跳目标：段首 BEGIN 的表下标 */
  int max_rounds;       /* 段轮上限：达上限仍未收敛 = 收敛失败 */
  converge_fn converge; /* 收敛谓词（NULL = 恒收敛，单轮等价） */
} layer_desc_t;

/* 栈游标（§2.3）：层描述子数组 + 下标，栈帧值禁逃逸。子游标（fixpoint
   回跳）截断 count 界定段体范围；游标耗尽时 onion_call_next 直传。 */
struct layer_next_t {
  const layer_desc_t *layers;
  int count;
  int index;
  pipe_ctx_t *ctx;
};

typedef struct _onion_t onion_t; /* 不透明：层表 + allocator，挂 sema */

/* ---- 引擎生命周期（§4.1） ---- */

onion_t *onion_create(allocator_t *alloc);
void onion_destroy(onion_t **onion);

/* ---- 组合 API（5.18.3） ---- */

/* 尾装一个层（规则 7）：name 借用编译期字面量。verify 初始缺省
   （=NULL），装配点务必经 onion_layer_set_verify 接线契约——缺契约
   在层边界即违约快速失败。 */
void onion_install(onion_t *onion, const char *name, layer_fn fn);

/* 套皮（规则 8）：对已装层 target 原位改写为 WRAP 合成层——换名、
   加 before/after 钩刀，fn 与 verify 保留（内层实现与契约继承零改
   动）。target 缺失 = API 误用，静默忽略。 */
void onion_wrap(onion_t *onion,
                const char *target,
                const char *name,
                layer_hook_t before,
                layer_hook_t after);

/* fixpoint 段界哨兵（规则 9）：把 [begin, end] 内的层标为循环体——
   end 触发收敛检查，未收敛回跳重走段内层，达 max_rounds 报收敛失
   效（PKG_NULL）。begin/end 须成对调用，end 匹配最近未闭合的
   begin；嵌套段不支持（现网语义期仅一段，§2.4）。converge 为 NULL
   时恒收敛（单轮等价）。 */
void onion_fixpoint_begin(onion_t *onion,
                          const char *label,
                          int max_rounds,
                          converge_fn converge);
void onion_fixpoint_end(onion_t *onion);

/* 契约接线（§4.1 定稿之外的装配辅助）：按层名挂 verify；wrap 合成层
   继承即源于 onion_wrap 不动 verify 字段。层名缺失 = 误用，静默忽略。 */
void onion_layer_set_verify(onion_t *onion,
                            const char *name,
                            layer_verify_fn verify);

/* ---- 执行（§4.1 / §5.1-§5.2） ---- */

/* 一次运行：快照层表 → 从首层嵌套下行；任一层返回 PKG_NULL 或 verify
   违约即 unwind（违约边界销毁持有包 → 逐层直传失败，跳过 next/after
   变换体）→ 返回 PKG_NULL。成功返回末层产物（所有权交出）。 */
pkg_t onion_run(onion_t *onion, pipe_ctx_t *ctx, pkg_t in);

/* 点名截断运行（调试 golden seam，US202612090001 delta-design §2.9/
   §4.2）：快照层表前 count 截到层名 layer_name 所在层（含该层），
   截断位之后安装的层不执行。T3.2 起 pipeline_run_upto 表位族已退役
   ——管线装配点（pipeline_onion_run，sema_internal.h）以层名直调本
   接口；测试侧经其收编（onion 装配私有，不直暴露本接口给测试）。
   layer_name 缺失（未知名/NULL 参数）= 拒绝：返回 PKG_NULL 且
   不消费输入包（所有权仍在调用方，须自行销毁）。 */
pkg_t onion_run_upto(onion_t *onion,
                     pipe_ctx_t *ctx,
                     pkg_t in,
                     const char *layer_name);

/* 层内前进唯一原语（5.18.2 规则 4）：游标耗尽直传 in；PKG_NULL 入参
   不分派层、原样直传（失败下游不执行）。 */
pkg_t onion_call_next(layer_next_t *next, pkg_t in);

/* 包整体销毁：树随 arena 同灭，禁逐节点销毁；ext_ast 外树（入口
   parser 树形态）本体逐树销毁。恒返回 PKG_NULL 便于失败路径链式
   直传。ctx 预留（final_arena 挂载等归装配点）。 */
pkg_t onion_pkg_destroy(pipe_ctx_t *ctx, pkg_t pkg);
#ifdef __cplusplus
}
#endif
#endif

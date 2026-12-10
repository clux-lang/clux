#ifndef _H_SEMA_SEMA_
#define _H_SEMA_SEMA_
#include "core/allocator.h"
#include "core/program.h"
#include "engine/context.h"
#include "parser/node.h"
#include "sema/fixpoint.h"
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
/* sema 门面（T12 切换批，codespec US202611280001 delta-design §2 四段
   模型）：
   - 阶段一 sema_walk：驱动归一化管线全程（语义期 → 归一期
     desugar..hoist → 检查期 flowcheck），固化树存 sema（final_arena 持有，随
     sema 销毁）。管线消耗输入树（含失败路径），调用方对入参不再负
     所有权责任。
   - 阶段二 sema_emit：输出期纯克隆——管线固化树 → 全新 program_t
     （out_allocator 上，与 engine 无关）。不消耗固化树，可重复调用。
   借用关系：ctx 与 out_allocator 均归调用方；sema 本体随 engine 侧
   allocator 生死。walk 出现 ERROR 级 diag 即失败返回（fail-fast），
   不 emit。 */
typedef struct _clux_sema_t clux_sema_t;

clux_sema_t *sema_create(clux_context_t *ctx, allocator_t *out_allocator);
void sema_destroy(clux_sema_t **sema);

/* 阶段一。program 必须是 CLUX_NODE_PROGRAM；walk 只允许执行一次，
   重复调用返回 -1 并记 diag。返回 0 = 管线全程走完且无 ERROR 级
   diag；-1 = 结构非法、管线失败或语义错误（fail-fast，delta-design
   §5——旧"语义错误仍返回 0、由调用方查 has_error"协议已废弃）。 */
int sema_walk(clux_sema_t *sema, node_t *program);

bool sema_has_error(const clux_sema_t *sema);

/* 阶段二：管线固化树纯克隆输出全新 program_t（out_allocator，归调用
   方所有）。前置：walk 成功完成且无 ERROR 级 diag，否则返回 NULL。
   不消耗固化树（可重复调用，产物各自独立）。 */
program_t *sema_emit(clux_sema_t *sema);

/* 类型结果表查询（§8.5 第一版）：check pass 记录的节点类型——STMT_VAR
   语句节点、EXPR_CONSTRUCT_FIELD 节点、foreach 迭代变量 name 节点。
   返回借用指针（类型归 engine context 托管）；未入表或类型不可得
   返回 NULL。emit 侧渲染回填在 P10 接入。 */
clux_type_t *sema_get_node_type(clux_sema_t *sema, node_t *node);

/* 不动点表（delta-design 2.11）：语义期 typecheck 收尾挂载 id 之后，
   类型/函数对象即不变点。借用指针（表随 sema 生灭）：挂载器写入，
   closure/lift/method 提升 pass 与输出期 id 消解消费。 */
sema_fixpoint_t *sema_get_fixpoint(clux_sema_t *sema);

/* 管线固化树借用访问器（测试专用接口）：类型结果表按固化树节点指针
   记录，而 emit 是纯克隆（产物指针不进类型结果表）——sema_get_node_type
   配套的断言须从固化树收集节点锚点。前置：walk 成功（语义错误中止
   管线、final_tree 为 NULL，fail-fast 协议见 sema_walk）；walk 未走、
   失败或语义报错返回 NULL。借用指针，sema_destroy 前有效。 */
node_t *sema_borrow_final_tree(clux_sema_t *sema);
#ifdef __cplusplus
}
#endif
#endif

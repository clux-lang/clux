#ifndef _H_EXEC_EXEC_
#define _H_EXEC_EXEC_
#include "engine/interface.h"
#include "parser/node.h"
#ifdef __cplusplus
extern "C" {
#endif
clux_value_t *exec_node(clux_context_t *ctx, node_t *node);
/* 操作数求值统一消费通道：error 优先传播 + shadow 拒绝 + TDZ 消费校验。
   expr/stmt 的所有操作数读取（右值、条件、实参等）必经此处。 */
clux_value_t *exec_operand(clux_context_t *ctx, node_t *node);
/* 取址操作数通道（.§3.15.5a 调用点豁免）：TDZ 放行并随取址清标志
   ——退化钩子构造通道（.& 首实参）到位构造的运行期协同。 */
clux_value_t *exec_operand_ref(clux_context_t *ctx, node_t *node);
/* 类型操作数求值通道：要求操作数产出 type value，返回被描述类型；
   失败返回 NULL 且 *out_err 携带 error。内建 #none/#some/#sizeof 等复用。 */
clux_type_t *
exec_operand_type(clux_context_t *ctx, node_t *node, clux_value_t **out_err);
/* 编译器内建 #name(arg, ...) 的执行入口（src/exec/builtin.c）。 */
clux_value_t *exec_expr_builtin(clux_context_t *ctx, node_t *node);
/* 分派表槽位探测（US202612160001 T2.4 验收③）：模块级语句槽位
   （STMT_IMPORT/STMT_REEXPORT）保持 NULL 是设计决定——exec 是 CTFE
   函数级工具，模块级语句进入 exec 前已被编排层消解。 */
int exec_node_has_handler(node_kind_t kind);
#ifdef __cplusplus
}
#endif
#endif

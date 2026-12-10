/* transform_expr.c——表达式验证（拆分自 transform.c，US202612100001
   delta-design D2）。算法语义详述见原 transform.c 头注释
   （transform_internal.h 转录），本文件为表达式段搬移：M1 白名单
   递归验证（字面量/group/assign/call/binary）；binary-as 转型右子
   走 tr_type；运算符符号白名单由 printer 收口。 */
#include "cbe/transform_internal.h"
#include "parser/node_assign.h"
#include "parser/node_binary.h"
#include "parser/node_call.h"
#include "parser/node_group.h"

bool tr_expr(cbe_ctx_t *ctx, node_t *node) {
  switch (node_get_kind(node)) {
  case CLUX_NODE_LITERAL_NUMERIC:
  case CLUX_NODE_LITERAL_STRING:
  case CLUX_NODE_LITERAL_BOOLEAN:
  case CLUX_NODE_LITERAL_IDENTIFIER:
    return true; /* printer 渲染依赖源码区间文本 */
  case CLUX_NODE_EXPR_GROUP: {
    node_t *expr = group_node_get_expr(node);
    if (!expr) {
      return cbe_fail_unsupported(ctx, node, cbe_kind_desc(node));
    }
    return tr_expr(ctx, expr);
  }
  case CLUX_NODE_EXPR_ASSIGN: {
    node_t *left = assign_node_get_left(node);
    node_t *value = assign_node_get_value(node);
    if (!left || !value) {
      return cbe_fail_unsupported(ctx, node, cbe_kind_desc(node));
    }
    return tr_expr(ctx, left) && tr_expr(ctx, value);
  }
  case CLUX_NODE_EXPR_CALL: {
    node_t *callee = call_node_get_callee(node);
    if (!callee) {
      return cbe_fail_unsupported(ctx, node, cbe_kind_desc(node));
    }
    if (!tr_expr(ctx, callee)) {
      return false;
    }
    size_t argc = call_node_get_arg_count(node);
    for (size_t i = 0; i < argc; i++) {
      if (!tr_expr(ctx, call_node_get_arg(node, i))) {
        return false;
      }
    }
    return true;
  }
  case CLUX_NODE_EXPR_BINARY: {
    node_t *left = binary_node_get_left(node);
    node_t *right = binary_node_get_right(node);
    node_t *symbol = binary_node_get_symbol(node);
    if (!symbol || (!left && !right)) {
      return cbe_fail_unsupported(ctx, node, cbe_kind_desc(node));
    }
    if (left && !tr_expr(ctx, left)) {
      return false;
    }
    if (right && !tr_expr(ctx, right)) {
      return false;
    }
    /* binary-as 转型（M1-2 形态对照固化点）：右子为类型表达式。 */
    if (left && right && loc_text_is(symbol, "as")) {
      return tr_type(ctx, right);
    }
    /* 其余运算符（二元/一元前缀/后缀）符号白名单由 printer 收口。 */
    return true;
  }
  default:
    return cbe_fail_unsupported(ctx, node, cbe_kind_desc(node));
  }
}

/* transform_stmt.c——语句验证（拆分自 transform.c，US202612100001
   delta-design D2）。算法语义详述见原 transform.c 头注释
   （transform_internal.h 转录），本文件为语句段搬移：M1 白名单
   （block/expr/return/if/while/var/empty/break/continue）；局部 var
   须显式类型+初始化器，export/comptime/装饰器形态显式拒绝。 */
#include "cbe/transform_internal.h"
#include "parser/node_stmt_if.h"
#include "parser/node_stmt_return.h"
#include "parser/node_stmt_var.h"
#include "parser/node_stmt_while.h"

/* ---- 变量定义语句（M1 局部形态：显式类型 + 初始化器） ---- */

static bool tr_var(cbe_ctx_t *ctx, node_t *node) {
  node_t *type = stmt_var_node_get_type(node);
  node_t *name = stmt_var_node_get_name(node);
  node_t *value = stmt_var_node_get_value(node);
  if (!name) {
    return cbe_fail_unsupported(ctx, node, cbe_kind_desc(node));
  }
  if (!type) {
    return cbe_fail_unsupported(ctx, node, "无类型标注的变量定义");
  }
  if (!value) {
    return cbe_fail_unsupported(ctx, node, "无初始化器的变量定义");
  }
  if (stmt_var_node_get_export(node)) {
    return cbe_fail_unsupported(ctx, node, "export 变量定义");
  }
  if (stmt_var_node_get_comptime(node)) {
    return cbe_fail_unsupported(ctx, node, "comptime 变量定义");
  }
  if (stmt_var_node_get_decorator_count(node) > 0) {
    return cbe_fail_unsupported(ctx, node, "带装饰器的变量定义");
  }
  if (!tr_type(ctx, type)) {
    return false;
  }
  return tr_expr(ctx, value);
}

/* ---- 语句（M1 白名单） ---- */

bool tr_stmt(cbe_ctx_t *ctx, node_t *node) {
  switch (node_get_kind(node)) {
  case CLUX_NODE_STMT_BLOCK: {
    vec_t *children = node_get_children(node);
    size_t count = vec_get_size(children);
    for (size_t i = 0; i < count; i++) {
      if (!tr_stmt(ctx, (node_t *)vec_get(children, i))) {
        return false;
      }
    }
    return true;
  }
  case CLUX_NODE_STMT_EXPR: {
    node_t *expr = node_get_child(node, 0);
    if (!expr) {
      return cbe_fail_unsupported(ctx, node, cbe_kind_desc(node));
    }
    return tr_expr(ctx, expr);
  }
  case CLUX_NODE_STMT_RETURN: {
    node_t *value = stmt_return_node_get_value(node);
    return !value || tr_expr(ctx, value);
  }
  case CLUX_NODE_STMT_IF: {
    node_t *cond = stmt_if_node_get_condition(node);
    node_t *then = stmt_if_node_get_then(node);
    if (!cond || !then) {
      return cbe_fail_unsupported(ctx, node, cbe_kind_desc(node));
    }
    if (!tr_expr(ctx, cond) || !tr_stmt(ctx, then)) {
      return false;
    }
    node_t *els = stmt_if_node_get_else(node);
    return !els || tr_stmt(ctx, els);
  }
  case CLUX_NODE_STMT_WHILE: {
    node_t *cond = stmt_while_node_get_condition(node);
    node_t *body = stmt_while_node_get_body(node);
    if (!cond || !body) {
      return cbe_fail_unsupported(ctx, node, cbe_kind_desc(node));
    }
    return tr_expr(ctx, cond) && tr_stmt(ctx, body);
  }
  case CLUX_NODE_STMT_VAR:
    return tr_var(ctx, node);
  case CLUX_NODE_STMT_EMPTY:
  case CLUX_NODE_STMT_BREAK:
  case CLUX_NODE_STMT_CONTINUE:
    return true;
  case CLUX_NODE_STMT_TEST:
    /* M2-7b：test 块归 clux test 体系（后续单独立项），build 输出
       完全无视，不产 C 代码。 */
    return true;
  default:
    return cbe_fail_unsupported(ctx, node, cbe_kind_desc(node));
  }
}

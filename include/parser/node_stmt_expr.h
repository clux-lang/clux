#ifndef _H_PARSER_NODE_STMT_EXPR_
#define _H_PARSER_NODE_STMT_EXPR_
#include "core/allocator.h"
#include "parser/node.h"
#ifdef __cplusplus
extern "C" {
#endif

/* 表达式语句 expr ';'，只有一个子节点。 */
#define CLUX_STMT_EXPR_EXPR 0
#define CLUX_STMT_EXPR_CHILDREN_SIZE 1

node_t *create_stmt_expr_node(allocator_t *allocator);
void stmt_expr_node_set_expr(node_t *self, node_t *expr);
node_t *stmt_expr_node_get_expr(node_t *self);

/* 丢弃语句 `_ = expr;`（US202612170002 T2.2）：parser 永不产出本 kind
   （先例 EXPR_PTR_MEMBER 的寄生模式），sema 输出期（pass_output 产物
   克隆）自语句级 `_ = expr` 转写合成。#368 丢弃绑定无存储、无绑定名，
   C 无对应实体，转写为专用形态交由 cbe 通用渲染 `(void)(expr);`。
   布局与 STMT_EXPR 同构（单子节点：被丢弃表达式）。exec 不分派（合成
   晚于 exec-1 语义求值，仅存在于 program_t 产物）。 */
#define CLUX_STMT_DISCARD_VALUE 0
#define CLUX_STMT_DISCARD_CHILDREN_SIZE 1

node_t *create_stmt_discard_node(allocator_t *allocator);
void stmt_discard_node_set_value(node_t *self, node_t *value);
node_t *stmt_discard_node_get_value(node_t *self);
#ifdef __cplusplus
}
#endif
#endif

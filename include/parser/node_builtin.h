#ifndef _H_PARSER_NODE_BUILTIN_
#define _H_PARSER_NODE_BUILTIN_
#include "core/allocator.h"
#include "parser/node.h"
#ifdef __cplusplus
extern "C" {
#endif

/* 编译器内建 #name(arg, ...)。
   NAME 为去掉 '#' 的内建名符号；TYPE 为语义期回填专用槽（判别通道
   合成叶 $ptr/$opt，slice TYPE 槽同协议）：parser 不填、to_json 不渲、
   NULL=未回填；其后为实参，数量可变，因此 children 长度 =
   CLUX_EXPR_BUILTIN_FIRST_ARG + 实参个数。 */
#define CLUX_EXPR_BUILTIN_NAME 0
#define CLUX_EXPR_BUILTIN_TYPE 1
#define CLUX_EXPR_BUILTIN_FIRST_ARG 2

node_t *create_builtin_node(allocator_t *allocator);
void builtin_node_set_name(node_t *self, node_t *name);
node_t *builtin_node_get_name(node_t *self);
/* TYPE 槽回填/读取（sema mount 通道；cbe printer 只作 location_is 判据）。 */
void builtin_node_set_type(node_t *self, node_t *type);
node_t *builtin_node_get_type(node_t *self);
void builtin_node_add_arg(node_t *self, node_t *arg);
size_t builtin_node_get_arg_count(node_t *self);
/* 越界返回 NULL。 */
node_t *builtin_node_get_arg(node_t *self, size_t idx);
#ifdef __cplusplus
}
#endif
#endif

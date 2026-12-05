#ifndef _H_PARSER_NODE_CLASS_DECL_
#define _H_PARSER_NODE_CLASS_DECL_
#include "core/allocator.h"
#include "parser/node.h"
#ifdef __cplusplus
extern "C" {
#endif

/* 类声明 class Name [generics]? [extends Type]? [implements ...]? { members }
   （delta-spec §5.16.1）。装饰器属于外层语句（stmt_class），不在本节点内。
   KEYWORD 为 `class` 符号；NAME 为类名；
   GENERICS 为泛型参数列表（无泛型时为 NULL）；
   EXTENDS 为基类类型表达式（无 extends 时为 NULL）；
   IMPLEMENTS 为接口列表（无 implements 时为 NULL）；
   BODY 为成员列表节点（CLUX_NODE_CLASS_MEMBERS），无体前向声明时为 NULL。 */
#define CLUX_EXPR_CLASS_DECL_KEYWORD 0
#define CLUX_EXPR_CLASS_DECL_NAME 1
#define CLUX_EXPR_CLASS_DECL_GENERICS 2
#define CLUX_EXPR_CLASS_DECL_EXTENDS 3
#define CLUX_EXPR_CLASS_DECL_IMPLEMENTS 4
#define CLUX_EXPR_CLASS_DECL_BODY 5
#define CLUX_EXPR_CLASS_DECL_CHILDREN_SIZE 6

node_t *create_class_decl_node(allocator_t *allocator);
void class_decl_node_set_keyword(node_t *self, node_t *keyword);
node_t *class_decl_node_get_keyword(node_t *self);
void class_decl_node_set_name(node_t *self, node_t *name);
node_t *class_decl_node_get_name(node_t *self);
/* GENERICS 允许为 NULL（无泛型）。 */
void class_decl_node_set_generics(node_t *self, node_t *generics);
node_t *class_decl_node_get_generics(node_t *self);
/* EXTENDS 允许为 NULL（无基类）。 */
void class_decl_node_set_extends(node_t *self, node_t *extends_node);
node_t *class_decl_node_get_extends(node_t *self);
/* IMPLEMENTS 允许为 NULL（无 implements）。 */
void class_decl_node_set_implements(node_t *self, node_t *implements);
node_t *class_decl_node_get_implements(node_t *self);
/* BODY 为 CLUX_NODE_CLASS_MEMBERS；无体前向声明与容错时为 NULL。 */
void class_decl_node_set_body(node_t *self, node_t *body);
node_t *class_decl_node_get_body(node_t *self);
#ifdef __cplusplus
}
#endif
#endif

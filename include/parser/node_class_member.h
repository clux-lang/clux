#ifndef _H_PARSER_NODE_CLASS_MEMBER_
#define _H_PARSER_NODE_CLASS_MEMBER_
#include "core/allocator.h"
#include "parser/node.h"
#ifdef __cplusplus
extern "C" {
#endif

/* class 成员列表 { member ... }（delta-spec §5.16.1）。
   children 按源码顺序为 CLUX_NODE_CLASS_MEMBER 包装节点。 */
node_t *create_class_members_node(allocator_t *allocator);
void class_members_node_add_member(node_t *self, node_t *member);
size_t class_members_node_get_member_count(node_t *self);
/* 越界返回 NULL。 */
node_t *class_members_node_get_member(node_t *self, size_t idx);

/* class 成员包装：PUB 为 `pub` 符号（私有成员为 NULL）；
   MEMBER 为 FIELD / STMT_VAR / STMT_FUNC / STMT_TYPE / STRUCT_EMBED，
   容错时可为 NULL。 */
#define CLUX_CLASS_MEMBER_PUB 0
#define CLUX_CLASS_MEMBER_MEMBER 1
#define CLUX_CLASS_MEMBER_CHILDREN_SIZE 2

node_t *create_class_member_node(allocator_t *allocator);
/* PUB 允许为 NULL（私有成员）。 */
void class_member_node_set_pub(node_t *self, node_t *pub);
node_t *class_member_node_get_pub(node_t *self);
/* MEMBER 容错时可为 NULL。 */
void class_member_node_set_member(node_t *self, node_t *member);
node_t *class_member_node_get_member(node_t *self);
#ifdef __cplusplus
}
#endif
#endif

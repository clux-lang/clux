#ifndef _H_PARSER_NODE_BINARY_
#define _H_PARSER_NODE_BINARY_
#include "core/allocator.h"
#include "parser/node.h"
#ifdef __cplusplus
extern "C" {
#endif

/* 二元表达式节点（白皮书 §5.3）。
   一元前缀/后缀运算符复用同一形态：前缀 LEFT 为 NULL，后缀 RIGHT 为 NULL，
   靠缺失的一侧区分三种用法。
   TYPE 槽（M2-7b 批 22）：判别通道叶（mount 回填的 $ 前缀合成叶，
   如 str ==/!= 的 $str），parser 不填、to_json/unparse 不渲、仅 cbe
   printer 作 location_is 判据（BUILTIN TYPE 槽同协议）。 */
#define CLUX_EXPR_BINARY_CHILDREN_SIZE 4
#define CLUX_EXPR_BINARY_LEFT 0
#define CLUX_EXPR_BINARY_SYMBOL 1
#define CLUX_EXPR_BINARY_RIGHT 2
#define CLUX_EXPR_BINARY_TYPE 3

/* 创建二元/一元/后缀节点。三者共用同一节点形态，槽位全部预置为 NULL，
   由调用方按语义填入对应侧。 */
node_t *create_binary_node(allocator_t *allocator);
node_t *create_unary_node(allocator_t *allocator);
node_t *create_postfix_node(allocator_t *allocator);
/* 指针接收者成员访问节点（#533 M2-7b 批 31）：复用 binary 四槽布局，
   SYMBOL 恒 "."，TYPE 槽协议弃用（恒 NULL）。parser 永不产出本 kind，
   由 sema mount 在指针接收者判定点从 binary "." 节点替换产出。 */
node_t *create_ptr_member_node(allocator_t *allocator);

/* 槽位读写。LEFT/RIGHT 允许为 NULL（一元形态缺一侧）；SYMBOL 必有。 */
void binary_node_set_left(node_t *self, node_t *left);
node_t *binary_node_get_left(node_t *self);
void binary_node_set_symbol(node_t *self, node_t *symbol);
node_t *binary_node_get_symbol(node_t *self);
void binary_node_set_right(node_t *self, node_t *right);
node_t *binary_node_get_right(node_t *self);
/* 判别通道槽（M2-7b 批 22）：缺省 NULL。 */
void binary_node_set_type(node_t *self, node_t *type);
node_t *binary_node_get_type(node_t *self);
#ifdef __cplusplus
}
#endif
#endif

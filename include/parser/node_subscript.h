#ifndef _H_PARSER_NODE_SUBSCRIPT_
#define _H_PARSER_NODE_SUBSCRIPT_
#include "core/allocator.h"
#include "parser/node.h"
#ifdef __cplusplus
extern "C" {
#endif

/* 下标/实例化节点：base[arg, ...]。
   语法阶段无法区分下标与实例化（两者同形），由 sema 按 BASE 的类型判定。
   TYPE 槽（M2-7b 批 22）：判别通道叶（mount 回填的 $arr/$slice 合成
   叶），parser 不填、to_json/unparse 不渲、仅 cbe printer 作
   location_is 判据（BUILTIN TYPE 槽同协议）。
   children 长度 = CLUX_EXPR_SUBSCRIPT_FIRST_ARG + 实参个数。 */
#define CLUX_EXPR_SUBSCRIPT_BASE 0
#define CLUX_EXPR_SUBSCRIPT_TYPE 1
#define CLUX_EXPR_SUBSCRIPT_FIRST_ARG 2

/* 创建时只有 BASE/TYPE 槽（TYPE 为 NULL，无实参）。 */
node_t *create_subscript_node(allocator_t *allocator);
void subscript_node_set_base(node_t *self, node_t *base);
node_t *subscript_node_get_base(node_t *self);
/* 判别通道槽（M2-7b 批 22）：缺省 NULL。 */
void subscript_node_set_type(node_t *self, node_t *type);
node_t *subscript_node_get_type(node_t *self);
/* 追加一个实参（下标或实例化参数）。 */
void subscript_node_add_arg(node_t *self, node_t *arg);
size_t subscript_node_get_arg_count(node_t *self);
/* 越界返回 NULL。 */
node_t *subscript_node_get_arg(node_t *self, size_t idx);
#ifdef __cplusplus
}
#endif
#endif

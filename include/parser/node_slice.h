#ifndef _H_PARSER_NODE_SLICE_
#define _H_PARSER_NODE_SLICE_
#include "core/allocator.h"
#include "parser/node.h"
#ifdef __cplusplus
extern "C" {
#endif

/* 切片节点：base[lo?:hi?]，LO/HI 可为 NULL（省略该端）。TYPE 为语义期
   回填的元素类型（M2-7b 批 15，T7b 显式化协议扩展）：mount 消费
   typecheck 类型结果表，具名标量元素显式化为 ident leaf；复合元素
   形态不强填（cbe 按缺槽显式拒绝）。parser 层不填，to_json 不渲。 */
#define CLUX_EXPR_SLICE_CHILDREN_SIZE 4
#define CLUX_EXPR_SLICE_BASE 0
#define CLUX_EXPR_SLICE_LO 1
#define CLUX_EXPR_SLICE_HI 2
#define CLUX_EXPR_SLICE_TYPE 3

node_t *create_slice_node(allocator_t *allocator);
void slice_node_set_base(node_t *self, node_t *base);
node_t *slice_node_get_base(node_t *self);
/* LO/HI 允许为 NULL。 */
void slice_node_set_lo(node_t *self, node_t *lo);
node_t *slice_node_get_lo(node_t *self);
void slice_node_set_hi(node_t *self, node_t *hi);
node_t *slice_node_get_hi(node_t *self);
/* TYPE 槽：语义期回填专用（cbe 复合字面量元素类型）；NULL=未回填。 */
void slice_node_set_type(node_t *self, node_t *type);
node_t *slice_node_get_type(node_t *self);
#ifdef __cplusplus
}
#endif
#endif

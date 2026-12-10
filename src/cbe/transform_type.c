/* transform_type.c——类型表达式验证（拆分自 transform.c，US202612100001
   delta-design D2）。算法语义详述见原 transform.c 头注释
   （transform_internal.h 转录），本文件为类型段搬移：M1 标量叶子 +
   *T 指针前缀放行；M2-1 增 []T 切片（左子缺失形态）；[N]T 定长数组
   显式拒绝；未覆盖 kind 显式报错，禁止静默跳过。 */
#include "cbe/transform_internal.h"
#include "parser/node_binary.h"

bool tr_type(cbe_ctx_t *ctx, node_t *type) {
  switch (node_get_kind(type)) {
  case CLUX_NODE_LITERAL_IDENTIFIER:
    return true; /* 标量/用户类型名，printer 负责标量映射 */
  case CLUX_NODE_EXPR_BINARY: {
    /* 放行 *T 指针前缀与 []T 切片（均一元形态：左子空）；const/
        volatile/out 等 M2 复合类型在此显式拒绝（M1-2 形态对照固化
        点：识别后报错，不静默）。 */
    node_t *left = binary_node_get_left(type);
    node_t *right = binary_node_get_right(type);
    node_t *symbol = binary_node_get_symbol(type);
    if (!left && right && symbol && loc_text_is(symbol, "*")) {
      return tr_type(ctx, right);
    }
    if (symbol && loc_text_is_brackets(symbol)) {
      if (left) {
        return cbe_fail_unsupported(ctx, type, "定长数组类型");
      }
      if (!right) {
        return cbe_fail_unsupported(ctx, type, "复合类型");
      }
      /* []T 切片（M2-1）：printer 渲染 clux_slice_<elem> typedef。 */
      return tr_type(ctx, right);
    }
    return cbe_fail_unsupported(ctx, type, "复合类型");
  }
  default:
    return cbe_fail_unsupported(ctx, type, cbe_kind_desc(type));
  }
}

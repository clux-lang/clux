/* transform_expr.c——表达式验证（拆分自 transform.c，US202612100001
   delta-design D2）。算法语义详述见原 transform.c 头注释
   （transform_internal.h 转录），本文件为表达式段搬移：M1 白名单
   递归验证（字面量/group/assign/call/binary）；binary-as 转型右子
   走 tr_type；运算符符号白名单由 printer 收口。 */
#include "cbe/transform_internal.h"
#include "parser/node_assign.h"
#include "parser/node_binary.h"
#include "parser/node_builtin.h"
#include "parser/node_call.h"
#include "parser/node_construct.h"
#include "parser/node_construct_field.h"
#include "parser/node_group.h"
#include "parser/node_slice.h"
#include "parser/node_subscript.h"
#include "parser/node_ternary.h"

bool tr_expr(cbe_ctx_t *ctx, node_t *node) {
  switch (node_get_kind(node)) {
  case CLUX_NODE_LITERAL_NUMERIC:
  case CLUX_NODE_LITERAL_STRING:
  case CLUX_NODE_LITERAL_BOOLEAN:
  case CLUX_NODE_LITERAL_IDENTIFIER:
    return true; /* printer 渲染依赖源码区间文本 */
  case CLUX_NODE_LITERAL_UNDEFINED:
    /* M2-7b 批 13：undefined → C 零初始化器 {0}（N5 合成
       var <tmp>: T = undefined 中转变量），printer 收口渲染。 */
    return true;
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
  case CLUX_NODE_EXPR_SUBSCRIPT: {
    /* M2-7b 批 10：下标表达式（[N]T 数组/切片取元素；语义期之后表达式
       位置的下标是纯索引，泛型实例化只在类型位置）。base + 逐 arg 递归。
       M2-7b 批 22：TYPE 槽为 mount 回填的判别叶（$arr/$slice 合成叶，
       阶段数组值语义/越界检查分派），非类型表达式不走 tr_type；缺槽
       显式拒绝，与 printer 同判据——双层跳过原则。 */
    if (!subscript_node_get_type(node)) {
      return cbe_fail_unsupported(
          ctx, node, "subscript without a discriminator channel");
    }
    node_t *base = subscript_node_get_base(node);
    if (!base) {
      return cbe_fail_unsupported(ctx, node, "subscript without base");
    }
    if (!tr_expr(ctx, base)) {
      return false;
    }
    size_t argc = subscript_node_get_arg_count(node);
    for (size_t i = 0; i < argc; i++) {
      if (!tr_expr(ctx, subscript_node_get_arg(node, i))) {
        return false;
      }
    }
    return true;
  }
  case CLUX_NODE_EXPR_CONSTRUCT: {
    /* M2-7b 批 10：函数体内构造表达式 → C 聚合字面量（复合字面量语境；
       TYPE 槽不渲，目标类型由消费位置承担）。元素递归白名单，
       具名字段须有名有值。 */
    size_t count = construct_node_get_elem_count(node);
    for (size_t i = 0; i < count; i++) {
      node_t *elem = construct_node_get_elem(node, i);
      if (!elem) {
        return cbe_fail_unsupported(ctx, node, "null construct element");
      }
      if (node_get_kind(elem) == CLUX_NODE_EXPR_CONSTRUCT_FIELD) {
        if (!construct_field_node_get_name(elem) ||
            !construct_field_node_get_value(elem)) {
          return cbe_fail_unsupported(
              ctx, elem, "unnamed or valueless construct field");
        }
        elem = construct_field_node_get_value(elem);
      }
      if (!tr_expr(ctx, elem)) {
        return false;
      }
    }
    return true;
  }
  case CLUX_NODE_EXPR_SLICE: {
    /* M2-7b 批 15：切片表达式 → C 复合字面量 (clux_slice_<elem>){...}。
       四槽全非 NULL 才放行：BASE/LO/HI 递归；TYPE 为 mount 回填的元素
       类型 leaf（T7b 显式化协议，类型位置不走 tr_expr，printer 侧
       pr_slice_type 自行校验）。缺省边界（lo/hi 为 NULL）/未回填元素
       类型显式拒绝（进下批失败面）。 */
    node_t *base = slice_node_get_base(node);
    if (!base) {
      return cbe_fail_unsupported(ctx, node, "slice without base");
    }
    if (!slice_node_get_lo(node) || !slice_node_get_hi(node) ||
        !slice_node_get_type(node)) {
      return cbe_fail_unsupported(
          ctx, node, "slice without explicit bounds or element type");
    }
    return tr_expr(ctx, base) && tr_expr(ctx, slice_node_get_lo(node)) &&
           tr_expr(ctx, slice_node_get_hi(node));
  }
  case CLUX_NODE_EXPR_TERNARY: {
    /* M2-7b 批 14：三元 cond ? a : b 与 C 同形（含 .? 形态指针链改写
       产物的条件表达式），三槽递归。 */
    node_t *cond = ternary_node_get_condition(node);
    node_t *then = ternary_node_get_then(node);
    node_t *els = ternary_node_get_else(node);
    if (!cond || !then || !els) {
      return cbe_fail_unsupported(ctx, node, cbe_kind_desc(node));
    }
    return tr_expr(ctx, cond) && tr_expr(ctx, then) && tr_expr(ctx, els);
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
  case CLUX_NODE_EXPR_PTR_MEMBER: {
    /* M2-7b 批 31：指针接收者成员访问——sema mount 在指针接收者判定点
       从 binary "." 节点替换产出。left 递归校验，成员名右叶不递归
       （与 binary "." 的右叶同判据）。 */
    node_t *left = binary_node_get_left(node);
    node_t *right = binary_node_get_right(node);
    if (!left || !right) {
      return cbe_fail_unsupported(ctx, node, cbe_kind_desc(node));
    }
    return tr_expr(ctx, left);
  }
  case CLUX_NODE_EXPR_BUILTIN: {
    /* M2-7b 批 16：内建第一片——#is_none/#sizeof/#alignof。
       #is_none 判别通道 TYPE 槽由 mount 回填（$ptr/$opt 合成叶，
       双层跳过原则：与 printer 同判据），缺槽显式拒绝（非 optional
       实参/未回填均不进 C 通道）；实参逐个递归。
       #sizeof/#alignof 实参是类型表达式，走 tr_type（binary-as 右子
       同判据）；其余内建显式拒绝（进后续批次）。
       M2-7b 批 18：#some(T,v)/#none(T) optional 构造对——arg0 天生是
       类型表达式节点（无需 mount 回填），走 tr_type；some 的 arg1 值
       走 tr_expr。实参数不符显式拒绝，与 printer 同判据。
       M2-7b 批 19：#len(v) 判别通道 TYPE 槽由 mount 回填（$slice/
       $str 合成叶或 class __len__ 方法全局 id），缺槽显式拒绝（array/
       无钩子/未回填均不进 C 通道）；arg0 值递归走 tr_expr，TYPE 槽是
       判别叶/方法 id 而非类型表达式，不走 tr_type。 */
    node_t *name = builtin_node_get_name(node);
    if (!name) {
      return cbe_fail_unsupported(ctx, node, cbe_kind_desc(node));
    }
    if (loc_text_is(name, "is_none")) {
      if (!builtin_node_get_type(node)) {
        return cbe_fail_unsupported(
            ctx, node, "is_none without a discriminator channel");
      }
      size_t argc = builtin_node_get_arg_count(node);
      for (size_t i = 0; i < argc; i++) {
        if (!tr_expr(ctx, builtin_node_get_arg(node, i))) {
          return false;
        }
      }
      return true;
    }
    if (loc_text_is(name, "take")) {
      /* M2-7b 批 20：#take 断言取载荷——源码形态与 `.!` 后缀糖（mount
         改写而来）同通道，TYPE 槽判别叶非类型表达式不走 tr_type，缺槽
         显式拒绝与 printer 同判据（双层跳过原则）。 */
      if (builtin_node_get_arg_count(node) != 1) {
        return cbe_fail_unsupported(ctx, node, "take expects one argument");
      }
      if (!builtin_node_get_type(node)) {
        return cbe_fail_unsupported(
            ctx, node, "take without a discriminator channel");
      }
      return tr_expr(ctx, builtin_node_get_arg(node, 0));
    }
    if (loc_text_is(name, "len")) {
      if (builtin_node_get_arg_count(node) != 1) {
        return cbe_fail_unsupported(ctx, node, "len expects one argument");
      }
      if (!builtin_node_get_type(node)) {
        return cbe_fail_unsupported(
            ctx, node, "len without a discriminator channel");
      }
      return tr_expr(ctx, builtin_node_get_arg(node, 0));
    }
    if (loc_text_is(name, "some")) {
      if (builtin_node_get_arg_count(node) != 2) {
        return cbe_fail_unsupported(
            ctx, node, "some expects a type and a value");
      }
      return tr_type(ctx, builtin_node_get_arg(node, 0)) &&
             tr_expr(ctx, builtin_node_get_arg(node, 1));
    }
    if (loc_text_is(name, "none")) {
      if (builtin_node_get_arg_count(node) != 1) {
        return cbe_fail_unsupported(ctx, node, "none expects one type");
      }
      return tr_type(ctx, builtin_node_get_arg(node, 0));
    }
    if (loc_text_is(name, "sizeof") || loc_text_is(name, "alignof")) {
      if (builtin_node_get_arg_count(node) != 1) {
        return cbe_fail_unsupported(
            ctx, node, "sizeof/alignof expects one type");
      }
      return tr_type(ctx, builtin_node_get_arg(node, 0));
    }
    return cbe_fail_unsupported(ctx, node, cbe_kind_desc(node));
  }
  default:
    return cbe_fail_unsupported(ctx, node, cbe_kind_desc(node));
  }
}

/* typecheck 层——magic 派发（T2.4 拆分）：引擎槽位失败时按
   3.15.2 静态同构派发 class 钩子——二元/一元/赋值/解引用/下标/切片
   回退链、field/member/len 取值通道。 */
#include "sema/typecheck_internal.h"

/* 前缀一元：操作数 error 自传播；类型族/不可知操作数降级；其余交给
   引擎 prefix 槽位（shadow 演算，不支持报 error 值）；引擎失败且
   操作数为带钩子的 struct 时魔法回退（§3.15.2，链断保留原错误）。 */
clux_value_t *
check_prefix_value(clux_sema_t *sema, node_t *operand, clux_prefix_op_t op) {
  clux_value_t *value = check_expr(sema, operand);
  if (check_is_real_error(value) || !value) {
    return value;
  }
  /* #546 批 1：一元操作数类型锚点登记（.! 先例同模式）——mount magic
     固化据此判别宿主（unwrap 后 CLASS 且 __neg__/__bnot__/__not__ 在
     册，一元 "+" 无映射不固化）。 */
  sema_record_node_type(sema, operand, check_value_bind_type(value));
  if (check_is_opaque_value(value)) {
    return NULL;
  }
  clux_value_t *result =
      clux_context_prefix(sema->ctx, op, value, node_get_location(operand));
  if (!result || check_is_real_error(result)) {
    clux_value_t *magic = check_magic_prefix_once(sema, value, op, operand);
    if (magic) {
      result = magic;
    }
  }
  return result;
}

/* 槽位二元：类型族操作数（type/模板/占位）不可演算降级；其余交给引擎
   binary 槽位（shadow 演算，槽位缺失报 "does not support operator"）；
   引擎失败且前导操作数为带钩子的 struct 时魔法回退（§3.15.2，链断
   保留原错误）。 */
clux_value_t *check_binary_value(clux_sema_t *sema,
                                 clux_value_t *left,
                                 clux_value_t *right,
                                 clux_binary_op_t op,
                                 node_t *node) {
  if (!left || !right) {
    return NULL;
  }
  if (check_is_opaque_value(left) || check_is_opaque_value(right)) {
    return NULL;
  }
  clux_value_t *result =
      clux_context_binary(sema->ctx, op, left, right, node_get_location(node));
  if (!result || check_is_real_error(result)) {
    clux_value_t *magic = check_magic_binary_once(sema, left, right, op, node);
    if (magic) {
      result = magic;
    }
  }
  return result;
}

/* 逻辑 &&/||（无引擎槽位）：两支须 bool——可演算类型非 bool 报
   "does not support operator"（与引擎槽位缺失消息同构）；任一支不可
   知降级。 */
clux_value_t *check_logic_value(clux_sema_t *sema,
                                clux_value_t *left,
                                clux_value_t *right,
                                const char *op,
                                node_t *node) {
  if (!left || !right) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  clux_type_t *ltype = clux_value_get_type(left);
  clux_type_t *rtype = clux_value_get_type(right);
  int lknown = !check_is_opaque_value(left);
  int rknown = !check_is_opaque_value(right);
  clux_type_kind_t lk = lknown ? clux_type_get_kind(ltype) : CLUX_TYPE_ERROR;
  clux_type_kind_t rk = rknown ? clux_type_get_kind(rtype) : CLUX_TYPE_ERROR;
  if (lknown && lk != CLUX_TYPE_BOOL) {
    const char *name = clux_type_get_name(ltype);
    clux_context_diag(ctx,
                      CLUX_DIAG_ERROR,
                      node_get_location(node),
                      "type '%s' does not support operator '%s'",
                      name ? name : "<unknown>",
                      op);
    return NULL;
  }
  if (rknown && rk != CLUX_TYPE_BOOL) {
    const char *name = clux_type_get_name(rtype);
    clux_context_diag(ctx,
                      CLUX_DIAG_ERROR,
                      node_get_location(node),
                      "type '%s' does not support operator '%s'",
                      name ? name : "<unknown>",
                      op);
    return NULL;
  }
  if (!lknown || !rknown) {
    return NULL;
  }
  return clux_context_create_shadow_value(
      ctx, clux_context_builtin_type(ctx, CLUX_TYPE_BOOL));
}

/* ---- P8：__deref__/__const_deref__ 魔法方法链影子层（白皮书 §3.15.5，
   与 exec/magic.c 静态同构） ----
   check 不执行用户代码——钩子调用替换为 struct_attr 取方法签名，用
   return type 的 shadow 值推进视图；self 形参 C++ const 原则经
   check_safe_cast_gap 静态判定（类型系统天然编码单向门）。const 矩阵与
   深度护栏与运行期一致：非 const 接收者优先 __deref__、缺省降级
   __const_deref__（加 const 安全）；const 接收者仅认 __const_deref__，
   仅有 __deref__ 报真 error（丢 const 撕毁写保护）；深度默认 8
   （CLUX_MAGIC_DEREF_DEPTH 覆盖，0 禁用整条展开）。 */

#define CHECK_MAGIC_DEREF "__deref__"
#define CHECK_MAGIC_CONST_DEREF "__const_deref__"
#define CHECK_MAGIC_INDEX "__index__"
#define CHECK_MAGIC_CONST_INDEX "__const_index__"
#define CHECK_MAGIC_SLICE "__slice__"
#define CHECK_MAGIC_CONST_SLICE "__const_slice__"
#define CHECK_MAGIC_LEN "__len__"
#define CHECK_MAGIC_ASSIGN "__assign__"

/* 魔法派发宿主判定（#420 三表删除收口）：魔法方法宿主只有 class——
   struct 是纯数据记录（delta-spec 5.16），无方法/钩子表。 */
int check_magic_is_host(clux_type_t *type) {
  return clux_type_get_kind(type) == CLUX_TYPE_CLASS;
}

/* 宿主方法名单判定（#420 后 CLASS-only）。 */
int check_magic_is_method(clux_type_t *type, const char *name) {
  return clux_type_get_kind(type) == CLUX_TYPE_CLASS &&
         clux_class_is_method(type, name);
}

int check_magic_accept_field(clux_type_t *type, const char *name) {
  if (clux_type_get_kind(type) == CLUX_TYPE_CLASS) {
    return clux_class_find_field(type, name) != NULL;
  }
  return clux_struct_find_field(type, name) != NULL;
}

int check_magic_accept_method(clux_type_t *type, const char *name) {
  return check_magic_is_method(type, name);
}

clux_type_t *check_magic_unwrap(clux_value_t *value) {
  clux_type_t *type = clux_value_get_type(value);
  clux_type_t *unwrapped = clux_type_unwrap(type);
  return unwrapped ? unwrapped : type;
}

/* const 矩阵选钩子（与 exec/magic.c 同款，prefer/fallback 名对入参）：
   返回选中钩子名；链断返回 NULL；const 接收者仅有 prefer 时产真 error
   （丢 const 拒绝）。 */
clux_value_t *check_magic_select_hook(clux_context_t *ctx,
                                      clux_value_t *current,
                                      clux_type_t *unwrapped,
                                      const char *prefer,
                                      const char *fallback,
                                      const location_t *loc,
                                      const char **hook) {
  bool is_const = clux_type_is_const(clux_value_get_type(current));
  bool has_prefer = check_magic_is_method(unwrapped, prefer);
  bool has_fallback = check_magic_is_method(unwrapped, fallback);
  if (is_const) {
    if (has_fallback) {
      *hook = fallback;
      return NULL;
    }
    if (has_prefer) {
      const char *type_name = clux_type_get_name(unwrapped);
      return clux_context_create_error_message(
          ctx,
          loc,
          "cannot drop 'const' to call '%s' on type '%s'",
          prefer,
          type_name ? type_name : "<unknown>");
    }
    return NULL; /* 双钩子皆缺：链断 */
  }
  if (has_prefer) {
    *hook = prefer;
    return NULL;
  }
  if (has_fallback) {
    *hook = fallback; /* 降级：加 const 安全 */
    return NULL;
  }
  return NULL; /* 链断 */
}

/* 钩子调用一步的静态同构：receiver 形态（值接收者 *T 影子，指针原样）
   → self 形参 const 协变判定 → extra 逐个对相应形参走同一交验
   （exec 侧 safe_cast 吸收天然交验，此处显式补齐）→ return type 的
   shadow 值即下一视图。NULL = 链断；真 error = 链上硬错误。 */
clux_value_t *check_magic_invoke_hook(clux_sema_t *sema,
                                      clux_value_t *current,
                                      const char *hook,
                                      clux_value_t **extra,
                                      size_t extra_count,
                                      const location_t *loc) {
  clux_context_t *ctx = sema->ctx;
  clux_type_t *unwrapped = check_magic_unwrap(current);
  clux_value_t *method = clux_context_class_attr(ctx, unwrapped, hook, loc);
  if (!method || check_is_real_error(method)) {
    return method;
  }
  clux_value_t *first = current;
  if (clux_type_get_kind(clux_value_get_type(current)) != CLUX_TYPE_PTR) {
    first = clux_context_create_shadow_value(
        ctx, clux_context_get_ptr_type(ctx, clux_value_get_type(current)));
  }
  clux_type_t *self_param = clux_func_get_param(clux_value_get_type(method), 0);
  if (self_param) {
    clux_value_t *gap = check_safe_cast_gap(sema, first, self_param);
    if (gap) {
      return gap;
    }
  }
  for (size_t idx = 0; idx < extra_count; idx++) {
    clux_type_t *param =
        clux_func_get_param(clux_value_get_type(method), idx + 1);
    if (!param) {
      const char *type_name = clux_type_get_name(unwrapped);
      return clux_context_create_error_message(
          ctx,
          loc,
          "magic method '%s' on type '%s' takes too few arguments",
          hook,
          type_name ? type_name : "<unknown>");
    }
    clux_value_t *gap = check_safe_cast_gap(sema, extra[idx], param);
    if (gap) {
      return gap;
    }
  }
  clux_type_t *rtype = clux_func_get_return_type(clux_value_get_type(method));
  if (!rtype || !clux_type_is_seal(rtype)) {
    return NULL; /* 钩子签名未定局：链断 */
  }
  return clux_context_create_shadow_value(ctx, rtype);
}

/* ---- 运算符魔法静态同构（白皮书 §3.15.2）：op → 钩子名映射 ---- */

const char *check_magic_binary_hook(clux_binary_op_t op) {
  switch (op) {
  case CLUX_OP_ADD:
    return "__add__";
  case CLUX_OP_SUB:
    return "__sub__";
  case CLUX_OP_MUL:
    return "__mul__";
  case CLUX_OP_DIV:
    return "__div__";
  case CLUX_OP_MOD:
    return "__mod__";
  case CLUX_OP_AND:
    return "__and__";
  case CLUX_OP_OR:
    return "__or__";
  case CLUX_OP_XOR:
    return "__xor__";
  case CLUX_OP_SHL:
    return "__shl__";
  case CLUX_OP_SHR:
    return "__shr__";
  case CLUX_OP_EQ:
  case CLUX_OP_NE:
    return "__eq__";
  case CLUX_OP_LT:
    return "__lt__";
  case CLUX_OP_LE:
    return "__le__";
  case CLUX_OP_GT:
    return "__gt__";
  case CLUX_OP_GE:
    return "__ge__";
  default:
    return NULL;
  }
}

int check_magic_is_compare_op(clux_binary_op_t op) {
  return op == CLUX_OP_EQ || op == CLUX_OP_NE || op == CLUX_OP_LT ||
         op == CLUX_OP_LE || op == CLUX_OP_GT || op == CLUX_OP_GE;
}

const char *check_magic_prefix_hook(clux_prefix_op_t op) {
  switch (op) {
  case CLUX_OP_NEGATIVE:
    return "__neg__";
  case CLUX_OP_NOT:
    return "__bnot__";
  case CLUX_OP_LNOT:
    return "__not__";
  default:
    return NULL; /* 一元 '+' 无对应钩子，不派发 */
  }
}

/* 比较族/逻辑非钩子的 bool 返回强制（与 exec/magic.c 的
   magic_require_bool 同文案）。 */
clux_value_t *check_magic_require_bool(clux_context_t *ctx,
                                       clux_type_t *rtype,
                                       const char *hook,
                                       clux_type_t *unwrapped,
                                       const location_t *loc) {
  if (clux_type_get_kind(rtype) == CLUX_TYPE_BOOL) {
    return NULL;
  }
  const char *type_name = clux_type_get_name(unwrapped);
  return clux_context_create_error_message(
      ctx,
      loc,
      "magic method '%s' on type '%s' must return 'bool'",
      hook,
      type_name ? type_name : "<unknown>");
}

/* 二元运算符回退静态同构（§3.15.2）：前导操作数为 struct 且带单钩子时
   派发——rhs 按指针传（值形态造 *R 影子，与 exec clux_context_ref
   同构），*R → *const R 经 check_safe_cast_gap 判定；rtype shadow 即
   结果类型。比较族（含 ==/!=，NE 影子类型即 bool 无需取反）强制
   bool 返回。NULL = 链断（调用方保留原运算错误），真 error 优先
   传播。 */
clux_value_t *check_magic_binary_once(clux_sema_t *sema,
                                      clux_value_t *left,
                                      clux_value_t *right,
                                      clux_binary_op_t op,
                                      node_t *node) {
  if (!left || !right || check_is_real_error(left) ||
      check_is_real_error(right)) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  const location_t *loc = node_get_location(node);
  clux_type_t *unwrapped = check_magic_unwrap(left);
  if (!check_magic_is_host(unwrapped)) {
    return NULL; /* 内建运算语义永远优先，其余形态不归此处 */
  }
  const char *hook = check_magic_binary_hook(op);
  if (!hook || !check_magic_is_method(unwrapped, hook)) {
    return NULL; /* 链断：调用方保留原运算错误 */
  }
  clux_value_t *rhs = right;
  if (clux_type_get_kind(clux_value_get_type(right)) != CLUX_TYPE_PTR) {
    rhs = clux_context_create_shadow_value(
        ctx, clux_context_get_ptr_type(ctx, clux_value_get_type(right)));
  }
  clux_value_t *result =
      check_magic_invoke_hook(sema, left, hook, &rhs, 1, loc);
  if (!result || check_is_real_error(result)) {
    return result;
  }
  if (check_magic_is_compare_op(op)) {
    clux_value_t *denied = check_magic_require_bool(
        ctx, clux_value_get_type(result), hook, unwrapped, loc);
    if (denied) {
      return denied;
    }
  }
  return result;
}

/* 前缀一元回退静态同构：-a → __neg__、~a → __bnot__、!a → __not__
   （强制 bool 返回）；一元 + 不派发。返回契约与二元回退一致。 */
clux_value_t *check_magic_prefix_once(clux_sema_t *sema,
                                      clux_value_t *operand,
                                      clux_prefix_op_t op,
                                      node_t *node) {
  if (!operand || check_is_real_error(operand)) {
    return NULL;
  }
  const char *hook = check_magic_prefix_hook(op);
  if (!hook) {
    return NULL; /* 一元 '+' 无钩子 */
  }
  clux_context_t *ctx = sema->ctx;
  const location_t *loc = node_get_location(node);
  clux_type_t *unwrapped = check_magic_unwrap(operand);
  if (!check_magic_is_host(unwrapped)) {
    return NULL;
  }
  if (!check_magic_is_method(unwrapped, hook)) {
    return NULL; /* 链断：调用方保留原运算错误 */
  }
  clux_value_t *result =
      check_magic_invoke_hook(sema, operand, hook, NULL, 0, loc);
  if (!result || check_is_real_error(result)) {
    return result;
  }
  if (op == CLUX_OP_LNOT) {
    clux_value_t *denied = check_magic_require_bool(
        ctx, clux_value_get_type(result), hook, unwrapped, loc);
    if (denied) {
      return denied;
    }
  }
  return result;
}

/* 纯 '=' 赋值回退静态同构（白皮书 §3.15.2）：target 为带 __assign__ 的
   struct 且非 const 时影子验签——self *T gap + rhs *R gap（值形态造
   指针影子，*R → *const R 由交验吸收），返回类型必须 VOID。
   void 永不 seal（engine 唯一例外），故不能复用 check_magic_invoke_hook
   的 seal 门禁，独立验签。返回 NULL 表示链断（调用方走原 safe_cast
   判定通道），真 error 为硬错误，其余非 NULL 即成功哨兵 value（赋值
   表达式产右值 shadow，值语义与原通道一致）。初始化位置不经过此处。 */
clux_value_t *check_magic_assign_once(clux_sema_t *sema,
                                      clux_value_t *target,
                                      clux_value_t *value,
                                      node_t *node) {
  if (!target || !value || check_is_real_error(target) ||
      check_is_real_error(value) || check_is_opaque_value(target) ||
      check_is_opaque_value(value)) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  const location_t *loc = node_get_location(node);
  if (clux_type_is_const(clux_value_get_type(target))) {
    return NULL; /* const 目标走原通道报错不在钩子层撕毁写保护 */
  }
  clux_type_t *unwrapped = check_magic_unwrap(target);
  if (!check_magic_is_host(unwrapped)) {
    return NULL; /* 只有 struct/class 归魔法派发 */
  }
  if (!check_magic_is_method(unwrapped, CHECK_MAGIC_ASSIGN)) {
    return NULL; /* 链断：调用方走原 safe_cast 判定 */
  }
  clux_value_t *method =
      clux_context_class_attr(ctx, unwrapped, CHECK_MAGIC_ASSIGN, loc);
  if (!method || check_is_real_error(method)) {
    return method;
  }
  /* self：值形态造 *T 影子（指针原样），对 param0 走同一交验。 */
  clux_value_t *first = target;
  if (clux_type_get_kind(clux_value_get_type(target)) != CLUX_TYPE_PTR) {
    first = clux_context_create_shadow_value(
        ctx, clux_context_get_ptr_type(ctx, clux_value_get_type(target)));
  }
  clux_type_t *self_param = clux_func_get_param(clux_value_get_type(method), 0);
  if (self_param) {
    clux_value_t *gap = check_safe_cast_gap(sema, first, self_param);
    if (gap) {
      return gap;
    }
  }
  /* rhs：值形态造 *R 影子（指针原样），对 param1 交验。 */
  clux_value_t *rhs = value;
  if (clux_type_get_kind(clux_value_get_type(value)) != CLUX_TYPE_PTR) {
    rhs = clux_context_create_shadow_value(
        ctx, clux_context_get_ptr_type(ctx, clux_value_get_type(value)));
  }
  clux_type_t *rhs_param = clux_func_get_param(clux_value_get_type(method), 1);
  if (!rhs_param) {
    const char *type_name = clux_type_get_name(unwrapped);
    return clux_context_create_error_message(
        ctx,
        loc,
        "magic method '__assign__' on type '%s' takes too few arguments",
        type_name ? type_name : "<unknown>");
  }
  clux_value_t *rhs_gap = check_safe_cast_gap(sema, rhs, rhs_param);
  if (rhs_gap) {
    return rhs_gap;
  }
  clux_type_t *rtype = clux_func_get_return_type(clux_value_get_type(method));
  if (!rtype) {
    return NULL; /* 签名未定局：链断 */
  }
  if (clux_type_get_kind(rtype) != CLUX_TYPE_VOID) {
    const char *type_name = clux_type_get_name(unwrapped);
    return clux_context_create_error_message(
        ctx,
        loc,
        "magic method '__assign__' on type '%s' must return 'void'",
        type_name ? type_name : "<unknown>");
  }
  return value; /* 成功：表达式值语义与原通道一致 */
}

/* 链驱动（成员查找型静态同构）：指针经引擎 deref 影子一步（不消耗钩子
   深度）；struct 视图 accept 命中即返回该视图；未命中按矩阵选钩子。
   NULL = 链断（调用方保留原错误/降级）；真 error = 链上硬错误。 */
clux_value_t *check_magic_walk(clux_sema_t *sema,
                               clux_value_t *receiver,
                               check_magic_accept_fn accept,
                               const char *name,
                               const location_t *loc) {
  clux_context_t *ctx = sema->ctx;
  size_t limit = clux_context_get_magic_deref_depth(ctx);
  if (limit == 0) {
    return NULL; /* 禁用整条展开：链断 */
  }
  size_t depth = 0;
  clux_value_t *current = receiver;
  for (;;) {
    clux_type_t *unwrapped = check_magic_unwrap(current);
    clux_type_kind_t kind = clux_type_get_kind(unwrapped);
    if (kind == CLUX_TYPE_PTR) {
      current = clux_context_deref(ctx, current, loc);
      if (!current || check_is_real_error(current)) {
        return current;
      }
      continue;
    }
    if (kind != CLUX_TYPE_STRUCT && kind != CLUX_TYPE_CLASS) {
      return NULL; /* 不可解析形态：链断 */
    }
    if (accept(unwrapped, name)) {
      return current;
    }
    if (depth >= limit) {
      return clux_context_create_error_message(
          ctx,
          loc,
          "deref chain of '%s' exceeds depth limit %zu",
          CHECK_MAGIC_DEREF,
          limit);
    }
    depth++;
    const char *hook = NULL;
    clux_value_t *denied = check_magic_select_hook(ctx,
                                                   current,
                                                   unwrapped,
                                                   CHECK_MAGIC_DEREF,
                                                   CHECK_MAGIC_CONST_DEREF,
                                                   loc,
                                                   &hook);
    if (denied) {
      return denied;
    }
    if (!hook) {
      return NULL; /* 链断 */
    }
    current = check_magic_invoke_hook(sema, current, hook, NULL, 0, loc);
    if (!current || check_is_real_error(current)) {
      return current;
    }
  }
}

/* ".*" 一步钩子（静态同构）：指针走引擎 deref 影子原通道，struct 走
   一步钩子；钩子返回指针时补 deref 影子产 base 视图。 */
clux_value_t *check_magic_deref_once(clux_sema_t *sema,
                                     clux_value_t *operand,
                                     const location_t *loc) {
  if (!operand || check_is_real_error(operand)) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  clux_type_t *unwrapped = check_magic_unwrap(operand);
  if (!check_magic_is_host(unwrapped)) {
    return NULL; /* 指针走引擎 deref 原通道，其余形态不归此处 */
  }
  if (clux_context_get_magic_deref_depth(ctx) == 0) {
    return NULL; /* 禁用整条展开 */
  }
  const char *hook = NULL;
  clux_value_t *denied = check_magic_select_hook(ctx,
                                                 operand,
                                                 unwrapped,
                                                 CHECK_MAGIC_DEREF,
                                                 CHECK_MAGIC_CONST_DEREF,
                                                 loc,
                                                 &hook);
  if (denied) {
    return denied;
  }
  if (!hook) {
    return NULL;
  }
  clux_value_t *next =
      check_magic_invoke_hook(sema, operand, hook, NULL, 0, loc);
  if (!next || check_is_real_error(next)) {
    return next;
  }
  if (clux_type_kind_unwrap(clux_value_get_type(next)) == CLUX_TYPE_PTR) {
    return clux_context_deref(ctx, next, loc);
  }
  return next;
}

/* "a[i]" 一次性派发（静态同构 exec_magic_index_view）：base 非 struct
   链断（内建下标形态不归此处）；按 const 矩阵选 __index__ /
   __const_index__；index 实参对第二形参静态交验；钩子返回指针 R 时补
   deref 影子产元素视图，R 为带 __deref__ 的 struct 走一步钩子复用。
   NULL = 链断（调用方保留原下标错误）；真 error = 硬错误优先传播。 */
clux_value_t *check_magic_index_once(clux_sema_t *sema,
                                     clux_value_t *receiver,
                                     clux_value_t *index,
                                     const location_t *loc) {
  if (!receiver || check_is_real_error(receiver) || !index ||
      check_is_real_error(index)) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  clux_type_t *unwrapped = check_magic_unwrap(receiver);
  if (!check_magic_is_host(unwrapped)) {
    return NULL; /* 内建下标形态不归此处 */
  }
  if (clux_context_get_magic_deref_depth(ctx) == 0) {
    return NULL; /* 禁用整条展开 */
  }
  const char *hook = NULL;
  clux_value_t *denied = check_magic_select_hook(ctx,
                                                 receiver,
                                                 unwrapped,
                                                 CHECK_MAGIC_INDEX,
                                                 CHECK_MAGIC_CONST_INDEX,
                                                 loc,
                                                 &hook);
  if (denied) {
    return denied;
  }
  if (!hook) {
    return NULL; /* 链断 */
  }
  clux_value_t *index_extra[1] = {index};
  clux_value_t *next =
      check_magic_invoke_hook(sema, receiver, hook, index_extra, 1, loc);
  if (!next || check_is_real_error(next)) {
    return next;
  }
  clux_type_t *next_unwrapped = check_magic_unwrap(next);
  if (clux_type_get_kind(next_unwrapped) == CLUX_TYPE_PTR) {
    return clux_context_deref(ctx, next, loc);
  }
  if (check_magic_is_host(next_unwrapped)) {
    return check_magic_deref_once(sema, next, loc);
  }
  return NULL; /* R 不可解引用形态：链断 */
}

/* "a[lo:hi]" 一次性派发（静态同构 exec_magic_slice_view）：base 非
   struct 链断（内建切片形态不归此处）；按 const 矩阵选 __slice__ /
   __const_slice__；缺省边界影子补全——lo 缺省补 usize shadow，hi 缺省
   走 __len__ 影子求值（单钩子，缺失按白皮书报错）；lo/hi 逐个对第二/
   三形参静态交验。返回值为钩子 return type 的 shadow（通常 []T），
   不额外解引用。NULL = 链断（调用方保留原切片错误）；真 error =
   硬错误优先传播。 */
clux_value_t *check_magic_slice_once(clux_sema_t *sema,
                                     clux_value_t *receiver,
                                     clux_value_t *lo,
                                     clux_value_t *hi,
                                     const location_t *loc) {
  if (!receiver || check_is_real_error(receiver)) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  clux_type_t *unwrapped = check_magic_unwrap(receiver);
  if (!check_magic_is_host(unwrapped)) {
    return NULL; /* 内建切片形态不归此处 */
  }
  if (clux_context_get_magic_deref_depth(ctx) == 0) {
    return NULL; /* 禁用整条展开 */
  }
  const char *hook = NULL;
  clux_value_t *denied = check_magic_select_hook(ctx,
                                                 receiver,
                                                 unwrapped,
                                                 CHECK_MAGIC_SLICE,
                                                 CHECK_MAGIC_CONST_SLICE,
                                                 loc,
                                                 &hook);
  if (denied) {
    return denied;
  }
  if (!hook) {
    return NULL; /* 链断 */
  }
  clux_value_t *low = lo;
  if (!low) {
    /* 省略下界 ⇒ 0usize：影子补 usize shadow（不执行用户代码）。 */
    low = clux_context_create_shadow_value(
        ctx, clux_context_builtin_type(ctx, CLUX_TYPE_USIZE));
  }
  clux_value_t *high = hi;
  if (!high) {
    /* 省略上界 ⇒ #len(a)：__len__ 缺失按白皮书报错；影子求值走钩子
       签名（struct_attr 取 return type shadow），self 加 const 安全
       吸收与 exec 一致。 */
    if (!check_magic_is_method(unwrapped, CHECK_MAGIC_LEN)) {
      const char *type_name = clux_type_get_name(unwrapped);
      return clux_context_create_error_message(
          ctx,
          loc,
          "omitted upper bound requires '__len__' on type '%s'",
          type_name ? type_name : "<unknown>");
    }
    high =
        check_magic_invoke_hook(sema, receiver, CHECK_MAGIC_LEN, NULL, 0, loc);
    if (!high || check_is_real_error(high)) {
      return high;
    }
  }
  clux_value_t *extra[2] = {low, high};
  return check_magic_invoke_hook(sema, receiver, hook, extra, 2, loc);
}

/* "." 成员访问：LEFT 值经引擎 field 槽位（shadow 产出成员类型 shadow）；
   RIGHT 恒为成员名叶子。未定型 LEFT 降级。miss 时按 §3.15.5 走
   __deref__ 魔法方法链影子回退（直接成员优先，链断保留原结果）。 */
clux_value_t *
check_field_value(clux_sema_t *sema, clux_value_t *left, node_t *right) {
  if (!left || !check_is_name_form(right)) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  char *member = check_name_of(allocator, right);
  if (!member) {
    return NULL;
  }
  /* #412 可见性门：class 私有字段类外访问报 private（含影子读），错
     误值直返堵 __deref__ 魔法链二次诊断。 */
  clux_type_t *left_type = clux_type_unwrap(clux_value_get_type(left));
  clux_value_t *gate = check_class_visibility_gate(
      sema,
      left_type ? left_type : clux_value_get_type(left),
      member,
      node_get_location(right));
  if (gate) {
    allocator_free(allocator, (void **)&member);
    return gate;
  }
  clux_value_t *result =
      clux_context_field(ctx, left, member, node_get_location(right));
  if ((!result || check_is_real_error(result)) && !check_is_real_error(left)) {
    clux_value_t *target = check_magic_walk(
        sema, left, check_magic_accept_field, member, node_get_location(right));
    if (target && !check_is_real_error(target)) {
      result =
          clux_context_field(ctx, target, member, node_get_location(right));
    } else if (target) {
      result = target; /* 链上硬错误优先传播 */
    }
  }
  allocator_free(allocator, (void **)&member);
  return result;
}

/* "::" 命名空间访问：LEFT 须 type value（raw 解引用取被描述类型），
   经 clux_context_get_member 读 attribute/variant/subtype。 */
clux_value_t *
check_member_value(clux_sema_t *sema, clux_value_t *left, node_t *right) {
  if (!left ||
      clux_type_get_kind(clux_value_get_type(left)) != CLUX_TYPE_TYPE) {
    return NULL;
  }
  if (!check_is_name_form(right)) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  char *member = check_name_of(allocator, right);
  if (!member) {
    return NULL;
  }
  clux_type_t *described = *(clux_type_t **)clux_value_get_raw(left, 0);
  /* #412 可见性门：跨模块/本模块 "::" 访问同一通道判定——pub 元数据装
     在 engine 类型上，导入方拿到的是同一类型对象。 */
  clux_value_t *gate = check_class_visibility_gate(
      sema, described, member, node_get_location(right));
  if (gate) {
    allocator_free(allocator, (void **)&member);
    return gate;
  }
  clux_value_t *result =
      described ? clux_context_get_member(
                      ctx, described, member, node_get_location(right))
                : NULL;
  allocator_free(allocator, (void **)&member);
  return result;
}

/* #len(a) 影子检查（白皮书 §3.15.2，与 exec_expr_builtin 的 "len" 分支
   同构）：slice/array/str 内建语义优先，产 usize 影子；struct 走
   __len__ 钩子签名交验——个数锚定 1、self 经
   check_safe_cast_gap（const 接收者产 *const T 对 *T self 被协变方向
   拒绝）、强制 usize 返回（签名 (self: *const T) -> usize）。实参
   不可演算返回 NULL 降级不硬报；非 len 可用形态报与运行期逐字一致的
   内建错误。 */
clux_value_t *
check_len_value(clux_sema_t *sema, node_t *node, clux_value_t *arg) {
  if (!arg || check_is_opaque_value(arg)) {
    return NULL; /* 实参不可演算：降级不硬报 */
  }
  clux_context_t *ctx = sema->ctx;
  clux_type_t *atype = clux_type_unwrap(clux_value_get_type(arg));
  if (!atype) {
    atype = clux_value_get_type(arg);
  }
  clux_type_kind_t kind = clux_type_get_kind(atype);
  if (kind == CLUX_TYPE_SLICE || kind == CLUX_TYPE_ARRAY ||
      kind == CLUX_TYPE_STR) {
    return clux_context_create_shadow_value(
        ctx, clux_context_builtin_type(ctx, CLUX_TYPE_USIZE));
  }
  /* *T 指针形态不自动解引用派发（魔法方法严格适用 struct 本体）：
     落入下方与运行期逐字一致的内建错误。 */
  if (check_magic_is_host(atype) && check_magic_is_method(atype, "__len__")) {
    clux_value_t *method =
        clux_context_class_attr(ctx, atype, "__len__", node_get_location(node));
    if (check_is_real_error(method)) {
      return method;
    }
    /* arg 前置为 self：值形态产 *T shadow，指针原样。 */
    clux_value_t *first = arg;
    if (clux_type_get_kind(clux_value_get_type(arg)) != CLUX_TYPE_PTR) {
      first = clux_context_create_shadow_value(
          ctx, clux_context_get_ptr_type(ctx, clux_value_get_type(arg)));
    }
    clux_type_t *ftype = clux_value_get_type(method);
    size_t pcount = clux_func_param_count(ftype);
    if (pcount != 1) {
      clux_context_diag(ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(node),
                        "function expects %zu argument%s, got %zu",
                        pcount,
                        pcount == 1 ? "" : "s",
                        (size_t)1);
      return NULL;
    }
    /* self 形参安全转换兼容判定（与 check_magic_call_value 同款）。 */
    clux_type_t *self_param = clux_func_get_param(ftype, 0);
    if (self_param) {
      clux_value_t *gap = check_safe_cast_gap(sema, first, self_param);
      if (gap) {
        return gap;
      }
    }
    clux_type_t *rtype = clux_func_get_return_type(ftype);
    if (!rtype || !clux_type_is_seal(rtype)) {
      return NULL; /* void/未定局返回类型：调用结果不可用 */
    }
    /* 白皮书签名 (self: *const T) -> usize：非 usize 返回是签名
       违规（与 exec "len" 分支同文案）。 */
    if (clux_type_get_kind(rtype) != CLUX_TYPE_USIZE) {
      const char *struct_name = clux_type_get_name(atype);
      clux_context_diag(ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(node),
                        "magic method '__len__' on type '%s' must return "
                        "'usize'",
                        struct_name ? struct_name : "<unknown>");
      return NULL;
    }
    return clux_context_create_shadow_value(ctx, rtype);
  }
  /* 非 len 可用形态：与运行期错误文案逐字一致。 */
  const char *type_name = clux_type_get_name(clux_value_get_type(arg));
  return clux_context_create_error_message(
      ctx,
      node_get_location(node),
      "builtin '#len' requires a slice, array, string, or a struct with "
      "'__len__', got '%s'",
      type_name ? type_name : "<unknown>");
}

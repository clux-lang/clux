#include "engine/out.h"
#include "core/safe_alloc.h"
#include "engine/context.h"
#include "engine/qualifier.h"
#include "engine/type.h"
#include "engine/value.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

typedef struct _clux_out_meta_t {
  clux_type_t *base;
} clux_out_meta_t;

bool clux_type_is_out(clux_type_t *type) {
  return type && clux_type_get_kind(type) == CLUX_TYPE_OUT;
}

clux_type_t *clux_type_get_out_base(clux_type_t *type) {
  if (!clux_type_is_out(type)) {
    return NULL;
  }
  clux_out_meta_t *meta = clux_type_get_meta(type);
  return meta ? meta->base : NULL;
}

clux_type_t *clux_type_out_unwrap(clux_type_t *type) {
  clux_type_t *base = clux_type_get_out_base(type);
  while (base) {
    type = base;
    base = clux_type_get_out_base(type);
  }
  return type;
}

/* 判等严格：kind 不同即不同类型；同 kind 时 base 递归判等。
   OUT(T)≠T——状态标记不是透明的（与 qualifier 收紧方向无关，
   这里是独立维度：out 与 const 正交可组合）。 */
static bool out_type_equal(clux_type_t *self, clux_type_t *other) {
  if (clux_type_get_kind(self) != clux_type_get_kind(other)) {
    return false;
  }
  clux_out_meta_t *self_meta = clux_type_get_meta(self);
  clux_out_meta_t *other_meta = clux_type_get_meta(other);
  if (!self_meta || !other_meta) {
    return false;
  }
  return clux_type_equal(self_meta->base, other_meta->base);
}

/* OUT 是状态标记不是收紧：OUT(T) 不 extends T（与 qualifier 相反——
   限定可剥而状态不可剥）。同 kind 时 base 递归 extends；兼容四向
   （降级门/重写门/单向吸收）是 typecheck 的显式门，不在此表达。 */
static bool out_type_extends(clux_type_t *self, clux_type_t *base) {
  if (clux_type_get_kind(base) != CLUX_TYPE_OUT) {
    return false;
  }
  clux_out_meta_t *self_meta = clux_type_get_meta(self);
  clux_out_meta_t *base_meta = clux_type_get_meta(base);
  if (!self_meta || !base_meta) {
    return false;
  }
  return clux_type_extends(self_meta->base, base_meta->base);
}

/* ---- 静态委托：OUT 值与 base 同构（§5.17）——建 base view 走标准入口 ----
   OUT 是纯编译期状态标记，运行期值形态操作（运算/deref/field/转换）全部
   透传 base，与 qualifier 的 qualified_view 同一转发模式。类型判等与
   extends 不受影响（上方仍严格）；兼容四向是 typecheck 的显式门。 */

/* ptr_offset(data,0) 生成内存共享的借用 view；data 为 0（shadow）时
   ptr_offset 返回 0，view 仍是 shadow。 */
static clux_value_t *out_view(clux_context_t *ctx, clux_value_t *value) {
  clux_type_t *base = clux_type_out_unwrap(clux_value_get_type(value));
  ptr_handle_t data = clux_value_get_data(value);
  return clux_context_create_value(
      ctx, base, data ? ptr_offset(data, 0) : 0, NULL, NULL);
}

static clux_value_t *out_binary(clux_context_t *ctx,
                                clux_binary_op_t op,
                                clux_value_t *left,
                                clux_value_t *right) {
  return clux_context_binary(ctx, op, out_view(ctx, left), right, NULL);
}

static clux_value_t *
out_prefix(clux_context_t *ctx, clux_prefix_op_t op, clux_value_t *value) {
  return clux_context_prefix(ctx, op, out_view(ctx, value), NULL);
}

#define OUT_BINARY_FN(NAME, OP)                                                \
  static clux_value_t *NAME(                                                   \
      clux_context_t *ctx, clux_value_t *left, clux_value_t *right) {          \
    return out_binary(ctx, OP, left, right);                                   \
  }

#define OUT_PREFIX_FN(NAME, OP)                                                \
  static clux_value_t *NAME(clux_context_t *ctx, clux_value_t *value) {        \
    return out_prefix(ctx, OP, value);                                         \
  }

OUT_BINARY_FN(out_add, CLUX_OP_ADD)
OUT_BINARY_FN(out_sub, CLUX_OP_SUB)
OUT_BINARY_FN(out_mul, CLUX_OP_MUL)
OUT_BINARY_FN(out_div, CLUX_OP_DIV)
OUT_BINARY_FN(out_mod, CLUX_OP_MOD)
OUT_BINARY_FN(out_shl, CLUX_OP_SHL)
OUT_BINARY_FN(out_shr, CLUX_OP_SHR)
OUT_BINARY_FN(out_bit_and, CLUX_OP_AND)
OUT_BINARY_FN(out_bit_or, CLUX_OP_OR)
OUT_BINARY_FN(out_bit_xor, CLUX_OP_XOR)
OUT_BINARY_FN(out_eq, CLUX_OP_EQ)
OUT_BINARY_FN(out_ne, CLUX_OP_NE)
OUT_BINARY_FN(out_lt, CLUX_OP_LT)
OUT_BINARY_FN(out_le, CLUX_OP_LE)
OUT_BINARY_FN(out_gt, CLUX_OP_GT)
OUT_BINARY_FN(out_ge, CLUX_OP_GE)

OUT_PREFIX_FN(out_plus, CLUX_OP_PLUS)
OUT_PREFIX_FN(out_negative, CLUX_OP_NEGATIVE)
OUT_PREFIX_FN(out_bit_not, CLUX_OP_NOT)
OUT_PREFIX_FN(out_logic_not, CLUX_OP_LNOT)

static clux_value_t *
out_safe_cast(clux_context_t *ctx, clux_value_t *value, clux_type_t *target) {
  return clux_context_safe_cast(ctx, out_view(ctx, value), target, NULL);
}

static clux_value_t *
out_cast(clux_context_t *ctx, clux_value_t *value, clux_type_t *target) {
  return clux_context_cast(ctx, out_view(ctx, value), target, NULL);
}

static clux_value_t *out_deref(clux_context_t *ctx, clux_value_t *ptr) {
  return clux_context_deref(ctx, out_view(ctx, ptr), NULL);
}

/* field 委托（p.f）：OUT 视图上建 base view 后走标准 field 通道——
   out *T 形参的 p.x 字段访问由此透传（view 语义与 deref/index 一致）。 */
static clux_value_t *
out_field(clux_context_t *ctx, clux_value_t *value, const char *name) {
  return clux_context_field(ctx, out_view(ctx, value), name, NULL);
}

static clux_value_t *
out_index(clux_context_t *ctx, clux_value_t *aggregate, clux_value_t *index) {
  return clux_context_index(ctx, out_view(ctx, aggregate), index, NULL);
}

static clux_value_t *out_slice(clux_context_t *ctx,
                               clux_value_t *aggregate,
                               clux_value_t *lo,
                               clux_value_t *hi) {
  return clux_context_slice(ctx, out_view(ctx, aggregate), lo, hi, NULL);
}

static clux_vtable_t g_out_vtable = {
    .add = out_add,
    .sub = out_sub,
    .mul = out_mul,
    .div = out_div,
    .mod = out_mod,
    .shl = out_shl,
    .shr = out_shr,
    .bit_and = out_bit_and,
    .bit_or = out_bit_or,
    .bit_xor = out_bit_xor,
    .eq = out_eq,
    .ne = out_ne,
    .lt = out_lt,
    .le = out_le,
    .gt = out_gt,
    .ge = out_ge,
    .plus = out_plus,
    .negative = out_negative,
    .bit_not = out_bit_not,
    .logic_not = out_logic_not,
    .safe_cast = out_safe_cast,
    .cast = out_cast,
    .deref = out_deref,
    .field = out_field,
    .index = out_index,
    .slice = out_slice,
    .type_equal = out_type_equal,
    .type_extends = out_type_extends,
};

/* 桶去重判据：被包装 base 语义相等即同一 OUT 类型。 */
static bool out_child_base_matches(clux_type_t *child, void *user_data) {
  clux_out_meta_t *meta = clux_type_get_meta(child);
  return meta && clux_type_equal(meta->base, (clux_type_t *)user_data);
}

clux_type_t *clux_type_get_out_type(clux_type_t *base) {
  if (!base) {
    return NULL;
  }
  clux_type_t *existing =
      clux_type_find_child(base, CLUX_TYPE_OUT, out_child_base_matches, base);
  if (existing) {
    return existing;
  }
  const char *base_name = clux_type_get_name(base);
  base_name = base_name == NULL ? "<unknown>" : base_name;
  size_t len = strlen("out") + strlen(base_name) + 2;
  char name[len];
  (void)snprintf(name, len, "out %s", base_name);
  allocator_t *allocator = clux_type_get_allocator(base);
  clux_type_t *type = create_clux_type(allocator,
                                       CLUX_TYPE_OUT,
                                       name,
                                       clux_type_get_size(base),
                                       clux_type_get_align(base),
                                       &g_out_vtable);
  clux_out_meta_t *meta = clux_type_create_meta(type, sizeof(clux_out_meta_t));
  meta->base = base;
  clux_type_add_child(base, CLUX_TYPE_OUT, type);
  /* OUT(void) 与 void 同命运：永不 seal（天然不完整家族）；其余 base
     布局即时定局：构造完成即完整（平凡性透传 base，经 derive_trivial
     的 OUT case 聚合）。 */
  if (clux_type_kind_unwrap(base) != CLUX_TYPE_VOID) {
    clux_type_seal(type);
  }
  return type;
}

#include "engine/ptr.h"
#include "core/safe_alloc.h"
#include "engine/context.h"
#include "engine/interface.h"
#include "engine/qualifier.h"
#include "engine/type.h"
#include "engine/value.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdalign.h>
#include <stdio.h>
#include <string.h>

typedef struct _clux_ptr_meta_t {
  clux_type_t *base;
} clux_ptr_meta_t;

static clux_type_t *ptr_base_type(clux_type_t *type) {
  clux_ptr_meta_t *meta = clux_type_get_meta(type);
  return meta ? meta->base : NULL;
}

static bool is_error_value(clux_value_t *value) {
  return clux_type_get_kind(clux_value_get_type(value)) == CLUX_TYPE_ERROR;
}

static bool ptr_kind(clux_type_kind_t kind) {
  switch (kind) {
  case CLUX_TYPE_PTR:
    return true;
  default:
    return false;
  }
}

static bool ptr_read(clux_value_t *value, ptr_handle_t *out) {
  void *raw = ptr_to_raw(clux_value_get_data(value), 0);
  if (!raw) {
    return false;
  }
  *out = *(ptr_handle_t *)raw;
  return true;
}

/* 解引用（*p）：返回 base 类型的 view（与目标内存共享），
   写入由通用 assign 完成。 */
static clux_value_t *ptr_deref(clux_context_t *ctx, clux_value_t *ptr) {
  clux_type_t *type = clux_value_get_type(ptr);
  clux_type_t *base = ptr_base_type(type);
  if (!base) {
    const char *type_name = clux_type_get_name(type);
    return clux_context_create_error_message(
        ctx,
        NULL,
        "pointer type '%s' has no base type",
        type_name ? type_name : "<unknown>");
  }
  if (clux_value_is_shadow(ptr)) {
    return clux_context_create_shadow_value(ctx, base);
  }
  ptr_handle_t target = 0;
  if (!ptr_read(ptr, &target) || !ptr_is_valid(target) ||
      ptr_get_size(target) < clux_type_get_size(base)) {
    const char *type_name = clux_type_get_name(type);
    return clux_context_create_error_message(
        ctx,
        NULL,
        "cannot dereference a value of type '%s'",
        type_name ? type_name : "<unknown>");
  }
  ptr_handle_t view = ptr_offset(target, 0);
  if (!view) {
    const char *type_name = clux_type_get_name(type);
    return clux_context_create_error_message(
        ctx,
        NULL,
        "cannot dereference a value of type '%s'",
        type_name ? type_name : "<unknown>");
  }
  return clux_context_create_value(ctx, base, view, NULL, NULL);
}

static clux_value_t *ptr_compare(clux_context_t *ctx,
                                 clux_value_t *left,
                                 clux_value_t *right,
                                 clux_binary_op_t op) {
  if (is_error_value(left)) {
    return left;
  }
  if (is_error_value(right)) {
    return right;
  }
  if (!ptr_kind(clux_type_get_kind(clux_value_get_type(right)))) {
    return clux_context_create_error_message(
        ctx,
        NULL,
        "operator '%s' requires operands of the same type",
        op == CLUX_OP_EQ ? "==" : "!=");
  }
  clux_type_t *bool_type = clux_context_builtin_type(ctx, CLUX_TYPE_BOOL);
  if (clux_value_is_shadow(left) || clux_value_is_shadow(right)) {
    return clux_context_create_shadow_value(ctx, bool_type);
  }
  ptr_handle_t left_handle = 0;
  ptr_handle_t right_handle = 0;
  if (!ptr_read(left, &left_handle) || !ptr_read(right, &right_handle)) {
    return clux_context_create_error_message(
        ctx, NULL, "cannot compare invalid pointers");
  }
  bool equal = left_handle == right_handle;
  return clux_context_create_bool(
      ctx, op == CLUX_OP_EQ ? equal : !equal, NULL, NULL);
}

static clux_value_t *
ptr_eq(clux_context_t *ctx, clux_value_t *left, clux_value_t *right) {
  return ptr_compare(ctx, left, right, CLUX_OP_EQ);
}

static clux_value_t *
ptr_ne(clux_context_t *ctx, clux_value_t *left, clux_value_t *right) {
  return ptr_compare(ctx, left, right, CLUX_OP_NE);
}

static bool ptr_type_equal(clux_type_t *self, clux_type_t *other) {
  if (clux_type_get_kind(other) != CLUX_TYPE_PTR) {
    return false;
  }
  clux_ptr_meta_t *self_meta = clux_type_get_meta(self);
  clux_ptr_meta_t *other_meta = clux_type_get_meta(other);
  if (!self_meta || !other_meta) {
    return false;
  }
  return clux_type_equal(self_meta->base, other_meta->base);
}

/* 指针协变（C++ const 原则）：*S extends *B 当且仅当 base 兼容
   （unwrap 后比较，含 struct 指针向下兼容与嵌套协变递归）且 const
   单向——目标 base 带 const 时叠加加 const 协变（*T extends *const U
   ⟹ T extends U，任意 *T 可 safe_cast 成 *const T）；源带 const 而
   目标不带时拒绝（*const T 丢 const 会撕毁写保护）。volatile 是
   提示性限定，不参与方向控制。 */
static bool ptr_type_extends(clux_type_t *self, clux_type_t *base) {
  if (clux_type_get_kind(base) != CLUX_TYPE_PTR) {
    return false;
  }
  clux_ptr_meta_t *self_meta = clux_type_get_meta(self);
  clux_ptr_meta_t *base_meta = clux_type_get_meta(base);
  if (!self_meta || !base_meta) {
    return false;
  }
  /* const 只能加不能丢：源的 base 带 const 时目标的 base 也必须带。 */
  if (clux_type_is_const(self_meta->base) &&
      !clux_type_is_const(base_meta->base)) {
    return false;
  }
  /* out 限定符单向门（US202612150001 M1-1）：plain 指针不可 extends
     out 指针——out 是 must-init 契约，隐式上行会绕过契约；反向
     （*out T → *T）由末行 unwrap 比较天然放行（降级丢契约安全）。 */
  if (!clux_type_is_out_qualified(self) && clux_type_is_out_qualified(base)) {
    return false;
  }
  /* 底层兼容：unwrap 两侧限定后比较——目标带 const 的方向（*T →
     *const U）由此天然放行，与两侧同 const 状态、volatile 交互一致。 */
  return clux_type_extends(clux_type_unwrap(self_meta->base),
                           clux_type_unwrap(base_meta->base));
}

/* *void 是类型擦除边界（白皮书 §2.1，C 风格吸收规则）：目标是指针且
   base 为 void 即视为擦除终点，任意源指针隐式放行。反向（*void → *T）
   没有隐式通道——safe_cast 的 extends 检查天然拒绝（void 不 extends
   任何类型），必须显式 as（ptr_cast）。 */
static bool ptr_base_is_void(clux_type_t *type) {
  if (clux_type_kind_unwrap(type) != CLUX_TYPE_PTR) {
    return false;
  }
  clux_ptr_meta_t *meta = clux_type_get_meta(type);
  return meta && clux_type_kind_unwrap(meta->base) == CLUX_TYPE_VOID;
}

static clux_value_t *ptr_cast_error(clux_context_t *ctx,
                                    clux_value_t *value,
                                    clux_type_t *target,
                                    const char *what) {
  const char *source_name = clux_type_get_name(clux_value_get_type(value));
  const char *target_name = clux_type_get_name(target);
  return clux_context_create_error_message(
      ctx,
      NULL,
      "%s '%s' to '%s'",
      what,
      source_name ? source_name : "<unknown>",
      target_name ? target_name : "<unknown>");
}

/* 安全转换（隐式转换点，assign 异类型时走此处）：*T → *void 吸收
   （擦除边界，handle 位图不变）；或目标是指针且协变 extends 成立
   （*Derived → *Base，字段前缀兼容）即放行，产出目标类型的新值；
   不成立时返回语义化 error（反向与横跨均拒绝，向下兼容是单向的）。 */
static clux_value_t *
ptr_safe_cast(clux_context_t *ctx, clux_value_t *value, clux_type_t *target) {
  clux_type_t *source = clux_value_get_type(value);
  if (clux_type_get_kind(source) == CLUX_TYPE_ERROR) {
    return value;
  }
  if (ptr_base_is_void(target)) {
    if (clux_value_is_shadow(value)) {
      return clux_context_create_shadow_value(ctx, target);
    }
    ptr_handle_t handle = 0;
    if (!ptr_read(value, &handle)) {
      return ptr_cast_error(ctx, value, target, "cannot safely cast");
    }
    return clux_context_create_ptr(ctx, target, handle, NULL, NULL);
  }
  if (clux_type_kind_unwrap(target) != CLUX_TYPE_PTR ||
      !clux_type_extends(source, target)) {
    return ptr_cast_error(ctx, value, target, "cannot safely cast");
  }
  if (clux_type_equal(source, target)) {
    return value;
  }
  if (clux_value_is_shadow(value)) {
    return clux_context_create_shadow_value(ctx, target);
  }
  ptr_handle_t handle = 0;
  if (!ptr_read(value, &handle)) {
    return ptr_cast_error(ctx, value, target, "cannot safely cast");
  }
  return clux_context_create_ptr(ctx, target, handle, NULL, NULL);
}

/* 显式转换（as）：指针 ↔ 指针一律放行（handle 不变）——显式 as 是
   程序员担责通道，*void 的恢复（*void → *T）与不相关指针互转都走
   此处；指针与非指针之间没有可定义的转换，一律拒绝。 */
static clux_value_t *
ptr_cast(clux_context_t *ctx, clux_value_t *value, clux_type_t *target) {
  clux_type_t *source = clux_value_get_type(value);
  if (clux_type_get_kind(source) == CLUX_TYPE_ERROR) {
    return value;
  }
  if (clux_type_kind_unwrap(source) != CLUX_TYPE_PTR ||
      clux_type_kind_unwrap(target) != CLUX_TYPE_PTR) {
    return ptr_cast_error(ctx, value, target, "cannot cast");
  }
  if (clux_type_equal(source, target)) {
    return value;
  }
  if (clux_value_is_shadow(value)) {
    return clux_context_create_shadow_value(ctx, target);
  }
  ptr_handle_t handle = 0;
  if (!ptr_read(value, &handle)) {
    return ptr_cast_error(ctx, value, target, "cannot cast");
  }
  return clux_context_create_ptr(ctx, target, handle, NULL, NULL);
}

static clux_vtable_t g_ptr_vtable = {
    .eq = ptr_eq,
    .ne = ptr_ne,
    .safe_cast = ptr_safe_cast,
    .cast = ptr_cast,
    .deref = ptr_deref,
    .type_equal = ptr_type_equal,
    .type_extends = ptr_type_extends,
};

clux_vtable_t *get_clux_ptr_vtable(void) { return &g_ptr_vtable; }

clux_type_t *clux_type_get_ptr_base(clux_type_t *type) {
  if (clux_type_kind_unwrap(type) != CLUX_TYPE_PTR) {
    return NULL;
  }
  clux_ptr_meta_t *meta = clux_type_get_meta(type);
  return meta ? meta->base : NULL;
}

/* 桶去重判据：base 语义相等即视为同一 ptr 类型（跨实例、递归复合均命中），
   由 clux_type_equal 回答。out-ptr 与 plain ptr 同桶（均 PTR kind），
   以 is_out 正交字段区分，谓词各自只命中本形态。 */
static bool ptr_child_base_matches(clux_type_t *child, void *user_data) {
  clux_ptr_meta_t *meta = clux_type_get_meta(child);
  return meta && !clux_type_is_out_qualified(child) &&
         clux_type_equal(meta->base, (clux_type_t *)user_data);
}

static bool out_ptr_child_base_matches(clux_type_t *child, void *user_data) {
  clux_ptr_meta_t *meta = clux_type_get_meta(child);
  return meta && clux_type_is_out_qualified(child) &&
         clux_type_equal(meta->base, (clux_type_t *)user_data);
}

clux_type_t *clux_type_get_ptr_type(clux_type_t *base) {
  clux_type_t *existing =
      clux_type_find_child(base, CLUX_TYPE_PTR, ptr_child_base_matches, base);
  if (existing) {
    return existing;
  }
  const char *base_name = clux_type_get_name(base);
  base_name = base_name == NULL ? "<unknown>" : base_name;
  size_t len = strlen(base_name) + 2;
  char name[len];
  (void)snprintf(name, len, "*%s", base_name);
  allocator_t *allocator = clux_type_get_allocator(base);
  clux_type_t *type = create_clux_type(allocator,
                                       CLUX_TYPE_PTR,
                                       name,
                                       sizeof(ptr_handle_t),
                                       alignof(ptr_handle_t),
                                       get_clux_ptr_vtable());
  clux_ptr_meta_t *meta = clux_type_create_meta(type, sizeof(clux_ptr_meta_t));
  meta->base = base;
  clux_type_add_child(base, CLUX_TYPE_PTR, type);
  /* 指针定宽，base 未 seal（递归壳）也定局：构造完成即完整 */
  clux_type_seal(type);
  return type;
}

/* 取指向 base 的 out 指针类型（"*out <base>"，US202612150001 M1-1）：
   out 是静态 must-init 契约限定符，编码为 PTR 类型对象的 is_out 正交
   字段（无独立 kind/壳对象）。与共享 base 的 plain "*<base>" 同桶双
   interned，恒等返回同一实例；判等严格区分（*out T ≠ *T），
   extends 单向（*out T extends *T 放行，反向拒绝）。 */
clux_type_t *clux_type_get_out_ptr_type(clux_type_t *base) {
  if (!base) {
    return NULL;
  }
  clux_type_t *existing = clux_type_find_child(
      base, CLUX_TYPE_PTR, out_ptr_child_base_matches, base);
  if (existing) {
    return existing;
  }
  const char *base_name = clux_type_get_name(base);
  base_name = base_name == NULL ? "<unknown>" : base_name;
  size_t len = strlen(base_name) + strlen("*out ") + 1;
  char name[len];
  (void)snprintf(name, len, "*out %s", base_name);
  allocator_t *allocator = clux_type_get_allocator(base);
  clux_type_t *type = create_clux_type(allocator,
                                       CLUX_TYPE_PTR,
                                       name,
                                       sizeof(ptr_handle_t),
                                       alignof(ptr_handle_t),
                                       get_clux_ptr_vtable());
  clux_type_mark_out_qualified(type);
  clux_ptr_meta_t *meta = clux_type_create_meta(type, sizeof(clux_ptr_meta_t));
  meta->base = base;
  clux_type_add_child(base, CLUX_TYPE_PTR, type);
  /* 指针定宽，base 未 seal（递归壳）也定局：构造完成即完整 */
  clux_type_seal(type);
  return type;
}

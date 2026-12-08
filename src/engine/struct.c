#include "engine/struct.h"
#include "core/allocator.h"
#include "engine/context.h"
#include "engine/interface.h"
#include "engine/qualifier.h"
#include "engine/type.h"
#include "engine/value.h"
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

/* #420 struct 三表删除（2026-12-07）：struct 是纯数据记录，meta 只携带
   字段表与 deferred/别名占位通道；attribute/method/subtype 三表归
   class 宿主（见 class.c）。 */
typedef struct _clux_struct_meta_t {
  clux_struct_field_t *fields;
  size_t count;
  size_t capacity;   /* deferred 路径字段块容量（常规路径 = count） */
  bool fields_owned; /* 字段表独立块（deferred 增长路径）才释放 */
  bool alias_placeholder; /* 别名前向声明占位壳（type A;）——struct 定义
                             补完通道不得误消费 */
} clux_struct_meta_t;

static clux_struct_meta_t *struct_meta(clux_type_t *type) {
  return clux_type_get_meta(type);
}

static bool struct_kind(clux_type_kind_t kind) {
  switch (kind) {
  case CLUX_TYPE_STRUCT:
    return true;
  default:
    return false;
  }
}

static bool is_error_value(clux_value_t *value) {
  return clux_type_get_kind(clux_value_get_type(value)) == CLUX_TYPE_ERROR;
}

size_t clux_struct_field_count(clux_type_t *type) {
  clux_struct_meta_t *meta = type ? struct_meta(type) : NULL;
  return meta ? meta->count : 0;
}

const clux_struct_field_t *clux_struct_get_field(clux_type_t *type,
                                                 size_t idx) {
  clux_struct_meta_t *meta = type ? struct_meta(type) : NULL;
  if (!meta || idx >= meta->count) {
    return NULL;
  }
  return &meta->fields[idx];
}

const clux_struct_field_t *clux_struct_find_field(clux_type_t *type,
                                                  const char *name) {
  clux_struct_meta_t *meta = type ? struct_meta(type) : NULL;
  if (!meta || !name) {
    return NULL;
  }
  for (size_t idx = 0; idx < meta->count; idx++) {
    if (strcmp(meta->fields[idx].name, name) == 0) {
      return &meta->fields[idx];
    }
  }
  return NULL;
}

size_t clux_struct_field_offset(clux_type_t *type, size_t idx) {
  clux_struct_meta_t *meta = struct_meta(type);
  size_t offset = 0;
  for (size_t pos = 0; pos < idx && pos < meta->count; pos++) {
    size_t field_align = clux_type_get_align(meta->fields[pos].type);
    size_t field_size = clux_type_get_size(meta->fields[pos].type);
    offset =
        (offset + field_align - 1) / field_align * field_align + field_size;
  }
  size_t field_align = clux_type_get_align(meta->fields[idx].type);
  return (offset + field_align - 1) / field_align * field_align;
}

/* 字段读取（x.field）：返回字段类型的读写双向 view（与 Data 内存共享，
   全部字段同时有效，无 tag 检查）。写入由通用 assign 写穿 view 完成。 */
static clux_value_t *
struct_field(clux_context_t *ctx, clux_value_t *value, const char *name) {
  clux_type_t *type = clux_value_get_type(value);
  const clux_struct_field_t *field = clux_struct_find_field(type, name);
  if (!field) {
    const char *type_name = clux_type_get_name(type);
    return clux_context_create_error_message(ctx,
                                             NULL,
                                             "struct '%s' has no field '%s'",
                                             type_name ? type_name
                                                       : "<unknown>",
                                             name);
  }
  if (clux_value_is_shadow(value)) {
    return clux_context_create_shadow_value(ctx, field->type);
  }
  size_t idx = (size_t)(field - struct_meta(type)->fields);
  ptr_handle_t view = ptr_offset(clux_value_get_data(value),
                                 clux_struct_field_offset(type, idx));
  if (!view) {
    return clux_context_create_error_message(
        ctx, NULL, "cannot access field '%s' of an invalid struct", name);
  }
  return clux_context_create_value(ctx, field->type, view, NULL, NULL);
}

/* 同类型比较（白皮书 §5.5）：按声明序逐字段递归比较（复用字段类型
   vtable 的 eq 槽位，padding 不参与比较）。 */
static clux_value_t *struct_compare(clux_context_t *ctx,
                                    clux_value_t *left,
                                    clux_value_t *right,
                                    clux_binary_op_t op) {
  if (is_error_value(left)) {
    return left;
  }
  if (is_error_value(right)) {
    return right;
  }
  clux_type_t *type = clux_value_get_type(left);
  if (!struct_kind(clux_type_get_kind(clux_value_get_type(right))) ||
      !clux_type_equal(type, clux_value_get_type(right))) {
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
  clux_struct_meta_t *meta = struct_meta(type);
  bool equal = true;
  for (size_t idx = 0; idx < meta->count; idx++) {
    clux_vtable_t *field_vt = clux_type_get_vtable(meta->fields[idx].type);
    if (!field_vt || !field_vt->eq) {
      return clux_context_create_error_message(
          ctx,
          NULL,
          "struct field '%s' of type '%s' does not support operator '=='",
          meta->fields[idx].name,
          clux_type_get_name(meta->fields[idx].type)
              ? clux_type_get_name(meta->fields[idx].type)
              : "<unknown>");
    }
    ptr_handle_t left_view = ptr_offset(clux_value_get_data(left),
                                        clux_struct_field_offset(type, idx));
    ptr_handle_t right_view = ptr_offset(clux_value_get_data(right),
                                         clux_struct_field_offset(type, idx));
    if (!left_view || !right_view) {
      return clux_context_create_error_message(
          ctx, NULL, "cannot compare invalid structs");
    }
    clux_value_t *left_field = clux_context_create_value(
        ctx, meta->fields[idx].type, left_view, NULL, NULL);
    clux_value_t *right_field = clux_context_create_value(
        ctx, meta->fields[idx].type, right_view, NULL, NULL);
    clux_value_t *result = field_vt->eq(ctx, left_field, right_field);
    if (is_error_value(result)) {
      return result;
    }
    void *raw = ptr_to_raw(clux_value_get_data(result), 0);
    if (!raw || !*(bool *)raw) {
      equal = false;
      break;
    }
  }
  return clux_context_create_bool(
      ctx, op == CLUX_OP_EQ ? equal : !equal, NULL, NULL);
}

static clux_value_t *
struct_eq(clux_context_t *ctx, clux_value_t *left, clux_value_t *right) {
  return struct_compare(ctx, left, right, CLUX_OP_EQ);
}

static clux_value_t *
struct_ne(clux_context_t *ctx, clux_value_t *left, clux_value_t *right) {
  return struct_compare(ctx, left, right, CLUX_OP_NE);
}

/* 类型相等核心：类型名不参与判等（白皮书：结构兼容的不同具名类型可以
   比较），字段表按声明序一一对应（名+类型一致）即相等（#420 三表删除
   后判等面只剩字段表）。 */
static bool struct_type_equal(clux_type_t *self, clux_type_t *other) {
  if (!struct_kind(clux_type_get_kind(other))) {
    return false;
  }
  clux_struct_meta_t *self_meta = struct_meta(self);
  clux_struct_meta_t *other_meta = struct_meta(other);
  if (!self_meta || !other_meta || self_meta->count != other_meta->count) {
    return false;
  }
  for (size_t idx = 0; idx < self_meta->count; idx++) {
    if (strcmp(self_meta->fields[idx].name, other_meta->fields[idx].name) !=
            0 ||
        !clux_type_equal(self_meta->fields[idx].type,
                         other_meta->fields[idx].type)) {
      return false;
    }
  }
  return true;
}

/* 向下兼容（struct 指针隐式转换的白皮书依据）：base 的字段表是 self
   字段表的前缀（按声明序名+类型一致）即 self extends base——额外字段
   不参与（只看字段兼容）。指针协变递归由此接通：*Derived extends
   *Base。 */
static bool struct_type_extends(clux_type_t *self, clux_type_t *base) {
  if (!struct_kind(clux_type_get_kind(base))) {
    return false;
  }
  clux_struct_meta_t *self_meta = struct_meta(self);
  clux_struct_meta_t *base_meta = struct_meta(base);
  if (!self_meta || !base_meta || base_meta->count > self_meta->count) {
    return false;
  }
  for (size_t idx = 0; idx < base_meta->count; idx++) {
    if (strcmp(self_meta->fields[idx].name, base_meta->fields[idx].name) != 0 ||
        !clux_type_equal(self_meta->fields[idx].type,
                         base_meta->fields[idx].type)) {
      return false;
    }
  }
  return true;
}

/* 鸭子类型互赋（值的隐式转换点）：两边字段表逐项一致（名+类型按声明序，
   即内存布局一致）即互相可赋值——类型名不参与（不看声明身份，只看
   结构）。字段表必须完全一致而非前缀：值语义 memcpy 按 target 平铺，
   target 多出的字段会越界读 source。 */
static clux_value_t *struct_safe_cast(clux_context_t *ctx,
                                      clux_value_t *value,
                                      clux_type_t *target) {
  clux_type_t *source = clux_value_get_type(value);
  if (clux_type_get_kind(source) == CLUX_TYPE_ERROR) {
    return value;
  }
  const char *source_name = clux_type_get_name(source);
  const char *target_name = clux_type_get_name(target);
  /* meta 访问统一走 unwrapped 类型：限定类型的 meta 是 qualifier_meta
     （仅 base 指针），直接按 struct_meta 读 ->count 会越界（ASAN 抓到，
     Windows 被 malloc 对齐掩盖）。名字与 view 类型仍用原形态。 */
  clux_type_t *source_unwrapped = clux_type_unwrap(source);
  clux_type_t *target_unwrapped = clux_type_unwrap(target);
  clux_struct_meta_t *source_meta =
      struct_kind(clux_type_get_kind(source_unwrapped))
          ? struct_meta(source_unwrapped)
          : NULL;
  clux_struct_meta_t *target_meta =
      struct_kind(clux_type_get_kind(target_unwrapped))
          ? struct_meta(target_unwrapped)
          : NULL;
  bool duck =
      source_meta && target_meta && source_meta->count == target_meta->count;
  if (duck) {
    for (size_t idx = 0; idx < target_meta->count; idx++) {
      if (strcmp(source_meta->fields[idx].name,
                 target_meta->fields[idx].name) != 0 ||
          !clux_type_equal(source_meta->fields[idx].type,
                           target_meta->fields[idx].type)) {
        duck = false;
        break;
      }
    }
  }
  if (!duck) {
    return clux_context_create_error_message(
        ctx,
        NULL,
        "cannot safely cast '%s' to '%s'",
        source_name ? source_name : "<unknown>",
        target_name ? target_name : "<unknown>");
  }
  if (clux_value_is_shadow(value)) {
    return clux_context_create_shadow_value(ctx, target);
  }
  /* 布局一致：共享源 data 建 target 类型的 view，assign 随后按 target
     size memcpy 穿透写入左值。 */
  return clux_context_create_value(
      ctx, target, clux_value_get_data(value), NULL, NULL);
}

/* meta 析构：deferred 路径字段表是独立块，须单独释放；常规连体块随
   meta 释放，delete_clux_type 统一通道接管。 */
static void struct_delete_meta(clux_type_t *self) {
  clux_struct_meta_t *meta = struct_meta(self);
  if (!meta) {
    return;
  }
  allocator_t *allocator = clux_type_get_allocator(self);
  if (meta->fields_owned) {
    allocator_free(allocator, (void **)&meta->fields);
  }
}

static clux_vtable_t g_struct_vtable = {
    .eq = struct_eq,
    .ne = struct_ne,
    .field = struct_field,
    .safe_cast = struct_safe_cast,
    .type_equal = struct_type_equal,
    .type_extends = struct_type_extends,
    .delete_meta = struct_delete_meta,
};

clux_vtable_t *get_clux_struct_vtable(void) { return &g_struct_vtable; }

/* 布局计算（建壳与 deferred seal 共用）：字段按声明序顺序平铺（各自按
   自身对齐取偏移），align = max(字段 align)，size = round_up(平铺末尾,
   align)，零字段 size 定 1（有大小才有地址与内存分配）。 */
static void struct_layout_compute(const clux_struct_field_t *fields,
                                  size_t field_count,
                                  size_t *out_size,
                                  size_t *out_align) {
  size_t align = 1;
  for (size_t idx = 0; idx < field_count; idx++) {
    size_t field_align = clux_type_get_align(fields[idx].type);
    if (field_align > align) {
      align = field_align;
    }
  }
  size_t end = 0;
  for (size_t idx = 0; idx < field_count; idx++) {
    size_t field_align = clux_type_get_align(fields[idx].type);
    size_t field_size = clux_type_get_size(fields[idx].type);
    end = (end + field_align - 1) / field_align * field_align + field_size;
  }
  size_t size = (end + align - 1) / align * align;
  /* 零字段 struct（纯行为类型）size 定为 1：有大小才有地址与内存分配
     （未来 C 编译实现插入 char rsvd; 占位，语义一致）。 */
  if (field_count == 0) {
    size = 1;
  }
  *out_size = size;
  *out_align = align;
}

static clux_type_t *
struct_type_create_from_fields(allocator_t *allocator,
                               const char *name,
                               const clux_struct_field_t *fields,
                               size_t field_count) {
  size_t size = 0;
  size_t align = 1;
  struct_layout_compute(fields, field_count, &size, &align);
  clux_type_t *type = create_clux_type(
      allocator, CLUX_TYPE_STRUCT, name, size, align, get_clux_struct_vtable());
  /* meta 与字段表连体单块分配：delete_clux_type 释放 meta 本体即整块释放 */
  size_t bytes =
      sizeof(clux_struct_meta_t) + sizeof(clux_struct_field_t) * field_count;
  clux_struct_meta_t *meta = clux_type_create_meta(type, bytes);
  char *cursor = (char *)meta + sizeof(clux_struct_meta_t);
  meta->fields = (clux_struct_field_t *)cursor;
  if (field_count > 0) {
    (void)memcpy(
        meta->fields, fields, sizeof(clux_struct_field_t) * field_count);
  }
  meta->count = field_count;
  meta->capacity = field_count;
  meta->fields_owned = false;
  meta->alias_placeholder = false;
  clux_type_seal(type); /* 布局即时定局：构造完成即完整 */
  return type;
}

/* deferred 壳（5.14 前向声明）：无体声明注册的未 seal 空壳，布局待
   定义补完时经 add_field 填充 + seal 冻结。size/align 在 seal 前为 0，
   只允许出现在指针位置（seal 完整性门禁拦截值位置使用）。 */
clux_type_t *create_clux_struct_type_deferred(allocator_t *allocator,
                                              const char *name) {
  clux_type_t *type = create_clux_type(
      allocator, CLUX_TYPE_STRUCT, name, 0, 0, get_clux_struct_vtable());
  clux_struct_meta_t *meta = clux_type_create_meta(type, sizeof(*meta));
  meta->fields = NULL;
  meta->count = 0;
  meta->capacity = 0;
  meta->fields_owned = true;
  meta->alias_placeholder = false;
  return type;
}

/* 别名前向声明占位标记（5.14 规则 4）：type A; 复用 deferred 壳作
   "名字已注册、目标未定局"的占位载体，标记区分 struct 前向声明壳——
   struct 定义补完（add_field + seal）与别名定义补完（data 块原地切换
   目标）按标记各走各的通道，交叉组合一律按重复声明拒绝。 */
void clux_struct_type_mark_alias_placeholder(clux_type_t *self) {
  clux_struct_meta_t *meta = self ? struct_meta(self) : NULL;
  if (meta) {
    meta->alias_placeholder = true;
  }
}

bool clux_struct_type_is_alias_placeholder(clux_type_t *self) {
  clux_struct_meta_t *meta = self ? struct_meta(self) : NULL;
  return meta ? meta->alias_placeholder : false;
}

/* deferred 壳字段填充：已 seal / 重名 / 空字段拒绝。字段块几何扩容
   （首次分配 4，其后倍增），name/type 由调用方保证生命周期
   （context 路径经 strs 驻留）。 */
bool clux_struct_type_add_field(clux_type_t *self,
                                allocator_t *allocator,
                                const clux_struct_field_t *field) {
  clux_struct_meta_t *meta = self ? struct_meta(self) : NULL;
  if (!meta || clux_type_is_seal(self) || !field || !field->name) {
    return false;
  }
  for (size_t idx = 0; idx < meta->count; idx++) {
    if (strcmp(meta->fields[idx].name, field->name) == 0) {
      return false;
    }
  }
  if (meta->count == meta->capacity) {
    size_t next = meta->capacity > 0 ? meta->capacity * 2 : 4;
    allocator_t *own = allocator ? allocator : clux_type_get_allocator(self);
    clux_struct_field_t *block =
        (clux_struct_field_t *)allocator_alloc(own, next * sizeof(*block));
    if (!block) {
      return false;
    }
    if (meta->count > 0) {
      (void)memcpy(block, meta->fields, meta->count * sizeof(*block));
    }
    allocator_free(own, (void **)&meta->fields);
    meta->fields = block;
    meta->capacity = next;
  }
  meta->fields[meta->count] = *field;
  meta->count++;
  return true;
}

/* deferred 布局冻结：按填充后的字段表计算 size/align 并 seal。 */
bool clux_struct_type_seal(clux_type_t *self) {
  clux_struct_meta_t *meta = self ? struct_meta(self) : NULL;
  if (!meta || clux_type_is_seal(self)) {
    return false;
  }
  size_t size = 0;
  size_t align = 1;
  struct_layout_compute(meta->fields, meta->count, &size, &align);
  if (!clux_type_set_size(self, size) || !clux_type_set_align(self, align)) {
    return false;
  }
  clux_type_seal(self);
  return true;
}

clux_type_t *create_clux_struct_type_shell(allocator_t *allocator,
                                           const char *name,
                                           const clux_struct_field_t *fields,
                                           size_t field_count) {
  return struct_type_create_from_fields(allocator, name, fields, field_count);
}

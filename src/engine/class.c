#include "engine/class.h"
#include "core/allocator.h"
#include "engine/context.h"
#include "engine/interface.h"
#include "engine/type.h"
#include "engine/value.h"
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

/* class meta：三表管理字段自 struct meta 迁移复用（结构不动，宿主换
   class），另携带生命周期钩子显式/合成标记。字段的 deferred 增容
   （capacity/fields_owned）与别名占位（alias_placeholder）是 struct
   5.14 前向声明专属通道，class 侧不迁移——class 值形态互引用自身只能
   经指针（布局期撞环报错），壳构造即字段完整。 */
typedef struct _clux_class_meta_t {
  clux_struct_field_t *fields;
  size_t count;
  clux_struct_attr_t *attrs;
  size_t attr_count;
  const char **methods;
  size_t method_count;
  clux_struct_subtype_t *subtypes;
  size_t subtype_count;
  bool installed; /* 三表安装只允许一次（全空也置位） */
  void *tables_block;
  bool hook_explicit[CLUX_CLASS_HOOK_COUNT]; /* 四钩子显式定义标记 */
  const char **pub_names; /* pub 成员名单（#412 可见性元数据，诊断层） */
  size_t pub_count;
  void *pub_block;    /* pub 名单独立块（install_visibility 分配） */
  bool pub_installed; /* 名单安装只允许一次（空名单也置位） */
} clux_class_meta_t;

static clux_class_meta_t *class_meta(clux_type_t *type) {
  return clux_type_get_meta(type);
}

static bool class_kind(clux_type_kind_t kind) {
  switch (kind) {
  case CLUX_TYPE_CLASS:
    return true;
  default:
    return false;
  }
}

static bool is_error_value(clux_value_t *value) {
  return clux_type_get_kind(clux_value_get_type(value)) == CLUX_TYPE_ERROR;
}

size_t clux_class_field_count(clux_type_t *type) {
  clux_class_meta_t *meta = type ? class_meta(type) : NULL;
  return meta ? meta->count : 0;
}

const clux_struct_field_t *clux_class_get_field(clux_type_t *type, size_t idx) {
  clux_class_meta_t *meta = type ? class_meta(type) : NULL;
  if (!meta || idx >= meta->count) {
    return NULL;
  }
  return &meta->fields[idx];
}

const clux_struct_field_t *clux_class_find_field(clux_type_t *type,
                                                 const char *name) {
  clux_class_meta_t *meta = type ? class_meta(type) : NULL;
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

size_t clux_class_field_offset(clux_type_t *type, size_t idx) {
  clux_class_meta_t *meta = class_meta(type);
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

/* 字段读取（x.field）：与 struct 同构——返回字段类型的读写双向 view
   （与 Data 内存共享，全部字段同时有效）。封装性（pub 可见边界）是
   编译期检查通道（#412），值层不做访问拦截。 */
static clux_value_t *
class_field(clux_context_t *ctx, clux_value_t *value, const char *name) {
  clux_type_t *type = clux_value_get_type(value);
  const clux_struct_field_t *field = clux_class_find_field(type, name);
  if (!field) {
    const char *type_name = clux_type_get_name(type);
    return clux_context_create_error_message(ctx,
                                             NULL,
                                             "class '%s' has no field '%s'",
                                             type_name ? type_name
                                                       : "<unknown>",
                                             name);
  }
  if (clux_value_is_shadow(value)) {
    return clux_context_create_shadow_value(ctx, field->type);
  }
  size_t idx = (size_t)(field - class_meta(type)->fields);
  ptr_handle_t view = ptr_offset(clux_value_get_data(value),
                                 clux_class_field_offset(type, idx));
  if (!view) {
    return clux_context_create_error_message(
        ctx, NULL, "cannot access field '%s' of an invalid class", name);
  }
  return clux_context_create_value(ctx, field->type, view, NULL, NULL);
}

/* 同类型比较：按声明序逐字段递归比较（复用字段类型 vtable 的 eq 槽位，
   padding 不参与）。attribute/method/subtype 是类型命名空间成员，不参
   与实例比较。类型身份制：同类型即同一类型实例（clux_type_equal 的
   class 分派是严格身份），不同声明身份的类型比较直接报错。 */
static clux_value_t *class_compare(clux_context_t *ctx,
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
  if (!class_kind(clux_type_get_kind(clux_value_get_type(right))) ||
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
  clux_class_meta_t *meta = class_meta(type);
  bool equal = true;
  for (size_t idx = 0; idx < meta->count; idx++) {
    clux_vtable_t *field_vt = clux_type_get_vtable(meta->fields[idx].type);
    if (!field_vt || !field_vt->eq) {
      return clux_context_create_error_message(
          ctx,
          NULL,
          "class field '%s' of type '%s' does not support operator '=='",
          meta->fields[idx].name,
          clux_type_get_name(meta->fields[idx].type)
              ? clux_type_get_name(meta->fields[idx].type)
              : "<unknown>");
    }
    ptr_handle_t left_view = ptr_offset(clux_value_get_data(left),
                                        clux_class_field_offset(type, idx));
    ptr_handle_t right_view = ptr_offset(clux_value_get_data(right),
                                         clux_class_field_offset(type, idx));
    if (!left_view || !right_view) {
      return clux_context_create_error_message(
          ctx, NULL, "cannot compare invalid classes");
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
class_eq(clux_context_t *ctx, clux_value_t *left, clux_value_t *right) {
  return class_compare(ctx, left, right, CLUX_OP_EQ);
}

static clux_value_t *
class_ne(clux_context_t *ctx, clux_value_t *left, clux_value_t *right) {
  return class_compare(ctx, left, right, CLUX_OP_NE);
}

size_t clux_class_attr_count(clux_type_t *type) {
  clux_class_meta_t *meta = type ? class_meta(type) : NULL;
  return meta ? meta->attr_count : 0;
}

const clux_struct_attr_t *clux_class_get_attr(clux_type_t *type, size_t idx) {
  clux_class_meta_t *meta = type ? class_meta(type) : NULL;
  if (!meta || idx >= meta->attr_count) {
    return NULL;
  }
  return &meta->attrs[idx];
}

const clux_struct_attr_t *clux_class_find_attr(clux_type_t *type,
                                               const char *name) {
  clux_class_meta_t *meta = type ? class_meta(type) : NULL;
  if (!meta || !name) {
    return NULL;
  }
  for (size_t idx = 0; idx < meta->attr_count; idx++) {
    if (strcmp(meta->attrs[idx].name, name) == 0) {
      return &meta->attrs[idx];
    }
  }
  return NULL;
}

bool clux_class_is_method(clux_type_t *type, const char *name) {
  clux_class_meta_t *meta = type ? class_meta(type) : NULL;
  if (!meta || !name) {
    return false;
  }
  for (size_t idx = 0; idx < meta->method_count; idx++) {
    if (strcmp(meta->methods[idx], name) == 0) {
      return true;
    }
  }
  return false;
}

size_t clux_class_subtype_count(clux_type_t *type) {
  clux_class_meta_t *meta = type ? class_meta(type) : NULL;
  return meta ? meta->subtype_count : 0;
}

const clux_struct_subtype_t *clux_class_get_subtype(clux_type_t *type,
                                                    size_t idx) {
  clux_class_meta_t *meta = type ? class_meta(type) : NULL;
  if (!meta || idx >= meta->subtype_count) {
    return NULL;
  }
  return &meta->subtypes[idx];
}

const clux_struct_subtype_t *clux_class_find_subtype(clux_type_t *type,
                                                     const char *name) {
  clux_class_meta_t *meta = type ? class_meta(type) : NULL;
  if (!meta || !name) {
    return NULL;
  }
  for (size_t idx = 0; idx < meta->subtype_count; idx++) {
    if (strcmp(meta->subtypes[idx].name, name) == 0) {
      return &meta->subtypes[idx];
    }
  }
  return NULL;
}

/* 结构判等子例程（find-or-dedup 辅助）：四张表按声明序逐项比较，逻辑
   自 struct 侧迁移复用。注意与类型判等（身份制）的区分——本函数供
   context 创建路径去重，不参与运行期类型判等。 */
static bool fields_segment_equal(const clux_struct_field_t *self,
                                 const clux_struct_field_t *fields,
                                 size_t count) {
  if (!self || !fields || count == 0) {
    return false;
  }
  for (size_t idx = 0; idx < count; idx++) {
    if (strcmp(self[idx].name, fields[idx].name) != 0 ||
        !clux_type_equal(self[idx].type, fields[idx].type)) {
      return false;
    }
  }
  return true;
}

static bool attrs_segment_equal(const clux_struct_attr_t *self,
                                const clux_struct_attr_t *attrs,
                                size_t count) {
  if (count == 0) {
    return true;
  }
  if (!self || !attrs) {
    return false;
  }
  for (size_t idx = 0; idx < count; idx++) {
    if (strcmp(self[idx].name, attrs[idx].name) != 0 ||
        !clux_type_equal(clux_value_get_type(self[idx].value),
                         clux_value_get_type(attrs[idx].value))) {
      return false;
    }
  }
  return true;
}

static bool methods_segment_equal(const char **self,
                                  const char *const *methods,
                                  size_t count) {
  if (count == 0) {
    return true;
  }
  if (!self || !methods) {
    return false;
  }
  for (size_t idx = 0; idx < count; idx++) {
    if (strcmp(self[idx], methods[idx]) != 0) {
      return false;
    }
  }
  return true;
}

static bool subtypes_segment_equal(const clux_struct_subtype_t *self,
                                   const clux_struct_subtype_t *subtypes,
                                   size_t count) {
  if (count == 0) {
    return true;
  }
  if (!self || !subtypes) {
    return false;
  }
  for (size_t idx = 0; idx < count; idx++) {
    if (strcmp(self[idx].name, subtypes[idx].name) != 0 ||
        !clux_type_equal(self[idx].type, subtypes[idx].type)) {
      return false;
    }
  }
  return true;
}

static bool decls_segment_equal(const clux_class_meta_t *self,
                                const clux_struct_decl_t *decl) {
  if (self->count != decl->field_count ||
      self->attr_count != decl->attr_count ||
      self->method_count != decl->method_count ||
      self->subtype_count != decl->subtype_count ||
      !fields_segment_equal(self->fields, decl->fields, decl->field_count)) {
    return false;
  }
  return attrs_segment_equal(self->attrs, decl->attrs, decl->attr_count) &&
         methods_segment_equal(
             self->methods, decl->methods, decl->method_count) &&
         subtypes_segment_equal(
             self->subtypes, decl->subtypes, decl->subtype_count);
}

bool clux_class_decls_equal(clux_type_t *self, const clux_struct_decl_t *decl) {
  if (!decl || !class_kind(clux_type_get_kind(self))) {
    return false;
  }
  return decls_segment_equal(class_meta(self), decl);
}

/* pub 名单二次安装（白皮书 §5.16.2 二元制）：整体拷入独立单块
   （pub_block 持有，delete_meta 释放），只允许安装一次（空名单也置
   位），已安装返回 false。名字由调用方保证生命周期（context 路径经
   strs 驻留）。可见性仅是编译期诊断层概念，VM 零感知。 */
bool clux_class_type_install_visibility(clux_type_t *self,
                                        allocator_t *allocator,
                                        const char *const *names,
                                        size_t count) {
  clux_class_meta_t *meta = self ? class_meta(self) : NULL;
  if (!meta || !class_kind(clux_type_get_kind(self)) || meta->pub_installed) {
    return false;
  }
  size_t bytes = sizeof(const char *) * count;
  char *block = bytes > 0 ? (char *)allocator_alloc(allocator, bytes) : NULL;
  if (count > 0) {
    if (!block) {
      return false;
    }
    (void)memcpy(block, names, bytes);
  }
  meta->pub_names = (const char **)block;
  meta->pub_count = count;
  meta->pub_block = block;
  meta->pub_installed = true;
  return true;
}

/* 成员可见性查询：1 = 公有（pub 名单命中）；0 = 私有（非名单成员但
   属于字段/attribute/method/subtype 四表之一）；-1 = 非本类型成员
   （访问合法性交由 not found 通道诊断）。非 class 类型返回 -1。 */
int clux_class_member_visibility(clux_type_t *self, const char *name) {
  clux_class_meta_t *meta = self ? class_meta(self) : NULL;
  if (!meta || !class_kind(clux_type_get_kind(self)) || !name) {
    return -1;
  }
  for (size_t idx = 0; idx < meta->pub_count; idx++) {
    if (strcmp(meta->pub_names[idx], name) == 0) {
      return 1;
    }
  }
  if (clux_class_find_field(self, name) || clux_class_find_attr(self, name) ||
      clux_class_is_method(self, name) || clux_class_find_subtype(self, name)) {
    return 0;
  }
  return -1;
}

bool clux_class_visibility_installed(clux_type_t *self) {
  clux_class_meta_t *meta = self ? class_meta(self) : NULL;
  return meta ? meta->pub_installed : false;
}

/* 类型判等（身份制，白皮书 §6.X）：class 以声明身份参与判等——同指针
   即同类型（快路径已命中），不同实例一律不等，字段表结构相似不产生
   任何隐式转换（构造钩子是唯一出生与复制通道）。 */
static bool class_type_equal(clux_type_t *self, clux_type_t *other) {
  (void)other;
  return self == other;
}

/* 钩子显式/合成标记：显式标记一一定覆盖（对应合成体不生成），合成
   状态是显式标记的补集。非法 hook 枚举拒绝。 */
bool clux_class_type_mark_hook_explicit(clux_type_t *self,
                                        clux_class_hook_t hook) {
  clux_class_meta_t *meta = self ? class_meta(self) : NULL;
  if (!meta || !class_kind(clux_type_get_kind(self)) ||
      (unsigned)hook >= CLUX_CLASS_HOOK_COUNT) {
    return false;
  }
  meta->hook_explicit[hook] = true;
  return true;
}

bool clux_class_type_is_hook_explicit(clux_type_t *self,
                                      clux_class_hook_t hook) {
  clux_class_meta_t *meta = self ? class_meta(self) : NULL;
  if (!meta || (unsigned)hook >= CLUX_CLASS_HOOK_COUNT) {
    return false;
  }
  return meta->hook_explicit[hook];
}

bool clux_class_type_is_hook_synthesized(clux_type_t *self,
                                         clux_class_hook_t hook) {
  return !clux_class_type_is_hook_explicit(self, hook);
}

/* meta 析构：三表独立块（attribute/method/subtype，install 分配）随
   delete_clux_type 释放；字段表与 meta 连体由统一通道释放。 */
static void class_delete_meta(clux_type_t *self) {
  clux_class_meta_t *meta = class_meta(self);
  if (!meta) {
    return;
  }
  allocator_t *allocator = clux_type_get_allocator(self);
  allocator_free(allocator, &meta->pub_block);
  allocator_free(allocator, &meta->tables_block);
}

static clux_vtable_t g_class_vtable = {
    .eq = class_eq,
    .ne = class_ne,
    .field = class_field,
    /* safe_cast 不绑：class 退出鸭子判定域（类型身份制），隐式转换
       入口天然拒绝（NULL 回调语义为"不支持"）。 */
    .type_equal = class_type_equal,
    /* type_extends 不绑：extends 是编译期 AST 展开（#409），展开后树
       上无继承链，运行期无父子类概念。 */
    .delete_meta = class_delete_meta,
};

clux_vtable_t *get_clux_class_vtable(void) { return &g_class_vtable; }

/* 三表安装核心（create 完整构造与 shell 两阶段通道共用）：三表整体
   拷入独立单块（tables_block 持有，delete_meta 释放），各名字由调用方
   保证生命周期（context 路径经 strs 驻留）。已安装返回 false。 */
bool clux_class_type_install(clux_type_t *self,
                             allocator_t *allocator,
                             const clux_struct_attr_t *attrs,
                             size_t attr_count,
                             const char *const *methods,
                             size_t method_count,
                             const clux_struct_subtype_t *subtypes,
                             size_t subtype_count) {
  clux_class_meta_t *meta = class_meta(self);
  if (!meta || meta->installed) {
    return false;
  }
  size_t bytes = sizeof(clux_struct_attr_t) * attr_count +
                 sizeof(const char *) * method_count +
                 sizeof(clux_struct_subtype_t) * subtype_count;
  char *block = bytes > 0 ? (char *)allocator_alloc(allocator, bytes) : NULL;
  char *cursor = block;
  meta->attrs = (clux_struct_attr_t *)cursor;
  cursor += sizeof(clux_struct_attr_t) * attr_count;
  if (attr_count > 0) {
    (void)memcpy(block, attrs, sizeof(clux_struct_attr_t) * attr_count);
  }
  meta->attr_count = attr_count;
  meta->methods = (const char **)cursor;
  cursor += sizeof(const char *) * method_count;
  if (method_count > 0) {
    (void)memcpy(
        (char *)meta->methods, methods, sizeof(const char *) * method_count);
  }
  meta->method_count = method_count;
  meta->subtypes = (clux_struct_subtype_t *)cursor;
  if (subtype_count > 0) {
    (void)memcpy((char *)meta->subtypes,
                 subtypes,
                 sizeof(clux_struct_subtype_t) * subtype_count);
  }
  meta->subtype_count = subtype_count;
  meta->tables_block = block;
  meta->installed = true;
  return true;
}

/* 布局计算（与 struct 规则一致）：字段按声明序顺序平铺（各自按自身
   对齐取偏移），align = max(字段 align)，size = round_up(平铺末尾,
   align)，零字段 size 定 1。attribute/method/subtype 是类型命名空间
   成员，不参与 Data 布局。 */
static void class_layout_compute(const clux_struct_field_t *fields,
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
  /* 零字段 class（纯行为类型）size 定为 1：与 struct 同习。 */
  if (field_count == 0) {
    size = 1;
  }
  *out_size = size;
  *out_align = align;
}

/* 建壳核心：meta 与字段表连体单块分配（delete_clux_type 释放 meta 本体
   即整块释放），字段表一次定局（布局即时 seal）。 */
static clux_type_t *
class_type_create_from_fields(allocator_t *allocator,
                              const char *name,
                              const clux_struct_field_t *fields,
                              size_t field_count) {
  size_t size = 0;
  size_t align = 1;
  class_layout_compute(fields, field_count, &size, &align);
  clux_type_t *type = create_clux_type(
      allocator, CLUX_TYPE_CLASS, name, size, align, get_clux_class_vtable());
  size_t bytes =
      sizeof(clux_class_meta_t) + sizeof(clux_struct_field_t) * field_count;
  clux_class_meta_t *meta = clux_type_create_meta(type, bytes);
  char *cursor = (char *)meta + sizeof(clux_class_meta_t);
  meta->fields = (clux_struct_field_t *)cursor;
  if (field_count > 0) {
    (void)memcpy(
        meta->fields, fields, sizeof(clux_struct_field_t) * field_count);
  }
  meta->count = field_count;
  meta->attrs = NULL;
  meta->attr_count = 0;
  meta->methods = NULL;
  meta->method_count = 0;
  meta->subtypes = NULL;
  meta->subtype_count = 0;
  meta->installed = false;
  meta->tables_block = NULL;
  for (size_t idx = 0; idx < CLUX_CLASS_HOOK_COUNT; idx++) {
    meta->hook_explicit[idx] = false;
  }
  meta->pub_names = NULL;
  meta->pub_count = 0;
  meta->pub_block = NULL;
  meta->pub_installed = false;
  clux_type_seal(type); /* 布局即时定局：构造完成即完整 */
  return type;
}

clux_type_t *create_clux_class_type_shell(allocator_t *allocator,
                                          const char *name,
                                          const clux_struct_field_t *fields,
                                          size_t field_count) {
  return class_type_create_from_fields(allocator, name, fields, field_count);
}

clux_type_t *create_clux_class_type(allocator_t *allocator,
                                    const char *name,
                                    const clux_struct_decl_t *decl) {
  clux_type_t *type = class_type_create_from_fields(
      allocator, name, decl->fields, decl->field_count);
  if (!type) {
    return NULL;
  }
  /* 完整构造：三表即装（对外语义与一次性构造保持一致） */
  (void)clux_class_type_install(type,
                                allocator,
                                decl->attrs,
                                decl->attr_count,
                                decl->methods,
                                decl->method_count,
                                decl->subtypes,
                                decl->subtype_count);
  return type;
}

/* transform_type.c——类型表达式验证（拆分自 transform.c，US202612100001
   delta-design D2）。算法语义详述见原 transform.c 头注释
   （transform_internal.h 转录），本文件为类型段搬移：M1 标量叶子 +
   *T 指针前缀放行；M2-1 增 []T 切片（左子缺失形态）；M2-2 增 ?T
   optional 前缀与顶层类型声明验证（struct/class 字段平铺、tag union
   变体按 tag 命名，cunion 显式拒绝）；M2-7b 增 [N]T 定长数组（N 数字
   字面量）与 const/volatile 修饰前缀（*const T 内层形态，修饰指针
   本身显式拒绝）；未覆盖 kind 显式报错，禁止静默跳过。 */
#include "cbe/transform_internal.h"
#include "parser/node_binary.h"
#include "parser/node_bitfield_decl.h"
#include "parser/node_bitfield_field.h"
#include "parser/node_class_decl.h"
#include "parser/node_enum_decl.h"
#include "parser/node_enum_variant.h"
#include "parser/node_class_member.h"
#include "parser/node_field.h"
#include "parser/node_func_param.h"
#include "parser/node_func_type.h"
#include "parser/node_stmt_class.h"
#include "parser/node_stmt_enum.h"
#include "parser/node_stmt_bitfield.h"
#include "parser/node_stmt_struct.h"
#include "parser/node_stmt_type.h"
#include "parser/node_stmt_union.h"
#include "parser/node_struct_decl.h"
#include "parser/node_union.h"

bool tr_type(cbe_ctx_t *ctx, node_t *type) {
  switch (node_get_kind(type)) {
  case CLUX_NODE_LITERAL_IDENTIFIER:
    return true; /* 标量/用户类型名，printer 负责标量映射与前缀消解 */
  case CLUX_NODE_EXPR_FUNC_TYPE: {
    /* 函数类型（M2-7b）：无捕获形态放行（C 函数指针 typedef），带
       捕获的闭包类型无 C 表示显式拒绝。形参双形态：parser 产裸类型
       表达式；closure.c 合成 $callee 字段类型时包成 FUNC_PARAM——
       cbe 是 sema 产物边界消费者，两形态均解包到 TYPE 槽。 */
    node_t *captures = func_type_node_get_captures(type);
    if (captures && vec_get_size(node_get_children(captures)) > 0) {
      return cbe_fail_unsupported(ctx, type, "capture-carrying function type");
    }
    node_t *params = func_type_node_get_params(type);
    if (params) {
      vec_t *children = node_get_children(params);
      size_t count = vec_get_size(children);
      for (size_t i = 0; i < count; i++) {
        node_t *child = (node_t *)vec_get(children, i);
        if (node_get_kind(child) == CLUX_NODE_FUNC_PARAM) {
          child = func_param_node_get_type(child);
          if (!child) {
            return cbe_fail_unsupported(ctx,
                                        (node_t *)vec_get(children, i),
                                        "function type parameter without type");
          }
        }
        if (!tr_type(ctx, child)) {
          return false;
        }
      }
    }
    node_t *ret = func_type_node_get_return(type);
    return !ret || tr_type(ctx, ret);
  }
  case CLUX_NODE_EXPR_BINARY: {
    /* 放行前缀类型形态（均左子空）：*T 指针、[]T 切片、?T optional
        （M2-2，D4 双表示由 printer 按元素 C 表示静态选定）。 */
    node_t *left = binary_node_get_left(type);
    node_t *right = binary_node_get_right(type);
    node_t *symbol = binary_node_get_symbol(type);
    if (!left && right && symbol && loc_text_is(symbol, "*")) {
      return tr_type(ctx, right);
    }
    if (!left && right && symbol && loc_text_is(symbol, "?")) {
      return tr_type(ctx, right);
    }
    if (!left && right && symbol &&
        (loc_text_is(symbol, "const") || loc_text_is(symbol, "volatile"))) {
      /* const/volatile 修饰前缀（M2-7b 批 17）：`*const T` 的内层形态
         （*(const Num)——read_qualifier 复用一元前缀节点）。操作数为
         * 指针（const *T，修饰指针本身）无 C 前缀直译形态（C 须
         T *const 尾置限定），显式拒绝禁止静默；与 printer_type.c
         pr_type 同判据（双层跳过原则）。 */
      if (node_get_kind(right) == CLUX_NODE_EXPR_BINARY &&
          !binary_node_get_left(right) && binary_node_get_symbol(right) &&
          loc_text_is(binary_node_get_symbol(right), "*")) {
        return cbe_fail_unsupported(
            ctx, type, "qualifier applied to pointer type");
      }
      return tr_type(ctx, right);
    }
    if (symbol && loc_text_is_brackets(symbol)) {
      if (left) {
        /* [N]T 定长数组（M2-7b）：N 须数字字面量（C 数组长度编译期
           常量），printer 渲 clux_arr_<N>_<elem> typedef。 */
        if (node_get_kind(left) != CLUX_NODE_LITERAL_NUMERIC) {
          return cbe_fail_unsupported(
              ctx, type, "fixed-length array with non-numeric size");
        }
        if (!right) {
          return cbe_fail_unsupported(ctx, type, "composite type");
        }
        return tr_type(ctx, right);
      }
      if (!right) {
        return cbe_fail_unsupported(ctx, type, "composite type");
      }
      /* []T 切片（M2-1）：printer 渲染 clux_slice_<elem> typedef。 */
      return tr_type(ctx, right);
    }
    return cbe_fail_unsupported(ctx, type, "composite type");
  }
  default:
    return cbe_fail_unsupported(ctx, type, cbe_kind_desc(type));
  }
}

/* ---- 顶层类型声明验证（M2-2：struct/class 字段平铺 + tag union） ---- */

/* 字段验证：有名有型，类型走 tr_type 白名单（装饰器由宿主声明拒绝）。 */
static bool tr_field(cbe_ctx_t *ctx, node_t *field) {
  node_t *name = field_node_get_name(field);
  node_t *type = field_node_get_type(field);
  if (!name || !type) {
    return cbe_fail_unsupported(ctx, field, "field missing name or type");
  }
  if (field_node_get_decorator_count(field) > 0) {
    return cbe_fail_unsupported(ctx, field, "decorated field");
  }
  return tr_type(ctx, type);
}

/* 类型名注册（naming 表幂等）：缺 hash/缺失源位置由 naming 拒绝，
   走统一错误通道。与函数注册同一通道（D3 模块前缀协议）。export 槽
   非空时同名进导出表（M2-3 D5 导出传递性——export class 的字段/方法
   类型须整体可见，printer 渲 .h 段按表判可见性门禁）。 */
static bool
tr_register_type_name(cbe_ctx_t *ctx, node_t *name, node_t *export_slot) {
  char *name_text = loc_text_dup(ctx, name);
  if (!name_text) {
    return cbe_fail_unsupported(ctx, name, "type name missing source location");
  }
  string_t *symbol = cbe_naming_module_symbol(ctx, name_text);
  if (!symbol) {
    allocator_free(ctx->a, (void **)&name_text);
    return cbe_fail_unsupported(
        ctx, name, "type of unanchored module (missing module_hash)");
  }
  delete_string(&symbol);
  if (export_slot && !cbe_naming_mark_exported(ctx, name_text)) {
    allocator_free(ctx->a, (void **)&name_text);
    return false;
  }
  allocator_free(ctx->a, (void **)&name_text);
  return true;
}

/* 语句包装层公共门禁：装饰器拒绝（export 槽由调用点直取消费——M2-3
   导出登记在 tr_register_type_name，门禁不再传槽）、泛型拒绝。decl
   槽缺失走 kind 兜底报错。 */
static bool tr_decl_gate(cbe_ctx_t *ctx,
                         node_t *stmt,
                         node_t *decl,
                         size_t (*decorator_count)(node_t *),
                         const char *what) {
  if (!decl) {
    return cbe_fail_unsupported(ctx, stmt, cbe_kind_desc(stmt));
  }
  if (decorator_count(stmt) > 0) {
    return cbe_fail_unsupported(ctx, stmt, what);
  }
  return true;
}

/* 泛型类型声明模板原式判据（M2-7b 批 10）：与泛型函数同语义——
   solidify 已物化具体实例，模板原式零 C 足迹，双层（transform/printer
   pass1）同判据跳过。 */
bool tr_is_generic_type_decl(node_t *stmt) {
  switch (node_get_kind(stmt)) {
  case CLUX_NODE_STMT_STRUCT:
    return stmt_struct_node_get_struct_decl(stmt) &&
           struct_decl_node_get_generics(
               stmt_struct_node_get_struct_decl(stmt)) != NULL;
  case CLUX_NODE_STMT_CLASS:
    return stmt_class_node_get_class_decl(stmt) &&
           class_decl_node_get_generics(stmt_class_node_get_class_decl(stmt)) !=
               NULL;
  case CLUX_NODE_STMT_UNION:
    return stmt_union_node_get_union_decl(stmt) &&
           union_node_get_generics(stmt_union_node_get_union_decl(stmt)) !=
               NULL;
  default:
    return false;
  }
}

/* struct：非泛型、无装饰器；成员仅 FIELD（方法已全局化——method pass
   连壳摘除，出口树残留即防御性报错；嵌入/属性成员显式拒绝）。 */
bool tr_struct(cbe_ctx_t *ctx, node_t *stmt) {
  if (!tr_decl_gate(ctx,
                    stmt,
                    stmt_struct_node_get_struct_decl(stmt),
                    stmt_struct_node_get_decorator_count,
                    "decorated type declaration")) {
    return false;
  }
  node_t *decl = stmt_struct_node_get_struct_decl(stmt);
  node_t *name = struct_decl_node_get_name(decl);
  if (!name) {
    return cbe_fail_unsupported(ctx, stmt, "anonymous struct declaration");
  }
  if (struct_decl_node_get_generics(decl)) {
    return cbe_fail_unsupported(ctx, stmt, "generic type declaration");
  }
  if (!tr_register_type_name(ctx, name, stmt_struct_node_get_export(stmt))) {
    return false;
  }
  node_t *body = struct_decl_node_get_body(decl);
  if (!body) {
    return true; /* 零字段 struct：printer 占位渲染 */
  }
  vec_t *children = node_get_children(body);
  size_t count = vec_get_size(children);
  for (size_t i = 0; i < count; i++) {
    node_t *member = (node_t *)vec_get(children, i);
    switch (node_get_kind(member)) {
    case CLUX_NODE_FIELD:
      if (!tr_field(ctx, member)) {
        return false;
      }
      break;
    case CLUX_NODE_STMT_FUNC:
      return cbe_fail_unsupported(ctx, member, "struct method member");
    case CLUX_NODE_STMT_VAR:
      return cbe_fail_unsupported(ctx, member, "non-field struct member");
    case CLUX_NODE_STRUCT_EMBED:
      return cbe_fail_unsupported(ctx, member, "struct embed member");
    default:
      return cbe_fail_unsupported(ctx, member, cbe_kind_desc(member));
    }
  }
  return true;
}

/* class：同 struct（extends 拒绝——D4 方法/字段平铺无继承布局；
   成员经 CLASS_MEMBER 包装解壳，仅 FIELD 放行）。 */
bool tr_class(cbe_ctx_t *ctx, node_t *stmt) {
  if (!tr_decl_gate(ctx,
                    stmt,
                    stmt_class_node_get_class_decl(stmt),
                    stmt_class_node_get_decorator_count,
                    "decorated type declaration")) {
    return false;
  }
  node_t *decl = stmt_class_node_get_class_decl(stmt);
  node_t *name = class_decl_node_get_name(decl);
  if (!name) {
    return cbe_fail_unsupported(ctx, stmt, "anonymous class declaration");
  }
  if (class_decl_node_get_generics(decl)) {
    return cbe_fail_unsupported(ctx, stmt, "generic type declaration");
  }
  if (class_decl_node_get_extends(decl)) {
    return cbe_fail_unsupported(ctx, stmt, "class with extends clause");
  }
  if (!tr_register_type_name(ctx, name, stmt_class_node_get_export(stmt))) {
    return false;
  }
  node_t *body = class_decl_node_get_body(decl);
  if (!body) {
    return true; /* 零字段 class：同 struct 占位渲染 */
  }
  vec_t *children = node_get_children(body);
  size_t count = vec_get_size(children);
  for (size_t i = 0; i < count; i++) {
    node_t *wrapper = (node_t *)vec_get(children, i);
    if (node_get_kind(wrapper) != CLUX_NODE_CLASS_MEMBER) {
      return cbe_fail_unsupported(ctx, wrapper, cbe_kind_desc(wrapper));
    }
    node_t *member = class_member_node_get_member(wrapper);
    if (!member) {
      return cbe_fail_unsupported(ctx, wrapper, cbe_kind_desc(wrapper));
    }
    switch (node_get_kind(member)) {
    case CLUX_NODE_FIELD:
      if (!tr_field(ctx, member)) {
        return false;
      }
      break;
    case CLUX_NODE_STMT_FUNC:
      return cbe_fail_unsupported(ctx, member, "class method member");
    case CLUX_NODE_STMT_VAR:
      return cbe_fail_unsupported(ctx, member, "non-field class member");
    case CLUX_NODE_STRUCT_EMBED:
      return cbe_fail_unsupported(ctx, member, "struct embed member");
    default:
      return cbe_fail_unsupported(ctx, member, cbe_kind_desc(member));
    }
  }
  return true;
}

/* 类型别名（M2-7b）：type Name = T; 非 generic、无装饰器；rhs 走
   tr_type 白名单（含函数类型），printer 渲 typedef 行。 */
bool tr_type_alias(cbe_ctx_t *ctx, node_t *stmt) {
  node_t *name = stmt_type_node_get_name(stmt);
  node_t *value = stmt_type_node_get_value(stmt);
  if (!name || !value) {
    return cbe_fail_unsupported(ctx, stmt, "type alias missing name or value");
  }
  if (stmt_type_node_get_decorator_count(stmt) > 0) {
    return cbe_fail_unsupported(ctx, stmt, "decorated type alias");
  }
  if (stmt_type_node_get_generics(stmt)) {
    return cbe_fail_unsupported(ctx, stmt, "generic type alias");
  }
  if (!tr_register_type_name(ctx, name, stmt_type_node_get_export(stmt))) {
    return false;
  }
  return tr_type(ctx, value);
}

/* union：tag union（keyword `union`）与 cunion（keyword `cunion`，M2-7b
   批 5 放行——具名成员直接映射 C union）双形态放行；成员仅 FIELD，
   形态区分由 printer 按关键字渲染（tag union 带 tag 判别、cunion 裸
   union 布局）。 */
bool tr_union(cbe_ctx_t *ctx, node_t *stmt) {
  if (!tr_decl_gate(ctx,
                    stmt,
                    stmt_union_node_get_union_decl(stmt),
                    stmt_union_node_get_decorator_count,
                    "decorated type declaration")) {
    return false;
  }
  node_t *decl = stmt_union_node_get_union_decl(stmt);
  node_t *name = union_node_get_name(decl);
  if (!name) {
    return cbe_fail_unsupported(ctx, stmt, "anonymous union declaration");
  }
  if (union_node_get_generics(decl)) {
    return cbe_fail_unsupported(ctx, stmt, "generic type declaration");
  }
  if (!tr_register_type_name(ctx, name, stmt_union_node_get_export(stmt))) {
    return false;
  }
  node_t *body = union_node_get_body(decl);
  if (!body) {
    return true; /* 零变体：printer 渲染期拒绝（C union 至少一员） */
  }
  vec_t *children = node_get_children(body);
  size_t count = vec_get_size(children);
  for (size_t i = 0; i < count; i++) {
    node_t *field = (node_t *)vec_get(children, i);
    if (node_get_kind(field) != CLUX_NODE_FIELD) {
      return cbe_fail_unsupported(ctx, field, cbe_kind_desc(field));
    }
    if (!tr_field(ctx, field)) {
      return false;
    }
  }
  return true;
}

/* enum（M2-7b 批 4）：具名、显式整型 underlying、variant 有名、VALUE
   须数字字面量（C 枚举常量初始化器编译期常量）或缺省（枚举自动延续）。
   C 表示由 printer 定夺：typedef <underlying> <前缀名>; + 匿名 enum
   常量 <前缀名>_<Variant>——C 枚举底层型实现定义，显式 underlying 走
   整型 typedef 保值域契约（变量/字段用 typedef 名）。underlying 限
   整型标量白名单（bool 放行——C _Bool 兼容；str/浮点显式拒绝）。 */
bool tr_enum(cbe_ctx_t *ctx, node_t *stmt) {
  if (!tr_decl_gate(ctx,
                    stmt,
                    stmt_enum_node_get_enum_decl(stmt),
                    stmt_enum_node_get_decorator_count,
                    "decorated type declaration")) {
    return false;
  }
  node_t *decl = stmt_enum_node_get_enum_decl(stmt);
  node_t *name = enum_decl_node_get_name(decl);
  if (!name) {
    return cbe_fail_unsupported(ctx, stmt, "anonymous enum declaration");
  }
  node_t *underlying = enum_decl_node_get_underlying(decl);
  if (!underlying) {
    return cbe_fail_unsupported(ctx, stmt, "enum without underlying type");
  }
  static const char *const kIntTypes[] = {"i8",
                                          "u8",
                                          "i16",
                                          "u16",
                                          "i32",
                                          "u32",
                                          "i64",
                                          "u64",
                                          "isize",
                                          "usize",
                                          "bool"};
  bool is_int = false;
  for (size_t i = 0; i < sizeof(kIntTypes) / sizeof(kIntTypes[0]); i++) {
    if (loc_text_is(underlying, kIntTypes[i])) {
      is_int = true;
      break;
    }
  }
  if (!is_int) {
    return cbe_fail_unsupported(
        ctx, underlying, "enum with non-integer underlying type");
  }
  if (!tr_register_type_name(ctx, name, stmt_enum_node_get_export(stmt))) {
    return false;
  }
  node_t *body = enum_decl_node_get_body(decl);
  if (!body) {
    return cbe_fail_unsupported(ctx, stmt, "enum without variants");
  }
  size_t count = enum_variants_node_get_variant_count(body);
  if (count == 0) {
    return cbe_fail_unsupported(ctx, stmt, "enum without variants");
  }
  for (size_t i = 0; i < count; i++) {
    node_t *variant = enum_variants_node_get_variant(body, i);
    if (!variant || node_get_kind(variant) != CLUX_NODE_ENUM_VARIANT) {
      return cbe_fail_unsupported(ctx,
                                  variant ? variant : stmt,
                                  cbe_kind_desc(variant ? variant : stmt));
    }
    if (!enum_variant_node_get_name(variant)) {
      return cbe_fail_unsupported(ctx, variant, "enum variant without name");
    }
    node_t *value = enum_variant_node_get_value(variant);
    if (value && node_get_kind(value) != CLUX_NODE_LITERAL_NUMERIC) {
      return cbe_fail_unsupported(
          ctx, value, "enum variant with non-numeric value");
    }
  }
  return true;
}

/* bitfield（#520）：具名、底层限无符号整型（u8/u16/u32/u64，白皮书
   §10.2）、字段有名+数字宽度（宽度范围检查归 sema，与 enum variant
   值只查 numeric 同先例）、至少一字段。C 表示 = typedef struct
   { <underlying> <name>: <width>; } 定夺于 printer，与引擎 C 分仓
   布局逐位一致（§10.7，gcc/clang/MSVC 分仓同型）。 */
bool tr_bitfield(cbe_ctx_t *ctx, node_t *stmt) {
  node_t *decl = stmt_bitfield_node_get_bitfield_decl(stmt);
  if (!decl) {
    return cbe_fail_unsupported(ctx, stmt, cbe_kind_desc(stmt));
  }
  if (stmt_bitfield_node_get_decorator_count(stmt) > 0) {
    return cbe_fail_unsupported(ctx, stmt, "decorated bitfield declaration");
  }
  node_t *name = bitfield_decl_node_get_name(decl);
  if (!name) {
    return cbe_fail_unsupported(ctx, stmt, "anonymous bitfield declaration");
  }
  node_t *underlying = bitfield_decl_node_get_underlying(decl);
  if (!underlying) {
    return cbe_fail_unsupported(ctx, stmt, "bitfield without underlying type");
  }
  static const char *const kUIntTypes[] = {"u8", "u16", "u32", "u64"};
  bool is_uint = false;
  for (size_t i = 0; i < sizeof(kUIntTypes) / sizeof(kUIntTypes[0]); i++) {
    if (loc_text_is(underlying, kUIntTypes[i])) {
      is_uint = true;
      break;
    }
  }
  if (!is_uint) {
    return cbe_fail_unsupported(
        ctx, underlying, "bitfield with non-unsigned underlying type");
  }
  if (!tr_register_type_name(ctx, name, stmt_bitfield_node_get_export(stmt))) {
    return false;
  }
  node_t *body = bitfield_decl_node_get_body(decl);
  if (!body || node_get_kind(body) != CLUX_NODE_BITFIELD_FIELDS ||
      bitfield_fields_node_get_field_count(body) == 0) {
    return cbe_fail_unsupported(ctx, stmt, "bitfield without fields");
  }
  size_t count = bitfield_fields_node_get_field_count(body);
  for (size_t i = 0; i < count; i++) {
    node_t *field = bitfield_fields_node_get_field(body, i);
    if (!field || node_get_kind(field) != CLUX_NODE_BITFIELD_FIELD) {
      return cbe_fail_unsupported(
          ctx, field ? field : stmt, cbe_kind_desc(field ? field : stmt));
    }
    if (!bitfield_field_node_get_name(field)) {
      return cbe_fail_unsupported(ctx, field, "bitfield field without name");
    }
    node_t *width = bitfield_field_node_get_width(field);
    if (!width || node_get_kind(width) != CLUX_NODE_LITERAL_NUMERIC) {
      return cbe_fail_unsupported(
          ctx, field, "bitfield field without numeric width");
    }
  }
  return true;
}

/* transform_type.c——类型表达式验证（拆分自 transform.c，US202612100001
   delta-design D2）。算法语义详述见原 transform.c 头注释
   （transform_internal.h 转录），本文件为类型段搬移：M1 标量叶子 +
   *T 指针前缀放行；M2-1 增 []T 切片（左子缺失形态）；M2-2 增 ?T
   optional 前缀与顶层类型声明验证（struct/class 字段平铺、tag union
   变体按 tag 命名，cunion 显式拒绝）；[N]T 定长数组显式拒绝；未覆盖
   kind 显式报错，禁止静默跳过。 */
#include "cbe/transform_internal.h"
#include "parser/node_binary.h"
#include "parser/node_class_decl.h"
#include "parser/node_class_member.h"
#include "parser/node_field.h"
#include "parser/node_stmt_class.h"
#include "parser/node_stmt_struct.h"
#include "parser/node_stmt_union.h"
#include "parser/node_struct_decl.h"
#include "parser/node_union.h"

bool tr_type(cbe_ctx_t *ctx, node_t *type) {
  switch (node_get_kind(type)) {
  case CLUX_NODE_LITERAL_IDENTIFIER:
    return true; /* 标量/用户类型名，printer 负责标量映射与前缀消解 */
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
    return cbe_fail_unsupported(ctx, name, "类型名缺失源位置");
  }
  string_t *symbol = cbe_naming_module_symbol(ctx, name_text);
  if (!symbol) {
    allocator_free(ctx->a, (void **)&name_text);
    return cbe_fail_unsupported(
        ctx, name, "未锚定模块的类型（module_hash 缺失）");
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

/* union：tag union（keyword `union`）放行，cunion 显式拒绝（D4 表无
   C 表示行——具名成员复合理 C union 布局归后续批次，不静默放行）。 */
bool tr_union(cbe_ctx_t *ctx, node_t *stmt) {
  if (!tr_decl_gate(ctx,
                    stmt,
                    stmt_union_node_get_union_decl(stmt),
                    stmt_union_node_get_decorator_count,
                    "decorated type declaration")) {
    return false;
  }
  node_t *decl = stmt_union_node_get_union_decl(stmt);
  node_t *keyword = union_node_get_keyword(decl);
  if (keyword && loc_text_is(keyword, "cunion")) {
    return cbe_fail_unsupported(ctx, stmt, "cunion declaration");
  }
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

/* printer_type.c——类型渲染（拆分自 printer.c，US202612100001
   delta-design D4/D5/D8）。标量类型映射表、复合类型值表示 typedef 渲染
   期收集（slice 胖指针/?T optional）、指针类型、类型后接名字空格规则、
   顶层类型定义渲染（M2-2）。本文件形态（M2-2 扩展）：
   []T/?T 首遇注册 clux_slice_<elem>/clux_opt_<elem> typedef 到
   pr->typedefs（嵌套元素先注册保证依赖序），重复去重直出；?T 零开销
   判别按元素 C 表示是否为指针（渲染后尾 '*'——?str/?*T 零开销直出，
   非指针注册 struct{val,has} 双表示，D4 双表示由 printer 静态选定）；
   用户类型名经消解表换模块前缀名；类型定义渲到 pr->out（主流程切
   独立串，与 typedefs 收集隔离——字段嵌套 []T/?T 注册不得撕裂类型
   定义文本）。 */
#include "cbe/printer_internal.h"
#include "parser/node_binary.h"
#include "parser/node_class_decl.h"
#include "parser/node_class_member.h"
#include "parser/node_field.h"
#include "parser/node_stmt_class.h"
#include "parser/node_stmt_struct.h"
#include "parser/node_stmt_union.h"
#include "parser/node_struct_decl.h"
#include "parser/node_union.h"
#include <string.h>

/* ---- 标量类型映射（D4） ---- */

static const struct {
  const char *clux;
  const char *c;
} PR_MAP[] = {
    {"i8", "int8_t"},
    {"u8", "uint8_t"},
    {"i16", "int16_t"},
    {"u16", "uint16_t"},
    {"i32", "int32_t"},
    {"u32", "uint32_t"},
    {"i64", "int64_t"},
    {"u64", "uint64_t"},
    {"f32", "float"},
    {"f64", "double"},
    {"isize", "ptrdiff_t"}, /* provisional，M2 conformance
                                                   校正 */
    {"usize", "size_t"},
    {"bool", "bool"},
    {"str", "const char *"}, /* 星号贴类型（零长约定），D4 */
};

bool pr_type(pr_t *pr, node_t *type);

/* ---- .h 段用户类型可见性门禁（M2-3 D5） ---- */

/* in_header 渲染的用户类型引用须导出（transform 期导出表登记）：
   .h 中引用 .c 内部类型会产不可编译头文件，显式报错不静默兜底。
   调用点保证 transform 已注册该名（entry 命中路径）。 */
static bool pr_header_type_visible(pr_t *pr, node_t *type) {
  if (!pr->in_header) {
    return true;
  }
  const location_t *loc = node_get_location(type);
  if (!loc_valid(loc)) {
    return cbe_fail_unsupported(pr->ctx, type, "缺失源位置的标记");
  }
  size_t len = (size_t)(loc->end.offset - loc->begin.offset);
  char *key = (char *)allocator_alloc(pr->ctx->a, len + 1);
  if (!key) {
    return false;
  }
  memcpy(key, loc->begin.offset, len);
  key[len] = '\0';
  bool visible = cbe_naming_is_exported(pr->ctx, key);
  allocator_free(pr->ctx->a, (void **)&key);
  if (!visible) {
    return cbe_fail_unsupported(
        pr->ctx, type, "exported declaration references non-exported type");
  }
  return true;
}

/* ---- 共享：mangle 组装 + typedef 注册 ---- */

/* 源码区间原文追加到任意 string（mangle 名组装用；location 无效
   返回 false，错误报文由调用方落）。 */
static bool pr_append_loc_text(string_t *out, node_t *node) {
  const location_t *loc = node_get_location(node);
  if (!loc_valid(loc)) {
    return false;
  }
  string_append(
      out, loc->begin.offset, (size_t)(loc->end.offset - loc->begin.offset));
  return true;
}

/* 已注册 typedef mangle 名查重（typedef_names 表线性扫描）。 */
static bool pr_typedef_known(pr_t *pr, const char *name) {
  for (size_t i = 0; i < vec_get_size(pr->typedef_names); i++) {
    if (strcmp(string_get_data((string_t *)vec_get(pr->typedef_names, i)),
               name) == 0) {
      return true;
    }
  }
  return false;
}

/* 元素 mangle（slice/opt 嵌套入名用）：内置标量（PR_MAP）用 clux 名
   原样入名；[]T/[]str 等切片递归 clux_slice_<...>；?T 递归
   clux_opt_<...>；用户类型名经消解表换模块前缀名（M2-2），未消解
   显式报错不静默。 */
static bool pr_elem_mangle(pr_t *pr, node_t *elem, string_t *mangle) {
  if (node_get_kind(elem) == CLUX_NODE_EXPR_BINARY) {
    node_t *left = binary_node_get_left(elem);
    node_t *right = binary_node_get_right(elem);
    node_t *symbol = binary_node_get_symbol(elem);
    if (!left && right && symbol && pr_loc_is_brackets(symbol)) {
      string_append_cstr(mangle, "clux_slice_");
      return pr_elem_mangle(pr, right, mangle);
    }
    if (!left && right && symbol && pr_loc_is(symbol, "?")) {
      string_append_cstr(mangle, "clux_opt_");
      return pr_elem_mangle(pr, right, mangle);
    }
    return cbe_fail_unsupported(pr->ctx, elem, "slice 元素复合类型");
  }
  if (node_get_kind(elem) == CLUX_NODE_LITERAL_IDENTIFIER) {
    for (size_t i = 0; i < sizeof(PR_MAP) / sizeof(PR_MAP[0]); i++) {
      if (pr_loc_is(elem, PR_MAP[i].clux)) {
        return pr_append_loc_text(mangle, elem);
      }
    }
    /* 非内置标量：用户类型元素经消解表换模块前缀名（M2-2）。 */
    cbe_name_entry_t *entry = pr_lookup_loc(pr->ctx, elem);
    if (!entry) {
      return cbe_fail_unsupported(pr->ctx, elem, "非内置标量的 slice 元素类型");
    }
    return string_append_cstr(mangle, string_get_data(entry->c_symbol)) !=
           (size_t)-1;
  }
  return cbe_fail_unsupported(pr->ctx, elem, "slice 元素类型");
}

/* ---- slice 胖指针 typedef（D4：struct { const T* ptr; size_t len; }） ---- */

/* []T 渲染 clux_slice_<elem> typedef 名：首次遇到注册 typedef 文本到
   pr->typedefs（.h 组装期前插；嵌套元素先注册保证依赖序），重复遇到
   去重直出。 */
static bool pr_slice_type(pr_t *pr, node_t *elem) {
  string_t *mangle = create_string(pr->ctx->a);
  if (!mangle) {
    return false;
  }
  /* 本层名 = clux_ + 元素名（元素自身是 slice 时其名已含前缀，
     [][]i32→clux_slice_clux_slice_i32）。 */
  string_append_cstr(mangle, "clux_slice_");
  bool ok = pr_elem_mangle(pr, elem, mangle);
  if (ok && pr_typedef_known(pr, string_get_data(mangle))) {
    ok = string_append_cstr(pr->out, string_get_data(mangle)) != (size_t)-1;
    delete_string(&mangle);
    return ok;
  }
  if (ok) {
    /* 元素 C 型渲到临时串（嵌套 slice/opt 递归注册先行保证依赖序）。 */
    string_t *elem_c = create_string(pr->ctx->a);
    ok = elem_c != NULL;
    if (ok) {
      pr_t sub = {
          pr->ctx, elem_c, 0, pr->typedefs, pr->typedef_names, pr->in_header};
      ok = pr_type(&sub, elem);
      if (ok) {
        /* D4：const T* ptr。元素为指针类型（尾 '*'）时 const 修饰元素
           本身须置于星后——[]str→const char *const *（保住元素指针层；
           直接前缀 const 只会修饰最终 char，丢一层指针维度）；非指针
           元素 const 前缀不变。 */
        string_t *td = pr->typedefs;
        const char *ctext = string_get_data(elem_c);
        size_t csize = string_get_size(elem_c);
        string_append_cstr(td, "typedef struct ");
        string_append_cstr(td, string_get_data(mangle));
        string_append_cstr(td, " {\n  ");
        if (csize > 0 && ctext[csize - 1] == '*') {
          string_append(td, ctext, csize);
          string_append_cstr(td, "const *");
        } else {
          if (!(csize >= 6 && strncmp(ctext, "const ", 6) == 0)) {
            string_append_cstr(td, "const ");
          }
          string_append(td, ctext, csize);
          string_append_cstr(td, " *");
        }
        string_append_cstr(td, "ptr;\n  size_t len;\n} ");
        string_append_cstr(td, string_get_data(mangle));
        string_append_cstr(td, ";\n\n");
      }
      delete_string(&elem_c);
    }
  }
  if (ok) {
    /* 名归 typedef_names 表持有（cbe_printer 收尾统一释放）。 */
    vec_push(pr->typedef_names, mangle);
    ok = string_append_cstr(pr->out, string_get_data(mangle)) != (size_t)-1;
  } else {
    delete_string(&mangle);
  }
  return ok;
}

/* ---- ?T optional（M2-2，D4 双表示静态选定） ---- */

/* ?T 渲染：元素渲到临时串——尾 '*' 为指针表示，零开销判别直出
   （?str→const char *、?*T→T *），不产 typedef；非指针表示注册
   clux_opt_<elem> 值 typedef（struct { T val; bool has; }），
   重复去重直出。 */
static bool pr_optional_type(pr_t *pr, node_t *elem) {
  string_t *elem_c = create_string(pr->ctx->a);
  if (!elem_c) {
    return false;
  }
  pr_t sub = {
      pr->ctx, elem_c, 0, pr->typedefs, pr->typedef_names, pr->in_header};
  bool ok = pr_type(&sub, elem);
  if (ok) {
    size_t csize = string_get_size(elem_c);
    const char *ctext = string_get_data(elem_c);
    if (csize > 0 && ctext[csize - 1] == '*') {
      /* 零开销：指针 NULL 判别，元素 C 表示原样直出。 */
      ok = string_append(pr->out, ctext, csize) != (size_t)-1;
      delete_string(&elem_c);
      return ok;
    }
  }
  string_t *mangle = create_string(pr->ctx->a);
  if (!mangle) {
    ok = false;
  }
  if (ok) {
    string_append_cstr(mangle, "clux_opt_");
    ok = pr_elem_mangle(pr, elem, mangle);
  }
  if (ok && pr_typedef_known(pr, string_get_data(mangle))) {
    ok = string_append_cstr(pr->out, string_get_data(mangle)) != (size_t)-1;
    delete_string(&mangle);
    delete_string(&elem_c);
    return ok;
  }
  if (ok) {
    string_t *td = pr->typedefs;
    const char *ctext = string_get_data(elem_c);
    size_t csize = string_get_size(elem_c);
    string_append_cstr(td, "typedef struct ");
    string_append_cstr(td, string_get_data(mangle));
    string_append_cstr(td, " {\n  ");
    string_append(td, ctext, csize);
    string_append_cstr(td, " val;\n  bool has;\n} ");
    string_append_cstr(td, string_get_data(mangle));
    string_append_cstr(td, ";\n\n");
  }
  if (ok) {
    vec_push(pr->typedef_names, mangle);
    ok = string_append_cstr(pr->out, string_get_data(mangle)) != (size_t)-1;
  } else if (mangle) {
    delete_string(&mangle);
  }
  delete_string(&elem_c);
  return ok;
}

/* 指针类型：子类型渲染后追加重定向星号——子类型已带尾星（str 双星）
   直接贴，否则加空格（int32_t *、const char **）。 */
static bool pr_pointer_type(pr_t *pr, node_t *right) {
  size_t before = string_get_size(pr->out);
  if (!pr_type(pr, right)) {
    return false;
  }
  size_t after = string_get_size(pr->out);
  if (after > before && string_get(pr->out, after - 1) == '*') {
    string_push(pr->out, '*');
  } else {
    string_append_cstr(pr->out, " *");
  }
  return true;
}

bool pr_type(pr_t *pr, node_t *type) {
  switch (node_get_kind(type)) {
  case CLUX_NODE_LITERAL_IDENTIFIER: {
    for (size_t i = 0; i < sizeof(PR_MAP) / sizeof(PR_MAP[0]); i++) {
      if (pr_loc_is(type, PR_MAP[i].clux)) {
        pr_out_str(pr, PR_MAP[i].c);
        return true;
      }
    }
    /* 非内置标量（用户类型名，M2-2）：经消解表换模块前缀名，未命中
       原文放行（transform 未覆盖形态交上层收口）；.h 段（M2-3）导出
       声明不得引用非导出类型——entry 命中查导出表，miss 同错（导出
       必注册，未注册 = 非本模块顶层导出类型）。 */
    cbe_name_entry_t *entry = pr_lookup_loc(pr->ctx, type);
    if (entry) {
      return pr_header_type_visible(pr, type) &&
             pr_out_str(pr, string_get_data(entry->c_symbol));
    }
    if (pr->in_header) {
      return cbe_fail_unsupported(
          pr->ctx, type, "exported declaration references non-exported type");
    }
    return pr_append_loc(pr, type);
  }
  case CLUX_NODE_EXPR_BINARY: {
    /* 前缀类型形态（transform 已固化左子缺失形态）：*T 指针、
       ?T optional、[]T 切片。 */
    node_t *left = binary_node_get_left(type);
    node_t *right = binary_node_get_right(type);
    node_t *symbol = binary_node_get_symbol(type);
    if (!left && right && pr_loc_is(symbol, "*")) {
      return pr_pointer_type(pr, right);
    }
    if (!left && right && symbol && pr_loc_is(symbol, "?")) {
      return pr_optional_type(pr, right);
    }
    if (!left && right && symbol && pr_loc_is_brackets(symbol)) {
      return pr_slice_type(pr, right);
    }
    return cbe_fail_unsupported(pr->ctx, type, "复合类型");
  }
  default:
    return cbe_fail_unsupported(pr->ctx, type, cbe_kind_desc(type));
  }
}

/* 类型后接名字的空格规则：尾星直接贴名（const char *s），否则空格。 */
bool pr_type_then_name(pr_t *pr, node_t *type, node_t *name) {
  size_t before = string_get_size(pr->out);
  if (!pr_type(pr, type)) {
    return false;
  }
  size_t after = string_get_size(pr->out);
  if (after == before || string_get(pr->out, after - 1) != '*') {
    string_push(pr->out, ' ');
  }
  return pr_append_loc(pr, name);
}

/* ---- 顶层类型定义渲染（M2-2：struct/class 字段平铺 + tag union） ---- */

/* 类型定义名：经消解表换模块前缀名（transform 注册协议）；未注册
   显式报错（transform 已注册全部顶层类型名，未命中=内部不一致）。 */
static bool pr_append_type_symbol(pr_t *pr, node_t *name) {
  cbe_name_entry_t *entry = pr_lookup_loc(pr->ctx, name);
  if (!entry) {
    return cbe_fail_unsupported(pr->ctx, name, "unresolved type name");
  }
  return pr_out_str(pr, string_get_data(entry->c_symbol));
}

/* 字段体渲染：类型后接名字（尾星贴名），行尾分号换行。缩进由调用方
   前插（struct 字段两格 / union 变体四格）。 */
static bool pr_append_field_body(pr_t *pr, node_t *field) {
  return pr_type_then_name(
             pr, field_node_get_type(field), field_node_get_name(field)) &&
         pr_out_str(pr, ";\n");
}

/* struct 字段渲染：两格缩进。 */
static bool pr_append_field(pr_t *pr, node_t *field) {
  return pr_out_str(pr, "  ") && pr_append_field_body(pr, field);
}

/* struct/class 定义：typedef struct <前缀名> { 字段平铺 } <前缀名>；
   方法已全局化不进结构（method/classflat pass，出口树只剩 FIELD，
   残留形态防御性报错）。零字段占位渲染（C 空结构体非法）。 */
static bool pr_struct_def(pr_t *pr, node_t *stmt, bool is_class) {
  node_t *decl = is_class ? stmt_class_node_get_class_decl(stmt)
                          : stmt_struct_node_get_struct_decl(stmt);
  if (!decl) {
    return cbe_fail_unsupported(pr->ctx, stmt, cbe_kind_desc(stmt));
  }
  node_t *name = is_class ? class_decl_node_get_name(decl)
                          : struct_decl_node_get_name(decl);
  if (!name) {
    return cbe_fail_unsupported(pr->ctx, stmt, "anonymous type declaration");
  }
  if (!pr_out_str(pr, "typedef struct ") || !pr_append_type_symbol(pr, name) ||
      !pr_out_str(pr, " {\n")) {
    return false;
  }
  node_t *body = is_class ? class_decl_node_get_body(decl)
                          : struct_decl_node_get_body(decl);
  size_t fields = 0;
  if (body) {
    vec_t *children = node_get_children(body);
    size_t count = vec_get_size(children);
    for (size_t i = 0; i < count; i++) {
      node_t *member = (node_t *)vec_get(children, i);
      if (is_class) {
        /* class 成员经 CLASS_MEMBER 包装解壳（仅 FIELD 放行）。 */
        if (node_get_kind(member) != CLUX_NODE_CLASS_MEMBER) {
          return cbe_fail_unsupported(pr->ctx, member, cbe_kind_desc(member));
        }
        member = class_member_node_get_member(member);
        if (!member) {
          return cbe_fail_unsupported(pr->ctx, member, cbe_kind_desc(member));
        }
      }
      if (node_get_kind(member) != CLUX_NODE_FIELD) {
        return cbe_fail_unsupported(pr->ctx, member, cbe_kind_desc(member));
      }
      if (!pr_append_field(pr, member)) {
        return false;
      }
      fields++;
    }
  }
  if (fields == 0) {
    /* 零字段占位（C 空结构体非法）。 */
    if (!pr_out_str(pr, "  char _clux_placeholder;\n")) {
      return false;
    }
  }
  return pr_out_str(pr, "} ") && pr_append_type_symbol(pr, name) &&
         pr_out_str(pr, ";\n\n");
}

/* tag union 定义：typedef struct <前缀名> { uint32_t tag; union {
   变体按 tag 命名 } as; } <前缀名>；tag_t 用 uint32_t 直写（cluxrt
   M2-5 定稿后切换）。零变体渲染期拒绝（C union 至少一员）。 */
static bool pr_union_def(pr_t *pr, node_t *stmt) {
  node_t *decl = stmt_union_node_get_union_decl(stmt);
  if (!decl) {
    return cbe_fail_unsupported(pr->ctx, stmt, cbe_kind_desc(stmt));
  }
  node_t *name = union_node_get_name(decl);
  if (!name) {
    return cbe_fail_unsupported(pr->ctx, stmt, "anonymous type declaration");
  }
  node_t *body = union_node_get_body(decl);
  vec_t *children = body ? node_get_children(body) : NULL;
  size_t count = children ? vec_get_size(children) : 0;
  if (count == 0) {
    return cbe_fail_unsupported(pr->ctx, stmt, "tag union without variants");
  }
  if (!pr_out_str(pr, "typedef struct ") || !pr_append_type_symbol(pr, name) ||
      !pr_out_str(pr, " {\n  uint32_t tag;\n  union {\n")) {
    return false;
  }
  for (size_t i = 0; i < count; i++) {
    node_t *field = (node_t *)vec_get(children, i);
    if (node_get_kind(field) != CLUX_NODE_FIELD) {
      return cbe_fail_unsupported(pr->ctx, field, cbe_kind_desc(field));
    }
    if (!pr_out_str(pr, "    ") || !pr_append_field_body(pr, field)) {
      return false;
    }
  }
  return pr_out_str(pr, "  } as;\n} ") && pr_append_type_symbol(pr, name) &&
         pr_out_str(pr, ";\n\n");
}

bool pr_type_def(pr_t *pr, node_t *stmt) {
  switch (node_get_kind(stmt)) {
  case CLUX_NODE_STMT_STRUCT:
    return pr_struct_def(pr, stmt, false);
  case CLUX_NODE_STMT_CLASS:
    return pr_struct_def(pr, stmt, true);
  case CLUX_NODE_STMT_UNION:
    return pr_union_def(pr, stmt);
  default:
    return cbe_fail_unsupported(pr->ctx, stmt, cbe_kind_desc(stmt));
  }
}

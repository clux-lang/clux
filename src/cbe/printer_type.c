/* printer_type.c——类型渲染（拆分自 printer.c，US202612100001
   delta-design D4/D5/D8）。标量类型映射表、slice 胖指针 typedef 渲染
   期收集、指针类型、类型后接名字空格规则。算法语义详述见原 printer.c
   头注释（printer_internal.h 转录），本文件为类型段搬移：
   []T 首遇注册 clux_slice_<elem> typedef 到 pr->typedefs（嵌套元素
   先注册保证依赖序），重复去重直出；未映射用户类型名原文放行
   （M2-2 复合类型收敛）。 */
#include "cbe/printer_internal.h"
#include "parser/node_binary.h"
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

/* ---- slice 胖指针 typedef（D4：struct { const T* ptr; size_t len; }） ---- */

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

/* slice 元素 mangle：内置标量（PR_MAP）用 clux 名原样入名，嵌套
   slice 递归 clux_slice_<...>（[][]i32→clux_slice_clux_slice_i32）；
   用户类型/指针元素 M2-2 收敛，显式报错不静默。 */
static bool pr_slice_elem_mangle(pr_t *pr, node_t *elem, string_t *mangle) {
  if (node_get_kind(elem) == CLUX_NODE_EXPR_BINARY) {
    node_t *left = binary_node_get_left(elem);
    node_t *right = binary_node_get_right(elem);
    node_t *symbol = binary_node_get_symbol(elem);
    if (!left && right && symbol && pr_loc_is_brackets(symbol)) {
      string_append_cstr(mangle, "clux_slice_");
      return pr_slice_elem_mangle(pr, right, mangle);
    }
    return cbe_fail_unsupported(pr->ctx, elem, "slice 元素复合类型");
  }
  if (node_get_kind(elem) == CLUX_NODE_LITERAL_IDENTIFIER) {
    for (size_t i = 0; i < sizeof(PR_MAP) / sizeof(PR_MAP[0]); i++) {
      if (pr_loc_is(elem, PR_MAP[i].clux)) {
        return pr_append_loc_text(mangle, elem);
      }
    }
    return cbe_fail_unsupported(pr->ctx, elem, "非内置标量的 slice 元素类型");
  }
  return cbe_fail_unsupported(pr->ctx, elem, "slice 元素类型");
}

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
  bool ok = pr_slice_elem_mangle(pr, elem, mangle);
  bool known = false;
  if (ok) {
    for (size_t i = 0; i < vec_get_size(pr->slice_names); i++) {
      if (strcmp(string_get_data((string_t *)vec_get(pr->slice_names, i)),
                 string_get_data(mangle)) == 0) {
        known = true; /* 已注册：直接输出名 */
        break;
      }
    }
  }
  bool pushed = false;
  if (ok && !known) {
    /* 元素 C 型渲到临时串（嵌套 slice 递归注册先行保证依赖序）。 */
    string_t *elem_c = create_string(pr->ctx->a);
    ok = elem_c != NULL;
    if (ok) {
      pr_t sub = {pr->ctx, elem_c, 0, pr->typedefs, pr->slice_names};
      ok = pr_type(&sub, elem);
      if (ok) {
        /* D4：const T* ptr——元素已带 const（str→const char *）不
           重复，已带尾星直接贴 ptr，否则 " *" 分隔。 */
        string_t *td = pr->typedefs;
        const char *ctext = string_get_data(elem_c);
        size_t csize = string_get_size(elem_c);
        string_append_cstr(td, "typedef struct ");
        string_append_cstr(td, string_get_data(mangle));
        string_append_cstr(td, " {\n  ");
        if (!(csize >= 6 && strncmp(ctext, "const ", 6) == 0)) {
          string_append_cstr(td, "const ");
        }
        string_append(td, ctext, csize);
        if (!(csize > 0 && ctext[csize - 1] == '*')) {
          string_append_cstr(td, " *");
        }
        string_append_cstr(td, "ptr;\n  size_t len;\n} ");
        string_append_cstr(td, string_get_data(mangle));
        string_append_cstr(td, ";\n\n");
      }
      delete_string(&elem_c);
    }
    if (ok) {
      /* 名归 slice_names 表持有（cbe_printer 收尾统一释放）。 */
      vec_push(pr->slice_names, mangle);
      pushed = true;
    }
  }
  if (ok) {
    ok = string_append_cstr(pr->out, string_get_data(mangle)) != (size_t)-1;
  }
  if (!pushed) {
    delete_string(&mangle);
  }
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
    /* 非内置标量（用户类型名）原文放行，M2 复合类型落地收敛。 */
    return pr_append_loc(pr, type);
  }
  case CLUX_NODE_EXPR_BINARY: {
    /* *T 指针前缀与 []T 切片（transform 已固化左子缺失形态）。 */
    node_t *left = binary_node_get_left(type);
    node_t *right = binary_node_get_right(type);
    node_t *symbol = binary_node_get_symbol(type);
    if (!left && right && pr_loc_is(symbol, "*")) {
      return pr_pointer_type(pr, right);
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

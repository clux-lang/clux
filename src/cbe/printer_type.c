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
   定义文本）。const/volatile 修饰前缀（M2-7b 批 17）渲 <qualifier>
   <elem>（*const T 产出 const <T> *），mangle 入名 const_/volatile_，
   修饰指针本身（const *T）双层同判据显式拒绝。#some/#none optional
   构造（M2-7b 批 18）经 pr_optional_construct：零开销直渲值/NULL，
   非零开销注册 clux_opt_<elem> 后渲 C11 复合字面量（pr_opt_register
   与类型通道共用注册）。 */
#include "cbe/printer_internal.h"
#include "parser/node_binary.h"
#include "parser/node_bitfield_decl.h"
#include "parser/node_bitfield_field.h"
#include "parser/node_class_decl.h"
#include "parser/node_class_member.h"
#include "parser/node_enum_decl.h"
#include "parser/node_enum_variant.h"
#include "parser/node_field.h"
#include "parser/node_func_param.h"
#include "parser/node_func_type.h"
#include "parser/node_stmt_bitfield.h"
#include "parser/node_stmt_class.h"
#include "parser/node_stmt_enum.h"
#include "parser/node_stmt_type.h"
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
    return cbe_fail_unsupported(pr->ctx, type, "token missing source location");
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
    if (left && right && symbol && pr_loc_is_brackets(symbol) &&
        node_get_kind(left) == CLUX_NODE_LITERAL_NUMERIC) {
      /* [N]T 定长数组（M2-7b）：嵌套入名 clux_arr_<N>_<...>。 */
      string_append_cstr(mangle, "clux_arr_");
      if (!pr_append_loc_text(mangle, left)) {
        return false;
      }
      string_push(mangle, '_');
      return pr_elem_mangle(pr, right, mangle);
    }
    if (!left && right && symbol && pr_loc_is(symbol, "?")) {
      string_append_cstr(mangle, "clux_opt_");
      return pr_elem_mangle(pr, right, mangle);
    }
    if (!left && right && symbol && pr_loc_is(symbol, "*")) {
      /* 前缀 *T 指针（closure.c 合成 $callee 签名的 env 首参）：
         ptr_ 前缀入名（mangle 须为合法 C 标识符）。 */
      string_append_cstr(mangle, "ptr_");
      return pr_elem_mangle(pr, right, mangle);
    }
    if (!left && right && symbol &&
        (pr_loc_is(symbol, "const") || pr_loc_is(symbol, "volatile"))) {
      /* const/volatile 修饰前缀（M2-7b 批 17）：[]const u8 等嵌套元素
         形态入名限定词段，const_/volatile_ 合法标识符前缀。 */
      string_append_cstr(mangle,
                         pr_loc_is(symbol, "const") ? "const_" : "volatile_");
      return pr_elem_mangle(pr, right, mangle);
    }
    return cbe_fail_unsupported(pr->ctx, elem, "composite slice element type");
  }
  if (node_get_kind(elem) == CLUX_NODE_LITERAL_IDENTIFIER) {
    for (size_t i = 0; i < sizeof(PR_MAP) / sizeof(PR_MAP[0]); i++) {
      if (pr_loc_is(elem, PR_MAP[i].clux)) {
        return pr_append_loc_text(mangle, elem);
      }
    }
    /* void（函数类型返回槽字面标识符形态）：clux 名与 C 名同形，
       直接入名（M2-7b 批 11——clux_fn_ mangle 通道 ret void 命中）。 */
    if (pr_loc_is(elem, "void")) {
      return string_append_cstr(mangle, "void") != (size_t)-1;
    }
    /* 非内置标量：用户类型元素经消解表换模块前缀名（M2-2）。 */
    cbe_name_entry_t *entry = pr_lookup_loc(pr->ctx, elem);
    if (!entry) {
      return cbe_fail_unsupported(
          pr->ctx, elem, "slice element type of non-builtin scalar");
    }
    return string_append_cstr(mangle, string_get_data(entry->c_symbol)) !=
           (size_t)-1;
  }
  if (node_get_kind(elem) == CLUX_NODE_EXPR_FUNC_TYPE) {
    /* 函数类型（M2-7b）：嵌套入名 clux_fn_<ret>[_<p1>...]，
       ret NULL=void。 */
    string_append_cstr(mangle, "clux_fn_");
    node_t *ret = func_type_node_get_return(elem);
    if (ret) {
      if (!pr_elem_mangle(pr, ret, mangle)) {
        return false;
      }
    } else {
      string_append_cstr(mangle, "void");
    }
    node_t *params = func_type_node_get_params(elem);
    if (params) {
      vec_t *children = node_get_children(params);
      size_t count = vec_get_size(children);
      for (size_t i = 0; i < count; i++) {
        /* 双形态：裸类型表达式 / closure.c 合成的 FUNC_PARAM 包装
           （transform_type.c 同款解包）。 */
        node_t *child = (node_t *)vec_get(children, i);
        if (node_get_kind(child) == CLUX_NODE_FUNC_PARAM) {
          child = func_param_node_get_type(child);
        }
        if (!child) {
          return cbe_fail_unsupported(pr->ctx,
                                      (node_t *)vec_get(children, i),
                                      "function type parameter without type");
        }
        string_push(mangle, '_');
        if (!pr_elem_mangle(pr, child, mangle)) {
          return false;
        }
      }
    }
    return true;
  }
  return cbe_fail_unsupported(pr->ctx, elem, "slice element type");
}

/* ---- slice 胖指针 typedef（D4 修订：struct { T* ptr; size_t len; }） ---- */

/* []T 渲染 clux_slice_<elem> typedef 名：首次遇到注册 typedef 文本到
   pr->typedefs（.h 组装期前插；嵌套元素先注册保证依赖序），重复遇到
   去重直出。M2-7b 批 15 去 static 升格：printer_expr.c 切片复合字面量
   渲染复用（元素类型 leaf → typedef 名）。 */
bool pr_slice_type(pr_t *pr, node_t *elem) {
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
      pr_t sub = {pr->ctx,
                  elem_c,
                  0,
                  pr->typedefs,
                  pr->typedefs_c,
                  pr->typedef_names,
                  pr->in_header,
                  pr->locals,
                  pr->void_params};
      ok = pr_type(&sub, elem);
      if (ok) {
        /* D4 修订（M2-7b 批 32，2026-12-12 裁决去统一 const）：ptr =
           元素 C 型直接加 *，const 由元素类型自带——[]i32→int32_t *ptr
           （slice 是可写借用视图，blanket const 让 __index__ 返回
           &ptr[...] 触发 discards-qualifiers）；[]const i32→
           const int32_t *ptr；[]str→const char **ptr。 */
        string_t *td = pr->in_header ? pr->typedefs : pr->typedefs_c;
        const char *ctext = string_get_data(elem_c);
        size_t csize = string_get_size(elem_c);
        string_append_cstr(td, "typedef struct ");
        string_append_cstr(td, string_get_data(mangle));
        string_append_cstr(td, " {\n  ");
        string_append(td, ctext, csize);
        /* 元素 C 型尾已 '*'（如 str=const char *）不再补空格，
           避免 "* *" 形态。 */
        string_append_cstr(td,
                           csize > 0 && ctext[csize - 1] == '*' ? "*" : " *");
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

/* ---- [N]T 定长数组 typedef（M2-7b 批 22：struct 包裹值语义） ---- */

/* [N]T 渲染 clux_arr_<N>_<elem> typedef 名。M2-7b 批 22：clux 数组是
   值类型（传递即 copy），直译 C 数组在传参处退化为指针丢长度，改为
   struct 包一层——typedef struct <mangle> { <elem> data[<N>]; }
   <mangle>;。struct 赋值=元素级 copy、传参不退化，语义等价；构造
   初始化器 {1,2} 靠 C 聚合扁平化天然落入 data 成员，var 初始化器
   渲染保持 AST 原样。首遇注册 typedef 文本到 pr->typedefs（同 slice
   通道——首遇注册/去重/typedef_names 持有），重复遇到去重直出。
   N 为数字字面量（transform 已收口），原文入名与长度槽。 */
static bool pr_array_type(pr_t *pr, node_t *len, node_t *elem) {
  string_t *mangle = create_string(pr->ctx->a);
  string_t *len_text = create_string(pr->ctx->a);
  if (!mangle || !len_text) {
    delete_string(&mangle);
    delete_string(&len_text);
    return false;
  }
  bool ok = pr_append_loc_text(len_text, len);
  if (ok) {
    string_append_cstr(mangle, "clux_arr_");
    string_append(mangle, string_get_data(len_text), string_get_size(len_text));
    string_push(mangle, '_');
    ok = pr_elem_mangle(pr, elem, mangle);
  }
  if (ok && pr_typedef_known(pr, string_get_data(mangle))) {
    ok = string_append_cstr(pr->out, string_get_data(mangle)) != (size_t)-1;
    delete_string(&mangle);
    delete_string(&len_text);
    return ok;
  }
  if (ok) {
    string_t *elem_c = create_string(pr->ctx->a);
    ok = elem_c != NULL;
    if (ok) {
      pr_t sub = {pr->ctx,
                  elem_c,
                  0,
                  pr->typedefs,
                  pr->typedefs_c,
                  pr->typedef_names,
                  pr->in_header,
                  pr->locals,
                  pr->void_params};
      ok = pr_type(&sub, elem);
      if (ok) {
        string_t *td = pr->in_header ? pr->typedefs : pr->typedefs_c;
        string_append_cstr(td, "typedef struct ");
        string_append_cstr(td, string_get_data(mangle));
        string_append_cstr(td, " {\n  ");
        string_append(td, string_get_data(elem_c), string_get_size(elem_c));
        string_append_cstr(td, " data[");
        string_append(td, string_get_data(len_text), string_get_size(len_text));
        string_append_cstr(td, "];\n} ");
        string_append_cstr(td, string_get_data(mangle));
        string_append_cstr(td, ";\n\n");
      }
      delete_string(&elem_c);
    }
  }
  if (ok) {
    vec_push(pr->typedef_names, mangle);
    ok = string_append_cstr(pr->out, string_get_data(mangle)) != (size_t)-1;
  } else {
    delete_string(&mangle);
  }
  delete_string(&len_text);
  return ok;
}

/* ---- 函数类型 typedef（M2-7b：typedef <ret> (*name)(<params>);） ---- */

/* func(i32) -> i32 渲 clux_fn_<ret>_<p1>_<...> typedef 名（同 slice
   通道——首遇注册/去重/typedef_names 持有）；ret NULL=void，零参渲
   (void)（C 空参列表=未定形参，须显式 void）。 */
static bool pr_func_type(pr_t *pr, node_t *type) {
  string_t *mangle = create_string(pr->ctx->a);
  if (!mangle) {
    return false;
  }
  bool ok = pr_elem_mangle(pr, type, mangle);
  if (ok && pr_typedef_known(pr, string_get_data(mangle))) {
    ok = string_append_cstr(pr->out, string_get_data(mangle)) != (size_t)-1;
    delete_string(&mangle);
    return ok;
  }
  if (ok) {
    string_t *ret_c = create_string(pr->ctx->a);
    ok = ret_c != NULL;
    if (ok) {
      node_t *ret = func_type_node_get_return(type);
      if (ret) {
        pr_t sub = {pr->ctx,
                    ret_c,
                    0,
                    pr->typedefs,
                    pr->typedefs_c,
                    pr->typedef_names,
                    pr->in_header,
                    pr->locals,
                    pr->void_params};
        ok = pr_type(&sub, ret);
      } else {
        ok = string_append_cstr(ret_c, "void") != (size_t)-1;
      }
    }
    if (ok) {
      string_t *params_c = create_string(pr->ctx->a);
      ok = params_c != NULL;
      if (ok) {
        node_t *params = func_type_node_get_params(type);
        vec_t *children = params ? node_get_children(params) : NULL;
        size_t count = children ? vec_get_size(children) : 0;
        if (count == 0) {
          string_append_cstr(params_c, "void");
        }
        for (size_t i = 0; ok && i < count; i++) {
          /* 双形态：裸类型表达式 / closure.c 合成的 FUNC_PARAM 包装
             （transform_type.c 同款解包）。 */
          node_t *child = (node_t *)vec_get(children, i);
          if (node_get_kind(child) == CLUX_NODE_FUNC_PARAM) {
            child = func_param_node_get_type(child);
          }
          if (!child) {
            ok = false;
            break;
          }
          if (i > 0) {
            string_append_cstr(params_c, ", ");
          }
          pr_t sub = {pr->ctx,
                      params_c,
                      0,
                      pr->typedefs,
                      pr->typedefs_c,
                      pr->typedef_names,
                      pr->in_header,
                      pr->locals,
                      pr->void_params};
          ok = pr_type(&sub, child);
        }
        if (ok) {
          string_t *td = pr->in_header ? pr->typedefs : pr->typedefs_c;
          string_append_cstr(td, "typedef ");
          string_append(td, string_get_data(ret_c), string_get_size(ret_c));
          string_append_cstr(td, " (*");
          string_append_cstr(td, string_get_data(mangle));
          string_append_cstr(td, ")(");
          string_append(
              td, string_get_data(params_c), string_get_size(params_c));
          string_append_cstr(td, ");\n\n");
        }
        delete_string(&params_c);
      }
    }
    delete_string(&ret_c);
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

/* clux_opt_<elem> mangle 名解析 + typedef 注册（M2-7b 批 18 抽取：
   pr_optional_type 类型通道与 pr_optional_construct 构造通道共用）。
   mangle 由调用方创建；elem_c 为元素 C 表示（调用方预渲——零开销
   判别复用同一份）。首遇注册 struct { T val; bool has; } typedef 文本
   到 pr->typedefs 并把 mangle 移交 typedef_names 表持有（*registered_out
   置 true，调用方免释放）；重复去重不注册（mangle 归调用方）。 */
static bool pr_opt_register(pr_t *pr,
                            node_t *elem,
                            string_t *elem_c,
                            string_t *mangle,
                            bool *registered_out) {
  *registered_out = false;
  string_append_cstr(mangle, "clux_opt_");
  if (!pr_elem_mangle(pr, elem, mangle)) {
    return false;
  }
  if (pr_typedef_known(pr, string_get_data(mangle))) {
    return true;
  }
  string_t *td = pr->typedefs;
  string_append_cstr(td, "typedef struct ");
  string_append_cstr(td, string_get_data(mangle));
  string_append_cstr(td, " {\n  ");
  string_append(td, string_get_data(elem_c), string_get_size(elem_c));
  string_append_cstr(td, " val;\n  bool has;\n} ");
  string_append_cstr(td, string_get_data(mangle));
  string_append_cstr(td, ";\n\n");
  vec_push(pr->typedef_names, mangle);
  *registered_out = true;
  return true;
}

/* ?T 渲染：元素渲到临时串——尾 '*' 为指针表示，零开销判别直出
   （?str→const char *、?*T→T *），不产 typedef；非指针表示经
   pr_opt_register 注册 clux_opt_<elem> 值 typedef（struct { T val;
   bool has; }），重复去重直出。 */
static bool pr_optional_type(pr_t *pr, node_t *elem) {
  string_t *elem_c = create_string(pr->ctx->a);
  if (!elem_c) {
    return false;
  }
  pr_t sub = {pr->ctx,
              elem_c,
              0,
              pr->typedefs,
              pr->typedefs_c,
              pr->typedef_names,
              pr->in_header,
              pr->locals,
              pr->void_params};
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
  bool registered = false;
  if (!mangle) {
    ok = false;
  }
  if (ok) {
    ok = pr_opt_register(pr, elem, elem_c, mangle, &registered);
  }
  if (ok) {
    ok = string_append_cstr(pr->out, string_get_data(mangle)) != (size_t)-1;
  }
  if (!registered) {
    delete_string(&mangle);
  }
  delete_string(&elem_c);
  return ok;
}

/* #some/#none 构造渲染（M2-7b 批 18）：base 元素类型、value NULL=
   none、min 调用方优先级下界。零开销（元素 C 表示尾 '*'）：some 直渲
   值表达式（值才是本征表达式，继承 min 结合性语境）、none 渲 NULL；
   非零开销：pr_opt_register 注册 clux_opt_<elem>（与类型通道同一
   typedef），渲 C11 复合字面量 (clux_opt_<elem>){ <value>, true } /
   {0}（首成员零初始化=has false，C 聚合缺省规则）。复合字面量与
   NULL 均为 C primary 免括。 */
bool pr_optional_construct(pr_t *pr, node_t *base, node_t *value, int min) {
  string_t *elem_c = create_string(pr->ctx->a);
  if (!elem_c) {
    return false;
  }
  pr_t sub = {pr->ctx,
              elem_c,
              0,
              pr->typedefs,
              pr->typedefs_c,
              pr->typedef_names,
              pr->in_header,
              pr->locals,
              pr->void_params};
  bool ok = pr_type(&sub, base);
  if (ok) {
    size_t csize = string_get_size(elem_c);
    if (csize > 0 && string_get_data(elem_c)[csize - 1] == '*') {
      /* 零开销：指针 NULL 判别表示。 */
      delete_string(&elem_c);
      if (!value) {
        return pr_out_str(pr, "NULL");
      }
      return pr_expr_min(pr, value, min);
    }
  }
  string_t *mangle = create_string(pr->ctx->a);
  bool registered = false;
  if (!mangle) {
    ok = false;
  }
  if (ok) {
    ok = pr_opt_register(pr, base, elem_c, mangle, &registered);
  }
  if (ok) {
    const char *name = string_get_data(mangle);
    if (!value) {
      ok =
          pr_out_str(pr, "(") && pr_out_str(pr, name) && pr_out_str(pr, "){0}");
    } else {
      ok = pr_out_str(pr, "(") && pr_out_str(pr, name) &&
           pr_out_str(pr, "){ ") &&
           pr_expr_min(pr, value, PR_PREC_ASSIGN + 1) &&
           pr_out_str(pr, ", true }");
    }
  }
  if (!registered) {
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
  case CLUX_NODE_EXPR_FUNC_TYPE:
    return pr_func_type(pr, type);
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
    if (!left && right && symbol &&
        (pr_loc_is(symbol, "const") || pr_loc_is(symbol, "volatile"))) {
      /* const/volatile 修饰前缀（M2-7b 批 17）：渲 <qualifier> <elem>，
         *(const Num) 经 pr_pointer_type 产出 const <Num> *（内层尾非
         星自动补 " *"）。操作数为 * 指针（const *T——修饰指针本身，
         C 须 T *const 尾置）语义形态未覆盖，显式拒绝禁止静默产错 C；
         与 transform_type.c tr_type 同判据（双层跳过原则）。 */
      if (node_get_kind(right) == CLUX_NODE_EXPR_BINARY &&
          !binary_node_get_left(right) && binary_node_get_symbol(right) &&
          pr_loc_is(binary_node_get_symbol(right), "*")) {
        return cbe_fail_unsupported(
            pr->ctx, type, "qualifier applied to pointer type");
      }
      return pr_out_str(pr,
                        pr_loc_is(symbol, "const") ? "const " : "volatile ") &&
             pr_type(pr, right);
    }
    if (!left && right && symbol && pr_loc_is_brackets(symbol)) {
      return pr_slice_type(pr, right);
    }
    if (left && right && symbol && pr_loc_is_brackets(symbol)) {
      return pr_array_type(pr, left, right);
    }
    return cbe_fail_unsupported(pr->ctx, type, "composite type");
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

/* 聚合类型前置声明（批 22 修复 1）：typedef struct <前缀名> <前缀名>;
   / typedef union <前缀名> <前缀名>;——声明与定义分离，递归指针字段
   （struct Node { *Node next; }）与值 typedef 前置引用用户类型均
   依赖声明先于定义。struct/class 同为 struct；union 按 tag/cunion
   关键字分流 struct/union（与定义形态一致，C tag 名与 typedef 名
   分属不同名字空间故可同名）。enum（自带 underlying typedef）与
   type 别名零足迹。 */
bool pr_type_forward_decl(pr_t *pr, node_t *stmt) {
  node_t *decl = NULL;
  node_t *name = NULL;
  bool c_union = false;
  switch (node_get_kind(stmt)) {
  case CLUX_NODE_STMT_STRUCT:
    decl = stmt_struct_node_get_struct_decl(stmt);
    name = decl ? struct_decl_node_get_name(decl) : NULL;
    break;
  case CLUX_NODE_STMT_CLASS:
    decl = stmt_class_node_get_class_decl(stmt);
    name = decl ? class_decl_node_get_name(decl) : NULL;
    break;
  case CLUX_NODE_STMT_UNION: {
    decl = stmt_union_node_get_union_decl(stmt);
    name = decl ? union_node_get_name(decl) : NULL;
    node_t *keyword = decl ? union_node_get_keyword(decl) : NULL;
    c_union = keyword && pr_loc_is(keyword, "cunion");
    break;
  }
  default:
    return true;
  }
  if (!name) {
    return true; /* 匿名形态由定义处报错（pr_struct_def 同判据）。 */
  }
  return pr_out_str(pr, c_union ? "typedef union " : "typedef struct ") &&
         pr_append_type_symbol(pr, name) && pr_out_str(pr, " ") &&
         pr_append_type_symbol(pr, name) && pr_out_str(pr, ";\n");
}

/* struct/class 定义：struct <前缀名> { 字段平铺 };——tag/typedef 分离
   （批 22 修复 1），typedef 前置声明由 pr_type_forward_decl 预渲染；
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
  if (!pr_out_str(pr, "struct ") || !pr_append_type_symbol(pr, name) ||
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
  return pr_out_str(pr, "};\n\n");
}

/* union 定义双形态（批 22 修复 1 tag/typedef 分离）：tag union
   （keyword `union`）渲 struct <前缀名> { uint32_t tag; union
   { 变体按 tag 命名 } as; };；cunion（keyword `cunion`，M2-7b 批 5）
   渲 union <前缀名> { 成员平铺 };（裸 C union 布局，无判别）。
   typedef 前置声明由 pr_type_forward_decl 预渲染。tag_t 用
   uint32_t 直写（cluxrt M2-5 定稿后切换）。零成员渲染期拒绝
   （C union 至少一员）。 */
static bool pr_union_def(pr_t *pr, node_t *stmt) {
  node_t *decl = stmt_union_node_get_union_decl(stmt);
  if (!decl) {
    return cbe_fail_unsupported(pr->ctx, stmt, cbe_kind_desc(stmt));
  }
  node_t *name = union_node_get_name(decl);
  if (!name) {
    return cbe_fail_unsupported(pr->ctx, stmt, "anonymous type declaration");
  }
  node_t *keyword = union_node_get_keyword(decl);
  bool is_cunion = keyword && pr_loc_is(keyword, "cunion");
  node_t *body = union_node_get_body(decl);
  vec_t *children = body ? node_get_children(body) : NULL;
  size_t count = children ? vec_get_size(children) : 0;
  if (count == 0) {
    return cbe_fail_unsupported(pr->ctx, stmt, "union without members");
  }
  if (is_cunion) {
    /* cunion：裸 C union——成员平铺，无判别字段。 */
    if (!pr_out_str(pr, "union ") || !pr_append_type_symbol(pr, name) ||
        !pr_out_str(pr, " {\n")) {
      return false;
    }
    for (size_t i = 0; i < count; i++) {
      node_t *field = (node_t *)vec_get(children, i);
      if (node_get_kind(field) != CLUX_NODE_FIELD) {
        return cbe_fail_unsupported(pr->ctx, field, cbe_kind_desc(field));
      }
      if (!pr_out_str(pr, "  ") || !pr_append_field_body(pr, field)) {
        return false;
      }
    }
    return pr_out_str(pr, "};\n\n");
  }
  if (!pr_out_str(pr, "struct ") || !pr_append_type_symbol(pr, name) ||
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
  return pr_out_str(pr, "  } as;\n};\n\n");
}

/* enum 定义（M2-7b 批 4）：typedef <underlying> <前缀名>; + 匿名
   enum { <前缀名>_<Variant> = <值>, ... };——C 枚举底层型实现定义，
   值域契约走显式 underlying 整型 typedef（变量/字段用 typedef 名）；
   常量名拼 <前缀名>_<Variant>（表达式 Color::Green 消解同型）。
   VALUE 数字字面量原文直出（transform 已收口）；缺值 variant 省
   初始化器（C 枚举自动延续前值+1，首个缺值 = 0——与 clux 默认一致）。 */
static bool pr_enum_def(pr_t *pr, node_t *stmt) {
  node_t *decl = stmt_enum_node_get_enum_decl(stmt);
  if (!decl) {
    return cbe_fail_unsupported(pr->ctx, stmt, cbe_kind_desc(stmt));
  }
  node_t *name = enum_decl_node_get_name(decl);
  node_t *underlying = enum_decl_node_get_underlying(decl);
  node_t *body = enum_decl_node_get_body(decl);
  if (!name || !underlying || !body) {
    return cbe_fail_unsupported(pr->ctx, stmt, cbe_kind_desc(stmt));
  }
  /* typedef 行：underlying 在整型标量白名单内（transform 已收口），
     pr_type 走 PR_MAP 映射；尾非星补空格。 */
  if (!pr_out_str(pr, "typedef ") || !pr_type(pr, underlying)) {
    return false;
  }
  if (string_get(pr->out, string_get_size(pr->out) - 1) != '*') {
    string_push(pr->out, ' ');
  }
  if (!pr_append_type_symbol(pr, name) || !pr_out_str(pr, ";\n")) {
    return false;
  }
  if (!pr_out_str(pr, "enum {\n")) {
    return false;
  }
  size_t count = enum_variants_node_get_variant_count(body);
  for (size_t i = 0; i < count; i++) {
    node_t *variant = enum_variants_node_get_variant(body, i);
    node_t *vname = enum_variant_node_get_name(variant);
    node_t *value = enum_variant_node_get_value(variant);
    if (!pr_out_str(pr, "  ") || !pr_append_type_symbol(pr, name) ||
        !pr_out_str(pr, "_") || !pr_append_loc(pr, vname)) {
      return false;
    }
    if (value && (!pr_out_str(pr, " = ") || !pr_append_loc(pr, value))) {
      return false;
    }
    if (!pr_out_str(pr, ",\n")) {
      return false;
    }
  }
  return pr_out_str(pr, "};\n\n");
}

/* bitfield 定义（#520）：typedef struct { <underlying> <name>: <width>;
   ... } <前缀名>;——C 位域与引擎 C 分仓布局逐位一致（白皮书 §10.7：
   字段不跨存储单元，与 gcc/clang/MSVC 分仓同型；clux 构造/写入保证
   空隙位恒零，无 C padding 不定值问题）。underlying 在 u8/u16/u32/
   u64 白名单内（transform 已收口），pr_type 走 PR_MAP 映射；宽度数字
   字面量原文直出（transform 已收口）。匿名 struct typedef（位域无
   递归字段形态，无需 tag 分离）。零字段 transform 已拒绝（防御性
   占位渲染）。 */
static bool pr_bitfield_def(pr_t *pr, node_t *stmt) {
  node_t *decl = stmt_bitfield_node_get_bitfield_decl(stmt);
  if (!decl) {
    return cbe_fail_unsupported(pr->ctx, stmt, cbe_kind_desc(stmt));
  }
  node_t *name = bitfield_decl_node_get_name(decl);
  node_t *underlying = bitfield_decl_node_get_underlying(decl);
  if (!name || !underlying) {
    return cbe_fail_unsupported(pr->ctx, stmt, cbe_kind_desc(stmt));
  }
  if (!pr_out_str(pr, "typedef struct {\n")) {
    return false;
  }
  node_t *body = bitfield_decl_node_get_body(decl);
  size_t fields = 0;
  if (body) {
    size_t count = bitfield_fields_node_get_field_count(body);
    for (size_t i = 0; i < count; i++) {
      node_t *field = bitfield_fields_node_get_field(body, i);
      if (!field || node_get_kind(field) != CLUX_NODE_BITFIELD_FIELD) {
        return cbe_fail_unsupported(
            pr->ctx, field ? field : stmt, cbe_kind_desc(field ? field : stmt));
      }
      node_t *fname = bitfield_field_node_get_name(field);
      node_t *width = bitfield_field_node_get_width(field);
      if (!fname || !width) {
        return cbe_fail_unsupported(
            pr->ctx, field, "bitfield field missing name or width");
      }
      if (!pr_out_str(pr, "  ") || !pr_type(pr, underlying) ||
          !pr_out_str(pr, " ") || !pr_append_loc(pr, fname) ||
          !pr_out_str(pr, ": ") || !pr_append_loc(pr, width) ||
          !pr_out_str(pr, ";\n")) {
        return false;
      }
      fields++;
    }
  }
  if (fields == 0) {
    /* 零字段占位（C 空结构体非法；transform 已拒绝，防御性兜底）。 */
    if (!pr_out_str(pr, "  char _clux_placeholder;\n")) {
      return false;
    }
  }
  return pr_out_str(pr, "} ") && pr_append_type_symbol(pr, name) &&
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
  case CLUX_NODE_STMT_ENUM:
    return pr_enum_def(pr, stmt);
  case CLUX_NODE_STMT_BITFIELD:
    return pr_bitfield_def(pr, stmt);
  case CLUX_NODE_STMT_TYPE: {
    /* 类型别名（M2-7b）：typedef <value> <name>;——value 走 pr_type
       typedef 通道（嵌套 slice/fn 先注册），名字用消解表前缀名，
       尾星空格规则与 pr_type_then_name 一致。 */
    node_t *value = stmt_type_node_get_value(stmt);
    node_t *name = stmt_type_node_get_name(stmt);
    if (!value || !name) {
      return cbe_fail_unsupported(
          pr->ctx, stmt, "type alias missing name or value");
    }
    if (!pr_out_str(pr, "typedef ") || !pr_type(pr, value)) {
      return false;
    }
    size_t after = string_get_size(pr->out);
    if (after == 0 || string_get(pr->out, after - 1) != '*') {
      string_push(pr->out, ' ');
    }
    return pr_append_type_symbol(pr, name) && pr_out_str(pr, ";\n\n");
  }
  default:
    return cbe_fail_unsupported(pr->ctx, stmt, cbe_kind_desc(stmt));
  }
}

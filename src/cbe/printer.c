/* printer.c——C AST → C11 文本 + 落盘（US202612100001 delta-design D5/D8）。
   职责：标量类型映射（D4）、缩进布局、运算符优先级最小加括号、
   非 export 函数 static 前置声明合成（产物侧结构，M1-1 定夺不进
   parser）、.c/.h 落盘（<out>/src/<module>.c/.h）。
   M1-6 trivial 子集：transform 白名单之外的 kind 不可达；printer
   收口运算符白名单（未收录运算符显式报错，禁止静默兜底原文输出）；
   调用点/定义名经 cbe_naming_lookup 换模块前缀名；export→.h 原型
   +外部链接、非 export→static 前置声明+static 定义。 */
#include "cbe/cbe_internal.h"
#include "parser/node_assign.h"
#include "parser/node_binary.h"
#include "parser/node_call.h"
#include "parser/node_func_decl.h"
#include "parser/node_func_param.h"
#include "parser/node_group.h"
#include "parser/node_stmt_func.h"
#include "parser/node_stmt_if.h"
#include "parser/node_stmt_return.h"
#include "parser/node_stmt_var.h"
#include "parser/node_stmt_while.h"
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#endif

/* ---- 共享状态与文本工具 ---- */

typedef struct {
  cbe_ctx_t *ctx;
  string_t *out;
  int depth;
  string_t *typedefs; /* slice typedef 文本累积（.h 基础头后前插） */
  vec_t *slice_names; /* 已注册 slice mangle 名（string_t*，去重） */
} pr_t;

static bool pr_out_str(pr_t *pr, const char *text) {
  return string_append_cstr(pr->out, text) != (size_t)-1;
}

static void pr_out_indent(pr_t *pr) {
  for (int i = 0; i < pr->depth; i++) {
    string_append_cstr(pr->out, "  ");
  }
}

/* location 无效返回 false（叶子渲染依赖源码区间文本）。 */
static bool loc_valid(const location_t *loc) {
  return loc && loc->begin.offset && loc->end.offset &&
         loc->end.offset >= loc->begin.offset;
}

/* 源码区间文本与给定字面量全等比较。 */
static bool pr_loc_is(node_t *node, const char *text) {
  const location_t *loc = node_get_location(node);
  if (!loc_valid(loc)) {
    return false;
  }
  size_t len = (size_t)(loc->end.offset - loc->begin.offset);
  size_t expect = strlen(text);
  if (len != expect) {
    return false;
  }
  return expect == 0 || strncmp(loc->begin.offset, text, len) == 0;
}

/* 源码区间原文追加（location 无效走错误通道）。 */
static bool pr_append_loc(pr_t *pr, node_t *node) {
  const location_t *loc = node_get_location(node);
  if (!loc_valid(loc)) {
    return cbe_fail_unsupported(pr->ctx, node, "缺失源位置的标记");
  }
  size_t len = (size_t)(loc->end.offset - loc->begin.offset);
  string_append(pr->out, loc->begin.offset, len);
  return true;
}

/* 数字字面量渲染：过滤 clux 数字分隔符 '（C11 无此语法）。 */
static bool pr_append_numeric(pr_t *pr, node_t *node) {
  const location_t *loc = node_get_location(node);
  if (!loc_valid(loc)) {
    return cbe_fail_unsupported(pr->ctx, node, "缺失源位置的数字字面量");
  }
  for (const char *p = loc->begin.offset; p < loc->end.offset; p++) {
    if (*p != '\'') {
      string_push(pr->out, *p);
    }
  }
  return true;
}

/* 按源码区间文本查消解表（只查不注册）：命中返条目借用，未命中 NULL。
   临时键走 allocator 通道，查前申请查后释放。 */
static cbe_name_entry_t *pr_lookup_loc(cbe_ctx_t *ctx, node_t *node) {
  const location_t *loc = node_get_location(node);
  if (!loc_valid(loc)) {
    return NULL;
  }
  size_t len = (size_t)(loc->end.offset - loc->begin.offset);
  char *key = (char *)allocator_alloc(ctx->a, len + 1);
  if (!key) {
    return NULL;
  }
  memcpy(key, loc->begin.offset, len);
  key[len] = '\0';
  cbe_name_entry_t *entry = cbe_naming_lookup(ctx, key);
  allocator_free(ctx->a, (void **)&key);
  return entry;
}

/* symbol 区间文本首 '[' 尾 ']'（[]T 切片/[N]T 数组共用前缀形态，
   "[]" 与 "[2]" 均命中；切片/数组由左子是否缺失区分——transform
   已固化左子缺失=切片，printer 白名单同型收口）。 */
static bool pr_loc_is_brackets(node_t *node) {
  const location_t *loc = node ? node_get_location(node) : NULL;
  if (!loc || !loc->begin.offset || !loc->end.offset ||
      loc->end.offset < loc->begin.offset + 2) {
    return false;
  }
  size_t len = (size_t)(loc->end.offset - loc->begin.offset);
  return loc->begin.offset[0] == '[' && loc->begin.offset[len - 1] == ']';
}

/* ---- 标量类型映射（D4）+ 类型渲染 ---- */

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

static bool pr_type(pr_t *pr, node_t *type);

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

static bool pr_type(pr_t *pr, node_t *type) {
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
static bool pr_type_then_name(pr_t *pr, node_t *type, node_t *name) {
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

/* ---- 表达式：优先级表 + 最小加括号渲染 ---- */

/* 二元运算符白名单（clux 符号=C 符号；prec 越大结合越紧）。
   未收录符号返回 -1（显式报错，禁止兜底原文输出）。 */
static const struct {
  const char *clux;
  int prec;
} PR_BINOPS[] = {
    {"*", 80},
    {"/", 80},
    {"%", 80},
    {"+", 70},
    {"-", 70},
    {"<<", 60},
    {">>", 60},
    {"<", 50},
    {"<=", 50},
    {">", 50},
    {">=", 50},
    {"==", 45},
    {"!=", 45},
    {"&", 40},
    {"^", 35},
    {"|", 30},
    {"&&", 20},
    {"||", 10},
};

/* 一元前缀白名单（binary 半边形态：左子空）。 */
static const char *const PR_UNARY[] = {"-", "+", "!", "~", "*", "&"};

#define PR_PREC_ATOM 100     /* 字面量/标识符/调用/括号组 */
#define PR_PREC_AS 95        /* binary-as 转型 */
#define PR_PREC_UNARY 90     /* 一元前缀 */
#define PR_PREC_ASSIGN 1     /* 赋值（右结合） */
#define PR_PREC_POSTFIX (-2) /* 后缀形态：M1 无后缀运算符 */
#define PR_PREC_UNKNOWN (-1) /* 未收录运算符/构造 */

static bool pr_find_binop(node_t *symbol, int *prec_out) {
  for (size_t i = 0; i < sizeof(PR_BINOPS) / sizeof(PR_BINOPS[0]); i++) {
    if (pr_loc_is(symbol, PR_BINOPS[i].clux)) {
      *prec_out = PR_BINOPS[i].prec;
      return true;
    }
  }
  return false;
}

static bool pr_is_unary_op(node_t *symbol) {
  for (size_t i = 0; i < sizeof(PR_UNARY) / sizeof(PR_UNARY[0]); i++) {
    if (pr_loc_is(symbol, PR_UNARY[i])) {
      return true;
    }
  }
  return false;
}

static int pr_expr_prec(node_t *node) {
  switch (node_get_kind(node)) {
  case CLUX_NODE_LITERAL_NUMERIC:
  case CLUX_NODE_LITERAL_STRING:
  case CLUX_NODE_LITERAL_BOOLEAN:
  case CLUX_NODE_LITERAL_IDENTIFIER:
  case CLUX_NODE_EXPR_GROUP:
  case CLUX_NODE_EXPR_CALL:
    return PR_PREC_ATOM;
  case CLUX_NODE_EXPR_ASSIGN:
    return PR_PREC_ASSIGN;
  case CLUX_NODE_EXPR_BINARY: {
    node_t *left = binary_node_get_left(node);
    node_t *right = binary_node_get_right(node);
    node_t *symbol = binary_node_get_symbol(node);
    if (!symbol) {
      return PR_PREC_UNKNOWN;
    }
    if (!left && right) {
      return PR_PREC_UNARY;
    }
    if (left && !right) {
      return PR_PREC_POSTFIX;
    }
    if (left && right && pr_loc_is(symbol, "as")) {
      return PR_PREC_AS;
    }
    int prec = PR_PREC_UNKNOWN;
    return pr_find_binop(symbol, &prec) ? prec : PR_PREC_UNKNOWN;
  }
  default:
    return PR_PREC_UNKNOWN;
  }
}

static bool pr_expr_min(pr_t *pr, node_t *node, int min);

/* 未收录运算符/后缀形态报错（取符号原文入描述）。 */
static bool pr_fail_bad_expr(pr_t *pr, node_t *node) {
  int prec = pr_expr_prec(node);
  if (prec == PR_PREC_POSTFIX) {
    return cbe_fail_unsupported(pr->ctx, node, "后缀运算符");
  }
  if (node_get_kind(node) == CLUX_NODE_EXPR_BINARY) {
    node_t *symbol = binary_node_get_symbol(node);
    const location_t *loc = symbol ? node_get_location(symbol) : NULL;
    if (loc_valid(loc)) {
      size_t len = (size_t)(loc->end.offset - loc->begin.offset);
      if (len > 0 && len < 24) {
        char desc[40]; /* "运算符 '" 11 字节 + 符号 <24 字节 + 引号+NUL */
        memcpy(desc, "运算符 '", 11);
        size_t used = 11;
        memcpy(desc + used, loc->begin.offset, len);
        used += len;
        memcpy(desc + used, "'", 2);
        return cbe_fail_unsupported(pr->ctx, node, desc);
      }
    }
  }
  return cbe_fail_unsupported(pr->ctx, node, cbe_kind_desc(node));
}

static bool pr_expr_min(pr_t *pr, node_t *node, int min) {
  int prec = pr_expr_prec(node);
  if (prec < 0) {
    return pr_fail_bad_expr(pr, node);
  }
  bool parens = prec < min;
  if (parens) {
    string_push(pr->out, '(');
  }
  switch (node_get_kind(node)) {
  case CLUX_NODE_LITERAL_NUMERIC:
    if (!pr_append_numeric(pr, node)) {
      return false;
    }
    break;
  case CLUX_NODE_LITERAL_STRING:
  case CLUX_NODE_LITERAL_BOOLEAN:
  case CLUX_NODE_LITERAL_IDENTIFIER:
    if (!pr_append_loc(pr, node)) {
      return false;
    }
    break;
  case CLUX_NODE_EXPR_GROUP: {
    string_push(pr->out, '(');
    node_t *inner = group_node_get_expr(node);
    if (!inner) {
      return cbe_fail_unsupported(pr->ctx, node, cbe_kind_desc(node));
    }
    if (!pr_expr_min(pr, inner, 0)) {
      return false; /* 内层已报错 */
    }
    string_push(pr->out, ')');
    break;
  }
  case CLUX_NODE_EXPR_ASSIGN: {
    node_t *left = assign_node_get_left(node);
    node_t *value = assign_node_get_value(node);
    if (!left || !value) {
      return cbe_fail_unsupported(pr->ctx, node, cbe_kind_desc(node));
    }
    /* 仅 "="（复合赋值 M2）；右结合：右侧同为赋值不加括号。 */
    if (!pr_expr_min(pr, left, PR_PREC_ASSIGN + 1) || !pr_out_str(pr, " = ") ||
        !pr_expr_min(pr, value, PR_PREC_ASSIGN)) {
      return false;
    }
    break;
  }
  case CLUX_NODE_EXPR_CALL: {
    node_t *callee = call_node_get_callee(node);
    if (!callee) {
      return cbe_fail_unsupported(pr->ctx, node, cbe_kind_desc(node));
    }
    if (node_get_kind(callee) == CLUX_NODE_LITERAL_IDENTIFIER) {
      /* 调用点消解：本模块函数名换模块前缀名；未命中原文放行
         （M2 cluxrt/跨模块消费收敛）。 */
      cbe_name_entry_t *entry = pr_lookup_loc(pr->ctx, callee);
      if (entry) {
        pr_out_str(pr, string_get_data(entry->c_symbol));
      } else if (!pr_append_loc(pr, callee)) {
        return false;
      }
    } else {
      return cbe_fail_unsupported(pr->ctx, node, "非标识符被调函数");
    }
    string_push(pr->out, '(');
    size_t argc = call_node_get_arg_count(node);
    for (size_t i = 0; i < argc; i++) {
      if (i > 0) {
        string_append_cstr(pr->out, ", ");
      }
      if (!pr_expr_min(pr, call_node_get_arg(node, i), PR_PREC_ASSIGN + 1)) {
        return false;
      }
    }
    string_push(pr->out, ')');
    break;
  }
  case CLUX_NODE_EXPR_BINARY: {
    node_t *left = binary_node_get_left(node);
    node_t *right = binary_node_get_right(node);
    node_t *symbol = binary_node_get_symbol(node);
    if (!left && right) {
      /* 一元前缀：白名单符号贴操作数；min=UNARY+1 强制括住嵌套一元
         （防 "--"/"&&" 黏连成 C 的其他运算符）。 */
      if (!pr_is_unary_op(symbol) || !pr_append_loc(pr, symbol) ||
          !pr_expr_min(pr, right, PR_PREC_UNARY + 1)) {
        return pr_fail_bad_expr(pr, node);
      }
      break;
    }
    if (left && right && pr_loc_is(symbol, "as")) {
      /* binary-as 转型：(T)(expr)。 */
      string_push(pr->out, '(');
      if (!pr_type(pr, right)) {
        return false;
      }
      string_append_cstr(pr->out, ")(");
      if (!pr_expr_min(pr, left, PR_PREC_AS)) {
        return false;
      }
      string_push(pr->out, ')');
      break;
    }
    int op_prec = PR_PREC_UNKNOWN;
    if (!left || !right || !pr_find_binop(symbol, &op_prec)) {
      return pr_fail_bad_expr(pr, node);
    }
    /* 左结合：左子 op_prec、右子 op_prec+1（a-(b-c) 保括号，
       (a-b)-c 不加）。运算符两侧各一空格。 */
    if (!pr_expr_min(pr, left, op_prec) || !string_push(pr->out, ' ') ||
        !pr_append_loc(pr, symbol) || !string_push(pr->out, ' ') ||
        !pr_expr_min(pr, right, op_prec + 1)) {
      return false;
    }
    break;
  }
  default:
    return pr_fail_bad_expr(pr, node);
  }
  if (parens) {
    string_push(pr->out, ')');
  }
  return true;
}

/* ---- 语句渲染（缩进布局；EMPTY 跳过不留空行） ---- */

static bool pr_stmt_entry(pr_t *pr, node_t *node);

/* 块体：'{' 入、子句 depth+1、缩进 '}' 收（不写尾部换行）。 */
static bool pr_block(pr_t *pr, node_t *block) {
  string_append_cstr(pr->out, "{\n");
  pr->depth++;
  vec_t *children = node_get_children(block);
  size_t count = vec_get_size(children);
  for (size_t i = 0; i < count; i++) {
    if (!pr_stmt_entry(pr, (node_t *)vec_get(children, i))) {
      return false;
    }
  }
  pr->depth--;
  pr_out_indent(pr);
  string_push(pr->out, '}');
  return true;
}

/* 分支体：块直渲染，单语句就地包块（clux 允许裸分支，C 产物
   统一 brace 防 dangling-else）。 */
static bool pr_branch(pr_t *pr, node_t *stmt) {
  if (node_get_kind(stmt) == CLUX_NODE_STMT_BLOCK) {
    return pr_block(pr, stmt);
  }
  string_append_cstr(pr->out, "{\n");
  pr->depth++;
  bool ok = pr_stmt_entry(pr, stmt);
  pr->depth--;
  if (!ok) {
    return false;
  }
  pr_out_indent(pr);
  string_push(pr->out, '}');
  return true;
}

/* if/else-if/else 链：同行续接，无花括号换行抖动。 */
static bool pr_if_chain(pr_t *pr, node_t *node) {
  node_t *cond = stmt_if_node_get_condition(node);
  node_t *then = stmt_if_node_get_then(node);
  if (!cond || !then) {
    return cbe_fail_unsupported(pr->ctx, node, cbe_kind_desc(node));
  }
  string_append_cstr(pr->out, "if (");
  if (!pr_expr_min(pr, cond, PR_PREC_ASSIGN + 1) || !pr_out_str(pr, ") ") ||
      !pr_branch(pr, then)) {
    return false;
  }
  node_t *els = stmt_if_node_get_else(node);
  if (!els) {
    return true;
  }
  if (!pr_out_str(pr, " else ")) {
    return false;
  }
  if (node_get_kind(els) == CLUX_NODE_STMT_IF) {
    return pr_if_chain(pr, els);
  }
  return pr_branch(pr, els);
}

/* 单条语句渲染：调用方已写缩进，本函数写内容与尾部换行。
   EMPTY 无输出（不留空行）。 */
static bool pr_stmt_entry(pr_t *pr, node_t *node) {
  if (node_get_kind(node) == CLUX_NODE_STMT_EMPTY) {
    return true;
  }
  pr_out_indent(pr);
  switch (node_get_kind(node)) {
  case CLUX_NODE_STMT_BLOCK:
    if (!pr_block(pr, node)) {
      return false;
    }
    break;
  case CLUX_NODE_STMT_EXPR: {
    node_t *expr = node_get_child(node, 0);
    if (!expr) {
      return cbe_fail_unsupported(pr->ctx, node, cbe_kind_desc(node));
    }
    if (!pr_expr_min(pr, expr, PR_PREC_ASSIGN)) {
      return false; /* 子表达式已走错误通道，不重复报错 */
    }
    string_append_cstr(pr->out, ";");
    break;
  }
  case CLUX_NODE_STMT_RETURN: {
    node_t *value = stmt_return_node_get_value(node);
    string_append_cstr(pr->out, "return");
    if (value) {
      if (!pr_out_str(pr, " ") || !pr_expr_min(pr, value, PR_PREC_ASSIGN + 1)) {
        return false;
      }
    }
    string_append_cstr(pr->out, ";");
    break;
  }
  case CLUX_NODE_STMT_IF:
    if (!pr_if_chain(pr, node)) {
      return false;
    }
    break;
  case CLUX_NODE_STMT_WHILE: {
    node_t *cond = stmt_while_node_get_condition(node);
    node_t *body = stmt_while_node_get_body(node);
    if (!cond || !body) {
      return cbe_fail_unsupported(pr->ctx, node, cbe_kind_desc(node));
    }
    string_append_cstr(pr->out, "while (");
    if (!pr_expr_min(pr, cond, PR_PREC_ASSIGN + 1) || !pr_out_str(pr, ") ") ||
        !pr_branch(pr, body)) {
      return false;
    }
    break;
  }
  case CLUX_NODE_STMT_VAR: {
    node_t *type = stmt_var_node_get_type(node);
    node_t *name = stmt_var_node_get_name(node);
    node_t *value = stmt_var_node_get_value(node);
    if (!type || !name || !value) {
      return cbe_fail_unsupported(pr->ctx, node, cbe_kind_desc(node));
    }
    if (!pr_type_then_name(pr, type, name) || !pr_out_str(pr, " = ") ||
        !pr_expr_min(pr, value, PR_PREC_ASSIGN + 1)) {
      return false;
    }
    string_append_cstr(pr->out, ";");
    break;
  }
  case CLUX_NODE_STMT_BREAK:
  case CLUX_NODE_STMT_CONTINUE: {
    int kind_break = node_get_kind(node) == CLUX_NODE_STMT_BREAK;
    string_append_cstr(pr->out, kind_break ? "break;" : "continue;");
    break;
  }
  default:
    return cbe_fail_unsupported(pr->ctx, node, cbe_kind_desc(node));
  }
  string_push(pr->out, '\n');
  return true;
}

/* ---- 函数签名（原型/定义共用） ---- */

/* 签名行：[static ]ret sym(params)，不带 ';'/'{'。sym 经消解表换
   模块前缀名（transform 注册，printer 共用表）。 */
static bool pr_signature(pr_t *pr, node_t *stmt, bool is_static) {
  node_t *decl = stmt_func_node_get_func_decl(stmt);
  node_t *name = decl ? func_decl_node_get_name(decl) : NULL;
  if (!decl || !name) {
    return cbe_fail_unsupported(pr->ctx, stmt, cbe_kind_desc(stmt));
  }
  if (is_static) {
    pr_out_str(pr, "static ");
  }
  node_t *ret = func_decl_node_get_return(decl);
  if (ret) {
    size_t before = string_get_size(pr->out);
    if (!pr_type(pr, ret)) {
      return false;
    }
    size_t after = string_get_size(pr->out);
    if (after > before && string_get(pr->out, after - 1) != '*') {
      string_push(pr->out, ' ');
    }
  } else {
    pr_out_str(pr, "void ");
  }
  cbe_name_entry_t *entry = pr_lookup_loc(pr->ctx, name);
  if (!entry) {
    return cbe_fail_unsupported(pr->ctx, stmt, "未注册的函数名（消解表缺失）");
  }
  pr_out_str(pr, string_get_data(entry->c_symbol));
  string_push(pr->out, '(');
  node_t *params = func_decl_node_get_params(decl);
  vec_t *children = params ? node_get_children(params) : NULL;
  size_t count = children ? vec_get_size(children) : 0;
  if (count == 0) {
    pr_out_str(pr, "void"); /* C 惯例：无参写作 (void) */
  }
  for (size_t i = 0; i < count; i++) {
    node_t *param = (node_t *)vec_get(children, i);
    node_t *param_type = func_param_node_get_type(param);
    node_t *param_name = func_param_node_get_name(param);
    if (!param_type || !param_name) {
      return cbe_fail_unsupported(pr->ctx, param, "无名或无类型的形参");
    }
    if (i > 0) {
      string_append_cstr(pr->out, ", ");
    }
    if (!pr_type_then_name(pr, param_type, param_name)) {
      return false;
    }
  }
  string_push(pr->out, ')');
  return true;
}

/* ---- 落盘工具（mkdir -p + 写文件 + include guard） ---- */

/* 递归建目录（存在即成功；盘符前缀跳过）。末段补分隔符后遍历，
   保证结尾段也创建（"…/src" 结尾无 '/' 时同样落盘）。 */
static bool pr_mkdir_p(cbe_ctx_t *ctx, const char *path) {
  size_t len = strlen(path);
  if (len == 0) {
    return false;
  }
  char *buf = (char *)allocator_alloc(ctx->a, len + 2);
  if (!buf) {
    return false;
  }
  memcpy(buf, path, len);
  buf[len] = '/';
  buf[len + 1] = '\0';
  bool ok = true;
  for (size_t i = 1; i <= len; i++) {
    char c = buf[i];
    if (c != '/' && c != '\\') {
      continue;
    }
    if (i <= 2 && buf[1] == ':') {
      continue; /* 盘符前缀（"D:"/"D:\"） */
    }
    if (buf[i - 1] == '/' || buf[i - 1] == '\\') {
      continue; /* 连续分隔符跳过 */
    }
    buf[i] = '\0';
#ifdef _WIN32
    int r = _mkdir(buf);
#else
    int r = mkdir(buf, 0755);
#endif
    bool exists = (r == 0 || errno == EEXIST);
    buf[i] = c;
    if (!exists) {
      ok = false;
      break;
    }
  }
  allocator_free(ctx->a, (void **)&buf);
  return ok;
}

/* 写文件（"wb" 全量覆写）。失败走错误通道（NULL 位置：产物侧错误
   无源位置）。 */
static bool pr_write_file(cbe_ctx_t *ctx, const char *path, string_t *content) {
  FILE *file = fopen(path, "wb");
  if (!file) {
    clux_error_t *error =
        create_error(ctx->a, NULL, "C 后端产物落盘失败：%s", path);
    if (error) {
      vec_push(ctx->errors, error);
    }
    return false;
  }
  size_t size = string_get_size(content);
  bool ok = true;
  if (size > 0 && fwrite(string_get_data(content), 1, size, file) != size) {
    ok = false;
  }
  if (fclose(file) != 0) {
    ok = false;
  }
  if (!ok) {
    clux_error_t *error =
        create_error(ctx->a, NULL, "C 后端产物落盘失败：%s", path);
    if (error) {
      vec_push(ctx->errors, error);
    }
  }
  return ok;
}

/* include guard：_<MODULE>_H（字母数字外一律 _）。 */
static void pr_append_guard(string_t *out, const char *name) {
  string_push(out, '_');
  for (const char *p = name; *p; p++) {
    unsigned char c = (unsigned char)*p;
    string_push(out, (char)(isalnum(c) ? (char)toupper(c) : '_'));
  }
  string_append_cstr(out, "_H");
}

/* 目录拼接（容错尾分隔符：不产生连续 //）。 */
static void pr_append_dir(string_t *out, const char *dir, const char *rel) {
  string_append_cstr(out, dir);
  size_t size = string_get_size(out);
  if (size == 0 ||
      (string_get(out, size - 1) != '/' && string_get(out, size - 1) != '\\')) {
    string_push(out, '/');
  }
  string_append_cstr(out, rel);
}

/* ---- 产物组装与主流程 ---- */

bool cbe_printer(cbe_ctx_t *ctx, node_t *c_ast, cbe_result_t *result) {
  if (!ctx || !c_ast || !result) {
    return false;
  }
  if (!ctx->module_name || !ctx->output_dir) {
    clux_error_t *error = create_error(ctx->a, NULL, "未锚定模块名或输出目录");
    if (error) {
      vec_push(ctx->errors, error);
    }
    return false;
  }
  vec_t *funcs = node_get_children(c_ast);
  size_t count = vec_get_size(funcs);
  string_t *hbuf = create_string(ctx->a);
  string_t *cbuf = create_string(ctx->a);
  string_t *guard = create_string(ctx->a);
  string_t *proto = create_string(ctx->a);
  string_t *typedefs = create_string(ctx->a);
  vec_t *slice_names = create_vec(ctx->a);
  string_t *src_dir = create_string(ctx->a);
  string_t *hpath = create_string(ctx->a);
  string_t *cpath = create_string(ctx->a);
  bool ok = hbuf && cbuf && guard && proto && typedefs && slice_names &&
            src_dir && hpath && cpath;
  if (ok) {
    /* slice typedef 与消解状态跨 .h 原型/.c 渲染共享（M2-1）。 */
    pr_t pr = {ctx, proto, 0, typedefs, slice_names};
    /* ---- 先渲 export 原型（slice typedef 渲染期收集） ---- */
    for (size_t i = 0; i < count && ok; i++) {
      node_t *stmt = (node_t *)vec_get(funcs, i);
      if (!stmt_func_node_get_export(stmt)) {
        continue;
      }
      ok = pr_signature(&pr, stmt, false) &&
           string_append_cstr(proto, ";\n") != (size_t)-1;
    }
    /* ---- .c：include + 非 export static 前置声明块 + 声明序定义 ---- */
    if (ok) {
      pr.out = cbuf;
      pr_out_str(&pr, "#include \"");
      pr_out_str(&pr, ctx->module_name);
      pr_out_str(&pr, ".h\"\n");
      bool has_static = false;
      for (size_t i = 0; i < count && ok; i++) {
        node_t *stmt = (node_t *)vec_get(funcs, i);
        if (stmt_func_node_get_export(stmt)) {
          continue;
        }
        if (!has_static) {
          has_static = true;
          pr_out_str(&pr,
                     "\n/* 非 export 函数前置声明（产物侧合成，不进 "
                     "parser）。 */\n");
        }
        ok = pr_signature(&pr, stmt, true) &&
             string_append_cstr(cbuf, ";\n") != (size_t)-1;
      }
      bool first = true;
      for (size_t i = 0; i < count && ok; i++) {
        node_t *stmt = (node_t *)vec_get(funcs, i);
        node_t *body =
            func_decl_node_get_body(stmt_func_node_get_func_decl(stmt));
        if (!first) {
          pr_out_str(&pr, "\n");
        }
        first = false;
        ok = pr_signature(&pr, stmt, !stmt_func_node_get_export(stmt)) &&
             pr_out_str(&pr, " ") && body &&
             node_get_kind(body) == CLUX_NODE_STMT_BLOCK &&
             pr_block(&pr, body) && string_push(cbuf, '\n') != (size_t)-1;
      }
    }
    /* ---- .h 组装：guard + includes + slice typedefs + 原型 ---- */
    if (ok) {
      pr_append_guard(guard, ctx->module_name);
      pr.out = hbuf;
      ok =
          pr_out_str(&pr, "#ifndef ") &&
          pr_out_str(&pr, string_get_data(guard)) &&
          pr_out_str(&pr, "\n#define ") &&
          pr_out_str(&pr, string_get_data(guard)) &&
          pr_out_str(&pr,
                     "\n\n#include <stdbool.h>\n#include <stddef.h>\n#include "
                     "<stdint.h>\n\n") &&
          (string_get_size(typedefs) == 0 ||
           string_append(hbuf,
                         string_get_data(typedefs),
                         string_get_size(typedefs)) != (size_t)-1) &&
          string_append(hbuf, string_get_data(proto), string_get_size(proto)) !=
              (size_t)-1 &&
          pr_out_str(&pr, "\n#endif /* ") &&
          pr_out_str(&pr, string_get_data(guard)) && pr_out_str(&pr, " */\n");
    }
  }
  /* ---- 落盘：<out>/src/<module>.c/.h；成功才置产物路径 ---- */
  if (ok) {
    pr_append_dir(src_dir, ctx->output_dir, "src");
    ok = pr_mkdir_p(ctx, string_get_data(src_dir));
  }
  if (ok) {
    string_append_cstr(src_dir, "/");
    string_append_cstr(src_dir, ctx->module_name);
    string_assign(cpath, string_get_data(src_dir), string_get_size(src_dir));
    string_append_cstr(cpath, ".c");
    string_assign(hpath, string_get_data(src_dir), string_get_size(src_dir));
    string_append_cstr(hpath, ".h");
    ok = pr_write_file(ctx, string_get_data(hpath), hbuf) &&
         pr_write_file(ctx, string_get_data(cpath), cbuf);
  }
  if (ok) {
    result->h_path = hpath;
    result->c_path = cpath;
  } else {
    delete_string(&hpath);
    delete_string(&cpath);
  }
  delete_string(&hbuf);
  delete_string(&cbuf);
  delete_string(&guard);
  delete_string(&proto);
  delete_string(&typedefs);
  for (size_t i = 0; i < vec_get_size(slice_names); i++) {
    string_t *name = (string_t *)vec_get(slice_names, i);
    delete_string(&name);
  }
  delete_vec(&slice_names);
  delete_string(&src_dir);
  return ok;
}

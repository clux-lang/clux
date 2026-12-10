/* printer_expr.c——表达式渲染（拆分自 printer.c，US202612100001
   delta-design D5/D8）。优先级刻度（printer_internal.h 宏）、二元/
   一元运算符白名单表、pr_expr_min 最小加括号渲染。算法语义详述见
   原 printer.c 头注释（printer_internal.h 转录），本文件为表达式段
   搬移：未收录运算符显式报错（pr_fail_bad_expr），禁止静默兜底原文
   输出；调用点消解经 pr_lookup_loc 换模块前缀名，未命中原文放行
   （M2 cluxrt/跨模块消费收敛）。 */
#include "cbe/printer_internal.h"
#include "parser/node_assign.h"
#include "parser/node_binary.h"
#include "parser/node_call.h"
#include "parser/node_group.h"
#include <string.h>

/* ---- 运算符白名单表 ---- */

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

/* ---- 优先级判定 ---- */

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

bool pr_expr_min(pr_t *pr, node_t *node, int min);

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

/* ---- 最小加括号渲染 ---- */

bool pr_expr_min(pr_t *pr, node_t *node, int min) {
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
    if (!pr_append_loc(pr, node)) {
      return false;
    }
    break;
  case CLUX_NODE_LITERAL_IDENTIFIER: {
    /* 标识符消解（M2-4）：模块级名（函数/模块 var）换模块前缀名；
       未命中原文放行（局部 var/形参名不经 transform 注册）。 */
    cbe_name_entry_t *entry = pr_lookup_loc(pr->ctx, node);
    if (entry) {
      pr_out_str(pr, string_get_data(entry->c_symbol));
    } else if (!pr_append_loc(pr, node)) {
      return false;
    }
    break;
  }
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

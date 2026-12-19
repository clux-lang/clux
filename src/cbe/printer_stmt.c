/* printer_stmt.c——语句/签名渲染（拆分自 printer.c，US202612100001
   delta-design D5/D8）。缩进布局、块/分支/if 链/单条语句渲染、函数
   签名（原型/定义共用）。算法语义详述见原 printer.c 头注释
   （printer_internal.h 转录），本文件为语句段搬移：分支体统一 brace
   防 dangling-else；签名名经消解表换模块前缀名；无参写作 (void)
   惯例。 */
#include "cbe/printer_internal.h"
#include "parser/node_func_decl.h"
#include "parser/node_func_param.h"
#include "parser/node_stmt_extern_cfunc.h"
#include "parser/node_stmt_extern_var.h"
#include "parser/node_stmt_func.h"
#include "parser/node_stmt_if.h"
#include "parser/node_stmt_expr.h"
#include "parser/node_stmt_return.h"
#include "parser/node_stmt_var.h"
#include "parser/node_stmt_while.h"
#include <string.h>

/* ---- 语句渲染（缩进布局；EMPTY 跳过不留空行） ---- */

static bool pr_stmt_entry(pr_t *pr, node_t *node);

/* 块体：'{' 入、子句 depth+1、缩进 '}' 收（不写尾部换行）。
   批 32 unused-parameter 治理：函数体首块开括号后发射未引用形参
   "(void)x;"（void_params 由 pr_unused_params_reset 每函数重建，
   首次消费即清空——嵌套块不重发射）。
   T2.2b env 首参 ABI：合成 clux_env 未被函数体引用（void_env 置位，
   pr_body_uses_env 镜像注入判据扫描）时同通道发射 "(void)clux_env;"
   并复位——env 在 AST 形参表外，单走 bool 旗标不复用 void_params。 */
bool pr_block(pr_t *pr, node_t *block) {
  string_append_cstr(pr->out, "{\n");
  pr->depth++;
  if (pr->void_env) {
    pr_out_indent(pr);
    if (!pr_out_str(pr, "(void)clux_env;\n")) {
      return false;
    }
    pr->void_env = false;
  }
  if (pr->void_params) {
    size_t pcount = vec_get_size(pr->void_params);
    for (size_t i = 0; i < pcount; i++) {
      pr_out_indent(pr);
      if (!pr_out_str(pr, "(void)") ||
          !pr_append_loc(pr, (node_t *)vec_get(pr->void_params, i)) ||
          !pr_out_str(pr, ";\n")) {
        return false;
      }
    }
    while (vec_get_size(pr->void_params) > 0) {
      vec_erase(pr->void_params, 0);
    }
  }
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
  case CLUX_NODE_STMT_DISCARD: {
    /* 丢弃语句（US202612170002 T2.2，sema 输出期自 `_ = e` 转写生成）：
       `_` 丢弃绑定无存储、无绑定名，C 无对应实体——渲染为 (void)(e);
       明确丢弃求值结果。 */
    node_t *value = stmt_discard_node_get_value(node);
    if (!value) {
      return cbe_fail_unsupported(pr->ctx, node, cbe_kind_desc(node));
    }
    if (!pr_out_str(pr, "(void)(") || !pr_expr_min(pr, value, 0) ||
        !pr_out_str(pr, ");")) {
      return false;
    }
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

/* 签名行：[static ]ret sym(cluxrt_env_t *clux_env, params)，不带
   ';'/'{'。sym 经消解表换模块前缀名（transform 注册，printer 共用
   表）。US202612170003 T2.2b env 首参 ABI：全函数 C 签名首参统一
   cluxrt_env_t *clux_env（调用点逐层透传，见 printer_expr.c）；合成
   名带 clux 前缀防用户 env 形参名撞车（#300 放行用户名 env）。
   US202612180001 v2 D6/T3.1 标注渲染色：site=PROTO_H/DEFINITION 且
   orig 名（ORIG_NAME 槽，用户标记剥引号）≠ 渲染名（c_symbol）时签
   名行上方渲 orig 行注释（形态 "orig: xxx"）——mangled 名旁标人类
   可读名；site=DEFINITION 且 UNUSED 槽 presence 时签名渲
   __attribute__((unused)) 前缀（cc 零 -Wunused-function）。 */
bool pr_signature(pr_t *pr, node_t *stmt, bool is_static, pr_sig_site_t site) {
  node_t *decl = stmt_func_node_get_func_decl(stmt);
  node_t *name = decl ? func_decl_node_get_name(decl) : NULL;
  if (!decl || !name) {
    return cbe_fail_unsupported(pr->ctx, stmt, cbe_kind_desc(stmt));
  }
  cbe_name_entry_t *entry = pr_lookup_loc(pr->ctx, name);
  if (!entry) {
    return cbe_fail_unsupported(
        pr->ctx,
        stmt,
        "unregistered function name (missing from resolution table)");
  }
  if (site != PR_SIG_FWD_LOCAL) {
    node_t *orig = func_decl_node_get_orig_name(decl);
    const location_t *orig_loc = orig ? node_get_location(orig) : NULL;
    if (orig_loc && loc_valid(orig_loc)) {
      char *text = location_get(orig_loc, pr->ctx->a);
      if (text) {
        size_t len = strlen(text);
        if (len >= 2 && text[0] == '"' && text[len - 1] == '"') {
          memmove(text, text + 1, len - 2);
          text[len - 2] = '\0';
        }
        if (strcmp(text, string_get_data(entry->c_symbol)) != 0 &&
            (!pr_out_str(pr, "/* orig: ") || !pr_out_str(pr, text) ||
             !pr_out_str(pr, " */\n"))) {
          allocator_free(pr->ctx->a, (void **)&text);
          return false;
        }
        allocator_free(pr->ctx->a, (void **)&text);
      }
    }
  }
  if (site == PR_SIG_DEFINITION && func_decl_node_get_unused(decl) &&
      !pr_out_str(pr, "__attribute__((unused)) ")) {
    return false;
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
  pr_out_str(pr, string_get_data(entry->c_symbol));
  string_push(pr->out, '(');
  /* env 首参恒注入（clux 函数至少一参，无 (void) 惯例位）。 */
  pr_out_str(pr, "cluxrt_env_t *clux_env");
  node_t *params = func_decl_node_get_params(decl);
  vec_t *children = params ? node_get_children(params) : NULL;
  size_t count = children ? vec_get_size(children) : 0;
  for (size_t i = 0; i < count; i++) {
    node_t *param = (node_t *)vec_get(children, i);
    node_t *param_type = func_param_node_get_type(param);
    node_t *param_name = func_param_node_get_name(param);
    if (!param_type || !param_name) {
      return cbe_fail_unsupported(
          pr->ctx, param, "parameter missing name or type");
    }
    string_append_cstr(pr->out, ", ");
    if (!pr_type_then_name(pr, param_type, param_name)) {
      return false;
    }
  }
  string_push(pr->out, ')');
  return true;
}

/* ---- extern 声明渲染（US202612170002 T1.3）---- */

/* extern cfunc 原型：`extern <ret> <name>(<params>)`（';' 由调用方
   拼）。名渲裸名原文（lib alias 不进 C 符号名，跨 C 目标以链接名
   直连）；形参表尾孤立 rest（EXPR_REST 无子节点）渲 `...`——C11
   原型 variadic 尾参形态。 */
bool pr_extern_cfunc_proto(pr_t *pr, node_t *stmt) {
  node_t *name_node = stmt_extern_cfunc_node_get_name(stmt);
  if (!name_node) {
    return cbe_fail_unsupported(pr->ctx, stmt, cbe_kind_desc(stmt));
  }
  pr_out_str(pr, "extern ");
  node_t *ret = stmt_extern_cfunc_node_get_return(stmt);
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
  if (!pr_append_loc(pr, name_node)) {
    return false;
  }
  string_push(pr->out, '(');
  node_t *params = stmt_extern_cfunc_node_get_params(stmt);
  vec_t *children = params ? node_get_children(params) : NULL;
  size_t count = children ? vec_get_size(children) : 0;
  if (count == 0) {
    pr_out_str(pr, "void"); /* C 惯例：无参写作 (void) */
  }
  for (size_t i = 0; i < count; i++) {
    node_t *param = (node_t *)vec_get(children, i);
    if (i > 0) {
      string_append_cstr(pr->out, ", ");
    }
    if (node_get_kind(param) == CLUX_NODE_EXPR_REST) {
      pr_out_str(pr, "...");
    } else {
      node_t *param_type = func_param_node_get_type(param);
      node_t *param_name = func_param_node_get_name(param);
      if (!pr_type_then_name(pr, param_type, param_name)) {
        return false;
      }
    }
  }
  string_push(pr->out, ')');
  return true;
}

/* extern var 声明：`extern <type> <name>`（';' 由调用方拼）。
   名渲裸名原文，与调用点/引用点消解 miss 放行的直名一致。 */
bool pr_extern_var_decl(pr_t *pr, node_t *stmt) {
  node_t *name_node = stmt_extern_var_node_get_name(stmt);
  node_t *type = stmt_extern_var_node_get_type(stmt);
  if (!name_node || !type) {
    return cbe_fail_unsupported(pr->ctx, stmt, cbe_kind_desc(stmt));
  }
  pr_out_str(pr, "extern ");
  size_t before = string_get_size(pr->out);
  if (!pr_type(pr, type)) {
    return false;
  }
  size_t after = string_get_size(pr->out);
  if (after > before && string_get(pr->out, after - 1) != '*') {
    string_push(pr->out, ' ');
  }
  return pr_append_loc(pr, name_node);
}

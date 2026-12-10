/* transform.c——program_t → C AST 验证（US202612100001 delta-design D2，
   M1-6 trivial 子集）。C AST = CLUX AST 子集复用：仅做 kind 白名单校验，
   不产新树。顶层只认 STMT_FUNC，逐函数先经 naming 按声明序注册函数名
   （幂等，printer 前置声明/调用点消解共用）再验证函数体；未覆盖 kind
   显式报错"构造 X 尚不支持 C 后端输出"（含构造名与源位置；禁止静默
   跳过/兜底原文输出——unparse 前车之鉴）。
   M1 覆盖：i32/i64/f64/bool/str 标量、var（须显式类型+初始化器）、
   binary/unary/assign/call/group、if/while/return/block/break/continue/
   empty、函数定义（func，非泛型/非闭包/非 cfunc/无装饰器）、binary-as
   转型（右子按类型表达式验证）。
	   M2-1 增量：类型白名单放行 []T 切片（左子缺失形态，printer 渲染
	   clux_slice_<elem> 胖指针 typedef）；[N]T 定长数组（左子为长度）
	   显式拒绝，元素白名单由 printer 收口。 */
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
#include <string.h>

/* ---- 源码区间文本工具（location offset 为源码 const char* 指针） ---- */

/* 叶子/符号节点的源码区间文本复制（NUL 结尾，调用方 allocator_free）。
   location 无效（NULL/合成/越界）返回 NULL。 */
static char *loc_text_dup(cbe_ctx_t *ctx, node_t *node) {
  const location_t *loc = node ? node_get_location(node) : NULL;
  if (!loc || !loc->begin.offset || !loc->end.offset ||
      loc->end.offset < loc->begin.offset) {
    return NULL;
  }
  size_t len = (size_t)(loc->end.offset - loc->begin.offset);
  char *text = (char *)allocator_alloc(ctx->a, len + 1);
  if (len > 0) {
    memcpy(text, loc->begin.offset, len);
  }
  text[len] = '\0';
  return text;
}

/* symbol 区间文本首 '[' 尾 ']'（[]T 切片/[N]T 数组共用前缀形态，
   "[]" 与 "[2]" 均命中；切片/数组由左子是否缺失区分——形态对照
   先例 typecheck_type.c）。 */
static bool loc_text_is_brackets(node_t *node) {
  const location_t *loc = node_get_location(node);
  if (!loc || !loc->begin.offset || !loc->end.offset ||
      loc->end.offset < loc->begin.offset + 2) {
    return false;
  }
  size_t len = (size_t)(loc->end.offset - loc->begin.offset);
  return loc->begin.offset[0] == '[' && loc->begin.offset[len - 1] == ']';
}

/* 源码区间文本与给定字面量全等比较（node 须非 NULL）。 */
static bool loc_text_is(node_t *node, const char *text) {
  const location_t *loc = node_get_location(node);
  if (!loc || !loc->begin.offset || !loc->end.offset ||
      loc->end.offset < loc->begin.offset) {
    return false;
  }
  size_t len = (size_t)(loc->end.offset - loc->begin.offset);
  size_t expect = strlen(text);
  if (len != expect) {
    return false;
  }
  return expect == 0 || strncmp(loc->begin.offset, text, len) == 0;
}

/* ---- 类型表达式（M1 标量叶子 + *T；M2-1 增 []T 切片） ---- */

static bool tr_type(cbe_ctx_t *ctx, node_t *type) {
  switch (node_get_kind(type)) {
  case CLUX_NODE_LITERAL_IDENTIFIER:
    return true; /* 标量/用户类型名，printer 负责标量映射 */
  case CLUX_NODE_EXPR_BINARY: {
    /* 放行 *T 指针前缀与 []T 切片（均一元形态：左子空）；const/
       volatile/out 等 M2 复合类型在此显式拒绝（M1-2 形态对照固化
       点：识别后报错，不静默）。 */
    node_t *left = binary_node_get_left(type);
    node_t *right = binary_node_get_right(type);
    node_t *symbol = binary_node_get_symbol(type);
    if (!left && right && symbol && loc_text_is(symbol, "*")) {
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

/* ---- 表达式（M1 白名单） ---- */

static bool tr_expr(cbe_ctx_t *ctx, node_t *node) {
  switch (node_get_kind(node)) {
  case CLUX_NODE_LITERAL_NUMERIC:
  case CLUX_NODE_LITERAL_STRING:
  case CLUX_NODE_LITERAL_BOOLEAN:
  case CLUX_NODE_LITERAL_IDENTIFIER:
    return true; /* printer 渲染依赖源码区间文本 */
  case CLUX_NODE_EXPR_GROUP: {
    node_t *expr = group_node_get_expr(node);
    if (!expr) {
      return cbe_fail_unsupported(ctx, node, cbe_kind_desc(node));
    }
    return tr_expr(ctx, expr);
  }
  case CLUX_NODE_EXPR_ASSIGN: {
    node_t *left = assign_node_get_left(node);
    node_t *value = assign_node_get_value(node);
    if (!left || !value) {
      return cbe_fail_unsupported(ctx, node, cbe_kind_desc(node));
    }
    return tr_expr(ctx, left) && tr_expr(ctx, value);
  }
  case CLUX_NODE_EXPR_CALL: {
    node_t *callee = call_node_get_callee(node);
    if (!callee) {
      return cbe_fail_unsupported(ctx, node, cbe_kind_desc(node));
    }
    if (!tr_expr(ctx, callee)) {
      return false;
    }
    size_t argc = call_node_get_arg_count(node);
    for (size_t i = 0; i < argc; i++) {
      if (!tr_expr(ctx, call_node_get_arg(node, i))) {
        return false;
      }
    }
    return true;
  }
  case CLUX_NODE_EXPR_BINARY: {
    node_t *left = binary_node_get_left(node);
    node_t *right = binary_node_get_right(node);
    node_t *symbol = binary_node_get_symbol(node);
    if (!symbol || (!left && !right)) {
      return cbe_fail_unsupported(ctx, node, cbe_kind_desc(node));
    }
    if (left && !tr_expr(ctx, left)) {
      return false;
    }
    if (right && !tr_expr(ctx, right)) {
      return false;
    }
    /* binary-as 转型（M1-2 形态对照固化点）：右子为类型表达式。 */
    if (left && right && loc_text_is(symbol, "as")) {
      return tr_type(ctx, right);
    }
    /* 其余运算符（二元/一元前缀/后缀）符号白名单由 printer 收口。 */
    return true;
  }
  default:
    return cbe_fail_unsupported(ctx, node, cbe_kind_desc(node));
  }
}

/* ---- 变量定义语句（M1 局部形态：显式类型 + 初始化器） ---- */

static bool tr_var(cbe_ctx_t *ctx, node_t *node) {
  node_t *type = stmt_var_node_get_type(node);
  node_t *name = stmt_var_node_get_name(node);
  node_t *value = stmt_var_node_get_value(node);
  if (!name) {
    return cbe_fail_unsupported(ctx, node, cbe_kind_desc(node));
  }
  if (!type) {
    return cbe_fail_unsupported(ctx, node, "无类型标注的变量定义");
  }
  if (!value) {
    return cbe_fail_unsupported(ctx, node, "无初始化器的变量定义");
  }
  if (stmt_var_node_get_export(node)) {
    return cbe_fail_unsupported(ctx, node, "export 变量定义");
  }
  if (stmt_var_node_get_comptime(node)) {
    return cbe_fail_unsupported(ctx, node, "comptime 变量定义");
  }
  if (stmt_var_node_get_decorator_count(node) > 0) {
    return cbe_fail_unsupported(ctx, node, "带装饰器的变量定义");
  }
  if (!tr_type(ctx, type)) {
    return false;
  }
  return tr_expr(ctx, value);
}

/* ---- 语句（M1 白名单） ---- */

static bool tr_stmt(cbe_ctx_t *ctx, node_t *node) {
  switch (node_get_kind(node)) {
  case CLUX_NODE_STMT_BLOCK: {
    vec_t *children = node_get_children(node);
    size_t count = vec_get_size(children);
    for (size_t i = 0; i < count; i++) {
      if (!tr_stmt(ctx, (node_t *)vec_get(children, i))) {
        return false;
      }
    }
    return true;
  }
  case CLUX_NODE_STMT_EXPR: {
    node_t *expr = node_get_child(node, 0);
    if (!expr) {
      return cbe_fail_unsupported(ctx, node, cbe_kind_desc(node));
    }
    return tr_expr(ctx, expr);
  }
  case CLUX_NODE_STMT_RETURN: {
    node_t *value = stmt_return_node_get_value(node);
    return !value || tr_expr(ctx, value);
  }
  case CLUX_NODE_STMT_IF: {
    node_t *cond = stmt_if_node_get_condition(node);
    node_t *then = stmt_if_node_get_then(node);
    if (!cond || !then) {
      return cbe_fail_unsupported(ctx, node, cbe_kind_desc(node));
    }
    if (!tr_expr(ctx, cond) || !tr_stmt(ctx, then)) {
      return false;
    }
    node_t *els = stmt_if_node_get_else(node);
    return !els || tr_stmt(ctx, els);
  }
  case CLUX_NODE_STMT_WHILE: {
    node_t *cond = stmt_while_node_get_condition(node);
    node_t *body = stmt_while_node_get_body(node);
    if (!cond || !body) {
      return cbe_fail_unsupported(ctx, node, cbe_kind_desc(node));
    }
    return tr_expr(ctx, cond) && tr_stmt(ctx, body);
  }
  case CLUX_NODE_STMT_VAR:
    return tr_var(ctx, node);
  case CLUX_NODE_STMT_EMPTY:
  case CLUX_NODE_STMT_BREAK:
  case CLUX_NODE_STMT_CONTINUE:
    return true;
  default:
    return cbe_fail_unsupported(ctx, node, cbe_kind_desc(node));
  }
}

/* ---- 函数定义（M1：func，具名，非泛型/非闭包/非 cfunc/无装饰器） ---- */

static bool tr_func(cbe_ctx_t *ctx, node_t *stmt) {
  node_t *decl = stmt_func_node_get_func_decl(stmt);
  if (!decl) {
    return cbe_fail_unsupported(ctx, stmt, cbe_kind_desc(stmt));
  }
  if (stmt_func_node_get_comptime(stmt)) {
    return cbe_fail_unsupported(ctx, stmt, "comptime 函数");
  }
  if (stmt_func_node_get_decorator_count(stmt) > 0) {
    return cbe_fail_unsupported(ctx, stmt, "带装饰器的函数");
  }
  node_t *keyword = func_decl_node_get_keyword(decl);
  if (!keyword || !loc_text_is(keyword, "func")) {
    return cbe_fail_unsupported(ctx, stmt, "cfunc 函数");
  }
  node_t *name = func_decl_node_get_name(decl);
  if (!name) {
    return cbe_fail_unsupported(ctx, stmt, "匿名函数");
  }
  if (func_decl_node_get_generics(decl)) {
    return cbe_fail_unsupported(ctx, stmt, "泛型函数");
  }
  if (func_decl_node_get_captures(decl)) {
    return cbe_fail_unsupported(ctx, stmt, "闭包捕获函数");
  }
  /* 先注册（幂等），表序即声明序——printer 前置声明/调用点消解共用。 */
  char *name_text = loc_text_dup(ctx, name);
  if (!name_text) {
    return cbe_fail_unsupported(ctx, stmt, "缺失源位置的函数名");
  }
  string_t *symbol = cbe_naming_module_symbol(ctx, name_text);
  allocator_free(ctx->a, (void **)&name_text);
  if (!symbol) {
    return cbe_fail_unsupported(
        ctx, stmt, "未锚定模块的函数（module_hash 缺失）");
  }
  delete_string(&symbol);
  /* 形参：须有名有型、无默认值；类型走 tr_type 白名单。 */
  node_t *params = func_decl_node_get_params(decl);
  if (params) {
    vec_t *children = node_get_children(params);
    size_t count = vec_get_size(children);
    for (size_t i = 0; i < count; i++) {
      node_t *param = (node_t *)vec_get(children, i);
      if (node_get_kind(param) != CLUX_NODE_FUNC_PARAM) {
        return cbe_fail_unsupported(ctx, param, cbe_kind_desc(param));
      }
      node_t *param_name = func_param_node_get_name(param);
      node_t *param_type = func_param_node_get_type(param);
      if (!param_name || !param_type) {
        return cbe_fail_unsupported(ctx, param, "无名或无类型的形参");
      }
      if (func_param_node_get_default(param)) {
        return cbe_fail_unsupported(ctx, param, "带默认值的形参");
      }
      if (!tr_type(ctx, param_type)) {
        return false;
      }
    }
  }
  node_t *ret = func_decl_node_get_return(decl);
  if (ret && !tr_type(ctx, ret)) {
    return false;
  }
  node_t *body = func_decl_node_get_body(decl);
  if (!body) {
    return cbe_fail_unsupported(ctx, stmt, "无函数体的函数（前向声明）");
  }
  if (node_get_kind(body) != CLUX_NODE_STMT_BLOCK) {
    return cbe_fail_unsupported(ctx, body, cbe_kind_desc(body));
  }
  return tr_stmt(ctx, body);
}

/* ---- 入口：顶层白名单 + 逐函数验证/注册 ---- */

bool cbe_transform(cbe_ctx_t *ctx, node_t *decls) {
  if (!ctx || !decls) {
    return false;
  }
  if (node_get_kind(decls) != CLUX_NODE_PROGRAM) {
    return cbe_fail_unsupported(ctx, decls, cbe_kind_desc(decls));
  }
  vec_t *children = node_get_children(decls);
  size_t count = vec_get_size(children);
  for (size_t i = 0; i < count; i++) {
    node_t *stmt = (node_t *)vec_get(children, i);
    if (node_get_kind(stmt) != CLUX_NODE_STMT_FUNC) {
      return cbe_fail_unsupported(ctx, stmt, cbe_kind_desc(stmt));
    }
    if (!tr_func(ctx, stmt)) {
      return false;
    }
  }
  return true;
}

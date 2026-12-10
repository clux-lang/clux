/* transform.c——program_t → C AST 验证（US202612100001 delta-design D2，
   M1-6 trivial 子集），拆分后保留源码区间文本工具、函数定义验证与
   cbe_transform 编排入口（M2-1 后拆分）。类型验证在 transform_type.c、
   表达式在 transform_expr.c、语句在 transform_stmt.c；跨文件共享契约
   见 include/cbe/transform_internal.h。原算法语义全述：
   C AST = CLUX AST 子集复用：仅做 kind 白名单校验，不产新树。顶层白名单
   （M2-2 起四类）：STMT_FUNC 函数、STMT_STRUCT/STMT_CLASS/STMT_UNION
   类型声明，逐节点先经 naming 按声明序注册名字（幂等，printer 前置
   声明/调用点消解共用）再验证；未覆盖 kind 显式报错"构造 X 尚不
   支持 C 后端输出"（含构造名与源位置；禁止静默跳过/兜底原文输出——
   unparse 前车之鉴）。 */
#include "cbe/transform_internal.h"
#include "parser/node_func_decl.h"
#include "parser/node_func_param.h"
#include "parser/node_stmt_func.h"
#include <string.h>

/* ---- 源码区间文本工具（location offset 为源码 const char* 指针） ---- */

/* 叶子/符号节点的源码区间文本复制（NUL 结尾，调用方 allocator_free）。
   location 无效（NULL/合成/越界）返回 NULL。 */
char *loc_text_dup(cbe_ctx_t *ctx, node_t *node) {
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
bool loc_text_is_brackets(node_t *node) {
  const location_t *loc = node_get_location(node);
  if (!loc || !loc->begin.offset || !loc->end.offset ||
      loc->end.offset < loc->begin.offset + 2) {
    return false;
  }
  size_t len = (size_t)(loc->end.offset - loc->begin.offset);
  return loc->begin.offset[0] == '[' && loc->begin.offset[len - 1] == ']';
}

/* 源码区间文本与给定字面量全等比较（node 须非 NULL）。 */
bool loc_text_is(node_t *node, const char *text) {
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
  if (!symbol) {
    allocator_free(ctx->a, (void **)&name_text);
    return cbe_fail_unsupported(
        ctx, stmt, "未锚定模块的函数（module_hash 缺失）");
  }
  delete_string(&symbol);
  /* 导出登记（M2-3 D5）：export 槽非空 → 名字进导出表，printer 渲
     .h 段（原型/类型字段）时按表判可见性门禁。方法经 method pass
     继承宿主 export 槽。 */
  if (stmt_func_node_get_export(stmt) &&
      !cbe_naming_mark_exported(ctx, name_text)) {
    allocator_free(ctx->a, (void **)&name_text);
    return cbe_fail_unsupported(ctx, stmt, "导出名登记失败");
  }
  allocator_free(ctx->a, (void **)&name_text);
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
    switch (node_get_kind(stmt)) {
    case CLUX_NODE_STMT_FUNC:
      if (!tr_func(ctx, stmt)) {
        return false;
      }
      break;
    case CLUX_NODE_STMT_STRUCT:
      if (!tr_struct(ctx, stmt)) {
        return false;
      }
      break;
    case CLUX_NODE_STMT_CLASS:
      if (!tr_class(ctx, stmt)) {
        return false;
      }
      break;
    case CLUX_NODE_STMT_UNION:
      if (!tr_union(ctx, stmt)) {
        return false;
      }
      break;
    default:
      return cbe_fail_unsupported(ctx, stmt, cbe_kind_desc(stmt));
    }
  }
  return true;
}

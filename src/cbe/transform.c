/* transform.c——program_t → C AST 验证（US202612100001 delta-design D2，
   M1-6 trivial 子集），拆分后保留源码区间文本工具、函数定义验证与
   cbe_transform 编排入口（M2-1 后拆分）。类型验证在 transform_type.c、
   表达式在 transform_expr.c、语句在 transform_stmt.c；跨文件共享契约
   见 include/cbe/transform_internal.h。原算法语义全述：
   C AST = CLUX AST 子集复用：仅做 kind 白名单校验，不产新树。顶层白名单
   （M2-4 起五类）：STMT_FUNC 函数、STMT_STRUCT/STMT_UNION
   类型声明、STMT_VAR 模块级 var（预扫描注册名，D7；#547 起 class 已在
   sema classdown 趟退化为 struct，cbe 侧无 class 形态），
   逐节点先经 naming 按声明序注册名字（幂等，printer 前置
   声明/调用点消解共用）再验证；未覆盖 kind 显式报错"构造 X 尚不
   支持 C 后端输出"（含构造名与源位置；禁止静默跳过/兜底原文输出——
   unparse 前车之鉴）。 */
#include "cbe/transform_internal.h"
#include "parser/node_binary.h"
#include "parser/node_construct.h"
#include "parser/node_construct_field.h"
#include "parser/node_func_decl.h"
#include "parser/node_func_param.h"
#include "parser/node_group.h"
#include "parser/node_stmt_func.h"
#include "parser/node_stmt_var.h"
#include <stdio.h>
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
    return cbe_fail_unsupported(ctx, stmt, "comptime function");
  }
  if (stmt_func_node_get_decorator_count(stmt) > 0) {
    return cbe_fail_unsupported(ctx, stmt, "decorated function");
  }
  node_t *keyword = func_decl_node_get_keyword(decl);
  if (!keyword || !loc_text_is(keyword, "func")) {
    return cbe_fail_unsupported(ctx, stmt, "cfunc function");
  }
  node_t *name = func_decl_node_get_name(decl);
  if (!name) {
    return cbe_fail_unsupported(ctx, stmt, "anonymous function");
  }
  if (func_decl_node_get_generics(decl)) {
    return cbe_fail_unsupported(ctx, stmt, "generic function");
  }
  if (func_decl_node_get_captures(decl)) {
    return cbe_fail_unsupported(ctx, stmt, "closure-capturing function");
  }
  /* 先注册（幂等），表序即声明序——printer 前置声明/调用点消解共用。 */
  char *name_text = loc_text_dup(ctx, name);
  if (!name_text) {
    return cbe_fail_unsupported(
        ctx, stmt, "function name missing source location");
  }
  string_t *symbol = cbe_naming_module_symbol(ctx, name_text);
  if (!symbol) {
    allocator_free(ctx->a, (void **)&name_text);
    return cbe_fail_unsupported(
        ctx, stmt, "function of unanchored module (missing module_hash)");
  }
  delete_string(&symbol);
  /* 导出登记（M2-3 D5）：export 槽非空 → 名字进导出表，printer 渲
     .h 段（原型/类型字段）时按表判可见性门禁。方法经 method pass
     继承宿主 export 槽。 */
  if (stmt_func_node_get_export(stmt) &&
      !cbe_naming_mark_exported(ctx, name_text)) {
    allocator_free(ctx->a, (void **)&name_text);
    return cbe_fail_unsupported(ctx, stmt, "export name registration failed");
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
        return cbe_fail_unsupported(
            ctx, param, "parameter missing name or type");
      }
      if (func_param_node_get_default(param)) {
        return cbe_fail_unsupported(ctx, param, "parameter with default value");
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
    return cbe_fail_unsupported(
        ctx, stmt, "function without body (forward declaration)");
  }
  if (node_get_kind(body) != CLUX_NODE_STMT_BLOCK) {
    return cbe_fail_unsupported(ctx, body, cbe_kind_desc(body));
  }
  return tr_stmt(ctx, body);
}

/* ---- 模块级 var（M2-4 D7：.c 顶层 C 静态初始化器定义） ---- */

/* 模块级 var 拒绝报错（英文）：文案带 var 名，node 携源位置
   （D7 报错须指明 var 名与源位置）。desc 短生命周期，
   cbe_fail_unsupported 构造错误时复制。 */
static bool tr_var_init_fail(cbe_ctx_t *ctx,
                             node_t *node,
                             const char *var_name,
                             const char *reason) {
  char desc[160];
  size_t name_len = var_name ? strlen(var_name) : 0;
  if (name_len > 0 && name_len + strlen(reason) + 24 < sizeof(desc)) {
    snprintf(desc, sizeof(desc), "module-level var '%s': %s", var_name, reason);
  } else {
    snprintf(desc, sizeof(desc), "module-level var: %s", reason);
  }
  return cbe_fail_unsupported(ctx, node, desc);
}

/* 模块级 var 初始化器 C 静态可表达性验证（D7）：cbe 侧白名单 =
   C11 常量表达式——字面量常量、常量算术（一元 -/+/!/~、二元）、
   as 转型、地址常量 &var（操作数为已注册模块级 var 名——预扫描
   注册保证前向引用可命中）；裸标识符值引用/调用/赋值非常量表达式，
   显式拒绝（sema"模块级 var 初始化器编译期可知性校验"漏放——
   上游缺陷，cbe 报错指明 var 名与源位置）。 */
static bool
tr_module_var_init(cbe_ctx_t *ctx, node_t *node, const char *var_name) {
  switch (node_get_kind(node)) {
  case CLUX_NODE_LITERAL_NUMERIC:
  case CLUX_NODE_LITERAL_STRING:
  case CLUX_NODE_LITERAL_BOOLEAN:
    return true; /* 字面量常量 */
  case CLUX_NODE_EXPR_GROUP: {
    node_t *expr = group_node_get_expr(node);
    return expr ? tr_module_var_init(ctx, expr, var_name)
                : cbe_fail_unsupported(ctx, node, cbe_kind_desc(node));
  }
  case CLUX_NODE_EXPR_BINARY: {
    node_t *left = binary_node_get_left(node);
    node_t *right = binary_node_get_right(node);
    node_t *symbol = binary_node_get_symbol(node);
    if (!symbol || (!left && !right)) {
      return cbe_fail_unsupported(ctx, node, cbe_kind_desc(node));
    }
    if (!left && right) {
      /* 一元前缀：& 是地址常量，操作数须为已注册的模块级 var 名
         （依赖链 a 引用 b 的 D7 形态）。 */
      if (loc_text_is(symbol, "&")) {
        if (node_get_kind(right) != CLUX_NODE_LITERAL_IDENTIFIER) {
          return tr_var_init_fail(
              ctx, node, var_name, "& initializer operand is not a name");
        }
        char *dep = loc_text_dup(ctx, right);
        if (!dep) {
          return tr_var_init_fail(ctx,
                                  node,
                                  var_name,
                                  "& initializer operand missing source "
                                  "location");
        }
        bool known = cbe_naming_lookup(ctx, dep) != NULL;
        allocator_free(ctx->a, (void **)&dep);
        return known ? true
                     : tr_var_init_fail(ctx,
                                        node,
                                        var_name,
                                        "& references an unregistered name");
      }
      if (!loc_text_is(symbol, "-") && !loc_text_is(symbol, "+") &&
          !loc_text_is(symbol, "!") && !loc_text_is(symbol, "~")) {
        return tr_var_init_fail(
            ctx, node, var_name, "non-constant prefix operator");
      }
      return tr_module_var_init(ctx, right, var_name);
    }
    if (left && !right) {
      return tr_var_init_fail(ctx, node, var_name, "postfix operator");
    }
    /* binary-as 转型（算术转型常量）：右子为类型表达式。 */
    if (left && right && loc_text_is(symbol, "as")) {
      return tr_module_var_init(ctx, left, var_name) && tr_type(ctx, right);
    }
    /* 其余二元常量算术运算符白名单由 printer 收口。 */
    return tr_module_var_init(ctx, left, var_name) &&
           tr_module_var_init(ctx, right, var_name);
  }
  case CLUX_NODE_EXPR_CONSTRUCT: {
    /* M2-7b 批 9：构造初始化器 → C 聚合字面量（静态初始化器语义）。
       TYPE 槽与 var 声明类型同源（tr_module_var 已单独验 tr_type），
       不重复验；元素递归白名单，具名字段须有名有值。 */
    size_t count = construct_node_get_elem_count(node);
    for (size_t i = 0; i < count; i++) {
      node_t *elem = construct_node_get_elem(node, i);
      if (!elem) {
        return tr_var_init_fail(ctx, node, var_name, "null construct element");
      }
      if (node_get_kind(elem) == CLUX_NODE_EXPR_CONSTRUCT_FIELD) {
        if (!construct_field_node_get_name(elem) ||
            !construct_field_node_get_value(elem)) {
          return tr_var_init_fail(
              ctx, elem, var_name, "unnamed or valueless construct field");
        }
        elem = construct_field_node_get_value(elem);
      }
      if (!tr_module_var_init(ctx, elem, var_name)) {
        return false;
      }
    }
    return true;
  }
  case CLUX_NODE_LITERAL_IDENTIFIER:
    return tr_var_init_fail(
        ctx, node, var_name, "value reference is not a C constant expression");
  case CLUX_NODE_EXPR_CALL:
    return tr_var_init_fail(
        ctx, node, var_name, "function call is not a C constant expression");
  case CLUX_NODE_EXPR_ASSIGN:
    return tr_var_init_fail(
        ctx, node, var_name, "assignment is not a C constant expression");
  default:
    return tr_var_init_fail(ctx, node, var_name, cbe_kind_desc(node));
  }
}

/* 函数值挂载条目判据（M2-7b）：闭包退化通道把模块级函数物化为一等值
   挂载条目——顶层 STMT_VAR，value 为 EXPR_CONSTRUCT 且构造类型叶文本
   以 "$closure$" 开头。批 26 机械渲染：挂载落 C static struct（含
   $callee 函数指针初始化器），不再跳过；"$" 是 lexer 保留字符，
   用户源码写不出该前缀，判据可靠。 */
bool tr_is_func_value_mount(node_t *stmt) {
  node_t *value = stmt_var_node_get_value(stmt);
  if (!value || node_get_kind(value) != CLUX_NODE_EXPR_CONSTRUCT) {
    return false;
  }
  node_t *ctype = construct_node_get_type(value);
  if (!ctype) {
    return false;
  }
  const location_t *loc = node_get_location(ctype);
  if (!loc || !loc->begin.offset || !loc->end.offset ||
      loc->end.offset < loc->begin.offset) {
    return false;
  }
  static const char kPrefix[] = "$closure$";
  const size_t plen = sizeof(kPrefix) - 1;
  return (size_t)(loc->end.offset - loc->begin.offset) >= plen &&
         memcmp(loc->begin.offset, kPrefix, plen) == 0;
}

/* 函数值挂载条目验证（批 26 机械渲染）：注册挂载 var 消歧符号
   （<hash>_<name>_m），类型走 tr_type；构造元素须具名有值——
   $callee 字段值须为 LITERAL_IDENTIFIER（不验 lookup：挂载先于
   追加函数注册进表，前向引用，渲染期由 printer 消解），其余字段
   值走 tr_module_var_init 白名单。落 C static struct + 函数指针
   初始化器（printer 挂载渲段消费）。 */
static bool tr_func_value_mount(cbe_ctx_t *ctx, node_t *stmt) {
  node_t *name = stmt_var_node_get_name(stmt);
  if (!name) {
    return cbe_fail_unsupported(ctx, stmt, "anonymous func-value mount");
  }
  char *name_text = loc_text_dup(ctx, name);
  if (!name_text) {
    return cbe_fail_unsupported(
        ctx, stmt, "func-value mount name missing location");
  }
  string_t *symbol = cbe_naming_var_symbol(ctx, name_text);
  if (!symbol) {
    allocator_free(ctx->a, (void **)&name_text);
    return cbe_fail_unsupported(
        ctx, stmt, "unanchored module func-value mount (module_hash missing)");
  }
  delete_string(&symbol);
  allocator_free(ctx->a, (void **)&name_text);
  node_t *type = stmt_var_node_get_type(stmt);
  if (!type) {
    return cbe_fail_unsupported(ctx, stmt, "func-value mount missing type");
  }
  if (!tr_type(ctx, type)) {
    return false;
  }
  node_t *value = stmt_var_node_get_value(stmt);
  size_t count = construct_node_get_elem_count(value);
  for (size_t i = 0; i < count; i++) {
    node_t *elem = construct_node_get_elem(value, i);
    if (!elem || node_get_kind(elem) != CLUX_NODE_EXPR_CONSTRUCT_FIELD) {
      return cbe_fail_unsupported(
          ctx, elem ? elem : value, "func-value mount element without field");
    }
    node_t *fname = construct_field_node_get_name(elem);
    node_t *fvalue = construct_field_node_get_value(elem);
    if (!fname || !fvalue) {
      return cbe_fail_unsupported(
          ctx, elem, "unnamed or valueless func-value mount field");
    }
    /* $callee 字段值须为函数名标识符——挂载先于追加函数注册，前向
       引用，不验 lookup（printer R3 渲染期消解）。 */
    if (loc_text_is(fname, "$callee")) {
      if (node_get_kind(fvalue) != CLUX_NODE_LITERAL_IDENTIFIER) {
        return cbe_fail_unsupported(
            ctx, fvalue, "$callee field value is not a function name");
      }
      continue;
    }
    if (!tr_module_var_init(ctx, fvalue, "func-value mount")) {
      return false;
    }
  }
  return true;
}

/* 模块级 var 验证（D7）：直接转写为 .c 顶层 C 静态初始化器定义，
   零运行期初始化代码（禁止 init 包装函数）；名字由 cbe_transform
   预扫描注册（&b 前向引用可命中）。export var 显式拒绝（.h extern
   声明不在 M2-4 范围）；comptime/装饰器与局部 var 同由拒绝。 */
static bool tr_module_var(cbe_ctx_t *ctx, node_t *stmt) {
  node_t *name = stmt_var_node_get_name(stmt);
  if (!name) {
    return cbe_fail_unsupported(ctx, stmt, "anonymous module-level var");
  }
  char *name_text = loc_text_dup(ctx, name);
  if (!name_text) {
    return cbe_fail_unsupported(
        ctx, stmt, "module-level var name missing source location");
  }
  if (!cbe_naming_lookup(ctx, name_text)) {
    allocator_free(ctx->a, (void **)&name_text);
    return cbe_fail_unsupported(
        ctx,
        stmt,
        "module-level var of unanchored module (missing module_hash)");
  }
  bool ok;
  if (stmt_var_node_get_export(stmt)) {
    ok = tr_var_init_fail(ctx, stmt, name_text, "export variable unsupported");
  } else if (stmt_var_node_get_comptime(stmt)) {
    ok =
        tr_var_init_fail(ctx, stmt, name_text, "comptime variable unsupported");
  } else if (stmt_var_node_get_decorator_count(stmt) > 0) {
    ok = tr_var_init_fail(
        ctx, stmt, name_text, "decorated variable unsupported");
  } else if (!stmt_var_node_get_type(stmt)) {
    ok = tr_var_init_fail(ctx, stmt, name_text, "missing type annotation");
  } else if (!stmt_var_node_get_value(stmt)) {
    ok = tr_var_init_fail(ctx, stmt, name_text, "missing initializer");
  } else {
    ok = tr_type(ctx, stmt_var_node_get_type(stmt)) &&
         tr_module_var_init(ctx, stmt_var_node_get_value(stmt), name_text);
  }
  allocator_free(ctx->a, (void **)&name_text);
  return ok;
}

/* ---- 入口协议（M2-6 D6）：名为 main 的顶层函数 = 模块入口 ---- */

/* 入口校验失败报错（英文，非"尚不支持"通道——入口协议是语义约束
   不是能力缺口）：统一文案含标准签名提示。 */
static bool tr_entry_fail(cbe_ctx_t *ctx, node_t *node) {
  clux_error_t *error = create_error(ctx->a,
                                     node ? node_get_location(node) : NULL,
                                     "entry 'main' must be exported with "
                                     "signature 'func main(args: []str): i32'");
  if (error) {
    vec_push(ctx->errors, error);
  }
  return false;
}

/* 入口模块判定+签名校验：顶层存在名为 main 的 STMT_FUNC 即入口模块
   （transform 登记 ctx->entry_main，printer 生成 cluxrt_entry 跳板）；
   无 main = 库模块，不校验不生成跳板（"无 main → build 报错"归
   M3-2 build 聚合层——build 知道入口文件）。校验：export 槽非空、
   恰 1 形参且类型为 []str 切片（symbol 精确 "[]"，排除 [N]T）、
   返回类型 i32。 */
static bool tr_entry_check(cbe_ctx_t *ctx, node_t *entry) {
  if (!stmt_func_node_get_export(entry)) {
    return tr_entry_fail(ctx, entry);
  }
  node_t *decl = stmt_func_node_get_func_decl(entry);
  node_t *params = decl ? func_decl_node_get_params(decl) : NULL;
  vec_t *children = params ? node_get_children(params) : NULL;
  if (!decl || !params || !children || vec_get_size(children) != 1) {
    return tr_entry_fail(ctx, entry);
  }
  node_t *param_type = func_param_node_get_type((node_t *)vec_get(children, 0));
  bool slice_str =
      param_type && node_get_kind(param_type) == CLUX_NODE_EXPR_BINARY;
  if (slice_str) {
    node_t *left = binary_node_get_left(param_type);
    node_t *right = binary_node_get_right(param_type);
    node_t *symbol = binary_node_get_symbol(param_type);
    slice_str = !left && right && symbol && loc_text_is(symbol, "[]") &&
                loc_text_is(right, "str");
  }
  if (!slice_str) {
    return tr_entry_fail(ctx, entry);
  }
  node_t *ret = func_decl_node_get_return(decl);
  if (!ret || !loc_text_is(ret, "i32")) {
    return tr_entry_fail(ctx, entry);
  }
  return true;
}

/* ---- 入口：顶层白名单 + 逐函数验证/注册 ---- */

bool cbe_transform(cbe_ctx_t *ctx, vec_t *decls) {
  if (!ctx || !decls) {
    return false;
  }
  size_t count = vec_get_size(decls);
  /* 预扫描注册模块级 var 名（M2-4）：指针模式（&b）允许前向引用——
     名字须先进消解表（幂等），主循环再逐项验证。 */
  for (size_t i = 0; i < count; i++) {
    node_t *stmt = (node_t *)vec_get(decls, i);
    if (node_get_kind(stmt) != CLUX_NODE_STMT_VAR ||
        tr_is_func_value_mount(stmt) || stmt_var_node_get_comptime(stmt)) {
      continue;
    }
    char *name_text = loc_text_dup(ctx, stmt_var_node_get_name(stmt));
    if (!name_text) {
      continue; /* 无名/缺源位置：主循环报错 */
    }
    string_t *symbol = cbe_naming_module_symbol(ctx, name_text);
    if (symbol) {
      delete_string(&symbol);
    }
    allocator_free(ctx->a, (void **)&name_text);
  }
  for (size_t i = 0; i < count; i++) {
    node_t *stmt = (node_t *)vec_get(decls, i);
    switch (node_get_kind(stmt)) {
    case CLUX_NODE_STMT_FUNC:
      /* M2-7b 批 7：comptime 函数是编译期实体，C 输出零运行期足迹
         （调用点已在管线语义期消解），跳过不产 C 代码。 */
      if (stmt_func_node_get_comptime(stmt)) {
        break;
      }
      /* M2-7b 批 8：泛型函数是模板原式——单态化实例已物化为具体函数，
         原式零 C 足迹，跳过。 */
      if (func_decl_node_get_generics(stmt_func_node_get_func_decl(stmt))) {
        break;
      }
      if (!tr_func(ctx, stmt)) {
        return false;
      }
      /* D6：名为 main 的顶层函数 = 模块入口（首个命中），主循环
         收口后走 tr_entry_check 强校验。 */
      if (!ctx->entry_main) {
        node_t *name =
            func_decl_node_get_name(stmt_func_node_get_func_decl(stmt));
        char *text = name ? loc_text_dup(ctx, name) : NULL;
        if (text && strcmp(text, "main") == 0) {
          ctx->entry_main = stmt;
        }
        allocator_free(ctx->a, (void **)&text);
      }
      break;
    case CLUX_NODE_STMT_STRUCT:
    case CLUX_NODE_STMT_UNION:
      /* M2-7b 批 10：泛型类型声明是模板原式——solidify 已物化具体
         实例，原式零 C 足迹，跳过（printer pass1 同判据）。 */
      if (tr_is_generic_type_decl(stmt)) {
        break;
      }
      switch (node_get_kind(stmt)) {
      case CLUX_NODE_STMT_STRUCT:
        if (!tr_struct(ctx, stmt)) {
          return false;
        }
        break;
      default:
        if (!tr_union(ctx, stmt)) {
          return false;
        }
        break;
      }
      break;
    case CLUX_NODE_STMT_ENUM:
      /* M2-7b 批 4：枚举——整型 typedef + 匿名 enum 常量。 */
      if (!tr_enum(ctx, stmt)) {
        return false;
      }
      break;
    case CLUX_NODE_STMT_TYPE:
      /* M2-7b：类型别名 type Name = T;——typedef 行。 */
      if (!tr_type_alias(ctx, stmt)) {
        return false;
      }
      break;
    case CLUX_NODE_STMT_BITFIELD:
      /* #520：位域声明——C 位域 typedef（printer 渲段消费，
         与引擎 C 分仓布局逐位一致，白皮书 §10.7）。 */
      if (!tr_bitfield(ctx, stmt)) {
        return false;
      }
      break;
    case CLUX_NODE_STMT_VAR:
      /* M2-7b 批 26：函数值挂载条目（闭包退化产物）落 C static
         struct——挂载渲段消费 c_symbol_var，机械渲染不再跳过。 */
      if (tr_is_func_value_mount(stmt)) {
        if (!tr_func_value_mount(ctx, stmt)) {
          return false;
        }
        break;
      }
      /* M2-7b 批 7：comptime var 是编译期实体——零 C 代码足迹，
         跳过（值已在管线语义期消费）。 */
      if (stmt_var_node_get_comptime(stmt)) {
        break;
      }
      if (!tr_module_var(ctx, stmt)) {
        return false;
      }
      break;
    case CLUX_NODE_STMT_IMPORT:
      /* US202612160001 T3.3：import 语句零 C body 足迹——include 由
         printer 按 §5.25 规则 1a 镜像翻译（src/ 前缀，-I<out> 锚点）。 */
      break;
    case CLUX_NODE_STMT_EXTERN_LIB:
      /* US202612170002 T1.3：extern lib 零渲染——lib 装载是 clux 侧
         语义（alias 不进 C 符号名），动态库解析不在 C 后端职责内。 */
      break;
    case CLUX_NODE_STMT_EXTERN_CFUNC:
    case CLUX_NODE_STMT_EXTERN_VAR:
      /* US202612170002 T1.3：extern 原型/声明零 transform 足迹——
         printer 声明区直接遍历视图渲 `extern <ret> <name>(<params>);`
         / `extern <type> <name>;`（自包含原型，不依赖链接器布局）。 */
      break;
    case CLUX_NODE_STMT_INTERFACE:
      /* M2-7b 批 8：interface 是约束位置实体（仅 T: I 槽消费），
         约束在管线语义期已判定，C 输出零足迹。#529 起豁免判据
         前移入口趟（va_skip_top），此处保留双保险拒不住非顶层
         残留（白名单趟已拦截，理论不可达）。 */
      break;
    default:
      return cbe_fail_unsupported(ctx, stmt, cbe_kind_desc(stmt));
    }
  }
  /* 入口模块收口校验（D6）：无 main = 库模块，不校验不生成跳板。 */
  if (ctx->entry_main && !tr_entry_check(ctx, ctx->entry_main)) {
    return false;
  }
  return true;
}

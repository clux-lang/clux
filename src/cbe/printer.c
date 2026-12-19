/* printer.c——C AST → C11 文本 + 落盘（US202612100001 delta-design
   D5/D8），拆分后保留共享文本工具、落盘工具与 cbe_printer 主流程
   （M2-1 后拆分）。类型渲染/类型定义在 printer_type.c、表达式在
   printer_expr.c、语句/签名在 printer_stmt.c；跨文件共享契约见
   include/cbe/printer_internal.h。原算法语义全述（M2-2 扩展）：
   职责：标量类型映射（D4）、缩进布局、运算符优先级最小加括号、
   顶层类型定义渲染（export→.h、非 export→.c 头部；字段嵌套 []T/?T
   渲染期注册值 typedef 到收集串，组装序保证"值 typedef→类型定义→
   函数原型"的 C 编译序）、非 export 函数 static 前置声明合成
   （产物侧结构，M1-1 定夺不进 parser）、.c/.h 落盘
   （<out>/src/<module>.c/.h）；printer 收口运算符白名单（未收录
   运算符显式报错，禁止静默兜底原文输出）；调用点/定义名经
   cbe_naming_lookup 换模块前缀名；export→.h 原型+外部链接、
   非 export→static 前置声明+static 定义。 */
#include "cbe/printer_internal.h"
#include "cbe/transform_internal.h" /* tr_is_func_value_mount（M2-7b） */
#include "parser/node_binary.h"
#include "parser/node_builtin.h"
#include "parser/node_call.h"
#include "parser/node_construct.h"
#include "parser/node_construct_field.h"
#include "parser/node_func_decl.h"
#include "parser/node_func_param.h"
#include "parser/node_group.h"
#include "parser/node_stmt_bitfield.h"
#include "parser/node_stmt_enum.h"
#include "parser/node_stmt_type.h"
#include "parser/node_stmt_func.h"
#include "parser/node_stmt_import.h"
#include "parser/node_stmt_struct.h"
#include "parser/node_stmt_union.h"
#include "parser/node_stmt_var.h"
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

/* ---- 共享文本工具（所有拆分文件复用） ---- */

bool pr_out_str(pr_t *pr, const char *text) {
  return string_append_cstr(pr->out, text) != (size_t)-1;
}

void pr_out_indent(pr_t *pr) {
  for (int i = 0; i < pr->depth; i++) {
    string_append_cstr(pr->out, "  ");
  }
}

/* location 无效返回 false（叶子渲染依赖源码区间文本）。 */
bool loc_valid(const location_t *loc) {
  return loc && loc->begin.offset && loc->end.offset &&
         loc->end.offset >= loc->begin.offset;
}

/* 源码区间文本与给定字面量全等比较。 */
bool pr_loc_is(node_t *node, const char *text) {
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
bool pr_append_loc(pr_t *pr, node_t *node) {
  const location_t *loc = node_get_location(node);
  if (!loc_valid(loc)) {
    return cbe_fail_unsupported(pr->ctx, node, "token missing source location");
  }
  size_t len = (size_t)(loc->end.offset - loc->begin.offset);
  string_append(pr->out, loc->begin.offset, len);
  return true;
}

/* clux 数字字面量类型后缀全集（M2-1 标量族同源）：尾部字面命中且
   剥后余非空即剥除——类型信息由声明/推断侧承载，C 字面量无后缀。
   后缀全为 clux 类型关键字，数字部分首字符恒为数字或小数点，十六
   进制值域字母 (A-F) 恒小写不与后缀冲突。 */
static const char *const kNumericSuffixes[] = {
    "usize",
    "isize",
    "u64",
    "u32",
    "u16",
    "u8",
    "i64",
    "i32",
    "i16",
    "i8",
    "f64",
    "f32",
};

/* 数字字面量渲染（M2-7b 批 24c）：过滤 clux 数字分隔符 '（C11 无此
   语法）+ 剥除类型后缀（0usize → 0；1'5i32 → 15；2.5f32 → 2.5）。 */
bool pr_append_numeric(pr_t *pr, node_t *node) {
  const location_t *loc = node_get_location(node);
  if (!loc_valid(loc)) {
    return cbe_fail_unsupported(
        pr->ctx, node, "numeric literal missing source location");
  }
  const char *begin = loc->begin.offset;
  const char *end = loc->end.offset;
  for (size_t i = 0; i < sizeof(kNumericSuffixes) / sizeof(kNumericSuffixes[0]);
       i++) {
    size_t n = strlen(kNumericSuffixes[i]);
    if ((size_t)(end - begin) > n &&
        memcmp(end - n, kNumericSuffixes[i], n) == 0 &&
        (isdigit((unsigned char)begin[0]) || begin[0] == '.')) {
      end -= n;
      break;
    }
  }
  for (const char *p = begin; p < end; p++) {
    if (*p != '\'') {
      string_push(pr->out, *p);
    }
  }
  return true;
}

/* 按源码区间文本查消解表（只查不注册）：命中返条目借用，未命中 NULL。
   临时键走 allocator 通道，查前申请查后释放。 */
cbe_name_entry_t *pr_lookup_loc(cbe_ctx_t *ctx, node_t *node) {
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

/* ---- 批 26 机械渲染：R4 局部名集合 + R2 标识符消解 ---- */

/* 两标识符节点源码区间文本全等比较（R4 局部名命中判定）。 */
static bool pr_loc_text_equal(node_t *a, node_t *b) {
  const location_t *la = node_get_location(a);
  const location_t *lb = node_get_location(b);
  if (!loc_valid(la) || !loc_valid(lb)) {
    return false;
  }
  size_t len_a = (size_t)(la->end.offset - la->begin.offset);
  size_t len_b = (size_t)(lb->end.offset - lb->begin.offset);
  return len_a == len_b &&
         memcmp(la->begin.offset, lb->begin.offset, len_a) == 0;
}

/* 标识符渲名消解（R2/R4）：R4 局部名集合命中渲原文（局部 var/形参
   与模块级符号无前缀关系）；未命中走消解表——挂载 var 符号
   （c_symbol_var）优先（值位置标识符语义），再函数符号（c_symbol），
   miss 渲原文（外模块/内建）。 */
bool pr_append_ident(pr_t *pr, node_t *ident) {
  if (pr->locals) {
    size_t count = vec_get_size(pr->locals);
    for (size_t i = 0; i < count; i++) {
      if (pr_loc_text_equal((node_t *)vec_get(pr->locals, i), ident)) {
        return pr_append_loc(pr, ident);
      }
    }
  }
  cbe_name_entry_t *entry = pr_lookup_loc(pr->ctx, ident);
  if (entry) {
    if (entry->c_symbol_var) {
      return pr_out_str(pr, string_get_data(entry->c_symbol_var));
    }
    if (entry->c_symbol) {
      return pr_out_str(pr, string_get_data(entry->c_symbol));
    }
  }
  return pr_append_loc(pr, ident);
}

/* 递归收集体内局部名（STMT_VAR 名 node 指针平面入集合）。 */
static void pr_locals_collect(pr_t *pr, node_t *node) {
  if (!node) {
    return;
  }
  if (node_get_kind(node) == CLUX_NODE_STMT_VAR) {
    node_t *name = stmt_var_node_get_name(node);
    if (name) {
      vec_push(pr->locals, name);
    }
  }
  vec_t *children = node_get_children(node);
  size_t count = children ? vec_get_size(children) : 0;
  for (size_t i = 0; i < count; i++) {
    pr_locals_collect(pr, (node_t *)vec_get(children, i));
  }
}

/* R4 局部名集合按函数重建：清空后收集形参名 + 体内所有 STMT_VAR 名
   （node 指针平面收集，渲染期按区间文本比对）。 */
void pr_locals_reset(pr_t *pr, node_t *func_stmt) {
  if (!pr->locals) {
    return;
  }
  while (vec_get_size(pr->locals) > 0) {
    vec_erase(pr->locals, 0);
  }
  if (!func_stmt) {
    return;
  }
  node_t *decl = stmt_func_node_get_func_decl(func_stmt);
  if (!decl) {
    return;
  }
  node_t *params = func_decl_node_get_params(decl);
  vec_t *children = params ? node_get_children(params) : NULL;
  size_t count = children ? vec_get_size(children) : 0;
  for (size_t i = 0; i < count; i++) {
    node_t *param = (node_t *)vec_get(children, i);
    node_t *pname = func_param_node_get_name(param);
    if (pname) {
      vec_push(pr->locals, pname);
    }
  }
  pr_locals_collect(pr, func_decl_node_get_body(decl));
}

/* ---- 批 32 unused-parameter 治理：函数体引用扫描 + (void)p; 发射 ---- */

/* 函数体子树引用扫描：体内任意标识符与形参名源码区间文本相同即视为
   已引用；location 无效的标识符保守视为引用（合成节点不做漏判赌注）。
   嵌套函数（STMT_FUNC 包装/EXPR_FUNC_DECL 声明本体）子树整体跳过
   ——内层函数体属独立作用域，其形参与外层无涉；闭包对外层形参的
   捕获发生在挂载点（外层体内构造 env 初始化器），不影响此判定。 */
static bool pr_body_refs_name(node_t *node, node_t *name) {
  if (!node) {
    return false;
  }
  node_kind_t kind = node_get_kind(node);
  if (kind == CLUX_NODE_STMT_FUNC || kind == CLUX_NODE_EXPR_FUNC_DECL) {
    return false;
  }
  if (kind == CLUX_NODE_LITERAL_IDENTIFIER) {
    const location_t *loc = node_get_location(node);
    return !loc_valid(loc) || pr_loc_text_equal(node, name);
  }
  vec_t *children = node_get_children(node);
  size_t count = children ? vec_get_size(children) : 0;
  for (size_t i = 0; i < count; i++) {
    if (pr_body_refs_name((node_t *)vec_get(children, i), name)) {
      return true;
    }
  }
  return false;
}

/* T2.2b env 首参 ABI：函数体 clux_env 使用扫描——精确镜像 printer_expr.c
   渲染期注入判据（调用点注入 clux_env 首实参的构造即 clux_env 引用点，
   AST 文本永不出现合成名，不能按文本扫）：
   ① EXPR_CALL 且 callee 非标识符（$callee invoke 链等）→ 恒注入；
   ② EXPR_CALL 且 callee 标识符命中消解表（clux 函数）→ 注入；
   miss 但带 <module_hash>_ 前缀（跨模块 clux 函数，名字注册在定义方
   模块表）→ 注入；裸名 miss（FFI cfunc/cluxrt 内建）豁免不注入，
   实参子树继续扫；
   ③ #len class 通道（TYPE 槽命中消解表或带模块前缀）渲
   sym(clux_env, v) 同注入。
   嵌套函数子树整体跳过（独立 clux_env 链，镜像 pr_body_refs_name）。 */
static bool pr_body_uses_env(pr_t *pr, node_t *node) {
  if (!node) {
    return false;
  }
  node_kind_t kind = node_get_kind(node);
  if (kind == CLUX_NODE_STMT_FUNC || kind == CLUX_NODE_EXPR_FUNC_DECL) {
    return false;
  }
  if (kind == CLUX_NODE_EXPR_CALL) {
    node_t *callee = call_node_get_callee(node);
    if (callee &&
        (node_get_kind(callee) != CLUX_NODE_LITERAL_IDENTIFIER ||
         pr_lookup_loc(pr->ctx, callee) || pr_loc_is_module_prefixed(callee))) {
      return true;
    }
  } else if (kind == CLUX_NODE_EXPR_BUILTIN) {
    node_t *name = builtin_node_get_name(node);
    node_t *channel = builtin_node_get_type(node);
    if (name && channel && pr_loc_is(name, "len") &&
        (pr_lookup_loc(pr->ctx, channel) ||
         pr_loc_is_module_prefixed(channel))) {
      return true;
    }
  }
  vec_t *children = node_get_children(node);
  size_t count = children ? vec_get_size(children) : 0;
  for (size_t i = 0; i < count; i++) {
    if (pr_body_uses_env(pr, (node_t *)vec_get(children, i))) {
      return true;
    }
  }
  return false;
}

/* 未引用形参名集合按函数重建：清空后逐形参扫描函数体（形参名
   location 无效跳过——无法文本比对也不渲名），未引用者入
   void_params，pr_block 开括号后发射 "  (void)<name>;\n"
   （-Wunused-parameter 治理；$env/self 等合成形参同通道）。
   T2.2b env 首参 ABI：合成 clux_env 不在 AST 形参表，走
   pr_body_uses_env 镜像注入判据扫描，未引用置 void_env
   （pr_block 同通道发射）。 */
void pr_unused_params_reset(pr_t *pr, node_t *func_stmt) {
  if (!pr->void_params) {
    return;
  }
  while (vec_get_size(pr->void_params) > 0) {
    vec_erase(pr->void_params, 0);
  }
  pr->void_env = false;
  if (!func_stmt) {
    return;
  }
  node_t *decl = stmt_func_node_get_func_decl(func_stmt);
  if (!decl) {
    return;
  }
  node_t *body = func_decl_node_get_body(decl);
  if (!body) {
    return;
  }
  if (!pr_body_uses_env(pr, body)) {
    pr->void_env = true;
  }
  node_t *params = func_decl_node_get_params(decl);
  vec_t *children = params ? node_get_children(params) : NULL;
  size_t count = children ? vec_get_size(children) : 0;
  for (size_t i = 0; i < count; i++) {
    node_t *param = (node_t *)vec_get(children, i);
    node_t *pname = func_param_node_get_name(param);
    if (pname && loc_valid(node_get_location(pname)) &&
        !pr_body_refs_name(body, pname)) {
      vec_push(pr->void_params, pname);
    }
  }
}

/* symbol 区间文本首 '[' 尾 ']'（[]T 切片/[N]T 数组共用前缀形态，
   "[]" 与 "[2]" 均命中；切片/数组由左子是否缺失区分——transform
   已固化左子缺失=切片，printer 白名单同型收口）。 */
bool pr_loc_is_brackets(node_t *node) {
  const location_t *loc = node ? node_get_location(node) : NULL;
  if (!loc || !loc->begin.offset || !loc->end.offset ||
      loc->end.offset < loc->begin.offset + 2) {
    return false;
  }
  size_t len = (size_t)(loc->end.offset - loc->begin.offset);
  return loc->begin.offset[0] == '[' && loc->begin.offset[len - 1] == ']';
}

/* T2.2b 跨模块 clux 符号形态判别（详契约见 printer_internal.h）：
   "<module_hash>_"（8 hex + '_'）前缀命中=跨模块 clux 函数，
   注入通道与 FFI cfunc 裸名豁免通道由此分野。 */
bool pr_loc_is_module_prefixed(node_t *node) {
  const location_t *loc = node ? node_get_location(node) : NULL;
  if (!loc || !loc->begin.offset || !loc->end.offset ||
      loc->end.offset < loc->begin.offset + 9) {
    return false;
  }
  for (size_t i = 0; i < 8; i++) {
    char c = loc->begin.offset[i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
      return false;
    }
  }
  return loc->begin.offset[8] == '_';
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
    clux_error_t *error = create_error(
        ctx->a, NULL, "failed to write C backend output: %s", path);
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
    clux_error_t *error = create_error(
        ctx->a, NULL, "failed to write C backend output: %s", path);
    if (error) {
      vec_push(ctx->errors, error);
    }
  }
  return ok;
}

/* 读文件全量进 string_t（"rb"）。失败走错误通道（NULL 位置：产物侧
   错误无源位置）；fread 短读按失败处理。 */
static bool pr_read_file(cbe_ctx_t *ctx, const char *path, string_t *out) {
  FILE *file = fopen(path, "rb");
  if (!file) {
    clux_error_t *error =
        create_error(ctx->a, NULL, "C backend runtime read failed: %s", path);
    if (error) {
      vec_push(ctx->errors, error);
    }
    return false;
  }
  char buffer[4096];
  size_t count = 0;
  bool ok = true;
  while ((count = fread(buffer, 1, sizeof(buffer), file)) > 0) {
    if (string_append(out, buffer, count) == (size_t)-1) {
      ok = false;
      break;
    }
  }
  if (ok && ferror(file)) {
    ok = false;
  }
  if (fclose(file) != 0) {
    ok = false;
  }
  if (!ok) {
    clux_error_t *error =
        create_error(ctx->a, NULL, "C backend runtime read failed: %s", path);
    if (error) {
      vec_push(ctx->errors, error);
    }
  }
  return ok;
}

/* cluxrt 复制（M2-7 收口，D8 分层布局）：源码树 runtime/cluxrt.c/h
   逐字复制进 <out>/runtime/——产物目录自包含，不依赖源码树。源路径
   由构建期 CLUX_RUNTIME_DIR 宏注入（CMake），失败走错误通道。 */
static void pr_append_dir(string_t *out, const char *dir, const char *rel);
static bool pr_copy_runtime(cbe_ctx_t *ctx) {
  static const char *const files[] = {"cluxrt.c", "cluxrt.h"};
  string_t *runtime_dir = create_string(ctx->a);
  string_t *src = create_string(ctx->a);
  string_t *dst = create_string(ctx->a);
  string_t *content = create_string(ctx->a);
  bool ok = runtime_dir && src && dst && content;
  if (ok) {
    pr_append_dir(runtime_dir, ctx->output_dir, "runtime");
    ok = pr_mkdir_p(ctx, string_get_data(runtime_dir));
  }
  for (size_t i = 0; ok && i < sizeof(files) / sizeof(files[0]); i++) {
    string_assign(src, CLUX_RUNTIME_DIR, strlen(CLUX_RUNTIME_DIR));
    string_append_cstr(src, "/");
    string_append_cstr(src, files[i]);
    string_assign(
        dst, string_get_data(runtime_dir), string_get_size(runtime_dir));
    string_append_cstr(dst, "/");
    string_append_cstr(dst, files[i]);
    ok = pr_read_file(ctx, string_get_data(src), content) &&
         pr_write_file(ctx, string_get_data(dst), content);
    string_clear(content);
  }
  delete_string(&runtime_dir);
  delete_string(&src);
  delete_string(&dst);
  delete_string(&content);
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

/* ---- 模块级 var 渲染（M2-4 D7：.c 顶层 C 静态初始化器） ---- */

/* 地址常量依赖（初始化器中 &var 操作数）是否全部已渲？递归走初始
   化器表达式，收集一元 & 的操作数消解表条目，按表条目指针同一性
   与已渲集合比对。查表 miss 为不变量破坏（transform 预扫描已注册
   + tr_module_var_init 已验证），走错误通道。 */
static bool pr_var_deps_ready(pr_t *pr,
                              node_t *expr,
                              cbe_name_entry_t **rendered,
                              size_t rendered_count,
                              bool *ready) {
  if (node_get_kind(expr) == CLUX_NODE_EXPR_GROUP) {
    node_t *inner = group_node_get_expr(expr);
    return !inner ||
           pr_var_deps_ready(pr, inner, rendered, rendered_count, ready);
  }
  if (node_get_kind(expr) != CLUX_NODE_EXPR_BINARY) {
    return true; /* 字面量常量等无 & 依赖（transform 已白名单收口） */
  }
  node_t *left = binary_node_get_left(expr);
  node_t *right = binary_node_get_right(expr);
  node_t *symbol = binary_node_get_symbol(expr);
  if (!left && right && symbol && pr_loc_is(symbol, "&") &&
      node_get_kind(right) == CLUX_NODE_LITERAL_IDENTIFIER) {
    cbe_name_entry_t *dep = pr_lookup_loc(pr->ctx, right);
    if (!dep) {
      return cbe_fail_unsupported(pr->ctx,
                                  right,
                                  "unregistered name in module-level var "
                                  "initializer");
    }
    for (size_t i = 0; i < rendered_count; i++) {
      if (rendered[i] == dep) {
        return true;
      }
    }
    *ready = false;
    return true;
  }
  if (left && !pr_var_deps_ready(pr, left, rendered, rendered_count, ready)) {
    return false;
  }
  if (right && !pr_var_deps_ready(pr, right, rendered, rendered_count, ready)) {
    return false;
  }
  return true;
}

/* 单条模块级 var：static <type> <模块前缀名> = <初始化器>;。
   名字经消解表换模块前缀名（transform 预扫描注册）。 */
static bool pr_module_var_line(pr_t *pr, node_t *stmt) {
  node_t *type = stmt_var_node_get_type(stmt);
  node_t *value = stmt_var_node_get_value(stmt);
  cbe_name_entry_t *entry =
      pr_lookup_loc(pr->ctx, stmt_var_node_get_name(stmt));
  if (!entry) {
    return cbe_fail_unsupported(
        pr->ctx,
        stmt,
        "unregistered module-level var name (missing from resolution table)");
  }
  if (!pr_out_str(pr, "static ") || !pr_type(pr, type)) {
    return false;
  }
  size_t sz = string_get_size(pr->out);
  if (sz == 0 || string_get(pr->out, sz - 1) != '*') {
    string_push(pr->out, ' ');
  }
  return pr_out_str(pr, string_get_data(entry->c_symbol)) &&
         pr_out_str(pr, " = ") && pr_expr_min(pr, value, PR_PREC_ASSIGN) &&
         pr_out_str(pr, ";\n");
}

/* 模块级 var 段渲染（D7）：拓扑序——& 依赖的被引用者先渲（C 要求
   名字先定义后使用；地址常量语义与渲序无关，重排安全），声明序为
   遍历基线，贪心轮扫；一轮无进展 = 依赖环（非地址常量依赖
   tr_module_var_init 已拒），显式报错。渲到 pr->out。 */
static bool pr_module_vars(pr_t *pr, vec_t *decls, size_t count) {
  size_t var_count = 0;
  for (size_t i = 0; i < count; i++) {
    node_t *stmt = (node_t *)vec_get(decls, i);
    /* M2-7b：函数值挂载条目（闭包退化产物）零 C 代码足迹，与
       transform 主循环同判据跳过（双层跳过原则）。 */
    if (node_get_kind(stmt) == CLUX_NODE_STMT_VAR &&
        !tr_is_func_value_mount(stmt) && !stmt_var_node_get_comptime(stmt)) {
      var_count++;
    }
  }
  if (var_count == 0) {
    return true;
  }
  node_t **vars =
      (node_t **)allocator_alloc(pr->ctx->a, var_count * sizeof(node_t *));
  cbe_name_entry_t **rendered = (cbe_name_entry_t **)allocator_alloc(
      pr->ctx->a, var_count * sizeof(cbe_name_entry_t *));
  bool *done = (bool *)allocator_alloc(pr->ctx->a, var_count * sizeof(bool));
  bool ok = vars && rendered && done;
  if (ok) {
    size_t n = 0;
    for (size_t i = 0; i < count; i++) {
      node_t *stmt = (node_t *)vec_get(decls, i);
      if (node_get_kind(stmt) == CLUX_NODE_STMT_VAR &&
          !tr_is_func_value_mount(stmt) && !stmt_var_node_get_comptime(stmt)) {
        vars[n] = stmt;
        done[n] = false;
        n++;
      }
    }
    size_t rendered_count = 0;
    size_t remaining = var_count;
    while (ok && remaining > 0) {
      bool progress = false;
      for (size_t i = 0; i < var_count && ok; i++) {
        if (done[i]) {
          continue;
        }
        bool ready = true;
        ok = pr_var_deps_ready(pr,
                               stmt_var_node_get_value(vars[i]),
                               rendered,
                               rendered_count,
                               &ready);
        if (!ok || !ready) {
          continue;
        }
        ok = pr_module_var_line(pr, vars[i]);
        if (!ok) {
          break;
        }
        done[i] = true;
        rendered[rendered_count++] =
            pr_lookup_loc(pr->ctx, stmt_var_node_get_name(vars[i]));
        remaining--;
        progress = true;
      }
      if (ok && !progress) {
        node_t *cyc = NULL;
        for (size_t i = 0; i < var_count; i++) {
          if (!done[i]) {
            cyc = vars[i];
            break;
          }
        }
        ok = cbe_fail_unsupported(
            pr->ctx, cyc, "module-level var static initializer cycle");
        break;
      }
    }
  }
  allocator_free(pr->ctx->a, (void **)&vars);
  allocator_free(pr->ctx->a, (void **)&rendered);
  allocator_free(pr->ctx->a, (void **)&done);
  return ok;
}

/* ---- 模块级函数值挂载渲段（批 26 机械渲染） ---- */

/* 挂载条目渲 C 文件作用域静态定义：static <type> <挂载 var 符号> =
   <构造表达式>;。名字经消解表取挂载 var 符号（c_symbol_var，
   transform 挂载验证批注册）；$callee 字段值由 R3 特判渲函数符号。
   渲到 pr->out（主流程切 fns_buf：前置声明后、函数定义前——C 文件
   作用域声明先于使用，初始化器引用的函数符号已由前置声明覆盖）。 */
/* T3.1 联动：挂载 var 归属函数查 UNUSED 槽——初始化器 $callee 字段
   标识符与函数名源码区间文本比对（挂载 var 名=<函数名>_m，批 26 双
   符号消歧）。归属函数不可达（UNUSED 槽 presence）时挂载 var 同为
   死变量（cc -Wunused-variable 同门禁），挂载渲与函数定义同一
   __attribute__((unused)) 标注通道——挂载是 printer 产物侧合成
   结构，不加 AST 槽，归属函数槽经文本比对转查。 */
static bool
pr_mount_func_unused(vec_t *decls, size_t count, node_t *mount_stmt) {
  node_t *value = stmt_var_node_get_value(mount_stmt);
  vec_t *fields = value ? node_get_children(value) : NULL;
  size_t fcount = fields ? vec_get_size(fields) : 0;
  for (size_t i = 0; i < fcount; i++) {
    node_t *field = (node_t *)vec_get(fields, i);
    if (node_get_kind(field) != CLUX_NODE_EXPR_CONSTRUCT_FIELD) {
      continue;
    }
    if (!pr_loc_is(construct_field_node_get_name(field), "$callee")) {
      continue;
    }
    node_t *callee = construct_field_node_get_value(field);
    const location_t *cloc = callee ? node_get_location(callee) : NULL;
    if (!cloc || !loc_valid(cloc)) {
      return false;
    }
    size_t clen = (size_t)(cloc->end.offset - cloc->begin.offset);
    for (size_t j = 0; j < count; j++) {
      node_t *stmt = (node_t *)vec_get(decls, j);
      if (node_get_kind(stmt) != CLUX_NODE_STMT_FUNC) {
        continue;
      }
      node_t *decl = stmt_func_node_get_func_decl(stmt);
      node_t *name = decl ? func_decl_node_get_name(decl) : NULL;
      const location_t *nloc = name ? node_get_location(name) : NULL;
      if (name && nloc && loc_valid(nloc) &&
          (size_t)(nloc->end.offset - nloc->begin.offset) == clen &&
          memcmp(nloc->begin.offset, cloc->begin.offset, clen) == 0) {
        return func_decl_node_get_unused(decl) != NULL;
      }
    }
  }
  return false;
}

static bool pr_func_mounts(pr_t *pr, vec_t *decls, size_t count) {
  size_t mount_count = 0;
  for (size_t i = 0; i < count; i++) {
    node_t *stmt = (node_t *)vec_get(decls, i);
    if (node_get_kind(stmt) == CLUX_NODE_STMT_VAR &&
        tr_is_func_value_mount(stmt)) {
      mount_count++;
    }
  }
  if (mount_count == 0) {
    return true;
  }
  for (size_t i = 0; i < count; i++) {
    node_t *stmt = (node_t *)vec_get(decls, i);
    if (node_get_kind(stmt) != CLUX_NODE_STMT_VAR ||
        !tr_is_func_value_mount(stmt)) {
      continue;
    }
    cbe_name_entry_t *entry =
        pr_lookup_loc(pr->ctx, stmt_var_node_get_name(stmt));
    if (!entry || !entry->c_symbol_var) {
      return cbe_fail_unsupported(
          pr->ctx, stmt, "unregistered func-value mount name");
    }
    if (pr_mount_func_unused(decls, count, stmt) &&
        !pr_out_str(pr, "__attribute__((unused)) ")) {
      return false;
    }
    if (!pr_out_str(pr, "static ") ||
        !pr_type(pr, stmt_var_node_get_type(stmt))) {
      return false;
    }
    size_t sz = string_get_size(pr->out);
    if (sz == 0 || string_get(pr->out, sz - 1) != '*') {
      string_push(pr->out, ' ');
    }
    if (!pr_out_str(pr, string_get_data(entry->c_symbol_var)) ||
        !pr_out_str(pr, " = ") ||
        !pr_expr_min(pr, stmt_var_node_get_value(stmt), PR_PREC_ASSIGN) ||
        !pr_out_str(pr, ";\n")) {
      return false;
    }
  }
  return true;
}

/* ---- 产物组装与主流程 ---- */

/* 类型声明的 export 槽读取（M2-3 可见性批前本层只做二分分流）。 */
static node_t *pr_type_export(node_t *stmt) {
  switch (node_get_kind(stmt)) {
  case CLUX_NODE_STMT_STRUCT:
    return stmt_struct_node_get_export(stmt);
  case CLUX_NODE_STMT_UNION:
    return stmt_union_node_get_export(stmt);
  case CLUX_NODE_STMT_ENUM:
    return stmt_enum_node_get_export(stmt);
  case CLUX_NODE_STMT_TYPE:
    return stmt_type_node_get_export(stmt);
  case CLUX_NODE_STMT_BITFIELD:
    return stmt_bitfield_node_get_export(stmt);
  default:
    return NULL;
  }
}

/* ---- US202612160001 T3.3：import 路径镜像翻译（§5.25 规则 1a）----
   使用方产物对被导入模块头文件的引用由 import 语句镜像翻译而来：
   path 字面量剥引号后相对本模块源码目录（module_name 去最后一段）
   词法归一——"." 段丢弃、".." 段弹栈、越出项目根报错（与模块图
   逃逸门同协议，双保险）——统一加 src/ 前缀与 .h 后缀：
   main 模块 import b from "./lib/b" → #include "src/lib/b.h"。
   全部 include 相对 -I<out> 锚点，cc 无需其它搜索路径。 */
static bool pr_import_mirror(cbe_ctx_t *ctx, node_t *stmt, string_t *out) {
  node_t *path_node = stmt_import_node_get_path(stmt);
  char *raw = path_node ? loc_text_dup(ctx, path_node) : NULL;
  /* 剥字符串字面量首尾引号（token 覆盖含引号，模块图 loc_text_dup
     unquote 同款假设）。 */
  char *text = raw;
  if (text) {
    size_t len = strlen(text);
    if (len >= 2 && text[0] == '"' && text[len - 1] == '"') {
      text[len - 1] = '\0';
      text += 1;
    }
  }
  if (!text || !*text) {
    clux_error_t *error =
        create_error(ctx->a,
                     node_get_location(stmt),
                     "import path literal missing in C include mirror");
    if (error) {
      vec_push(ctx->errors, error);
    }
    allocator_free(ctx->a, (void **)&raw);
    return false;
  }
  /* 模块源码目录基：module_name 最后路径分隔段之前（单文件特例空，
     T3.4 接线后 module_name 为相对源码树路径）。 */
  const char *base = ctx->module_name;
  const char *base_end = base;
  for (const char *p = base; *p; p++) {
    if (*p == '/' || *p == '\\') {
      base_end = p;
    }
  }
  /* 段栈词法归一：base 段直压（模块 key 已归一无 ".."），path 段按
     "."/".." 语义消解；段指针借用 module_name/raw 缓冲（本调用内存域
     内有效）。 */
  vec_t *stack = create_vec(ctx->a);
  bool ok = stack != NULL;
  const char *phases[2] = {base, text};
  size_t phase_len[2] = {(size_t)(base_end - base), strlen(text)};
  for (size_t ph = 0; ph < 2 && ok; ph++) {
    const char *p = phases[ph];
    const char *end = p + phase_len[ph];
    while (p < end && ok) {
      const char *seg = p;
      while (p < end && *p != '/') {
        p++;
      }
      size_t seg_len = (size_t)(p - seg);
      if (p < end) {
        p++;
      }
      if (seg_len == 0 || (seg_len == 1 && seg[0] == '.')) {
        continue;
      }
      if (seg_len == 2 && seg[0] == '.' && seg[1] == '.') {
        if (vec_get_size(stack) == 0) {
          clux_error_t *error = create_error(
              ctx->a,
              node_get_location(stmt),
              "import path escapes project root in C include mirror: '%s'",
              text);
          if (error) {
            vec_push(ctx->errors, error);
          }
          ok = false;
          break;
        }
        vec_pop(stack);
        continue;
      }
      vec_push(stack, (void *)seg);
    }
  }
  if (ok && vec_get_size(stack) == 0) {
    clux_error_t *error =
        create_error(ctx->a,
                     node_get_location(stmt),
                     "import path resolves to project root in C include "
                     "mirror: '%s'",
                     text);
    if (error) {
      vec_push(ctx->errors, error);
    }
    ok = false;
  }
  if (ok) {
    ok = string_append_cstr(out, "#include \"src/") != (size_t)-1;
  }
  size_t seg_count = stack ? vec_get_size(stack) : 0;
  for (size_t i = 0; i < seg_count && ok; i++) {
    const char *seg = (const char *)vec_get(stack, i);
    if (i > 0) {
      ok = string_append_cstr(out, "/") != (size_t)-1;
    }
    while (ok && *seg && *seg != '/' && *seg != '\\') {
      ok = string_push(out, *seg) != (size_t)-1;
      seg++;
    }
  }
  if (ok) {
    ok = string_append_cstr(out, ".h\"\n") != (size_t)-1;
  }
  delete_vec(&stack);
  allocator_free(ctx->a, (void **)&raw);
  return ok;
}

bool cbe_printer(cbe_ctx_t *ctx, vec_t *decls, cbe_result_t *result) {
  if (!ctx || !decls || !result) {
    return false;
  }
  if (!ctx->module_name || !ctx->output_dir) {
    clux_error_t *error = create_error(
        ctx->a, NULL, "module name or output directory not anchored");
    if (error) {
      vec_push(ctx->errors, error);
    }
    return false;
  }
  size_t count = vec_get_size(decls);
  string_t *hbuf = create_string(ctx->a);
  string_t *cbuf = create_string(ctx->a);
  string_t *guard = create_string(ctx->a);
  string_t *proto = create_string(ctx->a);
  string_t *typedefs = create_string(ctx->a);
  string_t *typedefs_c = create_string(ctx->a);
  string_t *h_types = create_string(ctx->a);
  string_t *c_types = create_string(ctx->a);
  string_t *fwd_h = create_string(ctx->a);
  string_t *fwd_c = create_string(ctx->a);
  string_t *vars_buf = create_string(ctx->a);
  string_t *ext_buf = create_string(ctx->a);
  string_t *fns_buf = create_string(ctx->a);
  string_t *includes = create_string(ctx->a);
  vec_t *typedef_names = create_vec(ctx->a);
  vec_t *locals = create_vec(ctx->a);
  vec_t *void_params = create_vec(ctx->a);
  string_t *src_dir = create_string(ctx->a);
  string_t *hpath = create_string(ctx->a);
  string_t *cpath = create_string(ctx->a);
  bool ok = hbuf && cbuf && guard && proto && typedefs && typedefs_c &&
            h_types && c_types && fwd_h && fwd_c && vars_buf && ext_buf &&
            fns_buf && includes && typedef_names && locals && void_params &&
            src_dir && hpath && cpath;
  if (ok) {
    /* ---- T3.3 预收集：顶层 import 语句镜像翻译为 include 行
         （源序），.c/.h 组装段统一拼接（§5.25 规则 1a）。 ---- */
    for (size_t i = 0; i < count && ok; i++) {
      node_t *stmt = (node_t *)vec_get(decls, i);
      if (stmt && node_get_kind(stmt) == CLUX_NODE_STMT_IMPORT) {
        ok = pr_import_mirror(ctx, stmt, includes);
      }
    }
  }
  if (ok) {
    /* 值 typedef（slice/opt）收集与去重状态跨 .h/.c 渲染共享
       （M2-1）；类型定义渲到独立串（h_types/c_types），字段嵌套
       []T/?T 注册进收集串不撕裂类型定义文本（M2-2）。in_header
       标 .h 段渲染（proto/h_types），printer_type 用户类型引用
       门禁按它判可见性（M2-3）。 */
    pr_t pr = {ctx,
               proto,
               0,
               typedefs,
               typedefs_c,
               typedef_names,
               false,
               locals,
               void_params,
               false};
    /* ---- pass0 聚合类型前置声明（批 22 修复 1）：声明先于一切使用
         （值 typedef 前置引用用户类型/递归指针字段）——export→.h
         前置块（typedefs 之前）、非 export→.c 前置块（c_types 之前）。
         消解表由 transform 预扫描注册，与 pass1 渲染序无关。 ---- */
    for (size_t i = 0; i < count && ok; i++) {
      node_t *stmt = (node_t *)vec_get(decls, i);
      if (tr_is_generic_type_decl(stmt)) {
        continue; /* 泛型类型模板原式零足迹（与 pass1 同判据跳过）。 */
      }
      /* US202612170002 T1.3：extern 三声明非类型定义——extern lib 零
         渲染，cfunc/var 原型渲 ext_buf 段，两趟均跳过。 */
      if (node_get_kind(stmt) == CLUX_NODE_STMT_EXTERN_LIB ||
          node_get_kind(stmt) == CLUX_NODE_STMT_EXTERN_CFUNC ||
          node_get_kind(stmt) == CLUX_NODE_STMT_EXTERN_VAR) {
        continue;
      }
      node_t *export = pr_type_export(stmt);
      pr.out = export ? fwd_h : fwd_c;
      pr.in_header = export != NULL;
      ok = pr_type_forward_decl(&pr, stmt);
    }
    pr.out = proto;
    pr.in_header = false;
    /* ---- pass1 export 段：函数原型（proto）+ 类型定义（h_types），
       值 typedef 渲染期收集（typedefs） ---- */
    for (size_t i = 0; i < count && ok; i++) {
      node_t *stmt = (node_t *)vec_get(decls, i);
      if (node_get_kind(stmt) == CLUX_NODE_STMT_FUNC) {
        /* M2-7b 批 7/8：comptime/泛型原式函数零 C 足迹，与 transform
           主循环同判据跳过（双层跳过原则）。 */
        if (stmt_func_node_get_comptime(stmt) ||
            func_decl_node_get_generics(stmt_func_node_get_func_decl(stmt))) {
          continue;
        }
        if (!stmt_func_node_get_export(stmt)) {
          continue;
        }
        pr.in_header = true;
        ok = pr_signature(&pr, stmt, false, PR_SIG_PROTO_H) &&
             string_append_cstr(proto, ";\n") != (size_t)-1;
        pr.in_header = false;
        continue;
      }
      if (node_get_kind(stmt) == CLUX_NODE_STMT_VAR) {
        continue; /* 模块级 var 由 vars 段渲染（D7），非 pass1 原型/类型定义通道 */
      }
      if (node_get_kind(stmt) == CLUX_NODE_STMT_INTERFACE) {
        continue; /* M2-7b 批 8：约束位置实体，C 输出零足迹。 */
      }
      if (node_get_kind(stmt) == CLUX_NODE_STMT_IMPORT) {
        continue; /* T3.3：include 已预收集（pr_import_mirror），此处零渲染。 */
      }
      /* US202612170002 T1.3：extern 三声明非 .h 实体——extern lib
         零渲染；cfunc/var 原型/声明渲 ext_buf 段（声明方 .c 自包含），
         pass1 此处跳过防误入 pr_type_def。 */
      if (node_get_kind(stmt) == CLUX_NODE_STMT_EXTERN_LIB ||
          node_get_kind(stmt) == CLUX_NODE_STMT_EXTERN_CFUNC ||
          node_get_kind(stmt) == CLUX_NODE_STMT_EXTERN_VAR) {
        continue;
      }
      if (tr_is_generic_type_decl(stmt)) {
        continue; /* M2-7b 批 10：泛型类型模板原式，实例已物化，
                     与 transform 主循环同判据跳过（双层）。 */
      }
      node_t *export = pr_type_export(stmt);
      if (export) {
        pr.out = h_types;
        pr.in_header = true;
      } else {
        pr.out = c_types;
        pr.in_header = false;
      }
      ok = pr_type_def(&pr, stmt);
      pr.out = proto;
      pr.in_header = false;
    }
    /* ---- US202612170002 T1.3：extern 原型/声明段（ext_buf）——外部
       符号自包含原型渲进声明方 .c 声明区（extern lib 零渲染，lib 装载
       是 clux 侧语义；[export] extern 入口趟已拒）。类型定义渲染完后
       收集：extern 类型可能引用本模块聚合类型；组装时插 c_types 后、
       模块级 var 前——var 初始化器/函数体可引用外部符号，声明先于
       一切使用点。 ---- */
    pr.out = ext_buf;
    for (size_t i = 0; i < count && ok; i++) {
      node_t *stmt = (node_t *)vec_get(decls, i);
      if (node_get_kind(stmt) == CLUX_NODE_STMT_EXTERN_CFUNC) {
        ok = pr_extern_cfunc_proto(&pr, stmt) &&
             string_append_cstr(ext_buf, ";\n") != (size_t)-1;
      } else if (node_get_kind(stmt) == CLUX_NODE_STMT_EXTERN_VAR) {
        ok = pr_extern_var_decl(&pr, stmt) &&
             string_append_cstr(ext_buf, ";\n") != (size_t)-1;
      }
    }
    /* ---- .c：include + 非 export 类型定义 + 非 export static
       前置声明块 + 声明序函数定义 ---- */
    if (ok) {
      /* ---- .c 渲染先行段（批 25 重排）：模块级 var 与函数段渲独立
           串再拼——渲染期注册的 .c 通道值 typedef（typedefs_c）须在
           组装前收齐，方能先于使用点拼进 .c。 ---- */
      pr.out = vars_buf;
      ok = pr_module_vars(&pr, decls, count);
      if (ok) {
        pr.out = fns_buf;
        bool has_static = false;
        for (size_t i = 0; i < count && ok; i++) {
          node_t *stmt = (node_t *)vec_get(decls, i);
          if (node_get_kind(stmt) != CLUX_NODE_STMT_FUNC ||
              stmt_func_node_get_comptime(stmt) ||
              func_decl_node_get_generics(stmt_func_node_get_func_decl(stmt)) ||
              stmt_func_node_get_export(stmt)) {
            continue;
          }
          if (!has_static) {
            has_static = true;
            pr_out_str(&pr,
                       "\n/* Forward declarations for non-export functions "
                       "(synthesized on the output side, not fed back into "
                       "the parser). */\n");
          }
          ok = pr_signature(&pr, stmt, true, PR_SIG_FWD_LOCAL) &&
               string_append_cstr(fns_buf, ";\n") != (size_t)-1;
        }
        /* 模块级函数值挂载（批 26 机械渲染）：static <type> <挂载
           var 符号> = {.$callee = <函数符号>, ...};——前置声明后、
           函数定义前（C 文件作用域声明先于使用，初始化器引用的
           函数符号已由前置声明覆盖）。 */
        ok = pr_func_mounts(&pr, decls, count);
        bool first = true;
        for (size_t i = 0; i < count && ok; i++) {
          node_t *stmt = (node_t *)vec_get(decls, i);
          if (node_get_kind(stmt) != CLUX_NODE_STMT_FUNC ||
              stmt_func_node_get_comptime(stmt) ||
              func_decl_node_get_generics(stmt_func_node_get_func_decl(stmt))) {
            continue;
          }
          node_t *body =
              func_decl_node_get_body(stmt_func_node_get_func_decl(stmt));
          if (body) {
            if (!first) {
              pr_out_str(&pr, "\n");
            }
            first = false;
          }
          /* 批 26 R4：每函数重建局部名集合（形参+体内 STMT_VAR），
             标识符渲名消解按函数语境分流。批 32：同步重建未引用
             形参集合，pr_block 开括号后发射 (void)x;。 */
          pr_locals_reset(&pr, stmt);
          pr_unused_params_reset(&pr, stmt);
          ok = pr_signature(&pr,
                            stmt,
                            !stmt_func_node_get_export(stmt),
                            PR_SIG_DEFINITION) &&
               pr_out_str(&pr, " ") && body &&
               node_get_kind(body) == CLUX_NODE_STMT_BLOCK &&
               pr_block(&pr, body) && string_push(fns_buf, '\n') != (size_t)-1;
        }
        /* ---- 入口跳板（M2-6 D6 → T2.2b env ABI）：cluxrt 固定入口
           转调 <prefix>_main。cluxrt.h 契约为
           int32_t cluxrt_entry(cluxrt_env_t *)；env 访问器取 argc/argv
           组装 []str 切片，env 与 args 透传 <prefix>_main（全函数
           cluxrt_env_t * 首参 ABI）。clux_slice_str typedef 由 pass1
           渲 main 签名 []str 形参时注册进 .h（.c include .h 后可用）。 ---- */
        if (ok && ctx->entry_main) {
          cbe_name_entry_t *entry = cbe_naming_lookup(ctx, "main");
          if (!entry) {
            clux_error_t *error =
                create_error(ctx->a, NULL, "unresolved entry 'main' symbol");
            if (error) {
              vec_push(ctx->errors, error);
            }
            ok = false;
          } else {
            ok = pr_out_str(&pr,
                            "\nint32_t cluxrt_entry(cluxrt_env_t *env) {\n"
                            "  clux_slice_str args = "
                            "{(const char **)cluxrt_env_argv(env), "
                            "(size_t)cluxrt_env_argc(env)};\n"
                            "  return ") &&
                 pr_out_str(&pr, string_get_data(entry->c_symbol)) &&
                 pr_out_str(&pr, "(env, args);\n}\n");
          }
        }
      }
      /* ---- .c 组装：include + 前置声明 + .c 通道值 typedef + 类型
           定义 + 模块级 var + 函数段（渲独立串，D7/M2-4/批 25）。 ---- */
      if (ok) {
        pr.out = cbuf;
        /* 自身头按落盘镜像协议加 src/ 前缀（-I<out> 锚点解析
           <out>/src/<name>.h）：module_name 为图节点 key 可含目录
           （US202612160001 T3.4），无前缀时同目录解析在 key 带目录
           场景错位（build 门禁 e2e 语料暴露）。 */
        pr_out_str(&pr, "#include \"src/");
        pr_out_str(&pr, ctx->module_name);
        pr_out_str(&pr, ".h\"\n");
        /* cluxrt 契约头（D8 分层布局）：复制产物落 <out>/runtime/，
           生成代码经 -I<out> 以 "runtime/cluxrt.h" 引用——产物目录
           自包含，不依赖源码树 runtime/。 */
        pr_out_str(&pr, "#include \"runtime/cluxrt.h\"\n");
        /* T3.3：import 镜像 include（.c 侧）——src/ 前缀，-I<out> 锚点
           （.h 已含同组 include，include guard 幂等）。 */
        if (string_get_size(includes) > 0) {
          ok = string_append(cbuf,
                             string_get_data(includes),
                             string_get_size(includes)) != (size_t)-1;
        }
        /* 非 export 聚合类型前置声明（修复 1）：先于 c_types 定义与
           值 typedef 使用点。 */
        if (string_get_size(fwd_c) > 0) {
          ok = string_append(cbuf,
                             string_get_data(fwd_c),
                             string_get_size(fwd_c)) != (size_t)-1;
        }
        /* .c 段值 typedef（批 25）：.c 渲染期注册的 clux_fn/slice/opt
           typedef 落 .c——引用的 closure/非 export tag 声明都在 .c，
           进 .h 会 unknown type name。 */
        if (ok && string_get_size(typedefs_c) > 0) {
          ok = string_append(cbuf,
                             string_get_data(typedefs_c),
                             string_get_size(typedefs_c)) != (size_t)-1;
        }
        if (ok && string_get_size(c_types) > 0) {
          ok = string_append(cbuf,
                             string_get_data(c_types),
                             string_get_size(c_types)) != (size_t)-1;
        }
        /* US202612170002 T1.3：extern 原型/声明段（ext_buf）——类型定义
           后、模块级 var 前（声明先于引用点；空串零足迹）。 */
        if (ok && string_get_size(ext_buf) > 0) {
          ok = string_append(cbuf,
                             string_get_data(ext_buf),
                             string_get_size(ext_buf)) != (size_t)-1;
        }
        /* 模块级 var：C 静态初始化器段（D7，M2-4）——拓扑序渲染
           （& 依赖先渲）；.h 无对应声明（非 export，D5）。 */
        if (ok && string_get_size(vars_buf) > 0) {
          size_t prev = string_get_size(cbuf);
          if (prev < 2 || string_get(cbuf, prev - 1) != '\n' ||
              string_get(cbuf, prev - 2) != '\n') {
            pr_out_str(&pr, "\n");
          }
          ok = string_append(cbuf,
                             string_get_data(vars_buf),
                             string_get_size(vars_buf)) != (size_t)-1;
        }
        if (ok && string_get_size(fns_buf) > 0) {
          ok = string_append(cbuf,
                             string_get_data(fns_buf),
                             string_get_size(fns_buf)) != (size_t)-1;
        }
      }
    }
    /* ---- .h 组装：guard + includes + 聚合类型前置声明 + 值 typedef
       （收集串）+ 类型定义（export）+ 原型——组装序保证 C 编译序
       （前置声明块先于 typedefs：值 typedef 引用用户类型时名已声明；
       tag/typedef 分离使递归指针字段合法） ---- */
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
                     "<stdint.h>\n#include \"runtime/cluxrt.h\"\n\n") &&
          /* T3.3：import 镜像 include（.h 侧）——导出 API 引用被导入
             类型时头文件自包含；空串零拼接，单文件特例逐字节不变。 */
          (string_get_size(includes) == 0 ||
           (string_append(hbuf,
                          string_get_data(includes),
                          string_get_size(includes)) != (size_t)-1 &&
            string_append_cstr(hbuf, "\n") != (size_t)-1)) &&
          (string_get_size(fwd_h) == 0 ||
           string_append(hbuf,
                         string_get_data(fwd_h),
                         string_get_size(fwd_h)) != (size_t)-1) &&
          (string_get_size(fwd_h) == 0 || pr_out_str(&pr, "\n")) &&
          (string_get_size(typedefs) == 0 ||
           string_append(hbuf,
                         string_get_data(typedefs),
                         string_get_size(typedefs)) != (size_t)-1) &&
          (string_get_size(h_types) == 0 ||
           string_append(hbuf,
                         string_get_data(h_types),
                         string_get_size(h_types)) != (size_t)-1) &&
          string_append(hbuf, string_get_data(proto), string_get_size(proto)) !=
              (size_t)-1 &&
          pr_out_str(&pr, "\n#endif /* ") &&
          pr_out_str(&pr, string_get_data(guard)) && pr_out_str(&pr, " */\n");
    }
  }
  /* ---- 落盘：<out>/src/<module>.c/.h + <out>/runtime/cluxrt.{c,h}
     （D8 分层自包含）；成功才置产物路径 ---- */
  if (ok) {
    pr_append_dir(src_dir, ctx->output_dir, "src");
    ok = pr_mkdir_p(ctx, string_get_data(src_dir));
  }
  /* 模块相对源码树路径落盘（T3.2 目录同构）：module_name 含路径分隔
     段（lib/shapes）时按需创建 <out>/src/<目录段> 子目录，文件名取
     最后一段。仅目录创建，module_name 本身不做归一（调用方负责传
     正斜杠相对路径）。 */
  if (ok) {
    const char *sep = NULL;
    for (const char *p = ctx->module_name; *p; p++) {
      if (*p == '/' || *p == '\\') {
        sep = p;
      }
    }
    if (sep) {
      string_t *mod_dir = create_string(ctx->a);
      ok = mod_dir != NULL;
      if (ok) {
        string_append(
            mod_dir, string_get_data(src_dir), string_get_size(src_dir));
        string_append_cstr(mod_dir, "/");
        string_append(
            mod_dir, ctx->module_name, (size_t)(sep - ctx->module_name));
        ok = pr_mkdir_p(ctx, string_get_data(mod_dir));
      }
      delete_string(&mod_dir);
    }
  }
  if (ok) {
    string_append_cstr(src_dir, "/");
    string_append_cstr(src_dir, ctx->module_name);
    string_assign(cpath, string_get_data(src_dir), string_get_size(src_dir));
    string_append_cstr(cpath, ".c");
    string_assign(hpath, string_get_data(src_dir), string_get_size(src_dir));
    string_append_cstr(hpath, ".h");
    ok = pr_write_file(ctx, string_get_data(hpath), hbuf) &&
         pr_write_file(ctx, string_get_data(cpath), cbuf) &&
         pr_copy_runtime(ctx);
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
  delete_string(&typedefs_c);
  delete_string(&h_types);
  delete_string(&c_types);
  delete_string(&fwd_h);
  delete_string(&fwd_c);
  delete_string(&vars_buf);
  delete_string(&ext_buf);
  delete_string(&fns_buf);
  delete_string(&includes);
  for (size_t i = 0; i < vec_get_size(typedef_names); i++) {
    string_t *name = (string_t *)vec_get(typedef_names, i);
    delete_string(&name);
  }
  delete_vec(&typedef_names);
  delete_vec(&locals);
  delete_vec(&void_params);
  delete_string(&src_dir);
  return ok;
}

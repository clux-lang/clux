/* cbe 端到端单测（US202612100001 M1-2/M1-4/M1-5/M1-6）。覆盖：
   - 入参防御：prog/output_dir/allocator/result 任一 NULL 拒绝；
   - transform trivial 白名单错误面：顶层 STMT_VAR、复合类型（&T
     借用类型标注 / binary-as 右子）、体内 defer、未收录运算符、缺
     module_hash——均走统一错误通道"构造 X 尚不支持 C 后端输出"
     （恰 1 条，含构造名），产物路径保持 NULL；
   - printer trivial golden：helper（非 export → static 前置声明）+
     main（export → .h 原型）双函数逐字节断言；最小加括号/as 转型/
     嵌套一元防黏连、*T 指针、else-if 链、while/break/continue；多标量
     签名（str 返回类型星号贴名）；
   - cbe_result_destroy：errors 元素 + vec + 路径字段全释放
     （容器不持有元素：vec_erase 后逐个 delete_error）；
   - M2-2：?T 双表示（非指针 clux_opt_<elem> typedef / 指针表示
     零开销直出+去重）；struct/class 字段平铺 + tag union 变体
     typedef（消解表前缀名，export→.h / 非 export→.c 分流，字段
     嵌套值 typedef 不撕裂类型定义文本）；类型声明拒绝面（cunion/
     extends/泛型/装饰器/非 FIELD 成员/零变体）；
   - naming.c 白盒（M1-5，D3 规则 1/2）；
   - US202612170002 T1.4：FFI extern 三声明渲染白盒（管线驱动
     golden + 拒绝 diag 文案 + include 链断言）。
   program_t 手工构建（不依赖 sema 管线，管线产物闭包退化形态归
   M2），内存归 delete_program。产物断言走 CLUX_TEST_TMP_DIR。 */
#include "cbe/cbe.h"
#include "cbe/cbe_internal.h"
#include "core/allocator.h"
#include "core/error.h"
#include "core/program.h"
#include "parser/node.h"
#include "parser/node_assign.h"
#include "parser/node_binary.h"
#include "parser/node_builtin.h"
#include "parser/node_call.h"
#include "parser/node_class_decl.h"
#include "parser/node_class_member.h"
#include "parser/node_construct.h"
#include "parser/node_decorator.h"
#include "parser/node_construct_field.h"
#include "parser/node_field.h"
#include "parser/node_func_decl.h"
#include "parser/node_func_param.h"
#include "parser/node_group.h"
#include "parser/node_slice.h"
#include "parser/node_stmt_class.h"
#include "parser/node_stmt_expr.h"
#include "parser/node_stmt_func.h"
#include "parser/node_stmt_if.h"
#include "parser/node_stmt_import.h"
#include "parser/node_stmt_return.h"
#include "parser/node_stmt_struct.h"
#include "parser/node_stmt_test.h"
#include "parser/node_stmt_union.h"
#include "parser/node_stmt_var.h"
#include "parser/node_stmt_while.h"
#include "parser/node_struct_decl.h"
#include "parser/node_union.h"
#include "engine/context.h"
#include "engine/diag.h"
#include "parser/parser.h"
#include "parser/program.h"
#include "sema/pipeline.h"
#include "sema/sema.h"
#include <gtest/gtest.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <string.h>

/* ---- 手工 AST 构建工具（location 覆盖 text 区间，transform/
   printer 按 offset 区间读源码文本，text 须为持久字符串字面量） ---- */

static node_t *
make_text_node(allocator_t *a, node_kind_t kind, const char *text) {
  node_t *node = create_node(a, kind);
  location_t loc;
  loc.filename = "test.clux";
  loc.begin.offset = text;
  loc.begin.column = 1;
  loc.begin.line = 1;
  loc.end.offset = text + strlen(text);
  loc.end.column = 1;
  loc.end.line = 1;
  node_set_location(node, &loc);
  return node;
}

static node_t *make_ident(allocator_t *a, const char *text) {
  return make_text_node(a, CLUX_NODE_LITERAL_IDENTIFIER, text);
}

static node_t *make_symbol(allocator_t *a, const char *text) {
  return make_text_node(a, CLUX_NODE_SYMBOL, text);
}

static node_t *make_num(allocator_t *a, const char *text) {
  return make_text_node(a, CLUX_NODE_LITERAL_NUMERIC, text);
}

/* binary 与一元前缀共用：op 符号节点 location 覆盖运算符文本；
   left 为 nullptr 即一元前缀形态（*T 指针类型复用同一形态）。 */
static node_t *
make_binary(allocator_t *a, const char *op, node_t *left, node_t *right) {
  node_t *node = create_binary_node(a);
  if (left) {
    binary_node_set_left(node, left);
  }
  binary_node_set_symbol(node, make_symbol(a, op));
  binary_node_set_right(node, right);
  return node;
}

static node_t *make_unary(allocator_t *a, const char *op, node_t *operand) {
  return make_binary(a, op, nullptr, operand);
}

/* M2-7b 批 31：PTR_MEMBER 专用节点——指针接收者成员访问，SYMBOL 恒 "."。 */
static node_t *make_ptr_member(allocator_t *a, node_t *left, node_t *right) {
  node_t *node = create_ptr_member_node(a);
  binary_node_set_left(node, left);
  binary_node_set_symbol(node, make_symbol(a, "."));
  binary_node_set_right(node, right);
  return node;
}

static node_t *make_group(allocator_t *a, node_t *expr) {
  node_t *node = create_group_node(a);
  group_node_set_expr(node, expr);
  return node;
}

static node_t *make_assign(allocator_t *a, node_t *left, node_t *value) {
  node_t *node = create_assign_node(a);
  assign_node_set_left(node, left);
  assign_node_set_symbol(node, make_symbol(a, "="));
  assign_node_set_value(node, value);
  return node;
}

static node_t *make_call(allocator_t *a, const char *callee) {
  node_t *node = create_call_node(a);
  call_node_set_callee(node, make_ident(a, callee));
  return node;
}

static node_t *make_stmt_expr(allocator_t *a, node_t *expr) {
  node_t *node = create_stmt_expr_node(a);
  stmt_expr_node_set_expr(node, expr);
  return node;
}

static node_t *make_stmt_return(allocator_t *a, node_t *value) {
  node_t *node = create_stmt_return_node(a);
  if (value) {
    stmt_return_node_set_value(node, value);
  }
  return node;
}

static node_t *
make_param(allocator_t *a, const char *name, const char *type_text) {
  node_t *param = create_func_param_node(a);
  func_param_node_set_name(param, make_ident(a, name));
  func_param_node_set_type(param, make_ident(a, type_text));
  return param;
}

/* 复合类型形参：type 为调用方构建的类型表达式节点（[]T 切片等）。 */
static node_t *
make_param_of_type(allocator_t *a, const char *name, node_t *type) {
  node_t *param = create_func_param_node(a);
  func_param_node_set_name(param, make_ident(a, name));
  func_param_node_set_type(param, type);
  return param;
}

/* 块：语句变参列表，nullptr 结尾。 */
static node_t *make_block(allocator_t *a, ...) {
  node_t *block = create_node(a, CLUX_NODE_STMT_BLOCK);
  va_list args;
  va_start(args, a);
  node_t *stmt;
  while ((stmt = va_arg(args, node_t *)) != nullptr) {
    node_add_child(block, stmt);
  }
  va_end(args);
  return block;
}

static node_t *make_stmt_var_of_type(allocator_t *a,
                                     const char *name,
                                     node_t *type,
                                     node_t *value) {
  node_t *node = create_stmt_var_node(a);
  stmt_var_node_set_keyword(node, make_symbol(a, "var"));
  stmt_var_node_set_name(node, make_ident(a, name));
  stmt_var_node_set_type(node, type);
  stmt_var_node_set_value(node, value);
  return node;
}

static node_t *make_stmt_var(allocator_t *a,
                             const char *name,
                             const char *type_text,
                             node_t *value) {
  return make_stmt_var_of_type(a, name, make_ident(a, type_text), value);
}

static node_t *make_stmt_func(allocator_t *a,
                              const char *name,
                              node_t *params,
                              node_t *ret,
                              node_t *body,
                              bool is_export) {
  node_t *decl = create_func_decl_node(a);
  func_decl_node_set_keyword(decl, make_symbol(a, "func"));
  func_decl_node_set_name(decl, make_ident(a, name));
  if (params) {
    func_decl_node_set_params(decl, params);
  }
  func_decl_node_set_return(decl, ret);
  func_decl_node_set_body(decl, body);
  node_t *stmt = create_stmt_func_node(a);
  stmt_func_node_set_func_decl(stmt, decl);
  if (is_export) {
    stmt_func_node_set_export(stmt, make_symbol(a, "export"));
  }
  return stmt;
}

/* T3.3：import 语句——path_text 传含引号的字面量原文
   （"\"./lib/b\""），location 覆盖引号区间（token 同款假设）。 */
static node_t *
make_stmt_import(allocator_t *a, const char *alias, const char *quoted_path) {
  node_t *node = create_stmt_import_node(a);
  stmt_import_node_set_alias(node, make_ident(a, alias));
  stmt_import_node_set_path(
      node, make_text_node(a, CLUX_NODE_LITERAL_STRING, quoted_path));
  return node;
}

/* ---- M2-2 类型声明构建工具 ---- */

static node_t *make_field(allocator_t *a, const char *name, node_t *type) {
  node_t *field = create_field_node(a);
  field_node_set_name(field, make_ident(a, name));
  field_node_set_type(field, type);
  return field;
}

/* 字段列表（FIELD 变参，nullptr 结尾）；tag union 变体列表共用。 */
static node_t *make_fields(allocator_t *a, ...) {
  node_t *fields = create_fields_node(a);
  va_list args;
  va_start(args, a);
  node_t *field;
  while ((field = va_arg(args, node_t *)) != nullptr) {
    fields_node_add_field(fields, field);
  }
  va_end(args);
  return fields;
}

static node_t *make_stmt_struct(allocator_t *a,
                                const char *name,
                                node_t *body,
                                bool is_export) {
  node_t *decl = create_struct_decl_node(a);
  struct_decl_node_set_keyword(decl, make_symbol(a, "struct"));
  struct_decl_node_set_name(decl, make_ident(a, name));
  if (body) {
    struct_decl_node_set_body(decl, body);
  }
  node_t *stmt = create_stmt_struct_node(a);
  stmt_struct_node_set_struct_decl(stmt, decl);
  if (is_export) {
    stmt_struct_node_set_export(stmt, make_symbol(a, "export"));
  }
  return stmt;
}

/* class：body 为可选 CLASS_MEMBERS（#547 后仅白名单拒绝用例消费，
     通常传 NULL——cbe 零 class 可见）。 */
static node_t *make_stmt_class_of_body(allocator_t *a,
                                       const char *name,
                                       node_t *body,
                                       bool is_export) {
  node_t *decl = create_class_decl_node(a);
  class_decl_node_set_keyword(decl, make_symbol(a, "class"));
  class_decl_node_set_name(decl, make_ident(a, name));
  if (body) {
    class_decl_node_set_body(decl, body);
  }
  node_t *stmt = create_stmt_class_node(a);
  stmt_class_node_set_class_decl(stmt, decl);
  if (is_export) {
    stmt_class_node_set_export(stmt, make_symbol(a, "export"));
  }
  return stmt;
}

/* union/cunion 共用：keyword 文本区分（tr_union 判 "cunion" 拒绝）。 */
static node_t *make_stmt_union(allocator_t *a,
                               const char *keyword,
                               const char *name,
                               node_t *body,
                               bool is_export) {
  node_t *decl = create_union_node(a);
  union_node_set_keyword(decl, make_symbol(a, keyword));
  union_node_set_name(decl, make_ident(a, name));
  if (body) {
    union_node_set_body(decl, body);
  }
  node_t *stmt = create_stmt_union_node(a);
  stmt_union_node_set_union_decl(stmt, decl);
  if (is_export) {
    stmt_union_node_set_export(stmt, make_symbol(a, "export"));
  }
  return stmt;
}

/* 顶层 PROGRAM 节点 + 模块名/短 hash；hash 传 nullptr 构造缺 hash
   场景（naming 拒绝点）。 */
static program_t *make_program(allocator_t *a, const char *module_hash) {
  program_t *program = create_program(a);
  program_set_decls(program, create_node(a, CLUX_NODE_PROGRAM));
  program_set_module_name(program, "main");
  if (module_hash) {
    program_set_module_hash(program, module_hash);
  }
  return program;
}

static std::string read_file(const char *path) {
  FILE *file = fopen(path, "rb");
  EXPECT_NE(file, nullptr) << "打开产物失败: " << path;
  if (!file) {
    return "";
  }
  std::string content;
  char buffer[4096];
  size_t count;
  while ((count = fread(buffer, 1, sizeof(buffer), file)) > 0) {
    content.append(buffer, count);
  }
  fclose(file);
  return content;
}

/* 失败协议断言：恰 1 条错误，含统一文案与构造名 needle；产物路径
   不落；destroy 后全清零。 */
static void expect_single_unsupported_error(cbe_result_t *result,
                                            const char *needle) {
  ASSERT_NE(result->errors, nullptr);
  ASSERT_EQ(vec_get_size(result->errors), 1u);
  clux_error_t *error = (clux_error_t *)vec_get(result->errors, 0);
  EXPECT_NE(
      strstr(error_get_message(error), "is not yet supported by the C backend"),
      nullptr);
  EXPECT_NE(strstr(error_get_message(error), needle), nullptr);
  EXPECT_EQ(result->c_path, nullptr);
  EXPECT_EQ(result->h_path, nullptr);
  cbe_result_destroy(result);
  EXPECT_EQ(result->errors, nullptr);
}

/* 白名单越界断言（#529 入口常驻趟）：恰 1 条错误，含英文白名单
   文案与构造名 needle；产物路径不落；destroy 后全清零。 */
static void expect_single_whitelist_error(cbe_result_t *result,
                                          const char *needle) {
  ASSERT_NE(result->errors, nullptr);
  ASSERT_EQ(vec_get_size(result->errors), 1u);
  clux_error_t *error = (clux_error_t *)vec_get(result->errors, 0);
  EXPECT_NE(strstr(error_get_message(error),
                   "is outside the frozen C-backend whitelist"),
            nullptr);
  EXPECT_NE(strstr(error_get_message(error), needle), nullptr);
  EXPECT_EQ(result->c_path, nullptr);
  EXPECT_EQ(result->h_path, nullptr);
  cbe_result_destroy(result);
  EXPECT_EQ(result->errors, nullptr);
}

/* ---- 入参与结果防御 ---- */

TEST(CbeEmitTest, NullArgsRejected) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = create_program(a);
  program_set_decls(program, create_node(a, CLUX_NODE_PROGRAM));
  cbe_result_t result;
  EXPECT_FALSE(cbe_emit_program(nullptr, "out", a, &result));
  EXPECT_FALSE(cbe_emit_program(program, nullptr, a, &result));
  EXPECT_FALSE(cbe_emit_program(program, "out", nullptr, &result));
  EXPECT_FALSE(cbe_emit_program(program, "out", a, nullptr));
  delete_program(&program);
  delete_allocator(&a);
}

/* destroy 面防御：NULL self 与零化结果安全。 */
TEST(CbeEmitTest, ResultDestroyIsSafe) {
  cbe_result_destroy(nullptr);
  cbe_result_t empty = {};
  cbe_result_destroy(&empty);
  SUCCEED();
}

/* ---- transform trivial 白名单错误面（M1-6 统一错误通道） ---- */

/* 顶层只认 STMT_FUNC：顶层 var 显式拒绝（不静默跳过）。 */
/* ---- M2-4：模块级 var C 静态初始化器（D7） ---- */

/* 顶层 STMT_VAR 曾走 default 报错（M1），M2-4 起转写为 .c 顶层
   C 静态初始化器：字面量常量零运行期初始化代码；& 依赖链后向
   （&limit）原序渲出、前向引用（&limit2）拓扑重排（被引用者先渲，
   C 名字先定义后使用）；初始化器/函数体内 identifier 引用换模块
   前缀名；非 export 无 .h 声明（D5 static 仅存 .c）。 */
TEST(CbeEmitTest, ModuleVarStaticInitializerGolden) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");
  node_add_child(program_get_decls(program),
                 make_stmt_var(a, "limit", "i32", make_num(a, "42")));
  node_add_child(
      program_get_decls(program),
      make_stmt_var(a,
                    "name",
                    "str",
                    make_text_node(a, CLUX_NODE_LITERAL_STRING, "\"clux\"")));
  node_add_child(
      program_get_decls(program),
      make_stmt_var(a,
                    "verbose",
                    "bool",
                    make_text_node(a, CLUX_NODE_LITERAL_BOOLEAN, "true")));
  /* 后向依赖链：&limit（声明序在前，原序渲出）。 */
  node_add_child(
      program_get_decls(program),
      make_stmt_var_of_type(a,
                            "p",
                            make_unary(a, "*", make_ident(a, "i32")),
                            make_unary(a, "&", make_ident(a, "limit"))));
  /* 前向引用：&limit2（声明序在后，拓扑重排 limit2 先渲）。 */
  node_add_child(
      program_get_decls(program),
      make_stmt_var_of_type(a,
                            "q",
                            make_unary(a, "*", make_ident(a, "i32")),
                            make_unary(a, "&", make_ident(a, "limit2"))));
  node_add_child(program_get_decls(program),
                 make_stmt_var(a, "limit2", "i32", make_num(a, "7")));
  /* 函数体内引用模块级 var：identifier 换模块前缀名（M2-4 消解）。 */
  node_t *main_fn = make_stmt_func(
      a,
      "get",
      nullptr,
      make_ident(a, "i32"),
      make_block(a, make_stmt_return(a, make_ident(a, "limit")), nullptr),
      true);
  node_add_child(program_get_decls(program), main_fn);

  cbe_result_t result;
  ASSERT_TRUE(
      cbe_emit_program(program, CLUX_TEST_TMP_DIR "/cbe_m2_var", a, &result));
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_var/src/main.c"),
            R"CBE(#include "src/main.h"
#include "runtime/cluxrt.h"

static int32_t m3f9a2c1d_limit = 42;
static const char *m3f9a2c1d_name = "clux";
static bool m3f9a2c1d_verbose = true;
static int32_t *m3f9a2c1d_p = &m3f9a2c1d_limit;
static int32_t m3f9a2c1d_limit2 = 7;
static int32_t *m3f9a2c1d_q = &m3f9a2c1d_limit2;
int32_t m3f9a2c1d_get(cluxrt_env_t *clux_env) {
  (void)clux_env;
  return m3f9a2c1d_limit;
}
)CBE");
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_var/src/main.h"),
            R"CBE(#ifndef _MAIN_H
#define _MAIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "runtime/cluxrt.h"

int32_t m3f9a2c1d_get(cluxrt_env_t *clux_env);

#endif /* _MAIN_H */
)CBE");
  cbe_result_destroy(&result);
  delete_program(&program);
  delete_allocator(&a);
}

/* 拒绝面（D7——初始化器非 C 常量表达式 = sema"编译期可知性校验"
   漏放，cbe 显式报错指明 var 名；报错文案按新代码规则用英文）：
   裸标识符值引用 / 函数调用 / & 未注册名 / export var。 */
TEST(CbeEmitTest, ModuleVarRejectedForms) {
  allocator_t *a = create_allocator(malloc, free);
  const char *dir = CLUX_TEST_TMP_DIR "/cbe_m1_errors";
  /* 形态一：裸标识符值引用（非常量表达式）。 */
  {
    program_t *program = make_program(a, "m3f9a2c1d");
    node_add_child(program_get_decls(program),
                   make_stmt_var(a, "x", "i32", make_ident(a, "b")));
    cbe_result_t result;
    EXPECT_FALSE(cbe_emit_program(program, dir, a, &result));
    expect_single_unsupported_error(
        &result, "value reference is not a C constant expression");
    delete_program(&program);
  }
  /* 形态二：函数调用初始化器。 */
  {
    program_t *program = make_program(a, "m3f9a2c1d");
    node_add_child(program_get_decls(program),
                   make_stmt_var(a, "y", "i32", make_call(a, "f")));
    cbe_result_t result;
    EXPECT_FALSE(cbe_emit_program(program, dir, a, &result));
    expect_single_unsupported_error(
        &result, "function call is not a C constant expression");
    delete_program(&program);
  }
  /* 形态三：& 引用未注册名（&ghost——非模块级 var 名）。 */
  {
    program_t *program = make_program(a, "m3f9a2c1d");
    node_add_child(
        program_get_decls(program),
        make_stmt_var_of_type(a,
                              "z",
                              make_unary(a, "*", make_ident(a, "i32")),
                              make_unary(a, "&", make_ident(a, "ghost"))));
    cbe_result_t result;
    EXPECT_FALSE(cbe_emit_program(program, dir, a, &result));
    expect_single_unsupported_error(&result,
                                    "& references an unregistered name");
    delete_program(&program);
  }
  /* 形态四：export var（.h extern 声明不在 M2-4 范围）。 */
  {
    program_t *program = make_program(a, "m3f9a2c1d");
    node_t *var = make_stmt_var(a, "w", "i32", make_num(a, "1"));
    stmt_var_node_set_export(var, make_symbol(a, "export"));
    node_add_child(program_get_decls(program), var);
    cbe_result_t result;
    EXPECT_FALSE(cbe_emit_program(program, dir, a, &result));
    expect_single_unsupported_error(&result, "export variable unsupported");
    delete_program(&program);
  }
  delete_allocator(&a);
}

/* 复合类型白名单收口：&T 借用前缀类型显式拒绝（EXPR_BINARY 前缀
   形态仅解 *T/[]T/?T，golden 见 ParensAndChain/SliceTypedefGolden/
   OptionalTypedefGolden）。 */
TEST(CbeEmitTest, CompositeTypeRejected) {
  allocator_t *a = create_allocator(malloc, free);
  const char *dir = CLUX_TEST_TMP_DIR "/cbe_m1_errors";
  /* 形态一：局部 var 的类型标注为 &T。 */
  {
    program_t *program = make_program(a, "m3f9a2c1d");
    node_add_child(
        program_get_decls(program),
        make_stmt_func(
            a,
            "f",
            nullptr,
            make_ident(a, "i32"),
            make_block(a,
                       make_stmt_var_of_type(
                           a,
                           "t",
                           make_binary(a, "&", nullptr, make_ident(a, "i32")),
                           make_num(a, "5")),
                       nullptr),
            true));
    cbe_result_t result;
    EXPECT_FALSE(cbe_emit_program(program, dir, a, &result));
    expect_single_unsupported_error(&result, "composite type");
    delete_program(&program);
  }
  /* 形态二：binary-as 转型目标为 &T（右子走 tr_type 同一白名单）。 */
  {
    program_t *program = make_program(a, "m3f9a2c1d");
    node_add_child(
        program_get_decls(program),
        make_stmt_func(
            a,
            "f",
            nullptr,
            make_ident(a, "i32"),
            make_block(
                a,
                make_stmt_var(
                    a,
                    "u",
                    "i32",
                    make_binary(
                        a,
                        "as",
                        make_ident(a, "a"),
                        make_binary(a, "&", nullptr, make_ident(a, "i32")))),
                nullptr),
            true));
    cbe_result_t result;
    EXPECT_FALSE(cbe_emit_program(program, dir, a, &result));
    expect_single_unsupported_error(&result, "composite type");
    delete_program(&program);
  }
  delete_allocator(&a);
}

/* 体内未覆盖语句：defer 显式拒绝（含构造名，禁静默兜底原文输出）。 */
/* #529 起 defer 在入口常驻趟被冻结白名单拦截（早于 transform）。 */
TEST(CbeEmitTest, DeferInBodyUnsupported) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");
  node_add_child(
      program_get_decls(program),
      make_stmt_func(
          a,
          "f",
          nullptr,
          make_ident(a, "i32"),
          make_block(a, create_node(a, CLUX_NODE_STMT_DEFER), nullptr),
          true));
  cbe_result_t result;
  EXPECT_FALSE(cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_m1_errors", a, &result));
  expect_single_whitelist_error(&result, "defer statement");
  delete_program(&program);
  delete_allocator(&a);
}

/* #529 入口常驻趟：顶层 test 块整体擦除——子树含白名单外构造
   （defer）也不报错不落 C；program_t 本体保持只读（decls 仍含
   test 节点，仅借用视图丢弃）。 */
TEST(CbeEmitTest, TopLevelTestBlockErasedSilently) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");
  node_t *start_fn = make_stmt_func(
      a,
      "start",
      nullptr,
      make_ident(a, "i32"),
      make_block(a, make_stmt_return(a, make_num(a, "0")), nullptr),
      true);
  node_t *test = create_stmt_test_node(a);
  stmt_test_node_set_name(test, make_ident(a, "works"));
  stmt_test_node_set_body(
      test, make_block(a, create_node(a, CLUX_NODE_STMT_DEFER), nullptr));
  node_add_child(program_get_decls(program), start_fn);
  node_add_child(program_get_decls(program), test);
  cbe_result_t result;
  ASSERT_TRUE(cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_m2_test_erase", a, &result));
  EXPECT_EQ(vec_get_size(result.errors), 0u);
  /* program_t 不变性：test 节点本体仍在 decls 中未被删除。 */
  vec_t *decls = node_get_children(program_get_decls(program));
  EXPECT_EQ(vec_get_size(decls), 2u);
  EXPECT_EQ(node_get_kind((node_t *)vec_get(decls, 1)), CLUX_NODE_STMT_TEST);
  cbe_result_destroy(&result);
  delete_program(&program);
  delete_allocator(&a);
}

/* #529 非 PROGRAM 根拒绝：decls 根 kind 不符直接白名单错误。 */
TEST(CbeEmitTest, NonProgramRootRejected) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = create_program(a);
  program_set_decls(program, create_node(a, CLUX_NODE_STMT_IF));
  cbe_result_t result;
  EXPECT_FALSE(cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_m2_errors", a, &result));
  expect_single_whitelist_error(&result, "if statement");
  delete_program(&program);
  delete_allocator(&a);
}

/* #529 非顶层 test 块不擦除（擦除通道仅顶层），白名单拦截报错。 */
TEST(CbeEmitTest, NestedTestBlockRejected) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");
  node_t *test = create_stmt_test_node(a);
  stmt_test_node_set_name(test, make_ident(a, "inner"));
  stmt_test_node_set_body(test, make_block(a, nullptr));
  node_add_child(program_get_decls(program),
                 make_stmt_func(a,
                                "f",
                                nullptr,
                                make_ident(a, "i32"),
                                make_block(a, test, nullptr),
                                true));
  cbe_result_t result;
  EXPECT_FALSE(cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_m2_errors", a, &result));
  expect_single_whitelist_error(&result, "test block");
  delete_program(&program);
  delete_allocator(&a);
}

/* printer 运算符白名单收口：transform 放行 "**"，printer 显式报
   "运算符 '**'"（未收录符号禁止兜底原文输出）。 */
TEST(CbeEmitTest, UnknownOperatorRejected) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");
  node_add_child(
      program_get_decls(program),
      make_stmt_func(
          a,
          "f",
          nullptr,
          make_ident(a, "i32"),
          make_block(
              a,
              make_stmt_expr(
                  a, make_binary(a, "**", make_num(a, "1"), make_num(a, "2"))),
              nullptr),
          true));
  cbe_result_t result;
  EXPECT_FALSE(cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_m1_errors", a, &result));
  expect_single_unsupported_error(&result, "operator '**'");
  delete_program(&program);
  delete_allocator(&a);
}

/* 未锚定模块：program 缺 module_hash 时 naming 拒绝注册，transform
   以函数节点定位报错。 */
TEST(CbeEmitTest, MissingModuleHashFails) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, nullptr);
  node_add_child(
      program_get_decls(program),
      make_stmt_func(
          a,
          "main",
          nullptr,
          make_ident(a, "i32"),
          make_block(a, make_stmt_return(a, make_num(a, "0")), nullptr),
          true));
  cbe_result_t result;
  EXPECT_FALSE(cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_m1_errors", a, &result));
  expect_single_unsupported_error(
      &result, "function of unanchored module (missing module_hash)");
  delete_program(&program);
  delete_allocator(&a);
}

/* ---- printer trivial golden（逐字节断言，防"看似正确"回退） ---- */

/* trivial 主链路：数字分隔符过滤（1'5→15）、调用点模块前缀消解、
   str 零长约定（const char *s）、if 统一 brace、非 export 函数
   static 前置声明块 + 首定义前无空行。 */
TEST(CbeEmitTest, TrivialSubsetGolden) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");

  /* helper(x: i32): i32 { return x + 1; }——非 export */
  node_t *helper_params = create_func_params_node(a);
  func_params_node_add_param(helper_params, make_param(a, "x", "i32"));
  node_t *helper = make_stmt_func(
      a,
      "helper",
      helper_params,
      make_ident(a, "i32"),
      make_block(
          a,
          make_stmt_return(
              a, make_binary(a, "+", make_ident(a, "x"), make_num(a, "1"))),
          nullptr),
      false);

  /* export func start(): i32（M2-6 起顶层 main 受入口协议强校验，
     非入口语料改名 start 规避） */
  node_t *call_15 = make_call(a, "helper");
  call_node_add_arg(call_15, make_num(a, "1'5"));
  node_t *call_r = make_call(a, "helper");
  call_node_add_arg(call_r, make_ident(a, "r"));
  node_t *if_go = create_stmt_if_node(a);
  node_t *str_eq_cond =
      make_binary(a, "==", make_ident(a, "s"), make_ident(a, "t"));
  /* M2-7b 批 22：str 判别通道手工回填——真实管线由 mount 按 left 类型
     回填 $str 合成叶（cbe 渲 cluxrt_str_eq 内容比较），手工 AST 不经
     mount 故模拟回填（builtin TYPE 槽先例同款）。 */
  binary_node_set_type(str_eq_cond, make_ident(a, "$str"));
  stmt_if_node_set_condition(if_go, str_eq_cond);
  stmt_if_node_set_then(
      if_go,
      make_block(a,
                 make_stmt_expr(a, make_assign(a, make_ident(a, "r"), call_r)),
                 nullptr));
  node_t *body = make_block(
      a,
      make_stmt_var(a, "r", "i32", call_15),
      make_stmt_var(
          a, "s", "str", make_text_node(a, CLUX_NODE_LITERAL_STRING, "\"hi\"")),
      make_stmt_var(
          a, "t", "str", make_text_node(a, CLUX_NODE_LITERAL_STRING, "\"go\"")),
      if_go,
      make_stmt_return(a, make_ident(a, "r")),
      nullptr);
  node_t *start_fn =
      make_stmt_func(a, "start", nullptr, make_ident(a, "i32"), body, true);

  node_add_child(program_get_decls(program), helper);
  node_add_child(program_get_decls(program), start_fn);

  cbe_result_t result;
  ASSERT_TRUE(cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_m1_trivial", a, &result));
  ASSERT_NE(result.c_path, nullptr);
  ASSERT_NE(result.h_path, nullptr);
  EXPECT_STREQ(string_get_data(result.c_path),
               CLUX_TEST_TMP_DIR "/cbe_m1_trivial/src/main.c");
  EXPECT_STREQ(string_get_data(result.h_path),
               CLUX_TEST_TMP_DIR "/cbe_m1_trivial/src/main.h");
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m1_trivial/src/main.c"),
            R"CBE(#include "src/main.h"
#include "runtime/cluxrt.h"

/* Forward declarations for non-export functions (synthesized on the output side, not fed back into the parser). */
static int32_t m3f9a2c1d_helper(cluxrt_env_t *clux_env, int32_t x);
static int32_t m3f9a2c1d_helper(cluxrt_env_t *clux_env, int32_t x) {
  (void)clux_env;
  return x + 1;
}

int32_t m3f9a2c1d_start(cluxrt_env_t *clux_env) {
  int32_t r = m3f9a2c1d_helper(clux_env, 15);
  const char *s = "hi";
  const char *t = "go";
  if (cluxrt_str_eq(s, t)) {
    r = m3f9a2c1d_helper(clux_env, r);
  }
  return r;
}
)CBE");
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m1_trivial/src/main.h"),
            R"CBE(#ifndef _MAIN_H
#define _MAIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "runtime/cluxrt.h"

int32_t m3f9a2c1d_start(cluxrt_env_t *clux_env);

#endif /* _MAIN_H */
)CBE");
  cbe_result_destroy(&result);
  delete_program(&program);
  delete_allocator(&a);
}

/* M2-7b 批 24c：数字字面量类型后缀剥除——C 字面量无类型后缀，类型
   信息由声明/推断侧承载（0usize→0、1'5i32→15 分隔符+后缀复合、
   2.5f64→2.5）；无后缀 1.5 原样；十六进制 0x0F 值域字母不与后缀表
   冲突不得误剥（大小写敏感比较）。 */
TEST(CbeEmitTest, NumericSuffixStrippedGolden) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");
  node_t *body = make_block(a,
                            make_stmt_var(a, "n", "i32", make_num(a, "0usize")),
                            make_stmt_var(a, "m", "i32", make_num(a, "1'5i32")),
                            make_stmt_var(a, "f", "f64", make_num(a, "2.5f64")),
                            make_stmt_var(a, "g", "f64", make_num(a, "1.5")),
                            make_stmt_var(a, "h", "i32", make_num(a, "0x0F")),
                            make_stmt_return(a, make_ident(a, "m")),
                            nullptr);
  node_add_child(
      program_get_decls(program),
      make_stmt_func(a, "start", nullptr, make_ident(a, "i32"), body, true));

  cbe_result_t result;
  ASSERT_TRUE(cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_m1_numsuffix", a, &result));
  ASSERT_NE(result.c_path, nullptr);
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m1_numsuffix/src/main.c"),
            R"CBE(#include "src/main.h"
#include "runtime/cluxrt.h"
int32_t m3f9a2c1d_start(cluxrt_env_t *clux_env) {
  (void)clux_env;
  int32_t n = 0;
  int32_t m = 15;
  double f = 2.5;
  double g = 1.5;
  int32_t h = 0x0F;
  return m;
}
)CBE");
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m1_numsuffix/src/main.h"),
            R"CBE(#ifndef _MAIN_H
#define _MAIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "runtime/cluxrt.h"

int32_t m3f9a2c1d_start(cluxrt_env_t *clux_env);

#endif /* _MAIN_H */
)CBE");
  cbe_result_destroy(&result);
  delete_program(&program);
  delete_allocator(&a);
}

/* M2-7b 批 31：指针接收者 member 访问——sema mount 在指针接收者判定点
   从 binary "." 节点替换产出 PTR_MEMBER 专用节点（$ptr TYPE 槽判别协议
   退役），cbe 渲 p->x 与 C 指针字段访问同构。手工 AST 不经 mount 故
   直接构专用节点；真实管线替换由 conformance 门禁消费面覆盖。
   binary "." 恒渲 `.`（struct 值接收者原形态），由既有 member golden
   用例与全量回归把守。 */
TEST(CbeEmitTest, PtrMemberAccessRendersArrow) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");
  node_t *arrow = make_ptr_member(a, make_ident(a, "p"), make_ident(a, "x"));
  node_t *body = make_block(a, make_stmt_return(a, arrow), nullptr);
  node_add_child(
      program_get_decls(program),
      make_stmt_func(a, "start", nullptr, make_ident(a, "i32"), body, true));
  cbe_result_t result;
  ASSERT_TRUE(cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_ptr_member", a, &result));
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_ptr_member/src/main.c"),
            R"CBE(#include "src/main.h"
#include "runtime/cluxrt.h"
int32_t m3f9a2c1d_start(cluxrt_env_t *clux_env) {
  (void)clux_env;
  return p->x;
}
)CBE");
  cbe_result_destroy(&result);
  delete_program(&program);
  delete_allocator(&a);
}

/* 批 31 负例：PTR_MEMBER 字段名右侧非标识符叶 = 违反节点形态契约，
   显式拒绝（原批 24a 的 $ptr 通道判别已随协议切换删除）。 */
TEST(CbeEmitTest, PtrMemberBadFieldNameRejected) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");
  node_t *arrow = make_ptr_member(a, make_ident(a, "p"), make_num(a, "1"));
  node_t *body = make_block(a, make_stmt_return(a, arrow), nullptr);
  node_add_child(
      program_get_decls(program),
      make_stmt_func(a, "start", nullptr, make_ident(a, "i32"), body, true));
  cbe_result_t result;
  ASSERT_FALSE(cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_ptr_member", a, &result));
  expect_single_unsupported_error(&result, "pointer member access");
  cbe_result_destroy(&result);
  delete_program(&program);
  delete_allocator(&a);
}

/* M2-7b 批 26 机械渲染：N2 退化树 env+callee 自洽构造逐字面渲 C——
   模块级挂载 var（value 为 .$closure$N 构造）落 static struct +
   $callee 函数指针初始化器，渲段位于非 export 前置声明之后、函数
   定义之前；调用 X.$callee(X.&, args) 双符号消歧：值位置接收者渲
   挂载 var 符号（<hash>_<name>_m），$callee 字段值渲函数符号。与
   批 24b 协议塌缩（X.$callee(X.&, …)→直接调用）相对：cbe 对协议
   零感知，只做纯机械渲染。 */
TEST(CbeEmitTest, FuncValueMountMechanicalCallGolden) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");

  /* 模块级退化条目函数（非 export）：带 $env 首参 push / ping。 */
  node_t *push_params = create_func_params_node(a);
  func_params_node_add_param(
      push_params,
      make_param_of_type(
          a, "$env", make_unary(a, "*", make_ident(a, "$closure$1"))));
  func_params_node_add_param(push_params, make_param(a, "v", "i32"));
  node_t *push = make_stmt_func(a,
                                "push",
                                push_params,
                                make_ident(a, "void"),
                                make_block(a, nullptr),
                                false);
  node_t *ping_params = create_func_params_node(a);
  func_params_node_add_param(
      ping_params,
      make_param_of_type(
          a, "$env", make_unary(a, "*", make_ident(a, "$closure$2"))));
  node_t *ping = make_stmt_func(a,
                                "ping",
                                ping_params,
                                make_ident(a, "void"),
                                make_block(a, nullptr),
                                false);

  /* 模块级挂载条目：var push: $closure$1 = .$closure$1{.$callee=push}。 */
  node_t *push_ctor = create_construct_node(a);
  construct_node_set_type(push_ctor, make_ident(a, "$closure$1"));
  node_t *push_field = create_construct_field_node(a);
  construct_field_node_set_name(push_field, make_ident(a, "$callee"));
  construct_field_node_set_value(push_field, make_ident(a, "push"));
  construct_node_add_elem(push_ctor, push_field);
  node_t *push_mount =
      make_stmt_var_of_type(a, "push", make_ident(a, "$closure$1"), push_ctor);
  node_t *ping_ctor = create_construct_node(a);
  construct_node_set_type(ping_ctor, make_ident(a, "$closure$2"));
  node_t *ping_field = create_construct_field_node(a);
  construct_field_node_set_name(ping_field, make_ident(a, "$callee"));
  construct_field_node_set_value(ping_field, make_ident(a, "ping"));
  construct_node_add_elem(ping_ctor, ping_field);
  node_t *ping_mount =
      make_stmt_var_of_type(a, "ping", make_ident(a, "$closure$2"), ping_ctor);

  /* 协议调用按机械渲染落地：
     push.$callee(push.&, 1) → m…_push_m.$callee(&(m…_push_m), 1)。 */
  node_t *callee =
      make_binary(a, ".", make_ident(a, "push"), make_ident(a, "$callee"));
  node_t *call = create_call_node(a);
  call_node_set_callee(call, callee);
  call_node_add_arg(call, make_binary(a, ".&", make_ident(a, "push"), nullptr));
  call_node_add_arg(call, make_num(a, "1"));

  /* 零尾参形态：ping.$callee(ping.&) → m…_ping_m.$callee(&(m…_ping_m))。 */
  node_t *callee0 =
      make_binary(a, ".", make_ident(a, "ping"), make_ident(a, "$callee"));
  node_t *call0 = create_call_node(a);
  call_node_set_callee(call0, callee0);
  call_node_add_arg(call0,
                    make_binary(a, ".&", make_ident(a, "ping"), nullptr));

  node_t *run_body =
      make_block(a, make_stmt_expr(a, call), make_stmt_expr(a, call0), nullptr);
  node_t *run =
      make_stmt_func(a, "run", nullptr, make_ident(a, "void"), run_body, false);

  node_add_child(program_get_decls(program), push);
  node_add_child(program_get_decls(program), ping);
  node_add_child(program_get_decls(program), push_mount);
  node_add_child(program_get_decls(program), ping_mount);
  node_add_child(program_get_decls(program), run);

  cbe_result_t result;
  ASSERT_TRUE(cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_closure_call", a, &result));
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_closure_call/src/main.c"),
            R"CBE(#include "src/main.h"
#include "runtime/cluxrt.h"

/* Forward declarations for non-export functions (synthesized on the output side, not fed back into the parser). */
static void m3f9a2c1d_push(cluxrt_env_t *clux_env, $closure$1 *$env, int32_t v);
static void m3f9a2c1d_ping(cluxrt_env_t *clux_env, $closure$2 *$env);
static void m3f9a2c1d_run(cluxrt_env_t *clux_env);
static $closure$1 m3f9a2c1d_push_m = {.$callee = m3f9a2c1d_push};
static $closure$2 m3f9a2c1d_ping_m = {.$callee = m3f9a2c1d_ping};
static void m3f9a2c1d_push(cluxrt_env_t *clux_env, $closure$1 *$env, int32_t v) {
  (void)clux_env;
  (void)$env;
  (void)v;
}

static void m3f9a2c1d_ping(cluxrt_env_t *clux_env, $closure$2 *$env) {
  (void)clux_env;
  (void)$env;
}

static void m3f9a2c1d_run(cluxrt_env_t *clux_env) {
  m3f9a2c1d_push_m.$callee(clux_env, &(m3f9a2c1d_push_m), 1);
  m3f9a2c1d_ping_m.$callee(clux_env, &(m3f9a2c1d_ping_m));
}
)CBE");
  cbe_result_destroy(&result);
  delete_program(&program);
  delete_allocator(&a);
}

/* D8 分层布局：emit 成功后 cluxrt.{c,h} 逐字复制进 <out>/runtime/，
   与源码树 CLUX_RUNTIME_DIR 产物字节相等（产物目录自包含，编译加
   -I<out> 即可引用 "runtime/cluxrt.h"，不依赖源码树）。 */
TEST(CbeEmitTest, RuntimeFilesCopiedVerbatim) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");
  node_t *body = make_block(a, make_stmt_return(a, make_num(a, "0")), nullptr);
  node_add_child(
      program_get_decls(program),
      make_stmt_func(a, "start", nullptr, make_ident(a, "i32"), body, true));
  cbe_result_t result;
  ASSERT_TRUE(cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_runtime_copy", a, &result));
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_runtime_copy/runtime/cluxrt.c"),
            read_file(CLUX_RUNTIME_DIR "/cluxrt.c"));
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_runtime_copy/runtime/cluxrt.h"),
            read_file(CLUX_RUNTIME_DIR "/cluxrt.h"));
  cbe_result_destroy(&result);
  delete_program(&program);
  delete_allocator(&a);
}

/* T3.2 目录同构落盘：module_name 为模块相对源码树路径（lib/shapes）时
   产物落 <out>/src/lib/shapes.c+.h，子目录按需创建；include guard 消毒
   分隔符（_LIB_SHAPES_H）；单文件特例（main）落 <out>/src/main.c 扁平
   形态不变。 */
TEST(CbeEmitTest, NestedModulePathLaysOutDirIsomorphic) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m8b2f4d6a");
  program_set_module_name(program, "lib/shapes");
  node_t *body = make_block(a, make_stmt_return(a, make_num(a, "0")), nullptr);
  node_add_child(
      program_get_decls(program),
      make_stmt_func(a, "start", nullptr, make_ident(a, "i32"), body, true));
  cbe_result_t result;
  bool emitted = cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_nested_path", a, &result);
  for (size_t i = 0; result.errors && i < vec_get_size(result.errors); i++) {
    clux_error_t *e = (clux_error_t *)vec_get(result.errors, i);
    ADD_FAILURE() << "emit error: " << error_get_message(e);
  }
  ASSERT_TRUE(emitted);
  EXPECT_STREQ(string_get_data(result.c_path),
               CLUX_TEST_TMP_DIR "/cbe_nested_path/src/lib/shapes.c");
  EXPECT_STREQ(string_get_data(result.h_path),
               CLUX_TEST_TMP_DIR "/cbe_nested_path/src/lib/shapes.h");
  std::string h_text =
      read_file(CLUX_TEST_TMP_DIR "/cbe_nested_path/src/lib/shapes.h");
  EXPECT_NE(h_text.find("_LIB_SHAPES_H"), std::string::npos);
  EXPECT_NE(h_text.find("#endif /* _LIB_SHAPES_H */"), std::string::npos);
  EXPECT_TRUE(!read_file(CLUX_TEST_TMP_DIR "/cbe_nested_path/src/lib/shapes.c")
                   .empty());
  cbe_result_destroy(&result);
  delete_program(&program);
  delete_allocator(&a);

  /* 单文件特例：词干无路径段 → <out>/src/main.c 扁平落盘（现状等价）。 */
  allocator_t *a2 = create_allocator(malloc, free);
  program_t *program2 = make_program(a2, "m8b2f4d6a");
  node_t *body2 =
      make_block(a2, make_stmt_return(a2, make_num(a2, "0")), nullptr);
  node_add_child(
      program_get_decls(program2),
      make_stmt_func(a2, "start", nullptr, make_ident(a2, "i32"), body2, true));
  cbe_result_t result2;
  ASSERT_TRUE(cbe_emit_program(
      program2, CLUX_TEST_TMP_DIR "/cbe_nested_path_single", a2, &result2));
  EXPECT_STREQ(string_get_data(result2.c_path),
               CLUX_TEST_TMP_DIR "/cbe_nested_path_single/src/main.c");
  EXPECT_STREQ(string_get_data(result2.h_path),
               CLUX_TEST_TMP_DIR "/cbe_nested_path_single/src/main.h");
  cbe_result_destroy(&result2);
  delete_program(&program2);
  delete_allocator(&a2);
}

/* T3.3 include src/ 前缀镜像翻译（§5.25 规则 1a）：
   import b from "./lib/b" → 使用方 .c/.h 均出 #include "src/lib/b.h"；
   多级嵌套 ./a/b/c → src/a/b/c.h；cluxrt 同锚点 runtime/cluxrt.h；
   全部相对 -I<out>，无 ../ 攀爬。 */
TEST(CbeEmitTest, ImportMirrorIncludeGolden) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m8b2f4d6a");
  node_add_child(program_get_decls(program),
                 make_stmt_import(a, "b", "\"./lib/b\""));
  node_add_child(program_get_decls(program),
                 make_stmt_import(a, "deep", "\"./a/b/c\""));
  node_t *body = make_block(a, make_stmt_return(a, make_num(a, "0")), nullptr);
  node_add_child(
      program_get_decls(program),
      make_stmt_func(a, "start", nullptr, make_ident(a, "i32"), body, true));
  cbe_result_t result;
  bool emitted = cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_import_mirror", a, &result);
  for (size_t i = 0; result.errors && i < vec_get_size(result.errors); i++) {
    clux_error_t *e = (clux_error_t *)vec_get(result.errors, i);
    ADD_FAILURE() << "emit error: " << error_get_message(e);
  }
  ASSERT_TRUE(emitted);
  std::string c_text =
      read_file(CLUX_TEST_TMP_DIR "/cbe_import_mirror/src/main.c");
  std::string h_text =
      read_file(CLUX_TEST_TMP_DIR "/cbe_import_mirror/src/main.h");
  EXPECT_NE(c_text.find("#include \"src/lib/b.h\"\n"), std::string::npos);
  EXPECT_NE(c_text.find("#include \"src/a/b/c.h\"\n"), std::string::npos);
  EXPECT_NE(h_text.find("#include \"src/lib/b.h\"\n"), std::string::npos);
  EXPECT_NE(h_text.find("#include \"src/a/b/c.h\"\n"), std::string::npos);
  /* cluxrt 同 -I<out> 锚点（.c 消费契约头）。 */
  EXPECT_NE(c_text.find("#include \"runtime/cluxrt.h\"\n"), std::string::npos);
  cbe_result_destroy(&result);
  delete_program(&program);
  delete_allocator(&a);
}

/* T3.3 嵌套模块 .. 消解：lib/shapes import "../util" → 相对源码目录
   join 归一 → #include "src/util.h"（相对 -I<out>，无 ../ 攀爬）。 */
TEST(CbeEmitTest, ImportMirrorParentDirResolves) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m8b2f4d6a");
  program_set_module_name(program, "lib/shapes");
  node_add_child(program_get_decls(program),
                 make_stmt_import(a, "util", "\"../util\""));
  node_t *body = make_block(a, make_stmt_return(a, make_num(a, "0")), nullptr);
  node_add_child(
      program_get_decls(program),
      make_stmt_func(a, "start", nullptr, make_ident(a, "i32"), body, true));
  cbe_result_t result;
  bool emitted = cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_import_parent", a, &result);
  for (size_t i = 0; result.errors && i < vec_get_size(result.errors); i++) {
    clux_error_t *e = (clux_error_t *)vec_get(result.errors, i);
    ADD_FAILURE() << "emit error: " << error_get_message(e);
  }
  ASSERT_TRUE(emitted);
  std::string h_text =
      read_file(CLUX_TEST_TMP_DIR "/cbe_import_parent/src/lib/shapes.h");
  EXPECT_NE(h_text.find("#include \"src/util.h\"\n"), std::string::npos);
  cbe_result_destroy(&result);
  delete_program(&program);
  delete_allocator(&a);
}

/* T3.3 逃逸门（双保险）：lib/shapes import "../../evil"——".." 消解
   越出项目根，报错拒绝，产物路径保持 NULL。 */
TEST(CbeEmitTest, ImportMirrorEscapeRejected) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m8b2f4d6a");
  program_set_module_name(program, "lib/shapes");
  node_add_child(program_get_decls(program),
                 make_stmt_import(a, "evil", "\"../../evil\""));
  cbe_result_t result;
  bool emitted = cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_import_escape", a, &result);
  EXPECT_FALSE(emitted);
  ASSERT_TRUE(result.errors != nullptr);
  ASSERT_EQ(vec_get_size(result.errors), 1u);
  clux_error_t *e = (clux_error_t *)vec_get(result.errors, 0);
  EXPECT_NE(std::string(error_get_message(e))
                .find("import path escapes project root in C include mirror"),
            std::string::npos);
  cbe_result_destroy(&result);
  delete_program(&program);
  delete_allocator(&a);
}

/* T3.4（US202612160001，DT 验收替代 e2e）双模块同目录 emit：
   main import lib/shapes → 落盘路径目录同构（<out>/src/lib/shapes.* 与
   <out>/src/main.*）；include 文本镜像（#include "src/lib/shapes.h"）；
   cluxrt 单份同锚点；双模块同名导出符号经 module_hash 前缀消歧——
   各自 .c 只含本模块前缀定义，零冲突。hash 由测试直接控制
   （make_program 注入），不依赖 FNV 复算。 */
TEST(CbeEmitTest, MultiModuleEmitLaysOutAndIncludes) {
  allocator_t *a = create_allocator(malloc, free);
  std::string out = CLUX_TEST_TMP_DIR "/cbe_multi_modules";
  /* shapes 模块（lib/shapes）：export value(): i32，hash a1b2c3d4。 */
  program_t *shapes = make_program(a, "a1b2c3d4");
  program_set_module_name(shapes, "lib/shapes");
  node_add_child(
      program_get_decls(shapes),
      make_stmt_func(
          a,
          "value",
          nullptr,
          make_ident(a, "i32"),
          make_block(a, make_stmt_return(a, make_num(a, "7")), nullptr),
          true));
  /* main 模块：import shapes from "./lib/shapes" + export start/value。 */
  program_t *main_prog = make_program(a, "m3f9a2c1d");
  node_add_child(program_get_decls(main_prog),
                 make_stmt_import(a, "shapes", "\"./lib/shapes\""));
  node_add_child(
      program_get_decls(main_prog),
      make_stmt_func(
          a,
          "start",
          nullptr,
          make_ident(a, "i32"),
          make_block(a, make_stmt_return(a, make_num(a, "0")), nullptr),
          true));
  node_add_child(
      program_get_decls(main_prog),
      make_stmt_func(
          a,
          "value",
          nullptr,
          make_ident(a, "i32"),
          make_block(a, make_stmt_return(a, make_num(a, "1")), nullptr),
          true));
  cbe_result_t result_shapes;
  cbe_result_t result_main;
  bool emitted_shapes =
      cbe_emit_program(shapes, out.c_str(), a, &result_shapes);
  bool emitted_main = cbe_emit_program(main_prog, out.c_str(), a, &result_main);
  for (size_t i = 0;
       result_shapes.errors && i < vec_get_size(result_shapes.errors);
       i++) {
    clux_error_t *e = (clux_error_t *)vec_get(result_shapes.errors, i);
    ADD_FAILURE() << "shapes emit error: " << error_get_message(e);
  }
  for (size_t i = 0; result_main.errors && i < vec_get_size(result_main.errors);
       i++) {
    clux_error_t *e = (clux_error_t *)vec_get(result_main.errors, i);
    ADD_FAILURE() << "main emit error: " << error_get_message(e);
  }
  ASSERT_TRUE(emitted_shapes);
  ASSERT_TRUE(emitted_main);

  /* 落盘路径：目录结构与源码树同构，两模块共存同一 <out>。 */
  EXPECT_STREQ(string_get_data(result_shapes.c_path),
               (out + "/src/lib/shapes.c").c_str());
  EXPECT_STREQ(string_get_data(result_shapes.h_path),
               (out + "/src/lib/shapes.h").c_str());
  EXPECT_STREQ(string_get_data(result_main.c_path),
               (out + "/src/main.c").c_str());
  EXPECT_STREQ(string_get_data(result_main.h_path),
               (out + "/src/main.h").c_str());
  std::string main_c = read_file((out + "/src/main.c").c_str());
  std::string main_h = read_file((out + "/src/main.h").c_str());
  std::string shapes_c = read_file((out + "/src/lib/shapes.c").c_str());
  /* include 文本镜像：使用方引用被导入模块头（-I<out> 锚点）。 */
  EXPECT_NE(main_c.find("#include \"src/lib/shapes.h\"\n"), std::string::npos);
  EXPECT_NE(main_h.find("#include \"src/lib/shapes.h\"\n"), std::string::npos);
  /* cluxrt 单份：两模块 .c 同锚点 runtime/cluxrt.h。 */
  EXPECT_NE(main_c.find("#include \"runtime/cluxrt.h\"\n"), std::string::npos);
  EXPECT_NE(shapes_c.find("#include \"runtime/cluxrt.h\"\n"),
            std::string::npos);
  /* 符号消歧：同名导出 value 经 module_hash 前缀零冲突——各 .c 只含
     本模块前缀定义（naming 规则 1：<module_hash>_<name>）。 */
  EXPECT_NE(shapes_c.find("int32_t a1b2c3d4_value(cluxrt_env_t *clux_env) {"),
            std::string::npos);
  EXPECT_NE(main_c.find("int32_t m3f9a2c1d_value(cluxrt_env_t *clux_env) {"),
            std::string::npos);
  EXPECT_EQ(shapes_c.find("m3f9a2c1d_value"), std::string::npos);
  EXPECT_EQ(main_c.find("a1b2c3d4_value"), std::string::npos);
  cbe_result_destroy(&result_shapes);
  cbe_result_destroy(&result_main);
  delete_program(&shapes);
  delete_program(&main_prog);
  delete_allocator(&a);
}

/* T3.4 跨模块泛型物化体渲染归属定义方（delta-design §7③）：
   物化实例（Box$i32，T2.2 路由归定义方 + 导出面 declare）的 C 定义
   只出现在定义方 .c——naming $→_ 消解为 a1b2c3d4_Box_i32；使用方
   callee 以定义方前缀名引用（未消解原文放行通道，同
   EntryModulesLinkAndRun 协议），不携带定义体。 */
TEST(CbeEmitTest, MultiModuleInstantiationOwnedByDefiner) {
  allocator_t *a = create_allocator(malloc, free);
  std::string out = CLUX_TEST_TMP_DIR "/cbe_multi_inst";
  /* 定义方 lib/shapes：物化体 Box$i32 归属本模块（export 面实例名）。 */
  program_t *shapes = make_program(a, "a1b2c3d4");
  program_set_module_name(shapes, "lib/shapes");
  node_add_child(
      program_get_decls(shapes),
      make_stmt_func(
          a,
          "Box$i32",
          nullptr,
          make_ident(a, "i32"),
          make_block(a, make_stmt_return(a, make_num(a, "42")), nullptr),
          true));
  /* 使用方 main：import + start() 引用定义方前缀名。 */
  program_t *main_prog = make_program(a, "m3f9a2c1d");
  node_add_child(program_get_decls(main_prog),
                 make_stmt_import(a, "shapes", "\"./lib/shapes\""));
  node_add_child(
      program_get_decls(main_prog),
      make_stmt_func(
          a,
          "start",
          nullptr,
          make_ident(a, "i32"),
          make_block(a,
                     make_stmt_return(a, make_call(a, "a1b2c3d4_Box_i32")),
                     nullptr),
          true));
  cbe_result_t result_shapes;
  cbe_result_t result_main;
  bool emitted_shapes =
      cbe_emit_program(shapes, out.c_str(), a, &result_shapes);
  bool emitted_main = cbe_emit_program(main_prog, out.c_str(), a, &result_main);
  for (size_t i = 0;
       result_shapes.errors && i < vec_get_size(result_shapes.errors);
       i++) {
    clux_error_t *e = (clux_error_t *)vec_get(result_shapes.errors, i);
    ADD_FAILURE() << "shapes emit error: " << error_get_message(e);
  }
  for (size_t i = 0; result_main.errors && i < vec_get_size(result_main.errors);
       i++) {
    clux_error_t *e = (clux_error_t *)vec_get(result_main.errors, i);
    ADD_FAILURE() << "main emit error: " << error_get_message(e);
  }
  ASSERT_TRUE(emitted_shapes);
  ASSERT_TRUE(emitted_main);
  std::string shapes_c = read_file((out + "/src/lib/shapes.c").c_str());
  std::string main_c = read_file((out + "/src/main.c").c_str());
  /* 定义方：naming $→_ 消解 + module_hash 前缀定义体渲染在本 .c。 */
  EXPECT_NE(shapes_c.find("int32_t a1b2c3d4_Box_i32(cluxrt_env_t *clux_env) {"),
            std::string::npos);
  /* 使用方：仅引用（调用点 + include），零定义体。 */
  EXPECT_NE(main_c.find("a1b2c3d4_Box_i32(clux_env)"), std::string::npos);
  EXPECT_NE(main_c.find("#include \"src/lib/shapes.h\"\n"), std::string::npos);
  EXPECT_EQ(main_c.find("int32_t a1b2c3d4_Box_i32(cluxrt_env_t *clux_env) {"),
            std::string::npos);
  cbe_result_destroy(&result_shapes);
  cbe_result_destroy(&result_main);
  delete_program(&shapes);
  delete_program(&main_prog);
  delete_allocator(&a);
}

/* 优先级最小加括号：a-(b-c) 保括号、(a-b)-c 不加；as 转型
   (T)(expr)；嵌套一元强制括住（防 "--" 黏连）；*T 指针类型星号贴
   名；*p 解引用赋值；else-if 链；while + break/continue。 */
TEST(CbeEmitTest, ParensAndChainGolden) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");
  node_t *body = make_block(a, nullptr);

  /* int32_t a = 1 + 2 * 3;——右子紧绑定不加括号 */
  node_add_child(
      body,
      make_stmt_var(
          a,
          "a",
          "i32",
          make_binary(
              a,
              "+",
              make_num(a, "1"),
              make_binary(a, "*", make_num(a, "2"), make_num(a, "3")))));
  /* int32_t b = (1 + 2) * 3;——group 自备括号 */
  node_add_child(
      body,
      make_stmt_var(
          a,
          "b",
          "i32",
          make_binary(
              a,
              "*",
              make_group(
                  a, make_binary(a, "+", make_num(a, "1"), make_num(a, "2"))),
              make_num(a, "3"))));
  /* int64_t c = (int64_t)((a + b));——binary-as 转型，操作数 min=
     PR_PREC_AS(95) 强制括住（防转型目标黏连） */
  node_add_child(
      body,
      make_stmt_var(
          a,
          "c",
          "i64",
          make_binary(
              a,
              "as",
              make_binary(a, "+", make_ident(a, "a"), make_ident(a, "b")),
              make_ident(a, "i64"))));
  /* int32_t d = -(-a);——嵌套一元括住 */
  node_add_child(
      body,
      make_stmt_var(
          a,
          "d",
          "i32",
          make_unary(a, "-", make_unary(a, "-", make_ident(a, "a")))));
  /* int32_t *p = &a;——*T 指针类型 + 取地址 */
  node_add_child(
      body,
      make_stmt_var_of_type(a,
                            "p",
                            make_binary(a, "*", nullptr, make_ident(a, "i32")),
                            make_unary(a, "&", make_ident(a, "a"))));
  /* *p = 5;——解引用在赋值左侧 */
  node_add_child(
      body,
      make_stmt_expr(a,
                     make_assign(a,
                                 make_unary(a, "*", make_ident(a, "p")),
                                 make_num(a, "5"))));
  /* a = (int32_t)(c) + d;——as 作二元操作数 */
  node_add_child(
      body,
      make_stmt_expr(a,
                     make_assign(a,
                                 make_ident(a, "a"),
                                 make_binary(a,
                                             "+",
                                             make_binary(a,
                                                         "as",
                                                         make_ident(a, "c"),
                                                         make_ident(a, "i32")),
                                             make_ident(a, "d")))));
  /* if / else if / else 链 */
  node_t *else_block = make_block(
      a,
      make_stmt_expr(a, make_assign(a, make_ident(a, "a"), make_num(a, "0"))),
      nullptr);
  node_t *else_if = create_stmt_if_node(a);
  stmt_if_node_set_condition(
      else_if, make_binary(a, "==", make_ident(a, "a"), make_ident(a, "b")));
  stmt_if_node_set_then(
      else_if,
      make_block(a,
                 make_stmt_expr(
                     a, make_assign(a, make_ident(a, "a"), make_ident(a, "d"))),
                 nullptr));
  stmt_if_node_set_else(else_if, else_block);
  node_t *if_stmt = create_stmt_if_node(a);
  stmt_if_node_set_condition(
      if_stmt, make_binary(a, "<", make_ident(a, "a"), make_ident(a, "b")));
  stmt_if_node_set_then(
      if_stmt,
      make_block(a,
                 make_stmt_expr(
                     a, make_assign(a, make_ident(a, "a"), make_ident(a, "b"))),
                 nullptr));
  stmt_if_node_set_else(if_stmt, else_if);
  node_add_child(body, if_stmt);
  /* while + continue/break（单语句分支就地包块）。 */
  node_t *if_cont = create_stmt_if_node(a);
  stmt_if_node_set_condition(
      if_cont, make_binary(a, "==", make_ident(a, "a"), make_num(a, "7")));
  stmt_if_node_set_then(
      if_cont, make_block(a, create_node(a, CLUX_NODE_STMT_CONTINUE), nullptr));
  node_t *if_brk = create_stmt_if_node(a);
  stmt_if_node_set_condition(
      if_brk, make_binary(a, "==", make_ident(a, "a"), make_num(a, "5")));
  stmt_if_node_set_then(
      if_brk, make_block(a, create_node(a, CLUX_NODE_STMT_BREAK), nullptr));
  node_t *while_stmt = create_stmt_while_node(a);
  stmt_while_node_set_condition(
      while_stmt, make_binary(a, ">", make_ident(a, "a"), make_num(a, "0")));
  stmt_while_node_set_body(
      while_stmt,
      make_block(
          a,
          make_stmt_expr(
              a,
              make_assign(
                  a,
                  make_ident(a, "a"),
                  make_binary(a, "-", make_ident(a, "a"), make_num(a, "1")))),
          if_cont,
          if_brk,
          nullptr));
  node_add_child(body, while_stmt);
  node_add_child(body, make_stmt_return(a, make_ident(a, "a")));

  node_add_child(
      program_get_decls(program),
      make_stmt_func(a, "start", nullptr, make_ident(a, "i32"), body, true));

  cbe_result_t result;
  ASSERT_TRUE(cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_m1_parens", a, &result));
  ASSERT_NE(result.c_path, nullptr);
  ASSERT_NE(result.h_path, nullptr);
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m1_parens/src/main.c"),
            R"CBE(#include "src/main.h"
#include "runtime/cluxrt.h"
int32_t m3f9a2c1d_start(cluxrt_env_t *clux_env) {
  (void)clux_env;
  int32_t a = 1 + 2 * 3;
  int32_t b = (1 + 2) * 3;
  int64_t c = (int64_t)((a + b));
  int32_t d = -(-a);
  int32_t *p = &a;
  *p = 5;
  a = (int32_t)(c) + d;
  if (a < b) {
    a = b;
  } else if (a == b) {
    a = d;
  } else {
    a = 0;
  }
  while (a > 0) {
    a = a - 1;
    if (a == 7) {
      continue;
    }
    if (a == 5) {
      break;
    }
  }
  return a;
}
)CBE");
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m1_parens/src/main.h"),
            R"CBE(#ifndef _MAIN_H
#define _MAIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "runtime/cluxrt.h"

int32_t m3f9a2c1d_start(cluxrt_env_t *clux_env);

#endif /* _MAIN_H */
)CBE");
  cbe_result_destroy(&result);
  delete_program(&program);
  delete_allocator(&a);
}

/* 标量签名版图：多形参（i64/f64/bool 映射）+ str 返回类型星号贴名
   （const char *sym，无多余空格）。 */
TEST(CbeEmitTest, ScalarSignatureGolden) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");
  node_t *params = create_func_params_node(a);
  func_params_node_add_param(params, make_param(a, "x", "i64"));
  func_params_node_add_param(params, make_param(a, "y", "f64"));
  func_params_node_add_param(params, make_param(a, "z", "bool"));
  /* 形参全数使用：M1 收口要求产物 cc -std=c11 -Wall -Wextra 零警告，
     未使用形参会触发 -Wunused-parameter。 */
  node_t *if_big = create_stmt_if_node(a);
  stmt_if_node_set_condition(
      if_big, make_binary(a, ">", make_ident(a, "x"), make_ident(a, "y")));
  stmt_if_node_set_then(
      if_big,
      make_block(a,
                 make_stmt_return(
                     a, make_text_node(a, CLUX_NODE_LITERAL_STRING, "\"big\"")),
                 nullptr));
  node_t *if_flag = create_stmt_if_node(a);
  stmt_if_node_set_condition(if_flag, make_ident(a, "z"));
  stmt_if_node_set_then(
      if_flag,
      make_block(
          a,
          make_stmt_return(
              a, make_text_node(a, CLUX_NODE_LITERAL_STRING, "\"done\"")),
          nullptr));
  node_add_child(
      program_get_decls(program),
      make_stmt_func(
          a,
          "conv",
          params,
          make_ident(a, "str"),
          make_block(
              a,
              if_big,
              if_flag,
              make_stmt_return(
                  a, make_text_node(a, CLUX_NODE_LITERAL_STRING, "\"none\"")),
              nullptr),
          true));

  cbe_result_t result;
  ASSERT_TRUE(cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_m1_scalars", a, &result));
  ASSERT_NE(result.c_path, nullptr);
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m1_scalars/src/main.c"),
            R"CBE(#include "src/main.h"
#include "runtime/cluxrt.h"
const char *m3f9a2c1d_conv(cluxrt_env_t *clux_env, int64_t x, double y, bool z) {
  (void)clux_env;
  if (x > y) {
    return "big";
  }
  if (z) {
    return "done";
  }
  return "none";
}
)CBE");
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m1_scalars/src/main.h"),
            R"CBE(#ifndef _MAIN_H
#define _MAIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "runtime/cluxrt.h"

const char *m3f9a2c1d_conv(cluxrt_env_t *clux_env, int64_t x, double y, bool z);

#endif /* _MAIN_H */
)CBE");
  cbe_result_destroy(&result);
  delete_program(&program);
  delete_allocator(&a);
}

/* US202612180001 v2 T3.1：UNUSED 槽 presence 渲
   __attribute__((unused)) 前缀（仅定义处）；ORIG_NAME 槽（用户
   [[#name("x")]] 带引号形态）渲 orig 行注释。attribute 位置=orig
   注释之后、static 之前；static 前置声明（FWD_LOCAL）零标注。 */
TEST(CbeEmitTest, UnusedAttrAndOrigCommentGolden) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");
  node_t *helper = make_stmt_func(
      a, "unused_helper", nullptr, nullptr, make_block(a, nullptr), false);
  node_t *decl = stmt_func_node_get_func_decl(helper);
  ASSERT_NE(decl, nullptr);
  /* ORIG_NAME：用户标记带引号原文（printer 剥首尾引号后与渲染名比对，
     mangled 名恒带模块前缀 → orig 注释必渲）。 */
  func_decl_node_set_orig_name(
      decl, make_text_node(a, CLUX_NODE_LITERAL_STRING, "\"unused_helper\""));
  func_decl_node_set_unused(decl, create_builtin_node(a));
  node_add_child(program_get_decls(program), helper);

  cbe_result_t result;
  ASSERT_TRUE(cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_unused_attr", a, &result));
  std::string c_text =
      read_file(CLUX_TEST_TMP_DIR "/cbe_unused_attr/src/main.c");
  /* attribute 恰一处：orig 注释行后、static 前（定义签名头部逐字节）。 */
  EXPECT_EQ(c_text.find("/* orig: unused_helper */\n"
                        "__attribute__((unused)) static void "
                        "m3f9a2c1d_unused_helper(cluxrt_env_t *clux_env) {"),
            c_text.find("/* orig: unused_helper */"));
  EXPECT_EQ(c_text.find("__attribute__((unused))"),
            c_text.rfind("__attribute__((unused))"));
  /* static 前置声明（FWD_LOCAL）零标注：裸声明行前无 orig 注释与
     attribute（声明行恰一处，且不邻接注释）。 */
  size_t fwd = c_text.find("static void m3f9a2c1d_unused_helper"
                           "(cluxrt_env_t *clux_env);");
  EXPECT_NE(fwd, std::string::npos);
  EXPECT_NE(fwd,
            c_text.find("/* orig: unused_helper */\n"
                        "__attribute__((unused))"));
  cbe_result_destroy(&result);
  delete_program(&program);
  delete_allocator(&a);
}

/* ---- M2-1：[]T 切片胖指针（D4） ---- */

/* []T 形参/返回/局部 var：clux_slice_<elem> typedef 渲染期收集、.h
   includes 后前插；同 slice 去重（多次出现 typedef 仅一条）；嵌套
   [][]i32 递归注册保依赖序；[]str 元素已 const char * 不重复 const、
   尾星直接贴 ptr。 */
TEST(CbeEmitTest, SliceTypedefGolden) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");
  /* 类型节点各处独立构建：AST 节点由父树独占持有，禁止跨树共享
     （销毁按 children 递归，双父引用即双重释放）。 */
  /* export take(v: []i32, t: []str): []i32 { var s: []i32 = v;
     words(t); return s; }——t 传入 words 保调用链完整（未引用
     static 会触发 -Wunused-function，M2-1 语料须自闭合）。 */
  node_t *take_params = create_func_params_node(a);
  func_params_node_add_param(
      take_params,
      make_param_of_type(
          a, "v", make_binary(a, "[]", nullptr, make_ident(a, "i32"))));
  func_params_node_add_param(
      take_params,
      make_param_of_type(
          a, "t", make_binary(a, "[]", nullptr, make_ident(a, "str"))));
  node_t *call_words = make_call(a, "words");
  call_node_add_arg(call_words, make_ident(a, "t"));
  node_t *take = make_stmt_func(
      a,
      "take",
      take_params,
      make_binary(a, "[]", nullptr, make_ident(a, "i32")),
      make_block(a,
                 make_stmt_var_of_type(
                     a,
                     "s",
                     make_binary(a, "[]", nullptr, make_ident(a, "i32")),
                     make_ident(a, "v")),
                 make_stmt_expr(a, call_words),
                 make_stmt_return(a, make_ident(a, "s")),
                 nullptr),
      true);
  /* 非 export words(w: []str): []str { return w; } */
  node_t *words_params = create_func_params_node(a);
  func_params_node_add_param(
      words_params,
      make_param_of_type(
          a, "w", make_binary(a, "[]", nullptr, make_ident(a, "str"))));
  node_t *words = make_stmt_func(
      a,
      "words",
      words_params,
      make_binary(a, "[]", nullptr, make_ident(a, "str")),
      make_block(a, make_stmt_return(a, make_ident(a, "w")), nullptr),
      false);
  /* export nest(m: [][]i32): [][]i32 { return m; } */
  node_t *nest_params = create_func_params_node(a);
  func_params_node_add_param(
      nest_params,
      make_param_of_type(
          a,
          "m",
          make_binary(a,
                      "[]",
                      nullptr,
                      make_binary(a, "[]", nullptr, make_ident(a, "i32")))));
  node_t *nest = make_stmt_func(
      a,
      "nest",
      nest_params,
      make_binary(a,
                  "[]",
                  nullptr,
                  make_binary(a, "[]", nullptr, make_ident(a, "i32"))),
      make_block(a, make_stmt_return(a, make_ident(a, "m")), nullptr),
      true);
  node_add_child(program_get_decls(program), take);
  node_add_child(program_get_decls(program), words);
  node_add_child(program_get_decls(program), nest);

  cbe_result_t result;
  ASSERT_TRUE(
      cbe_emit_program(program, CLUX_TEST_TMP_DIR "/cbe_m2_slice", a, &result));
  ASSERT_NE(result.c_path, nullptr);
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_slice/src/main.c"),
            R"CBE(#include "src/main.h"
#include "runtime/cluxrt.h"

/* Forward declarations for non-export functions (synthesized on the output side, not fed back into the parser). */
static clux_slice_str m3f9a2c1d_words(cluxrt_env_t *clux_env, clux_slice_str w);
clux_slice_i32 m3f9a2c1d_take(cluxrt_env_t *clux_env, clux_slice_i32 v, clux_slice_str t) {
  clux_slice_i32 s = v;
  m3f9a2c1d_words(clux_env, t);
  return s;
}

static clux_slice_str m3f9a2c1d_words(cluxrt_env_t *clux_env, clux_slice_str w) {
  (void)clux_env;
  return w;
}

clux_slice_clux_slice_i32 m3f9a2c1d_nest(cluxrt_env_t *clux_env, clux_slice_clux_slice_i32 m) {
  (void)clux_env;
  return m;
}
)CBE");
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_slice/src/main.h"),
            R"CBE(#ifndef _MAIN_H
#define _MAIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "runtime/cluxrt.h"

typedef struct clux_slice_i32 {
  int32_t *ptr;
  size_t len;
} clux_slice_i32;

typedef struct clux_slice_str {
  const char **ptr;
  size_t len;
} clux_slice_str;

typedef struct clux_slice_clux_slice_i32 {
  clux_slice_i32 *ptr;
  size_t len;
} clux_slice_clux_slice_i32;

clux_slice_i32 m3f9a2c1d_take(cluxrt_env_t *clux_env, clux_slice_i32 v, clux_slice_str t);
clux_slice_clux_slice_i32 m3f9a2c1d_nest(cluxrt_env_t *clux_env, clux_slice_clux_slice_i32 m);

#endif /* _MAIN_H */
)CBE");
  cbe_result_destroy(&result);
  delete_program(&program);
  delete_allocator(&a);
}

/* [N]T 定长数组（左子为长度）：M2-7b 起放行——pr_array_type 渲
   clux_arr_<N>_<elem> typedef。symbol 文本取 "[2]"（长度居中形态）
   覆盖结构匹配。 */
TEST(CbeEmitTest, FixedLengthArrayTypeEmitted) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");
  node_add_child(
      program_get_decls(program),
      make_stmt_func(
          a,
          "f",
          nullptr,
          make_ident(a, "i32"),
          make_block(
              a,
              make_stmt_var_of_type(
                  a,
                  "arr",
                  make_binary(a, "[2]", make_num(a, "2"), make_ident(a, "i32")),
                  make_num(a, "0")),
              nullptr),
          true));
  cbe_result_t result;
  ASSERT_TRUE(
      cbe_emit_program(program, CLUX_TEST_TMP_DIR "/cbe_m2_array", a, &result));
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_array/src/main.c"),
            R"CBE(#include "src/main.h"
#include "runtime/cluxrt.h"
typedef struct clux_arr_2_i32 {
  int32_t data[2];
} clux_arr_2_i32;

int32_t m3f9a2c1d_f(cluxrt_env_t *clux_env) {
  (void)clux_env;
  clux_arr_2_i32 arr = 0;
}
)CBE");
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_array/src/main.h"),
            R"CBE(#ifndef _MAIN_H
#define _MAIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "runtime/cluxrt.h"

int32_t m3f9a2c1d_f(cluxrt_env_t *clux_env);

#endif /* _MAIN_H */
)CBE");
  cbe_result_destroy(&result);
  delete_program(&program);
  delete_allocator(&a);
}

/* ---- M2-7b 批 29：切片 base 判别通道 ---- */

/* 切片复合字面量 base 通道黄金语料（真实管线 CHANNEL 槽由 mount 按 base
   类型 unwrap 回填，手工 AST 模拟回填态）——$slice 渲 (v).ptr + lo
   （切片基是 clux_slice 结构值，指针须取 .ptr 字段）；$arr 渲 (d).data
   + lo（clux_arr 包裹结构取 .data 数组成员后衰减）；通道缺省为指针/str
   基，原生指针算术 p + lo 保持批 15 渲染。 */
TEST(CbeEmitTest, SliceBaseChannelGolden) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");
  /* export f(v: []i32, lo: usize, hi: usize): []i32
        { return v[lo:hi]; }——$slice 通道。 */
  node_t *s1 = create_slice_node(a);
  slice_node_set_base(s1, make_ident(a, "v"));
  slice_node_set_lo(s1, make_ident(a, "lo"));
  slice_node_set_hi(s1, make_ident(a, "hi"));
  slice_node_set_type(s1, make_ident(a, "i32"));
  slice_node_set_channel(s1, make_ident(a, "$slice"));
  node_t *f_params = create_func_params_node(a);
  func_params_node_add_param(
      f_params,
      make_param_of_type(
          a, "v", make_binary(a, "[]", nullptr, make_ident(a, "i32"))));
  func_params_node_add_param(f_params, make_param(a, "lo", "usize"));
  func_params_node_add_param(f_params, make_param(a, "hi", "usize"));
  node_add_child(
      program_get_decls(program),
      make_stmt_func(a,
                     "f",
                     f_params,
                     make_binary(a, "[]", nullptr, make_ident(a, "i32")),
                     make_block(a, make_stmt_return(a, s1), nullptr),
                     true));
  /* export g(d: [4]i32, lo: usize, hi: usize): []i32
        { return d[lo:hi]; }——$arr 通道。 */
  node_t *s2 = create_slice_node(a);
  slice_node_set_base(s2, make_ident(a, "d"));
  slice_node_set_lo(s2, make_ident(a, "lo"));
  slice_node_set_hi(s2, make_ident(a, "hi"));
  slice_node_set_type(s2, make_ident(a, "i32"));
  slice_node_set_channel(s2, make_ident(a, "$arr"));
  node_t *g_params = create_func_params_node(a);
  func_params_node_add_param(
      g_params,
      make_param_of_type(
          a,
          "d",
          make_binary(a, "[4]", make_num(a, "4"), make_ident(a, "i32"))));
  func_params_node_add_param(g_params, make_param(a, "lo", "usize"));
  func_params_node_add_param(g_params, make_param(a, "hi", "usize"));
  node_add_child(
      program_get_decls(program),
      make_stmt_func(a,
                     "g",
                     g_params,
                     make_binary(a, "[]", nullptr, make_ident(a, "i32")),
                     make_block(a, make_stmt_return(a, s2), nullptr),
                     true));
  /* export h(p: *i32, lo: usize, hi: usize): []i32
        { return p[lo:hi]; }——指针基：CHANNEL 缺省，原生指针算术。 */
  node_t *s3 = create_slice_node(a);
  slice_node_set_base(s3, make_ident(a, "p"));
  slice_node_set_lo(s3, make_ident(a, "lo"));
  slice_node_set_hi(s3, make_ident(a, "hi"));
  slice_node_set_type(s3, make_ident(a, "i32"));
  node_t *h_params = create_func_params_node(a);
  func_params_node_add_param(
      h_params,
      make_param_of_type(a, "p", make_unary(a, "*", make_ident(a, "i32"))));
  func_params_node_add_param(h_params, make_param(a, "lo", "usize"));
  func_params_node_add_param(h_params, make_param(a, "hi", "usize"));
  node_add_child(
      program_get_decls(program),
      make_stmt_func(a,
                     "h",
                     h_params,
                     make_binary(a, "[]", nullptr, make_ident(a, "i32")),
                     make_block(a, make_stmt_return(a, s3), nullptr),
                     true));
  cbe_result_t result;
  ASSERT_TRUE(cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_m2_slice_channel", a, &result));
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_slice_channel/src/main.c"),
            R"CBE(#include "src/main.h"
#include "runtime/cluxrt.h"
clux_slice_i32 m3f9a2c1d_f(cluxrt_env_t *clux_env, clux_slice_i32 v, size_t lo, size_t hi) {
  (void)clux_env;
  return (clux_slice_i32){ (v).ptr + lo, (size_t)(hi - lo) };
}

clux_slice_i32 m3f9a2c1d_g(cluxrt_env_t *clux_env, clux_arr_4_i32 d, size_t lo, size_t hi) {
  (void)clux_env;
  return (clux_slice_i32){ (d).data + lo, (size_t)(hi - lo) };
}

clux_slice_i32 m3f9a2c1d_h(cluxrt_env_t *clux_env, int32_t *p, size_t lo, size_t hi) {
  (void)clux_env;
  return (clux_slice_i32){ p + lo, (size_t)(hi - lo) };
}
)CBE");
  cbe_result_destroy(&result);
  delete_program(&program);
  delete_allocator(&a);
}

/* 切片 base 未知通道拒绝（printer 收口，英文文案）——CHANNEL 槽非
   $slice/$arr 的文本（真实管线 mount 不产出，防御通道回填态漂移）。 */
TEST(CbeEmitTest, SliceBaseUnknownChannelRejected) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");
  node_t *slice = create_slice_node(a);
  slice_node_set_base(slice, make_ident(a, "v"));
  slice_node_set_lo(slice, make_ident(a, "lo"));
  slice_node_set_hi(slice, make_ident(a, "hi"));
  slice_node_set_type(slice, make_ident(a, "i32"));
  slice_node_set_channel(slice, make_ident(a, "$stray"));
  node_t *params = create_func_params_node(a);
  func_params_node_add_param(
      params,
      make_param_of_type(
          a, "v", make_binary(a, "[]", nullptr, make_ident(a, "i32"))));
  func_params_node_add_param(params, make_param(a, "lo", "usize"));
  func_params_node_add_param(params, make_param(a, "hi", "usize"));
  node_add_child(
      program_get_decls(program),
      make_stmt_func(a,
                     "f",
                     params,
                     make_binary(a, "[]", nullptr, make_ident(a, "i32")),
                     make_block(a, make_stmt_return(a, slice), nullptr),
                     true));
  cbe_result_t result;
  EXPECT_FALSE(cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_m2_slice_bad_channel", a, &result));
  expect_single_unsupported_error(&result, "unknown slice base channel");
  delete_program(&program);
  delete_allocator(&a);
}

/* slice 元素白名单收口（printer 侧）：transform 放行后 mangle 通道
   显式报错——未消解的用户类型元素（已注册用户类型经消解表入名放行，
   []Point 此处未注册维持拒绝）。[]*i32 指针元素已放行（ptr_ 入名，
   见 SlicePointerElementEmitted）。 */
TEST(CbeEmitTest, SliceElementWhitelistRejected) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");
  node_t *params = create_func_params_node(a);
  func_params_node_add_param(
      params,
      make_param_of_type(
          a, "v", make_binary(a, "[]", nullptr, make_ident(a, "Point"))));
  node_add_child(
      program_get_decls(program),
      make_stmt_func(a, "take", params, nullptr, make_block(a, nullptr), true));
  cbe_result_t result;
  EXPECT_FALSE(cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_m1_errors", a, &result));
  expect_single_unsupported_error(&result,
                                  "slice element type of non-builtin scalar");
  delete_program(&program);
  delete_allocator(&a);
}

/* []*i32 指针元素 slice：M2-7b 批 15 起放行——pr_elem_mangle 前缀
   指针 ptr_ 入名（clux_slice_ptr_i32 typedef）。 */
TEST(CbeEmitTest, SlicePointerElementEmitted) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");
  node_t *params = create_func_params_node(a);
  func_params_node_add_param(
      params,
      make_param_of_type(
          a,
          "v",
          make_binary(
              a, "[]", nullptr, make_unary(a, "*", make_ident(a, "i32")))));
  node_add_child(
      program_get_decls(program),
      make_stmt_func(a, "take", params, nullptr, make_block(a, nullptr), true));
  cbe_result_t result;
  ASSERT_TRUE(cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_m2_slice_ptr", a, &result));
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_slice_ptr/src/main.c"),
            R"CBE(#include "src/main.h"
#include "runtime/cluxrt.h"
void m3f9a2c1d_take(cluxrt_env_t *clux_env, clux_slice_ptr_i32 v) {
  (void)clux_env;
  (void)v;
}
)CBE");
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_slice_ptr/src/main.h"),
            R"CBE(#ifndef _MAIN_H
#define _MAIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "runtime/cluxrt.h"

typedef struct clux_slice_ptr_i32 {
  int32_t **ptr;
  size_t len;
} clux_slice_ptr_i32;

void m3f9a2c1d_take(cluxrt_env_t *clux_env, clux_slice_ptr_i32 v);

#endif /* _MAIN_H */
)CBE");
  cbe_result_destroy(&result);
  delete_program(&program);
  delete_allocator(&a);
}

/* ---- M2-2：?T optional + 顶层类型定义（D4 双表示） ---- */

/* ?T 双表示黄金语料：非指针元素注册 clux_opt_<elem> 值 typedef
   （struct{val,has}），重复去重直出；指针表示零开销直出——?str→
   const char *（判别=指针 NULL）、?*i32→int32_t *（?T 包 *T 与
   ?str 均按元素 C 表示尾 '*' 静态选定，无 typedef）。 */
TEST(CbeEmitTest, OptionalTypedefGolden) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");
  /* export take(o: ?i32, c: str, d: *i32): ?i32——?i32 注册 opt
     typedef；局部 var 的 ?str/?*i32 零开销直出。 */
  node_t *take_params = create_func_params_node(a);
  func_params_node_add_param(
      take_params,
      make_param_of_type(
          a, "o", make_binary(a, "?", nullptr, make_ident(a, "i32"))));
  func_params_node_add_param(take_params, make_param(a, "c", "str"));
  func_params_node_add_param(
      take_params,
      make_param_of_type(a, "d", make_unary(a, "*", make_ident(a, "i32"))));
  node_t *take = make_stmt_func(
      a,
      "take",
      take_params,
      make_binary(a, "?", nullptr, make_ident(a, "i32")),
      make_block(
          a,
          make_stmt_var_of_type(
              a,
              "s",
              make_binary(a, "?", nullptr, make_ident(a, "str")),
              make_ident(a, "c")),
          make_stmt_var_of_type(
              a,
              "u",
              make_binary(
                  a, "?", nullptr, make_unary(a, "*", make_ident(a, "i32"))),
              make_ident(a, "d")),
          make_stmt_return(a, make_ident(a, "o")),
          nullptr),
      true);
  /* 非 export give(m: ?i32): ?i32——重复 ?i32 去重（直出，不再注册）。 */
  node_t *give_params = create_func_params_node(a);
  func_params_node_add_param(
      give_params,
      make_param_of_type(
          a, "m", make_binary(a, "?", nullptr, make_ident(a, "i32"))));
  node_t *give = make_stmt_func(
      a,
      "give",
      give_params,
      make_binary(a, "?", nullptr, make_ident(a, "i32")),
      make_block(a, make_stmt_return(a, make_ident(a, "m")), nullptr),
      false);
  node_add_child(program_get_decls(program), take);
  node_add_child(program_get_decls(program), give);

  cbe_result_t result;
  ASSERT_TRUE(
      cbe_emit_program(program, CLUX_TEST_TMP_DIR "/cbe_m2_opt", a, &result));
  ASSERT_NE(result.c_path, nullptr);
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_opt/src/main.c"),
            R"CBE(#include "src/main.h"
#include "runtime/cluxrt.h"

/* Forward declarations for non-export functions (synthesized on the output side, not fed back into the parser). */
static clux_opt_i32 m3f9a2c1d_give(cluxrt_env_t *clux_env, clux_opt_i32 m);
clux_opt_i32 m3f9a2c1d_take(cluxrt_env_t *clux_env, clux_opt_i32 o, const char *c, int32_t *d) {
  (void)clux_env;
  const char *s = c;
  int32_t *u = d;
  return o;
}

static clux_opt_i32 m3f9a2c1d_give(cluxrt_env_t *clux_env, clux_opt_i32 m) {
  (void)clux_env;
  return m;
}
)CBE");
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_opt/src/main.h"),
            R"CBE(#ifndef _MAIN_H
#define _MAIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "runtime/cluxrt.h"

typedef struct clux_opt_i32 {
  int32_t val;
  bool has;
} clux_opt_i32;

clux_opt_i32 m3f9a2c1d_take(cluxrt_env_t *clux_env, clux_opt_i32 o, const char *c, int32_t *d);

#endif /* _MAIN_H */
)CBE");
  cbe_result_destroy(&result);
  delete_program(&program);
  delete_allocator(&a);
}

/* ---- M2-7b 批 16：内建第一片 #is_none/#sizeof/#alignof ---- */

/* 内建节点：name 为去掉 '#' 的内建名；TYPE 槽（判别通道合成叶）与
   实参由调用方按需填（真实管线 mount 回填，手工 AST 模拟回填态）。 */
static node_t *make_builtin(allocator_t *a, const char *name) {
  node_t *node = create_builtin_node(a);
  builtin_node_set_name(node, make_ident(a, name));
  return node;
}

/* #is_none 双通道黄金语料：TYPE 槽 $ptr（指针尾星零开销表示）渲
   指针比 NULL；$opt 渲判 has 位（?!opt typedef 注册同 M2-2）；
   #sizeof/#alignof 实参是类型表达式走 pr_type（binary-as 右子
   同通道）。 */
TEST(CbeEmitTest, BuiltinIsNoneAndSizeofGolden) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");
  /* export ip(p: ?*i32): bool { return #is_none(p); }——$ptr 通道。 */
  node_t *ip_params = create_func_params_node(a);
  func_params_node_add_param(
      ip_params,
      make_param_of_type(
          a,
          "p",
          make_binary(
              a, "?", nullptr, make_unary(a, "*", make_ident(a, "i32")))));
  node_t *ip_builtin = make_builtin(a, "is_none");
  builtin_node_set_type(ip_builtin, make_ident(a, "$ptr"));
  builtin_node_add_arg(ip_builtin, make_ident(a, "p"));
  node_t *ip =
      make_stmt_func(a,
                     "ip",
                     ip_params,
                     make_ident(a, "bool"),
                     make_block(a, make_stmt_return(a, ip_builtin), nullptr),
                     true);
  /* export io(o: ?i32): bool { return #is_none(o); }——$opt 通道
     （clux_opt_i32 typedef 注册进 .h）。 */
  node_t *io_params = create_func_params_node(a);
  func_params_node_add_param(
      io_params,
      make_param_of_type(
          a, "o", make_binary(a, "?", nullptr, make_ident(a, "i32"))));
  node_t *io_builtin = make_builtin(a, "is_none");
  builtin_node_set_type(io_builtin, make_ident(a, "$opt"));
  builtin_node_add_arg(io_builtin, make_ident(a, "o"));
  node_t *io =
      make_stmt_func(a,
                     "io",
                     io_params,
                     make_ident(a, "bool"),
                     make_block(a, make_stmt_return(a, io_builtin), nullptr),
                     true);
  /* export sizes(): i32 { var n: i32 = #sizeof(i32); var m: i32 =
     #alignof(i32); return n + m; }。 */
  node_t *sz_builtin = make_builtin(a, "sizeof");
  builtin_node_add_arg(sz_builtin, make_ident(a, "i32"));
  node_t *al_builtin = make_builtin(a, "alignof");
  builtin_node_add_arg(al_builtin, make_ident(a, "i32"));
  node_t *sizes = make_stmt_func(
      a,
      "sizes",
      nullptr,
      make_ident(a, "i32"),
      make_block(
          a,
          make_stmt_var(a, "n", "i32", sz_builtin),
          make_stmt_var(a, "m", "i32", al_builtin),
          make_stmt_return(
              a, make_binary(a, "+", make_ident(a, "n"), make_ident(a, "m"))),
          nullptr),
      true);
  node_add_child(program_get_decls(program), ip);
  node_add_child(program_get_decls(program), io);
  node_add_child(program_get_decls(program), sizes);

  cbe_result_t result;
  ASSERT_TRUE(cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_m2_builtin", a, &result));
  ASSERT_NE(result.c_path, nullptr);
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_builtin/src/main.c"),
            R"CBE(#include "src/main.h"
#include "runtime/cluxrt.h"
bool m3f9a2c1d_ip(cluxrt_env_t *clux_env, int32_t *p) {
  (void)clux_env;
  return (p) == NULL;
}

bool m3f9a2c1d_io(cluxrt_env_t *clux_env, clux_opt_i32 o) {
  (void)clux_env;
  return (!(o).has);
}

int32_t m3f9a2c1d_sizes(cluxrt_env_t *clux_env) {
  (void)clux_env;
  int32_t n = sizeof(int32_t);
  int32_t m = _Alignof(int32_t);
  return n + m;
}
)CBE");
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_builtin/src/main.h"),
            R"CBE(#ifndef _MAIN_H
#define _MAIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "runtime/cluxrt.h"

typedef struct clux_opt_i32 {
  int32_t val;
  bool has;
} clux_opt_i32;

bool m3f9a2c1d_ip(cluxrt_env_t *clux_env, int32_t *p);
bool m3f9a2c1d_io(cluxrt_env_t *clux_env, clux_opt_i32 o);
int32_t m3f9a2c1d_sizes(cluxrt_env_t *clux_env);

#endif /* _MAIN_H */
)CBE");
  cbe_result_destroy(&result);
  delete_program(&program);
  delete_allocator(&a);
}

/* 内建拒绝面（双层跳过原则）：is_none 缺 TYPE 槽（非 optional 实参
   /未回填不进 C 通道）、is_none 实参数≠1（printer 收口）、#sizeof
   实参数≠1、其余内建名（#take 归后续批次）统一走构造名报错。 */
TEST(CbeEmitTest, BuiltinRejectedForms) {
  allocator_t *a = create_allocator(malloc, free);
  const char *dir = CLUX_TEST_TMP_DIR "/cbe_m1_errors";
  /* 形态一：is_none 缺 TYPE 槽。 */
  {
    program_t *program = make_program(a, "m3f9a2c1d");
    node_t *builtin = make_builtin(a, "is_none");
    builtin_node_add_arg(builtin, make_ident(a, "p"));
    node_add_child(
        program_get_decls(program),
        make_stmt_func(a,
                       "f",
                       nullptr,
                       make_ident(a, "bool"),
                       make_block(a, make_stmt_return(a, builtin), nullptr),
                       true));
    cbe_result_t result;
    EXPECT_FALSE(cbe_emit_program(program, dir, a, &result));
    expect_single_unsupported_error(&result,
                                    "is_none without a discriminator channel");
    delete_program(&program);
  }
  /* 形态二：is_none 实参数≠1（TYPE 槽在，printer 收口）。 */
  {
    program_t *program = make_program(a, "m3f9a2c1d");
    node_t *builtin = make_builtin(a, "is_none");
    builtin_node_set_type(builtin, make_ident(a, "$opt"));
    builtin_node_add_arg(builtin, make_ident(a, "o"));
    builtin_node_add_arg(builtin, make_ident(a, "o"));
    node_add_child(
        program_get_decls(program),
        make_stmt_func(a,
                       "f",
                       nullptr,
                       make_ident(a, "bool"),
                       make_block(a, make_stmt_return(a, builtin), nullptr),
                       true));
    cbe_result_t result;
    EXPECT_FALSE(cbe_emit_program(program, dir, a, &result));
    expect_single_unsupported_error(&result, "is_none expects one argument");
    delete_program(&program);
  }
  /* 形态三：#sizeof 实参数≠1。 */
  {
    program_t *program = make_program(a, "m3f9a2c1d");
    node_t *builtin = make_builtin(a, "sizeof");
    builtin_node_add_arg(builtin, make_ident(a, "i32"));
    builtin_node_add_arg(builtin, make_ident(a, "i64"));
    node_add_child(
        program_get_decls(program),
        make_stmt_func(a,
                       "f",
                       nullptr,
                       make_ident(a, "i32"),
                       make_block(a, make_stmt_return(a, builtin), nullptr),
                       true));
    cbe_result_t result;
    EXPECT_FALSE(cbe_emit_program(program, dir, a, &result));
    expect_single_unsupported_error(&result, "sizeof/alignof expects one type");
    delete_program(&program);
  }
  /* 形态四（批 20 改写）：#take 缺 TYPE 槽（mount 对非 optional 操作数
     /无类型不回填）——transform 收口英文文案。 */
  {
    program_t *program = make_program(a, "m3f9a2c1d");
    node_t *builtin = make_builtin(a, "take");
    builtin_node_add_arg(builtin, make_ident(a, "p"));
    node_add_child(
        program_get_decls(program),
        make_stmt_func(a,
                       "f",
                       nullptr,
                       make_ident(a, "bool"),
                       make_block(a, make_stmt_return(a, builtin), nullptr),
                       true));
    cbe_result_t result;
    EXPECT_FALSE(cbe_emit_program(program, dir, a, &result));
    expect_single_unsupported_error(&result,
                                    "take without a discriminator channel");
    delete_program(&program);
  }
  /* 形态五：#some 实参数≠2（transform 收口，英文文案）。 */
  {
    program_t *program = make_program(a, "m3f9a2c1d");
    node_t *builtin = make_builtin(a, "some");
    builtin_node_add_arg(builtin, make_ident(a, "i32"));
    node_add_child(
        program_get_decls(program),
        make_stmt_func(a,
                       "f",
                       nullptr,
                       make_ident(a, "bool"),
                       make_block(a, make_stmt_return(a, builtin), nullptr),
                       true));
    cbe_result_t result;
    EXPECT_FALSE(cbe_emit_program(program, dir, a, &result));
    expect_single_unsupported_error(&result, "some expects a type and a value");
    delete_program(&program);
  }
  /* 形态六：#none 实参数≠1。 */
  {
    program_t *program = make_program(a, "m3f9a2c1d");
    node_t *builtin = make_builtin(a, "none");
    node_add_child(
        program_get_decls(program),
        make_stmt_func(a,
                       "f",
                       nullptr,
                       make_ident(a, "bool"),
                       make_block(a, make_stmt_return(a, builtin), nullptr),
                       true));
    cbe_result_t result;
    EXPECT_FALSE(cbe_emit_program(program, dir, a, &result));
    expect_single_unsupported_error(&result, "none expects one type");
    delete_program(&program);
  }
  /* 形态七：#len 缺 TYPE 槽（array 实参/无钩子/未回填不进 C 通道）。 */
  {
    program_t *program = make_program(a, "m3f9a2c1d");
    node_t *builtin = make_builtin(a, "len");
    builtin_node_add_arg(builtin, make_ident(a, "v"));
    node_add_child(
        program_get_decls(program),
        make_stmt_func(a,
                       "f",
                       nullptr,
                       make_ident(a, "usize"),
                       make_block(a, make_stmt_return(a, builtin), nullptr),
                       true));
    cbe_result_t result;
    EXPECT_FALSE(cbe_emit_program(program, dir, a, &result));
    expect_single_unsupported_error(&result,
                                    "len without a discriminator channel");
    delete_program(&program);
  }
  /* 形态八：#len 实参数≠1（TYPE 槽在，transform 收口）。 */
  {
    program_t *program = make_program(a, "m3f9a2c1d");
    node_t *builtin = make_builtin(a, "len");
    builtin_node_set_type(builtin, make_ident(a, "$slice"));
    builtin_node_add_arg(builtin, make_ident(a, "v"));
    builtin_node_add_arg(builtin, make_ident(a, "v"));
    node_add_child(
        program_get_decls(program),
        make_stmt_func(a,
                       "f",
                       nullptr,
                       make_ident(a, "usize"),
                       make_block(a, make_stmt_return(a, builtin), nullptr),
                       true));
    cbe_result_t result;
    EXPECT_FALSE(cbe_emit_program(program, dir, a, &result));
    expect_single_unsupported_error(&result, "len expects one argument");
    delete_program(&program);
  }
  delete_allocator(&a);
}

/* ---- M2-7b 批 18：#some/#none optional 构造对 ---- */

/* #some/#none 双通道黄金语料：零开销（arg0 元素 C 表示尾 '*'——?*i32）
   some 直渲值表达式/none 渲 NULL；非零开销（?i32）经 pr_opt_register
   注册 clux_opt_i32 typedef（与 ?T 类型通道同一注册去重），渲 C11
   复合字面量 (clux_opt_i32){ v, true } / {0}。arg0 天生类型表达式
   节点（无需 mount 回填）。 */
TEST(CbeEmitTest, BuiltinSomeNoneGolden) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");
  /* export sp(p: *i32): ?*i32 { return #some(*i32, p); }——零开销
     some 直渲值。 */
  node_t *sp_params = create_func_params_node(a);
  func_params_node_add_param(
      sp_params,
      make_param_of_type(a, "p", make_unary(a, "*", make_ident(a, "i32"))));
  node_t *sp_builtin = make_builtin(a, "some");
  builtin_node_add_arg(sp_builtin, make_unary(a, "*", make_ident(a, "i32")));
  builtin_node_add_arg(sp_builtin, make_ident(a, "p"));
  node_t *sp = make_stmt_func(
      a,
      "sp",
      sp_params,
      make_binary(a, "?", nullptr, make_unary(a, "*", make_ident(a, "i32"))),
      make_block(a, make_stmt_return(a, sp_builtin), nullptr),
      true);
  /* export np(): ?*i32 { return #none(*i32); }——零开销 none 渲 NULL。 */
  node_t *np_builtin = make_builtin(a, "none");
  builtin_node_add_arg(np_builtin, make_unary(a, "*", make_ident(a, "i32")));
  node_t *np = make_stmt_func(
      a,
      "np",
      nullptr,
      make_binary(a, "?", nullptr, make_unary(a, "*", make_ident(a, "i32"))),
      make_block(a, make_stmt_return(a, np_builtin), nullptr),
      true);
  /* export oi(v: i32): ?i32 { return #some(i32, v); }——非零开销
     复合字面量（clux_opt_i32 typedef 注册进 .h）。 */
  node_t *oi_params = create_func_params_node(a);
  func_params_node_add_param(oi_params,
                             make_param_of_type(a, "v", make_ident(a, "i32")));
  node_t *oi_builtin = make_builtin(a, "some");
  builtin_node_add_arg(oi_builtin, make_ident(a, "i32"));
  builtin_node_add_arg(oi_builtin, make_ident(a, "v"));
  node_t *oi =
      make_stmt_func(a,
                     "oi",
                     oi_params,
                     make_binary(a, "?", nullptr, make_ident(a, "i32")),
                     make_block(a, make_stmt_return(a, oi_builtin), nullptr),
                     true);
  /* export on(): ?i32 { return #none(i32); }——非零开销 {0}（首成员
     零初始化=has false，与已注册 typedef 去重直出）。 */
  node_t *on_builtin = make_builtin(a, "none");
  builtin_node_add_arg(on_builtin, make_ident(a, "i32"));
  node_t *on =
      make_stmt_func(a,
                     "on",
                     nullptr,
                     make_binary(a, "?", nullptr, make_ident(a, "i32")),
                     make_block(a, make_stmt_return(a, on_builtin), nullptr),
                     true);
  node_add_child(program_get_decls(program), sp);
  node_add_child(program_get_decls(program), np);
  node_add_child(program_get_decls(program), oi);
  node_add_child(program_get_decls(program), on);

  cbe_result_t result;
  ASSERT_TRUE(cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_m2_some_none", a, &result));
  ASSERT_NE(result.c_path, nullptr);
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_some_none/src/main.c"),
            R"CBE(#include "src/main.h"
#include "runtime/cluxrt.h"
int32_t *m3f9a2c1d_sp(cluxrt_env_t *clux_env, int32_t *p) {
  (void)clux_env;
  return p;
}

int32_t *m3f9a2c1d_np(cluxrt_env_t *clux_env) {
  (void)clux_env;
  return NULL;
}

clux_opt_i32 m3f9a2c1d_oi(cluxrt_env_t *clux_env, int32_t v) {
  (void)clux_env;
  return (clux_opt_i32){ v, true };
}

clux_opt_i32 m3f9a2c1d_on(cluxrt_env_t *clux_env) {
  (void)clux_env;
  return (clux_opt_i32){0};
}
)CBE");
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_some_none/src/main.h"),
            R"CBE(#ifndef _MAIN_H
#define _MAIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "runtime/cluxrt.h"

typedef struct clux_opt_i32 {
  int32_t val;
  bool has;
} clux_opt_i32;

int32_t *m3f9a2c1d_sp(cluxrt_env_t *clux_env, int32_t *p);
int32_t *m3f9a2c1d_np(cluxrt_env_t *clux_env);
clux_opt_i32 m3f9a2c1d_oi(cluxrt_env_t *clux_env, int32_t v);
clux_opt_i32 m3f9a2c1d_on(cluxrt_env_t *clux_env);

#endif /* _MAIN_H */
)CBE");
  cbe_result_destroy(&result);
  delete_program(&program);
  delete_allocator(&a);
}

/* ---- M2-7b 批 19：#len 内建三判别通道 ---- */

/* #len 黄金语料：TYPE 槽判别通道（真实管线 mount 回填，手工 AST 模拟
   回填态）——$slice 渲 (v).len（恒括号，与 slice 胖指针 typedef 字段
   名对齐）；$str 渲 cluxrt_str_len(s)（cluxrt 通道，不改产物 include
   面）；其余文本=class __len__ 方法全局 id，经消解表换模块前缀名渲
   id(b)（实参 min=ASSIGN+1 与 call 同款）。 */
TEST(CbeEmitTest, BuiltinLenGolden) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");
  /* export sl(v: []i32): usize { return #len(v); }——$slice 通道。 */
  node_t *sl_builtin = make_builtin(a, "len");
  builtin_node_set_type(sl_builtin, make_ident(a, "$slice"));
  builtin_node_add_arg(sl_builtin, make_ident(a, "v"));
  node_t *sl_params = create_func_params_node(a);
  func_params_node_add_param(
      sl_params,
      make_param_of_type(
          a, "v", make_binary(a, "[]", nullptr, make_ident(a, "i32"))));
  node_t *sl =
      make_stmt_func(a,
                     "sl",
                     sl_params,
                     make_ident(a, "usize"),
                     make_block(a, make_stmt_return(a, sl_builtin), nullptr),
                     true);
  /* export ls(s: str): usize { return #len(s); }——$str 通道。 */
  node_t *ls_builtin = make_builtin(a, "len");
  builtin_node_set_type(ls_builtin, make_ident(a, "$str"));
  builtin_node_add_arg(ls_builtin, make_ident(a, "s"));
  node_t *ls_params = create_func_params_node(a);
  func_params_node_add_param(ls_params, make_param(a, "s", "str"));
  node_t *ls =
      make_stmt_func(a,
                     "ls",
                     ls_params,
                     make_ident(a, "usize"),
                     make_block(a, make_stmt_return(a, ls_builtin), nullptr),
                     true);
  /* export len_of(p: *i32): usize { return 0; }——被引用的 __len__
     方法体（真实管线 TYPE 槽为 mount 回填的全局 fixpoint id，手工
     AST 用同名函数模拟消解表命中）。 */
  node_t *len_of_params = create_func_params_node(a);
  func_params_node_add_param(
      len_of_params,
      make_param_of_type(a, "p", make_unary(a, "*", make_ident(a, "i32"))));
  node_t *len_of = make_stmt_func(
      a,
      "len_of",
      len_of_params,
      make_ident(a, "usize"),
      make_block(a, make_stmt_return(a, make_num(a, "0")), nullptr),
      true);
  /* export bl(b: *i32): usize { return #len(b); }——class __len__
     通道（值接收者真实管线由 mount 包 .& 取址成指针实参，此处直接
     给指针形参形态）。 */
  node_t *bl_builtin = make_builtin(a, "len");
  builtin_node_set_type(bl_builtin, make_ident(a, "len_of"));
  builtin_node_add_arg(bl_builtin, make_ident(a, "b"));
  node_t *bl_params = create_func_params_node(a);
  func_params_node_add_param(
      bl_params,
      make_param_of_type(a, "b", make_unary(a, "*", make_ident(a, "i32"))));
  node_t *bl =
      make_stmt_func(a,
                     "bl",
                     bl_params,
                     make_ident(a, "usize"),
                     make_block(a, make_stmt_return(a, bl_builtin), nullptr),
                     true);
  node_add_child(program_get_decls(program), sl);
  node_add_child(program_get_decls(program), ls);
  node_add_child(program_get_decls(program), len_of);
  node_add_child(program_get_decls(program), bl);

  cbe_result_t result;
  ASSERT_TRUE(
      cbe_emit_program(program, CLUX_TEST_TMP_DIR "/cbe_m2_len", a, &result));
  ASSERT_NE(result.c_path, nullptr);
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_len/src/main.c"),
            R"CBE(#include "src/main.h"
#include "runtime/cluxrt.h"
size_t m3f9a2c1d_sl(cluxrt_env_t *clux_env, clux_slice_i32 v) {
  (void)clux_env;
  return (v).len;
}

size_t m3f9a2c1d_ls(cluxrt_env_t *clux_env, const char *s) {
  (void)clux_env;
  return cluxrt_str_len(s);
}

size_t m3f9a2c1d_len_of(cluxrt_env_t *clux_env, int32_t *p) {
  (void)clux_env;
  (void)p;
  return 0;
}

size_t m3f9a2c1d_bl(cluxrt_env_t *clux_env, int32_t *b) {
  return m3f9a2c1d_len_of(clux_env, b);
}
)CBE");
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_len/src/main.h"),
            R"CBE(#ifndef _MAIN_H
#define _MAIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "runtime/cluxrt.h"

typedef struct clux_slice_i32 {
  int32_t *ptr;
  size_t len;
} clux_slice_i32;

size_t m3f9a2c1d_sl(cluxrt_env_t *clux_env, clux_slice_i32 v);
size_t m3f9a2c1d_ls(cluxrt_env_t *clux_env, const char *s);
size_t m3f9a2c1d_len_of(cluxrt_env_t *clux_env, int32_t *p);
size_t m3f9a2c1d_bl(cluxrt_env_t *clux_env, int32_t *b);

#endif /* _MAIN_H */
)CBE");
  cbe_result_destroy(&result);
  delete_program(&program);
  delete_allocator(&a);
}

/* const/volatile 修饰前缀黄金语料（M2-7b 批 17）：read_qualifier 一元
   前缀形态（*(const Num)）渲 const <前缀名> *（pr_pointer_type 内层
   尾非星自动补 " *"）；*volatile i32 同理；[]const u8 切片元素
   mangle 加 const_ 段、typedef ptr 元素 const 前缀不重复叠加。 */
TEST(CbeEmitTest, QualifiedPointerTypeGolden) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");
  /* export struct Num { v: i32; }——导出保证 .h 原型可见性门禁。 */
  node_t *num = make_stmt_struct(
      a,
      "Num",
      make_fields(a, make_field(a, "v", make_ident(a, "i32")), nullptr),
      true);
  /* export get(self: *const Num): i32 { return 0; } */
  node_t *get_params = create_func_params_node(a);
  func_params_node_add_param(
      get_params,
      make_param_of_type(
          a,
          "self",
          make_unary(a, "*", make_unary(a, "const", make_ident(a, "Num")))));
  node_t *get_fn = make_stmt_func(
      a,
      "get",
      get_params,
      make_ident(a, "i32"),
      make_block(a, make_stmt_return(a, make_num(a, "0")), nullptr),
      true);
  /* export probe(p: *volatile i32): i32 { return 0; } */
  node_t *probe_params = create_func_params_node(a);
  func_params_node_add_param(
      probe_params,
      make_param_of_type(
          a,
          "p",
          make_unary(a, "*", make_unary(a, "volatile", make_ident(a, "i32")))));
  node_t *probe_fn = make_stmt_func(
      a,
      "probe",
      probe_params,
      make_ident(a, "i32"),
      make_block(a, make_stmt_return(a, make_num(a, "0")), nullptr),
      true);
  /* export count(s: []const u8): i32 { return 0; }——切片元素限定词
     入名 clux_slice_const_u8。 */
  node_t *count_params = create_func_params_node(a);
  func_params_node_add_param(
      count_params,
      make_param_of_type(
          a,
          "s",
          make_binary(
              a, "[]", nullptr, make_unary(a, "const", make_ident(a, "u8")))));
  node_t *count_fn = make_stmt_func(
      a,
      "count",
      count_params,
      make_ident(a, "i32"),
      make_block(a, make_stmt_return(a, make_num(a, "0")), nullptr),
      true);
  node_add_child(program_get_decls(program), num);
  node_add_child(program_get_decls(program), get_fn);
  node_add_child(program_get_decls(program), probe_fn);
  node_add_child(program_get_decls(program), count_fn);

  cbe_result_t result;
  ASSERT_TRUE(cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_m2_qualifier", a, &result));
  ASSERT_NE(result.c_path, nullptr);
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_qualifier/src/main.c"),
            R"CBE(#include "src/main.h"
#include "runtime/cluxrt.h"
int32_t m3f9a2c1d_get(cluxrt_env_t *clux_env, const m3f9a2c1d_Num *self) {
  (void)clux_env;
  (void)self;
  return 0;
}

int32_t m3f9a2c1d_probe(cluxrt_env_t *clux_env, volatile int32_t *p) {
  (void)clux_env;
  (void)p;
  return 0;
}

int32_t m3f9a2c1d_count(cluxrt_env_t *clux_env, clux_slice_const_u8 s) {
  (void)clux_env;
  (void)s;
  return 0;
}
)CBE");
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_qualifier/src/main.h"),
            R"CBE(#ifndef _MAIN_H
#define _MAIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "runtime/cluxrt.h"

typedef struct m3f9a2c1d_Num m3f9a2c1d_Num;

typedef struct clux_slice_const_u8 {
  const uint8_t *ptr;
  size_t len;
} clux_slice_const_u8;

struct m3f9a2c1d_Num {
  int32_t v;
};

int32_t m3f9a2c1d_get(cluxrt_env_t *clux_env, const m3f9a2c1d_Num *self);
int32_t m3f9a2c1d_probe(cluxrt_env_t *clux_env, volatile int32_t *p);
int32_t m3f9a2c1d_count(cluxrt_env_t *clux_env, clux_slice_const_u8 s);

#endif /* _MAIN_H */
)CBE");
  cbe_result_destroy(&result);
  delete_program(&program);
  delete_allocator(&a);
}

/* const 修饰指针本身（const *T——C 须 T *const 尾置限定）无前缀直译
   形态：transform/printer 双层同判据显式拒绝。 */
TEST(CbeEmitTest, QualifierOnPointerRejected) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");
  node_t *params = create_func_params_node(a);
  func_params_node_add_param(
      params,
      make_param_of_type(
          a,
          "p",
          make_unary(a, "const", make_unary(a, "*", make_ident(a, "i32")))));
  node_add_child(
      program_get_decls(program),
      make_stmt_func(
          a,
          "f",
          params,
          make_ident(a, "i32"),
          make_block(a, make_stmt_return(a, make_num(a, "0")), nullptr),
          true));
  cbe_result_t result;
  EXPECT_FALSE(cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_m1_errors", a, &result));
  expect_single_unsupported_error(&result, "qualifier applied to pointer type");
  delete_program(&program);
  delete_allocator(&a);
}

/* struct 定义黄金语料：字段平铺 + 消解表前缀名；export→.h
   类型定义、非 export struct→.c 头部（include 后）；零字段 struct
   占位渲染（C 空结构体非法）；字段嵌套 []i32 注册值 typedef
   （批 25 分流：渲染段 in_header 决定落 .h/.c——非 export 类型
   定义场景归 .c）。class 形态已删（#547 classdown 后 cbe 零
   class 可见，STMT_CLASS 由入口白名单趟拒绝）。 */
TEST(CbeEmitTest, StructDefGolden) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");
  /* export struct Point { x: i32; y: *Point; }——自引用指针经消解表
     换前缀名。 */
  node_t *point_body = make_fields(
      a,
      make_field(a, "x", make_ident(a, "i32")),
      make_field(a, "y", make_unary(a, "*", make_ident(a, "Point"))),
      nullptr);
  node_t *point = make_stmt_struct(a, "Point", point_body, true);
  /* export struct Unit {}——零字段占位。 */
  node_t *unit = make_stmt_struct(a, "Unit", nullptr, true);
  /* 非 export struct Inner { n: i64; c: []i32; }——[]i32 字段注册值
     typedef。 */
  node_t *inner_body = make_fields(
      a,
      make_field(a, "n", make_ident(a, "i64")),
      make_field(a, "c", make_binary(a, "[]", nullptr, make_ident(a, "i32"))),
      nullptr);
  node_t *inner = make_stmt_struct(a, "Inner", inner_body, false);
  /* export func make(x: i32): i32 { var v: i32 = 1; return v; }——函数
     段照常渲（类型定义与函数段共存组装）。 */
  node_t *make_fn =
      make_stmt_func(a,
                     "make",
                     nullptr,
                     make_ident(a, "i32"),
                     make_block(a,
                                make_stmt_var(a, "v", "i32", make_num(a, "1")),
                                make_stmt_return(a, make_ident(a, "v")),
                                nullptr),
                     true);
  node_add_child(program_get_decls(program), point);
  node_add_child(program_get_decls(program), unit);
  node_add_child(program_get_decls(program), inner);
  node_add_child(program_get_decls(program), make_fn);

  cbe_result_t result;
  ASSERT_TRUE(cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_m2_struct", a, &result));
  ASSERT_NE(result.c_path, nullptr);
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_struct/src/main.c"),
            R"CBE(#include "src/main.h"
#include "runtime/cluxrt.h"
typedef struct m3f9a2c1d_Inner m3f9a2c1d_Inner;
typedef struct clux_slice_i32 {
  int32_t *ptr;
  size_t len;
} clux_slice_i32;

struct m3f9a2c1d_Inner {
  int64_t n;
  clux_slice_i32 c;
};

int32_t m3f9a2c1d_make(cluxrt_env_t *clux_env) {
  (void)clux_env;
  int32_t v = 1;
  return v;
}
)CBE");
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_struct/src/main.h"),
            R"CBE(#ifndef _MAIN_H
#define _MAIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "runtime/cluxrt.h"

typedef struct m3f9a2c1d_Point m3f9a2c1d_Point;
typedef struct m3f9a2c1d_Unit m3f9a2c1d_Unit;

struct m3f9a2c1d_Point {
  int32_t x;
  m3f9a2c1d_Point *y;
};

struct m3f9a2c1d_Unit {
  char _clux_placeholder;
};

int32_t m3f9a2c1d_make(cluxrt_env_t *clux_env);

#endif /* _MAIN_H */
)CBE");
  cbe_result_destroy(&result);
  delete_program(&program);
  delete_allocator(&a);
}

/* tag union 定义黄金语料：struct{tag, union{...} as}，变体按 tag
   命名平铺；函数签名用户类型经消解表换前缀名。 */
TEST(CbeEmitTest, TagUnionDefGolden) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");
  /* export union Shape { circle: i32; label: str; wide: []u8; }——str
     变体尾星贴名，[]u8 变体注册值 typedef。 */
  node_t *shape_body = make_fields(
      a,
      make_field(a, "circle", make_ident(a, "i32")),
      make_field(a, "label", make_ident(a, "str")),
      make_field(a, "wide", make_binary(a, "[]", nullptr, make_ident(a, "u8"))),
      nullptr);
  node_t *shape = make_stmt_union(a, "union", "Shape", shape_body, true);
  /* export func use(s: Shape): Shape { return s; } */
  node_t *use_params = create_func_params_node(a);
  func_params_node_add_param(use_params, make_param(a, "s", "Shape"));
  node_t *use_fn = make_stmt_func(
      a,
      "use",
      use_params,
      make_ident(a, "Shape"),
      make_block(a, make_stmt_return(a, make_ident(a, "s")), nullptr),
      true);
  node_add_child(program_get_decls(program), shape);
  node_add_child(program_get_decls(program), use_fn);

  cbe_result_t result;
  ASSERT_TRUE(
      cbe_emit_program(program, CLUX_TEST_TMP_DIR "/cbe_m2_union", a, &result));
  ASSERT_NE(result.c_path, nullptr);
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_union/src/main.c"),
            R"CBE(#include "src/main.h"
#include "runtime/cluxrt.h"
m3f9a2c1d_Shape m3f9a2c1d_use(cluxrt_env_t *clux_env, m3f9a2c1d_Shape s) {
  (void)clux_env;
  return s;
}
)CBE");
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_union/src/main.h"),
            R"CBE(#ifndef _MAIN_H
#define _MAIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "runtime/cluxrt.h"

typedef struct m3f9a2c1d_Shape m3f9a2c1d_Shape;

typedef struct clux_slice_u8 {
  uint8_t *ptr;
  size_t len;
} clux_slice_u8;

struct m3f9a2c1d_Shape {
  uint32_t tag;
  union {
    int32_t circle;
    const char *label;
    clux_slice_u8 wide;
  } as;
};

m3f9a2c1d_Shape m3f9a2c1d_use(cluxrt_env_t *clux_env, m3f9a2c1d_Shape s);

#endif /* _MAIN_H */
)CBE");
  cbe_result_destroy(&result);
  delete_program(&program);
  delete_allocator(&a);
}

/* 类型声明四类拒绝面（transform 统一错误通道）：cunion（D4 表无
   C 表示行）、class extends（无继承布局）、泛型声明、装饰器类型
   声明。 */
/* ---- M2-3：可见性映射 + 导出传递性（D5） ---- */

/* export 类型进 .h、非 export 函数 static 仅存 .c、export 函数签名引用
   export 类型走门禁放行——.h/.c 分流黄金语料。 */
TEST(CbeEmitTest, ExportVisibilityGolden) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");
  /* export struct Pair { a: i32; }——导出类型登记，.h 渲染。 */
  node_t *pair = make_stmt_struct(
      a,
      "Pair",
      make_fields(a, make_field(a, "a", make_ident(a, "i32")), nullptr),
      true);
  /* 非 export func helper(x: i32): i32 { return x; }——static 仅存 .c。 */
  node_t *helper_params = create_func_params_node(a);
  func_params_node_add_param(helper_params, make_param(a, "x", "i32"));
  node_t *helper = make_stmt_func(
      a,
      "helper",
      helper_params,
      make_ident(a, "i32"),
      make_block(a, make_stmt_return(a, make_ident(a, "x")), nullptr),
      false);
  /* export func get(p: Pair): i32 { var v: i32 = 1; return v; }——签名引用
     export 类型，门禁放行。 */
  node_t *get_params = create_func_params_node(a);
  func_params_node_add_param(get_params, make_param(a, "p", "Pair"));
  node_t *get_fn =
      make_stmt_func(a,
                     "get",
                     get_params,
                     make_ident(a, "i32"),
                     make_block(a,
                                make_stmt_var(a, "v", "i32", make_num(a, "1")),
                                make_stmt_return(a, make_ident(a, "v")),
                                nullptr),
                     true);
  node_add_child(program_get_decls(program), pair);
  node_add_child(program_get_decls(program), helper);
  node_add_child(program_get_decls(program), get_fn);

  cbe_result_t result;
  ASSERT_TRUE(
      cbe_emit_program(program, CLUX_TEST_TMP_DIR "/cbe_m2_visib", a, &result));
  ASSERT_NE(result.c_path, nullptr);
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_visib/src/main.c"),
            R"CBE(#include "src/main.h"
#include "runtime/cluxrt.h"

/* Forward declarations for non-export functions (synthesized on the output side, not fed back into the parser). */
static int32_t m3f9a2c1d_helper(cluxrt_env_t *clux_env, int32_t x);
static int32_t m3f9a2c1d_helper(cluxrt_env_t *clux_env, int32_t x) {
  (void)clux_env;
  return x;
}

int32_t m3f9a2c1d_get(cluxrt_env_t *clux_env, m3f9a2c1d_Pair p) {
  (void)clux_env;
  (void)p;
  int32_t v = 1;
  return v;
}
)CBE");
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_visib/src/main.h"),
            R"CBE(#ifndef _MAIN_H
#define _MAIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "runtime/cluxrt.h"

typedef struct m3f9a2c1d_Pair m3f9a2c1d_Pair;

struct m3f9a2c1d_Pair {
  int32_t a;
};

int32_t m3f9a2c1d_get(cluxrt_env_t *clux_env, m3f9a2c1d_Pair p);

#endif /* _MAIN_H */
)CBE");
  cbe_result_destroy(&result);
  delete_program(&program);
  delete_allocator(&a);
}

/* .h 段引用非导出类型显式拒绝：export 函数签名 / export struct 字段 /
 * export 函数 []T 参数三种形态均报 "references non-exported type"，
 * 防生成引用 .c 内部符号的不可编译头文件。 */
TEST(CbeEmitTest, ExportReferencesHiddenTypeRejected) {
  allocator_t *a = create_allocator(malloc, free);
  const char *dir = CLUX_TEST_TMP_DIR "/cbe_m2_visib_err";
  /* 形态一：export func 参数引用非 export struct。 */
  {
    program_t *program = make_program(a, "m3f9a2c1d");
    node_add_child(
        program_get_decls(program),
        make_stmt_struct(
            a,
            "Secret",
            make_fields(a, make_field(a, "v", make_ident(a, "i32")), nullptr),
            false));
    node_t *params = create_func_params_node(a);
    func_params_node_add_param(params, make_param(a, "s", "Secret"));
    node_add_child(
        program_get_decls(program),
        make_stmt_func(
            a,
            "peek",
            params,
            make_ident(a, "i32"),
            make_block(a, make_stmt_return(a, make_num(a, "0")), nullptr),
            true));
    cbe_result_t result;
    EXPECT_FALSE(cbe_emit_program(program, dir, a, &result));
    expect_single_unsupported_error(
        &result, "exported declaration references non-exported type");
    delete_program(&program);
  }
  /* 形态二：export struct 字段引用非 export struct。 */
  {
    program_t *program = make_program(a, "m3f9a2c1d");
    node_add_child(
        program_get_decls(program),
        make_stmt_struct(
            a,
            "Secret",
            make_fields(a, make_field(a, "v", make_ident(a, "i32")), nullptr),
            false));
    node_add_child(program_get_decls(program),
                   make_stmt_struct(
                       a,
                       "Leaks",
                       make_fields(a,
                                   make_field(a, "s", make_ident(a, "Secret")),
                                   nullptr),
                       true));
    cbe_result_t result;
    EXPECT_FALSE(cbe_emit_program(program, dir, a, &result));
    expect_single_unsupported_error(
        &result, "exported declaration references non-exported type");
    delete_program(&program);
  }
  /* 形态三：export func []T 参数，T 非 export——slice 元素经 sub 渲染
     递归门禁同报。 */
  {
    program_t *program = make_program(a, "m3f9a2c1d");
    node_add_child(
        program_get_decls(program),
        make_stmt_struct(
            a,
            "Secret",
            make_fields(a, make_field(a, "v", make_ident(a, "i32")), nullptr),
            false));
    node_t *params = create_func_params_node(a);
    func_params_node_add_param(
        params,
        make_param_of_type(
            a,
            "secrets",
            make_binary(a, "[]", nullptr, make_ident(a, "Secret"))));
    node_add_child(
        program_get_decls(program),
        make_stmt_func(
            a,
            "sweep",
            params,
            make_ident(a, "i32"),
            make_block(a, make_stmt_return(a, make_num(a, "0")), nullptr),
            true));
    cbe_result_t result;
    EXPECT_FALSE(cbe_emit_program(program, dir, a, &result));
    expect_single_unsupported_error(
        &result, "exported declaration references non-exported type");
    delete_program(&program);
  }
  delete_allocator(&a);
}

/* ---- M2-3：导出表（D5 可见性/导出传递性） ---- */

/* 前置声明：定义在 naming.c 白盒段（M1-5）。 */
static cbe_ctx_t
make_naming_ctx(allocator_t *a, vec_t *errors, const char *hash);

/* 导出名登记/查询/销毁白盒：mark 登记后 is 命中；重复 mark 幂等（表
   不重复登记）；未登记名 is 返 false；destroy 后表清零。 */
TEST(CbeEmitTest, ExportRegistrationIdempotent) {
  allocator_t *a = create_allocator(malloc, free);
  vec_t *errors = create_vec(a);
  cbe_ctx_t ctx = make_naming_ctx(a, errors, "3f9a2c1d");
  EXPECT_FALSE(cbe_naming_is_exported(&ctx, "f"));
  ASSERT_TRUE(cbe_naming_mark_exported(&ctx, "f"));
  EXPECT_TRUE(cbe_naming_mark_exported(&ctx, "f")); /* 幂等：重复登记不报错 */
  EXPECT_TRUE(cbe_naming_is_exported(&ctx, "f"));
  EXPECT_FALSE(cbe_naming_is_exported(&ctx, "g"));
  cbe_naming_exported_destroy(&ctx);
  EXPECT_EQ(ctx.exported_names, nullptr);
  delete_vec(&errors);
  delete_allocator(&a);
}

TEST(CbeEmitTest, TypeDeclRejectedForms) {
  allocator_t *a = create_allocator(malloc, free);
  const char *dir = CLUX_TEST_TMP_DIR "/cbe_m1_errors";
  /* 形态一：class 壳整体拒绝——#547 classdown 后 cbe 零 class 可见，
     STMT_CLASS 由入口白名单趟拦截（extends 子句不再到达 transform 层；
     extends 平铺失败本就是管线违约 internal error）。 */
  {
    program_t *program = make_program(a, "m3f9a2c1d");
    node_t *stmt = make_stmt_class_of_body(a, "Sub", nullptr, true);
    class_decl_node_set_extends(stmt_class_node_get_class_decl(stmt),
                                make_ident(a, "Base"));
    node_add_child(program_get_decls(program), stmt);
    cbe_result_t result;
    EXPECT_FALSE(cbe_emit_program(program, dir, a, &result));
    expect_single_whitelist_error(&result, "class statement");
    delete_program(&program);
  }
  /* 形态二：装饰器类型声明显式拒绝。 */
  {
    program_t *program = make_program(a, "m3f9a2c1d");
    node_t *stmt = make_stmt_struct(a, "Tagged", nullptr, true);
    stmt_struct_node_add_decorator(stmt, make_symbol(a, "@marker"));
    node_add_child(program_get_decls(program), stmt);
    cbe_result_t result;
    EXPECT_FALSE(cbe_emit_program(program, dir, a, &result));
    expect_single_unsupported_error(&result, "decorated type declaration");
    delete_program(&program);
  }
  delete_allocator(&a);
}

/* US202612190001 D2（态 b）：白名单放行 DECORATOR 后，被饰 func 由
   transform func 防御位产出专用诊断（func/方法装饰器=编译期函数值
   包装，C 通道无静态对应物）；kDeferredFaces 以该文案命中
   09-metadata.cx 的 known deferred face。方法面经 sema 全局化后同走
   tr_func，单一落点覆盖两形态。 */
TEST(CbeEmitTest, DecoratedFuncRejectedWithDedicatedDiag) {
  allocator_t *a = create_allocator(malloc, free);
  const char *dir = CLUX_TEST_TMP_DIR "/cbe_m1_errors";
  program_t *program = make_program(a, "m3f9a2c1d");
  node_t *fn = make_stmt_func(
      a, "raw", nullptr, make_ident(a, "i32"), make_block(a, nullptr), false);
  node_t *dec = create_decorator_node(a);
  decorator_node_set_expr(dec, make_symbol(a, "add100"));
  stmt_func_node_add_decorator(fn, dec);
  node_add_child(program_get_decls(program), fn);
  cbe_result_t result;
  EXPECT_FALSE(cbe_emit_program(program, dir, a, &result));
  /* 恰 1 条错误 + 专用文案 + 产物路径不落。 */
  ASSERT_TRUE(result.errors != nullptr);
  EXPECT_EQ(vec_get_size(result.errors), 1u);
  clux_error_t *e = (clux_error_t *)vec_get(result.errors, 0);
  ASSERT_TRUE(e != nullptr);
  const char *msg = error_get_message(e);
  ASSERT_TRUE(msg != nullptr);
  EXPECT_TRUE(
      strstr(msg,
             "func/method decorator is not supported by the C backend "
             "(decorator wraps the function as a compile-time function value)"))
      << "actual: " << msg;
  EXPECT_EQ(result.c_path, nullptr);
  EXPECT_EQ(result.h_path, nullptr);
  cbe_result_destroy(&result);
  delete_program(&program);
  delete_allocator(&a);
}

/* cunion（M2-7b 批 5 放行）：裸 C union 布局——typedef union 前缀名
   { 成员平铺 } 前缀名，无判别字段。 */
TEST(CbeEmitTest, CunionDeclEmitted) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");
  node_add_child(
      program_get_decls(program),
      make_stmt_union(
          a,
          "cunion",
          "Raw",
          make_fields(a, make_field(a, "x", make_ident(a, "i32")), nullptr),
          true));
  cbe_result_t result;
  ASSERT_TRUE(cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_m2_cunion", a, &result));
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_cunion/src/main.c"),
            R"CBE(#include "src/main.h"
#include "runtime/cluxrt.h"
)CBE");
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_cunion/src/main.h"),
            R"CBE(#ifndef _MAIN_H
#define _MAIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "runtime/cluxrt.h"

typedef union m3f9a2c1d_Raw m3f9a2c1d_Raw;

union m3f9a2c1d_Raw {
  int32_t x;
};


#endif /* _MAIN_H */
)CBE");
  cbe_result_destroy(&result);
  delete_program(&program);
  delete_allocator(&a);
}

/* 泛型类型声明模板原式（M2-7b 批 10）：solidify 已物化具体实例，
   模板原式零 C 足迹——双 pass 同判据跳过，emit 成功且产物无痕。 */
TEST(CbeEmitTest, GenericTypeTemplateSkipped) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");
  node_t *stmt = make_stmt_struct(a, "Box", nullptr, true);
  struct_decl_node_set_generics(stmt_struct_node_get_struct_decl(stmt),
                                make_ident(a, "T"));
  node_add_child(program_get_decls(program), stmt);
  cbe_result_t result;
  ASSERT_TRUE(cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_m2_generic_skip", a, &result));
  std::string c_src =
      read_file(CLUX_TEST_TMP_DIR "/cbe_m2_generic_skip/src/main.c");
  std::string h_src =
      read_file(CLUX_TEST_TMP_DIR "/cbe_m2_generic_skip/src/main.h");
  EXPECT_EQ(c_src.find("Box"), std::string::npos);
  EXPECT_EQ(h_src.find("Box"), std::string::npos);
  cbe_result_destroy(&result);
  delete_program(&program);
  delete_allocator(&a);
}

/* 类型声明的体内成员拒绝面：struct 方法成员（方法应经 method pass
   全局化，出口树残留即防御报错）、struct 非 FIELD 成员（字段/属性
   二分后仅 FIELD 放行）、class 成员包装形态（#547 classdown 后
   cbe 零 class 可见，STMT_CLASS 整壳由白名单趟拒绝——见
   TypeDeclRejectedForms 形态一）、零变体 tag union（渲染期拒绝，
   C union 至少一员）。 */
TEST(CbeEmitTest, TypeDefBodyRejectedForms) {
  allocator_t *a = create_allocator(malloc, free);
  const char *dir = CLUX_TEST_TMP_DIR "/cbe_m1_errors";
  /* 形态一：struct 体内 STMT_FUNC 方法成员。 */
  {
    program_t *program = make_program(a, "m3f9a2c1d");
    node_t *body = create_fields_node(a);
    node_add_child(
        body,
        make_stmt_func(
            a, "run", nullptr, nullptr, make_block(a, nullptr), false));
    node_add_child(program_get_decls(program),
                   make_stmt_struct(a, "Host", body, true));
    cbe_result_t result;
    EXPECT_FALSE(cbe_emit_program(program, dir, a, &result));
    expect_single_unsupported_error(&result, "struct method member");
    delete_program(&program);
  }
  /* 形态二原为 class 体内 STMT_VAR 属性成员拒绝（"non-field class
     member"），#547 classdown 后 class 整壳在白名单趟拒绝（该分支已
     删），与 TypeDeclRejectedForms 形态一同面，故删。 */
  /* 形态三：struct 体内 STMT_VAR 成员（字段/属性二分后仅 FIELD 放行）。 */
  {
    program_t *program = make_program(a, "m3f9a2c1d");
    node_t *body = create_fields_node(a);
    node_add_child(body, make_stmt_var(a, "n", "i32", make_num(a, "1")));
    node_add_child(program_get_decls(program),
                   make_stmt_struct(a, "HoldS", body, true));
    cbe_result_t result;
    EXPECT_FALSE(cbe_emit_program(program, dir, a, &result));
    expect_single_unsupported_error(&result, "non-field struct member");
    delete_program(&program);
  }
  /* 形态四：零变体 tag union 渲染期拒绝（C union 至少一员）。 */
  {
    program_t *program = make_program(a, "m3f9a2c1d");
    node_add_child(program_get_decls(program),
                   make_stmt_union(a, "union", "Empty", nullptr, true));
    cbe_result_t result;
    EXPECT_FALSE(cbe_emit_program(program, dir, a, &result));
    expect_single_unsupported_error(&result, "union without members");
    delete_program(&program);
  }
  delete_allocator(&a);
}

/* ---- M2-6：入口协议 + cluxrt_entry 跳板（D6） ---- */

/* 入口 golden：export main(args: []str): i32 过签名校验，.c 尾部渲
   cluxrt_entry 跳板（argc/argv 包 clux_slice_str 转调 <prefix>_main，
   签名与 cluxrt.h 契约一致）；[]str 形参类型经 pass1 注册
   clux_slice_str 值 typedef 进 .h。 */
TEST(CbeEmitTest, EntryTrampolineGolden) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");
  node_t *params = create_func_params_node(a);
  func_params_node_add_param(
      params,
      make_param_of_type(
          a, "args", make_binary(a, "[]", nullptr, make_ident(a, "str"))));
  node_add_child(
      program_get_decls(program),
      make_stmt_func(
          a,
          "main",
          params,
          make_ident(a, "i32"),
          make_block(a, make_stmt_return(a, make_num(a, "0")), nullptr),
          true));

  cbe_result_t result;
  ASSERT_TRUE(
      cbe_emit_program(program, CLUX_TEST_TMP_DIR "/cbe_m2_entry", a, &result));
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_entry/src/main.c"),
            R"CBE(#include "src/main.h"
#include "runtime/cluxrt.h"
int32_t m3f9a2c1d_main(cluxrt_env_t *clux_env, clux_slice_str args) {
  (void)clux_env;
  (void)args;
  return 0;
}

int32_t cluxrt_entry(cluxrt_env_t *env) {
  clux_slice_str args = {(const char **)cluxrt_env_argv(env), (size_t)cluxrt_env_argc(env)};
  return m3f9a2c1d_main(env, args);
}
)CBE");
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_entry/src/main.h"),
            R"CBE(#ifndef _MAIN_H
#define _MAIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "runtime/cluxrt.h"

typedef struct clux_slice_str {
  const char **ptr;
  size_t len;
} clux_slice_str;

int32_t m3f9a2c1d_main(cluxrt_env_t *clux_env, clux_slice_str args);

#endif /* _MAIN_H */
)CBE");
  cbe_result_destroy(&result);
  delete_program(&program);
  delete_allocator(&a);
}

/* 入口协议历史错误面（T2.2b 重设计）：不 export / 无形参 / 形参非
   []str / 返回非 i32 四形态。T2.2b 签名门禁删除——main 零特例按名
   代理，非法签名不再于 transform 期拒绝，改由跳板固定调用形态
   （cluxrt_entry 以 (env, args) 调用 main 导出名）在 C 编译期拒绝。
   此处固化：四形态 emit 成功（跳板照常渲染），非法性移交下游 C 编
   译器。 */
TEST(CbeEmitTest, EntryProtocolRejectedForms) {
  allocator_t *a = create_allocator(malloc, free);
  const char *trampoline = "int32_t cluxrt_entry(cluxrt_env_t *env) {";
  /* 形态一：合法签名但不 export。 */
  {
    program_t *program = make_program(a, "m3f9a2c1d");
    node_t *params = create_func_params_node(a);
    func_params_node_add_param(
        params,
        make_param_of_type(
            a, "args", make_binary(a, "[]", nullptr, make_ident(a, "str"))));
    node_add_child(
        program_get_decls(program),
        make_stmt_func(
            a,
            "main",
            params,
            make_ident(a, "i32"),
            make_block(a, make_stmt_return(a, make_num(a, "0")), nullptr),
            false));
    cbe_result_t result;
    EXPECT_TRUE(cbe_emit_program(
        program, CLUX_TEST_TMP_DIR "/cbe_m2_entry_err1", a, &result));
    EXPECT_EQ(result.errors ? vec_get_size(result.errors) : 0, 0u);
    EXPECT_NE(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_entry_err1/src/main.c")
                  .find(trampoline),
              std::string::npos);
    cbe_result_destroy(&result);
    delete_program(&program);
  }
  /* 形态二：无形参。 */
  {
    program_t *program = make_program(a, "m3f9a2c1d");
    node_add_child(
        program_get_decls(program),
        make_stmt_func(
            a,
            "main",
            nullptr,
            make_ident(a, "i32"),
            make_block(a, make_stmt_return(a, make_num(a, "0")), nullptr),
            true));
    cbe_result_t result;
    EXPECT_TRUE(cbe_emit_program(
        program, CLUX_TEST_TMP_DIR "/cbe_m2_entry_err2", a, &result));
    EXPECT_EQ(result.errors ? vec_get_size(result.errors) : 0, 0u);
    EXPECT_NE(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_entry_err2/src/main.c")
                  .find(trampoline),
              std::string::npos);
    cbe_result_destroy(&result);
    delete_program(&program);
  }
  /* 形态三：形参类型为标量 i32（须 []str 切片）。 */
  {
    program_t *program = make_program(a, "m3f9a2c1d");
    node_t *params = create_func_params_node(a);
    func_params_node_add_param(params, make_param(a, "args", "i32"));
    node_add_child(
        program_get_decls(program),
        make_stmt_func(
            a,
            "main",
            params,
            make_ident(a, "i32"),
            make_block(a, make_stmt_return(a, make_num(a, "0")), nullptr),
            true));
    cbe_result_t result;
    EXPECT_TRUE(cbe_emit_program(
        program, CLUX_TEST_TMP_DIR "/cbe_m2_entry_err3", a, &result));
    EXPECT_EQ(result.errors ? vec_get_size(result.errors) : 0, 0u);
    EXPECT_NE(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_entry_err3/src/main.c")
                  .find(trampoline),
              std::string::npos);
    cbe_result_destroy(&result);
    delete_program(&program);
  }
  /* 形态四：返回类型 u32（须 i32）。 */
  {
    program_t *program = make_program(a, "m3f9a2c1d");
    node_t *params = create_func_params_node(a);
    func_params_node_add_param(
        params,
        make_param_of_type(
            a, "args", make_binary(a, "[]", nullptr, make_ident(a, "str"))));
    node_add_child(
        program_get_decls(program),
        make_stmt_func(
            a,
            "main",
            params,
            make_ident(a, "u32"),
            make_block(a, make_stmt_return(a, make_num(a, "0")), nullptr),
            true));
    cbe_result_t result;
    EXPECT_TRUE(cbe_emit_program(
        program, CLUX_TEST_TMP_DIR "/cbe_m2_entry_err4", a, &result));
    EXPECT_EQ(result.errors ? vec_get_size(result.errors) : 0, 0u);
    EXPECT_NE(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_entry_err4/src/main.c")
                  .find(trampoline),
              std::string::npos);
    cbe_result_destroy(&result);
    delete_program(&program);
  }
  delete_allocator(&a);
}

/* 链接测试编译器（CMake 可经 CLUX_TEST_CC 注入覆盖；默认取本机安装
   路径，fopen 探测失败 GTEST_SKIP——链接验收依赖外部工具链）。 */
#ifndef CLUX_TEST_CC
#define CLUX_TEST_CC                                                           \
  "D:/Program Files/clang+llvm-22.1.3-x86_64-pc-windows-msvc/bin/clang."       \
  "exe"
#endif

/* 两模块入口链接场景：入口模块（export main + 跳板）+ 库模块（export
   helper），clang 编译两 .c + runtime/cluxrt.c 链接成可执行文件，运行
   断言退出码 = clux main 返回值（42）。跨模块调用走 callee 未消解原文
   放行（a1b2c3d4_helper 即库模块前缀名）；库模块 .h 经 -include 注入
   入口翻译单元提供原型。C main 由 cluxrt.c 提供（D6）。 */
TEST(CbeEmitTest, EntryModulesLinkAndRun) {
  FILE *probe = fopen(CLUX_TEST_CC, "rb");
  if (!probe) {
    GTEST_SKIP() << "clang not found at " CLUX_TEST_CC;
  }
  fclose(probe);
  allocator_t *a = create_allocator(malloc, free);
  const char *dir_a = CLUX_TEST_TMP_DIR "/cbe_m2_link_a";
  const char *dir_b = CLUX_TEST_TMP_DIR "/cbe_m2_link_b";
  /* 入口模块 entry：export main(args: []str): i32 { return
     a1b2c3d4_helper(); }——callee 未在本模块消解表，原文放行命中
     库模块前缀名。 */
  program_t *prog_a = make_program(a, "m3f9a2c1d");
  program_set_module_name(prog_a, "entry");
  node_t *main_params = create_func_params_node(a);
  func_params_node_add_param(
      main_params,
      make_param_of_type(
          a, "args", make_binary(a, "[]", nullptr, make_ident(a, "str"))));
  node_add_child(
      program_get_decls(prog_a),
      make_stmt_func(
          a,
          "main",
          main_params,
          make_ident(a, "i32"),
          make_block(
              a, make_stmt_return(a, make_call(a, "a1b2c3d4_helper")), nullptr),
          true));
  /* 库模块 lib：export helper(): i32 { return 42; }。 */
  program_t *prog_b = make_program(a, "a1b2c3d4");
  program_set_module_name(prog_b, "lib");
  node_add_child(
      program_get_decls(prog_b),
      make_stmt_func(
          a,
          "helper",
          nullptr,
          make_ident(a, "i32"),
          make_block(a, make_stmt_return(a, make_num(a, "42")), nullptr),
          true));

  cbe_result_t result_a;
  cbe_result_t result_b;
  ASSERT_TRUE(cbe_emit_program(prog_a, dir_a, a, &result_a));
  ASSERT_TRUE(cbe_emit_program(prog_b, dir_b, a, &result_b));
  cbe_result_destroy(&result_a);
  cbe_result_destroy(&result_b);
  delete_program(&prog_a);
  delete_program(&prog_b);
  delete_allocator(&a);

  char cmd[2048];
  /* cmd.exe /c 对首字符为引号的命令剥首引号+末引号，整条命令
     再包一对额外引号保住带空格路径（cmd /? 引号规则）。
     D8 分层布局：-I 指输出根（解 "runtime/cluxrt.h"），cluxrt.c
     用 <out>/runtime/ 复制产物——产物目录自包含，不依赖源码树。 */
  snprintf(cmd,
           sizeof(cmd),
           "\"\"%s\" -std=c11 -I\"%s\" -I\"%s\" -include \"%s/src/lib.h\" "
           "\"%s/src/entry.c\" \"%s/src/lib.c\" \"%s/runtime/cluxrt.c\" -o "
           "\"%s/cbe_m2_link_app.exe\"\"",
           CLUX_TEST_CC,
           dir_a,
           dir_b,
           dir_b,
           dir_a,
           dir_b,
           dir_a,
           CLUX_TEST_TMP_DIR);
  ASSERT_EQ(system(cmd), 0) << "link compile failed: " << cmd;
  /* Windows cmd 只认带 .exe 扩展的可执行文件，-o 目标显式带 .exe。 */
  snprintf(
      cmd, sizeof(cmd), "\"\"%s/cbe_m2_link_app.exe\"\"", CLUX_TEST_TMP_DIR);
  EXPECT_EQ(system(cmd), 42); /* 退出码 = clux main 返回值 */
}

/* ---- naming.c 白盒（M1-5，D3 规则 1/2）---- */

/* 测试 helper：装配带 module_hash 的 ctx + 借用 errors vec。 */
static cbe_ctx_t
make_naming_ctx(allocator_t *a, vec_t *errors, const char *hash) {
  cbe_ctx_t ctx;
  ctx.a = a;
  ctx.errors = errors;
  ctx.module_hash = hash;
  ctx.module_name = NULL;
  ctx.output_dir = NULL;
  ctx.name_table = NULL;
  ctx.exported_names = NULL;
  return ctx;
}

/* D3 规则 1 验收：两模块同名函数前缀可区分；特权符号 main 亦走
   模块前缀（禁止直接映射 C main）。 */
TEST(CbeNamingTest, ModulePrefixSeparatesModules) {
  allocator_t *a = create_allocator(malloc, free);
  vec_t *errors = create_vec(a);
  cbe_ctx_t ctx_a = make_naming_ctx(a, errors, "3f9a2c1d");
  cbe_ctx_t ctx_b = make_naming_ctx(a, errors, "a1b2c3d4");
  string_t *sym_a = cbe_naming_module_symbol(&ctx_a, "main");
  string_t *sym_b = cbe_naming_module_symbol(&ctx_b, "main");
  ASSERT_NE(sym_a, nullptr);
  ASSERT_NE(sym_b, nullptr);
  EXPECT_STREQ(string_get_data(sym_a), "3f9a2c1d_main");
  EXPECT_STREQ(string_get_data(sym_b), "a1b2c3d4_main");
  EXPECT_STRNE(string_get_data(sym_a), string_get_data(sym_b));
  delete_string(&sym_a);
  delete_string(&sym_b);
  cbe_naming_table_destroy(&ctx_a);
  cbe_naming_table_destroy(&ctx_b);
  delete_vec(&errors);
  delete_allocator(&a);
}

/* D3 规则 2：$→_ 映射精确断言（防"看似正确"回退）；同 ctx 重复
   消解幂等（表命中直返同值）。 */
TEST(CbeNamingTest, DollarResolvedAndIdempotent) {
  allocator_t *a = create_allocator(malloc, free);
  vec_t *errors = create_vec(a);
  cbe_ctx_t ctx = make_naming_ctx(a, errors, "3f9a2c1d");
  string_t *first = cbe_naming_module_symbol(&ctx, "$defer$1");
  string_t *second = cbe_naming_module_symbol(&ctx, "$defer$1");
  ASSERT_NE(first, nullptr);
  ASSERT_NE(second, nullptr);
  EXPECT_STREQ(string_get_data(first), "3f9a2c1d__defer_1");
  EXPECT_STREQ(string_get_data(second), "3f9a2c1d__defer_1");
  delete_string(&first);
  delete_string(&second);
  /* 入参防御：NULL ctx / 缺 hash / 空 name 各返回 NULL。 */
  EXPECT_EQ(cbe_naming_module_symbol(nullptr, "x"), nullptr);
  cbe_ctx_t bare = make_naming_ctx(a, errors, nullptr);
  EXPECT_EQ(cbe_naming_module_symbol(&bare, "x"), nullptr);
  EXPECT_EQ(cbe_naming_module_symbol(&ctx, ""), nullptr);
  cbe_naming_table_destroy(&ctx);
  delete_vec(&errors);
  delete_allocator(&a);
}

/* D3 规则 2 碰撞消歧：用户名 "_defer_1" 先登记占坑，合成名
   "$defer$1"（映射同形）后到 → 追加原名 FNV-1a 8 位 hex 后缀，
   两者互异；且后到者再查幂等（带后缀版本）。 */
TEST(CbeNamingTest, CollisionAppendsHashSuffix) {
  allocator_t *a = create_allocator(malloc, free);
  vec_t *errors = create_vec(a);
  cbe_ctx_t ctx = make_naming_ctx(a, errors, "3f9a2c1d");
  string_t *user = cbe_naming_module_symbol(&ctx, "_defer_1");
  string_t *synth = cbe_naming_module_symbol(&ctx, "$defer$1");
  ASSERT_NE(user, nullptr);
  ASSERT_NE(synth, nullptr);
  EXPECT_STREQ(string_get_data(user), "3f9a2c1d__defer_1");
  EXPECT_STRNE(string_get_data(user), string_get_data(synth));
  /* 后缀形态：基础候选（与 user 同形）+ "_" + 8 位小写 hex。 */
  const char *s = string_get_data(synth);
  size_t user_len = strlen(string_get_data(user));
  size_t len = strlen(s);
  ASSERT_EQ(len, user_len + 9u);
  EXPECT_EQ(s[user_len], '_');
  for (size_t i = user_len + 1; i < len; i++) {
    EXPECT_TRUE((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))
        << "suffix char: " << s[i];
  }
  /* 幂等：碰撞消解后的条目复查返回同值。 */
  string_t *again = cbe_naming_module_symbol(&ctx, "$defer$1");
  ASSERT_NE(again, nullptr);
  EXPECT_STREQ(string_get_data(again), s);
  delete_string(&user);
  delete_string(&synth);
  delete_string(&again);
  cbe_naming_table_destroy(&ctx);
  EXPECT_EQ(ctx.name_table, nullptr);
  delete_vec(&errors);
  delete_allocator(&a);
}

/* 批 26 双符号：挂载 var 消歧符号 <hash>_<name>_m 与同名函数符号共
   享一条目、两字段独立惰性分配；先后注册次序无关（命中补建），重复
   消解幂等；空 name 防御与 module_symbol 一致。 */
TEST(CbeNamingTest, VarSymbolDualEntryAndIdempotent) {
  allocator_t *a = create_allocator(malloc, free);
  vec_t *errors = create_vec(a);
  cbe_ctx_t ctx = make_naming_ctx(a, errors, "3f9a2c1d");
  /* var 侧先注册：条目只建 c_symbol_var，函数符号后到补建。 */
  string_t *var_first = cbe_naming_var_symbol(&ctx, "$defer$1");
  ASSERT_NE(var_first, nullptr);
  EXPECT_STREQ(string_get_data(var_first), "3f9a2c1d__defer_1_m");
  string_t *func_late = cbe_naming_module_symbol(&ctx, "$defer$1");
  ASSERT_NE(func_late, nullptr);
  EXPECT_STREQ(string_get_data(func_late), "3f9a2c1d__defer_1");
  /* 函数侧先注册场景的补建对称性（另一 clux 名）。 */
  string_t *func_first = cbe_naming_module_symbol(&ctx, "$defer$2");
  ASSERT_NE(func_first, nullptr);
  EXPECT_STREQ(string_get_data(func_first), "3f9a2c1d__defer_2");
  string_t *var_late = cbe_naming_var_symbol(&ctx, "$defer$2");
  ASSERT_NE(var_late, nullptr);
  EXPECT_STREQ(string_get_data(var_late), "3f9a2c1d__defer_2_m");
  /* 幂等 + 双符号互异（同条目两字段不串）。 */
  string_t *var_again = cbe_naming_var_symbol(&ctx, "$defer$1");
  ASSERT_NE(var_again, nullptr);
  EXPECT_STREQ(string_get_data(var_again), "3f9a2c1d__defer_1_m");
  EXPECT_STRNE(string_get_data(var_again), string_get_data(func_late));
  /* 入参防御：NULL ctx / 缺 hash / 空 name。 */
  EXPECT_EQ(cbe_naming_var_symbol(nullptr, "x"), nullptr);
  cbe_ctx_t bare = make_naming_ctx(a, errors, nullptr);
  EXPECT_EQ(cbe_naming_var_symbol(&bare, "x"), nullptr);
  EXPECT_EQ(cbe_naming_var_symbol(&ctx, ""), nullptr);
  delete_string(&var_first);
  delete_string(&func_late);
  delete_string(&func_first);
  delete_string(&var_late);
  delete_string(&var_again);
  cbe_naming_table_destroy(&ctx);
  delete_vec(&errors);
  delete_allocator(&a);
}

/* 消解表销毁防御：NULL ctx 与零化 ctx 安全（naming 自身不留状态）。 */
TEST(CbeNamingTest, TableDestroyIsSafe) {
  cbe_naming_table_destroy(nullptr);
  cbe_ctx_t empty = {};
  cbe_naming_table_destroy(&empty);
  SUCCEED();
}

/* ---- M2-7b 批 20：后缀 .&/.∗ 渲染 + #take 双通道（.! 改写形态） ---- */

/* 后缀一元黄金语料：x.& 渲 &(x)、p.* 渲 (*p)（操作数恒括号，隔断与
   C 运算符黏连）；#take $ptr 通道（?*i32 尾星零开销）渲逗号表达式
   判 NULL 后取原值，$opt 通道（?i32）判 has 后取 .val——none 即经
   cluxrt_check_opt panic，与 VM `.!` none 语义一致。手工 AST 模拟
   mount 改写回填态（真实管线由 conformance 探针覆盖）。 */
TEST(CbeEmitTest, PostfixAndTakeGolden) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");
  /* export ta(o: ?i32): i32 { return o.!; }——$opt 通道（改写形态）。 */
  node_t *ta_params = create_func_params_node(a);
  func_params_node_add_param(
      ta_params,
      make_param_of_type(
          a, "o", make_binary(a, "?", nullptr, make_ident(a, "i32"))));
  node_t *ta_builtin = make_builtin(a, "take");
  builtin_node_set_type(ta_builtin, make_ident(a, "$opt"));
  builtin_node_add_arg(ta_builtin, make_ident(a, "o"));
  node_t *ta =
      make_stmt_func(a,
                     "ta",
                     ta_params,
                     make_ident(a, "i32"),
                     make_block(a, make_stmt_return(a, ta_builtin), nullptr),
                     true);
  /* export tp(p: ?*i32): *i32 { return p.!; }——$ptr 通道。 */
  node_t *tp_params = create_func_params_node(a);
  func_params_node_add_param(
      tp_params,
      make_param_of_type(
          a,
          "p",
          make_binary(
              a, "?", nullptr, make_unary(a, "*", make_ident(a, "i32")))));
  node_t *tp_builtin = make_builtin(a, "take");
  builtin_node_set_type(tp_builtin, make_ident(a, "$ptr"));
  builtin_node_add_arg(tp_builtin, make_ident(a, "p"));
  node_t *tp =
      make_stmt_func(a,
                     "tp",
                     tp_params,
                     make_unary(a, "*", make_ident(a, "i32")),
                     make_block(a, make_stmt_return(a, tp_builtin), nullptr),
                     true);
  /* export ad(x: i32): *i32 { return x.&; }——后缀取址。 */
  node_t *ad_params = create_func_params_node(a);
  func_params_node_add_param(ad_params,
                             make_param_of_type(a, "x", make_ident(a, "i32")));
  node_t *ad = make_stmt_func(
      a,
      "ad",
      ad_params,
      make_unary(a, "*", make_ident(a, "i32")),
      make_block(a,
                 make_stmt_return(
                     a, make_binary(a, ".&", make_ident(a, "x"), nullptr)),
                 nullptr),
      true);
  /* export de(p: *i32): i32 { return p.*; }——后缀解引用。 */
  node_t *de_params = create_func_params_node(a);
  func_params_node_add_param(
      de_params,
      make_param_of_type(a, "p", make_unary(a, "*", make_ident(a, "i32"))));
  node_t *de = make_stmt_func(
      a,
      "de",
      de_params,
      make_ident(a, "i32"),
      make_block(a,
                 make_stmt_return(
                     a, make_binary(a, ".*", make_ident(a, "p"), nullptr)),
                 nullptr),
      true);
  node_add_child(program_get_decls(program), ta);
  node_add_child(program_get_decls(program), tp);
  node_add_child(program_get_decls(program), ad);
  node_add_child(program_get_decls(program), de);

  cbe_result_t result;
  ASSERT_TRUE(cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_m2_postfix", a, &result));
  ASSERT_NE(result.c_path, nullptr);
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_postfix/src/main.c"),
            R"CBE(#include "src/main.h"
#include "runtime/cluxrt.h"
int32_t m3f9a2c1d_ta(cluxrt_env_t *clux_env, clux_opt_i32 o) {
  (void)clux_env;
  return (cluxrt_check_opt((o).has, "optional take on none"), (o).val);
}

int32_t *m3f9a2c1d_tp(cluxrt_env_t *clux_env, int32_t *p) {
  (void)clux_env;
  return (cluxrt_check_opt((p) != NULL, "optional take on none"), (p));
}

int32_t *m3f9a2c1d_ad(cluxrt_env_t *clux_env, int32_t x) {
  (void)clux_env;
  return &(x);
}

int32_t m3f9a2c1d_de(cluxrt_env_t *clux_env, int32_t *p) {
  (void)clux_env;
  return (*p);
}
)CBE");
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_postfix/src/main.h"),
            R"CBE(#ifndef _MAIN_H
#define _MAIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "runtime/cluxrt.h"

typedef struct clux_opt_i32 {
  int32_t val;
  bool has;
} clux_opt_i32;

int32_t m3f9a2c1d_ta(cluxrt_env_t *clux_env, clux_opt_i32 o);
int32_t *m3f9a2c1d_tp(cluxrt_env_t *clux_env, int32_t *p);
int32_t *m3f9a2c1d_ad(cluxrt_env_t *clux_env, int32_t x);
int32_t m3f9a2c1d_de(cluxrt_env_t *clux_env, int32_t *p);

#endif /* _MAIN_H */
)CBE");
  cbe_result_destroy(&result);
  delete_program(&program);
  delete_allocator(&a);
}

/* 批 20 拒绝面：#take 实参数≠1（transform 收口）；TYPE 槽判别叶不在
   $ptr/$opt 二通道（printer 收口）；`.!` 后缀未经 mount 改写到达
   printer（非 optional 操作数/无类型不回填）——后缀运算符报错。 */
TEST(CbeEmitTest, TakeRejectedForms) {
  allocator_t *a = create_allocator(malloc, free);
  const char *dir = CLUX_TEST_TMP_DIR "/cbe_m1_errors";
  /* 形态一：#take 实参数≠1。 */
  {
    program_t *program = make_program(a, "m3f9a2c1d");
    node_t *builtin = make_builtin(a, "take");
    builtin_node_set_type(builtin, make_ident(a, "$opt"));
    builtin_node_add_arg(builtin, make_ident(a, "o"));
    builtin_node_add_arg(builtin, make_ident(a, "o"));
    node_add_child(
        program_get_decls(program),
        make_stmt_func(a,
                       "f",
                       nullptr,
                       make_ident(a, "i32"),
                       make_block(a, make_stmt_return(a, builtin), nullptr),
                       true));
    cbe_result_t result;
    EXPECT_FALSE(cbe_emit_program(program, dir, a, &result));
    expect_single_unsupported_error(&result, "take expects one argument");
    delete_program(&program);
  }
  /* 形态二：TYPE 槽判别叶未知（$ptr/$opt 之外不进 C 通道）。 */
  {
    program_t *program = make_program(a, "m3f9a2c1d");
    node_t *builtin = make_builtin(a, "take");
    builtin_node_set_type(builtin, make_ident(a, "$bogus"));
    builtin_node_add_arg(builtin, make_ident(a, "o"));
    node_add_child(
        program_get_decls(program),
        make_stmt_func(a,
                       "f",
                       nullptr,
                       make_ident(a, "i32"),
                       make_block(a, make_stmt_return(a, builtin), nullptr),
                       true));
    cbe_result_t result;
    EXPECT_FALSE(cbe_emit_program(program, dir, a, &result));
    expect_single_unsupported_error(&result, "unknown take channel");
    delete_program(&program);
  }
  /* 形态三：`.!` 后缀未改写形态（binary 无右叶）到达 printer。 */
  {
    program_t *program = make_program(a, "m3f9a2c1d");
    node_add_child(
        program_get_decls(program),
        make_stmt_func(
            a,
            "f",
            nullptr,
            make_ident(a, "i32"),
            make_block(
                a,
                make_stmt_return(
                    a, make_binary(a, ".!", make_ident(a, "o"), nullptr)),
                nullptr),
            true));
    cbe_result_t result;
    EXPECT_FALSE(cbe_emit_program(program, dir, a, &result));
    expect_single_unsupported_error(&result, "postfix operator");
    delete_program(&program);
  }
  delete_allocator(&a);
}

/* ---- #546 批 1：mount magic 运算符固化（管线驱动 golden） ---- */

/* 与本文件其余部分的手工 AST 模式不同，本节走完整管线：clux 源文本
   → parse（零错误门禁）→ pipeline_run（19 层全量，mount 的 magic
   固化段在 typecheck 层内执行）→ pipeline_output → cbe_emit_program，
   对 src/main.c 做精确文本断言——逐字节 golden 防 cbe printer 的
   unparse 类 fallback 掩盖漏分派。资源协议镜像
   test_cbe_conformance.cpp probe_file：ast 被管线消耗、final 归
   sema final arena、program 归 delete_program。 */

/* 管线探针：成功返回 main.c 全文；任一段失败 ADD_FAILURE 附首段
   诊断全文并返回空串。case_name 兼作 parser 文件名与产物子目录。 */
static std::string mount_magic_main_c(const char *case_name, const char *src) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p = create_parser(a, case_name, src);
  node_t *ast = parser_read_program(a, p);
  std::string out;
  do {
    if (!ast || vec_get_size(parser_get_error(p)) != 0u) {
      std::string msg = std::string(case_name) + ": parse failed; errors:";
      vec_t *perrs = parser_get_error(p);
      size_t pn = perrs ? vec_get_size(perrs) : 0;
      for (size_t i = 0; i < pn; i++) {
        clux_error_t *e = (clux_error_t *)vec_get(perrs, i);
        msg += "\n  [";
        msg += std::to_string(i);
        msg += "] ";
        msg += e ? error_get_message(e) : "?";
      }
      ADD_FAILURE() << msg;
      break;
    }
    node_t *final = pipeline_run(sema, ast);
    if (!final || clux_context_diag_has_error(ctx)) {
      std::string msg = std::string(case_name) + ": pipeline failed; diags:";
      size_t n = clux_context_diag_count(ctx);
      for (size_t i = 0; i < n; i++) {
        string_t *d = clux_diag_to_string(
            (clux_diag_t *)clux_context_get_diag(ctx, i), a);
        msg += "\n  [";
        msg += std::to_string(i);
        msg += "] ";
        msg += d ? string_get_data(d) : "?";
        delete_string(&d);
      }
      ADD_FAILURE() << msg;
      break;
    }
    program_t *program = pipeline_output(sema, final);
    if (!program) {
      ADD_FAILURE() << case_name << ": pipeline_output returned NULL";
      break;
    }
    std::string dir =
        std::string(CLUX_TEST_TMP_DIR) + "/cbe_mount_magic/" + case_name;
    cbe_result_t result;
    if (!cbe_emit_program(program, dir.c_str(), a, &result)) {
      std::string msg = std::string(case_name) + ": cbe failed; errors:";
      size_t n = result.errors ? vec_get_size(result.errors) : 0;
      for (size_t i = 0; i < n; i++) {
        clux_error_t *e = (clux_error_t *)vec_get(result.errors, i);
        msg += "\n  [";
        msg += std::to_string(i);
        msg += "] ";
        msg += e ? error_get_message(e) : "?";
      }
      ADD_FAILURE() << msg;
    } else {
      out = read_file((dir + "/src/main.c").c_str());
    }
    cbe_result_destroy(&result);
    delete_program(&program);
  } while (0);
  delete_parser(&p);
  sema_destroy(&sema);
  delete_clux_context(&ctx);
  delete_allocator(&a);
  return out;
}

/* 预期失败的负面探针：跑 parse+pipeline，返回首条诊断全文（parse
   失败带 "PARSE: " 前缀；意外全通过返回 ""），供 EXPECT 子串断言。 */
static std::string mount_magic_first_diag(const char *case_name,
                                          const char *src) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p = create_parser(a, case_name, src);
  node_t *ast = parser_read_program(a, p);
  std::string out;
  if (!ast || vec_get_size(parser_get_error(p)) != 0u) {
    vec_t *perrs = parser_get_error(p);
    out = "PARSE: ";
    if (perrs && vec_get_size(perrs) != 0u) {
      clux_error_t *e = (clux_error_t *)vec_get(perrs, 0);
      string_t *d = error_to_string(e, a);
      out += d ? string_get_data(d) : "?";
      delete_string(&d);
    }
  } else {
    node_t *final = pipeline_run(sema, ast);
    if (!final || clux_context_diag_has_error(ctx)) {
      size_t n = clux_context_diag_count(ctx);
      if (n != 0u) {
        string_t *d = clux_diag_to_string(
            (clux_diag_t *)clux_context_get_diag(ctx, 0), a);
        out = d ? string_get_data(d) : "?";
        delete_string(&d);
      } else {
        out = "<no diag>";
      }
    }
  }
  delete_parser(&p);
  sema_destroy(&sema);
  delete_clux_context(&ctx);
  delete_allocator(&a);
  return out;
}

/* 10 个算术/位运算二元 op 逐 op 固化 golden（锚点供给已由主线修复：
   typecheck binary 分支扩为无条件登记两操作数）。固化形态：值形态
   操作数包 .& → C 侧渲 &(a)/&(b)，callee 为方法提升后的合成名
   （$ 消解为 _）。函数不导出渲 static，绕开 cbe 导出传递性门槛。 */
TEST(CbeMountMagicTest, BinaryArithmeticGolden) {
  std::string main_c =
      mount_magic_main_c("t_magic_binops.clux", R"SRC(class Num {
  v: i32;
  func __add__(self: *const Num, o: *const Num): i32 { return 0; }
  func __sub__(self: *const Num, o: *const Num): i32 { return 0; }
  func __mul__(self: *const Num, o: *const Num): i32 { return 0; }
  func __div__(self: *const Num, o: *const Num): i32 { return 0; }
  func __mod__(self: *const Num, o: *const Num): i32 { return 0; }
  func __and__(self: *const Num, o: *const Num): i32 { return 0; }
  func __or__(self: *const Num, o: *const Num): i32 { return 0; }
  func __xor__(self: *const Num, o: *const Num): i32 { return 0; }
  func __shl__(self: *const Num, o: *const Num): i32 { return 0; }
  func __shr__(self: *const Num, o: *const Num): i32 { return 0; }
}
func fadd(a: Num, b: Num): i32 { return a + b; }
func fsub(a: Num, b: Num): i32 { return a - b; }
func fmul(a: Num, b: Num): i32 { return a * b; }
func fdiv(a: Num, b: Num): i32 { return a / b; }
func fmod(a: Num, b: Num): i32 { return a % b; }
func fand(a: Num, b: Num): i32 { return a & b; }
func fbor(a: Num, b: Num): i32 { return a | b; }
func fxor(a: Num, b: Num): i32 { return a ^ b; }
func fshl(a: Num, b: Num): i32 { return a << b; }
func fshr(a: Num, b: Num): i32 { return a >> b; }
)SRC");
  /* 10 op 逐一断言钩子调用形态（精确子串防 unparse fallback）。 */
  EXPECT_NE(main_c.find("return fc0ecd69_Num___add__(clux_env, &(a), &(b));"),
            std::string::npos);
  EXPECT_NE(main_c.find("return fc0ecd69_Num___sub__(clux_env, &(a), &(b));"),
            std::string::npos);
  EXPECT_NE(main_c.find("return fc0ecd69_Num___mul__(clux_env, &(a), &(b));"),
            std::string::npos);
  EXPECT_NE(main_c.find("return fc0ecd69_Num___div__(clux_env, &(a), &(b));"),
            std::string::npos);
  EXPECT_NE(main_c.find("return fc0ecd69_Num___mod__(clux_env, &(a), &(b));"),
            std::string::npos);
  EXPECT_NE(main_c.find("return fc0ecd69_Num___and__(clux_env, &(a), &(b));"),
            std::string::npos);
  EXPECT_NE(main_c.find("return fc0ecd69_Num___or__(clux_env, &(a), &(b));"),
            std::string::npos);
  EXPECT_NE(main_c.find("return fc0ecd69_Num___xor__(clux_env, &(a), &(b));"),
            std::string::npos);
  EXPECT_NE(main_c.find("return fc0ecd69_Num___shl__(clux_env, &(a), &(b));"),
            std::string::npos);
  EXPECT_NE(main_c.find("return fc0ecd69_Num___shr__(clux_env, &(a), &(b));"),
            std::string::npos);
  /* 无原生 class 运算残留（固化后残留即无效 C）。 */
  EXPECT_EQ(main_c.find("return a + b;"), std::string::npos);
  EXPECT_EQ(main_c.find("return a - b;"), std::string::npos);
  EXPECT_EQ(main_c.find("return a * b;"), std::string::npos);
  EXPECT_EQ(main_c.find("return a / b;"), std::string::npos);
  EXPECT_EQ(main_c.find("return a % b;"), std::string::npos);
  EXPECT_EQ(main_c.find("return a & b;"), std::string::npos);
  EXPECT_EQ(main_c.find("return a | b;"), std::string::npos);
  EXPECT_EQ(main_c.find("return a ^ b;"), std::string::npos);
  EXPECT_EQ(main_c.find("return a << b;"), std::string::npos);
  EXPECT_EQ(main_c.find("return a >> b;"), std::string::npos);
}

/* 比较族固化（<, <=, >, >= 四 op）：值形态包 .&、callee 同 15 op 表，
   与算术族同一固化通道（锚点登记面已覆盖）。 */
TEST(CbeMountMagicTest, ComparisonGolden) {
  std::string main_c = mount_magic_main_c("t_magic_cmp.clux", R"SRC(class Cmp {
  v: i32;
  func __lt__(self: *const Cmp, o: *const Cmp): bool { return false; }
  func __le__(self: *const Cmp, o: *const Cmp): bool { return true; }
  func __gt__(self: *const Cmp, o: *const Cmp): bool { return false; }
  func __ge__(self: *const Cmp, o: *const Cmp): bool { return true; }
}
func flt(a: Cmp, b: Cmp): bool { return a < b; }
func fle(a: Cmp, b: Cmp): bool { return a <= b; }
func fgt(a: Cmp, b: Cmp): bool { return a > b; }
func fge(a: Cmp, b: Cmp): bool { return a >= b; }
)SRC");
  EXPECT_NE(main_c.find("return fc0ecd69_Cmp___lt__(clux_env, &(a), &(b));"),
            std::string::npos);
  EXPECT_NE(main_c.find("return fc0ecd69_Cmp___le__(clux_env, &(a), &(b));"),
            std::string::npos);
  EXPECT_NE(main_c.find("return fc0ecd69_Cmp___gt__(clux_env, &(a), &(b));"),
            std::string::npos);
  EXPECT_NE(main_c.find("return fc0ecd69_Cmp___ge__(clux_env, &(a), &(b));"),
            std::string::npos);
  EXPECT_EQ(main_c.find("return a < b;"), std::string::npos);
  EXPECT_EQ(main_c.find("return a <= b;"), std::string::npos);
  EXPECT_EQ(main_c.find("return a > b;"), std::string::npos);
  EXPECT_EQ(main_c.find("return a >= b;"), std::string::npos);
}

/* == 与 != 共用 __eq__ 的固化 golden（此前的 rhs NULL 解引用崩溃已由
   主线修复——mount 判据补 !magic_rhs_base 守卫，缺锚点按值形态包
   .&）：== 无包装直调 __eq__，!= 外包前缀 !（NE 在 EQ 固化结果上取
   反），callee 共用同一 __eq__。 */
TEST(CbeMountMagicTest, EqNeGolden) {
  std::string main_c = mount_magic_main_c("t_magic_eqne.clux", R"SRC(class Eq {
  v: i32;
  func __eq__(self: *const Eq, o: *const Eq): bool { return true; }
}
func feq(a: Eq, b: Eq): bool { return a == b; }
func fne(a: Eq, b: Eq): bool { return a != b; }
)SRC");
  EXPECT_NE(main_c.find("return fc0ecd69_Eq___eq__(clux_env, &(a), &(b));"),
            std::string::npos);
  EXPECT_NE(main_c.find("return !fc0ecd69_Eq___eq__(clux_env, &(a), &(b));"),
            std::string::npos);
  EXPECT_EQ(main_c.find("return a == b;"), std::string::npos);
  EXPECT_EQ(main_c.find("return a != b;"), std::string::npos);
}

/* 指针接收者直传：self 值形态 + rhs 指针——rhs 按 magic_rhs_base 判
   PTR 原样传参不包 .&（渲 q 非 &(q)），self 值形态仍包 &(a)。 */
TEST(CbeMountMagicTest, PointerRhsRawGolden) {
  std::string main_c = mount_magic_main_c("t_magic_ptr.clux", R"SRC(class Box {
  v: i32;
  func __add__(self: *const Box, o: *const Box): i32 { return 0; }
}
func vp(a: Box, q: *const Box): i32 { return a + q; }
)SRC");
  EXPECT_NE(main_c.find("return fc0ecd69_Box___add__(clux_env, &(a), q);"),
            std::string::npos);
  /* rhs 不得包地址（直传指针）。 */
  EXPECT_EQ(main_c.find("&(q)"), std::string::npos);
  EXPECT_EQ(main_c.find("return a + q;"), std::string::npos);
}

/* 指针前导（self 为 *const Box）源级不可达的固化：check/exec 双层
   magic_unwrap 都只剥 const/volatile 不剥指针（typecheck_magic.c
   check_magic_unwrap 镜像 exec/magic.c magic_unwrap），前导指针操作
   数被 check 层以引擎错误拒绝，mount 的 by_ptr self 通道今日无源级
   入口。固化现状：`p + q` 保留 "does not support operator '+'"。
   （显式 p.__add__(q) 走 member_call 可调，不在本固化段范围。） */
TEST(CbeMountMagicTest, PointerLeadingBinaryRejected) {
  std::string diag = mount_magic_first_diag("t_magic_ptr_lead.clux",
                                            R"SRC(class Box {
  v: i32;
  func __add__(self: *const Box, o: *const Box): i32 { return 0; }
}
func pp(p: *const Box, q: *const Box): i32 { return p + q; }
)SRC");
  EXPECT_NE(diag.find("type '*const Box' does not support operator '+'"),
            std::string::npos)
      << "first diag: " << diag;
}

/* 一元三 op 固化（一元操作数锚点已由主线补登——check_prefix_value
   登记 RIGHT 叶）：- → __neg__、~ → __bnot__、! → __not__；一元
   形态 self 取 RIGHT 槽操作数（LEFT 缺失），值形态包 .&，无 rhs。 */
TEST(CbeMountMagicTest, UnaryMagicGolden) {
  std::string main_c =
      mount_magic_main_c("t_magic_unary.clux", R"SRC(class Sgn {
  v: i32;
  func __neg__(self: *const Sgn): i32 { return 0; }
  func __bnot__(self: *const Sgn): i32 { return 0; }
  func __not__(self: *const Sgn): bool { return false; }
}
func fneg(a: Sgn): i32 { return -a; }
func fbnot(a: Sgn): i32 { return ~a; }
func fnot(a: Sgn): bool { return !a; }
)SRC");
  EXPECT_NE(main_c.find("return fc0ecd69_Sgn___neg__(clux_env, &(a));"),
            std::string::npos);
  EXPECT_NE(main_c.find("return fc0ecd69_Sgn___bnot__(clux_env, &(a));"),
            std::string::npos);
  EXPECT_NE(main_c.find("return fc0ecd69_Sgn___not__(clux_env, &(a));"),
            std::string::npos);
  EXPECT_EQ(main_c.find("return -a;"), std::string::npos);
  EXPECT_EQ(main_c.find("return ~a;"), std::string::npos);
  EXPECT_EQ(main_c.find("return !a;"), std::string::npos);
}

/* 标量原生通道：i32 操作数不进 magic 判据，原生 binary 保留——含
   一元 - 与一元 +（无映射、不派发、保持原生）。 */
TEST(CbeMountMagicTest, ScalarNativeGolden) {
  std::string main_c =
      mount_magic_main_c("t_magic_scalar.clux",
                         R"SRC(func sadd(x: i32, y: i32): i32 { return x + y; }
func sshl(x: i32, y: i32): i32 { return x << y; }
func sneg(x: i32): i32 { return -x; }
func splus(x: i32): i32 { return +x; }
func seq(x: i32, y: i32): bool { return x == y; }
)SRC");
  /* i32 操作数不进 magic 判据：二元/一元/一元 + 全部保持原生形态，
     精确子串断言防 unparse fallback。 */
  EXPECT_NE(main_c.find("return x + y;"), std::string::npos);
  EXPECT_NE(main_c.find("return x << y;"), std::string::npos);
  EXPECT_NE(main_c.find("return -x;"), std::string::npos);
  EXPECT_NE(main_c.find("return +x;"), std::string::npos);
  EXPECT_NE(main_c.find("return x == y;"), std::string::npos);
  /* 标量侧不得被改写为钩子调用（i32 无钩子可固化）。 */
  EXPECT_EQ(main_c.find("x __"), std::string::npos);
  EXPECT_EQ(main_c.find("y __"), std::string::npos);
}

/* EQ/NE 混合宿主：带 __eq__ 的 class 与 i32 标量同文件并存，标量
   判等不进 magic 判据保持原生——判据按操作数类型分流互不干扰。
   （class 侧 a == b / a != b 固化面见 EqNeGolden，本例只保留标量侧。） */
TEST(CbeMountMagicTest, EqMixedHostsGolden) {
  std::string main_c = mount_magic_main_c("t_magic_mixed.clux", R"SRC(class Mx {
  v: i32;
  func __eq__(self: *const Mx, o: *const Mx): bool { return false; }
}
func ieq(x: i32, y: i32): bool { return x == y; }
func ine(x: i32, y: i32): bool { return x != y; }
)SRC");
  /* 标量判等不进 magic 判据保持原生（即使同文件存在带 __eq__ 的
     class）——判据按操作数类型分流互不干扰。 */
  EXPECT_NE(main_c.find("return x == y;"), std::string::npos);
  EXPECT_NE(main_c.find("return x != y;"), std::string::npos);
  /* 标量侧不得被改写为 __eq__ 调用（分流只看操作数类型）。 */
  EXPECT_EQ(main_c.find("x __eq__"), std::string::npos);
}

/* 无钩子 class 拒绝面：Plain 无 __add__，引擎槽位与 magic 回退链双
   断——check 层保留引擎错误 "does not support operator '+'"（固化
   判据在 mount 前的 check 层即短路，不进 cbe）。 */
TEST(CbeMountMagicTest, HooklessClassBinaryRejected) {
  std::string diag = mount_magic_first_diag("t_magic_hookless.clux",
                                            R"SRC(class Plain {
  v: i32;
}
func f(a: Plain, b: Plain): i32 { return a + b; }
)SRC");
  EXPECT_NE(diag.find("does not support operator '+'"), std::string::npos)
      << "first diag: " << diag;
}

/* 一元 + 无映射不派发（mnt_prefix_hook 返回 NULL、check 层
   magic_prefix_hook 同镜像）：class 操作数既无引擎槽位也无钩子，
   管线以 "does not support operator '+'" 拒绝。 */
TEST(CbeMountMagicTest, UnaryPlusOnClassRejected) {
  std::string diag = mount_magic_first_diag("t_magic_uplus.clux",
                                            R"SRC(class Pos {
  v: i32;
  func __neg__(self: *const Pos): i32 { return 0; }
}
func f(a: Pos): i32 { return +a; }
)SRC");
  EXPECT_NE(diag.find("does not support operator"), std::string::npos)
      << "first diag: " << diag;
}

/* #546 batch 2: `::` static method call solidification golden. A class
   method without a self parameter is static; `Calc::twice(a)` must be
   solidified into a plain call whose callee is the "C.m" dot-key id
   leaf (rendered as the module-prefixed method symbol), with the
   receiver (type name) NOT prepended and arguments left in place — no
   self slot, no .& wrapping. The same file keeps a `p.add(n)` instance
   member call to pin the batch-1 "." channel side by side (receiver
   prepended as first argument, value receiver wrapped with .&). */
TEST(CbeMountMagicTest, StaticCallGolden) {
  std::string main_c =
      mount_magic_main_c("t_static_call.clux", R"SRC(class Calc {
  v: i32;
  pub func add(self: *const Calc, n: i32): i32 { return n; }
  pub func twice(x: i32): i32 { return x * 2; }
  pub func zero(): i32 { return 0; }
}
func call_twice(a: i32): i32 { return Calc::twice(a); }
func call_zero(): i32 { return Calc::zero(); }
func call_member(p: Calc, n: i32): i32 { return p.add(n); }
)SRC");
  /* `::` static calls solidify to plain calls on the "C.m" dot-key id
     leaf: args in place, receiver (type name) NOT prepended. */
  EXPECT_NE(main_c.find("return fc0ecd69_Calc_twice(clux_env, a);"),
            std::string::npos);
  EXPECT_NE(main_c.find("return fc0ecd69_Calc_zero(clux_env);"),
            std::string::npos);
  /* Static method signatures carry no self parameter. */
  EXPECT_NE(main_c.find("static int32_t fc0ecd69_Calc_twice(cluxrt_env_t "
                        "*clux_env, int32_t x);"),
            std::string::npos);
  EXPECT_NE(
      main_c.find("static int32_t fc0ecd69_Calc_zero(cluxrt_env_t *clux_env);"),
      std::string::npos);
  /* Member "." channel unregressed: receiver prepended as first arg,
     value receiver wrapped with .& -> C-side &(p). */
  EXPECT_NE(main_c.find("return fc0ecd69_Calc_add(clux_env, &(p), n);"),
            std::string::npos);
  /* No receiver placeholder / address wrap leaked into static calls. */
  EXPECT_EQ(main_c.find("fc0ecd69_Calc_twice(fc0ecd69_Calc"),
            std::string::npos);
  EXPECT_EQ(main_c.find("fc0ecd69_Calc_zero(fc0ecd69_Calc"), std::string::npos);
  EXPECT_EQ(main_c.find("&(Calc)"), std::string::npos);
  /* No unsolidified native forms left on the tree. */
  EXPECT_EQ(main_c.find("return Calc::twice(a);"), std::string::npos);
  EXPECT_EQ(main_c.find("return Calc::zero();"), std::string::npos);
  EXPECT_EQ(main_c.find("return p.add(n);"), std::string::npos);
}

/* #546 batch 2 negative face: `Type::attr` attribute access is NOT
   solidified. Attributes are not in the method table, so the is_method
   gate excludes them; the `::` binary form stays on the tree and the
   access keeps flowing through the existing classflat channel. */
TEST(CbeMountMagicTest, StaticAttrNotSolidified) {
  std::string main_c =
      mount_magic_main_c("t_static_attr.clux", R"SRC(class Meta {
  var factor: i32 = 3;
}
func use_attr(): i32 { return Meta::factor; }
)SRC");
  /* Attribute access flows through the classflat static-variable
     channel: rendered as the module-prefixed static variable, both at
     the definition and at the use site. */
  EXPECT_NE(main_c.find("static int32_t fc0ecd69_Meta_factor = 3;"),
            std::string::npos);
  EXPECT_NE(main_c.find("return fc0ecd69_Meta_factor;"), std::string::npos);
  /* Not solidified: no call-form rewrite of the attribute (is_method
     gate excludes non-method members) and no receiver/address wrap. */
  EXPECT_EQ(main_c.find("fc0ecd69_Meta_factor("), std::string::npos);
  EXPECT_EQ(main_c.find("&(Meta)"), std::string::npos);
  EXPECT_EQ(main_c.find("Meta::factor"), std::string::npos);
}

/* #546 batch 3: type-equality compile-time folding for hookless
   classes. `x == y` on a class without __eq__ folds into a direct call
   of the synthesized leaf `C$$eq` (cbe renders $ as _ -> C__eq symbol,
   module-prefixed); != wraps the folded call with prefix `!`. The
   synthesized definition is appended at the end of the program body.
   Fields need pub (class members default private; batch-2 lesson). */
TEST(CbeMountMagicTest, EqSynthGolden) {
  std::string main_c =
      mount_magic_main_c("t_eqsynth_pair.clux", R"SRC(class Calc {
  pub a: i32;
  pub b: i32;
}
func eqc(x: Calc, y: Calc): bool { return x == y; }
func nec(x: Calc, y: Calc): bool { return x != y; }
)SRC");
  /* Call sites fold to the synthesized "C$$eq" leaf (cbe renders $ as
     _, closure-degraded dispatch form); == undecorated, != with
     prefix `!`; value operands addressed with &(x)/&(y). */
  EXPECT_NE(main_c.find("return fc0ecd69_Calc__eq_m.$callee("
                        "clux_env, &(fc0ecd69_Calc__eq_m), &(x), &(y));"),
            std::string::npos);
  EXPECT_NE(main_c.find("return !fc0ecd69_Calc__eq_m.$callee("
                        "clux_env, &(fc0ecd69_Calc__eq_m), &(x), &(y));"),
            std::string::npos);
  /* Synthesized definition present: self/o pointer signature and a
     left-associated && chain over the scalar fields (-> member form). */
  EXPECT_NE(main_c.find("static bool fc0ecd69_Calc__eq("
                        "cluxrt_env_t *clux_env, fc0ecd69__closure_3 *$env, "
                        "fc0ecd69_Calc *self, fc0ecd69_Calc *o) {"),
            std::string::npos);
  EXPECT_NE(main_c.find("return self->a == o->a && self->b == o->b;"),
            std::string::npos);
  /* No unsolidified native class == left at the call sites. */
  EXPECT_EQ(main_c.find("return x == y;"), std::string::npos);
  EXPECT_EQ(main_c.find("return x != y;"), std::string::npos);
}

/* #546 batch 3: __eq__ hook takes precedence — with a user hook the
   == goes through the batch-1 "C.__eq__" dot key and NO $eq synthesis
   must appear (neither a call site nor a synthesized definition). */
TEST(CbeMountMagicTest, EqHookPrecedenceGolden) {
  std::string main_c =
      mount_magic_main_c("t_eqsynth_hook.clux", R"SRC(class Hk {
  pub v: i32;
  pub func __eq__(self: *const Hk, o: *const Hk): bool { return true; }
}
func eqh(x: Hk, y: Hk): bool { return x == y; }
)SRC");
  /* Hook wins: call site goes through the batch-1 "C.__eq__" key. */
  EXPECT_NE(main_c.find("return fc0ecd69_Hk___eq__(clux_env, &(x), &(y));"),
            std::string::npos);
  /* No $eq synthesis at all: neither call site nor definition. */
  EXPECT_EQ(main_c.find("fc0ecd69_Hk__eq"), std::string::npos);
}

/* #546 batch 3: multi-field synthesized body golden — str field via
   explicit $str TYPE slot, pointer field native ==, class value field
   recursing into the synthesized direct call (argument wrapped with
   .&), scalar field native ==, left-associated && chain. */
TEST(CbeMountMagicTest, EqSynthMixedFieldsGolden) {
  std::string main_c =
      mount_magic_main_c("t_eqsynth_mixed.clux", R"SRC(class Inner {
  pub v: i32;
}
class Outer {
  pub s: str;
  pub p: *const i32;
  pub i: Inner;
  pub n: i32;
}
func eqo(x: Outer, y: Outer): bool { return x == y; }
)SRC");
  /* Field-kind split inside one synthesized body, left-associated
     && chain in declaration order: str via $str (cluxrt_str_eq),
     pointer native ==, class value field recursing into the nested
     synthesized call (args addressed with &(self->i)/&(o->i)),
     scalar native ==. */
  EXPECT_NE(main_c.find("return fc0ecd69_Outer__eq_m.$callee("
                        "clux_env, &(fc0ecd69_Outer__eq_m), &(x), &(y));"),
            std::string::npos);
  EXPECT_NE(main_c.find("return cluxrt_str_eq(self->s, o->s) && "
                        "self->p == o->p && "
                        "fc0ecd69_Inner__eq_m.$callee("
                        "clux_env, &(fc0ecd69_Inner__eq_m), "
                        "&(self->i), &(o->i)) && "
                        "self->n == o->n;"),
            std::string::npos);
  /* Nested hookless class gets its own synthesized definition. */
  EXPECT_NE(main_c.find("return self->v == o->v;"), std::string::npos);
  /* No native class comparison leaked at the call site. */
  EXPECT_EQ(main_c.find("return x == y;"), std::string::npos);
}

/* #546 batch 3 negative: a class with an optional field is wholesale
   unsupported — == stays native on the tree (exec channel owns the
   runtime semantics) and no synthesis happens. */
TEST(CbeMountMagicTest, EqSynthOptionalFieldUnsupported) {
  std::string main_c =
      mount_magic_main_c("t_eqsynth_opt.clux", R"SRC(class Opt {
  pub v: ?i32;
}
func eqo(x: Opt, y: Opt): bool { return x == y; }
)SRC");
  /* Optional field is outside the whitelist: no folding, == stays
     native (exec channel owns runtime semantics). */
  EXPECT_NE(main_c.find("return x == y;"), std::string::npos);
  EXPECT_EQ(main_c.find("Opt__eq"), std::string::npos);
}

/* #546 batch 3 negative: zero-field class — nothing to compare, no
   synthesized $eq body is produced. */
TEST(CbeMountMagicTest, EqSynthZeroFieldNoSynth) {
  std::string main_c =
      mount_magic_main_c("t_eqsynth_zero.clux", R"SRC(class Zp {}
func eqz(x: Zp, y: Zp): bool { return x == y; }
)SRC");
  /* Zero fields: nothing to compare, no synthesized body. */
  EXPECT_NE(main_c.find("return x == y;"), std::string::npos);
  EXPECT_EQ(main_c.find("Zp__eq"), std::string::npos);
}

/* #546 batch 3 negative: pointer-form == does not fold — the eq_base
   unwrap does not strip PTR, so comparing two *const Calc values stays
   a native pointer equality. */
TEST(CbeMountMagicTest, EqSynthPointerFormNative) {
  std::string main_c =
      mount_magic_main_c("t_eqsynth_ptr.clux", R"SRC(class Calc {
  pub a: i32;
  pub b: i32;
}
func eqp(p: *const Calc, q: *const Calc): bool { return p == q; }
)SRC");
  /* Pointer-form != folded: eq_base unwrap does not strip PTR, so a
     native pointer equality stays (and no synthesis is emitted for a
     class that is only compared via pointers). */
  EXPECT_NE(main_c.find("return p == q;"), std::string::npos);
  EXPECT_EQ(main_c.find("Calc__eq"), std::string::npos);
}

/* 管线通过而 cbe 显式拒绝的负面探针：跑 parse+pipeline（任一段失败
   ADD_FAILURE 并返回空串），随后 cbe_emit_program 须失败——返回首条
   cbe 错误全文。意外成功 ADD_FAILURE 返回空串（调用方断言自然失败）。
   资源协议镜像 mount_magic_main_c。 */
static std::string mount_magic_cbe_error(const char *case_name,
                                         const char *src) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p = create_parser(a, case_name, src);
  node_t *ast = parser_read_program(a, p);
  std::string out;
  do {
    if (!ast || vec_get_size(parser_get_error(p)) != 0u) {
      ADD_FAILURE() << case_name << ": parse failed";
      break;
    }
    node_t *final = pipeline_run(sema, ast);
    if (!final || clux_context_diag_has_error(ctx)) {
      ADD_FAILURE() << case_name << ": pipeline failed";
      break;
    }
    program_t *program = pipeline_output(sema, final);
    if (!program) {
      ADD_FAILURE() << case_name << ": pipeline_output returned NULL";
      break;
    }
    std::string dir =
        std::string(CLUX_TEST_TMP_DIR) + "/cbe_mount_magic/" + case_name;
    cbe_result_t result;
    if (cbe_emit_program(program, dir.c_str(), a, &result)) {
      ADD_FAILURE() << case_name << ": cbe unexpectedly succeeded";
    } else if (!result.errors || vec_get_size(result.errors) == 0u) {
      out = "<no cbe error>";
    } else {
      clux_error_t *e = (clux_error_t *)vec_get(result.errors, 0);
      out = e ? error_get_message(e) : "?";
    }
    cbe_result_destroy(&result);
    delete_program(&program);
  } while (0);
  delete_parser(&p);
  sema_destroy(&sema);
  delete_clux_context(&ctx);
  delete_allocator(&a);
  return out;
}

/* ---- #546 批 4：mount 链族固化（index/slice/assign/deref，管线 golden） ---- */

/* #546 batch 4 T4.1: subscript solidification golden + const matrix.
   Mirror of the check/exec magic-index contract: __index__ returns the
   element VIEW as a pointer (check_magic_index_once derefs a PTR hook
   result; a plain-value return is a chain break, not an element view).
   A class base therefore solidifies `a[i]` into a wrapped plain call
   `(*C.__index__(&(a), i))` — value self wrapped with .& -> C-side &(a),
   index arg passed by value, PTR hook result wrapped with ".*".
   Const matrix quadrants: const receiver takes the __const_index__
   fallback; a class with only __const_index__ degrades onto the fallback
   for a non-const receiver too (adding const is safe). */
TEST(CbeMountMagicTest, IndexSolidifyGolden) {
  std::string main_c =
      mount_magic_main_c("t_idx_solidify.clux", R"SRC(class Idx {
  p: *i32;
  func __index__(self: *const Idx, i: i32): *i32 { return self.p; }
  func __const_index__(self: *const Idx, i: i32): *i32 { return self.p; }
}
class IdxO {
  p: *i32;
  func __const_index__(self: *const IdxO, i: i32): *i32 { return self.p; }
}
func fi(a: Idx, i: i32): i32 { return a[i]; }
func fc(a: const Idx): i32 { return a[1]; }
func fd(a: IdxO): i32 { return a[2]; }
)SRC");
  /* Prefer hook wins on a non-const receiver; PTR result deref-wrapped. */
  EXPECT_NE(main_c.find("return (*fc0ecd69_Idx___index__(clux_env, &(a), i));"),
            std::string::npos);
  /* Const-receiver quadrant: fallback __const_index__. */
  EXPECT_NE(
      main_c.find("return (*fc0ecd69_Idx___const_index__(clux_env, &(a), 1));"),
      std::string::npos);
  /* Prefer-missing degrade: only the fallback hook is present. */
  EXPECT_NE(main_c.find(
                "return (*fc0ecd69_IdxO___const_index__(clux_env, &(a), 2));"),
            std::string::npos);
  /* No unsolidified native subscript left on the tree. */
  EXPECT_EQ(main_c.find("return a[i];"), std::string::npos);
  EXPECT_EQ(main_c.find("a[1]"), std::string::npos);
  EXPECT_EQ(main_c.find("a[2]"), std::string::npos);
}

/* #546 batch 4 T4.1: __index__ returning a pointer gets the solidified
   call wrapped in the postfix ".*" deref (exec element-view equivalent):
   `a[i]` -> (*C.__index__(&(a), i)) — LEFT=call, ".*" symbol leaf, RIGHT
   absent, cbe renders (*<call>). */
TEST(CbeMountMagicTest, IndexReturnsPtrDerefGolden) {
  std::string main_c =
      mount_magic_main_c("t_idx_ptr_deref.clux", R"SRC(class Box {
  p: *i32;
  func __index__(self: *const Box, i: i32): *i32 { return self.p; }
}
func fx(a: Box, i: i32): i32 { return a[i]; }
)SRC");
  /* Solidified + wrapped: deref wraps the whole hook call. */
  EXPECT_NE(main_c.find("return (*fc0ecd69_Box___index__(clux_env, &(a), i));"),
            std::string::npos);
  /* The unwrapped call must not leak alone (wrap is the element view). */
  EXPECT_EQ(main_c.find("return fc0ecd69_Box___index__"), std::string::npos);
  EXPECT_EQ(main_c.find("return a[i];"), std::string::npos);
}

/* #546 batch 4 T4.1: slice solidification golden with both bounds present:
   `a[lo:hi]` -> C.__slice__(&(a), lo, hi); result carries no extra deref. */
TEST(CbeMountMagicTest, SliceSolidifyGolden) {
  std::string main_c =
      mount_magic_main_c("t_slice_solidify.clux", R"SRC(class Sl {
  v: i32;
  func __slice__(self: *const Sl, lo: usize, hi: usize): i32 { return 0; }
}
func fs(a: Sl): i32 { return a[1usize:4usize]; }
)SRC");
  EXPECT_NE(main_c.find("return fc0ecd69_Sl___slice__(clux_env, &(a), 1, 4);"),
            std::string::npos);
  EXPECT_EQ(main_c.find("return a[1usize:4usize];"), std::string::npos);
  EXPECT_EQ(main_c.find("a[1usize"), std::string::npos);
}

/* #546 batch 4 T4.1: omitted upper bound on a plain-name base with __len__
   expands into the `C.__len__(&(a))` sub-call at solidification time:
   `a[0:]` -> C.__slice__(&(a), 0, C.__len__(&(a))). Contrast: a complex
   base (member access) with an omitted hi is wholesale degraded — the
   original SLICE stays on the tree and cbe rejects it (plain-name gate
   prevents double evaluation of a non-trivial receiver). */
TEST(CbeMountMagicTest, SliceHiDefaultLenExpandGolden) {
  std::string main_c = mount_magic_main_c("t_slice_len.clux", R"SRC(class Sl {
  v: i32;
  func __slice__(self: *const Sl, lo: usize, hi: usize): i32 { return 0; }
  func __len__(self: *const Sl): usize { return 0usize; }
}
func fl(a: Sl): i32 { return a[0usize:]; }
)SRC");
  /* hi defaults to the __len__ sub-call on the duplicated name leaf. */
  EXPECT_NE(main_c.find("return fc0ecd69_Sl___slice__("
                        "clux_env, &(a), 0, "
                        "fc0ecd69_Sl___len__(clux_env, &(a)));"),
            std::string::npos);
  EXPECT_EQ(main_c.find("return a[0usize:];"), std::string::npos);

  /* Degraded contrast: complex (non plain-name) base keeps the SLICE node
     — hi stays absent and cbe explicitly rejects the bounds. */
  std::string cbe_err =
      mount_magic_cbe_error("t_slice_len_cx.clux", R"SRC(class Sl {
  v: i32;
  func __slice__(self: *const Sl, lo: usize, hi: usize): i32 { return 0; }
  func __len__(self: *const Sl): usize { return 0usize; }
}
class Host {
  pub s: Sl;
}
func fx(h: Host): i32 { return h.s[0usize:]; }
)SRC");
  EXPECT_NE(cbe_err.find("slice without explicit bounds or element type"),
            std::string::npos)
      << "cbe error: " << cbe_err;
}

/* #546 batch 4 T4.1: omitted lower bound solidifies with a synthesized
   0usize literal (rendered as plain 0 — the usize suffix is stripped by
   the cbe literal printer): `a[:hi]` -> C.__slice__(&(a), 0, hi). */
TEST(CbeMountMagicTest, SliceLoDefaultZeroGolden) {
  std::string main_c =
      mount_magic_main_c("t_slice_lo_zero.clux", R"SRC(class Sz {
  v: i32;
  func __slice__(self: *const Sz, lo: usize, hi: usize): i32 { return 0; }
}
func fz(a: Sz): i32 { return a[:3usize]; }
)SRC");
  EXPECT_NE(main_c.find("return fc0ecd69_Sz___slice__(clux_env, &(a), 0, 3);"),
            std::string::npos);
  EXPECT_EQ(main_c.find("return a[:3usize];"), std::string::npos);
}

/* #546 batch 4 T4.2: assignment solidification. Bug #546-b4-1 fixed —
   the typecheck EXPR_ASSIGN branch now registers the operand anchors,
   so mount's assign solidify finds the name-leaf host and rewrites
   `a = b` into the plain hook call. Value rhs is addressed on both
   sides; a PTR rhs is passed raw. */
TEST(CbeMountMagicTest, AssignSolidifyGolden) {
  std::string main_c =
      mount_magic_main_c("t_assign_solidify.clux", R"SRC(class As {
  v: i32;
  func __assign__(self: *As, rhs: *const As): void { }
}
func fa(a: As, b: As): void { a = b; }
func fp(a: As, q: *const As): void { a = q; }
)SRC");
  EXPECT_NE(main_c.find("fc0ecd69_As___assign__(clux_env, &(a), &(b));"),
            std::string::npos);
  EXPECT_NE(main_c.find("fc0ecd69_As___assign__(clux_env, &(a), q);"),
            std::string::npos);
  /* The native assignment node is gone in both forms. */
  EXPECT_EQ(main_c.find("a = b;"), std::string::npos);
  EXPECT_EQ(main_c.find("a = q;"), std::string::npos);
  /* The rhs pointer parameter is never address-taken in either form. */
  EXPECT_EQ(main_c.find("&(q)"), std::string::npos);
}

/* #546 batch 4 T4.2: assignment non-solidification faces. A const target
   never dispatches through __assign__ (the write protection must not be
   torn by the hook layer) — the check layer rejects the assignment.
   A host without any __assign__ (a plain struct is the hookless magic
   face) keeps the native assignment node. */
TEST(CbeMountMagicTest, AssignNoSolidifyCases) {
  /* Const target: hook dispatch is bypassed and the original channel
     rejects the write (cast to the const-qualified value type first). */
  std::string diag =
      mount_magic_first_diag("t_assign_const.clux", R"SRC(class Cs {
  v: i32;
  func __assign__(self: *Cs, rhs: *const Cs): void { }
}
func fc(co: const Cs, y: Cs): void { co = y; }
)SRC");
  EXPECT_NE(diag.find("cannot be safely cast to 'const Cs'"), std::string::npos)
      << "first diag: " << diag;

  /* Hookless host: a struct has no hook table, the assignment is not
     solidified and the native `a = b;` survives into main.c. */
  std::string main_c =
      mount_magic_main_c("t_assign_hookless.clux", R"SRC(struct St {
  v: i32;
}
func fs(a: St, b: St): void { a = b; }
)SRC");
  EXPECT_NE(main_c.find("a = b;"), std::string::npos);
  EXPECT_EQ(main_c.find("__assign__(&(a)"), std::string::npos);
}

/* ---- US202612150001 M2-3：TDZ 整体赋值 = 构造语义（mount 帧分流 golden） ---- */

/* M2-3 spec 规则 11（design 决策 2.6）：mount 挂载层静态跟踪构造钩子帧
   ——__init__/__init_copy__ 帧内 self 整体处于 TDZ，帧内 `self.* = src.*`
   整体赋值固化改派 __init_copy__（构造出生，不进 $assign$）；整体固化
   成功后离开 TDZ，后续整体赋值回 __assign__；字段赋值不清整体位；
   非钩子帧同形态仍走 __assign__（AssignSolidifyGolden 对照面）。 */
TEST(CbeMountMagicTest, CtorFrameTdzIntegralAssignGolden) {
  std::string main_c =
      mount_magic_main_c("t_ctor_tdz_assign.clux", R"SRC(class D {
  v: i32;
  func __init__(self: *out D, src: *D): void {
    self.* = src.*;
    self.* = src.*;
    return;
  }
  func __init_copy__(self: *out D, src: *D): void {
    self.v = src.v;
    return;
  }
  func __assign__(self: *D, src: *D): void {
    self.v = src.v;
    return;
  }
}
class E {
  v: i32;
  func __init__(self: *out E, src: *E): void {
    self.v = src.v;
    self.* = src.*;
    return;
  }
  func __assign__(self: *E, src: *E): void {
    self.v = src.v;
    return;
  }
}
)SRC");
  /* 验收1：TDZ 整体赋值固化派发 __init_copy__（构造出生）。 */
  EXPECT_NE(
      main_c.find("fc0ecd69_D___init_copy__(clux_env, &((*self)), &((*src)));"),
      std::string::npos);
  /* 验收2：整体固化成功后离开 TDZ，第二次整体赋值回 __assign__。 */
  EXPECT_NE(
      main_c.find("fc0ecd69_D___assign__(clux_env, &((*self)), &((*src)));"),
      std::string::npos);
  /* 验收3：字段赋值不消整体位——E 的字段赋值后再整体赋值仍派发
     __init_copy__（E 无用户 __init_copy__，classhook 默认合成体承接）。 */
  EXPECT_NE(
      main_c.find("fc0ecd69_E___init_copy__(clux_env, &((*self)), &((*src)));"),
      std::string::npos);
  EXPECT_EQ(main_c.find("fc0ecd69_E___assign__(&((*self)), &((*src)));"),
            std::string::npos);
  /* 固化后原生整体赋值形态不残留（两条语句均被改写）。 */
  EXPECT_EQ(main_c.find("(*self) = (*src);"), std::string::npos);
}

/* M2-3 非钩子帧对照：普通函数帧内同形态整体赋值（指针解引用目标）不走
   构造分流，__assign__ 固化维持（hook_tdz 帧外零改写，回归面）。 */
TEST(CbeMountMagicTest, NonCtorFrameIntegralAssignStaysAssign) {
  std::string main_c =
      mount_magic_main_c("t_nonctor_assign.clux", R"SRC(class D {
  v: i32;
  func __init_copy__(self: *out D, src: *D): void {
    self.v = src.v;
    return;
  }
  func __assign__(self: *D, src: *D): void {
    self.v = src.v;
    return;
  }
}
func f(d: *D, s: *D): void {
  d.* = s.*;
  return;
}
)SRC");
  EXPECT_NE(main_c.find("fc0ecd69_D___assign__(clux_env, &((*d)), &((*s)));"),
            std::string::npos);
  EXPECT_EQ(main_c.find("fc0ecd69_D___init_copy__(&((*d)), &((*s)));"),
            std::string::npos);
  EXPECT_EQ(main_c.find("(*d) = (*s);"), std::string::npos);
}

/* #546 batch 4 T4.2: postfix deref solidification. Bug #546-b4-2 fixed —
   the typecheck postfix ".*" branch now registers the operand anchor, so
   bare name leaves solidify alongside call-left bases. Value self is
   wrapped with .& -> C-side &(x), no deref wrap on the result (hook
   return is the view itself, mirror of check_magic_deref_once). A call
   base makes cbe lift the receiver into a temp and address it.
   Pointer base stays native by design (pointer deref is engine-native,
   hooks only dispatch on the class host) and renders ((*p)).v. */
TEST(CbeMountMagicTest, DerefSolidifyGolden) {
  std::string main_c =
      mount_magic_main_c("t_deref_solidify.clux", R"SRC(class Df {
  pub w: i32;
  func __deref__(self: *const Df): i32 { return 0; }
  func __const_deref__(self: *const Df): i32 { return 0; }
  pub func mk(seed: Df): Df { return seed; }
}
func fd(v: Df): i32 { return v.*; }
func fc(w: const Df): i32 { return w.*; }
func fp(p: *const Df): i32 { return p.*.w; }
func fq(seed: Df): i32 { return Df::mk(seed).*; }
)SRC");
  /* Name-leaf solidified forms: const host routes to __const_deref__. */
  EXPECT_NE(main_c.find("return fc0ecd69_Df___deref__(clux_env, &(v));"),
            std::string::npos);
  EXPECT_NE(main_c.find("return fc0ecd69_Df___const_deref__(clux_env, &(w));"),
            std::string::npos);
  EXPECT_EQ(main_c.find("return (*v);"), std::string::npos);
  EXPECT_EQ(main_c.find("return (*w);"), std::string::npos);
  /* Live solidified form: call-left deref rewrites into the plain hook
     call; cbe lifts the receiver call into a temp and addresses it. */
  EXPECT_NE(main_c.find("fc0ecd69_Df $tmp$0 = fc0ecd69_Df_mk(clux_env, seed);"),
            std::string::npos);
  EXPECT_NE(main_c.find("fc0ecd69_Df___deref__(clux_env, &($tmp$0));"),
            std::string::npos);
  EXPECT_EQ(main_c.find("::mk("), std::string::npos);
  /* Pointer base: engine-native deref, no hook call, no .& wrap. */
  EXPECT_NE(main_c.find("return ((*p)).w;"), std::string::npos);
  EXPECT_EQ(main_c.find("___deref__(&(p)"), std::string::npos);
}

/* #546 batch 4 T4.2 (white-box follow-up, landed with batch 5): member-miss
   deref fallback. When the member name is not on the host but one deref
   hook step reaches a type that has it (exec magic_walk semantics), mount
   solidifies w.n into (*C$__deref__(&(w))).n — the pointer hook return
   gets the native deref wrap before the member access. The const receiver
   keeps the const-matrix routing to __const_deref__. A member that exists
   on the host never routes through the hook, and a hookless miss stays a
   check error (native field diagnostics own it). */
TEST(CbeMountMagicTest, MemberMissDerefSolidifyGolden) {
  std::string main_c =
      mount_magic_main_c("t_member_miss_deref.clux", R"SRC(struct Inner {
  n: i32;
}
class Wrap {
  inner: *Inner;
  pub func mk(seed: Wrap): Wrap { return seed; }
  func __deref__(self: *const Wrap): *Inner { return self.inner; }
}
class WrapC {
  inner: *Inner;
  func __deref__(self: *const WrapC): *Inner { return self.inner; }
  func __const_deref__(self: *const WrapC): *Inner { return self.inner; }
}
class Hit {
  pub n: i32;
  inner: *Inner;
  func __deref__(self: *const Hit): *Inner { return self.inner; }
  pub func ik(seed: Hit): Hit { return seed; }
}
func fd(w: Wrap): i32 { return w.n; }
func fc(w: const WrapC): i32 { return w.n; }
func fm(w: Wrap): i32 { return Wrap::mk(w).n; }
func fh(h: Hit): i32 { return h.n; }
func fk(h: Hit): i32 { return Hit::ik(h).n; }
)SRC");
  /* Member miss: value self wrapped with .& -> &(w), the *Inner hook
     return gets the postfix-deref ((*...)) protocol wrap, then the member
     access renders .n. */
  EXPECT_NE(
      main_c.find("return ((*fc0ecd69_Wrap___deref__(clux_env, &(w)))).n;"),
      std::string::npos);
  EXPECT_EQ(main_c.find("return w.n;"), std::string::npos);
  /* Const receiver: only the fallback hook name in the const matrix —
     the non-const hook is declared but never called on w. */
  EXPECT_NE(
      main_c.find(
          "return ((*fc0ecd69_WrapC___const_deref__(clux_env, &(w)))).n;"),
      std::string::npos);
  EXPECT_EQ(main_c.find("WrapC___deref__(&(w)"), std::string::npos);
  /* Call-left member miss: the receiver call is lifted into a temp and
     addressed; the return slot goes through RAII $ret materialization. */
  EXPECT_NE(
      main_c.find("fc0ecd69_Wrap $tmp$0 = fc0ecd69_Wrap_mk(clux_env, w);"),
      std::string::npos);
  EXPECT_NE(main_c.find("int32_t $ret$1 = "
                        "((*fc0ecd69_Wrap___deref__(clux_env, &($tmp$0)))).n;"),
            std::string::npos);
  EXPECT_EQ(main_c.find("::mk("), std::string::npos);
  /* Member hit: the field is on the host, no hook routing for value or
     call-left receivers. */
  EXPECT_NE(main_c.find("return h.n;"), std::string::npos);
  EXPECT_NE(main_c.find("fc0ecd69_Hit $tmp$2 = fc0ecd69_Hit_ik(clux_env, h);"),
            std::string::npos);
  EXPECT_NE(main_c.find("return $tmp$2.n;"), std::string::npos);
  EXPECT_EQ(main_c.find("Hit___deref__(&(h)"), std::string::npos);
  EXPECT_EQ(main_c.find("Hit___deref__(&($tmp$"), std::string::npos);
  /* Hookless miss: check owns the diagnostic, nothing renders. */
  std::string diag = mount_magic_first_diag("t_member_miss_hookless.clux",
                                            R"SRC(struct Plain {
  v: i32;
}
func fp(p: Plain): i32 { return p.missing; }
)SRC");
  EXPECT_NE(diag.find("has no field 'missing'"), std::string::npos)
      << "first diag: " << diag;
}

/* ---- #546 批 5 T5.3：输出期边界零残余断言（delta-spec §6.7 修订） ---- */

/* 全树形态计数器：调用 callee 形态 / 钩子宿主原生二元 / SUBSCRIPT-SLICE
   残余，配正命题的固化调用计数（防空树伪绿——零残余断言必须与"固化
   确实发生"的正命题并存）。 */
struct TreeResidualCounters {
  /* 调用 callee 形态（批 2 零残余面）。 */
  size_t calls;                   /* EXPR_CALL 总数（含管线合成调用） */
  size_t id_callees;              /* callee 为名字叶（固化/普通调用正形态） */
  size_t binary_callees;          /* callee 仍为 EXPR_BINARY（残余面） */
  size_t static_callee_residuals; /* 其中 "::"（静态调用未固化） */
  /* 钩子宿主原生二元残余（批 1 零残余面）；.& 取址包裹与 NE 产物的
     前缀 "!" 是合法 binary，不计入。 */
  size_t native_add; /* EXPR_BINARY symbol "+" */
  size_t native_eq;  /* EXPR_BINARY symbol "==" */
  size_t native_ne;  /* EXPR_BINARY symbol "!=" */
  /* class 宿主 SUBSCRIPT / SLICE 节点残余（批 4 零残余面）。 */
  size_t subscripts; /* EXPR_SUBSCRIPT 总数 */
  size_t slices;     /* EXPR_SLICE 总数 */
  /* 正命题：固化产物调用。callee 为 mount 合成内部 id 叶（fixpoint
     "$f$N"——键→id 映射在 fixpoint 表内，树上只见内部 id）；具体钩子
     键（___add__ 等）由 main.c 文本互证锁定。 */
  size_t synth_callees; /* callee 名字叶文本 "$f$" 前缀 */
};

/* 叶节点文本（location offset 区间）：覆盖 parser 源码区间与 sema
   mount_arena 合成文本双通道；缺失区间返回空串（计数通道永不命中）。 */
static std::string mount_tree_leaf_text(node_t *node) {
  const location_t *loc = node ? node_get_location(node) : NULL;
  if (!loc || !loc->begin.offset || !loc->end.offset ||
      loc->end.offset < loc->begin.offset) {
    return std::string();
  }
  return std::string(loc->begin.offset,
                     (size_t)(loc->end.offset - loc->begin.offset));
}

/* 先序全树遍历：children 兼数组与具名槽（vec 下标即槽位），叶与内部
   节点统一回调。 */
static void
mount_tree_walk(node_t *node, void (*fn)(node_t *, void *), void *ud) {
  if (!node) {
    return;
  }
  fn(node, ud);
  vec_t *kids = node_get_children(node);
  size_t n = kids ? vec_get_size(kids) : 0u;
  for (size_t idx = 0; idx < n; idx++) {
    mount_tree_walk((node_t *)vec_get(kids, idx), fn, ud);
  }
}

/* 形态扫描回调：只计数本节点的 kind/callee/symbol 维度，判型不依赖
   类型表（测试源已设计为钩子宿主独占相应消费点，kind 即残余判据）。 */
static void mount_tree_count_residuals(node_t *node, void *ud) {
  TreeResidualCounters *c = (TreeResidualCounters *)ud;
  switch (node_get_kind(node)) {
  case CLUX_NODE_EXPR_CALL: {
    c->calls++;
    node_t *callee = call_node_get_callee(node);
    if (callee && node_get_kind(callee) == CLUX_NODE_EXPR_BINARY) {
      c->binary_callees++;
      std::string op = mount_tree_leaf_text(binary_node_get_symbol(callee));
      if (op == "::") {
        c->static_callee_residuals++;
      }
    } else if (callee &&
               node_get_kind(callee) == CLUX_NODE_LITERAL_IDENTIFIER) {
      c->id_callees++;
      std::string name = mount_tree_leaf_text(callee);
      if (name.rfind("$f$", 0) == 0) {
        c->synth_callees++;
      }
    }
    break;
  }
  case CLUX_NODE_EXPR_BINARY: {
    std::string op = mount_tree_leaf_text(binary_node_get_symbol(node));
    if (op == "+") {
      c->native_add++;
    } else if (op == "==") {
      c->native_eq++;
    } else if (op == "!=") {
      c->native_ne++;
    }
    break;
  }
  case CLUX_NODE_EXPR_SUBSCRIPT:
    c->subscripts++;
    break;
  case CLUX_NODE_EXPR_SLICE:
    c->slices++;
    break;
  default:
    break;
  }
}

/* scan 回调适配器：从 final 树根做全树先序扫描。 */
static void mount_tree_scan_residuals(node_t *final, void *ud) {
  mount_tree_walk(final, mount_tree_count_residuals, ud);
}

/* 管线探针（树扫版）：mount_magic_main_c 资源协议镜像，在
   pipeline_run 成功后、pipeline_output 之前把 final 树（输出期边界）
   交给 scan 回调（树生命周期仅覆盖本次调用），随后继续 output+cbe
   并返回 main.c 全文——树上断言与文本断言共用同一次管线运行互证。 */
static std::string mount_magic_main_c_scan(const char *case_name,
                                           const char *src,
                                           void (*scan)(node_t *final,
                                                        void *ud),
                                           void *ud) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p = create_parser(a, case_name, src);
  node_t *ast = parser_read_program(a, p);
  std::string out;
  do {
    if (!ast || vec_get_size(parser_get_error(p)) != 0u) {
      ADD_FAILURE() << case_name << ": parse failed";
      break;
    }
    node_t *final = pipeline_run(sema, ast);
    if (!final || clux_context_diag_has_error(ctx)) {
      ADD_FAILURE() << case_name << ": pipeline failed";
      break;
    }
    if (scan) {
      scan(final, ud);
    }
    program_t *program = pipeline_output(sema, final);
    if (!program) {
      ADD_FAILURE() << case_name << ": pipeline_output returned NULL";
      break;
    }
    std::string dir =
        std::string(CLUX_TEST_TMP_DIR) + "/cbe_mount_magic/" + case_name;
    cbe_result_t result;
    if (!cbe_emit_program(program, dir.c_str(), a, &result)) {
      ADD_FAILURE() << case_name << ": cbe failed";
    } else {
      out = read_file((dir + "/src/main.c").c_str());
    }
    cbe_result_destroy(&result);
    delete_program(&program);
  } while (0);
  delete_parser(&p);
  sema_destroy(&sema);
  delete_clux_context(&ctx);
  delete_allocator(&a);
  return out;
}

/* T5.3 断言面 1：输出期树上零 "::" binary callee 残余。`C::method(...)`
   静态调用经批 2 固化后 callee 换方法 id 名字叶（receiver 不前置），
   全树任何 EXPR_CALL 的 callee 位置不得再残留 EXPR_BINARY 形态——
   残留即固化违约，测试承载快速失败。非 callee 位置的 binary（成员
   访问 / 合成 .& 取址）合法存在，不在断言面内。正命题：固化调用
   确实发生（id callee ≥ 1），防零断言空树伪绿；文本互证见下。 */
TEST(CbeMountMagicTest, StaticCallSolidifyTreeZeroResidual) {
  TreeResidualCounters c = {};
  std::string main_c = mount_magic_main_c_scan("t_static_tree_zero.clux",
                                               R"SRC(class C {
  pub v: i32;
  pub func mk(seed: C): C { return seed; }
}
func f(x: C): i32 { return C::mk(x).v; }
)SRC",
                                               mount_tree_scan_residuals,
                                               &c);
  /* 零残余：callee 位置无任何 binary 形态，"::" 特判归零。 */
  EXPECT_EQ(c.binary_callees, 0u);
  EXPECT_EQ(c.static_callee_residuals, 0u);
  /* 正命题：静态调用已固化为合成 id 名字叶 callee 的普通调用。 */
  EXPECT_GE(c.calls, 1u);
  EXPECT_GE(c.id_callees, 1u);
  EXPECT_GE(c.synth_callees, 1u);
  /* 文本互证：源级 "::mk(" 消失，方法提升 id 调用渲出。 */
  EXPECT_EQ(main_c.find("::mk("), std::string::npos);
  EXPECT_NE(main_c.find("C_mk("), std::string::npos);
}

/* T5.3 断言面 2：输出期树上零钩子宿主原生二元残余。__add__/__eq__ 宿主
   的 `a + b`/`a == b`/`a != b` 消费点经批 1 固化为钩子调用（NE 产物外
   包前缀 "!"，是合法 binary 不入断言面），全树 symbol "+"/"=="/"!="
   的 EXPR_BINARY 计数必须归零——测试源已让钩子宿主独占这些运算符的
   全部消费点，kind+symbol 即残余判据。正命题：__add__ 调用 ≥ 1、
   __eq__ 调用 ≥ 2（==/!= 共用）。 */
TEST(CbeMountMagicTest, MagicBinarySolidifyTreeZeroResidual) {
  TreeResidualCounters c = {};
  std::string main_c = mount_magic_main_c_scan("t_magic_tree_zero.clux",
                                               R"SRC(class A {
  v: i32;
  func __add__(self: *const A, o: *const A): i32 { return 0; }
  func __eq__(self: *const A, o: *const A): bool { return true; }
}
func fa(a: A, b: A): i32 { return a + b; }
func fe(a: A, b: A): bool { return a == b; }
func fn(a: A, b: A): bool { return a != b; }
)SRC",
                                               mount_tree_scan_residuals,
                                               &c);
  /* 零残余：钩子宿主的原生二元消费点不残留。 */
  EXPECT_EQ(c.native_add, 0u);
  EXPECT_EQ(c.native_eq, 0u);
  EXPECT_EQ(c.native_ne, 0u);
  /* 正命题：三处消费点全部固化为钩子调用（树上合成 id callee ≥ 3，
     文本锁定具体钩子键——==/!= 共用 __eq__ 各渲一次）。 */
  EXPECT_GE(c.synth_callees, 3u);
  EXPECT_NE(main_c.find("A___add__("), std::string::npos);
  EXPECT_NE(main_c.find("A___eq__("), std::string::npos);
  /* 文本互证：原生渲染消失（固化后残留即无效 C）。 */
  EXPECT_EQ(main_c.find("a + b"), std::string::npos);
  EXPECT_EQ(main_c.find("a == b"), std::string::npos);
  EXPECT_EQ(main_c.find("a != b"), std::string::npos);
}

/* T5.3 断言面 3：输出期树上零 class 宿主 SUBSCRIPT/SLICE 残余。`a[i]`/
   `a[lo:hi]` 经批 4 链族固化整节点替换为 __index__/__slice__ 调用包裹
   （index 的 PTR 返回值在 cbe printer 侧加解引用渲染），全树
   EXPR_SUBSCRIPT / EXPR_SLICE 计数必须归零——测试源中 class 宿主独占
   下标/切片语法，kind 即残余判据。正命题：两只钩子调用各 ≥ 1。 */
TEST(CbeMountMagicTest, SubscriptSliceSolidifyTreeZeroResidual) {
  TreeResidualCounters c = {};
  std::string main_c = mount_magic_main_c_scan("t_idx_slice_tree_zero.clux",
                                               R"SRC(class Idx {
  p: *i32;
  func __index__(self: *const Idx, i: i32): *i32 { return self.p; }
  func __slice__(self: *const Idx, lo: usize, hi: usize): i32 { return 0; }
}
func fi(a: Idx, i: i32): i32 { return a[i]; }
func fs(a: Idx): i32 { return a[1usize:4usize]; }
)SRC",
                                               mount_tree_scan_residuals,
                                               &c);
  /* 零残余：class 宿主的下标/切片节点不残留。 */
  EXPECT_EQ(c.subscripts, 0u);
  EXPECT_EQ(c.slices, 0u);
  /* 正命题：index/slice 消费点已固化为钩子调用（树上合成 id callee
     ≥ 2，文本锁定具体钩子键）。 */
  EXPECT_GE(c.synth_callees, 2u);
  EXPECT_NE(main_c.find("Idx___index__("), std::string::npos);
  EXPECT_NE(main_c.find("Idx___slice__("), std::string::npos);
  /* 文本互证：原生下标/切片渲染消失。 */
  EXPECT_EQ(main_c.find("a[i]"), std::string::npos);
  EXPECT_EQ(main_c.find("a[1usize"), std::string::npos);
}

/* ---- US202612170002 T1.4：cbe extern 三声明渲染白盒单测（管线驱动） ---- */

/* 与 mount_magic 探针同构：clux 源文本 → parse（零错误门禁）→
   pipeline_run（19 层全量）→ pipeline_output → cbe_emit_program。
   成功探针读回 src/main.c 与 src/main.h 全文；任一段失败 ADD_FAILURE
   附首段诊断全文并返回 false。case_name 兼作 parser 文件名与产物
   子目录。资源协议镜像 mount_magic_main_c：ast 被管线消耗、final 归
   sema final arena、program 归 delete_program。 */
static bool extern_emit_files(const char *case_name,
                              const char *src,
                              std::string *main_c,
                              std::string *main_h) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p = create_parser(a, case_name, src);
  node_t *ast = parser_read_program(a, p);
  bool ok = false;
  do {
    if (!ast || vec_get_size(parser_get_error(p)) != 0u) {
      std::string msg = std::string(case_name) + ": parse failed; errors:";
      vec_t *perrs = parser_get_error(p);
      size_t pn = perrs ? vec_get_size(perrs) : 0;
      for (size_t i = 0; i < pn; i++) {
        clux_error_t *e = (clux_error_t *)vec_get(perrs, i);
        msg += "\n  [";
        msg += std::to_string(i);
        msg += "] ";
        msg += e ? error_get_message(e) : "?";
      }
      ADD_FAILURE() << msg;
      break;
    }
    node_t *final = pipeline_run(sema, ast);
    if (!final || clux_context_diag_has_error(ctx)) {
      std::string msg = std::string(case_name) + ": pipeline failed; diags:";
      size_t n = clux_context_diag_count(ctx);
      for (size_t i = 0; i < n; i++) {
        string_t *d = clux_diag_to_string(
            (clux_diag_t *)clux_context_get_diag(ctx, i), a);
        msg += "\n  [";
        msg += std::to_string(i);
        msg += "] ";
        msg += d ? string_get_data(d) : "?";
        delete_string(&d);
      }
      ADD_FAILURE() << msg;
      break;
    }
    program_t *program = pipeline_output(sema, final);
    if (!program) {
      ADD_FAILURE() << case_name << ": pipeline_output returned NULL";
      break;
    }
    std::string dir =
        std::string(CLUX_TEST_TMP_DIR) + "/cbe_extern/" + case_name;
    cbe_result_t result;
    if (!cbe_emit_program(program, dir.c_str(), a, &result)) {
      std::string msg = std::string(case_name) + ": cbe failed; errors:";
      size_t n = result.errors ? vec_get_size(result.errors) : 0;
      for (size_t i = 0; i < n; i++) {
        clux_error_t *e = (clux_error_t *)vec_get(result.errors, i);
        msg += "\n  [";
        msg += std::to_string(i);
        msg += "] ";
        msg += e ? error_get_message(e) : "?";
      }
      ADD_FAILURE() << msg;
    } else {
      *main_c = read_file((dir + "/src/main.c").c_str());
      *main_h = read_file((dir + "/src/main.h").c_str());
      ok = true;
    }
    cbe_result_destroy(&result);
    delete_program(&program);
  } while (0);
  delete_parser(&p);
  sema_destroy(&sema);
  delete_clux_context(&ctx);
  delete_allocator(&a);
  return ok;
}

/* cbe 拒绝探针：parse+pipeline+output 必须全过（拒绝归 cbe 入口趟），
   cbe_emit_program 必须失败且恰 1 条错误、产物路径不落；返回首条
   cbe 错误消息全文供文案断言。意外成功/缺错误时 ADD_FAILURE 并返回
   空串。 */
static std::string extern_cbe_first_error(const char *case_name,
                                          const char *src) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p = create_parser(a, case_name, src);
  node_t *ast = parser_read_program(a, p);
  std::string out;
  do {
    if (!ast || vec_get_size(parser_get_error(p)) != 0u) {
      std::string msg = std::string(case_name) + ": parse failed; errors:";
      vec_t *perrs = parser_get_error(p);
      size_t pn = perrs ? vec_get_size(perrs) : 0;
      for (size_t i = 0; i < pn; i++) {
        clux_error_t *e = (clux_error_t *)vec_get(perrs, i);
        msg += "\n  [";
        msg += std::to_string(i);
        msg += "] ";
        msg += e ? error_get_message(e) : "?";
      }
      ADD_FAILURE() << msg;
      break;
    }
    node_t *final = pipeline_run(sema, ast);
    if (!final || clux_context_diag_has_error(ctx)) {
      std::string msg = std::string(case_name) + ": pipeline failed; diags:";
      size_t n = clux_context_diag_count(ctx);
      for (size_t i = 0; i < n; i++) {
        string_t *d = clux_diag_to_string(
            (clux_diag_t *)clux_context_get_diag(ctx, i), a);
        msg += "\n  [";
        msg += std::to_string(i);
        msg += "] ";
        msg += d ? string_get_data(d) : "?";
        delete_string(&d);
      }
      ADD_FAILURE() << msg;
      break;
    }
    program_t *program = pipeline_output(sema, final);
    if (!program) {
      ADD_FAILURE() << case_name << ": pipeline_output returned NULL";
      break;
    }
    std::string dir =
        std::string(CLUX_TEST_TMP_DIR) + "/cbe_extern/" + case_name;
    cbe_result_t result;
    if (cbe_emit_program(program, dir.c_str(), a, &result)) {
      ADD_FAILURE() << case_name << ": cbe unexpectedly succeeded";
      cbe_result_destroy(&result);
    } else {
      size_t n = result.errors ? vec_get_size(result.errors) : 0;
      if (n == 0u) {
        ADD_FAILURE() << case_name << ": cbe failed without error";
      } else {
        clux_error_t *e = (clux_error_t *)vec_get(result.errors, 0);
        out = e ? error_get_message(e) : "?";
        EXPECT_EQ(n, 1u);                  /* 恰 1 条：单一拒绝归因 */
        EXPECT_EQ(result.c_path, nullptr); /* 产物路径不落 */
        EXPECT_EQ(result.h_path, nullptr);
      }
      cbe_result_destroy(&result);
    }
    delete_program(&program);
  } while (0);
  delete_parser(&p);
  sema_destroy(&sema);
  delete_clux_context(&ctx);
  delete_allocator(&a);
  return out;
}

/* 共享黄金源：FFI extern 三声明非导出形态 + main 消费 printf（普通
   extern 放行对照——无 export 的三声明 emit 全链成功零错误）。
   US202612170002 T2.3：T2.2 给 extern cfunc 登记真实 FUNC 签名后，
   检查层已能求值调用结果，printf 返回 i32 非空值丢弃须显式
   `_ = ...`（STMT_DISCARD，cbe 渲染 (void)(...)）。
   raw string 内含反斜杠续行会被预处理器拼接破坏，故不用宏而走函数。 */
static const char *cbe_extern_golden_src(void) {
  return R"SRC(extern lib libc from "*";
extern cfunc libc::printf(fmt: str, ...): i32;
extern var libc::sample_global: i32;
export func main(args: []str): i32 {
  _ = printf("hello from extern cfunc\n");
  return 0;
}
)SRC";
}

/* 1. 三声明渲染 golden：.c 含 printf 原型（str 形参渲 const char *、
   尾孤立 ... 渲 variadic）与 sample_global 声明，源序不倒；.h 不含
   这两个 extern（非 .h 实体，声明方 .c 自包含）。同时固化为普通
   extern 放行对照（无 export 三声明不误伤，全链零错误）。 */
TEST(CbeExternTest, ThreeDeclsProtoGolden) {
  std::string main_c;
  std::string main_h;
  ASSERT_TRUE(extern_emit_files(
      "t_extern_golden.clux", cbe_extern_golden_src(), &main_c, &main_h));
  size_t proto = main_c.find("extern int32_t printf(const char *fmt, ...);\n");
  EXPECT_NE(proto, std::string::npos);
  size_t var_decl = main_c.find("extern int32_t sample_global;\n");
  EXPECT_NE(var_decl, std::string::npos);
  /* 源序：cfunc 原型先于 var 声明。 */
  EXPECT_LT(proto, var_decl);
  /* 调用点消费外部符号（声明先于使用点；`_ =` 丢弃渲染 (void)(...)）。 */
  EXPECT_NE(main_c.find("\"hello from extern cfunc\\n\""), std::string::npos);
  EXPECT_NE(main_c.find("(void)(printf(\"hello from extern cfunc\\n\"));"),
            std::string::npos);
  /* .h 不含 extern 原型/声明（非 .h 实体）。 */
  EXPECT_EQ(main_h.find("extern int32_t printf"), std::string::npos);
  EXPECT_EQ(main_h.find("extern int32_t sample_global"), std::string::npos);
}

/* 2. extern lib 零渲染：lib 装载是 clux 侧语义，C 输出零足迹——产物
   无 "libc" 字样、无 dlopen 类文本。 */
TEST(CbeExternTest, ExternLibZeroFootprint) {
  std::string main_c;
  std::string main_h;
  ASSERT_TRUE(extern_emit_files("t_extern_lib_only.clux",
                                R"SRC(extern lib libc from "*";
export func main(args: []str): i32 { return 0; }
)SRC",
                                &main_c,
                                &main_h));
  EXPECT_EQ(main_c.find("libc"), std::string::npos);
  EXPECT_EQ(main_c.find("dlopen"), std::string::npos);
  EXPECT_EQ(main_h.find("libc"), std::string::npos);
  EXPECT_EQ(main_h.find("dlopen"), std::string::npos);
}

/* 3. 顶层 export extern cfunc 拒绝（delta-spec §5.27 规则 8）：port 包
   形态无 C 侧对应物，入口趟显式拒绝（getter 非 NULL 即终判）。 */
TEST(CbeExternTest, ExportExternCfuncRejected) {
  std::string err = extern_cbe_first_error("t_extern_exp_cfunc.clux",
                                           R"SRC(extern lib libc from "*";
export extern cfunc libc::printf(fmt: str, ...): i32;
export func main(args: []str): i32 { return 0; }
)SRC");
  EXPECT_NE(err.find("export extern declarations are not supported by the "
                     "C backend"),
            std::string::npos);
}

/* 4. 顶层 export extern var 拒绝：同文案（规则 8 同一条）。 */
TEST(CbeExternTest, ExportExternVarRejected) {
  std::string err = extern_cbe_first_error("t_extern_exp_var.clux",
                                           R"SRC(extern lib libc from "*";
extern cfunc libc::printf(fmt: str, ...): i32;
export extern var libc::sample_global: i32;
export func main(args: []str): i32 { return 0; }
)SRC");
  EXPECT_NE(err.find("export extern declarations are not supported by the "
                     "C backend"),
            std::string::npos);
}

/* 5. 块内 extern 拒绝（T1.1 定夺）：parser 允许块内声明，C 后端只做
   模块级渲染，块内形态（深度 ≥2）显式拒绝。（声明不消费，sema 不
   报 undefined name，拒绝归 cbe va_walk。） */
TEST(CbeExternTest, BlockExternRejected) {
  std::string err = extern_cbe_first_error("t_extern_block.clux",
                                           R"SRC(extern lib libc from "*";
export func main(args: []str): i32 {
  extern cfunc libc::printf(fmt: str, ...): i32;
  return 0;
}
)SRC");
  EXPECT_NE(err.find("extern declarations are only supported at module "
                     "scope in the C backend"),
            std::string::npos);
}

/* 6. 块内 export extern：export 文案优先（更精确归因）——va_walk 深度
   判定前先查 export getter。 */
TEST(CbeExternTest, BlockExportExternPrefersExportMessage) {
  std::string err =
      extern_cbe_first_error("t_extern_block_export.clux",
                             R"SRC(export func main(args: []str): i32 {
  export extern cfunc libc::printf(fmt: str, ...): i32;
  return 0;
}
)SRC");
  EXPECT_NE(err.find("export extern declarations are not supported by the "
                     "C backend"),
            std::string::npos);
}

/* 7. include 链断言：产物 include 只有自 .h + runtime/cluxrt.h，零标准
   库 IO 头（FFI 边界不引入 <stdio.h> 等）；.h 只含系统 stdbool/
   stddef/stdint。原型形态固化：extern int32_t printf(const char
   *fmt, ...); 不依赖任何系统头的精确文本。 */
TEST(CbeExternTest, IncludeChainNoIoHeaders) {
  std::string main_c;
  std::string main_h;
  ASSERT_TRUE(extern_emit_files(
      "t_extern_includes.clux", cbe_extern_golden_src(), &main_c, &main_h));
  /* .c：恰 2 条 include，精确文本。 */
  EXPECT_NE(main_c.find("#include \"src/main.h\"\n"), std::string::npos);
  EXPECT_NE(main_c.find("#include \"runtime/cluxrt.h\"\n"), std::string::npos);
  size_t include_count = 0;
  for (size_t pos = 0;
       (pos = main_c.find("#include", pos)) != std::string::npos;
       pos++) {
    include_count++;
  }
  EXPECT_EQ(include_count, 2u);
  /* 零系统 IO 头（文本级全扫描）。 */
  EXPECT_EQ(main_c.find("<stdio"), std::string::npos);
  EXPECT_EQ(main_c.find("<stdlib"), std::string::npos);
  EXPECT_EQ(main_c.find("<string"), std::string::npos);
  EXPECT_EQ(main_c.find("<math"), std::string::npos);
  /* .h：系统三件套固定，同样零 IO 头。 */
  EXPECT_NE(main_h.find("#include <stdbool.h>\n"), std::string::npos);
  EXPECT_NE(main_h.find("#include <stddef.h>\n"), std::string::npos);
  EXPECT_NE(main_h.find("#include <stdint.h>\n"), std::string::npos);
  EXPECT_EQ(main_h.find("<stdio"), std::string::npos);
  EXPECT_EQ(main_h.find("<stdlib"), std::string::npos);
  EXPECT_EQ(main_h.find("<string"), std::string::npos);
  EXPECT_EQ(main_h.find("<math"), std::string::npos);
}

/* 8. 丢弃语句渲染 golden（US202612170002 T2.3）：`_ = printf(...)` 经
   sema 输出期转写为 STMT_DISCARD，cbe 渲染 (void)(...)——同时锚定
   variadic 调用点超额实参直透 C 调用文本。 */
TEST(CbeExternTest, DiscardStmtRendersVoidCastGolden) {
  std::string main_c;
  std::string main_h;
  ASSERT_TRUE(extern_emit_files("t_extern_discard.clux",
                                R"SRC(extern lib libc from "*";
extern cfunc libc::printf(fmt: str, ...): i32;
export func main(args: []str): i32 {
  _ = printf("x", 1, 2);
  return 0;
}
)SRC",
                                &main_c,
                                &main_h));
  EXPECT_NE(main_c.find("(void)(printf(\"x\", 1, 2));"), std::string::npos)
      << "discard statement must render as a (void) cast around the call";
}

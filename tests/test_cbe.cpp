/* cbe 端到端单测（US202612100001 M1-2/M1-4/M1-5/M1-6）。覆盖：
   - 入参防御：prog/output_dir/allocator/result 任一 NULL 拒绝；
   - transform trivial 白名单错误面：顶层 STMT_VAR、复合类型（?T
     类型标注 / binary-as 右子）、体内 defer、未收录运算符、缺
     module_hash——均走统一错误通道"构造 X 尚不支持 C 后端输出"
     （恰 1 条，含构造名），产物路径保持 NULL；
   - printer trivial golden：helper（非 export → static 前置声明）+
     main（export → .h 原型）双函数逐字节断言；最小加括号/as 转型/
     嵌套一元防黏连、*T 指针、else-if 链、while/break/continue；多标量
     签名（str 返回类型星号贴名）；
   - cbe_result_destroy：errors 元素 + vec + 路径字段全释放
     （容器不持有元素：vec_erase 后逐个 delete_error）；
   - naming.c 白盒（M1-5，D3 规则 1/2）。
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
#include "parser/node_call.h"
#include "parser/node_func_decl.h"
#include "parser/node_func_param.h"
#include "parser/node_group.h"
#include "parser/node_stmt_expr.h"
#include "parser/node_stmt_func.h"
#include "parser/node_stmt_if.h"
#include "parser/node_stmt_return.h"
#include "parser/node_stmt_var.h"
#include "parser/node_stmt_while.h"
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
  EXPECT_NE(strstr(error_get_message(error), "尚不支持 C 后端输出"), nullptr);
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
TEST(CbeEmitTest, TopLevelVarIsUnsupported) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");
  node_add_child(program_get_decls(program),
                 make_stmt_var(a, "g", "i32", make_num(a, "1")));
  cbe_result_t result;
  EXPECT_FALSE(cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_m1_errors", a, &result));
  expect_single_unsupported_error(&result, "变量定义语句");
  delete_program(&program);
  delete_allocator(&a);
}

/* M1-2 形态对照固化：?T 前缀复合类型识别后显式拒绝（?T/[N]T/const
   等复用 EXPR_BINARY 前缀形态，仅 *T 放行，golden 见 ParensAndChain）。 */
TEST(CbeEmitTest, CompositeTypeRejected) {
  allocator_t *a = create_allocator(malloc, free);
  const char *dir = CLUX_TEST_TMP_DIR "/cbe_m1_errors";
  /* 形态一：局部 var 的类型标注为 ?T。 */
  {
    program_t *program = make_program(a, "m3f9a2c1d");
    node_add_child(
        program_get_decls(program),
        make_stmt_func(
            a,
            "main",
            nullptr,
            make_ident(a, "i32"),
            make_block(a,
                       make_stmt_var_of_type(
                           a,
                           "t",
                           make_binary(a, "?", nullptr, make_ident(a, "i32")),
                           make_num(a, "5")),
                       nullptr),
            true));
    cbe_result_t result;
    EXPECT_FALSE(cbe_emit_program(program, dir, a, &result));
    expect_single_unsupported_error(&result, "复合类型");
    delete_program(&program);
  }
  /* 形态二：binary-as 转型目标为 ?T（右子走 tr_type 同一白名单）。 */
  {
    program_t *program = make_program(a, "m3f9a2c1d");
    node_add_child(
        program_get_decls(program),
        make_stmt_func(
            a,
            "main",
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
                        make_binary(a, "?", nullptr, make_ident(a, "i32")))),
                nullptr),
            true));
    cbe_result_t result;
    EXPECT_FALSE(cbe_emit_program(program, dir, a, &result));
    expect_single_unsupported_error(&result, "复合类型");
    delete_program(&program);
  }
  delete_allocator(&a);
}

/* 体内未覆盖语句：defer 显式拒绝（含构造名，禁静默兜底原文输出）。 */
TEST(CbeEmitTest, DeferInBodyUnsupported) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");
  node_add_child(
      program_get_decls(program),
      make_stmt_func(
          a,
          "main",
          nullptr,
          make_ident(a, "i32"),
          make_block(a, create_node(a, CLUX_NODE_STMT_DEFER), nullptr),
          true));
  cbe_result_t result;
  EXPECT_FALSE(cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_m1_errors", a, &result));
  expect_single_unsupported_error(&result, "defer 语句");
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
          "main",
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
  expect_single_unsupported_error(&result, "运算符 '**'");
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
  expect_single_unsupported_error(&result,
                                  "未锚定模块的函数（module_hash 缺失）");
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

  /* export func main(): i32 */
  node_t *call_15 = make_call(a, "helper");
  call_node_add_arg(call_15, make_num(a, "1'5"));
  node_t *call_r = make_call(a, "helper");
  call_node_add_arg(call_r, make_ident(a, "r"));
  node_t *if_go = create_stmt_if_node(a);
  stmt_if_node_set_condition(
      if_go, make_binary(a, "==", make_ident(a, "s"), make_ident(a, "t")));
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
  node_t *main_fn =
      make_stmt_func(a, "main", nullptr, make_ident(a, "i32"), body, true);

  node_add_child(program_get_decls(program), helper);
  node_add_child(program_get_decls(program), main_fn);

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
            R"CBE(#include "main.h"

/* 非 export 函数前置声明（产物侧合成，不进 parser）。 */
static int32_t m3f9a2c1d_helper(int32_t x);
static int32_t m3f9a2c1d_helper(int32_t x) {
  return x + 1;
}

int32_t m3f9a2c1d_main(void) {
  int32_t r = m3f9a2c1d_helper(15);
  const char *s = "hi";
  const char *t = "go";
  if (s == t) {
    r = m3f9a2c1d_helper(r);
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

int32_t m3f9a2c1d_main(void);

#endif /* _MAIN_H */
)CBE");
  cbe_result_destroy(&result);
  delete_program(&program);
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
      make_stmt_func(a, "main", nullptr, make_ident(a, "i32"), body, true));

  cbe_result_t result;
  ASSERT_TRUE(cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_m1_parens", a, &result));
  ASSERT_NE(result.c_path, nullptr);
  ASSERT_NE(result.h_path, nullptr);
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m1_parens/src/main.c"),
            R"CBE(#include "main.h"
int32_t m3f9a2c1d_main(void) {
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

int32_t m3f9a2c1d_main(void);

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
            R"CBE(#include "main.h"
const char *m3f9a2c1d_conv(int64_t x, double y, bool z) {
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

const char *m3f9a2c1d_conv(int64_t x, double y, bool z);

#endif /* _MAIN_H */
)CBE");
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
            R"CBE(#include "main.h"

/* 非 export 函数前置声明（产物侧合成，不进 parser）。 */
static clux_slice_str m3f9a2c1d_words(clux_slice_str w);
clux_slice_i32 m3f9a2c1d_take(clux_slice_i32 v, clux_slice_str t) {
  clux_slice_i32 s = v;
  m3f9a2c1d_words(t);
  return s;
}

static clux_slice_str m3f9a2c1d_words(clux_slice_str w) {
  return w;
}

clux_slice_clux_slice_i32 m3f9a2c1d_nest(clux_slice_clux_slice_i32 m) {
  return m;
}
)CBE");
  EXPECT_EQ(read_file(CLUX_TEST_TMP_DIR "/cbe_m2_slice/src/main.h"),
            R"CBE(#ifndef _MAIN_H
#define _MAIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct clux_slice_i32 {
  const int32_t *ptr;
  size_t len;
} clux_slice_i32;

typedef struct clux_slice_str {
  const char *ptr;
  size_t len;
} clux_slice_str;

typedef struct clux_slice_clux_slice_i32 {
  const clux_slice_i32 *ptr;
  size_t len;
} clux_slice_clux_slice_i32;

clux_slice_i32 m3f9a2c1d_take(clux_slice_i32 v, clux_slice_str t);
clux_slice_clux_slice_i32 m3f9a2c1d_nest(clux_slice_clux_slice_i32 m);

#endif /* _MAIN_H */
)CBE");
  cbe_result_destroy(&result);
  delete_program(&program);
  delete_allocator(&a);
}

/* [N]T 定长数组（左子为长度）：transform 显式拒绝（M2-2 收敛前
   不静默放行）。symbol 文本取 "[2]"（长度居中形态）覆盖结构匹配。 */
TEST(CbeEmitTest, FixedLengthArrayTypeRejected) {
  allocator_t *a = create_allocator(malloc, free);
  program_t *program = make_program(a, "m3f9a2c1d");
  node_add_child(
      program_get_decls(program),
      make_stmt_func(
          a,
          "main",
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
  EXPECT_FALSE(cbe_emit_program(
      program, CLUX_TEST_TMP_DIR "/cbe_m1_errors", a, &result));
  expect_single_unsupported_error(&result, "定长数组类型");
  delete_program(&program);
  delete_allocator(&a);
}

/* slice 元素白名单收口（printer 侧）：transform 放行后 mangle 通道
   显式报错——用户类型元素、指针元素各一条（M2-2 收敛）。 */
TEST(CbeEmitTest, SliceElementWhitelistRejected) {
  allocator_t *a = create_allocator(malloc, free);
  const char *dir = CLUX_TEST_TMP_DIR "/cbe_m1_errors";
  /* 形态一：[]Point（用户类型元素）。 */
  {
    program_t *program = make_program(a, "m3f9a2c1d");
    node_t *params = create_func_params_node(a);
    func_params_node_add_param(
        params,
        make_param_of_type(
            a, "v", make_binary(a, "[]", nullptr, make_ident(a, "Point"))));
    node_add_child(
        program_get_decls(program),
        make_stmt_func(
            a, "take", params, nullptr, make_block(a, nullptr), true));
    cbe_result_t result;
    EXPECT_FALSE(cbe_emit_program(program, dir, a, &result));
    expect_single_unsupported_error(&result, "非内置标量的 slice 元素类型");
    delete_program(&program);
  }
  /* 形态二：[]*i32（指针元素，复合形态）。 */
  {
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
        make_stmt_func(
            a, "take", params, nullptr, make_block(a, nullptr), true));
    cbe_result_t result;
    EXPECT_FALSE(cbe_emit_program(program, dir, a, &result));
    expect_single_unsupported_error(&result, "slice 元素复合类型");
    delete_program(&program);
  }
  delete_allocator(&a);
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

/* 消解表销毁防御：NULL ctx 与零化 ctx 安全（naming 自身不留状态）。 */
TEST(CbeNamingTest, TableDestroyIsSafe) {
  cbe_naming_table_destroy(nullptr);
  cbe_ctx_t empty = {};
  cbe_naming_table_destroy(&empty);
  SUCCEED();
}

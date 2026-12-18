#include <gtest/gtest.h>
#include "core/allocator.h"
#include "core/json.h"
#include "core/program.h"
#include "core/vec.h"
#include "engine/context.h"
#include "engine/diag.h"
#include "engine/type.h"
#include "parser/node.h"
#include "parser/node_generic_param.h"
#include "parser/parser.h"
#include "parser/program.h"
#include "parser/unparse.h"
#include "sema/pipeline.h"
#include "sema/sema.h"
#include "sema/sema_internal.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* §8.8 P7 类型环境 + 名字解析：函数体内自由名字解析、类型位置求值、
   内建遮蔽与局部判重；诊断全收集不 fast-fail。
   §8.7 P11 泛型实例体 walk 期物化：物化体与原树同过 check pass，
   定义体错误在错误实参组合上暴露；检查失败 emit 返回 NULL。 */

static node_t *parse_clux(allocator_t *a, parser_t **p, const char *src) {
  *p = create_parser(a, "test.clux", src);
  return parser_read_program(a, *p);
}

/* 走一遍 walk 并断言 ERROR 级诊断恰为 count 条；返回 ctx 供消息断言。
   idx 号诊断的渲染文本包含 expected 子串（idx<0 跳过消息断言）。 */
static void expect_diag_count(clux_context_t *ctx,
                              size_t count,
                              int idx,
                              const char *expected) {
  for (size_t dbg = 0; dbg < clux_context_diag_count(ctx); dbg++) {
    string_t *dbg_text =
        clux_diag_to_string((clux_diag_t *)clux_context_get_diag(ctx, dbg),
                            clux_context_get_allocator(ctx));
    if (dbg_text) {
      printf("[dbg] %s\n", string_get_data(dbg_text));
      delete_string(&dbg_text);
    }
  }
  ASSERT_EQ(clux_context_diag_count(ctx), count);
  if (idx >= 0 && (size_t)idx < count) {
    const clux_diag_t *diag = clux_context_get_diag(ctx, (size_t)idx);
    ASSERT_NE(diag, nullptr);
    allocator_t *a = clux_context_get_allocator(ctx);
    string_t *text = clux_diag_to_string((clux_diag_t *)diag, a);
    ASSERT_NE(text, nullptr);
    EXPECT_NE(strstr(string_get_data(text), expected), nullptr);
    delete_string(&text);
  }
}

/* 函数体内自由名字：未声明标识符恰报一次 "undefined name"。 */
TEST(SemaCheckTest, UndefinedNameIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(): void {\n"
                           "  var a = missing;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "undefined name 'missing'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 多错误全收集：两个函数各一个未声明名字，一次 walk 产出两条互不掩盖。 */
TEST(SemaCheckTest, MultipleErrorsAreAllCollected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(): void {\n"
                           "  var a = missing1;\n"
                           "}\n"
                           "func g(): void {\n"
                           "  var b = missing2;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  ASSERT_EQ(clux_context_diag_count(ctx), 2u);
  expect_diag_count(ctx, 2u, 0, "undefined name 'missing1'");
  expect_diag_count(ctx, 2u, 1, "undefined name 'missing2'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 类型位置求值：局部 var 的标注类型未声明 → "undeclared type"。 */
TEST(SemaCheckTest, LocalVarUndeclaredTypeIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(): void {\n"
                           "  var v: Nope = 1;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "undeclared type 'Nope'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 形参类型位置同样求值：未声明类型报一次。 */
TEST(SemaCheckTest, ParamUndeclaredTypeIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a, &p, "func f(x: Nope): void {\n}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  /* T12 新形态：形参类型在 语义期 声明安装（exec-1）期解析，消息为
     engine 侧 undeclared identifier（不再走 check 层 undeclared type）。 */
  expect_diag_count(ctx, 1u, 0, "use of undeclared identifier 'Nope'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 内建类型遮蔽：以 i32 作值名 → "cannot shadow builtin type"。 */
TEST(SemaCheckTest, BuiltinTypeShadowingIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a, &p, "var i32: i32 = 1;\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "cannot shadow builtin type 'i32'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 局部判重：同一函数内两个同名 var → 恰一次 "duplicate declaration"。 */
TEST(SemaCheckTest, LocalDuplicateVarIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(): void {\n"
                           "  var x: i32 = 1;\n"
                           "  var x: i32 = 2;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "duplicate declaration 'x'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 合法富程序零诊断：模块级 var/type/struct/union/enum + 函数前向调用 +
   构造/enum 成员/defer/foreach 全链路名字可解析。 */
TEST(SemaCheckTest, CleanRichProgramHasNoDiag) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "var limit: i32 = 10;\n"
                           "type Alias = i32;\n"
                           "struct S { a: i32; }\n"
                           "union U { a: i32; b: f32; }\n"
                           "enum E: u8 { A = 0, B = 1 }\n"
                           "func main(): void {\n"
                           "  forward();\n"
                           "  var s = .S{ .a = 1 };\n"
                           "  var e = E::A;\n"
                           "  var t: Alias = 2;\n"
                           "  defer { var d: i32 = limit; }\n"
                           "  foreach (var v of limit) { var w: i32 = v; }\n"
                           "}\n"
                           "func forward(): void {\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_FALSE(sema_has_error(sema));
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 防假阳性回归：函数内局部类型别名（type Foo = i32）急切求值注册后，
   后续 var 标注引用 Foo 可解析，零诊断。 */
TEST(SemaCheckTest, LocalTypeAliasResolves) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "export func f(): void {\n"
                           "  type Foo = i32;\n"
                           "  var x: Foo = 1;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_FALSE(sema_has_error(sema));
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* ---- §8.8 P8：表达式 shadow 推断 + 调用签名交验 + 类型结果表 ---- */

/* 先序递归收集至多 max 个指定 kind 的节点（类型结果表断言用定位器）。 */
static size_t
collect_of_kind(node_t *node, node_kind_t kind, node_t **out, size_t max) {
  if (!node || !max) {
    return 0;
  }
  size_t filled = 0;
  if (node_get_kind(node) == kind) {
    out[filled++] = node;
  }
  vec_t *children = node_get_children(node);
  for (size_t idx = 0; idx < vec_get_size(children) && filled < max; idx++) {
    filled += collect_of_kind(
        (node_t *)vec_get(children, idx), kind, out + filled, max - filled);
  }
  return filled;
}

/* 合法推断程序零诊断：字面量各族 + 算术/比较演算 + 跨函数调用签名交验
   + 闭包定义定型与调用，全链路 shadow 推断不产诊断。 */
TEST(SemaCheckTest, CleanInferenceProgramHasNoDiag) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func add(a: i32, b: i32): i32 {\n"
                           "  return a + b;\n"
                           "}\n"
                           "func main(): void {\n"
                           "  var x = 1 + 2;\n"
                           "  var y = add(x, 3);\n"
                           "  var f = 1.0f32;\n"
                           "  var s = \"hello\";\n"
                           "  var t = true;\n"
                           "  var h = x > 1;\n"
                           "  var g = func(v: i32): i32 {\n"
                           "    return v;\n"
                           "  };\n"
                           "  var z = g(y);\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_FALSE(sema_has_error(sema));
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 调用点签名交验——个数错：实参数与形参数不符，消息与引擎 invoke 一致。 */
TEST(SemaCheckTest, CallArityMismatchIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(x: i32): void {\n"
                           "  return;\n"
                           "}\n"
                           "func main(): void {\n"
                           "  f(1, 2);\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "function expects 1 argument, got 2");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 调用点签名交验——类型错：实参类型与形参不符，下标从 0 计，消息与
   引擎 invoke 一致（浮点后缀由语法层强制，故用 1.0f64 构造异型实参）。 */
TEST(SemaCheckTest, CallArgTypeMismatchIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(x: i32): void {\n"
                           "  return;\n"
                           "}\n"
                           "func main(): void {\n"
                           "  f(1.0f64);\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(
      ctx, 1u, 0, "function argument 0 requires type 'i32', got 'f64'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 类型结果表（§8.5 第一版）：STMT_VAR 锚点标注优先、推断兜底——
   var x = 1 + 2 推断 i32；var y = 1.0f32 推断 f32；var z: f64 = 1.0f64
   标注 f64（P9：标注与初值走 safe_cast 兼容判定，i32 到 f64 的
   裸整数字面量被拒——与运行期 var 初始化同通道）。 */
TEST(SemaCheckTest, VarTypesAreRecorded) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func main(): void {\n"
                           "  var x = 1 + 2;\n"
                           "  var y = 1.0f32;\n"
                           "  var z: f64 = 1.0f64;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  /* T12 新形态：类型结果表按语义期固化树节点指针记录（delta-design
     2.2/2.11——closure/lift 消费同一棵树），desugar 起归一期整树克隆后指针不再
     命中；断言驱动改跑语义期（run_upto 1），在固化树上收集锚点。 */
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  node_t *vars[3];
  node_t *final_tree = pipeline_onion_run(sema, ast, "typecheck");
  ASSERT_NE(final_tree, nullptr);
  ASSERT_EQ(collect_of_kind(final_tree, CLUX_NODE_STMT_VAR, vars, 3), 3u);
  clux_type_t *x_type = sema_get_node_type(sema, vars[0]);
  ASSERT_NE(x_type, nullptr);
  EXPECT_STREQ(clux_type_get_name(x_type), "i32");
  clux_type_t *y_type = sema_get_node_type(sema, vars[1]);
  clux_type_t *z_type = sema_get_node_type(sema, vars[2]);
  ASSERT_NE(y_type, nullptr);
  EXPECT_STREQ(clux_type_get_name(y_type), "f32");
  ASSERT_NE(z_type, nullptr);
  EXPECT_STREQ(clux_type_get_name(z_type), "f64");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* ---- §8.8 P9：语句级检查（初始化/赋值兼容 + 条件 bool + return 匹配 +
   构造完备性），负正测对照，消息与 exec 运行期逐字一致 ---- */

/* 负测：var 初始化窄化——var x: i8 = 300 的 i32 字面量窄化到 i8 被拒
   （与运行期 var 初始化的 safe_cast 同通道同消息）。 */
TEST(SemaCheckTest, VarInitNarrowingIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func main(): void {\n"
                           "  var x: i8 = 300;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(
      ctx, 1u, 0, "cannot safely cast 'i32' to 'i8': narrowing conversion");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 负测：赋值不兼容——x = 1.0f64 对 i32 目标被拒。 */
TEST(SemaCheckTest, AssignIncompatibleIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func main(): void {\n"
                           "  var x: i32 = 1;\n"
                           "  x = 1.0f64;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "cannot safely cast 'f64' to 'i32'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 负测：if/while/for 条件非 bool（整数条件），消息逐字对齐 exec。
   条件必须带圆括号（if/while/for 同一语法规范）。 */
TEST(SemaCheckTest, NonBoolConditionsAreReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func main(): void {\n"
                           "  if (1) { }\n"
                           "  while (2) { }\n"
                           "  for (var i = 0; 3; ) { }\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 3u, 0, "if condition must be 'bool', got 'i32'");
  expect_diag_count(ctx, 3u, 1, "while condition must be 'bool', got 'i32'");
  expect_diag_count(ctx, 3u, 2, "for condition must be 'bool', got 'i32'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 负测：三元条件非 bool——消息对齐 exec 的 '?:' 不支持报错。 */
TEST(SemaCheckTest, TernaryConditionMustBeBool) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func main(): void {\n"
                           "  var x = 1 ? 2 : 3;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "type 'i32' does not support operator '?:'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 负测：return 值与签名返回类型不匹配（窄化），与帧边界运行期 cast
   同通道同消息。 */
TEST(SemaCheckTest, ReturnMismatchIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(): i8 {\n"
                           "  return 300;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(
      ctx, 1u, 0, "cannot safely cast 'i32' to 'i8': narrowing conversion");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 负测：构造完备性——缺字段 / 字段值类型不匹配，消息对齐 exec 构造。 */
TEST(SemaCheckTest, ConstructionIssuesAreReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "struct P { a: i32; b: i32; }\n"
                           "func main(): void {\n"
                           "  var s = .P{ .a = 1 };\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "missing field 'b' in construction of 'P'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

TEST(SemaCheckTest, ConstructionFieldTypeMismatchIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "struct S { a: i32; }\n"
                           "func main(): void {\n"
                           "  var s = .S{ .a = 1.0f64 };\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "cannot safely cast 'f64' to 'i32'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 正测：P9 全链路合法程序零诊断——var 宽化放行（i32→i64）、bool 条件
   （if/while/for/三元）、return 匹配（含宽化）、构造完备且字段类型
   匹配、赋值兼容。 */
TEST(SemaCheckTest, P9CompatibleProgramHasNoDiag) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "struct S { a: i32; b: f64; }\n"
                           "func wide(): i64 {\n"
                           "  return 1;\n"
                           "}\n"
                           "func main(): void {\n"
                           "  var w: i64 = 1;\n"
                           "  w = 2;\n"
                           "  if (true) { }\n"
                           "  while (false) { }\n"
                           "  for (var i = 0; i < 3; i = i + 1) { }\n"
                           "  var t = true ? 1 : 2;\n"
                           "  var s = .S{ .a = 1, .b = 2.0f64 };\n"
                           "  var r = wide();\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_FALSE(sema_has_error(sema));
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* ---- §8.8 P10：DFA 确定性赋值（§8.6）+ 模块级 var 类型表回填（§8.5）
   + member_call 静态推断（正负测对照）---- */

/* DFA 负测：= undefined 登记"未赋"（初值 AST 形态通道），定义后读取即报
   静态消息（与运行期 TDZ 消息分离，§8.6）。 */
TEST(SemaCheckTest, UseBeforeAssignmentIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(): void {\n"
                           "  var x: i32 = undefined;\n"
                           "  var y = x;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "use before assignment 'x'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* DFA 正测：读取前有显式赋值（赋值目标先置位再消费）零诊断。 */
TEST(SemaCheckTest, AssignmentBeforeUseHasNoDiag) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "export func f(): void {\n"
                           "  var x: i32 = undefined;\n"
                           "  x = 1;\n"
                           "  var y = x;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* DFA 合流保守：if 无 else 时 then 臂赋值不提升（else 路径可能漏赋）。 */
TEST(SemaCheckTest, IfSingleArmAssignDoesNotPromote) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(c: bool): void {\n"
                           "  var x: i32 = undefined;\n"
                           "  if (c) { x = 1; }\n"
                           "  var y = x;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "use before assignment 'x'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* DFA 合流正测：两臂都赋值，合流后视为已赋（未赋集合取并集的补）。 */
TEST(SemaCheckTest, IfBothArmsAssignPromotes) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "export func f(c: bool): void {\n"
                           "  var x: i32 = undefined;\n"
                           "  if (c) { x = 1; } else { x = 2; }\n"
                           "  var y = x;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* DFA 循环保守：while 体可能零次执行，体内赋值出口不提升。 */
TEST(SemaCheckTest, WhileBodyAssignDoesNotPromote) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(c: bool): void {\n"
                           "  var x: i32 = undefined;\n"
                           "  while (c) { x = 1; }\n"
                           "  var y = x;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "use before assignment 'x'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* DFA 捕获消费点：捕获即拷贝，捕获点即消费点——defer 捕获未赋外层
   变量在捕获处报（帧换栈之前按外层条目检查）。 */
TEST(SemaCheckTest, CaptureConsumesUnassignedOuterVar) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(): void {\n"
                           "  var x: i32 = undefined;\n"
                           "  defer |x| { var t = 1; }\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "use before assignment 'x'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §8.5 模块级 var 值检查循环：register 只登记占位，值循环演算并回填
   STMT_VAR 锚点类型（渲染器消费通道）。 */
TEST(SemaCheckTest, ModuleVarTypeIsRecorded) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "var a = 1;\n"
                           "var b = \"hi\";\n");
  ASSERT_NE(ast, nullptr);
  /* T12 新形态：类型结果表按语义期固化树节点指针记录（delta-design
     2.2/2.11——closure/lift 消费同一棵树），desugar 起归一期整树克隆后指针不再
     命中；断言驱动改跑语义期（run_upto 1），在固化树上收集锚点。 */
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  node_t *vars[2];
  node_t *final_tree = pipeline_onion_run(sema, ast, "typecheck");
  ASSERT_NE(final_tree, nullptr);
  ASSERT_EQ(collect_of_kind(final_tree, CLUX_NODE_STMT_VAR, vars, 2), 2u);
  clux_type_t *a_type = sema_get_node_type(sema, vars[0]);
  ASSERT_NE(a_type, nullptr);
  EXPECT_STREQ(clux_type_get_name(a_type), "i32");
  clux_type_t *b_type = sema_get_node_type(sema, vars[1]);
  ASSERT_NE(b_type, nullptr);
  EXPECT_STREQ(clux_type_get_name(b_type), "str");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* member_call 静态推断（exec_member_call 同构）：register 装 struct 方法
   名单，值接收者前置 *Box 首参，返回类型回填 r 锚点。C 常量初始化器
   规则：调用移进函数体（collect_of_kind 全树扫描，r 仍唯一）。 */
TEST(SemaCheckTest, MemberCallTypeIsInferred) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class Box { v: i32; pub func get(self: *Box): i32 "
                           "{ return self.v; } }\n"
                           "func main(): void { var r = .Box{ 7 }.get(); }\n");
  ASSERT_NE(ast, nullptr);
  /* T12 新形态：类型结果表按语义期固化树节点指针记录，desugar 起整树克隆
     后指针不再命中；断言驱动改跑语义期（run_upto 1）。 */
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  node_t *vars[1];
  node_t *final_tree = pipeline_onion_run(sema, ast, "typecheck");
  ASSERT_NE(final_tree, nullptr);
  ASSERT_EQ(collect_of_kind(final_tree, CLUX_NODE_STMT_VAR, vars, 1), 1u);
  clux_type_t *r_type = sema_get_node_type(sema, vars[0]);
  ASSERT_NE(r_type, nullptr);
  EXPECT_STREQ(clux_type_get_name(r_type), "i32");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* member_call 负测：方法名单不含该名字，消息与 exec_member_call 逐字
   一致。 */
TEST(SemaCheckTest, MemberCallUnknownMethodIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "struct Box { v: i32; }\n"
                           "func f(b: Box): void {\n"
                           "  var r = b.get();\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "type 'Box' has no method 'get'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* [N]T 数组形参（SYMBOL location 结构判别通道）+ foreach 裸名每轮赋值
   既有绑定、体内 z 退化元素类型回填锚点。 */
TEST(SemaCheckTest, ArrayParamForeachElemTypeIsRecorded) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(items: [2]i32): void {\n"
                           "  var q: i32 = 0i32;\n"
                           "  foreach (q of items) { var z = q; }\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  /* T12 新形态：类型结果表按语义期固化树节点指针记录，desugar 起整树克隆
     后指针不再命中；断言驱动改跑语义期（run_upto 1）。 */
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  node_t *vars[2];
  node_t *final_tree = pipeline_onion_run(sema, ast, "typecheck");
  ASSERT_NE(final_tree, nullptr);
  ASSERT_EQ(collect_of_kind(final_tree, CLUX_NODE_STMT_VAR, vars, 2), 2u);
  clux_type_t *z_type = sema_get_node_type(sema, vars[1]);
  ASSERT_NE(z_type, nullptr);
  EXPECT_STREQ(clux_type_get_name(z_type), "i32");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §4.17 P3a 锚点：CALL 返回类型与 CONSTRUCT 根类型登记进类型结果表
   ——clone 期临时根判定（sema_type_needs_dispose）按节点取类型的
   通道（含方法调用糖的 member_call 路径）。 */
TEST(SemaCheckTest, CallAndConstructRootTypesAreRecorded) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast =
      parse_clux(a,
                 &p,
                 "class S { a: i32; pub func get(self: *S): i32 { return "
                 "self.a; } }\n"
                 "func make(): S { return .S{ 1 }; }\n"
                 "func main(): void {\n"
                 "  var u = make();\n"
                 "  var v: S = .S{ 2 };\n"
                 "  var w = v.get();\n"
                 "}\n");
  ASSERT_NE(ast, nullptr);
  /* T12 新形态：类型结果表按语义期固化树节点指针记录，desugar 起整树克隆
     后指针不再命中；断言驱动改跑语义期（run_upto 1）。 */
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  /* CALL 根：make() 与方法调用糖 v.get() 各登记返回类型。 */
  node_t *calls[2];
  node_t *final_tree = pipeline_onion_run(sema, ast, "typecheck");
  ASSERT_NE(final_tree, nullptr);
  ASSERT_EQ(collect_of_kind(final_tree, CLUX_NODE_EXPR_CALL, calls, 2), 2u);
  clux_type_t *make_type = sema_get_node_type(sema, calls[0]);
  ASSERT_NE(make_type, nullptr);
  EXPECT_STREQ(clux_type_get_name(make_type), "S");
  clux_type_t *get_type = sema_get_node_type(sema, calls[1]);
  ASSERT_NE(get_type, nullptr);
  EXPECT_STREQ(clux_type_get_name(get_type), "i32");
  /* CONSTRUCT 根：make 体内与 main 体内各一个，类型均为 S。 */
  node_t *ctrs[3];
  ASSERT_EQ(collect_of_kind(final_tree, CLUX_NODE_EXPR_CONSTRUCT, ctrs, 3), 2u);
  for (size_t idx = 0; idx < 2; idx++) {
    clux_type_t *ctr_type = sema_get_node_type(sema, ctrs[idx]);
    ASSERT_NE(ctr_type, nullptr);
    EXPECT_STREQ(clux_type_get_name(ctr_type), "S");
  }
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 模块级 var 初值引用 comptime 常量：合法路径定型回填（C 常量初始化器
   规则下，comptime 常量是初值位置唯一可引用的非函数名字）。 */
TEST(SemaCheckTest, ModuleVarComptimeReferenceTypeIsInferred) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "comptime var base = 1;\n"
                           "var c = base;\n");
  ASSERT_NE(ast, nullptr);
  /* T12 新形态：类型结果表按语义期固化树节点指针记录，desugar 起整树克隆
     后指针不再命中；断言驱动改跑语义期（run_upto 1）。 */
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  node_t *vars[1];
  /* T12 新形态：语义期 摘除 comptime var 定义（T2 迁移），base 已折成
     字面量——固化树上仅剩 var c 一个 STMT_VAR 锚点。 */
  node_t *final_tree = pipeline_onion_run(sema, ast, "typecheck");
  ASSERT_NE(final_tree, nullptr);
  ASSERT_EQ(collect_of_kind(final_tree, CLUX_NODE_STMT_VAR, vars, 1), 1u);
  clux_type_t *c_type = sema_get_node_type(sema, vars[0]);
  ASSERT_NE(c_type, nullptr);
  EXPECT_STREQ(clux_type_get_name(c_type), "i32");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 负测（互引用普通 var）：C 静态存储期初始化规则下不区分循环与否——
   初值引用普通模块 var 一律拒绝（原"循环依赖"场景被规则前置拦截，
   两个 var 各报一条，互引用不再构成特殊场景）。 */
TEST(SemaCheckTest, ModuleVarMutualReferenceIsRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "var a = b;\n"
                           "var b = a;\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx,
                    2u,
                    0,
                    "initializer of module-level var 'a' is not a "
                    "compile-time constant");
  expect_diag_count(ctx,
                    2u,
                    1,
                    "initializer of module-level var 'b' is not a "
                    "compile-time constant");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 负测（自引用）：var a = a 直接引用自身，同样按非常量初始化器拒绝
   （普通 var 名不在合法名字集合，无"遮蔽外层同名"的演算参与）。 */
TEST(SemaCheckTest, ModuleVarSelfReferenceIsRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a, &p, "var a = a;\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx,
                    1u,
                    0,
                    "initializer of module-level var 'a' is not a "
                    "compile-time constant");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 类型标注不解除规则：var a: i32 = b 初值引用普通 var 仍拒绝（标注只是
   占位类型，不等于值编译期可知）。walk -1（fail-fast：固化树被管线
   消费，不再可借用——新协议下错误路径无树断言）。 */
TEST(SemaCheckTest, ModuleVarAnnotatedOrdinaryReferenceIsRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "var a: i32 = b;\n"
                           "var b = 1;\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx,
                    1u,
                    0,
                    "initializer of module-level var 'a' is not a "
                    "compile-time constant");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §8.15 单遍收窄（L 批）：无声明前向引用拒收——var pa = b.&;
   var b = 1; 中 b 未声明即报 "undefined name"（C 的 int *a = &b; 须
   b 先声明）。walk -1（fail-fast：固化树被管线消费，不再可借用——
   新协议下错误路径无树断言）。 */
TEST(SemaCheckTest, ModuleVarAddrOfForwardRefWithoutDeclIsRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a, &p, "var pa = b.&;\nvar b = 1;\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "undefined name 'b'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §8.15 单遍收窄 + US202612150001 规则 5 覆盖②（M1-4 翻转 T12 修②）：
   取地址 = TDZ 豁免——`.&` 不算 DFA 读消费（地址转交非值读取），
   var b: i32; var pa = b.&; 中 b 声明未定义占位取址放行（对齐 C 的
   int b; int *pa = &b; 地址常量形态），0 diag。 */
TEST(SemaCheckTest, ModuleVarAddrOfTdzIsExempt) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "export var b: i32;\n"
                           "export var pa = b.&;\n"
                           "export var b = 1;\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* US202612150001 §5.14 规则 2 验收（指针模式前向声明迁移）：局部
   `var b: i32 = undefined;` 显式 TDZ 定义 + 源码序前方名字取址
   `var a = b.&;` ——a 单遍定型 *i32（§8.15 收窄语义，仅形态迁移）；
   `.&` 取址豁免（规则 5 覆盖②）不算 DFA 读消费，b 首赋值消解 TDZ，
   0 diag。与模块级声明/定义分离形态（上一用例）分层覆盖。 */
TEST(SemaCheckTest, LocalUndefinedAddrOfForwardRefResolves) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func main(): void {\n"
                           "  var b: i32 = undefined;\n"
                           "  var a = b.&;\n"
                           "  b = 1;\n"
                           "  var t = a.*;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* US202612150001 §5.14 规则 2 验收（闭包前向声明迁移）：原
   `var f: func |捕获表|(): R;` 声明形态迁移为显式 undefined 定义；后文
   首赋值 `f = func |捕获表| ...` 即消解（捕获保持定义点快照语义）。
   函数类型的捕获项必须携带类型标注（裸名只在闭包定义的捕获位合法）
   ——注解侧 `|g: func(i32)->i32|` 嵌套求值后与函数 g 的类型结构恒等
   （create_func_type 去重按结构不看名），闭包侧签名裸捕获 |g| 回查
   定义点作用域现值取同一类型对象，两侧签名结构一致，clux_type_equal
   直接放行。0 diag。 */
TEST(SemaCheckTest, ClosureForwardDeclUndefinedAssignResolves) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func main(): void {\n"
                           "  func g(x: i32): i32 { return x; }\n"
                           "  var f: func |g: func(i32) -> i32|"
                           "(i32) -> i32 = undefined;\n"
                           "  f = func |g|(x: i32): i32 { return g(x); };\n"
                           "  var r = f(3);\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* M1-5 构造失败显式诊断（裁决 2026-12-15）：函数类型表达式中裸捕获
   |g|（无类型标注）在注解位必须显式拒绝——不再静默降级 NULL 把
   error 绑定泄漏到下游产生 "cast to 'error'" 二次诊断；裸名只在
   闭包定义的捕获位合法。1 条含 capture 名的英文诊断。 */
TEST(SemaCheckTest, FuncTypeBareCaptureIsRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func main(): void {\n"
                           "  func g(x: i32): i32 { return x; }\n"
                           "  var f: func |g|(x: i32) -> i32 = undefined;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, -1, "capture 'g' in a func type");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 地址常量合法形态（§8.15）：顺序取址（已定型再引用）/ 函数取址（C 的
   &g 地址常量）/ comptime 常量取址 / 元组内嵌取址——全部含 ".&" 走
   两遍通道，0 diag。 */
TEST(SemaCheckTest, ModuleVarAddrOfFormsAreAccepted) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func g(): void {}\n"
                           "comptime var K = 3;\n"
                           "var b = 1;\n"
                           "export var pb = b.&;\n"
                           "export var pf = g.&;\n"
                           "export var pk = K.&;\n"
                           "export var pair = <b.&, 2>;\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §8.15 单遍收窄：指针模式的自引用（var sa = sa.&）与互引用
   （var c = d.&; var d = c.&）类型无穷回归不可解——按未声明名字拒收
   （各报 "undefined name"，操作数未就绪），三者均不定型。C 靠显式
   类型标注兜底（见下一测试）。 */
TEST(SemaCheckTest, ModuleVarAddrOfCyclesReportUndefined) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "var sa = sa.&;\n"
                           "var c = d.&;\n"
                           "var d = c.&;\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  ASSERT_EQ(clux_context_diag_count(ctx), 3u);
  expect_diag_count(ctx, 3u, 0, "undefined name 'sa'");
  expect_diag_count(ctx, 3u, 1, "undefined name 'd'");
  expect_diag_count(ctx, 3u, 2, "undefined name 'c'");
  /* walk -1（fail-fast：固化树被管线消费，不再可借用——新协议下错误
     路径无树断言，不定型以诊断为准绳）。 */
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §8.15 单遍收窄：带标注自引用维持合法——var sa: *i32 = sa.&; 中
   register 循环按标注先行定型（*i32），取址操作数就绪，0 diag；
   演算回填地址类型（占位非 error 不再 retype，scope 条目保持标注
   类型 *i32）。 */
TEST(SemaCheckTest, ModuleVarAddrOfAnnotatedSelfReferenceIsAccepted) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a, &p, "var sa: *i32 = sa.&;\n");
  ASSERT_NE(ast, nullptr);
  /* T12 新形态：类型结果表按语义期固化树节点指针记录，desugar 起整树克隆
     后指针不再命中；断言驱动改跑语义期（run_upto 1）。 */
  node_t *vars[1];
  node_t *final_tree = pipeline_onion_run(sema, ast, "typecheck");
  ASSERT_NE(final_tree, nullptr);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  ASSERT_EQ(collect_of_kind(final_tree, CLUX_NODE_STMT_VAR, vars, 1), 1u);
  clux_type_t *sa_type = sema_get_node_type(sema, vars[0]);
  ASSERT_NE(sa_type, nullptr);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 正向：C 常量初始化器白名单全覆盖——数字/字符串/字符/布尔字面量、
   一元负号、二元算术（comptime 常量参与运算）、元组聚合、匿名构造、
   comptime 引用、函数名地址常量（C 的 int (*f)(void) = g 对应物）。
   全部 0 diag。 */
TEST(SemaCheckTest, ModuleVarConstInitializerFormsAreAccepted) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "comptime var K = 3;\n"
                           "func g(): void {}\n"
                           "export var num = 42;\n"
                           "export var strv = \"text\";\n"
                           "export var ch = 'x';\n"
                           "export var flag = true;\n"
                           "export var neg = -1;\n"
                           "export var sum = K + 1;\n"
                           "export var pair = <1, 2>;\n"
                           "export var anon = .{ .a = 1 };\n"
                           "export var fp = g;\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 负向：运行期求值形态各报一条——函数调用、ternary、member 访问、
   下标（member/下标同为 EXPR_BINARY 形态，按符号拒收防白名单漏过）、
   内置函数。 */
TEST(SemaCheckTest, ModuleVarRuntimeInitializerFormsAreRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func h(): i32 { return 1; }\n"
                           "struct S { v: i32; }\n"
                           "var arr = <1, 2>;\n"
                           "var call = h();\n"
                           "var cond = true ? 1 : 2;\n"
                           "var mem = .S{ .v = 1 }.v;\n"
                           "var sub = arr[0];\n"
                           "var bi = #sizeof(i32);\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  EXPECT_EQ(clux_context_diag_count(ctx), 5u);
  expect_diag_count(ctx,
                    5u,
                    0,
                    "initializer of module-level var 'call' is not a "
                    "compile-time constant");
  expect_diag_count(ctx,
                    5u,
                    1,
                    "initializer of module-level var 'cond' is not a "
                    "compile-time constant");
  expect_diag_count(ctx,
                    5u,
                    2,
                    "initializer of module-level var 'mem' is not a "
                    "compile-time constant");
  expect_diag_count(ctx,
                    5u,
                    3,
                    "initializer of module-level var 'sub' is not a "
                    "compile-time constant");
  expect_diag_count(ctx,
                    5u,
                    4,
                    "initializer of module-level var 'bi' is not a "
                    "compile-time constant");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* struct 方法体纳入检查通道：方法体与模块级函数体同等待遇——体内
   DFA（use before assignment）照常上报。 */
TEST(SemaCheckTest, StructMethodBodyDfaIsChecked) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class B {\n"
                           "  func m(self: *B): void {\n"
                           "    var x: i32 = undefined;\n"
                           "    var y = x;\n"
                           "  }\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "use before assignment 'x'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* struct 方法体 return 交验：签名返回类型进 return_type 上下文，体内
   return 不兼容经 safe_cast 报错（与模块级函数体同规则）。 */
TEST(SemaCheckTest, StructMethodBodyReturnIsChecked) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class B {\n"
                           "  func m(self: *B): i32 { return true; }\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "cannot safely cast 'bool' to 'i32'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 正测：方法体正常代码零诊断，且方法体互调/多方法不产生重复登记。 */
TEST(SemaCheckTest, StructMethodBodyCleanHasNoDiag) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class B {\n"
                           "  func m(self: *B): i32 { var x = 1; return x; }\n"
                           "  func n(self: *B): void { var y: i32 = 2; }\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* ---- §8.7 P11：泛型体检查（walk 期物化 → 实例体纳入检查通道） ---- */

/* 无使用点的泛型定义不实例化 → 定义体不检查：合理省略（无实例即无
   可检查对象）。 */
TEST(SemaCheckTest, GenericDefWithoutUseIsNotInstantiated) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "export func id[T](x: T): T { return missing; }\n"
                           "export var v: i32 = 0;\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 泛型 func 体内未定义名：使用点触发物化（id$i32），物化体当普通函数
   检查 → walk 期报 undefined name，emit 因 has_error 返回 NULL。 */
TEST(SemaCheckTest, GenericFuncBodyErrorIsReportedAndEmitBlocked) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func id[T](x: T): T { return missing; }\n"
                           "func main(): void { var v: i32 = id[i32](1); }\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "undefined name 'missing'");
  /* 检查失败 → 不产出：emit 必须返回 NULL。 */
  EXPECT_EQ(sema_emit(sema), nullptr);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 同一 body 只在坏实参组合上报错：body 语句 `var y: *i32 = x;` 在
   T=i32 组合下类型不匹配（物化体 f$i32 报 safe_cast），在 T=P（*i32）
   组合下合法；两个调用点自身均签名匹配，不产生额外诊断。 */
TEST(SemaCheckTest, GenericBodyErrorOnlyInBadInstance) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "type P = *i32;\n"
                           "func f[T](x: T): void { var y: *i32 = x; }\n"
                           "var a: i32 = 0;\n"
                           "var p: *i32;\n"
                           "func main(): void {\n"
                           "  var use1 = f[i32](a);\n"
                           "  var use2 = f[P](p);\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "cannot safely cast 'i32' to '*i32'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* ---- 后缀一元（§5.12/§5.13）x.& / x.* / x.! 的影子层推断 ---- */

/* 后缀取址/解引用正测：x.& 推断 *i32、p.* 推断回 i32，全程零诊断
   （P1 期间 x.& 曾被误报 use before assignment，此为修复固化）。 */
TEST(SemaCheckTest, PostfixAddressOfDerefRoundTripChecksClean) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "export func f(): void {\n"
                           "  var x: i32 = 1;\n"
                           "  var p = x.&;\n"
                           "  var y = p.*;\n"
                           "  var z: i32 = y;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 负测：x.& 的推断结果是 *i32——赋给 i32 目标报 safe_cast 不匹配。 */
TEST(SemaCheckTest, PostfixAddressOfInfersPointerShadow) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(): void {\n"
                           "  var x: i32 = 1;\n"
                           "  var p = x.&;\n"
                           "  var q: i32 = p;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "cannot safely cast '*i32' to 'i32'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 后缀 .! 是 #take 的语法糖：#some(i32, 5) 取载荷后推断为 i32。 */
TEST(SemaCheckTest, PostfixTakeOptionalPayloadInfersBase) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "export func f(): void {\n"
                           "  var o = #some(i32, 5);\n"
                           "  var v = o.!;\n"
                           "  var w: i32 = v;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 负测：.! 对非 optional 操作数——引擎 take 通道拒绝并报语义化消息。 */
TEST(SemaCheckTest, PostfixTakeOnNonOptionalIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(): void {\n"
                           "  var x: i32 = 1;\n"
                           "  var v = x.!;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "#take requires an optional value, got 'i32'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 泛型体内 DFA：use-before-assignment 经物化体在 walk 期暴露。 */
TEST(SemaCheckTest, GenericBodyUseBeforeAssignmentIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f[T](x: T): void {\n"
                           "  var v: T = undefined;\n"
                           "  var w = v;\n"
                           "}\n"
                           "var a: i32 = 0;\n"
                           "func main(): void { var use = f[i32](a); }\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "use before assignment 'v'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 泛型 struct 实例体方法体错误：使用点触发 Box$i32 物化，方法体当
   普通方法检查 → 未定义字段访问在 walk 期上报。 */
TEST(SemaCheckTest, GenericStructMethodBodyIsChecked) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast =
      parse_clux(a,
                 &p,
                 "class Box[T] {\n"
                 "  v: T;\n"
                 "  func get(self: *Box[T]): T { return self.missing; }\n"
                 "}\n"
                 "var b: Box[i32];\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  EXPECT_GE(clux_context_diag_count(ctx), 1u);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 正测：干净的泛型 func + struct 实例化零诊断，emit 正常产出。
   模块级 var 须定义化（flowcheck Phase 3 never-defined 清扫拒绝
   声明不定义形态，5.14 声明/定义分离收口）。 */
TEST(SemaCheckTest, GenericInstancesCleanHaveNoDiag) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func id[T](x: T): T { return x; }\n"
                           "struct Box[T] { v: T; }\n"
                           "var a: i32 = 0;\n"
                           "func main(): void { var use = id[i32](a); }\n"
                           "export var b: Box[i32] = .Box[i32]{ .v = 0 };\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  program_t *program = sema_emit(sema);
  ASSERT_NE(program, nullptr);
  delete_program(&program);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* ---- §8.9 P12：泛型约束检查 ---- */

/* 正测：interface 约束结构判定——File 提供 IW 要求的全部成员（名字 +
   签名一致），好组合零诊断。 */
TEST(SemaCheckTest, GenericInterfaceConstraintSatisfiedHasNoDiag) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class File {\n"
                           "  func write(self: *File, data: []u8): void { }\n"
                           "}\n"
                           "interface IW {\n"
                           "  func write(self: *File, data: []u8): void;\n"
                           "}\n"
                           "func g[W extends IW](w: *W): void { }\n"
                           "func main(): void {\n"
                           "  var f: File = .File{ };\n"
                           "  var pf: *File = f.&;\n"
                           "  var use = g[File](pf);\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 负测：实参类型缺成员——与 exec（generic.c）逐字对齐报第一个缺失成员；
   约束失败实例体剔除检查域（body 的 safe_cast 错误不再级联），单一诊断。 */
TEST(SemaCheckTest, GenericConstraintMissingMemberReportedOnce) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "interface IW {\n"
                           "  func write(self: *i32, data: []u8): void;\n"
                           "}\n"
                           "func g[W extends IW](w: *W): void {\n"
                           "  var z: str = w;\n"
                           "}\n"
                           "var pi: *i32;\n"
                           "func main(): void { var use = g[i32](pi); }\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx,
                    1u,
                    0,
                    "type 'i32' does not satisfy interface constraint 'IW': "
                    "missing member 'write'");
  EXPECT_EQ(sema_emit(sema), nullptr);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* ---- §8.14 P17：F-bounded 约束（约束引用形参名，形如 T: IW[T]） ---- */

/* 正测：F-bounded 约束 T extends IW[T]——约束在实例绑定环境内求值
   （SUBSCRIPT 通道解析泛型 interface 实例 IW[T]），满足的组合零诊断。 */
TEST(SemaCheckTest, FBoundConstraintSatisfiedHasNoDiag) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class Buf {\n"
                           "  func cmp(self: *Buf, other: Buf): i32 { "
                           "return 0; }\n"
                           "}\n"
                           "interface IW[W] {\n"
                           "  func cmp(self: *Buf, other: W): i32;\n"
                           "}\n"
                           "func g[T extends IW[T]](t: *T): void { }\n"
                           "func main(): void {\n"
                           "  var b: Buf = .Buf{ };\n"
                           "  var pb: *Buf = b.&;\n"
                           "  var use = g[Buf](pb);\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 负测：F-bounded 约束失败——Blank 缺 write 成员，IW[Blank] 实例判定
   报缺失成员，失败实例体从检查域剔除（单一诊断）。 */
TEST(SemaCheckTest, FBoundConstraintMissingMemberReportedOnce) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "struct Blank { }\n"
                           "interface IW[W] {\n"
                           "  func write(self: *Blank, data: W): void;\n"
                           "}\n"
                           "func g[T extends IW[T]](t: *T): void {\n"
                           "  var z: str = t;\n"
                           "}\n"
                           "var pb: *Blank;\n"
                           "func main(): void { var use = g[Blank](pb); }\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx,
                    1u,
                    0,
                    "type 'Blank' does not satisfy interface constraint "
                    "'IW': missing member 'write'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 负测：成员存在但签名不符——i64 vs i32 形参不匹配。 */
TEST(SemaCheckTest, GenericConstraintSignatureMismatchReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class S {\n"
                           "  func write(self: *S, n: i64): void { }\n"
                           "}\n"
                           "interface IW {\n"
                           "  func write(self: *S, n: i32): void;\n"
                           "}\n"
                           "func g[W extends IW](w: *W): void { }\n"
                           "var ps: *S;\n"
                           "func main(): void { var use = g[S](ps); }\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx,
                    1u,
                    0,
                    "type 'S' does not satisfy interface constraint 'IW': "
                    "member 'write' signature mismatch");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 类型模式约束（非 interface）：按 clux_type_extends 派生判定——B 字段
   前缀兼容 A 满足，i32 不满足；好组合零诊断 + 坏组合单一诊断并存。 */
TEST(SemaCheckTest, GenericPatternConstraintExtendsJudged) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "struct A { x: i32; }\n"
                           "struct B { x: i32; y: i32; }\n"
                           "func g[T extends A](t: T): void {\n"
                           // 满足约束的实例体里合法（B 有字段 x）；
                           // 坏组合若未被剔除，这里会对 i32 报二次错误。
                           "  var z: i32 = t.x;\n"
                           "}\n"
                           "var b: B;\n"
                           "var i: i32 = 0;\n"
                           "func main(): void {\n"
                           "  var use1 = g[B](b);\n"
                           "  var use2 = g[i32](i);\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "type 'i32' does not satisfy constraint 'A'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* ---- §8.9 P13：泛型默认值与参数包（物化对齐 §6.2/§6.4） ---- */

/* 正测：右侧参数省略由 DEFAULT 槽补齐（§6.2）——实例体中 U 代换为
   i32（var z: U = 0 合法）；若未填充，U 会报 undeclared type。 */
TEST(SemaCheckTest, GenericDefaultOmittedIsFilledAndSubstituted) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f[T, U = i32](x: T): U {\n"
                           "  var z: U = 0;\n"
                           "  return 0;\n"
                           "}\n"
                           "var s: str = \"a\";\n"
                           "func main(): void { var u = f[str](s); }\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  program_t *program = sema_emit(sema);
  ASSERT_NE(program, nullptr);
  delete_program(&program);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 折叠：省略槽默认值文本并入拼名（f[i32] 与 f[i32, i32] 同实例名
   f$i32$i32）——同组合只物化一次，body 错误单条诊断；未折叠则两条。 */
TEST(SemaCheckTest, GenericDefaultOmittedFoldsWithExplicit) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f[T, U = i32](x: T): void {\n"
                           "  var z: str = 0;\n"
                           "}\n"
                           "var a: i32 = 0;\n"
                           "f[i32](a);\n"
                           "f[i32, i32](a);\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "cannot safely cast 'i32' to 'str'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 负测：无包时多给实参保留旧计数消息（对齐 exec 计数协议），emit 阻断。 */
TEST(SemaCheckTest, GenericNoPackExtraArgsKeepOldMessage) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a, &p, "type R[A] = [4]A;\nvar v: R[i32, str];\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "generic 'R' expects 1 type arguments, got 2");
  EXPECT_EQ(sema_emit(sema), nullptr);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 正测：参数包空包（§6.4）——剩余实参为空聚合为空 TUPLE，物化体
   rest: ...<> 的签名在 check 侧降级，零诊断 emit OK。 */
TEST(SemaCheckTest, GenericPackEmptyHasNoDiag) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func h[T, ...Args](x: T, rest: ...Args): void {\n"
                           "  var z: i32 = 0;\n"
                           "}\n"
                           "var a: i32 = 0;\n"
                           "h[i32](a);\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  program_t *program = sema_emit(sema);
  ASSERT_NE(program, nullptr);
  delete_program(&program);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 正测：包展开——剩余实参 [str] 聚合为 tuple 代换（rest: ...<str>），
   exec 层 exec_pack_tuple_type 同协议，零诊断 emit OK。 */
TEST(SemaCheckTest, GenericPackExpandedHasNoDiag) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func h[T, ...Args](x: T, rest: ...Args): void {\n"
                           "  var z: i32 = 0;\n"
                           "}\n"
                           "var a: i32 = 0;\n"
                           "h[i32, str](a, \"s\");\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  program_t *program = sema_emit(sema);
  ASSERT_NE(program, nullptr);
  delete_program(&program);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 正测：comptime 值参数默认（§6.2）——空下标省略由 DEFAULT 补齐并
   物化进检查域（body 中 str ← 0 的错误被单条诊断证实）。 */
TEST(SemaCheckTest, GenericComptimeDefaultOmittedIsFilled) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func k[N: usize = 4](): void {\n"
                           "  var z: str = 0;\n"
                           "}\n"
                           "k[]();\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "cannot safely cast 'i32' to 'str'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* ---- §8.12 P15：装饰器检查通道 ---- */

/* 模块级 var 装饰器表达式引用未定义名：求值真 error 转 diag（§8.12
   协议），登记回退为标注类型（无后续级联）。 */
TEST(SemaCheckTest, DecoratorUndefinedNameIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "[[missing_dec]] var x: i32 = 1;\n"
                           "func main(): void { var y: i32 = x; }\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "use of undeclared identifier 'missing_dec'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* func 形态装饰器对被装饰物类型做签名交验：实参类型不符恰报一条
   check_call_value 消息（与运行期 invoke 一致），失败回退未装饰类型
   登记防级联（y 的拷贝不再报）。 */
TEST(SemaCheckTest, DecoratorArgTypeMismatchIsReportedAndFallbackKeepsType) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func wants_str(s: str): str { return s; }\n"
                           "[[wants_str]] var x: i32 = 1;\n"
                           "func main(): void { var y: i32 = x; }\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "function argument 0 requires type 'str'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 装饰器形参个数不符：个数交验消息与运行期逐字一致。 */
TEST(SemaCheckTest, DecoratorArityMismatchIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func pair(a: i32, b: i32): i32 { return a; }\n"
                           "[[pair]] var x: i32 = 1;\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "function expects 2 arguments, got 1");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 标记类装饰器（非 func 求值结果：整数字面量 / 已定义 var）透传零诊断。 */
TEST(SemaCheckTest, DecoratorMarkerValuesPassThroughWithNoDiag) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "comptime var tag: i32 = 0;\n"
                           "[[7]] [[tag]] var s: i32 = 21;\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* TDZ（= undefined）与无初值 var：装饰器与 exec 同构跳过，零诊断。
   （局部形态——模块级无初值 var 属声明不定义，flowcheck Phase 3
   never-defined 清扫拒绝，5.14 声明/定义分离收口。） */
TEST(SemaCheckTest, DecoratorTdzAndUninitializedAreSkipped) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "export func f(): void {\n"
                           "  [[missing_dec]] var x: i32 = undefined;\n"
                           "  [[missing_dec]] var z: i32;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 局部 var 装饰器链式包装绑定类型：retype 把 i32 包装为 str 后，
   x 的消费按包装后类型交验（y: i32 = x 报 cast 不兼容）。 */
TEST(SemaCheckTest, DecoratedLocalVarBindTypeIsWrapped) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func retype(v: i32): str { return \"s\"; }\n"
                           "func f(): void {\n"
                           "  [[retype]] var x = 1;\n"
                           "  var y: i32 = x;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "type 'str' cannot be safely cast to 'i32'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 模块级 func 装饰器签名交验：subject 为签名类型，实参类型不符恰报
   一条；失败回退原签名登记，raw() 调用仍按原签名交验通过。 */
TEST(SemaCheckTest, DecoratedFuncSignatureMismatchFallbackKeepsCallable) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func wants_i32(v: i32): i32 { return v; }\n"
                           "[[wants_i32]] func raw(): i32 { return 1; }\n"
                           "func user(): void { var q: i32 = raw(); }\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "function argument 0 requires type 'i32'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 嵌套函数装饰器：对预扫描登记的 shadow 签名就地 retype 校验，实参
   不符恰报一条，后续 inner() 按原签名交验通过（回退不污染）。 */
TEST(SemaCheckTest, DecoratedNestedFuncSignatureMismatchIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func wants_i32(v: i32): i32 { return v; }\n"
                           "func f(): void {\n"
                           "  [[wants_i32]] func inner(): i32 { return 1; }\n"
                           "  var q: i32 = inner();\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "function argument 0 requires type 'i32'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* struct 方法装饰器：签名实参不符恰报一条（install_methods 内链式
   交验）；回退原签名安装。 */
TEST(SemaCheckTest, StructMethodDecoratorMismatchIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func wants_str(s: str): str { return s; }\n"
                           "class S {\n"
                           "  [[wants_str]] func m(): i32 { return 1; }\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "function argument 0 requires type 'str'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 类型保持的方法装饰器（id 形态）链式交验通过零诊断。 */
TEST(SemaCheckTest, StructMethodDecoratorTypePreservingHasNoDiag) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func idm(f: func() -> i32): func() -> i32"
                           " { return f; }\n"
                           "class T {\n"
                           "  [[idm]] func m(): i32 { return 1; }\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 类型族语句顶层装饰器 eval-only：未定义名仍报，标记值零诊断。 */
TEST(SemaCheckTest, TypeStmtDecoratorUndefinedNameIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a, &p, "[[missing_dec]] struct S { a: i32; }\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "use of undeclared identifier 'missing_dec'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

TEST(SemaCheckTest, TypeStmtMarkerDecoratorHasNoDiag) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "[[7]] struct S { a: i32; }\n"
                           "[[7]] enum E: u8 { A = 0 }\n"
                           "[[7]] union U { a: i32; }\n"
                           "[[7]] bitfield B: u8 { f: 1; }\n"
                           "[[7]] interface I { func g(): void; }\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 泛型实例体装饰器错误：实例体随物化固化后进 语义期 sweep，装饰器
   表达式经 exec-1 求值——名字解析失败报 engine 侧 "use of undeclared
   identifier"；语义期 fail-fast 首错即中止，单条诊断（T12 切换后
   形态，旧 walk 错误收集式的逐实例重复上报已废）。 */
TEST(SemaCheckTest, GenericInstanceBodyDecoratorErrorPerInstance) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func gen[T](): void {\n"
                           "  [[nope]] var g: i32 = 1;\n"
                           "}\n"
                           "gen[i32]();\n"
                           "gen[str]();\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "use of undeclared identifier 'nope'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §8.13 P16：STMT_TYPE 装饰器 eval-only——未定义名报，标记值零诊断；
   局部（函数体内）type 别名同构。 */
TEST(SemaCheckTest, TypeAliasDecoratorUndefinedNameIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "[[missing_dec]] type T = i32;\n"
                           "func f(): void {\n"
                           "  [[missing_local]] type U = i32;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  /* 语义期 fail-fast：模块级首错即中止，单条（T12 切换后形态）。 */
  expect_diag_count(ctx, 1u, 0, "use of undeclared identifier 'missing_dec'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

TEST(SemaCheckTest, TypeAliasDecoratorMarkerHasNoDiag) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "[[7]] type T = i32;\n"
                           "export func f(): void {\n"
                           "  [[7]] type U = i32;\n"
                           "}\n"
                           "export var v: T = 0;\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §8.13 P16：struct 字段装饰器 eval-only——未定义名报，标记值零诊断，
   字段表构建不受影响。 */
TEST(SemaCheckTest, StructFieldDecoratorUndefinedNameIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "struct S {\n"
                           "  [[missing_f]] a: i32;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "use of undeclared identifier 'missing_f'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

TEST(SemaCheckTest, StructFieldDecoratorMarkerHasNoDiag) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "struct S {\n"
                           "  [[7]] a: i32;\n"
                           "  [[8]] b: str;\n"
                           "}\n"
                           "export var v: S = .S{ .a = 0, .b = \"\" };\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* ---- 丢弃检查 + '_' 特殊丢弃绑定 ---- */

/* 表达式语句丢弃非 void 求值结果：a+b 恰报一次丢弃错误。 */
TEST(SemaCheckTest, DiscardedBinaryResultIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(): void {\n"
                           "  var a = 1;\n"
                           "  var b = 2;\n"
                           "  a + b;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "expression result of type 'i32' is discarded");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 非 void 调用语句丢弃返回值报错；void 调用语句放行。 */
TEST(SemaCheckTest, DiscardedCallResultIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func g(): i32 {\n"
                           "  return 1;\n"
                           "}\n"
                           "func h(): void {\n"
                           "  return;\n"
                           "}\n"
                           "func f(): void {\n"
                           "  g();\n"
                           "  h();\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "expression result of type 'i32' is discarded");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* '_ = expr;' 显式丢弃：可反复赋任意类型，零诊断。 */
TEST(SemaCheckTest, DiscardBindingAssignHasNoDiag) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func g(): i32 {\n"
                           "  return 1;\n"
                           "}\n"
                           "export func f(flag: bool): void {\n"
                           "  _ = 1 + 2;\n"
                           "  _ = g();\n"
                           "  _ = \"str\";\n"
                           "  _ = flag && true;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* '_' 不可读取：右值引用报错，纯 '=' 赋值左侧除外。 */
TEST(SemaCheckTest, DiscardBindingReadIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(): void {\n"
                           "  _ = 1;\n"
                           "  var y: i32 = _;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "cannot read discard binding '_'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 复合赋值 '_ += 1' 隐含读取 '_'，报错。 */
TEST(SemaCheckTest, DiscardBindingCompoundAssignIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(): void {\n"
                           "  _ = 1;\n"
                           "  _ += 1;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "cannot read discard binding '_'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* '_' 是保留名：var 声明 '_' 报错（声明位置含模块级）。 */
TEST(SemaCheckTest, DiscardBindingDeclarationIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(): void {\n"
                           "  var _: i32;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(
      ctx,
      1u,
      0,
      "'_' is reserved for discarding values and cannot be declared");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 普通赋值语句 'x = 1;' 顶层操作是写入，不触发丢弃检查。 */
TEST(SemaCheckTest, PlainAssignStatementHasNoDiscardDiag) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "export func f(): void {\n"
                           "  var x = 0;\n"
                           "  x = 1;\n"
                           "  x = x + 1;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §3.15.5a 层2：__init__ 体内读未赋 self 字段报 use before
   assignment；读取在 RHS（目标 mark 先行）故能命中，写后不再报。 */
TEST(SemaCheckTest, LifecycleHookFieldReadBeforeAssign) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class Res {\n"
                           "  v: i32;\n"
                           "  w: i32;\n"
                           "  func __init__(self: *out Res): void {\n"
                           "    self.v = self.w;\n"
                           "    self.w = 1;\n"
                           "    return;\n"
                           "  }\n"
                           "}\n"
                           "func main(): void {\n"
                           "  var x: Res = .Res{};\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "use before assignment 'self.w'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §3.15.5a 层3：__init__ 退出时未赋字段报 not initialized；
   __dispose__ 无字段 TDZ（尾段判定排除）不报。 */
TEST(SemaCheckTest, LifecycleHookFieldExitCheck) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class Res {\n"
                           "  v: i32;\n"
                           "  w: i32;\n"
                           "  func __init__(self: *out Res): void {\n"
                           "    self.v = 1;\n"
                           "    return;\n"
                           "  }\n"
                           "  func __dispose__(self: *Res): void { return; }\n"
                           "}\n"
                           "func main(): void {\n"
                           "  var x: Res = .Res{};\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(
      ctx, 1u, 0, "field 'self.w' is not initialized at end of '__init__'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §3.15.5a 层2：复合赋值隐含读取——目标未赋时 += 不置位，经读
   检查报错（与纯 '=' 先置位形成对照）。 */
TEST(SemaCheckTest, LifecycleHookFieldCompoundAssignReads) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class Res {\n"
                           "  v: i32;\n"
                           "  func __init__(self: *out Res): void {\n"
                           "    self.v += 1;\n"
                           "    self.v = 0;\n"
                           "    return;\n"
                           "  }\n"
                           "}\n"
                           "func main(): void {\n"
                           "  var x: Res = .Res{};\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "use before assignment 'self.v'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §3.15.5 生命周期钩子程序全管线零诊断（批B 探针/验收）。 */
TEST(SemaCheckTest, LifecycleHookProgramChecksClean) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast =
      parse_clux(a,
                 &p,
                 "class Res {\n"
                 "  v: i32;\n"
                 "  func __init__(self: *out Res, n: i32): void {\n"
                 "    self.v = n;\n"
                 "    return;\n"
                 "  }\n"
                 "  func __init_copy__(self: *out Res, src: *Res): void {\n"
                 "    self.v = src.v;\n"
                 "    return;\n"
                 "  }\n"
                 "  func __dispose__(self: *Res): void { return; }\n"
                 "}\n"
                 "func main(): void {\n"
                 "  var x: Res = .Res{ 1 };\n"
                 "  var y: Res = x;\n"
                 "  return;\n"
                 "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* ---- §5.17 out 指针与 TDZ 类型化（US202612150001 M1-2 后有效形态）----
   *out i32 形参新形态在两轴正交模型下维持原判（义务通道唯一正身）。 */

/* §5.17.1 用例3 正例：*out 形参履行（p.* = v）后读 p.* 合法。 */
TEST(SemaCheckTest, OutParamDerefWriteThenReadClean) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "export func f(p: *out i32): void {\n"
                           "  p.* = 1;\n"
                           "  var a: i32 = p.*;\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §5.17.1 用例3 负例：履行前读 p.* 报 use-before-init（指针值本身
   可读可传，仅解引用读受限）。 */
TEST(SemaCheckTest, OutParamDerefReadBeforeFulfill) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(p: *out i32): void {\n"
                           "  var a: i32 = p.*;\n"
                           "  p.* = 1;\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "cannot read out target before initialization");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §5.17.1 用例3 负例变体：复合赋值 p.* += v 隐含读取，履行前报错
   （与纯 '=' 先置位形成对照）。 */
TEST(SemaCheckTest, OutParamDerefCompoundAssignReadsBeforeFulfill) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(p: *out i32): void {\n"
                           "  p.* += 1;\n"
                           "  p.* = 0;\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "cannot read out target before initialization");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §5.17 规则 12 正例：*out const 形参首赋值合法（出生契约——未初始化
   可写一次，const 静态拒绝经 out 出生豁免让路），履行后读合法。 */
TEST(SemaCheckTest, OutParamConstDerefFirstAssignClean) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "export func f(p: *out const i32): void {\n"
                           "  p.* = 1;\n"
                           "  var a: i32 = p.*;\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §5.17 规则 12 负例：*out const 形参首赋值即 const 锁定点，再赋值报
   flowcheck 时序门（首赋/再赋的时序判定归 flowcheck out_const 帧位，
   typecheck const 拒绝不抢跑）。 */
TEST(SemaCheckTest, OutParamConstDerefReassignRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(p: *out const i32): void {\n"
                           "  p.* = 1;\n"
                           "  p.* = 2;\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(
      ctx, 1u, 0, "cannot assign to const target after initialization");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §5.17 规则 12 负例：*out const 形参履行前读报 use-before-init
   （const 变体与 plain 变体读门同判）。 */
TEST(SemaCheckTest, OutParamConstDerefReadBeforeFulfill) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(p: *out const i32): void {\n"
                           "  var a: i32 = p.*;\n"
                           "  p.* = 1;\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "cannot read out target before initialization");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §5.17 规则 9/12 交汇正例：隐式 TDZ 实参 x.& 传 *out const 形参——
   槽 base 带 const 时按剥除后比对放行（出生契约地址转交合法），升级
   产物借用槽类型保留完整限定链。 */
TEST(SemaCheckTest, OutParamConstCallSiteTdzUpgrade) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "export func g(p: *out const i32): void {\n"
                           "  p.* = 1;\n"
                           "  return;\n"
                           "}\n"
                           "export func h(): void {\n"
                           "  var x: i32 = undefined;\n"
                           "  g(x.&);\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §5.17.1 用例4 负例：*out 形参在 return 前未履行报 must-init。 */
TEST(SemaCheckTest, OutParamMustInitOnReturn) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(p: *out i32): void {\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx,
                    1u,
                    0,
                    "out target 'p' must be initialized before return "
                    "(assign p.* or pass to another *out parameter)");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §5.17.1 用例4 正例：履行后 return 零诊断。 */
TEST(SemaCheckTest, OutParamFulfilledNoMustInit) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "export func f(p: *out i32): void {\n"
                           "  p.* = 1;\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §5.17.1 用例5 all-paths 正例：if/else 双臂各履行，合流后已履行。 */
TEST(SemaCheckTest, OutParamIfElseBothFulfillClean) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "export func f(c: bool, p: *out i32): void {\n"
                           "  if (c) { p.* = 1; } else { p.* = 2; }\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §5.17.1 用例5 all-paths 负例：单臂履行不提升（else 路径可能漏履行）。 */
TEST(SemaCheckTest, OutParamIfOneArmFulfillStillPending) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(c: bool, p: *out i32): void {\n"
                           "  if (c) { p.* = 1; }\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx,
                    1u,
                    0,
                    "out target 'p' must be initialized before return "
                    "(assign p.* or pass to another *out parameter)");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §5.17.1 用例5 all-paths 负例：while 体重履行不传播（体可能零次执行）。 */
TEST(SemaCheckTest, OutParamWhileBodyFulfillNotPropagated) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(c: bool, p: *out i32): void {\n"
                           "  while (c) { p.* = 1; }\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx,
                    1u,
                    0,
                    "out target 'p' must be initialized before return "
                    "(assign p.* or pass to another *out parameter)");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §5.17.1 用例5 all-paths 正例：do-while 体首轮直落必执行，履行有效。 */
TEST(SemaCheckTest, OutParamDoWhileFirstIterationFulfills) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "export func f(c: bool, p: *out i32): void {\n"
                           "  do { p.* = 1; } while (c);\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* ---- §5.17 规则 3/规则 4：M1-3 check-1 位置门禁（US202612150001）----
   合法位置白名单两处（局部 var 值位 out / 函数形参指针间接位 *out）；
   其余位置结构判决拒——判决看 type 对象（is_out），别名不洗白。 */

/* 规则 3 正例（合法位置一）：局部 var 值位 out 形态——值语义 x 就是
   T，类型求值透传 base，门禁按 is_out=0 放行。 */
TEST(SemaCheckTest, OutValueVarPositionIsClean) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "export func f(): void {\n"
                           "  var x: out i32 = undefined;\n"
                           "  x = 1;\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 规则 3 负例（字段位）：struct 字段 *out 拒——字段是存储位，非形参。 */
TEST(SemaCheckTest, OutPtrStructFieldIsRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "struct S {\n"
                           "  p: *out i32;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(
      ctx, 1u, 0, "'*out T' is only allowed as a function parameter type");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 规则 3 负例（字段位·class 宿主）：class 字段 *out 同拒。 */
TEST(SemaCheckTest, OutPtrClassFieldIsRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class C {\n"
                           "  p: *out i32;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(
      ctx, 1u, 0, "'*out T' is only allowed as a function parameter type");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 规则 3 负例（返回值位）：签名返回 *out 拒（无体声明走签名通道）。 */
TEST(SemaCheckTest, OutPtrReturnTypeIsRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a, &p, "func f(v: i32): *out i32;\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(
      ctx, 1u, 0, "'*out T' is only allowed as a function parameter type");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 规则 3 负例（闭包捕获位）：类型化捕获 |q: *out i32| 拒。 */
TEST(SemaCheckTest, OutPtrClosureCaptureIsRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(): void {\n"
                           "  func |(q: *out i32)| inner(): i32 { return 0; }\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(
      ctx, 1u, 0, "'*out T' is only allowed as a function parameter type");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 规则 3/规则 4 负例（别名洗白 + 局部定义拒）：type P = *out i32 定义
   本身合法（TYPE 声明位不接门禁）；使用点 var b: P 解析到同一 is_out=1
   type 对象——局部 var 位结构性拒绝，判决不看词法形态。 */
TEST(SemaCheckTest, OutPtrAliasDoesNotBypassGate) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "type P = *out i32;\n"
                           "func f(): void {\n"
                           "  var b: P = undefined;\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx,
                    1u,
                    0,
                    "'*out T' is only allowed as a function parameter type "
                    "(alias does not bypass");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 规则 4 负例（局部 out 指针）：var b: *out i32 直接形态拒。 */
TEST(SemaCheckTest, OutPtrLocalVarIsRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(): void {\n"
                           "  var b: *out i32 = undefined;\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(
      ctx, 1u, 0, "'*out T' is only allowed as a function parameter type");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 规则 3 负例（模块级 var 位）：var g: *out i32 在模块级同样拒。 */
TEST(SemaCheckTest, OutPtrModuleVarIsRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a, &p, "var g: *out i32 = undefined;\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(
      ctx, 1u, 0, "'*out T' is only allowed as a function parameter type");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* M1-4 规则 5 正例（qualifier 传播 + 取址豁免）：值位 `out T` 标注的
   var 绑定取字段地址 t.a.&——传播使类型天然匹配 *out 形参（覆盖①），
   `.&` 不算 DFA 读消费（覆盖②，地址转交非值读取）。全管线零诊断。 */
TEST(SemaCheckTest, OutQualifierPropagatesToMemberAddrOf) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "struct S { a: i32; }\n"
                           "func f(p: *out i32): void {\n"
                           "  p.* = 1;\n"
                           "  return;\n"
                           "}\n"
                           "export func g(): void {\n"
                           "  var t: out S = undefined;\n"
                           "  f(t.a.&);\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* M1-4 规则 5 负例（传播不放松读检查——两轴正交）：`t.a` 字段 TDZ
   未消解被读仍是编译错误；qualifier 传播只覆盖取址/传参路径。 */
TEST(SemaCheckTest, OutMemberReadBeforeFieldInitIsRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "struct S { a: i32; }\n"
                           "func g(): void {\n"
                           "  var t: out S = undefined;\n"
                           "  var x = t.a;\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "use before assignment 't'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §3.15.5 __deref__ 链 check 影子层负测：const 接收者（*const Outer 的
   字段访问，const 随 pointee 保留）仅有 __deref__ 时，静态同构即产出
   丢 const 拒绝诊断——与 exec 层 magic_select_hook 逐字一致。 */
TEST(SemaCheckTest, MagicDerefConstReceiverCannotDropConst) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class Inner { v: i32; }\n"
                           "class Outer {\n"
                           "  p: *Inner;\n"
                           "  func __deref__(self: *Outer): *Inner {\n"
                           "    return self.p;\n"
                           "  }\n"
                           "}\n"
                           "func f(co: *const Outer): void {\n"
                           "  var r = co.v;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx,
                    1u,
                    0,
                    "cannot drop 'const' to call '__deref__' on type "
                    "'Outer'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §3.15.5 __deref__ 链 check 影子层正测：非 const 接收者的字段回退与
   member_call 回退均走钩子返回类型的 shadow 推进——零诊断，r/g 锚点
   类型表回填 i32。 */
TEST(SemaCheckTest, MagicDerefFallbackInfersPointeeTypes) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class Inner {\n"
                           "  v: i32;\n"
                           "  func get(self: *Inner): i32 {\n"
                           "    return self.v;\n"
                           "  }\n"
                           "}\n"
                           "class Outer {\n"
                           "  p: *Inner;\n"
                           "  func __deref__(self: *Outer): *Inner {\n"
                           "    return self.p;\n"
                           "  }\n"
                           "}\n"
                           "func main(o: Outer): void {\n"
                           "  var r = o.v;\n"
                           "  var g = o.get();\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  node_t *vars[2];
  node_t *final_tree = pipeline_onion_run(sema, ast, "typecheck");
  ASSERT_NE(final_tree, nullptr);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u)
      << "fallback through '__deref__' must produce no diagnostics";
  ASSERT_EQ(collect_of_kind(final_tree, CLUX_NODE_STMT_VAR, vars, 2), 2u);
  clux_type_t *r_type = sema_get_node_type(sema, vars[0]);
  ASSERT_NE(r_type, nullptr);
  EXPECT_STREQ(clux_type_get_name(r_type), "i32");
  clux_type_t *g_type = sema_get_node_type(sema, vars[1]);
  ASSERT_NE(g_type, nullptr);
  EXPECT_STREQ(clux_type_get_name(g_type), "i32");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §3.15.4 __index__ 下标回退 check 影子层正测：class 带下标钩子，
   w[1] 静态同构走 check_magic_index_once——钩子返回类型 shadow 推进后
   补 deref 影子，r 锚点类型表回填 i32（与 exec 元素视图类型一致）。 */
TEST(SemaCheckTest, MagicIndexFallbackInfersElementType) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class WI {\n"
                           "  data: [3]i32;\n"
                           "  func __index__(self: *WI, i: i32): *i32 {\n"
                           "    return self.data[i].&;\n"
                           "  }\n"
                           "}\n"
                           "func main(w: WI): void {\n"
                           "  var r = w[1];\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  node_t *vars[1];
  node_t *final_tree = pipeline_onion_run(sema, ast, "typecheck");
  ASSERT_NE(final_tree, nullptr);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u)
      << "subscript fallback through '__index__' must produce no diagnostics";
  ASSERT_EQ(collect_of_kind(final_tree, CLUX_NODE_STMT_VAR, vars, 1), 1u);
  clux_type_t *r_type = sema_get_node_type(sema, vars[0]);
  ASSERT_NE(r_type, nullptr);
  EXPECT_STREQ(clux_type_get_name(r_type), "i32");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §3.15.4 非_const 接收者仅有 __const_index__ 降级正测：safe_cast
   *T → *const T 加 const 吸收（安全方向）——零诊断；钩子返回 *const i32
   经 deref 影子 const 保留，r 锚点回填 'const i32'。 */
TEST(SemaCheckTest, MagicIndexConstOnlyHookDegradesInShadow) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class CW {\n"
                           "  data: [3]i32;\n"
                           "  func __const_index__(self: *const CW, "
                           "i: i32): *const i32 {\n"
                           "    return self.data[i].&;\n"
                           "  }\n"
                           "}\n"
                           "func main(w: CW): void {\n"
                           "  var r = w[0];\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  node_t *vars[1];
  node_t *final_tree = pipeline_onion_run(sema, ast, "typecheck");
  ASSERT_NE(final_tree, nullptr);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u)
      << "degrading to '__const_index__' must produce no diagnostics";
  ASSERT_EQ(collect_of_kind(final_tree, CLUX_NODE_STMT_VAR, vars, 1), 1u);
  clux_type_t *r_type = sema_get_node_type(sema, vars[0]);
  ASSERT_NE(r_type, nullptr);
  EXPECT_STREQ(clux_type_get_name(r_type), "const i32")
      << "deref shadow of '*const i32' must keep the const qualification";
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §3.15.4 const 接收者（const 限定形参）仅有 __index__：静态同构即产出
   丢 const 拒绝诊断——与 exec 层 magic_select_hook 逐字一致。 */
TEST(SemaCheckTest, MagicIndexConstReceiverCannotDropConst) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class OW {\n"
                           "  data: [3]i32;\n"
                           "  func __index__(self: *OW, i: i32): *i32 {\n"
                           "    return self.data[i].&;\n"
                           "  }\n"
                           "}\n"
                           "func f(co: const OW): void {\n"
                           "  var r = co[0];\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(
      ctx, 1u, 0, "cannot drop 'const' to call '__index__' on type 'OW'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §3.15.4 index 实参对第二形参静态交验（check_safe_cast_gap）：str 对
   i32 不可 safe_cast 吸收——诊断与引擎 safe_cast 失败文案逐字一致。 */
TEST(SemaCheckTest, MagicIndexArgumentMismatchIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class AW {\n"
                           "  data: [3]i32;\n"
                           "  func __index__(self: *AW, i: i32): *i32 {\n"
                           "    return self.data[i].&;\n"
                           "  }\n"
                           "}\n"
                           "func f(w: AW): void {\n"
                           "  var r = w[\"s\"];\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "type 'str' cannot be safely cast to 'i32'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §3.15.4 双钩子皆缺：一次性派发链断，保留引擎原下标错误（内建
   index 槽位 miss 的文案），非魔法硬错误。 */
TEST(SemaCheckTest, MagicIndexNoHooksKeepsOriginalIndexError) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class PI {\n"
                           "  v: i32;\n"
                           "}\n"
                           "func f(p: PI): void {\n"
                           "  var r = p[1];\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "type 'PI' does not support indexing");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §3.15.4 __slice__ 切片回退 check 影子层正测：class 带切片钩子，
   w[1:2] 静态同构走 check_magic_slice_once——钩子返回类型 shadow 推进，
   r 锚点回填 []i32；w[:] 兼测缺省两端（lo 补 usize 影子 0、hi 走
   __len__ 影子求值），q 锚点同型；与 exec 元素视图类型一致，结果为
   钩子返回值直接透传不补 deref。 */
TEST(SemaCheckTest, MagicSliceFallbackInfersSliceType) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class WS {\n"
                           "  data: [3]i32;\n"
                           "  func __slice__(self: *WS, lo: usize, "
                           "hi: usize): []i32 {\n"
                           "    return self.data[lo:hi];\n"
                           "  }\n"
                           "  func __len__(self: *const WS): usize {\n"
                           "    return 2usize;\n"
                           "  }\n"
                           "}\n"
                           "func main(w: WS): void {\n"
                           "  var r = w[1usize:2usize];\n"
                           "  var q = w[:];\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  node_t *vars[2];
  node_t *final_tree = pipeline_onion_run(sema, ast, "typecheck");
  ASSERT_NE(final_tree, nullptr);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u)
      << "slice fallback through '__slice__' must produce no diagnostics";
  ASSERT_EQ(collect_of_kind(final_tree, CLUX_NODE_STMT_VAR, vars, 2), 2u);
  clux_type_t *r_type = sema_get_node_type(sema, vars[0]);
  ASSERT_NE(r_type, nullptr);
  EXPECT_STREQ(clux_type_get_name(r_type), "[]i32");
  clux_type_t *q_type = sema_get_node_type(sema, vars[1]);
  ASSERT_NE(q_type, nullptr);
  EXPECT_STREQ(clux_type_get_name(q_type), "[]i32")
      << "omitted endpoints must fill defaults via '__len__' shadow";
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §3.15.4 非_const 接收者仅有 __const_slice__ 降级正测：self 形参
   safe_cast *WS → *const WS 加 const 吸收（安全方向）——零诊断；
   钩子返回 []i32 直接透传，r 锚点回填 []i32。 */
TEST(SemaCheckTest, MagicSliceConstOnlyHookDegradesInShadow) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class CW {\n"
                           "  data: [3]i32;\n"
                           "  func __const_slice__(self: *const CW, "
                           "lo: usize, hi: usize): []i32 {\n"
                           "    return self.data[lo:hi];\n"
                           "  }\n"
                           "}\n"
                           "func main(w: CW): void {\n"
                           "  var r = w[0usize:1usize];\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  node_t *vars[1];
  node_t *final_tree = pipeline_onion_run(sema, ast, "typecheck");
  ASSERT_NE(final_tree, nullptr);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u)
      << "degrading to '__const_slice__' must produce no diagnostics";
  ASSERT_EQ(collect_of_kind(final_tree, CLUX_NODE_STMT_VAR, vars, 1), 1u);
  clux_type_t *r_type = sema_get_node_type(sema, vars[0]);
  ASSERT_NE(r_type, nullptr);
  EXPECT_STREQ(clux_type_get_name(r_type), "[]i32");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §3.15.4 const 接收者（const 限定形参）仅有 __slice__：静态同构即产出
   丢 const 拒绝诊断——与 exec 层 magic_select_hook 逐字一致。 */
TEST(SemaCheckTest, MagicSliceConstReceiverCannotDropConst) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class OW {\n"
                           "  data: [3]i32;\n"
                           "  func __slice__(self: *OW, lo: usize, "
                           "hi: usize): []i32 {\n"
                           "    return self.data[lo:hi];\n"
                           "  }\n"
                           "}\n"
                           "func f(co: const OW): void {\n"
                           "  var r = co[0usize:1usize];\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(
      ctx, 1u, 0, "cannot drop 'const' to call '__slice__' on type 'OW'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §3.15.4 有 __slice__ 无 __len__ 且省略上界：check 影子层同构报错
   ——诊断与 exec 侧 exec_magic_slice_view 逐字一致。 */
TEST(SemaCheckTest, MagicSliceOmittedUpperBoundRequiresLen) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class SW {\n"
                           "  data: [3]i32;\n"
                           "  func __slice__(self: *SW, lo: usize, "
                           "hi: usize): []i32 {\n"
                           "    return self.data[lo:hi];\n"
                           "  }\n"
                           "}\n"
                           "func f(w: SW): void {\n"
                           "  var r = w[1usize:];\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(
      ctx, 1u, 0, "omitted upper bound requires '__len__' on type 'SW'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §3.15.4 slice 实参对第二/三形参静态交验（check_safe_cast_gap）：str
   对 usize 不可 safe_cast 吸收——诊断与引擎 safe_cast 失败文案逐字
   一致（exec 侧 exec 层同文案）。 */
TEST(SemaCheckTest, MagicSliceArgumentMismatchIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class AW {\n"
                           "  data: [3]i32;\n"
                           "  func __slice__(self: *AW, lo: usize, "
                           "hi: usize): []i32 {\n"
                           "    return self.data[lo:hi];\n"
                           "  }\n"
                           "}\n"
                           "func f(w: AW): void {\n"
                           "  var r = w[\"s\":2usize];\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "type 'str' cannot be safely cast to 'usize'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §3.15.4 双钩子皆缺：一次性派发链断，保留引擎原切片错误（内建
   slice 槽位 miss 的文案），非魔法硬错误。 */
TEST(SemaCheckTest, MagicSliceNoHooksKeepsOriginalSliceError) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class PS {\n"
                           "  v: i32;\n"
                           "}\n"
                           "func f(p: PS): void {\n"
                           "  var r = p[0usize:1usize];\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "type 'PS' does not support slicing");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §3.15.1 __add__ 派发正测：check 影子层交验签名后产出 rtype 的
   shadow value——零诊断；r 锚点回填钩子返回类型 i32。 */
TEST(SemaCheckTest, MagicBinaryFallbackInfersResultType) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class VA {\n"
                           "  v: i32;\n"
                           "  func __add__(self: *const VA, rhs: *const VA)"
                           ": i32 {\n"
                           "    return self.v + rhs.v;\n"
                           "  }\n"
                           "}\n"
                           "func main(x: VA, y: VA): void {\n"
                           "  var r = x + y;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  node_t *vars[1];
  node_t *final_tree = pipeline_onion_run(sema, ast, "typecheck");
  ASSERT_NE(final_tree, nullptr);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u)
      << "'__add__' fallback in shadow layer must produce no diagnostics";
  ASSERT_EQ(collect_of_kind(final_tree, CLUX_NODE_STMT_VAR, vars, 1), 1u);
  clux_type_t *r_type = sema_get_node_type(sema, vars[0]);
  ASSERT_NE(r_type, nullptr);
  EXPECT_STREQ(clux_type_get_name(r_type), "i32");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §3.15.1 比较族 __lt__/__ge__ 派发正测：rtype 为 bool 的钩子产出
   bool shadow——p/q 锚点均回填 bool。 */
TEST(SemaCheckTest, MagicBinaryLtGeInferBool) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class LT {\n"
                           "  v: i32;\n"
                           "  func __lt__(self: *const LT, rhs: *const LT)"
                           ": bool {\n"
                           "    return self.v < rhs.v;\n"
                           "  }\n"
                           "  func __ge__(self: *const LT, rhs: *const LT)"
                           ": bool {\n"
                           "    return self.v >= rhs.v;\n"
                           "  }\n"
                           "}\n"
                           "func main(x: LT, y: LT): void {\n"
                           "  var p = x < y;\n"
                           "  var q = x >= y;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  node_t *vars[2];
  node_t *final_tree = pipeline_onion_run(sema, ast, "typecheck");
  ASSERT_NE(final_tree, nullptr);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u)
      << "compare hooks returning bool must produce no diagnostics";
  ASSERT_EQ(collect_of_kind(final_tree, CLUX_NODE_STMT_VAR, vars, 2), 2u);
  clux_type_t *p_type = sema_get_node_type(sema, vars[0]);
  ASSERT_NE(p_type, nullptr);
  EXPECT_STREQ(clux_type_get_name(p_type), "bool");
  clux_type_t *q_type = sema_get_node_type(sema, vars[1]);
  ASSERT_NE(q_type, nullptr);
  EXPECT_STREQ(clux_type_get_name(q_type), "bool");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §3.15.1 rhs 指针交验：值形态右操作数在影子层造 *i32 ptr shadow，
   *i32 → *const i32 由 safe_cast 吸收——零诊断；r 锚点回填 i32。 */
TEST(SemaCheckTest, MagicBinaryRhsPointerShadowIsAccepted) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class RV {\n"
                           "  v: i32;\n"
                           "  func __add__(self: *const RV, "
                           "rhs: *const i32): i32 {\n"
                           "    return self.v + rhs.*;\n"
                           "  }\n"
                           "}\n"
                           "func main(x: RV): void {\n"
                           "  var r = x + 5;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  node_t *vars[1];
  node_t *final_tree = pipeline_onion_run(sema, ast, "typecheck");
  ASSERT_NE(final_tree, nullptr);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u)
      << "value-form rhs must be refed and absorbed by safe_cast";
  ASSERT_EQ(collect_of_kind(final_tree, CLUX_NODE_STMT_VAR, vars, 1), 1u);
  clux_type_t *r_type = sema_get_node_type(sema, vars[0]);
  ASSERT_NE(r_type, nullptr);
  EXPECT_STREQ(clux_type_get_name(r_type), "i32");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §3.15.2 比较族 bool 强制：__lt__ 返回 i32——静态同构产出诊断，
   与 exec 侧 exec_magic_require_bool 逐字一致。 */
TEST(SemaCheckTest, MagicBinaryCompareMustReturnBoolIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class CB {\n"
                           "  v: i32;\n"
                           "  func __lt__(self: *const CB, rhs: *const CB)"
                           ": i32 {\n"
                           "    return self.v;\n"
                           "  }\n"
                           "}\n"
                           "func main(x: CB, y: CB): void {\n"
                           "  var r = x < y;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(
      ctx, 1u, 0, "magic method '__lt__' on type 'CB' must return 'bool'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §3.15.1 无钩子链断：内建加法槽位 miss 后派发链断，保留引擎原
   运算错误（非魔法硬错误）——check 影子层与 exec 同构。 */
TEST(SemaCheckTest, MagicBinaryNoHooksKeepsOriginalOperatorError) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class PV {\n"
                           "  v: i32;\n"
                           "}\n"
                           "func main(x: PV, y: PV): void {\n"
                           "  var r = x + y;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "type 'PV' does not support operator '+'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 裁决固化：魔法方法也是方法——*T 接收者上可显式 member_call 调用
   __add__（不走魔法自动派发链，走 member_call 语法糖通道，接收者
   查找归一化 unwrap/deref 为既有独立决议）。零诊断；c 锚点回填 i32。
   显式调用按普通调用通道交验签名：self/rhs 形参用 *EP 与 p/y.& 的
   实形态精确匹配（*const 形参的 mismatch 见下例现状固化）。
   class 侧（#412）：成员默认 private，跨实例显式调用的钩子按需补
   pub；自动派发不经可见性门。 */
TEST(SemaCheckTest, MagicHookExplicitCallOnPointerReceiver) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class EP {\n"
                           "  v: i32;\n"
                           "  pub func __add__(self: *EP, rhs: *EP): i32 {\n"
                           "    return self.v + rhs.v;\n"
                           "  }\n"
                           "}\n"
                           "func main(x: EP, y: EP): void {\n"
                           "  var p = x.&;\n"
                           "  var c = p.__add__(y.&);\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  node_t *vars[2];
  node_t *final_tree = pipeline_onion_run(sema, ast, "typecheck");
  ASSERT_NE(final_tree, nullptr);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u)
      << "explicit __add__ member_call on a pointer receiver must stay"
         " silent at check";
  ASSERT_EQ(collect_of_kind(final_tree, CLUX_NODE_STMT_VAR, vars, 2), 2u);
  clux_type_t *c_type = sema_get_node_type(sema, vars[1]);
  ASSERT_NE(c_type, nullptr);
  EXPECT_STREQ(clux_type_get_name(c_type), "i32");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 现状固化：显式 member_call 走普通调用通道的精确签名交验——
   *const EP 形参不吃 x.& 产的 *EP（无 safe_cast 吸收），按
   "function argument N requires" 报参数 mismatch。与批D
   MagicCallConstReceiverSelfGapIsReported 同属 const 接收者
   语义缺口家族，待白皮书定夺，不改实现。 */
TEST(SemaCheckTest, MagicHookExplicitCallConstSelfMismatchIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class EPC {\n"
                           "  v: i32;\n"
                           "  pub func __add__(self: *const EPC,"
                           " rhs: *const EPC): i32 {\n"
                           "    return self.v + rhs.v;\n"
                           "  }\n"
                           "}\n"
                           "func main(x: EPC, y: EPC): void {\n"
                           "  var p = x.&;\n"
                           "  var c = p.__add__(y.&);\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx,
                    1u,
                    0,
                    "function argument 1 requires type '*const EPC',"
                    " got '*EPC'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §3.15.2 __neg__ 派发正测：一元减回退钩子后产出 rtype shadow——
   零诊断；r 锚点回填钩子返回类型 i32。 */
TEST(SemaCheckTest, MagicPrefixFallbackInfersReturnType) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class NG {\n"
                           "  v: i32;\n"
                           "  func __neg__(self: *const NG): i32 {\n"
                           "    return -self.v;\n"
                           "  }\n"
                           "}\n"
                           "func main(x: NG): void {\n"
                           "  var r = -x;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  node_t *vars[1];
  node_t *final_tree = pipeline_onion_run(sema, ast, "typecheck");
  ASSERT_NE(final_tree, nullptr);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u)
      << "'__neg__' fallback in shadow layer must produce no diagnostics";
  ASSERT_EQ(collect_of_kind(final_tree, CLUX_NODE_STMT_VAR, vars, 1), 1u);
  clux_type_t *r_type = sema_get_node_type(sema, vars[0]);
  ASSERT_NE(r_type, nullptr);
  EXPECT_STREQ(clux_type_get_name(r_type), "i32");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §3.15.2 __not__ bool 强制：返回 i32——静态同构产出诊断，与
   exec 侧 exec_magic_require_bool 逐字一致。 */
TEST(SemaCheckTest, MagicPrefixNotMustReturnBoolIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class NB {\n"
                           "  v: i32;\n"
                           "  func __not__(self: *const NB): i32 {\n"
                           "    return self.v;\n"
                           "  }\n"
                           "}\n"
                           "func main(x: NB): void {\n"
                           "  var r = !x;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(
      ctx, 1u, 0, "magic method '__not__' on type 'NB' must return 'bool'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §3.15.2 __assign__ 派发正测：check 影子层影子验签（self 值形态造
   *AS shadow 对 param0 交验、rhs *AS → *const const 吸收、rtype VOID）
   ——零诊断；值形态与指针形态 rhs 均交验通过。 */
TEST(SemaCheckTest, MagicAssignFallbackSignatureChecksPass) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class AS {\n"
                           "  v: i32;\n"
                           "  func __assign__(self: *AS, rhs: *const AS)"
                           ": void {\n"
                           "    self.v = rhs.v;\n"
                           "  }\n"
                           "}\n"
                           "func main(x: AS, y: AS): void {\n"
                           "  x = y;\n"
                           "  x = y.&;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  node_t *final_tree = pipeline_onion_run(sema, ast, "typecheck");
  ASSERT_NE(final_tree, nullptr);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u)
      << "'__assign__' shadow verification must produce no diagnostics for "
         "both value-form and pointer-form rhs";
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §3.15.2 param1 缺失：__assign__ 只有 self 形参——静态同构产出
   "takes too few arguments" 诊断，与 exec 层契约一致。 */
TEST(SemaCheckTest, MagicAssignTakesTooFewArgumentsIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class TF {\n"
                           "  v: i32;\n"
                           "  func __assign__(self: *TF): void {\n"
                           "    self.v = 1;\n"
                           "  }\n"
                           "}\n"
                           "func main(x: TF, y: TF): void {\n"
                           "  x = y;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(
      ctx,
      1u,
      0,
      "magic method '__assign__' on type 'TF' takes too few arguments");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §3.15.2 void 强制：__assign__ 返回 i32——静态同构产出诊断，与
   exec 侧 exec_magic_assign_view 逐字一致。 */
TEST(SemaCheckTest, MagicAssignMustReturnVoidIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class NVX {\n"
                           "  v: i32;\n"
                           "  func __assign__(self: *NVX, rhs: *const NVX)"
                           ": i32 {\n"
                           "    return self.v;\n"
                           "  }\n"
                           "}\n"
                           "func main(x: NVX, y: NVX): void {\n"
                           "  x = y;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(
      ctx, 1u, 0, "magic method '__assign__' on type 'NVX' must return 'void'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §3.15.2 self 交验失败：self 形参 *i32，target 影子 *SG 经
   check_safe_cast_gap 拒绝（pointee 不匹配）。 */
TEST(SemaCheckTest, MagicAssignSelfGapIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class SG {\n"
                           "  v: i32;\n"
                           "  func __assign__(self: *i32, rhs: *const SG)"
                           ": void {\n"
                           "  }\n"
                           "}\n"
                           "func main(x: SG, y: SG): void {\n"
                           "  x = y;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "cannot safely cast '*SG' to '*i32'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §3.15.2 rhs 交验失败：rhs 形参 *const i32，rhs 影子 *RG 拒绝
   （pointee 不匹配，*const 吸收不救点积类型差异）。 */
TEST(SemaCheckTest, MagicAssignRhsGapIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class RG {\n"
                           "  v: i32;\n"
                           "  func __assign__(self: *RG, rhs: *const i32)"
                           ": void {\n"
                           "  }\n"
                           "}\n"
                           "func main(x: RG, y: RG): void {\n"
                           "  x = y;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "cannot safely cast '*RG' to '*const i32'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §3.15.2 const 目标链断 + check 层 const 写保护：const 限定形参不
   走 __assign__ 派发（写保护不被钩子层撕毁），链断落回原通道——
   class 严格相等（#412）下 CS → const CS 不再走 struct 鸭子 cast，
   保护在 safe_cast 阶段即以 cast 错误浮出（struct 宿主时为
   EXPR_ASSIGN 的 const 静态检查文案）。非 void 钩子探针保持静默
   （无 "must return 'void'" 诊断）即证明派发未发生。 */
TEST(SemaCheckTest, MagicAssignConstTargetBypassesHook) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class CS {\n"
                           "  v: i32;\n"
                           "  func __assign__(self: *CS, rhs: *const CS)"
                           ": i32 {\n"
                           "    return self.v;\n"
                           "  }\n"
                           "}\n"
                           "func f(co: const CS, y: CS): void {\n"
                           "  co = y;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(
      ctx, 1u, 0, "type 'CS' cannot be safely cast to 'const CS'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* const 静态检查基础面：const 标量赋值拒绝（文案与运行期一致）、
   volatile 放行、const volatile 链含 const 即拒。 */
TEST(SemaCheckTest, ConstAssignStaticCheckBasics) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(co: const i32, vo: volatile i32,"
                           " cv: const volatile i32): void {\n"
                           "  co = 1;\n"
                           "  vo = 2;\n"
                           "  cv = 3;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  /* co: 形参无 DFA 条目（天然已赋）→ 拒；vo: 限定链无 const → 放行；
     cv: 链含 const → 拒。 */
  EXPECT_EQ(sema_walk(sema, ast), -1);
  ASSERT_EQ(clux_context_diag_count(ctx), 2u);
  expect_diag_count(ctx, 2u, 0, "cannot assign to a value of type 'const i32'");
  expect_diag_count(
      ctx, 2u, 1, "cannot assign to a value of type 'const volatile i32'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* const TDZ 首赋值豁免：无初值 const 局部变量首次赋值放行（对齐运行期
   context_assign 的 TDZ 旁路），第二次赋值拒绝。 */
TEST(SemaCheckTest, ConstAssignTdzFirstAssignmentExempt) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(): void {\n"
                           "  var x: const i32;\n"
                           "  x = 5;\n"
                           "  x = 6;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "cannot assign to a value of type 'const i32'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* const 复合赋值同样拒绝：+= 读取并写回，运行期也经 context_assign
   的 const 检查。 */
TEST(SemaCheckTest, ConstAssignCompoundRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(c: const i32): void {\n"
                           "  c += 2;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "cannot assign to a value of type 'const i32'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 模块级 const var 赋值拒绝：模块级不参与 DFA（无条目视为已赋），
   无 TDZ 豁免。 */
TEST(SemaCheckTest, ConstAssignModuleVarRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "var m: const i32 = 1;\n"
                           "func f(): void {\n"
                           "  m = 2;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "cannot assign to a value of type 'const i32'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §3.15.2 初始化不派发：var 声明不经 EXPR_ASSIGN 通道——非 void
   __assign__ 探针钩子保持静默，零诊断。 */
TEST(SemaCheckTest, MagicAssignNotUsedForInitialization) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class IN {\n"
                           "  v: i32;\n"
                           "  func __assign__(self: *IN, rhs: *const IN)"
                           ": i32 {\n"
                           "    return self.v;\n"
                           "  }\n"
                           "}\n"
                           "func main(y: IN): void {\n"
                           "  var b: IN = y;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  node_t *final_tree = pipeline_onion_run(sema, ast, "typecheck");
  ASSERT_NE(final_tree, nullptr);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u)
      << "var initialization must not dispatch '__assign__'";
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* §3.15.2 复合赋值不派发 __assign__：x += y 运算回退走 __add__
   （批#380 通道）；非 void __assign__ 探针钩子保持静默——零诊断。 */
TEST(SemaCheckTest, MagicAssignNotUsedForCompoundAssign) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class CA {\n"
                           "  v: i32;\n"
                           "  func __add__(self: *const CA, rhs: *const CA)"
                           ": i32 {\n"
                           "    return self.v + rhs.v;\n"
                           "  }\n"
                           "  func __assign__(self: *CA, rhs: *const CA)"
                           ": i32 {\n"
                           "    return self.v;\n"
                           "  }\n"
                           "}\n"
                           "func main(x: CA, y: CA): void {\n"
                           "  x += y;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  node_t *final_tree = pipeline_onion_run(sema, ast, "typecheck");
  ASSERT_NE(final_tree, nullptr);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u)
      << "'+=' must dispatch '__add__', not '__assign__'";
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 场景: 无 __assign__ 钩子的 class——check_magic_assign_once 链断
        （is_method 为假返回 NULL），同型赋值走原 safe_cast 判定
   预期: 零诊断——钩子查找 miss 不得把好赋值误报为错误 */
TEST(SemaCheckTest, MagicAssignNoHookClassPureAssignFallsBack) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class NH {\n"
                           "  v: i32;\n"
                           "}\n"
                           "func main(x: NH, y: NH): void {\n"
                           "  x = y;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  node_t *final_tree = pipeline_onion_run(sema, ast, "typecheck");
  ASSERT_NE(final_tree, nullptr);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u)
      << "a hookless class assign must chain-break to safe_cast, which "
         "accepts the same type";
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 场景: 类型别名作 rhs——`x = Alias` 中 Alias 在值命名空间不可解析，
        check_expr 产 NULL（或类型族值），check_magic_assign_once 入参
        守卫对其链断返回 NULL，原通道亦不出诊断（类型名不在值空间）
   预期（现状固化）: 零诊断——守卫链断不产生 '__assign__' 侧报错 */
TEST(SemaCheckTest, MagicAssignOpaqueRhsValueShortCircuitsHook) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class AS {\n"
                           "  v: i32;\n"
                           "  func __assign__(self: *AS, rhs: *const AS)"
                           ": void {\n"
                           "    return;\n"
                           "  }\n"
                           "}\n"
                           "type Alias = i32;\n"
                           "func main(x: AS): void {\n"
                           "  x = Alias;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  node_t *final_tree = pipeline_onion_run(sema, ast, "typecheck");
  (void)final_tree;
  EXPECT_EQ(clux_context_diag_count(ctx), 0u)
      << "the opaque/NULL-value guard must chain-break silently: no hook "
         "diagnostic and no cast diagnostic for a type-alias rhs";
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* ---- 类型别名透明性（#383）：别名 Value 名在所有消费点解析到事实 type ----
   （check_type_find 经 scope 解引用 type-value；诊断消息与具体类型逐字一致） */

/* 别名形参消费：f(x: A) 接受 i32 实参——A 事实 type 为 i32。 */
TEST(SemaCheckTest, AliasParamAcceptsFactTypeValue) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "type A = i32;\n"
                           "export func f(x: A): void {\n"
                           "  return;\n"
                           "}\n"
                           "func main(): void {\n"
                           "  f(1);\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 别名形参拒绝异型实参：f(1.0f64) 报参数类型不匹配，消息中报事实 type。 */
TEST(SemaCheckTest, AliasParamRejectsMismatchedValue) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "type A = i32;\n"
                           "func f(x: A): void {\n"
                           "  return;\n"
                           "}\n"
                           "func main(): void {\n"
                           "  f(1.0f64);\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx,
                    1u,
                    0,
                    "function argument 0 requires type 'i32', "
                    "got 'f64'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 对照组：具体类型形参 g(x: i32) 收 1.0f64——消息与别名场景逐字一致。 */
TEST(SemaCheckTest, ConcreteParamMismatchControl) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func g(x: i32): void {\n"
                           "  return;\n"
                           "}\n"
                           "func main(): void {\n"
                           "  g(1.0f64);\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx,
                    1u,
                    0,
                    "function argument 0 requires type 'i32', "
                    "got 'f64'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 别名标注 var 的赋值消费：var a: A = 1 后 a = 2 放行。 */
TEST(SemaCheckTest, AliasVarAssignCompatible) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "type A = i32;\n"
                           "func main(): void {\n"
                           "  var a: A = 1;\n"
                           "  a = 2;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 别名标注 var 的负向消费：a = 1.0f64 报 safe_cast 错误（事实 type i32）。 */
TEST(SemaCheckTest, AliasVarAssignMismatchRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "type A = i32;\n"
                           "func main(): void {\n"
                           "  var a: A = 1;\n"
                           "  a = 1.0f64;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "cannot safely cast 'f64' to 'i32'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 魔法签名中的别名遵循 C 风格声明顺序：struct 方法签名在 struct 声明处
   解析，其后定义的别名（type SA = S）不可见——报 undeclared 而非静默。 */
TEST(SemaCheckTest, AliasInMagicSignatureRequiresDeclarationBeforeUse) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class S {\n"
                           "  v: i32;\n"
                           "  func __assign__(self: *S, rhs: *const SA)"
                           ": void {\n"
                           "    return;\n"
                           "  }\n"
                           "}\n"
                           "type SA = S;\n"
                           "func main(x: S, y: S): void {\n"
                           "  x = y;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "undeclared type 'SA'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 魔法签名 rhs 形参用标量别名：签名解析到事实 type *const i32，struct
   rhs 赋值报 cast 错误——证明别名在魔法签名中透明到事实 type。 */
TEST(SemaCheckTest, AliasInMagicSignatureResolvesToFactType) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "type IA = i32;\n"
                           "class S {\n"
                           "  v: i32;\n"
                           "  func __assign__(self: *S, rhs: *const IA)"
                           ": void {\n"
                           "    return;\n"
                           "  }\n"
                           "}\n"
                           "func main(x: S, y: S): void {\n"
                           "  x = y;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "cannot safely cast '*S' to '*const i32'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 魔法签名对照：具体类型签名 + 跨型 rhs——class T 值赋给 S 变量被拒。 */
TEST(SemaCheckTest, MagicAssignCrossTypeRejectedControl) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class S {\n"
                           "  v: i32;\n"
                           "  func __assign__(self: *S, rhs: *const S)"
                           ": void {\n"
                           "    return;\n"
                           "  }\n"
                           "}\n"
                           "class T {\n"
                           "  w: i32;\n"
                           "}\n"
                           "func main(x: S, t: T): void {\n"
                           "  x = t;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "cannot safely cast '*T' to '*const S'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* ---------- __call__ 调用魔法方法（批D） ---------- */

/* 正例：带 __call__ 的 class 值调用零诊断；返回类型 shadow 正确
   登记——var r 标注消费放行。指针形态 callee 不再派发（见下例）。 */
TEST(SemaCheckTest, MagicCallSignatureChecksPass) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class CC1 {\n"
                           "  v: i32;\n"
                           "  func __call__(self: *const CC1, a: i32)"
                           ": i32 {\n"
                           "    return self.v + a;\n"
                           "  }\n"
                           "}\n"
                           "func main(x: CC1): void {\n"
                           "  var r: i32 = x(5);\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 指针形态 callee：严格适用 class 本体 T，指针不自动解引用派发。
   check 层对 PTR callee 返回 NULL 降级沉默（check_call_value 对
   class callee 非 FUNC 同样沉默）——check 零诊断放行，错误由
   exec 运行期报出（见 ExecLiteralTest.MagicCallPointerCalleeDoesNotDispatch）。 */
TEST(SemaCheckTest, MagicCallPointerCalleeStaysSilentAtCheck) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class CC2 {\n"
                           "  v: i32;\n"
                           "  func __call__(self: *const CC2, a: i32)"
                           ": i32 {\n"
                           "    return self.v + a;\n"
                           "  }\n"
                           "}\n"
                           "func main(x: CC2): void {\n"
                           "  var p: *CC2 = x.&;\n"
                           "  var q: i32 = p(6);\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 实参个数不足：期望 pcount=3（含 self）、实收 argc+1=2——复数措辞。 */
TEST(SemaCheckTest, MagicCallTooFewArgumentsIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class CA {\n"
                           "  v: i32;\n"
                           "  func __call__(self: *const CA, a: i32,"
                           " b: i32): void {\n"
                           "    return;\n"
                           "  }\n"
                           "}\n"
                           "func main(x: CA): void {\n"
                           "  x(1);\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "function expects 3 arguments, got 2");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 实参个数过多且 pcount==1：单数措辞 "argument"（got 锚定 argc+1 含 self）。 */
TEST(SemaCheckTest, MagicCallTooManyArgumentsSingularIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class CB {\n"
                           "  v: i32;\n"
                           "  func __call__(self: *const CB): void {\n"
                           "    return;\n"
                           "  }\n"
                           "}\n"
                           "func main(x: CB): void {\n"
                           "  x(1);\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "function expects 1 argument, got 2");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 实参类型不匹配：严格判等拒绝，锚定从用户实参 1 起（self 占位 0）。 */
TEST(SemaCheckTest, MagicCallArgumentTypeMismatchIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class CM {\n"
                           "  v: i32;\n"
                           "  func __call__(self: *const CM, a: i32)"
                           ": void {\n"
                           "    return;\n"
                           "  }\n"
                           "}\n"
                           "func main(x: CM): void {\n"
                           "  x(1.0f64);\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(
      ctx, 1u, 0, "function argument 1 requires type 'i32', got 'f64'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* const 接收者对非 const self 形参：safe_cast gap 诊断，
   消息与运行期 ptr_safe_cast 一致（协变方向单向门）。 */
TEST(SemaCheckTest, MagicCallConstReceiverSelfGapIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class KC {\n"
                           "  v: i32;\n"
                           "  func __call__(self: *KC): void {\n"
                           "    return;\n"
                           "  }\n"
                           "}\n"
                           "func f(co: const KC): void {\n"
                           "  co();\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "cannot safely cast '*const KC' to '*KC'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 无 __call__ 的 class callee：降级 check_call_value 原路径，
   非 FUNC 沉默（现状固化探针）。 */
TEST(SemaCheckTest, MagicCallNoHookClassCalleeStaysSilent) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class NH {\n"
                           "  v: i32;\n"
                           "}\n"
                           "func main(y: NH): void {\n"
                           "  y(1);\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* void 返回 __call__：rtype seal 后产 void shadow 前降级返回 NULL，
   语句调用零诊断。 */
TEST(SemaCheckTest, MagicCallVoidReturnResultIsNotUsable) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class CV {\n"
                           "  v: i32;\n"
                           "  func __call__(self: *const CV, a: i32)"
                           ": void {\n"
                           "    return;\n"
                           "  }\n"
                           "}\n"
                           "func main(x: CV): void {\n"
                           "  x(1);\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 返回类型 shadow 登记经 var 标注消费验证：i32 标注放行，
   f64 标注报 i32→f64 的 safe_cast 错误。 */
TEST(SemaCheckTest, MagicCallReturnTypeFeedsVarInference) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class RC {\n"
                           "  v: i32;\n"
                           "  func __call__(self: *const RC, a: i32)"
                           ": i32 {\n"
                           "    return a;\n"
                           "  }\n"
                           "}\n"
                           "func main(x: RC): void {\n"
                           "  var r: i32 = x(5);\n"
                           "  var bad: f64 = x(6);\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "cannot safely cast 'i32' to 'f64'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* ---------- #len 内建 + __len__ 魔法派发（批E，check_len_value） ---------- */

/* 正例：slice/array/str 三内建形态 + class 本体钩子形态均产
   usize 影子——var 标注消费放行；*const self 形参由 safe_cast 吸收。
   指针形态 *T 不在正例内（不剥层派发，见负例）。 */
TEST(SemaCheckTest, MagicLenSignatureChecksPass) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class WIN {\n"
                           "  v: i32;\n"
                           "  func __len__(self: *const WIN): usize {\n"
                           "    return 4usize;\n"
                           "  }\n"
                           "}\n"
                           "func main(w: WIN, s: []i32, arr: [3]i32,"
                           " t: str): void {\n"
                           "  var a: usize = #len(w);\n"
                           "  var b: usize = #len(s);\n"
                           "  var c: usize = #len(arr);\n"
                           "  var d: usize = #len(t);\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 负例：#len(*WIN) 指针实参不剥层派发（严格适用 class 本体 T），
   check 层按内建非法实参诊断——与 exec 运行期文案逐字一致。 */
TEST(SemaCheckTest, MagicLenPointerArgumentIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class WINP {\n"
                           "  v: i32;\n"
                           "  func __len__(self: *const WINP): usize {\n"
                           "    return 4usize;\n"
                           "  }\n"
                           "}\n"
                           "func main(p: *WINP): void {\n"
                           "  var e: usize = #len(p);\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx,
                    1u,
                    0,
                    "builtin '#len' requires a slice, array, string, or"
                    " a struct with '__len__', got '*WINP'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* __len__ 返回 bool：白皮书签名为 (self: *const T) -> usize，
   非 usize rtype 在钩子签名交验时诊断（与 exec 层同文案）。 */
TEST(SemaCheckTest, MagicLenNonUsizeReturnIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class LB {\n"
                           "  v: i32;\n"
                           "  func __len__(self: *const LB): bool {\n"
                           "    return true;\n"
                           "  }\n"
                           "}\n"
                           "func main(w: LB): void {\n"
                           "  var n: usize = #len(w);\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(
      ctx, 1u, 0, "magic method '__len__' on type 'LB' must return 'usize'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* __len__ 携带多余形参：个数锚定 1（仅 self），多余即按调用签名
   交验拒绝——pcount=2、实收 1（#len 无用户实参）。 */
TEST(SemaCheckTest, MagicLenExtraParamIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class LP {\n"
                           "  v: i32;\n"
                           "  func __len__(self: *const LP, x: i32)"
                           ": usize {\n"
                           "    return 4usize;\n"
                           "  }\n"
                           "}\n"
                           "func main(w: LP): void {\n"
                           "  var n: usize = #len(w);\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "function expects 2 arguments, got 1");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* const 接收者对非 const self 形参：const KWL 实参前置为 *const KWL
   shadow，对 *KWL self 走 check_safe_cast_gap——协变方向单向门拒绝
   （与批D MagicCallConstReceiverSelfGapIsReported 同款）。 */
TEST(SemaCheckTest, MagicLenConstReceiverSelfGapIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class KWL {\n"
                           "  v: i32;\n"
                           "  func __len__(self: *KWL): usize {\n"
                           "    return 4usize;\n"
                           "  }\n"
                           "}\n"
                           "func f(co: const KWL): void {\n"
                           "  var n: usize = #len(co);\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "cannot safely cast '*const KWL' to '*KWL'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* #len(整数)：非 len 可用形态在 check 层即报与运行期逐字一致的
   内建错误（错误值经表达式通道浮出为诊断）。 */
TEST(SemaCheckTest, MagicLenIntArgumentIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func main(): void {\n"
                           "  var n: usize = #len(5);\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(
      ctx,
      1u,
      0,
      "builtin '#len' requires a slice, array, string, or a struct with "
      "'__len__', got 'i32'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* ---- 生命周期隐式构造退化（§3.15.5 批F-2）：异型源 + 单参 __init__ ---- */

/* 四槽齐用异型名字叶源（var/实参/返回/字段）全部退化为隐式构造调用
   后，全管线（raii 退化 + flowcheck/check）零诊断——$f$N 钩子调用经
   fixpoint 尾段 {__init__, __init_copy__} 豁免 TDZ 层1，$tmp$init$N
   被 $ 前缀豁免，退化产物 check 干净。 */
/* 批 3（2026-12-07）：宿主保持 struct——form 2 名字源隐式构造的四槽
   放行站共用 check_implicit_init_hit 谓词（目标 kind STRUCT 单宿主 +
   clux_class_is_method 查表），且设计不变式「check 放行面 ⊆ raii 退化
   面」要求 raii raii_implicit_init_hook 同步双宿主；class 通道扩展属独立
   能力批（engine class 三表 API + typecheck 谓词 + raii INIT_SINGLE 退化
   三处联动），struct 删除批（#420）前须裁决 class 是否保留 form 2
   能力。 */
TEST(SemaCheckTest, LifecycleImplicitInitProgramChecksClean) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class Res {\n"
                           "  v: i32;\n"
                           "  func __init__(self: *out Res, n: i32): void {\n"
                           "    self.v = n;\n"
                           "    return;\n"
                           "  }\n"
                           "  func __init_copy__(self: *out Res, src: *Res): "
                           "void {\n"
                           "    self.v = src.v;\n"
                           "    return;\n"
                           "  }\n"
                           "  func __dispose__(self: *Res): void { "
                           "return; }\n"
                           "}\n"
                           "class Outer {\n"
                           "  r: Res;\n"
                           "  w: i32;\n"
                           "}\n"
                           "export func g(r: Res): void { return; }\n"
                           "export func f(n: i32): Res {\n"
                           "  var a: Res = n;\n"
                           "  g(n);\n"
                           "  var o: Outer = .Outer{ .Res{ n }, n };\n"
                           "  return n;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 保守直通面全管线零诊断：钩子形状不资格（0 参/2 参 __init__、值
   self）时同型源 memcpy 位拷贝直通（2026-12-04 裁决：无 __init_copy__
   不拒绝）——check 层对直通产物不产诊断。 */
TEST(SemaCheckTest, LifecycleImplicitInitConservativePassthroughChecksClean) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class W0 {\n"
                           "  v: i32;\n"
                           "  func __init__(self: *out W0): void {\n"
                           "    self.v = 0;\n"
                           "    return;\n"
                           "  }\n"
                           "}\n"
                           "class W2 {\n"
                           "  v: i32;\n"
                           "  func __init__(self: *out W2, a: i32, b: i32): "
                           "void {\n"
                           "    self.v = a;\n"
                           "    return;\n"
                           "  }\n"
                           "}\n"
                           "class WV {\n"
                           "  v: i32;\n"
                           "  func __init__(self: *out WV, n: i32): void {\n"
                           "    self.v = n;\n"
                           "    return;\n"
                           "  }\n"
                           "}\n"
                           "export func f(x: W0, y: W2, z: WV): void {\n"
                           "  var a: W0 = x;\n"
                           "  var b: W2 = y;\n"
                           "  var c: WV = z;\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* ---- 批 #402（补F-3 欠账）：到位位置构造 typecheck 三槽放行/拒绝 ---- */

/* form 3 同型位置构造三槽齐用：var 初值构造（var 槽直捕获）、实参站
   构造（按形参判位）、return 构造（前置 return_type）、字段槽构造
   （var VALUE 一层构造按字段名判位）——typecheck 四放行站放行后 raii
   退化产物经全管线零诊断（钩子形参交验由 flowcheck 承接）。 */
TEST(SemaCheckTest, LifecycleConstructThreeSlotProgramChecksClean) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class Res {\n"
                           "  v: i32;\n"
                           "  func __init__(self: *out Res, n: i32): void {\n"
                           "    self.v = n;\n"
                           "    return;\n"
                           "  }\n"
                           "  func __dispose__(self: *Res): void {\n"
                           "    return;\n"
                           "  }\n"
                           "}\n"
                           "class Outer {\n"
                           "  r: Res;\n"
                           "  w: i32;\n"
                           "}\n"
                           "export func g(r: Res): void { return; }\n"
                           "export func f(n: i32): Res {\n"
                           "  var o: Outer = .Outer{ .Res{ n }, n };\n"
                           "  g(.Res{ n });\n"
                           "  return .Res{ n };\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 具名字段构造与钩子互斥（白皮书 §3.15 L630）：var 槽到位目标即使
   判位成立（slot_target == T），具名元素仍拒绝——有 __init__ 的类型
   初始化必须经钩子协议到位。 */
TEST(SemaCheckTest, LifecycleConstructNamedFieldsWithHookIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class Res {\n"
                           "  v: i32;\n"
                           "  func __init__(self: *out Res, n: i32): void {\n"
                           "    return;\n"
                           "  }\n"
                           "}\n"
                           "func f(n: i32): void {\n"
                           "  var r: Res = .Res{ .v = n };\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx,
                    1u,
                    0,
                    "cannot construct 'Res' with named fields: '__init__' "
                    "is present");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 非构造初值不继承 var 目标位（#402 真 bug 回归，批 3 #420 改写）：
   var o: Outer = g(.Outer{...}) 初值是调用而非构造——嵌套在调用实参
   里的 .Res{ n } 在 struct 通道曾无到位目标位（修复前静默通过且 raii
   fields plan 永不拆包）。批 3 struct 三表删除后宿主切 class：位置
   构造 ≡ __init__ 调用，实参天然携带形参目标位，「无到位目标」泄漏
   模式在 class 协议下结构性不存在——本例改写为 class 宿主下该源
   全管线零诊断的结构性证明。 */
TEST(SemaCheckTest, LifecycleConstructNonConstructInitNoTargetLeakIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class Res {\n"
                           "  v: i32;\n"
                           "  func __init__(self: *out Res, n: i32): void {\n"
                           "    self.v = n;\n"
                           "    return;\n"
                           "  }\n"
                           "}\n"
                           "class Outer {\n"
                           "  r: Res;\n"
                           "  w: i32;\n"
                           "}\n"
                           "export func g(o: Outer): Outer { return o; }\n"
                           "export func f(n: i32): void {\n"
                           "  var o: Outer = g(.Outer{ .Res{ n }, n });\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* form 4 匿名字段源 check 层零诊断且不崩溃（#402 修复二回归）：
   var o: Outer = .Outer{ .r = .{ .m = n }, .w = n }——typecheck 字段槽
   gap 判定对匿名构造源 values[idx] NULL 曾直接 clux_value_get_type(NULL)
   解引用 SEH 0xc0000005 崩溃；修复后 NULL 守卫维持历史 !value 静默
   放行（check_safe_cast_gap 的 !value 早退，不扩大放行面），raii
   退化面内全管线零诊断。批 3（2026-12-07）：宿主保持 struct——class
   按 §5.16.1-2 全面禁止具名字段构造，form 4 匿名源场景（具名字段槽
   + 匿名构造）在 class 协议下不可表达，本例属 struct 通道专属回归
   面，随 #420 struct 删除批一并处置。 */
TEST(SemaCheckTest, LifecycleConstructForm4FieldChecksClean) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast =
      parse_clux(a,
                 &p,
                 "struct Inner {\n"
                 "  m: i32;\n"
                 "}\n"
                 "struct Res {\n"
                 "  v: i32;\n"
                 "  func __init__(self: *out Res, src: Inner): void {\n"
                 "    self.v = src.m;\n"
                 "    return;\n"
                 "  }\n"
                 "  func __dispose__(self: *Res): void {\n"
                 "    return;\n"
                 "  }\n"
                 "}\n"
                 "struct Outer {\n"
                 "  r: Res;\n"
                 "  w: i32;\n"
                 "}\n"
                 "export func f(n: i32): void {\n"
                 "  var o: Outer = .Outer{ .r = .{ .m = n }, .w = "
                 "n };\n"
                 "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* ---- #411：class 位置构造协议（§5.16.1-2/§5.16.5-4/§5.16.8-7） ----
   .C{args} 语义期按合成 __init__ 签名交验：个数/类型错按构造签名报，
   具名元素与钩子互斥拒绝；class 字段槽只允许内层位置构造/同类型值，
   字面异型直通拒绝并给指引。struct 构造两形态不受影响（回归由
   LifecycleConstruct* 组覆盖）。 */

/* 位置构造按合成 __init__(self: *out P, x: i32, y: str) 签名交验通过。 */
TEST(SemaCheckTest, ClassConstructPositionalSignatureChecksClean) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class P {\n"
                           "  x: i32;\n"
                           "  y: str;\n"
                           "}\n"
                           "export func f(): void {\n"
                           "  var p: P = .P{ 1, \"a\" };\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 具名元素与 __init__ 互斥拒绝（与 struct 侧同文案）。 */
TEST(SemaCheckTest, ClassConstructNamedFieldsIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class P {\n"
                           "  x: i32;\n"
                           "}\n"
                           "func f(): void {\n"
                           "  var p: P = .P{ .x = 1 };\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx,
                    1u,
                    0,
                    "cannot construct 'P' with named fields: '__init__' "
                    "is present");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 缺参按 __init__ 签名报个数错。 */
TEST(SemaCheckTest, ClassConstructTooFewArgsIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class P {\n"
                           "  x: i32;\n"
                           "  y: str;\n"
                           "}\n"
                           "func f(): void {\n"
                           "  var p: P = .P{ 1 };\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(
      ctx, 1u, 0, "constructor of class 'P' expects 2 arguments, got 1");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 多参按 __init__ 签名报个数错。 */
TEST(SemaCheckTest, ClassConstructTooManyArgsIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class P {\n"
                           "  x: i32;\n"
                           "}\n"
                           "func f(): void {\n"
                           "  var p: P = .P{ 1, 2 };\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(
      ctx, 1u, 0, "constructor of class 'P' expects 1 argument, got 2");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 实参类型不符按 __init__ 签名报类型错。 */
TEST(SemaCheckTest, ClassConstructArgTypeMismatchIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class P {\n"
                           "  x: i32;\n"
                           "  y: str;\n"
                           "}\n"
                           "func f(): void {\n"
                           "  var p: P = .P{ 1, 2 };\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx,
                    1u,
                    0,
                    "constructor argument 2 of class 'P' requires type "
                    "'str', got 'i32'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* struct 字段槽持有 class 字段：字面异型直通拒绝并给指引
   （§5.16.5-4/§5.16.8-7）。 */
TEST(SemaCheckTest, ClassFieldSlotLiteralIsRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class P {\n"
                           "  x: i32;\n"
                           "}\n"
                           "struct Outer {\n"
                           "  p: P;\n"
                           "  w: i32;\n"
                           "}\n"
                           "func f(): void {\n"
                           "  var o: Outer = .Outer{ .p = 1, .w = 2 };\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx,
                    1u,
                    0,
                    "class field of type 'P' must be initialized by "
                    "positional construction 'P{...}' or a same-type value");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* class 字段槽两合法来源之一：内层位置构造（经 __init__）放行。 */
TEST(SemaCheckTest, ClassFieldSlotInnerConstructPasses) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class P {\n"
                           "  x: i32;\n"
                           "}\n"
                           "struct Outer {\n"
                           "  p: P;\n"
                           "  w: i32;\n"
                           "}\n"
                           "export func f(): void {\n"
                           "  var o: Outer = .Outer{ .p = .P{ 1 }, .w = 2 };\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* class 字段槽两合法来源之二：同类型值（经 __init_copy__）放行。 */
TEST(SemaCheckTest, ClassFieldSlotSameTypeValuePasses) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class P {\n"
                           "  x: i32;\n"
                           "}\n"
                           "struct Outer {\n"
                           "  p: P;\n"
                           "  w: i32;\n"
                           "}\n"
                           "export func f(q: P): void {\n"
                           "  var o: Outer = .Outer{ .p = q, .w = 2 };\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* ---- #412：class 可见性二元制（§5.16.2）+ class 严格相等（§6.2） ----
   成员节点 pub 标志消费：pub 名单装 engine 类型，三成员通道（"." /
   obj.m() 糖）按类外上下文判定；类外触达私有成员报 private 诊断
   （命中后指明成员与宿主，不假装 not found）。class 身份制判等下
   class↔class/class↔struct 隐式互赋天然双向拒绝；struct 鸭子域不受
   影响（§6.2 鸭子域收窄）。 */

/* 私有字段类外读："." 通道命中 private 门（§5.16.2-1）。 */
TEST(SemaCheckTest, ClassPrivateFieldOutsideClassIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class P {\n"
                           "  x: i32;\n"
                           "}\n"
                           "func f(): void {\n"
                           "  var p: P = .P{ 1 };\n"
                           "  var v: i32 = p.x;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "member 'x' of class 'P' is private");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* pub 字段类外读：公开名单放行（§5.16.2-1）。 */
TEST(SemaCheckTest, ClassPublicFieldOutsideClassPasses) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class P {\n"
                           "  pub x: i32;\n"
                           "}\n"
                           "export func f(): void {\n"
                           "  var p: P = .P{ 1 };\n"
                           "  var v: i32 = p.x;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 私有方法类外调（obj.m() 糖）：member_call 通道命中 private 门
   （§5.16.2-2）。 */
TEST(SemaCheckTest, ClassPrivateMethodOutsideClassIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class P {\n"
                           "  x: i32;\n"
                           "  func m(self: *P): i32 { return 1; }\n"
                           "}\n"
                           "func f(): void {\n"
                           "  var p: P = .P{ 1 };\n"
                           "  var v: i32 = p.m();\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "member 'm' of class 'P' is private");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* pub 方法类外调：公开名单放行（§5.16.2-2）。 */
TEST(SemaCheckTest, ClassPublicMethodOutsideClassPasses) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class P {\n"
                           "  x: i32;\n"
                           "  pub func m(self: *P): i32 { return self.x; }\n"
                           "}\n"
                           "export func f(): void {\n"
                           "  var p: P = .P{ 1 };\n"
                           "  var v: i32 = p.m();\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 全私有类（pub 名单为空也安装）：成员判定生效的关键回归。 */
TEST(SemaCheckTest, ClassAllPrivateMemberOutsideClassIsReported) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class P {\n"
                           "  x: i32;\n"
                           "}\n"
                           "func f(): void {\n"
                           "  var p: P = .P{ 1 };\n"
                           "  var v: i32 = p.__init__(p);\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "member '__init__' of class 'P' is private");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* struct 成员不收 pub：parser 挡板固化（§5.16.2 仅 class 域）。 */
TEST(SemaCheckTest, StructMemberPubPrefixIsRejectedByParser) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "struct S {\n"
                           "  pub var x: i32;\n"
                           "}\n");
  EXPECT_NE(vec_get_size(parser_get_error(p)), 0u);
  if (ast) {
    sema_walk(sema, ast);
  }
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* class↔class 同构互赋：身份制判等拒绝（§6.2 鸭子域收窄）。 */
TEST(SemaCheckTest, ClassToClassAssignIsRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class A {\n"
                           "  x: i32;\n"
                           "}\n"
                           "class B {\n"
                           "  x: i32;\n"
                           "}\n"
                           "func f(pa: A): void {\n"
                           "  var b: B = pa;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "type");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* class→struct 赋值：身份制拒绝（§5.16.8-4/§6.2）。 */
TEST(SemaCheckTest, ClassToStructAssignIsRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class A {\n"
                           "  x: i32;\n"
                           "}\n"
                           "struct S {\n"
                           "  x: i32;\n"
                           "}\n"
                           "func f(pa: A): void {\n"
                           "  var s: S = pa;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "type");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* struct→class 赋值：身份制拒绝（双向都不可，§5.16.8-4/§6.2）。 */
TEST(SemaCheckTest, StructToClassAssignIsRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class A {\n"
                           "  x: i32;\n"
                           "}\n"
                           "struct S {\n"
                           "  x: i32;\n"
                           "}\n"
                           "func f(s: S): void {\n"
                           "  var pa: A = s;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "cannot safely cast 'S' to 'A'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* struct↔struct 同构互赋：鸭子域不受收窄影响（回归）。 */
TEST(SemaCheckTest, StructToStructDuckAssignStillPasses) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "struct S {\n"
                           "  x: i32;\n"
                           "}\n"
                           "struct T {\n"
                           "  x: i32;\n"
                           "}\n"
                           "export func f(s: S): void {\n"
                           "  var t: T = s;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* ---- #414：union/cunion 域 + `...` 嵌入分野（§5.16.4-5，2026-12-05 裁决） ----
   cunion 无判别信息：class 值形态成员（含 [N]A/?A 容器嵌套）类型构造期
   拒绝，诊断提示 `*A` 指针借用；tag union 携带判别走 is 判定链派发变体
   钩子，class 值形态变体合法（平凡性按变体聚合——整体非平凡）。`...`
   嵌入只接受 struct：class 嵌 class / struct 嵌 class 报错，class 嵌
   struct / struct 嵌 struct 合法。 */

/* cunion 直接 class 值形态成员：拒绝并提示 `*A` 借用。 */
TEST(SemaCheckTest, CunionClassMemberIsRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class A {\n"
                           "  x: i32;\n"
                           "}\n"
                           "cunion U {\n"
                           "  a: A;\n"
                           "  i: i32;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx,
                    1u,
                    0,
                    "cunion 'U' member 'a' has a non-trivial type 'A' "
                    "(cunion cannot hold class values; borrow with '*A' "
                    "instead)");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* cunion 数组嵌套 class 值形态（[N]A）：递归平凡推导覆盖，拒绝。
 * exec 通道成员循环快速失败——每用例只放一个非平凡成员。 */
TEST(SemaCheckTest, CunionArrayOfClassMemberIsRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class A {\n"
                           "  x: i32;\n"
                           "}\n"
                           "cunion U {\n"
                           "  arr: [2]A;\n"
                           "  i: i32;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "non-trivial type");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* cunion optional 嵌套 class 值形态（?A）：递归平凡推导覆盖，拒绝。
 * exec 通道成员循环快速失败——每用例只放一个非平凡成员。 */
TEST(SemaCheckTest, CunionOptionalOfClassMemberIsRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class A {\n"
                           "  x: i32;\n"
                           "}\n"
                           "cunion U {\n"
                           "  opt: ?A;\n"
                           "  i: i32;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "non-trivial type");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* cunion `*A` 指针借用：平凡放行（借用不拥有）。 */
TEST(SemaCheckTest, CunionClassPointerMemberIsAllowed) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class A {\n"
                           "  x: i32;\n"
                           "}\n"
                           "cunion U {\n"
                           "  a: *A;\n"
                           "  i: i32;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* tag union class 值形态变体：放开（判别在 is 判定链内派发变体钩子），
   函数内使用（定义 + 变体切换赋值）全链零诊断。 */
TEST(SemaCheckTest, TagUnionClassVariantIsAllowed) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class A {\n"
                           "  x: i32;\n"
                           "}\n"
                           "union U {\n"
                           "  a: A;\n"
                           "  i: i32;\n"
                           "}\n"
                           "export func f(): void {\n"
                           "  var u: U = .U{ .i = 1 };\n"
                           "  u = .U{ .a = .A{ 2 } };\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* tag union `*A` 变体：指针借用平凡，合法（回归）。 */
TEST(SemaCheckTest, TagUnionClassPointerVariantIsAllowed) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class A {\n"
                           "  x: i32;\n"
                           "}\n"
                           "union U {\n"
                           "  a: *A;\n"
                           "  i: i32;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* class `...` 嵌入 class：域门禁拒绝（class 值形态不可嵌入）。 */
TEST(SemaCheckTest, ClassEmbedClassIsRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class A {\n"
                           "  x: i32;\n"
                           "}\n"
                           "class B {\n"
                           "  ...A;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(
      ctx, 1u, 0, "class 'B' embed requires a struct type, got 'A'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* class `...` 嵌入 struct：合法（宿主为 class、嵌入体为 struct）。 */
TEST(SemaCheckTest, ClassEmbedStructIsAllowed) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "struct S {\n"
                           "  x: i32;\n"
                           "}\n"
                           "class B {\n"
                           "  ...S;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* struct `...` 嵌入 class：域门禁拒绝（class 值形态不可嵌入）。 */
TEST(SemaCheckTest, StructEmbedClassIsRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class A {\n"
                           "  x: i32;\n"
                           "}\n"
                           "struct T {\n"
                           "  ...A;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(
      ctx, 1u, 0, "struct 'T' embed requires a struct type, got 'A'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* struct `...` 嵌入 struct：合法（回归——exec 展开通道已有覆盖）。 */
TEST(SemaCheckTest, StructEmbedStructIsAllowed) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "struct S {\n"
                           "  x: i32;\n"
                           "}\n"
                           "struct T {\n"
                           "  ...S;\n"
                           "  y: str;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* ---- §5.17 out 指针与 TDZ 类型化（US202612150001 M1-2 收口）----
   旧 US202612080001 批C-2 的 #out 内建（REMOVED R3）、兼容四向表（R2）、
   out *T 形参系（R1）用例已随 M1-1/M1-2 parser 硬切清除；M2-1 按
   `x.&` 新语义与隐式 TDZ 改写门重建。本节仅存递归点单向门——
   MODIFIED 6.8 递归泄漏防线在两轴正交模型下维持原判。 */

/* 递归点单向门：*T → *out T 转换不经容器递归传播——?*T 实参传 ?*out T
   形参拒绝（与 const 协变复合递归泄漏同款防线，风险表 §6 第一行）。 */
TEST(SemaCheckTest, OutArgGateDoesNotRecurseThroughContainers) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func h(o: ?*out i32): void {\n"
                           "  return;\n"
                           "}\n"
                           "func f(): void {\n"
                           "  var y: i32 = 5;\n"
                           "  var py: *i32 = y.&;\n"
                           "  h(#some(*i32, py));\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(
      ctx, 1u, 0, "function argument 0 requires type '?*out i32', got '?*i32'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* ---- §5.17 out 指针与 TDZ 类型化（US202612150001 M1-2/M1-4 收口）----
   旧双轨实参（#out 轨已随 R3 删除）；MODIFIED 6.8 下签名清除单通道化：
   调用点向 *out 形参传入 `x.&` → 调用后清除 TDZ 登记（M2-1 以隐式
   TDZ `*T → *out T` 改写门重建）。M1-4 规则 5 覆盖②翻转旧负例：
   取址 = TDZ 豁免无条件生效（地址转交非值读取），plain *T 签名的
   x.& 不再报 use before assignment；must-init 义务与读检查两轴正交，
   TDZ 地址流向 plain 指针的约束由 M2-1 规则 9 改写门另行收口。 */

/* M2-2 规则9·局部 TDZ 逃逸门：TDZ 变量 `x.&` 传 plain `*T` 形参——
   取址豁免仍生效（不报 use before assignment），但逃逸门拒绝 TDZ
   地址流向普通指针（`*out T` 形参是唯一合法逃逸通道，义务转移）。 */
TEST(SemaCheckTest, OutAddrOfToPlainPtrParamHitsEscapeGate) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func g(p: *i32): void {\n"
                           "  return;\n"
                           "}\n"
                           "func f(): void {\n"
                           "  var x: i32 = undefined;\n"
                           "  g(x.&);\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx,
                    1u,
                    0,
                    "cannot pass address of uninitialized value 'x' to "
                    "*T parameter (expected *out T)");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* M2-1 规则9·隐式 TDZ 改写门 + 规则6 通道④整体委托：隐式 TDZ 变量
   `x.&` 传 `*out` 形参——门在 `.&` 检查点把 plain *T 产物升级 *out T
   （判等放行），调用点签名清除整体 TDZ，随后读 x 合法。被调方 g 履行
   must-init（p.* = 1）保证 flowcheck 通过。 */
TEST(SemaCheckTest, OutImplicitTdzWholeDelegateClearsTdz) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func g(p: *out i32): void {\n"
                           "  p.* = 1;\n"
                           "  return;\n"
                           "}\n"
                           "export func f(): void {\n"
                           "  var x: i32 = undefined;\n"
                           "  g(x.&);\n"
                           "  var y: i32 = x;\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* M2-1 规则6 通道④字段级委托（两级粒度）：`x.a.&` 只清子目标 a，整体
   条目不动——随后读其它未消解字段 b 仍报 use before assignment。同时
   验证隐式 TDZ 字段链取址走改写门（判等放行不报类型错）。 */
TEST(SemaCheckTest, OutImplicitTdzFieldDelegateKeepsSiblingTdz) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "struct S { a: i32; b: i32; }\n"
                           "func g(p: *out i32): void {\n"
                           "  p.* = 1;\n"
                           "  return;\n"
                           "}\n"
                           "func f(): void {\n"
                           "  var x: S = undefined;\n"
                           "  g(x.a.&);\n"
                           "  var y: i32 = x.b;\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "use before assignment 'x'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* M2-1 规则10·判等严格维持：非 TDZ 变量 `x.&` 产 plain *i32，不进门
   不升级——传 `*out i32` 形参报类型错（改写门只对隐式 TDZ 放行）。 */
TEST(SemaCheckTest, OutNonTdzAddrOfToOutParamTypeMismatch) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func g(p: *out i32): void {\n"
                           "  p.* = 1;\n"
                           "  return;\n"
                           "}\n"
                           "func f(): void {\n"
                           "  var x: i32 = 5;\n"
                           "  g(x.&);\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx,
                    1u,
                    0,
                    "function argument 0 requires type '*out i32', got "
                    "'*i32'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 规则4·转传履行（C-1 移交项）：帧内 *out 形参裸名转传给另一 *out 形参
   ——转传即履行，return 汇合点 must-init 通过（履行封闭集 = .*= ∪ 转传）。 */
TEST(SemaCheckTest, OutTransmitFulfillmentMustInitClean) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func g(p: *out i32): void {\n"
                           "  p.* = 1;\n"
                           "  return;\n"
                           "}\n"
                           "export func h(q: *out i32): void {\n"
                           "  g(q);\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 规则4·转传后解引用读：转传已履行（assigned=1），q.* 读合法——与
   C-1 "先赋值后读合法" 同构，履行来源扩展到转传轨。 */
TEST(SemaCheckTest, OutTransmitFulfillmentDerefReadClean) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func g(p: *out i32): void {\n"
                           "  p.* = 1;\n"
                           "  return;\n"
                           "}\n"
                           "export func h(q: *out i32): void {\n"
                           "  g(q);\n"
                           "  var y: i32 = q.*;\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* ---- M2-2：显式 out 与隐式 TDZ 分野 + 局部 TDZ 逃逸门（F-09/F-10，
   spec 规则 7/8/9）---- */

/* 规则7 验收①：隐式 TDZ（plain undefined）函数结束未初始化——离场
   免检，0 diag（与显式 out 的 must-init 分野）。 */
TEST(SemaCheckTest, ImplicitTdzLeavingScopeNoMustInit) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "export func f(): void {\n"
                           "  var x: i32 = undefined;\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 规则7 验收②：显式 out var（`var x: out T = undefined`）return 前
   未初始化——帧退出 must-init 拒（场景1 文案，与 *out 形参统一）。 */
TEST(SemaCheckTest, ExplicitOutVarMustInitOnReturn) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(): void {\n"
                           "  var x: out i32 = undefined;\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx,
                    1u,
                    0,
                    "out target 'x' must be initialized before return "
                    "(assign x.* or pass to another *out parameter)");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 规则7 验收③：显式 out var 全路径消解——if/else 双臂各赋值，合流后
   必然已初始化，离场放行。 */
TEST(SemaCheckTest, ExplicitOutVarIfElseBothAssignClean) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "export func f(c: bool): void {\n"
                           "  var x: out i32 = undefined;\n"
                           "  if (c) { x = 1; } else { x = 2; }\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 规则9 逃逸门正例：已初始化变量 `y.&` 传 plain `*T` 形参——非 TDZ
   地址自由流动，0 diag。 */
TEST(SemaCheckTest, InitializedAddrOfToPlainPtrParamClean) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "export func g(p: *i32): void {\n"
                           "  return;\n"
                           "}\n"
                           "export func f(): void {\n"
                           "  var y: i32 = 5;\n"
                           "  g(y.&);\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 规则9 逃逸门复合负例：复合 TDZ 字段取址 `x.f.&` 传 plain `*T`
   形参——FIELD 未消解即拒（整体条目 root 同样 TDZ）。 */
TEST(SemaCheckTest, UninitializedFieldAddrOfToPlainPtrParamRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "struct S { f: i32; }\n"
                           "func g(p: *i32): void {\n"
                           "  return;\n"
                           "}\n"
                           "func f(): void {\n"
                           "  var x: S = undefined;\n"
                           "  g(x.f.&);\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx,
                    1u,
                    0,
                    "cannot pass address of uninitialized value 'x.f' to "
                    "*T parameter (expected *out T)");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 规则9 逃逸门第三源（US202612150001 M2-5）：构造钩子内 TDZ self 传
   plain `*T` 形参拒（裸名轨 out_param 未消解即 TDZ）；末尾 self.v
   已消解故无二级 must-init，恰剩逃逸门一条。 */
TEST(SemaCheckTest, CtorTdzSelfToPlainPtrParamRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class D {\n"
                           "  v: i32;\n"
                           "  func __init__(self: *out D): void {\n"
                           "    g(self);\n"
                           "    self.v = 1;\n"
                           "    return;\n"
                           "  }\n"
                           "}\n"
                           "func g(p: *D): void {\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx,
                    1u,
                    0,
                    "cannot pass address of uninitialized value 'self' to "
                    "*T parameter (expected *out T)");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 规则9 调用点放行面：TDZ self 传 `*out T` 形参合法（整体视为 TDZ
   传入）；被调方 p.v=1 字段级赋值不清整体位，must-init 在 g 帧末
   报错——两级粒度委托正证（调用点零逃逸门错误）。 */
TEST(SemaCheckTest, CtorTdzSelfToOutPtrParamGranularityRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class D {\n"
                           "  v: i32;\n"
                           "  func __init__(self: *out D): void {\n"
                           "    g(self);\n"
                           "    return;\n"
                           "  }\n"
                           "}\n"
                           "func g(p: *out D): void {\n"
                           "  p.v = 1;\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  /* g 帧末整体 must-init（p.v=1 不清整体位）+ 钩子帧 self 转传未消解
     级联报错——调用点自身零逃逸门错误（TDZ 传 *out 合法的正证）。 */
  expect_diag_count(
      ctx, 2u, 0, "out target 'p' must be initialized before return");
  expect_diag_count(
      ctx, 2u, 1, "field 'self.v' is not initialized at end of '__init__'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 规则10 降级门（M2-5，typecheck 层消费）：钩子内 self 整体赋值
   （TDZ 整体赋值=构造语义，M2-3）消解后传 plain `*D` 形参放行。 */
TEST(SemaCheckTest, CtorSelfDowngradeAfterFulfillClean) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class D {\n"
                           "  v: i32;\n"
                           "  func __init__(self: *out D, src: *D): void {\n"
                           "    self.* = src.*;\n"
                           "    g(self);\n"
                           "    return;\n"
                           "  }\n"
                           "}\n"
                           "export func g(p: *D): void {\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 规则10 降级门两级粒度侧：字段级赋值全清 FIELD 即消解（无整体位
   要求），随后 self 传 plain `*D` 放行（m25d 冒烟钉死）。 */
TEST(SemaCheckTest, CtorSelfDowngradeAfterFieldInitClean) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class D {\n"
                           "  v: i32;\n"
                           "  func __init__(self: *out D): void {\n"
                           "    self.v = 1;\n"
                           "    g(self);\n"
                           "    return;\n"
                           "  }\n"
                           "}\n"
                           "export func g(p: *D): void {\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 规则10 窄门负例：降级门仅 base 严格判等放行——`*out S` 实参传
   `*D` 形参拒绝（不泛化 extends，跨类型不吸收）。 */
TEST(SemaCheckTest, OutPtrDowngradeBaseMismatchRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "class S { a: i32; }\n"
                           "class D { v: i32; }\n"
                           "func g(p: *D): void {\n"
                           "  return;\n"
                           "}\n"
                           "func f(s: *out S): void {\n"
                           "  s.a = 1;\n"
                           "  g(s);\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(
      ctx, 1u, 0, "function argument 0 requires type '*D', got '*out S'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 规则9 验收④固化：局部 TDZ 不允许 return——`var x = undefined;
   return x;` 读语义天然拦截（零新检查，use before assignment）。 */
TEST(SemaCheckTest, LocalTdzReturnRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(): i32 {\n"
                           "  var x: i32 = undefined;\n"
                           "  return x;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "use before assignment 'x'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* ---- 批C-4：out const 时序门（5.17.1 规则3）----
   首赋值即 const 锁定点：未初始化时可写一次（出生），之后 const 契约
   生效禁再赋值。旧 `out *Pt` 形参系时序门用例与 TDZ 整体赋值=构造语义
   （规则11）用例已随 M1-2 清除（R1/R5），由 M2-2 时序门与 M2-3 构造
   语义按 `*out T` 新形态重建。 */

/* 规则3·用例7 下半：const 局部 TDZ 声明合法，首赋值通道可用（出生）。 */
TEST(SemaCheckTest, OutConstLocalFirstAssignClean) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "export func f(): void {\n"
                           "  var a: const i32 = undefined;\n"
                           "  a = 1;\n"
                           "  var y: i32 = a;\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  expect_diag_count(ctx, 0u, -1, NULL);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 规则3·再赋值拒：首赋值已锁 const，第二次赋值违约（5.17.3 场景4）。 */
TEST(SemaCheckTest, OutConstLocalReassignRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(): void {\n"
                           "  var a: const i32 = undefined;\n"
                           "  a = 1;\n"
                           "  a = 2;\n"
                           "  return;\n"
                           "}\n");
  /* 再赋值走既有 const 静态拒绝通道（首赋值后 DFA 已置位，TDZ 豁免
     不再适用）——与 const 普通赋值同文案（白皮书 §3.15）。 */
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "cannot assign to a value of type 'const i32'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* ---- US202612170002 T2.3：variadic 语义收口检查面 ---- */
/* T2.1 诊断 1：普通 func 形参表尾位孤立 `...` ——匿名变参仅 extern cfunc
   合法（具名参数包 `...Args` 不受影响）。签名构建对孤立 rest 静默降级，
   本诊断是唯一一条 ERROR。 */
TEST(SemaCheckTest, AnonVariadicNormalFuncIsRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(a: i32, ...): void {\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx,
                    1u,
                    0,
                    "anonymous variadic '...' is only allowed in extern cfunc "
                    "parameter lists");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* T2.1 诊断 2：extern cfunc 形参表 `...` 非尾位——位置规则一律拒绝
   （allow_anonymous_tail 只放行尾位）。 */
TEST(SemaCheckTest, VariadicNotLastInExternCfuncIsRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast =
      parse_clux(a, &p, "extern cfunc libc::bad(..., a: i32): void;\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "variadic '...' must be the last parameter");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* T2.1 诊断 2（普通 func 形态）：非尾位 `...` 在普通 func 上由既有
   rest 位置通道先拦（"rest parameter must be the last parameter"），
   新文案 "variadic '...' must be the last parameter" 经 extern cfunc
   形态断言（exec 不求值 cfunc 声明，新检查独占通道）。此处固化实际
   行为：恰一条、且为 rest 位置文案。 */
TEST(SemaCheckTest, VariadicNotLastInNormalFuncIsRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "func f(..., a: i32): void {\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "rest parameter must be the last parameter");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* T2.2 调用点放行：variadic extern cfunc（printf(fmt: str, ...)）超额
   实参放行，逐位交验只覆盖定参位——零诊断全收集。 */
TEST(SemaCheckTest, VariadicExternCfuncCallExtraArgsPass) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "extern cfunc libc::printf(fmt: str, ...): i32;\n"
                           "export func g(): void {\n"
                           "  _ = printf(\"x\", 1, 2);\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), 0);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* T2.2 调用点拒绝（不足）：variadic 定参位必须给足——措辞带 at least。 */
TEST(SemaCheckTest, VariadicExternCfuncTooFewArgsIsRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "extern cfunc libc::printf(fmt: str, ...): i32;\n"
                           "func g(): void {\n"
                           "  printf();\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "function expects at least 1 argument, got 0");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* T2.2 调用点拒绝（过多）：非 variadic extern cfunc 超额定参照旧拒绝
   （单数措辞）。variadic 放行只发生在尾参孤立 `...` 的签名上。 */
TEST(SemaCheckTest, NonVariadicExternCfuncTooManyArgsIsRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "extern cfunc libc::peek(v: i32): i32;\n"
                           "func g(): void {\n"
                           "  peek(1, 2);\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(ctx, 1u, 0, "function expects 1 argument, got 2");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* T2.2 调用点拒绝（定参位类型）：variadic 只放行个数，定参位类型仍
   严格判等（"x" 是 str 字面量，1 是 i32）。 */
TEST(SemaCheckTest, VariadicExternCfuncFixedArgTypeMismatchIsRejected) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a,
                           &p,
                           "extern cfunc libc::printf(fmt: str, ...): i32;\n"
                           "func g(): void {\n"
                           "  printf(1);\n"
                           "  return;\n"
                           "}\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema_walk(sema, ast), -1);
  expect_diag_count(
      ctx, 1u, 0, "function argument 0 requires type 'str', got 'i32'");
  sema_destroy(&sema);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

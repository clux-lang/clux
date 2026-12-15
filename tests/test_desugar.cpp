/* 归一期 desugar 控制流脱糖专属单测（US202611280001 T6，delta-design 2.3）。
   覆盖：defer → 具名局部 func $defer$N 原位声明 + LIFO 块尾/退出点
   展开（return 函数边界 / break-continue 循环边界 / 嵌套作用域 / defer
   体内退出点不越出）/ foreach → 索引 for（var 每轮重定义、裸名每轮
   赋值、iterable 求值一次）/ verify 出口契约（pass_verify(8) 无
   DEFER/FOREACH 残留）。文本→文本 golden 走 sema_golden.h
   （last_pass_id=8：语义期 + typecheck + desugar）。roundtrip=false：$ 合成名 lexer
   禁首字符（§1.3 三分法——合成名用户不可写出），desugar 产物含 $defer$N/
   $iter/$i/$f$N 永不再解析，往返校验不适用。
   T7a 起 golden 取挂载后形态：函数定义名 $f$N + 无后缀整数字面量
   var 补 ": i32 = 1i32" 显式化（§2.8/2.11）。 */
#include "sema_golden.h"

#include "core/location.h"
#include "parser/node_program.h"
#include "parser/node_stmt_defer.h"
#include "parser/node_stmt_foreach.h"
#include "sema/verify.h"
#include <gtest/gtest.h>

/* ---- defer → func + LIFO 展开 ---- */

TEST(PassN1GoldenTest, DeferDesugarsToNamedFunc) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "func f(): void {\n  defer { var a = 1; }\n}\n",
              "func $f$1(): void {\n"
              "  func $defer$1(): void {\n"
              "    var a: i32 = 1i32;\n"
              "  }\n"
              "  $defer$1();\n"
              "}\n",
              "desugar",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

TEST(PassN1GoldenTest, DeferLifoAtBlockTail) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "func f(): void {\n"
              "  defer { var a = 1; }\n"
              "  defer { var b = 2; }\n"
              "}\n",
              "func $f$1(): void {\n"
              "  func $defer$1(): void {\n"
              "    var a: i32 = 1i32;\n"
              "  }\n"
              "  func $defer$2(): void {\n"
              "    var b: i32 = 2i32;\n"
              "  }\n"
              "  $defer$2();\n"
              "  $defer$1();\n"
              "}\n",
              "desugar",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

TEST(PassN1GoldenTest, DeferUnwindsBeforeReturn) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "func f(): void {\n"
              "  defer { var a = 1; }\n"
              "  return;\n"
              "}\n",
              "func $f$1(): void {\n"
              "  func $defer$1(): void {\n"
              "    var a: i32 = 1i32;\n"
              "  }\n"
              "  $defer$1();\n"
              "  return;\n"
              "}\n",
              "desugar",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* 循环边界：函数级 defer 不受体内 break/continue 影响（break 只展开
   循环水位以上登记项，无登记则零前插），块尾正常展开。 */
TEST(PassN1GoldenTest, DeferBreakContinuesAtLoopBoundary) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "func f(): void {\n"
              "  defer { var a = 1; }\n"
              "  var i = 0;\n"
              "  while (i < 3) {\n"
              "    i = i + 1;\n"
              "    if (i == 1) { continue; }\n"
              "    break;\n"
              "  }\n"
              "}\n",
              "func $f$1(): void {\n"
              "  func $defer$1(): void {\n"
              "    var a: i32 = 1i32;\n"
              "  }\n"
              "  var i: i32 = 0i32;\n"
              "  while (i < 3) {\n"
              "    i = i + 1;\n"
              "    if (i == 1) {\n"
              "      continue;\n"
              "    }\n"
              "    break;\n"
              "  }\n"
              "  $defer$1();\n"
              "}\n",
              "desugar",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* 循环体内 defer：break 前插本循环水位以上登记项，不穿循环外层。 */
TEST(PassN1GoldenTest, LoopBodyDeferUnwindsBeforeBreakContinue) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "func f(): void {\n"
              "  var i = 0;\n"
              "  while (i < 3) {\n"
              "    defer { var a = 1; }\n"
              "    i = i + 1;\n"
              "    if (i == 2) { break; }\n"
              "    continue;\n"
              "  }\n"
              "}\n",
              "func $f$1(): void {\n"
              "  var i: i32 = 0i32;\n"
              "  while (i < 3) {\n"
              "    func $defer$1(): void {\n"
              "      var a: i32 = 1i32;\n"
              "    }\n"
              "    i = i + 1;\n"
              "    if (i == 2) {\n"
              "      $defer$1();\n"
              "      break;\n"
              "    }\n"
              "    $defer$1();\n"
              "    continue;\n"
              "  }\n"
              "}\n",
              "desugar",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

TEST(PassN1GoldenTest, NestedBlockDeferScopes) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "func f(): void {\n"
              "  defer { var a = 1; }\n"
              "  {\n"
              "    defer { var b = 2; }\n"
              "  }\n"
              "}\n",
              "func $f$1(): void {\n"
              "  func $defer$1(): void {\n"
              "    var a: i32 = 1i32;\n"
              "  }\n"
              "  {\n"
              "    func $defer$2(): void {\n"
              "      var b: i32 = 2i32;\n"
              "    }\n"
              "    $defer$2();\n"
              "  }\n"
              "  $defer$1();\n"
              "}\n",
              "desugar",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* defer 体内退出点不越出函数边界（体内 return 属于 $defer$N 自身，
   不展开外层登记项）；外层 return 前插外层登记项。 */
TEST(PassN1GoldenTest, DeferBodyExitStaysInside) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "func f(): void {\n"
              "  defer {\n"
              "    return;\n"
              "  }\n"
              "  defer { var b = 2; }\n"
              "  return;\n"
              "}\n",
              "func $f$1(): void {\n"
              "  func $defer$1(): void {\n"
              "    return;\n"
              "  }\n"
              "  func $defer$2(): void {\n"
              "    var b: i32 = 2i32;\n"
              "  }\n"
              "  $defer$2();\n"
              "  $defer$1();\n"
              "  return;\n"
              "}\n",
              "desugar",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ---- foreach → 索引 for ---- */

TEST(PassN1GoldenTest, ForeachVarFormDesugars) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "var items: [3]i32 = undefined;\n"
              "func f(): void {\n"
              "  foreach (var x of items) { var y = x; }\n"
              "}\n",
              "var items: [3]i32 = undefined;\n"
              "func $f$1(): void {\n"
              "  {\n"
              "    var $iter: [3]i32 = items;\n"
              "    var $i: i32 = 0i32;\n"
              "    for (; $i < #len($iter); $i = $i + 1) {\n"
              "      var x: i32 = $iter[$i];\n"
              "      var y: i32 = x;\n"
              "    }\n"
              "  }\n"
              "}\n",
              "desugar",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

TEST(PassN1GoldenTest, ForeachBareNameFormDesugars) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "var items: [3]i32 = undefined;\n"
              "func f(): void {\n"
              "  var x: i32 = 0;\n"
              "  foreach (x of items) { var y = x; }\n"
              "}\n",
              "var items: [3]i32 = undefined;\n"
              "func $f$1(): void {\n"
              "  var x: i32 = 0;\n"
              "  {\n"
              "    var $iter: [3]i32 = items;\n"
              "    var $i: i32 = 0i32;\n"
              "    for (; $i < #len($iter); $i = $i + 1) {\n"
              "      x = $iter[$i];\n"
              "      var y: i32 = x;\n"
              "    }\n"
              "  }\n"
              "}\n",
              "desugar",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* foreach 循环体内 defer：体内退出点展开到循环体水位，不穿外层。 */
TEST(PassN1GoldenTest, ForeachBodyDeferUnwindsAtLoopWater) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "var items: [3]i32 = undefined;\n"
              "func f(): void {\n"
              "  foreach (var x of items) {\n"
              "    defer { var a = 1; }\n"
              "    break;\n"
              "  }\n"
              "}\n",
              "var items: [3]i32 = undefined;\n"
              "func $f$1(): void {\n"
              "  {\n"
              "    var $iter: [3]i32 = items;\n"
              "    var $i: i32 = 0i32;\n"
              "    for (; $i < #len($iter); $i = $i + 1) {\n"
              "      var x: i32 = $iter[$i];\n"
              "      func $defer$1(): void {\n"
              "        var a: i32 = 1i32;\n"
              "      }\n"
              "      $defer$1();\n"
              "      break;\n"
              "    }\n"
              "  }\n"
              "}\n",
              "desugar",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ---- verify 出口契约 ---- */

TEST(PassN1VerifyTest, RejectsDeferForeachResidue) {
  /* 手工构造含 DEFER/FOREACH 的树直接过 pass_verify(8) 契约表。 */
  allocator_t *a = create_allocator(malloc, free);
  node_t *root = create_node(a, CLUX_NODE_PROGRAM);
  node_t *defer = create_stmt_defer_node(a);
  node_add_child(root, defer);
  EXPECT_EQ(pass_verify(8, root), PASS_VERIFY_CONTRACT);
  node_t *root2 = create_node(a, CLUX_NODE_PROGRAM);
  node_t *foreach = create_stmt_foreach_node(a);
  node_add_child(root2, foreach);
  EXPECT_EQ(pass_verify(8, root2), PASS_VERIFY_CONTRACT);
  node_t *clean = create_node(a, CLUX_NODE_PROGRAM);
  EXPECT_EQ(pass_verify(8, clean), PASS_VERIFY_OK);
  delete_node(&root);
  delete_node(&root2);
  delete_node(&clean);
  delete_allocator(&a);
}

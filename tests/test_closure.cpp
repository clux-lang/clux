/* 归一期 closure 闭包退化专属单测（US202611280001 T7，delta-design 2.4 +
   delta-spec 5.15 规则 4）。覆盖：$closure 协议吸收为 id 体系（退化
   函数走 $f$N id、$env/$callee 协议形态保留）/ 零捕获 env 恒只含
   $callee / 标注捕获三件套（原位 var + 末尾 struct/callee 产品）/
   defer func 统一退化 / 嵌套（块级函数跨 FUNC_DECL 声明本体收集 +
   跨层 via_env）/ F-12 struct 方法体内闭包 / 自递归 $env 直传 /
   裸捕获 bail / verify 出口契约。文本→文本 golden 走 sema_golden.h
   （last_pass_id=9：语义期 + typecheck + desugar + closure）。roundtrip=false：
   $ 合成名 lexer 禁首字符（§1.3 三分法），closure 产物含 $f$N/$closure$N/$env/
   $callee 永不再解析。 */
#include "sema_golden.h"

#include "core/location.h"
#include "parser/node_func_capture.h"
#include "parser/node_func_decl.h"
#include "parser/node_program.h"
#include "parser/node_stmt_func.h"
#include "sema/verify.h"
#include <gtest/gtest.h>

/* ---- 零捕获：env 恒只含 $callee ---- */

TEST(PassN2GoldenTest, ModuleZeroCaptureDegrades) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "func add(a: i32, b: i32): i32 { return a + b; }\n",
              "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
              "struct $closure$1 {\n"
              "  $callee: func (*$closure$1, i32, i32) -> i32;\n"
              "}\n"
              "func $f$1($env: *$closure$1, a: i32, b: i32): i32 {\n"
              "  return a + b;\n"
              "}\n",
              "closure",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ---- 块级标注捕获 + 块内调用点改写 ---- */

TEST(PassN2GoldenTest, BlockTypedCaptureDegrades) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "func main(): void {\n"
              "  var c = 1;\n"
              "  func |(c: i32)| add(a: i32): i32 { return a + c; }\n"
              "  var r = add(2);\n"
              "}\n",
              "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
              "struct $closure$1 {\n"
              "  $callee: func (*$closure$1) -> void;\n"
              "}\n"
              "struct $closure$2 {\n"
              "  $callee: func (*$closure$2, i32) -> i32;\n"
              "  c: i32;\n"
              "}\n"
              "func $f$1($env: *$closure$1): void {\n"
              "  var c: i32 = 1i32;\n"
              "  var $f$2: $closure$2 = .$closure$2{$callee = $f$2, c = c};\n"
              "  var r: i32 = $f$2.$callee($f$2.&, 2);\n"
              "}\n"
              "func $f$2($env: *$closure$2, a: i32): i32 {\n"
              "  return a + $env.c;\n"
              "}\n",
              "closure",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ---- defer func 统一退化（desugar 产物 $defer$N 为 closure 条目） ---- */

TEST(PassN2GoldenTest, DeferFuncDegrades) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "func f(): void {\n  defer { var a = 1; }\n}\n",
              "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
              "struct $closure$1 {\n"
              "  $callee: func (*$closure$1) -> void;\n"
              "}\n"
              "struct $closure$2 {\n"
              "  $callee: func (*$closure$2) -> void;\n"
              "}\n"
              "func $f$1($env: *$closure$1): void {\n"
              "  var $defer$1: $closure$2 = .$closure$2{$callee = $defer$1};\n"
              "  $defer$1.$callee($defer$1.&);\n"
              "}\n"
              "func $defer$1($env: *$closure$2): void {\n"
              "  var a: i32 = 1i32;\n"
              "}\n",
              "closure",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ---- 块级嵌套零捕获函数：跨 FUNC_DECL 声明本体收集回归 ---- */
/* FUNC_DECL 与函数表达式共用 EXPR_FUNC_DECL kind——收集期声明本体
   须下探（STMT_FUNC 包装的声明本体不是表达式，不能整体跳过）。 */

TEST(PassN2GoldenTest, NestedBlockFuncDegrades) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "func f(): void {\n"
              "  func g(): void { var a = 1; }\n"
              "  g();\n"
              "}\n",
              "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
              "struct $closure$1 {\n"
              "  $callee: func (*$closure$1) -> void;\n"
              "}\n"
              "struct $closure$2 {\n"
              "  $callee: func (*$closure$2) -> void;\n"
              "}\n"
              "func $f$1($env: *$closure$1): void {\n"
              "  var $f$2: $closure$2 = .$closure$2{$callee = $f$2};\n"
              "  $f$2.$callee($f$2.&);\n"
              "}\n"
              "func $f$2($env: *$closure$2): void {\n"
              "  var a: i32 = 1i32;\n"
              "}\n",
              "closure",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ---- 嵌套跨层 via_env：内层条目捕获命中祖先条目 cap 表 ---- */

TEST(PassN2GoldenTest, NestedCrossLevelViaEnv) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "func main(): void {\n"
              "  var c = 1;\n"
              "  func |(c: i32)| outer(): void {\n"
              "    func |(c: i32)| inner(): void { var t = c; }\n"
              "    inner();\n"
              "  }\n"
              "  outer();\n"
              "}\n",
              "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
              "struct $closure$1 {\n"
              "  $callee: func (*$closure$1) -> void;\n"
              "}\n"
              "struct $closure$2 {\n"
              "  $callee: func (*$closure$2) -> void;\n"
              "  c: i32;\n"
              "}\n"
              "struct $closure$3 {\n"
              "  $callee: func (*$closure$3) -> void;\n"
              "  c: i32;\n"
              "}\n"
              "func $f$1($env: *$closure$1): void {\n"
              "  var c: i32 = 1i32;\n"
              "  var $f$2: $closure$2 = .$closure$2{$callee = $f$2, c = c};\n"
              "  $f$2.$callee($f$2.&);\n"
              "}\n"
              "func $f$2($env: *$closure$2): void {\n"
              "  var $f$3: $closure$3 = .$closure$3{$callee = $f$3"
              ", c = $env.c};\n"
              "  $f$3.$callee($f$3.&);\n"
              "}\n"
              "func $f$3($env: *$closure$3): void {\n"
              "  var t: i32 = $env.c;\n"
              "}\n",
              "closure",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ---- F-12：struct 方法体内的闭包照常退化，方法本体不条目化 ---- */
/* 批 2 #419 归因（2026-12-07）：宿主保持 struct——本例锁定 closure 对
   方法体内闭包退化的现行输出；class 方法全局化后本体照常条目化。
   批 3 #420 struct 纯化：struct 方法通道已死（parser 门禁），宿主
   切 class 保覆盖。 */

TEST(PassN2GoldenTest, StructMethodBodyClosureDegrades) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "class S {\n"
              "  func m(): void {\n"
              "    func |(k: i32)| inner(): i32 { return k; }\n"
              "    var r = inner();\n"
              "  }\n"
              "}\n",
              "class S {\n"
              "  func $f$1(): void {\n"
              "    var $f$2: $closure$1 = .$closure$1{$callee = $f$2, k = k};\n"
              "    var r: i32 = $f$2.$callee($f$2.&);\n"
              "  }\n"
              "  func $f$3(self: out *S): void {\n"
              "  }\n"
              "  func $f$4(self: out *S, o: *S): void {\n"
              "  }\n"
              "  func $f$5(self: *S, o: *S): void {\n"
              "  }\n"
              "  func $f$6(self: *S): void {\n"
              "  }\n"
              "}\n"
              "struct $closure$1 {\n"
              "  $callee: func (*$closure$1) -> i32;\n"
              "  k: i32;\n"
              "}\n"
              "func $f$2($env: *$closure$1): i32 {\n"
              "  return $env.k;\n"
              "}\n",
              "closure",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ---- 自递归：$env.$callee($env, ...) 直传 ---- */

TEST(PassN2GoldenTest, SelfRecursiveCallPassesEnv) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "func main(): void {\n"
              "  var n = 3;\n"
              "  func |(n: i32)| down(): i32 {\n"
              "    if (n == 0) { return 0; }\n"
              "    return down();\n"
              "  }\n"
              "  var r = down();\n"
              "}\n",
              "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
              "struct $closure$1 {\n"
              "  $callee: func (*$closure$1) -> void;\n"
              "}\n"
              "struct $closure$2 {\n"
              "  $callee: func (*$closure$2) -> i32;\n"
              "  n: i32;\n"
              "}\n"
              "func $f$1($env: *$closure$1): void {\n"
              "  var n: i32 = 3i32;\n"
              "  var $f$2: $closure$2 = .$closure$2{$callee = $f$2, n = n};\n"
              "  var r: i32 = $f$2.$callee($f$2.&);\n"
              "}\n"
              "func $f$2($env: *$closure$2): i32 {\n"
              "  if ($env.n == 0) {\n"
              "    return 0;\n"
              "  }\n"
              "  return $env.$callee($env);\n"
              "}\n",
              "closure",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ---- 幂等复跑：同 sema 上序号稳定 ---- */

TEST(PassN2IdempotentTest, RerunKeepsStableSynthSeq) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "func f(): void { var a = 1; }\n";
  const char *expect = "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1): void {\n"
                       "  var a: i32 = 1i32;\n"
                       "}\n";
  for (int round = 0; round < 2; round++) {
    SCOPED_TRACE(round);
    golden_pass(&env, src, expect, "closure", /*roundtrip=*/false);
  }
  golden_env_destroy(&env);
}

/* ---- 裸捕获 bail：无类型标注捕获显式报错（5.15 F 项） ---- */

TEST(PassN2ErrorTest, RejectsBareCapture) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p = create_parser(a,
                              "e.clux",
                              "func main(): void {\n"
                              "  var c = 1;\n"
                              "  func |c| g(): i32 { return c; }\n"
                              "}\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_onion_run(env.sema, ast, "closure"), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  EXPECT_NE(diag, nullptr);
  if (diag) {
    EXPECT_NE(strstr(string_get_data(diag), "type annotation"), nullptr);
    delete_string(&diag);
  }
  delete_parser(&p); /* ast 已被失败路径消耗 */
  golden_env_destroy(&env);
}

/* ---- verify 出口契约：捕获表残留即违约 ---- */

TEST(PassN2VerifyTest, RejectsCaptureResidue) {
  allocator_t *a = create_allocator(malloc, free);
  /* STMT_FUNC + FUNC_DECL 携带非空捕获表 → 契约违约。 */
  node_t *root = create_node(a, CLUX_NODE_PROGRAM);
  node_t *stmt = create_stmt_func_node(a);
  node_t *decl = create_func_decl_node(a);
  node_t *captures = create_node(a, CLUX_NODE_FUNC_CAPTURES);
  node_t *capture = create_node(a, CLUX_NODE_FUNC_CAPTURE);
  node_add_child(captures, capture);
  func_decl_node_set_captures(decl, captures);
  stmt_func_node_set_func_decl(stmt, decl);
  node_add_child(root, stmt);
  EXPECT_EQ(pass_verify(9, root), PASS_VERIFY_CONTRACT);
  /* 空捕获表（零捕获退化后形态）与干净树均通过。 */
  node_t *clean_root = create_node(a, CLUX_NODE_PROGRAM);
  node_t *clean_stmt = create_stmt_func_node(a);
  node_t *clean_decl = create_func_decl_node(a);
  stmt_func_node_set_func_decl(clean_stmt, clean_decl);
  node_add_child(clean_root, clean_stmt);
  EXPECT_EQ(pass_verify(9, clean_root), PASS_VERIFY_OK);
  node_t *empty = create_node(a, CLUX_NODE_PROGRAM);
  EXPECT_EQ(pass_verify(9, empty), PASS_VERIFY_OK);
  delete_node(&root);
  delete_node(&clean_root);
  delete_node(&empty);
  delete_allocator(&a);
}

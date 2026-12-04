/* 归一期 N5 匿名具名化 + RAII dispose/unwind 专属单测（US202611280001
   T10a，delta-design 2.1/2.9 + delta-spec 6.7 表行 6）。覆盖：
   - 匿名具名化 golden：TYPE 槽 NULL 的 EXPR_CONSTRUCT 回填
     nonamed$N + struct 合成追加 PROGRAM 末尾（收集序）；
   - disposable 局部 var：块尾 unwind 插 $dispose$T(x.&)；defer 与
     dispose 同栈交错 LIFO（defer 先声明→析构先执行）；源级
     #dispose(x) 与块尾 unwind 双调用为文档化行为（脱糖产物与自动
     unwind 树上不可区分，设计取舍见 pass 头注）；
   - #dispose 脱糖三形态：指针实参解基类型直传 / disposable 实参自
     动 .& / 非 disposable 裸实参（n; 表达式语句）；
   - $dispose$T 合成：struct 钩子调用 + 容器成分递归（?T is_none/
     take 展开、[N]T 逆序索引循环）+ mangling（[2]→$x5b2$x5d、
     ?→$x3f）+ 追加序；
   - 幂等复跑回归（匿名构造零收集 + 合成 struct 顶级去重）；
   - verify 出口契约：EXPR_CONSTRUCT TYPE 槽 NULL 即违约。
   文本→文本 golden 走 sema_golden.h（last_pass_id=6：phase_a + N1 +
   N2 + N3 + N4 + N5）。roundtrip=false：$ 合成名 lexer 禁首字符
   （§1.3 三分法）。dispose/lift/unwind 展开收口归 T10b。 */
#include "sema_golden.h"

#include "core/location.h"
#include "parser/node_builtin.h"
#include "parser/node_construct.h"
#include "sema/verify.h"
#include <string.h>
#include <gtest/gtest.h>

/* ---- 匿名具名化：TYPE 槽回填 + struct 合成追加末尾 ---- */

TEST(PassN5GoldenTest, AnonymousConstructNamedAndStructAppended) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "func f(): void {\n"
              "  var x = .{ .a = 1, .b = true };\n"
              "}\n",
              "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
              "struct $closure$1 {\n"
              "  $callee: func (*$closure$1) -> void;\n"
              "}\n"
              "func $f$1($env: *$closure$1): void {\n"
              "  var x = .nonamed$1{a = 1, b = true};\n"
              "}\n"
              "struct nonamed$1 {\n"
              "  a: i32;\n"
              "  b: bool;\n"
              "}\n",
              6,
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ---- #dispose 三形态：指针直传 / disposable .& / 非 disposable 裸 ---- */

TEST(PassN5GoldenTest, DisposeDesugarThreeForms) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "struct Res {\n"
              "  v: i32;\n"
              "  func __dispose__(self: *Res): void { return; }\n"
              "}\n"
              "func g(p: *Res): void {\n"
              "  #dispose(p);\n"
              "}\n"
              "func f(): void {\n"
              "  var x: Res = .Res{ .v = 1 };\n"
              "  var n = 2;\n"
              "  #dispose(x);\n"
              "  #dispose(n);\n"
              "}\n",
              "struct Res {\n"
              "  v: i32;\n"
              "}\n"
              "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
              "var $f$2: $closure$2 = .$closure$2{$callee = $f$2};\n"
              "struct $closure$1 {\n"
              "  $callee: func (*$closure$1, *Res) -> void;\n"
              "}\n"
              "struct $closure$2 {\n"
              "  $callee: func (*$closure$2) -> void;\n"
              "}\n"
              "func $f$1($env: *$closure$1, p: *Res): void {\n"
              "  $dispose$Res(p);\n"
              "}\n"
              "func $f$2($env: *$closure$2): void {\n"
              "  var x: Res = .Res{v = 1};\n"
              "  var n: i32 = 2i32;\n"
              "  $dispose$Res(x.&);\n"
              "  n;\n"
              "  $dispose$Res(x.&);\n"
              "}\n"
              "func $f$3(self: *Res): void {\n"
              "  return;\n"
              "}\n"
              "func $dispose$Res(self: *Res): void {\n"
              "  $f$3(self);\n"
              "}\n",
              6,
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ---- defer 与 dispose 同栈 LIFO：defer 先声明 → 析构先执行 ---- */

TEST(PassN5GoldenTest, DeferDisposeLifoInterleave) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "struct Res {\n"
              "  v: i32;\n"
              "  func __dispose__(self: *Res): void { return; }\n"
              "}\n"
              "func f(): void {\n"
              "  defer { var t = 1; }\n"
              "  var x: Res = .Res{ .v = 1 };\n"
              "  return;\n"
              "}\n",
              "struct Res {\n"
              "  v: i32;\n"
              "}\n"
              "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
              "struct $closure$1 {\n"
              "  $callee: func (*$closure$1) -> void;\n"
              "}\n"
              "struct $closure$2 {\n"
              "  $callee: func (*$closure$2) -> void;\n"
              "}\n"
              "func $f$1($env: *$closure$1): void {\n"
              "  var $defer$1: $closure$2 = .$closure$2{$callee = $defer$1};\n"
              "  var x: Res = .Res{v = 1};\n"
              "  $dispose$Res(x.&);\n"
              "  $defer$1.$callee($defer$1.&);\n"
              "  return;\n"
              "}\n"
              "func $defer$1($env: *$closure$2): void {\n"
              "  var t: i32 = 1i32;\n"
              "}\n"
              "func $f$2(self: *Res): void {\n"
              "  return;\n"
              "}\n"
              "func $dispose$Res(self: *Res): void {\n"
              "  $f$2(self);\n"
              "}\n",
              6,
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ---- 容器成分递归：?T / [N]T 展开 + mangling + 追加序 + lift 嵌套
   构造捕获（var 值槽 skip_top 直通顶层 .Box 根，#some/字段内嵌套
   构造提升为 $tmp$N，析构 LIFO 追加语句后，同旧管线 §4.17 P3）---- */

TEST(PassN5GoldenTest, ContainerDisposeRecursiveExpansion) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "struct Res {\n"
              "  v: i32;\n"
              "  func __dispose__(self: *Res): void { return; }\n"
              "}\n"
              "struct Box {\n"
              "  r: ?Res;\n"
              "  arr: [2]Res;\n"
              "}\n"
              "func f(): void {\n"
              "  var b: Box = .Box{ .r = #some(Res, .Res{ .v = 1 }), .arr = "
              ".[2]Res{ .Res{ .v = 1 }, .Res{ .v = 2 } } };\n"
              "}\n",
              "struct Res {\n"
              "  v: i32;\n"
              "}\n"
              "struct Box {\n"
              "  r: ?Res;\n"
              "  arr: [2]Res;\n"
              "}\n"
              "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
              "struct $closure$1 {\n"
              "  $callee: func (*$closure$1) -> void;\n"
              "}\n"
              "func $f$1($env: *$closure$1): void {\n"
              "  var $tmp$0: Res = .Res{v = 1};\n"
              "  var $tmp$1: [2]Res = .[2]Res{.Res{v = 1}, .Res{v = 2}};\n"
              "  var b: Box = .Box{r = #some(Res, $tmp$0), arr = $tmp$1};\n"
              "  $dispose$$x5b2$x5dRes($tmp$1.&);\n"
              "  $dispose$Res($tmp$0.&);\n"
              "  $dispose$Box(b.&);\n"
              "}\n"
              "func $f$2(self: *Res): void {\n"
              "  return;\n"
              "}\n"
              "func $dispose$Box(self: *Box): void {\n"
              "  $dispose$$x5b2$x5dRes(self.arr.&);\n"
              "  $dispose$$x3fRes(self.r.&);\n"
              "}\n"
              "func $dispose$$x3fRes(self: *?Res): void {\n"
              "  if (!#is_none(self.*)) {\n"
              "    $dispose$Res(#take(self.*).&);\n"
              "  }\n"
              "}\n"
              "func $dispose$Res(self: *Res): void {\n"
              "  $f$2(self);\n"
              "}\n"
              "func $dispose$$x5b2$x5dRes(self: *[2]Res): void {\n"
              "  for (var i = 2; i > 0; i = i - 1) {\n"
              "    $dispose$Res(self.*[i - 1].&);\n"
              "  }\n"
              "}\n",
              6,
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ---- 幂等复跑：匿名构造复跑零收集 + 合成 struct 顶级名去重 ---- */

TEST(PassN5IdempotentTest, RerunKeepsSameText) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "func f(): void {\n"
                    "  var x = .{ .a = 1, .b = true };\n"
                    "}\n";
  const char *expect = "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1): void {\n"
                       "  var x = .nonamed$1{a = 1, b = true};\n"
                       "}\n"
                       "struct nonamed$1 {\n"
                       "  a: i32;\n"
                       "  b: bool;\n"
                       "}\n";
  for (int round = 0; round < 2; round++) {
    SCOPED_TRACE(round);
    golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  }
  golden_env_destroy(&env);
}

/* ---- verify 出口契约：EXPR_CONSTRUCT TYPE 槽 NULL 即违约 ---- */

TEST(PassN5VerifyTest, RejectsAnonymousConstructResidue) {
  allocator_t *a = create_allocator(malloc, free);
  /* 匿名构造残留（TYPE 槽 NULL）→ 违约。 */
  node_t *root = create_node(a, CLUX_NODE_PROGRAM);
  node_t *anon = create_node(a, CLUX_NODE_EXPR_CONSTRUCT);
  node_add_child(root, anon);
  EXPECT_EQ(pass_verify(6, root), PASS_VERIFY_CONTRACT);
  delete_node(&root);
  /* 干净构造（TYPE 槽已具名）与空树通过。 */
  node_t *clean = create_node(a, CLUX_NODE_PROGRAM);
  node_t *constr = create_node(a, CLUX_NODE_EXPR_CONSTRUCT);
  node_t *type = create_node(a, CLUX_NODE_SYMBOL);
  node_add_child(constr, type); /* TYPE 槽（下标 0）非 NULL */
  node_add_child(clean, constr);
  EXPECT_EQ(pass_verify(6, clean), PASS_VERIFY_OK);
  delete_node(&clean);
  node_t *empty = create_node(a, CLUX_NODE_PROGRAM);
  EXPECT_EQ(pass_verify(6, empty), PASS_VERIFY_OK);
  delete_node(&empty);
  delete_allocator(&a);
}

/* ---- T10b：verify 出口契约——#dispose builtin 残留即违约 ---- */

/* 名字叶 location 指向静态文本区间（verify 谓词零分配区间比较——
   与 scan_anon_residue 镜像）。 */
static node_t *
n5v_builtin(allocator_t *a, const char *text, size_t len, size_t argc) {
  node_t *builtin = create_node(a, CLUX_NODE_EXPR_BUILTIN);
  node_t *name = create_node(a, CLUX_NODE_SYMBOL);
  location_t loc;
  memset(&loc, 0, sizeof(loc));
  loc.begin.offset = text;
  loc.end.offset = text + len;
  node_set_location(name, &loc);
  node_add_child(builtin, name); /* NAME 槽（下标 0） */
  for (size_t idx = 0; idx < argc; idx++) {
    node_t *arg = create_node(a, CLUX_NODE_SYMBOL);
    node_add_child(builtin, arg); /* FIRST_ARG 起 */
  }
  return builtin;
}

TEST(PassN5VerifyTest, RejectsDisposeBuiltinResidue) {
  allocator_t *a = create_allocator(malloc, free);
  /* #dispose(x) 残留（名字区间 "dispose" + 恰 1 实参）→ 违约。 */
  node_t *root = create_node(a, CLUX_NODE_PROGRAM);
  node_add_child(root, n5v_builtin(a, "dispose", 7, 1));
  EXPECT_EQ(pass_verify(6, root), PASS_VERIFY_CONTRACT);
  delete_node(&root);
  /* 负例：名字非 dispose（长度不符）→ 放行。 */
  node_t *other = create_node(a, CLUX_NODE_PROGRAM);
  node_add_child(other, n5v_builtin(a, "take", 4, 1));
  EXPECT_EQ(pass_verify(6, other), PASS_VERIFY_OK);
  delete_node(&other);
  /* 负例：dispose 名字但 2 实参（谓词镜像 n5_is_dispose_builtin）
   * → 放行。 */
  node_t *two = create_node(a, CLUX_NODE_PROGRAM);
  node_add_child(two, n5v_builtin(a, "#dispose", 7, 2));
  EXPECT_EQ(pass_verify(6, two), PASS_VERIFY_OK);
  delete_node(&two);
  delete_allocator(&a);
}

/* 真源 #dispose 经 N5 脱糖后 verify 干净（残留谓词不误伤脱糖产物）。 */
TEST(PassN5VerifyTest, DisposeSourceVerifiesClean) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  const char *src = "struct Res {\n"
                    "  v: i32;\n"
                    "  func __dispose__(self: *Res): void { return; }\n"
                    "}\n"
                    "func f(): void {\n"
                    "  var x: Res = .Res{ .v = 1 };\n"
                    "  #dispose(x);\n"
                    "}\n";
  parser_t *p = create_parser(a, "dispose.clux", src);
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  ASSERT_EQ(vec_get_size(parser_get_error(p)), 0u);
  node_t *out = pipeline_run_upto(env.sema, ast, 6);
  ASSERT_NE(out, nullptr) << "pipeline must succeed on #dispose source";
  EXPECT_EQ(pass_verify(6, out), PASS_VERIFY_OK);
  delete_parser(&p); /* ast 已被链消耗、out 归 final arena，均不释放 */
  golden_env_destroy(&env);
}

/* ---- T10b：lift 语句槽捕获 + skip_top 直通（§4.17 P3） ---- */

TEST(PassN5GoldenTest, LiftStatementSlotCaptureAndSkipTop) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "struct Res {\n"
              "  v: i32;\n"
              "  func __dispose__(self: *Res): void { return; }\n"
              "}\n"
              "func g(): Res {\n"
              "  return .Res{ .v = 1 };\n"
              "}\n"
              "func f(): void {\n"
              "  _ = g();\n"
              "  var x: Res = g();\n"
              "}\n",
              "struct Res {\n"
              "  v: i32;\n"
              "}\n"
              "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
              "var $f$2: $closure$2 = .$closure$2{$callee = $f$2};\n"
              "struct $closure$1 {\n"
              "  $callee: func (*$closure$1) -> Res;\n"
              "}\n"
              "struct $closure$2 {\n"
              "  $callee: func (*$closure$2) -> void;\n"
              "}\n"
              "func $f$1($env: *$closure$1): Res {\n"
              "  return .Res{v = 1};\n"
              "}\n"
              "func $f$2($env: *$closure$2): void {\n"
              "  var $tmp$0: Res = $f$1.$callee($f$1.&);\n"
              "  _ = $tmp$0;\n"
              "  $dispose$Res($tmp$0.&);\n"
              "  var x: Res = $f$1.$callee($f$1.&);\n"
              "  $dispose$Res(x.&);\n"
              "}\n"
              "func $f$3(self: *Res): void {\n"
              "  return;\n"
              "}\n"
              "func $dispose$Res(self: *Res): void {\n"
              "  $f$3(self);\n"
              "}\n",
              6,
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ---- T10b：$ret 物化两形态（return 根直通 / unwind 引用物化） ---- */

TEST(PassN5GoldenTest, ReturnRetMaterialization) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "struct Res {\n"
              "  v: i32;\n"
              "  func __dispose__(self: *Res): void { return; }\n"
              "}\n"
              "func g(): Res {\n"
              "  return .Res{ .v = 1 };\n"
              "}\n"
              "func f(c: bool): Res {\n"
              "  var x: Res = .Res{ .v = 2 };\n"
              "  if (c) {\n"
              "    return x;\n"
              "  }\n"
              "  return g();\n"
              "}\n",
              "struct Res {\n"
              "  v: i32;\n"
              "}\n"
              "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
              "var $f$2: $closure$2 = .$closure$2{$callee = $f$2};\n"
              "struct $closure$1 {\n"
              "  $callee: func (*$closure$1) -> Res;\n"
              "}\n"
              "struct $closure$2 {\n"
              "  $callee: func (*$closure$2, bool) -> Res;\n"
              "}\n"
              "func $f$1($env: *$closure$1): Res {\n"
              "  return .Res{v = 1};\n"
              "}\n"
              "func $f$2($env: *$closure$2, c: bool): Res {\n"
              "  var x: Res = .Res{v = 2};\n"
              "  if (c) {\n"
              "    var $ret$0: Res = x;\n"
              "    $dispose$Res(x.&);\n"
              "    return $ret$0;\n"
              "  }\n"
              "  $dispose$Res(x.&);\n"
              "  return $f$1.$callee($f$1.&);\n"
              "}\n"
              "func $f$3(self: *Res): void {\n"
              "  return;\n"
              "}\n"
              "func $dispose$Res(self: *Res): void {\n"
              "  $f$3(self);\n"
              "}\n",
              6,
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ---- T10b：循环降维——while cond 含根 → for(;;)+gate ---- */

TEST(PassN5GoldenTest, WhileCondLowering) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "struct Res {\n"
              "  v: i32;\n"
              "  func __dispose__(self: *Res): void { return; }\n"
              "}\n"
              "func g(): Res {\n"
              "  return .Res{ .v = 1 };\n"
              "}\n"
              "func check(r: Res): bool {\n"
              "  return true;\n"
              "}\n"
              "func f(): void {\n"
              "  while (check(g())) {\n"
              "    break;\n"
              "  }\n"
              "}\n",
              "struct Res {\n"
              "  v: i32;\n"
              "}\n"
              "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
              "var $f$2: $closure$2 = .$closure$2{$callee = $f$2};\n"
              "var $f$3: $closure$3 = .$closure$3{$callee = $f$3};\n"
              "struct $closure$1 {\n"
              "  $callee: func (*$closure$1) -> Res;\n"
              "}\n"
              "struct $closure$2 {\n"
              "  $callee: func (*$closure$2, Res) -> bool;\n"
              "}\n"
              "struct $closure$3 {\n"
              "  $callee: func (*$closure$3) -> void;\n"
              "}\n"
              "func $f$1($env: *$closure$1): Res {\n"
              "  return .Res{v = 1};\n"
              "}\n"
              "func $f$2($env: *$closure$2, r: Res): bool {\n"
              "  return true;\n"
              "}\n"
              "func $f$3($env: *$closure$3): void {\n"
              "  for (; ; ) {\n"
              "    {\n"
              "      var $tmp$0: Res = $f$1.$callee($f$1.&);\n"
              "      if ($f$2.$callee($f$2.&, $tmp$0)) {\n"
              "      } else {\n"
              "        $dispose$Res($tmp$0.&);\n"
              "        break;\n"
              "      }\n"
              "      $dispose$Res($tmp$0.&);\n"
              "    }\n"
              "    {\n"
              "      break;\n"
              "    }\n"
              "  }\n"
              "}\n"
              "func $f$4(self: *Res): void {\n"
              "  return;\n"
              "}\n"
              "func $dispose$Res(self: *Res): void {\n"
              "  $f$4(self);\n"
              "}\n",
              6,
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ---- T10b：循环降维——do-while continue 前插独立 gate ---- */

TEST(PassN5GoldenTest, DoWhileContinueGate) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "struct Res {\n"
              "  v: i32;\n"
              "  func __dispose__(self: *Res): void { return; }\n"
              "}\n"
              "func g(): Res {\n"
              "  return .Res{ .v = 1 };\n"
              "}\n"
              "func check(r: Res): bool {\n"
              "  return true;\n"
              "}\n"
              "func f(): void {\n"
              "  do {\n"
              "    continue;\n"
              "  } while (check(g()));\n"
              "}\n",
              "struct Res {\n"
              "  v: i32;\n"
              "}\n"
              "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
              "var $f$2: $closure$2 = .$closure$2{$callee = $f$2};\n"
              "var $f$3: $closure$3 = .$closure$3{$callee = $f$3};\n"
              "struct $closure$1 {\n"
              "  $callee: func (*$closure$1) -> Res;\n"
              "}\n"
              "struct $closure$2 {\n"
              "  $callee: func (*$closure$2, Res) -> bool;\n"
              "}\n"
              "struct $closure$3 {\n"
              "  $callee: func (*$closure$3) -> void;\n"
              "}\n"
              "func $f$1($env: *$closure$1): Res {\n"
              "  return .Res{v = 1};\n"
              "}\n"
              "func $f$2($env: *$closure$2, r: Res): bool {\n"
              "  return true;\n"
              "}\n"
              "func $f$3($env: *$closure$3): void {\n"
              "  for (; ; ) {\n"
              "    {\n"
              "      {\n"
              "        var $tmp$0: Res = $f$1.$callee($f$1.&);\n"
              "        if ($f$2.$callee($f$2.&, $tmp$0)) {\n"
              "        } else {\n"
              "          $dispose$Res($tmp$0.&);\n"
              "          break;\n"
              "        }\n"
              "        $dispose$Res($tmp$0.&);\n"
              "      }\n"
              "      continue;\n"
              "    }\n"
              "    {\n"
              "      var $tmp$1: Res = $f$1.$callee($f$1.&);\n"
              "      if ($f$2.$callee($f$2.&, $tmp$1)) {\n"
              "      } else {\n"
              "        $dispose$Res($tmp$1.&);\n"
              "        break;\n"
              "      }\n"
              "      $dispose$Res($tmp$1.&);\n"
              "    }\n"
              "  }\n"
              "}\n"
              "func $f$4(self: *Res): void {\n"
              "  return;\n"
              "}\n"
              "func $dispose$Res(self: *Res): void {\n"
              "  $f$4(self);\n"
              "}\n",
              6,
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ---- T10b：循环降维——for cond 含根 → gate 入 body 首 + COND 槽置空 ---- */

TEST(PassN5GoldenTest, ForCondLowering) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "struct Res {\n"
              "  v: i32;\n"
              "  func __dispose__(self: *Res): void { return; }\n"
              "}\n"
              "func g(): Res {\n"
              "  return .Res{ .v = 1 };\n"
              "}\n"
              "func check(r: Res): bool {\n"
              "  return true;\n"
              "}\n"
              "func f(): void {\n"
              "  for (var i = 0; check(g()); i = i + 1) {\n"
              "    break;\n"
              "  }\n"
              "}\n",
              "struct Res {\n"
              "  v: i32;\n"
              "}\n"
              "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
              "var $f$2: $closure$2 = .$closure$2{$callee = $f$2};\n"
              "var $f$3: $closure$3 = .$closure$3{$callee = $f$3};\n"
              "struct $closure$1 {\n"
              "  $callee: func (*$closure$1) -> Res;\n"
              "}\n"
              "struct $closure$2 {\n"
              "  $callee: func (*$closure$2, Res) -> bool;\n"
              "}\n"
              "struct $closure$3 {\n"
              "  $callee: func (*$closure$3) -> void;\n"
              "}\n"
              "func $f$1($env: *$closure$1): Res {\n"
              "  return .Res{v = 1};\n"
              "}\n"
              "func $f$2($env: *$closure$2, r: Res): bool {\n"
              "  return true;\n"
              "}\n"
              "func $f$3($env: *$closure$3): void {\n"
              "  for (var i: i32 = 0i32; ; i = i + 1) {\n"
              "    {\n"
              "      var $tmp$0: Res = $f$1.$callee($f$1.&);\n"
              "      if ($f$2.$callee($f$2.&, $tmp$0)) {\n"
              "      } else {\n"
              "        $dispose$Res($tmp$0.&);\n"
              "        break;\n"
              "      }\n"
              "      $dispose$Res($tmp$0.&);\n"
              "    }\n"
              "    {\n"
              "      break;\n"
              "    }\n"
              "  }\n"
              "}\n"
              "func $f$4(self: *Res): void {\n"
              "  return;\n"
              "}\n"
              "func $dispose$Res(self: *Res): void {\n"
              "  $f$4(self);\n"
              "}\n",
              6,
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ---- T10b：惰性父（&&）整棵解除武装——不捕获不析构（保守泄漏） ---- */

TEST(PassN5GoldenTest, LazyParentNoCapture) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "struct Res {\n"
              "  v: i32;\n"
              "  func __dispose__(self: *Res): void { return; }\n"
              "}\n"
              "func g(): Res {\n"
              "  return .Res{ .v = 1 };\n"
              "}\n"
              "func check(r: Res): bool {\n"
              "  return true;\n"
              "}\n"
              "func f(flag: bool): void {\n"
              "  _ = flag && check(g());\n"
              "}\n",
              "struct Res {\n"
              "  v: i32;\n"
              "}\n"
              "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
              "var $f$2: $closure$2 = .$closure$2{$callee = $f$2};\n"
              "var $f$3: $closure$3 = .$closure$3{$callee = $f$3};\n"
              "struct $closure$1 {\n"
              "  $callee: func (*$closure$1) -> Res;\n"
              "}\n"
              "struct $closure$2 {\n"
              "  $callee: func (*$closure$2, Res) -> bool;\n"
              "}\n"
              "struct $closure$3 {\n"
              "  $callee: func (*$closure$3, bool) -> void;\n"
              "}\n"
              "func $f$1($env: *$closure$1): Res {\n"
              "  return .Res{v = 1};\n"
              "}\n"
              "func $f$2($env: *$closure$2, r: Res): bool {\n"
              "  return true;\n"
              "}\n"
              "func $f$3($env: *$closure$3, flag: bool): void {\n"
              "  _ = flag && $f$2.$callee($f$2.&, $f$1.$callee($f$1.&));\n"
              "}\n"
              "func $f$4(self: *Res): void {\n"
              "  return;\n"
              "}\n",
              6,
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ---- T10b：#dispose 非裸叶实参——CALL 实参经类型重放器自动 .& ---- */

TEST(PassN5GoldenTest, DisposeNonLeafCallArg) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "struct Res {\n"
              "  v: i32;\n"
              "  func __dispose__(self: *Res): void { return; }\n"
              "}\n"
              "func g(): Res {\n"
              "  return .Res{ .v = 1 };\n"
              "}\n"
              "func f(): void {\n"
              "  #dispose(g());\n"
              "}\n",
              "struct Res {\n"
              "  v: i32;\n"
              "}\n"
              "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
              "var $f$2: $closure$2 = .$closure$2{$callee = $f$2};\n"
              "struct $closure$1 {\n"
              "  $callee: func (*$closure$1) -> Res;\n"
              "}\n"
              "struct $closure$2 {\n"
              "  $callee: func (*$closure$2) -> void;\n"
              "}\n"
              "func $f$1($env: *$closure$1): Res {\n"
              "  return .Res{v = 1};\n"
              "}\n"
              "func $f$2($env: *$closure$2): void {\n"
              "  $dispose$Res($f$1.$callee($f$1.&).&);\n"
              "}\n"
              "func $f$3(self: *Res): void {\n"
              "  return;\n"
              "}\n"
              "func $dispose$Res(self: *Res): void {\n"
              "  $f$3(self);\n"
              "}\n",
              6,
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ---- T10b：lift 产物幂等复跑（确定性：两轮同文本） ---- */

TEST(PassN5IdempotentTest, RerunLiftStable) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "struct Res {\n"
                    "  v: i32;\n"
                    "  func __dispose__(self: *Res): void { return; }\n"
                    "}\n"
                    "func g(): Res {\n"
                    "  return .Res{ .v = 1 };\n"
                    "}\n"
                    "func check(r: Res): bool {\n"
                    "  return true;\n"
                    "}\n"
                    "func f(c: bool): Res {\n"
                    "  _ = g();\n"
                    "  while (check(g())) {\n"
                    "    break;\n"
                    "  }\n"
                    "  var x: Res = .Res{ .v = 2 };\n"
                    "  if (c) {\n"
                    "    return x;\n"
                    "  }\n"
                    "  return g();\n"
                    "}\n";
  const char *expect = "struct Res {\n"
                       "  v: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "var $f$2: $closure$2 = .$closure$2{$callee = $f$2};\n"
                       "var $f$3: $closure$3 = .$closure$3{$callee = $f$3};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1) -> Res;\n"
                       "}\n"
                       "struct $closure$2 {\n"
                       "  $callee: func (*$closure$2, Res) -> bool;\n"
                       "}\n"
                       "struct $closure$3 {\n"
                       "  $callee: func (*$closure$3, bool) -> Res;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1): Res {\n"
                       "  return .Res{v = 1};\n"
                       "}\n"
                       "func $f$2($env: *$closure$2, r: Res): bool {\n"
                       "  return true;\n"
                       "}\n"
                       "func $f$3($env: *$closure$3, c: bool): Res {\n"
                       "  var $tmp$0: Res = $f$1.$callee($f$1.&);\n"
                       "  _ = $tmp$0;\n"
                       "  $dispose$Res($tmp$0.&);\n"
                       "  for (; ; ) {\n"
                       "    {\n"
                       "      var $tmp$1: Res = $f$1.$callee($f$1.&);\n"
                       "      if ($f$2.$callee($f$2.&, $tmp$1)) {\n"
                       "      } else {\n"
                       "        $dispose$Res($tmp$1.&);\n"
                       "        break;\n"
                       "      }\n"
                       "      $dispose$Res($tmp$1.&);\n"
                       "    }\n"
                       "    {\n"
                       "      break;\n"
                       "    }\n"
                       "  }\n"
                       "  var x: Res = .Res{v = 2};\n"
                       "  if (c) {\n"
                       "    var $ret$2: Res = x;\n"
                       "    $dispose$Res(x.&);\n"
                       "    return $ret$2;\n"
                       "  }\n"
                       "  $dispose$Res(x.&);\n"
                       "  return $f$1.$callee($f$1.&);\n"
                       "}\n"
                       "func $f$4(self: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $dispose$Res(self: *Res): void {\n"
                       "  $f$4(self);\n"
                       "}\n";
  for (int round = 0; round < 2; round++) {
    SCOPED_TRACE(round);
    golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  }
  golden_env_destroy(&env);
}

/* ---- 生命周期初始化退化（§3.15.5）：var 定义槽 → 到位构造 ---- */

/* 同型构造 + 指针 self __init__ → var=undefined + __init__(x.&, 字段值)；
   同型值 + 指针 self/src __init_copy__ → var=undefined + __init_copy__(y.&, x.&)。
   块尾 unwind 照常逆序析构。无钩子形态见下个用例。 */
TEST(PassN5GoldenTest, LifecycleInitAndCopyDesugar) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src =
      "struct Res {\n"
      "  v: i32;\n"
      "  func __init__(self: *Res, n: i32): void { return; }\n"
      "  func __init_copy__(self: *Res, src: *Res): void { return; }\n"
      "  func __dispose__(self: *Res): void { return; }\n"
      "}\n"
      "func f(n: i32): void {\n"
      "  var x: Res = .Res{ n };\n"
      "  var y: Res = x;\n"
      "}\n";
  const char *expect = "struct Res {\n"
                       "  v: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1, i32) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1, n: i32): void {\n"
                       "  var x: Res = undefined;\n"
                       "  $f$2(x.&, n);\n"
                       "  var y: Res = undefined;\n"
                       "  $f$3(y.&, x.&);\n"
                       "  $dispose$Res(y.&);\n"
                       "  $dispose$Res(x.&);\n"
                       "}\n"
                       "func $f$2(self: *Res, n: i32): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$3(self: *Res, src: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$4(self: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $dispose$Res(self: *Res): void {\n"
                       "  $f$4(self);\n"
                       "}\n";
  golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* 无钩子/值语义 self → 保守直通不退化（构造与拷贝形态原样保留）。 */
TEST(PassN5GoldenTest, LifecyclePassthroughWithoutHook) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "struct Plain {\n"
                    "  v: i32;\n"
                    "  func __init__(self: Plain, n: i32): void { return; }\n"
                    "}\n"
                    "func f(n: i32): void {\n"
                    "  var x: Plain = .Plain{ .v = n };\n"
                    "  var y: Plain = x;\n"
                    "}\n";
  const char *expect = "struct Plain {\n"
                       "  v: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1, i32) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1, n: i32): void {\n"
                       "  var x: Plain = .Plain{v = n};\n"
                       "  var y: Plain = x;\n"
                       "}\n"
                       "func $f$2(self: Plain, n: i32): void {\n"
                       "  return;\n"
                       "}\n";
  golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* 幂等复跑：退化后 VALUE=undefined（可退化形态消失），复跑原样。 */
TEST(PassN5IdempotentTest, LifecycleDesugarRerunKeepsSameText) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "struct Res {\n"
                    "  v: i32;\n"
                    "  func __init__(self: *Res, n: i32): void { return; }\n"
                    "  func __dispose__(self: *Res): void { return; }\n"
                    "}\n"
                    "func f(n: i32): void {\n"
                    "  var x: Res = .Res{ n };\n"
                    "}\n";
  const char *expect = "struct Res {\n"
                       "  v: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1, i32) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1, n: i32): void {\n"
                       "  var x: Res = undefined;\n"
                       "  $f$2(x.&, n);\n"
                       "  $dispose$Res(x.&);\n"
                       "}\n"
                       "func $f$2(self: *Res, n: i32): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$3(self: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $dispose$Res(self: *Res): void {\n"
                       "  $f$3(self);\n"
                       "}\n";
  for (int round = 0; round < 2; round++) {
    SCOPED_TRACE(round);
    golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  }
  golden_env_destroy(&env);
}

/* ---- 生命周期实参传递退化（§3.15.5）：形参目标位构造 ---- */

/* g(x)（x: Res 同型、形参 r: Res、Res 有指针self/src 的 __init_copy__）
   → var $tmp$init$N: Res = undefined; __init_copy__($tmp.&, x.&);
   g($tmp$init$N)；$tmp 活到块尾（unwind 在 x 前逆序析构）。 */
TEST(PassN5GoldenTest, LifecycleArgPassingDesugar) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "struct Res {\n"
                    "  v: i32;\n"
                    "  func __init__(self: *Res, n: i32): void { return; }\n"
                    "  func __init_copy__(self: *Res, src: *Res): void "
                    "{ return; }\n"
                    "  func __dispose__(self: *Res): void { return; }\n"
                    "}\n"
                    "func f(n: i32): void {\n"
                    "  var x: Res = .Res{ n };\n"
                    "  g(x);\n"
                    "}\n"
                    "func g(r: Res): void { return; }\n";
  const char *expect = "struct Res {\n"
                       "  v: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "var $f$2: $closure$2 = .$closure$2{$callee = $f$2};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1, i32) -> void;\n"
                       "}\n"
                       "struct $closure$2 {\n"
                       "  $callee: func (*$closure$2, Res) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1, n: i32): void {\n"
                       "  var x: Res = undefined;\n"
                       "  $f$3(x.&, n);\n"
                       "  var $tmp$init$0: Res = undefined;\n"
                       "  $f$4($tmp$init$0.&, x.&);\n"
                       "  $f$2.$callee($f$2.&, $tmp$init$0);\n"
                       "  $dispose$Res($tmp$init$0.&);\n"
                       "  $dispose$Res(x.&);\n"
                       "}\n"
                       "func $f$2($env: *$closure$2, r: Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$3(self: *Res, n: i32): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$4(self: *Res, src: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$5(self: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $dispose$Res(self: *Res): void {\n"
                       "  $f$5(self);\n"
                       "}\n";
  golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ---- 生命周期 return 槽退化（§3.15.5 批C）：返回值目标位构造 ---- */

/* return x（x: Res 用户名字叶、返回类型 Res、Res 有指针 self/src 的
   __init_copy__）→ var $tmp$init$N: Res = undefined; __init_copy__
   ($tmp.&, x.&); return $tmp$init$N;——$tmp 不入 unwind（所有权随
   return 流出），x 块尾照常析构。 */
TEST(PassN5GoldenTest, LifecycleReturnDesugar) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src =
      "struct Res {\n"
      "  v: i32;\n"
      "  func __init__(self: *Res, n: i32): void { return; }\n"
      "  func __init_copy__(self: *Res, src: *Res): void { return; }\n"
      "  func __dispose__(self: *Res): void { return; }\n"
      "}\n"
      "func f(n: i32): Res {\n"
      "  var x: Res = .Res{ n };\n"
      "  return x;\n"
      "}\n";
  const char *expect = "struct Res {\n"
                       "  v: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1, i32) -> Res;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1, n: i32): Res {\n"
                       "  var x: Res = undefined;\n"
                       "  $f$2(x.&, n);\n"
                       "  var $tmp$init$0: Res = undefined;\n"
                       "  $f$3($tmp$init$0.&, x.&);\n"
                       "  $dispose$Res(x.&);\n"
                       "  return $tmp$init$0;\n"
                       "}\n"
                       "func $f$2(self: *Res, n: i32): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$3(self: *Res, src: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$4(self: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $dispose$Res(self: *Res): void {\n"
                       "  $f$4(self);\n"
                       "}\n";
  golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* 返回类型非 struct（i32）→ 保守直通不退化（return 原样）。 */
TEST(PassN5GoldenTest, LifecycleReturnPassthrough) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "func f(n: i32): i32 {\n"
                    "  var m: i32 = n;\n"
                    "  return m;\n"
                    "}\n";
  const char *expect = "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1, i32) -> i32;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1, n: i32): i32 {\n"
                       "  var m: i32 = n;\n"
                       "  return m;\n"
                       "}\n";
  golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* 幂等复跑：退化后 return 值是 $tmp$init$N 合成名（无用户名可退化），
   复跑原样。 */
TEST(PassN5IdempotentTest, LifecycleReturnRerunKeepsSameText) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src =
      "struct Res {\n"
      "  v: i32;\n"
      "  func __init__(self: *Res, n: i32): void { return; }\n"
      "  func __init_copy__(self: *Res, src: *Res): void { return; }\n"
      "  func __dispose__(self: *Res): void { return; }\n"
      "}\n"
      "func f(n: i32): Res {\n"
      "  var x: Res = .Res{ n };\n"
      "  return x;\n"
      "}\n";
  const char *expect = "struct Res {\n"
                       "  v: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1, i32) -> Res;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1, n: i32): Res {\n"
                       "  var x: Res = undefined;\n"
                       "  $f$2(x.&, n);\n"
                       "  var $tmp$init$0: Res = undefined;\n"
                       "  $f$3($tmp$init$0.&, x.&);\n"
                       "  $dispose$Res(x.&);\n"
                       "  return $tmp$init$0;\n"
                       "}\n"
                       "func $f$2(self: *Res, n: i32): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$3(self: *Res, src: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$4(self: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $dispose$Res(self: *Res): void {\n"
                       "  $f$4(self);\n"
                       "}\n";
  for (int round = 0; round < 2; round++) {
    SCOPED_TRACE(round);
    golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  }
  golden_env_destroy(&env);
}

/* ---- 生命周期字段构造槽退化（§3.15.5 批C）：字段目标位构造 ---- */

/* var o: Outer = .Outer{ .r = x, .w = n }（Outer 不整体退化、字段
   r: Res、x 用户名字叶类型 Res、Res 有指针 self/src __init_copy__）→
   先 var $tmp$init$N: Res = undefined; __init_copy__($tmp.&, x.&);
   再 var o = .Outer{r = $tmp$init$N, w = n}；$tmp 活到块尾（unwind
   逆序析构），o 字段经引擎 copy 深克隆无别名。Outer 含 Res 字段 →
   $dispose$Outer 逆声明序析构可丢弃字段。 */
TEST(PassN5GoldenTest, LifecycleFieldDesugar) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src =
      "struct Res {\n"
      "  v: i32;\n"
      "  func __init__(self: *Res, n: i32): void { return; }\n"
      "  func __init_copy__(self: *Res, src: *Res): void { return; }\n"
      "  func __dispose__(self: *Res): void { return; }\n"
      "}\n"
      "struct Outer {\n"
      "  r: Res;\n"
      "  w: i32;\n"
      "}\n"
      "func f(n: i32): void {\n"
      "  var x: Res = .Res{ n };\n"
      "  var o: Outer = .Outer{ .r = x, .w = n };\n"
      "}\n";
  const char *expect = "struct Res {\n"
                       "  v: i32;\n"
                       "}\n"
                       "struct Outer {\n"
                       "  r: Res;\n"
                       "  w: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1, i32) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1, n: i32): void {\n"
                       "  var x: Res = undefined;\n"
                       "  $f$2(x.&, n);\n"
                       "  var $tmp$init$0: Res = undefined;\n"
                       "  $f$3($tmp$init$0.&, x.&);\n"
                       "  var o: Outer = .Outer{r = $tmp$init$0, w = n};\n"
                       "  $dispose$Res($tmp$init$0.&);\n"
                       "  $dispose$Outer(o.&);\n"
                       "  $dispose$Res(x.&);\n"
                       "}\n"
                       "func $f$2(self: *Res, n: i32): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$3(self: *Res, src: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$4(self: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $dispose$Res(self: *Res): void {\n"
                       "  $f$4(self);\n"
                       "}\n"
                       "func $dispose$Outer(self: *Outer): void {\n"
                       "  $dispose$Res(self.r.&);\n"
                       "}\n";
  golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* 字段类型无 __init_copy__ 钩子（Plain 值语义 self）→ 字段槽保守
   直通不退化（构造原样，仅空格规范化）。Outer 无 disposable 字段
   → 无 $dispose$Outer、var o 不入 unwind。 */
TEST(PassN5GoldenTest, LifecycleFieldPassthrough) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "struct Plain {\n"
                    "  v: i32;\n"
                    "  func __init__(self: Plain, n: i32): void { return; }\n"
                    "}\n"
                    "struct Outer {\n"
                    "  p: Plain;\n"
                    "  w: i32;\n"
                    "}\n"
                    "func f(n: i32, m: Plain): void {\n"
                    "  var o: Outer = .Outer{ .p = m, .w = n };\n"
                    "}\n";
  const char *expect = "struct Plain {\n"
                       "  v: i32;\n"
                       "}\n"
                       "struct Outer {\n"
                       "  p: Plain;\n"
                       "  w: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1, i32, Plain) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1, n: i32, m: Plain): "
                       "void {\n"
                       "  var o: Outer = .Outer{p = m, w = n};\n"
                       "}\n"
                       "func $f$2(self: Plain, n: i32): void {\n"
                       "  return;\n"
                       "}\n";
  golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* 幂等复跑：退化后字段值是 $tmp$init$N 合成名（无用户名可退化），
   复跑原样。 */
TEST(PassN5IdempotentTest, LifecycleFieldRerunKeepsSameText) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src =
      "struct Res {\n"
      "  v: i32;\n"
      "  func __init__(self: *Res, n: i32): void { return; }\n"
      "  func __init_copy__(self: *Res, src: *Res): void { return; }\n"
      "  func __dispose__(self: *Res): void { return; }\n"
      "}\n"
      "struct Outer {\n"
      "  r: Res;\n"
      "  w: i32;\n"
      "}\n"
      "func f(n: i32): void {\n"
      "  var x: Res = .Res{ n };\n"
      "  var o: Outer = .Outer{ .r = x, .w = n };\n"
      "}\n";
  const char *expect = "struct Res {\n"
                       "  v: i32;\n"
                       "}\n"
                       "struct Outer {\n"
                       "  r: Res;\n"
                       "  w: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1, i32) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1, n: i32): void {\n"
                       "  var x: Res = undefined;\n"
                       "  $f$2(x.&, n);\n"
                       "  var $tmp$init$0: Res = undefined;\n"
                       "  $f$3($tmp$init$0.&, x.&);\n"
                       "  var o: Outer = .Outer{r = $tmp$init$0, w = n};\n"
                       "  $dispose$Res($tmp$init$0.&);\n"
                       "  $dispose$Outer(o.&);\n"
                       "  $dispose$Res(x.&);\n"
                       "}\n"
                       "func $f$2(self: *Res, n: i32): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$3(self: *Res, src: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$4(self: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $dispose$Res(self: *Res): void {\n"
                       "  $f$4(self);\n"
                       "}\n"
                       "func $dispose$Outer(self: *Outer): void {\n"
                       "  $dispose$Res(self.r.&);\n"
                       "}\n";
  for (int round = 0; round < 2; round++) {
    SCOPED_TRACE(round);
    golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  }
  golden_env_destroy(&env);
}

/* ---- 生命周期隐式构造退化（§3.15.5 批F-2）：异型源 + 单参 __init__
        —— 同型 COPY 优先，仅异型名字叶源退化 __init__(self, src)
        直传（src_ptr=0 不加 .&），$tmp$init$N 中转与 __init_copy__
        同款结构 ---- */

/* var w: Res = n（n: i32 异型名字叶、Res 有指针 self + 单参 __init__）
   → var w: Res = undefined; __init__(w.&, n)——源直传不加 .&
   （区别于 __init_copy__ 的 x.&）。同型 __init_copy__ 存在但不参与
   （异型源不走 copy 槽）。 */
TEST(PassN5GoldenTest, LifecycleImplicitInitVarDesugar) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "struct Res {\n"
                    "  v: i32;\n"
                    "  func __init__(self: *Res, n: i32): void { return; }\n"
                    "  func __init_copy__(self: *Res, src: *Res): void "
                    "{ return; }\n"
                    "  func __dispose__(self: *Res): void { return; }\n"
                    "}\n"
                    "func f(n: i32): void {\n"
                    "  var w: Res = n;\n"
                    "}\n";
  const char *expect = "struct Res {\n"
                       "  v: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1, i32) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1, n: i32): void {\n"
                       "  var w: Res = undefined;\n"
                       "  $f$2(w.&, n);\n"
                       "  $dispose$Res(w.&);\n"
                       "}\n"
                       "func $f$2(self: *Res, n: i32): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$3(self: *Res, src: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$4(self: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $dispose$Res(self: *Res): void {\n"
                       "  $f$4(self);\n"
                       "}\n";
  golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* g(n)（形参 r: Res、实参 n: i32 异型名字叶）→ var $tmp$init$N:
   Res = undefined; __init__($tmp.&, n); g($tmp$init$N)——实参槽中转
   与 __init_copy__ 同款，仅钩子与源包裹不同（源直传）。 */
TEST(PassN5GoldenTest, LifecycleImplicitInitArgDesugar) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "struct Res {\n"
                    "  v: i32;\n"
                    "  func __init__(self: *Res, n: i32): void { return; }\n"
                    "  func __init_copy__(self: *Res, src: *Res): void "
                    "{ return; }\n"
                    "  func __dispose__(self: *Res): void { return; }\n"
                    "}\n"
                    "func f(n: i32): void {\n"
                    "  g(n);\n"
                    "}\n"
                    "func g(r: Res): void { return; }\n";
  const char *expect = "struct Res {\n"
                       "  v: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "var $f$2: $closure$2 = .$closure$2{$callee = $f$2};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1, i32) -> void;\n"
                       "}\n"
                       "struct $closure$2 {\n"
                       "  $callee: func (*$closure$2, Res) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1, n: i32): void {\n"
                       "  var $tmp$init$0: Res = undefined;\n"
                       "  $f$3($tmp$init$0.&, n);\n"
                       "  $f$2.$callee($f$2.&, $tmp$init$0);\n"
                       "  $dispose$Res($tmp$init$0.&);\n"
                       "}\n"
                       "func $f$2($env: *$closure$2, r: Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$3(self: *Res, n: i32): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$4(self: *Res, src: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$5(self: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $dispose$Res(self: *Res): void {\n"
                       "  $f$5(self);\n"
                       "}\n";
  golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* return n（返回类型 Res、n: i32 异型名字叶）→ var $tmp$init$N:
   Res = undefined; __init__($tmp.&, n); return $tmp$init$N——$tmp
   不入 unwind（所有权随 return 流出）。 */
TEST(PassN5GoldenTest, LifecycleImplicitInitReturnDesugar) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src =
      "struct Res {\n"
      "  v: i32;\n"
      "  func __init__(self: *Res, n: i32): void { return; }\n"
      "  func __init_copy__(self: *Res, src: *Res): void { return; }\n"
      "  func __dispose__(self: *Res): void { return; }\n"
      "}\n"
      "func f(n: i32): Res {\n"
      "  return n;\n"
      "}\n";
  const char *expect = "struct Res {\n"
                       "  v: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1, i32) -> Res;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1, n: i32): Res {\n"
                       "  var $tmp$init$0: Res = undefined;\n"
                       "  $f$2($tmp$init$0.&, n);\n"
                       "  return $tmp$init$0;\n"
                       "}\n"
                       "func $f$2(self: *Res, n: i32): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$3(self: *Res, src: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$4(self: *Res): void {\n"
                       "  return;\n"
                       "}\n";
  golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* .Outer{ .r = n, .w = n }（字段 r: Res、n: i32 异型名字叶）→
   先 var $tmp$init$N: Res = undefined; __init__($tmp.&, n);
   再 .Outer{r = $tmp$init$N, w = n}——字段槽中转同款。 */
TEST(PassN5GoldenTest, LifecycleImplicitInitFieldDesugar) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src =
      "struct Res {\n"
      "  v: i32;\n"
      "  func __init__(self: *Res, n: i32): void { return; }\n"
      "  func __init_copy__(self: *Res, src: *Res): void { return; }\n"
      "  func __dispose__(self: *Res): void { return; }\n"
      "}\n"
      "struct Outer {\n"
      "  r: Res;\n"
      "  w: i32;\n"
      "}\n"
      "func f(n: i32): void {\n"
      "  var o: Outer = .Outer{ .r = n, .w = n };\n"
      "}\n";
  const char *expect = "struct Res {\n"
                       "  v: i32;\n"
                       "}\n"
                       "struct Outer {\n"
                       "  r: Res;\n"
                       "  w: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1, i32) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1, n: i32): void {\n"
                       "  var $tmp$init$0: Res = undefined;\n"
                       "  $f$2($tmp$init$0.&, n);\n"
                       "  var o: Outer = .Outer{r = $tmp$init$0, w = n};\n"
                       "  $dispose$Res($tmp$init$0.&);\n"
                       "  $dispose$Outer(o.&);\n"
                       "}\n"
                       "func $f$2(self: *Res, n: i32): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$3(self: *Res, src: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$4(self: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $dispose$Outer(self: *Outer): void {\n"
                       "  $dispose$Res(self.r.&);\n"
                       "}\n"
                       "func $dispose$Res(self: *Res): void {\n"
                       "  $f$4(self);\n"
                       "}\n";
  golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* 优先级（§3.15.5 矩阵第五行）：同型源 x: Res 走 __init_copy__
   （源加 .&），异型源 n: i32 走单参 __init__（源直传）——同一
   struct 双钩子并存时按源形态分派，不混用。 */
TEST(PassN5GoldenTest, LifecycleImplicitInitCopyPriority) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src =
      "struct Res {\n"
      "  v: i32;\n"
      "  func __init__(self: *Res, n: i32): void { return; }\n"
      "  func __init_copy__(self: *Res, src: *Res): void { return; }\n"
      "  func __dispose__(self: *Res): void { return; }\n"
      "}\n"
      "func f(n: i32, x: Res): void {\n"
      "  var a: Res = x;\n"
      "  var b: Res = n;\n"
      "}\n";
  const char *expect = "struct Res {\n"
                       "  v: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1, i32, Res) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1, n: i32, x: Res): "
                       "void {\n"
                       "  var a: Res = undefined;\n"
                       "  $f$3(a.&, x.&);\n"
                       "  var b: Res = undefined;\n"
                       "  $f$2(b.&, n);\n"
                       "  $dispose$Res(b.&);\n"
                       "  $dispose$Res(a.&);\n"
                       "}\n"
                       "func $f$2(self: *Res, n: i32): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$3(self: *Res, src: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$4(self: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $dispose$Res(self: *Res): void {\n"
                       "  $f$4(self);\n"
                       "}\n";
  golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* 保守面——钩子形状不资格：__init__ 0 非 self 形参（W0）/ 2 非
   self 形参（W2）/ self 非指针（WV）均不退化。异型源（n: i32）不
   命中单参 __init__ 谓词即无合法初始化通道——check-1 门禁按
   safe_cast 通道拒绝（2026-12-04 裁决：memcpy 位拷贝直通只限
   同型），管线失败并产 cast 诊断；同型直通另见
   ConservativePassthroughChecksClean。 */
TEST(PassN5GoldenTest, LifecycleImplicitInitConservativeHookShapes) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "struct W0 {\n"
                    "  v: i32;\n"
                    "  func __init__(self: *W0): void { return; }\n"
                    "}\n"
                    "struct W2 {\n"
                    "  v: i32;\n"
                    "  func __init__(self: *W2, a: i32, b: i32): void "
                    "{ return; }\n"
                    "}\n"
                    "struct WV {\n"
                    "  v: i32;\n"
                    "  func __init__(self: WV, n: i32): void { return; }\n"
                    "}\n"
                    "func f(n: i32): void {\n"
                    "  var a: W0 = n;\n"
                    "  var b: W2 = n;\n"
                    "  var c: WV = n;\n"
                    "}\n";
  allocator_t *a = env.a;
  parser_t *p = create_parser(a, "golden.clux", src);
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr) << "src=" << src;
  ASSERT_EQ(vec_get_size(parser_get_error(p)), 0u) << "src=" << src;
  node_t *out = pipeline_run_upto(env.sema, ast, 6);
  EXPECT_EQ(out, nullptr) << "src=" << src;
  ASSERT_TRUE(clux_context_diag_has_error(env.ctx)) << "src=" << src;
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  ASSERT_NE(diag, nullptr);
  EXPECT_TRUE(strstr(string_get_data(diag), "cannot safely cast") != nullptr)
      << "diag=" << string_get_data(diag);
  delete_string(&diag);
  delete_parser(&p); /* 输入树已被 pass 链消耗，不释放 */
  golden_env_destroy(&env);
}

/* 保守面——源/形参形态不资格：字面量源（5，i32 vs f64 形参不
   判等）/ 异型形参源（m: i32）/ 成员访问源（o.w）均不退化，异型
   不命中谓词无合法初始化通道——check-1 按 safe_cast 通道拒绝
   （cast 诊断），管线失败。同型源直通见 check 侧
   ConservativePassthroughChecksClean。 */
TEST(PassN5GoldenTest, LifecycleImplicitInitConservativeSourceForms) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "struct Wrap {\n"
                    "  v: i32;\n"
                    "  func __init__(self: *Wrap, x: f64): void { return; }\n"
                    "}\n"
                    "struct Outer {\n"
                    "  w: i32;\n"
                    "}\n"
                    "func f(o: Outer, m: i32): void {\n"
                    "  var a: Wrap = 5;\n"
                    "  var b: Wrap = o.w;\n"
                    "  var c: Wrap = m;\n"
                    "}\n";
  allocator_t *a = env.a;
  parser_t *p = create_parser(a, "golden.clux", src);
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr) << "src=" << src;
  ASSERT_EQ(vec_get_size(parser_get_error(p)), 0u) << "src=" << src;
  node_t *out = pipeline_run_upto(env.sema, ast, 6);
  EXPECT_EQ(out, nullptr) << "src=" << src;
  ASSERT_TRUE(clux_context_diag_has_error(env.ctx)) << "src=" << src;
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  ASSERT_NE(diag, nullptr);
  EXPECT_TRUE(strstr(string_get_data(diag), "cannot safely cast") != nullptr)
      << "diag=" << string_get_data(diag);
  delete_string(&diag);
  delete_parser(&p); /* 输入树已被 pass 链消耗，不释放 */
  golden_env_destroy(&env);
}

/* 幂等复跑：退化产物 $f$N callee + $tmp$init$N 合成名（$ 前缀豁免），
   var VALUE=undefined（可退化形态消失），复跑原样。 */
TEST(PassN5IdempotentTest, LifecycleImplicitInitRerunKeepsSameText) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "struct Res {\n"
                    "  v: i32;\n"
                    "  func __init__(self: *Res, n: i32): void { return; }\n"
                    "  func __init_copy__(self: *Res, src: *Res): void "
                    "{ return; }\n"
                    "  func __dispose__(self: *Res): void { return; }\n"
                    "}\n"
                    "func f(n: i32): void {\n"
                    "  var w: Res = n;\n"
                    "}\n";
  const char *expect = "struct Res {\n"
                       "  v: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1, i32) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1, n: i32): void {\n"
                       "  var w: Res = undefined;\n"
                       "  $f$2(w.&, n);\n"
                       "  $dispose$Res(w.&);\n"
                       "}\n"
                       "func $f$2(self: *Res, n: i32): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$3(self: *Res, src: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$4(self: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $dispose$Res(self: *Res): void {\n"
                       "  $f$4(self);\n"
                       "}\n";
  for (int round = 0; round < 2; round++) {
    SCOPED_TRACE(round);
    golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  }
  golden_env_destroy(&env);
}

/* 保守面缺口验收（check ⊄ N5，2026-12-04 复核发现）：字面量源 5 +
   __init__ 形参类型恰好判等（x: i32）——check-1 的
   check_implicit_init_hit 只查类型不查源形态（字面量非用户名字叶），
   N5 退化面包在 n5_is_name_form 内不退化。按「check 放行面严格 ⊆
   N5 退化面」不变量，此形态无合法初始化通道应报 cast 诊断；当前实现
   check 放行 + N5 直通，管线静默产出 var w: WL = 5（位拷贝垃圾初始化
   无诊断）。期望诊断即本测试为红——check1 四放行点补源形态判定
   （用户名字叶）后转绿。 */
TEST(PassN5GoldenTest, LifecycleImplicitInitLiteralSourceNotNameLeaf) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "struct WL {\n"
                    "  v: i32;\n"
                    "  func __init__(self: *WL, x: i32): void { return; }\n"
                    "}\n"
                    "func f(): void {\n"
                    "  var w: WL = 5;\n"
                    "}\n";
  allocator_t *a = env.a;
  parser_t *p = create_parser(a, "golden.clux", src);
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr) << "src=" << src;
  ASSERT_EQ(vec_get_size(parser_get_error(p)), 0u) << "src=" << src;
  node_t *out = pipeline_run_upto(env.sema, ast, 6);
  EXPECT_EQ(out, nullptr)
      << "literal source must not silently pass check-1 (check subset of N5)";
  ASSERT_TRUE(clux_context_diag_has_error(env.ctx)) << "src=" << src;
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  ASSERT_NE(diag, nullptr);
  EXPECT_TRUE(strstr(string_get_data(diag), "cannot safely cast") != nullptr)
      << "diag=" << string_get_data(diag);
  delete_string(&diag);
  delete_parser(&p); /* 输入树已被 pass 链消耗，不释放 */
  golden_env_destroy(&env);
}

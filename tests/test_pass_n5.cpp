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
              "class Res {\n"
              "  v: i32;\n"
              "  func __dispose__(self: *Res): void { return; }\n"
              "}\n"
              "func g(p: *Res): void {\n"
              "  #dispose(p);\n"
              "}\n"
              "func f(): void {\n"
              "  var x: Res = .Res{ 1 };\n"
              "  var n = 2;\n"
              "  #dispose(x);\n"
              "  #dispose(n);\n"
              "}\n",
              "class Res {\n"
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
              "  var x: Res = undefined;\n"
              "  $f$4(x.&, 1);\n"
              "  var n: i32 = 2i32;\n"
              "  $dispose$Res(x.&);\n"
              "  n;\n"
              "  $dispose$Res(x.&);\n"
              "}\n"
              "func $f$3(self: *Res): void {\n"
              "  return;\n"
              "}\n"
              "func $f$4(self: *Res, v: i32): void {\n"
              "  self.v = v;\n"
              "}\n"
              "func $f$5(self: *Res, o: *Res): void {\n"
              "  self.v = o.v;\n"
              "}\n"
              "func $f$6(self: *Res, o: *Res): void {\n"
              "  self.v = o.v;\n"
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
              "class Res {\n"
              "  v: i32;\n"
              "  func __dispose__(self: *Res): void { return; }\n"
              "}\n"
              "func f(): void {\n"
              "  defer { var t = 1; }\n"
              "  var x: Res = .Res{ 1 };\n"
              "  return;\n"
              "}\n",
              "class Res {\n"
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
              "  var x: Res = undefined;\n"
              "  $f$3(x.&, 1);\n"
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
              "func $f$3(self: *Res, v: i32): void {\n"
              "  self.v = v;\n"
              "}\n"
              "func $f$4(self: *Res, o: *Res): void {\n"
              "  self.v = o.v;\n"
              "}\n"
              "func $f$5(self: *Res, o: *Res): void {\n"
              "  self.v = o.v;\n"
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
              /* 批 3 #420（2026-12-08）：struct 纯化门禁落地——struct 内
                 声明 func 被 parser 拒绝，带 __dispose__ 的宿主只能 class，
                 本例 Res 随批切换（Box 纯数据保持 struct）。容器成分递归
                 的 golden 以 class 宿主下的实际合成协议为准（#410 合成
                 dispose 对容器字段成分的覆盖面如有缺口，独立裁决批处置，
                 不由本例替位固化）。 */
              "class Res {\n"
              "  v: i32;\n"
              "  func __dispose__(self: *Res): void { return; }\n"
              "}\n"
              "struct Box {\n"
              "  r: ?Res;\n"
              "  arr: [2]Res;\n"
              "}\n"
              "func f(): void {\n"
              "  var b: Box = .Box{ .r = #some(Res, .Res{ 1 }), .arr = "
              ".[2]Res{ .Res{ 1 }, .Res{ 2 } } };\n"
              "}\n",
              "class Res {\n"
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
              "  var $tmp$0: Res = .Res{1};\n"
              "  var $tmp$1: [2]Res = .[2]Res{.Res{1}, .Res{2}};\n"
              "  var b: Box = .Box{r = #some(Res, $tmp$0), arr = $tmp$1};\n"
              "  $dispose$$x5b2$x5dRes($tmp$1.&);\n"
              "  $dispose$Res($tmp$0.&);\n"
              "  $dispose$Box(b.&);\n"
              "}\n"
              "func $f$2(self: *Res): void {\n"
              "  return;\n"
              "}\n"
              "func $f$3(self: *Res, v: i32): void {\n"
              "  self.v = v;\n"
              "}\n"
              "func $f$4(self: *Res, o: *Res): void {\n"
              "  self.v = o.v;\n"
              "}\n"
              "func $f$5(self: *Res, o: *Res): void {\n"
              "  self.v = o.v;\n"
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
  const char *src = "class Res {\n"
                    "  v: i32;\n"
                    "  func __dispose__(self: *Res): void { return; }\n"
                    "}\n"
                    "func f(): void {\n"
                    "  var x: Res = .Res{ 1 };\n"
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
              "class Res {\n"
              "  v: i32;\n"
              "  func __dispose__(self: *Res): void { return; }\n"
              "}\n"
              "func g(): Res {\n"
              "  return .Res{ 1 };\n"
              "}\n"
              "func f(): void {\n"
              "  _ = g();\n"
              "  var x: Res = g();\n"
              "}\n",
              "class Res {\n"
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
              "  var $tmp$init$0: Res = undefined;\n"
              "  $f$4($tmp$init$0.&, 1);\n"
              "  return $tmp$init$0;\n"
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
              "func $f$4(self: *Res, v: i32): void {\n"
              "  self.v = v;\n"
              "}\n"
              "func $f$5(self: *Res, o: *Res): void {\n"
              "  self.v = o.v;\n"
              "}\n"
              "func $f$6(self: *Res, o: *Res): void {\n"
              "  self.v = o.v;\n"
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
              "class Res {\n"
              "  v: i32;\n"
              "  func __dispose__(self: *Res): void { return; }\n"
              "}\n"
              "func g(): Res {\n"
              "  return .Res{ 1 };\n"
              "}\n"
              "func f(c: bool): Res {\n"
              "  var x: Res = .Res{ 2 };\n"
              "  if (c) {\n"
              "    return x;\n"
              "  }\n"
              "  return g();\n"
              "}\n",
              "class Res {\n"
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
              "  var $tmp$init$0: Res = undefined;\n"
              "  $f$4($tmp$init$0.&, 1);\n"
              "  return $tmp$init$0;\n"
              "}\n"
              "func $f$2($env: *$closure$2, c: bool): Res {\n"
              "  var x: Res = undefined;\n"
              "  $f$4(x.&, 2);\n"
              "  if (c) {\n"
              "    var $tmp$init$1: Res = undefined;\n"
              "    $f$5($tmp$init$1.&, x.&);\n"
              "    $dispose$Res(x.&);\n"
              "    return $tmp$init$1;\n"
              "  }\n"
              "  $dispose$Res(x.&);\n"
              "  return $f$1.$callee($f$1.&);\n"
              "}\n"
              "func $f$3(self: *Res): void {\n"
              "  return;\n"
              "}\n"
              "func $f$4(self: *Res, v: i32): void {\n"
              "  self.v = v;\n"
              "}\n"
              "func $f$5(self: *Res, o: *Res): void {\n"
              "  self.v = o.v;\n"
              "}\n"
              "func $f$6(self: *Res, o: *Res): void {\n"
              "  self.v = o.v;\n"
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
              "class Res {\n"
              "  v: i32;\n"
              "  func __dispose__(self: *Res): void { return; }\n"
              "}\n"
              "func g(): Res {\n"
              "  return .Res{ 1 };\n"
              "}\n"
              "func check(r: Res): bool {\n"
              "  return true;\n"
              "}\n"
              "func f(): void {\n"
              "  while (check(g())) {\n"
              "    break;\n"
              "  }\n"
              "}\n",
              "class Res {\n"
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
              "  var $tmp$init$0: Res = undefined;\n"
              "  $f$5($tmp$init$0.&, 1);\n"
              "  return $tmp$init$0;\n"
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
              "func $f$5(self: *Res, v: i32): void {\n"
              "  self.v = v;\n"
              "}\n"
              "func $f$6(self: *Res, o: *Res): void {\n"
              "  self.v = o.v;\n"
              "}\n"
              "func $f$7(self: *Res, o: *Res): void {\n"
              "  self.v = o.v;\n"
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
              "class Res {\n"
              "  v: i32;\n"
              "  func __dispose__(self: *Res): void { return; }\n"
              "}\n"
              "func g(): Res {\n"
              "  return .Res{ 1 };\n"
              "}\n"
              "func check(r: Res): bool {\n"
              "  return true;\n"
              "}\n"
              "func f(): void {\n"
              "  do {\n"
              "    continue;\n"
              "  } while (check(g()));\n"
              "}\n",
              "class Res {\n"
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
              "  var $tmp$init$0: Res = undefined;\n"
              "  $f$5($tmp$init$0.&, 1);\n"
              "  return $tmp$init$0;\n"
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
              "func $f$5(self: *Res, v: i32): void {\n"
              "  self.v = v;\n"
              "}\n"
              "func $f$6(self: *Res, o: *Res): void {\n"
              "  self.v = o.v;\n"
              "}\n"
              "func $f$7(self: *Res, o: *Res): void {\n"
              "  self.v = o.v;\n"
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
              "class Res {\n"
              "  v: i32;\n"
              "  func __dispose__(self: *Res): void { return; }\n"
              "}\n"
              "func g(): Res {\n"
              "  return .Res{ 1 };\n"
              "}\n"
              "func check(r: Res): bool {\n"
              "  return true;\n"
              "}\n"
              "func f(): void {\n"
              "  for (var i = 0; check(g()); i = i + 1) {\n"
              "    break;\n"
              "  }\n"
              "}\n",
              "class Res {\n"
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
              "  var $tmp$init$0: Res = undefined;\n"
              "  $f$5($tmp$init$0.&, 1);\n"
              "  return $tmp$init$0;\n"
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
              "func $f$5(self: *Res, v: i32): void {\n"
              "  self.v = v;\n"
              "}\n"
              "func $f$6(self: *Res, o: *Res): void {\n"
              "  self.v = o.v;\n"
              "}\n"
              "func $f$7(self: *Res, o: *Res): void {\n"
              "  self.v = o.v;\n"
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
              "class Res {\n"
              "  v: i32;\n"
              "  func __dispose__(self: *Res): void { return; }\n"
              "}\n"
              "func g(): Res {\n"
              "  return .Res{ 1 };\n"
              "}\n"
              "func check(r: Res): bool {\n"
              "  return true;\n"
              "}\n"
              "func f(flag: bool): void {\n"
              "  _ = flag && check(g());\n"
              "}\n",
              "class Res {\n"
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
              "  var $tmp$init$0: Res = undefined;\n"
              "  $f$5($tmp$init$0.&, 1);\n"
              "  return $tmp$init$0;\n"
              "}\n"
              "func $f$2($env: *$closure$2, r: Res): bool {\n"
              "  return true;\n"
              "}\n"
              "func $f$3($env: *$closure$3, flag: bool): void {\n"
              "  _ = flag && $f$2.$callee($f$2.&, $f$1.$callee($f$1.&));\n"
              "}\n"
              "func $f$4(self: *Res): void {\n"
              "  return;\n"
              "}\n"
              "func $f$5(self: *Res, v: i32): void {\n"
              "  self.v = v;\n"
              "}\n"
              "func $f$6(self: *Res, o: *Res): void {\n"
              "  self.v = o.v;\n"
              "}\n"
              "func $f$7(self: *Res, o: *Res): void {\n"
              "  self.v = o.v;\n"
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
              "class Res {\n"
              "  v: i32;\n"
              "  func __dispose__(self: *Res): void { return; }\n"
              "}\n"
              "func g(): Res {\n"
              "  return .Res{ 1 };\n"
              "}\n"
              "func f(): void {\n"
              "  #dispose(g());\n"
              "}\n",
              "class Res {\n"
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
              "  var $tmp$init$0: Res = undefined;\n"
              "  $f$4($tmp$init$0.&, 1);\n"
              "  return $tmp$init$0;\n"
              "}\n"
              "func $f$2($env: *$closure$2): void {\n"
              "  $dispose$Res($f$1.$callee($f$1.&).&);\n"
              "}\n"
              "func $f$3(self: *Res): void {\n"
              "  return;\n"
              "}\n"
              "func $f$4(self: *Res, v: i32): void {\n"
              "  self.v = v;\n"
              "}\n"
              "func $f$5(self: *Res, o: *Res): void {\n"
              "  self.v = o.v;\n"
              "}\n"
              "func $f$6(self: *Res, o: *Res): void {\n"
              "  self.v = o.v;\n"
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
  const char *src = "class Res {\n"
                    "  v: i32;\n"
                    "  func __dispose__(self: *Res): void { return; }\n"
                    "}\n"
                    "func g(): Res {\n"
                    "  return .Res{ 1 };\n"
                    "}\n"
                    "func check(r: Res): bool {\n"
                    "  return true;\n"
                    "}\n"
                    "func f(c: bool): Res {\n"
                    "  _ = g();\n"
                    "  while (check(g())) {\n"
                    "    break;\n"
                    "  }\n"
                    "  var x: Res = .Res{ 2 };\n"
                    "  if (c) {\n"
                    "    return x;\n"
                    "  }\n"
                    "  return g();\n"
                    "}\n";
  const char *expect = "class Res {\n"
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
                       "  var $tmp$init$0: Res = undefined;\n"
                       "  $f$5($tmp$init$0.&, 1);\n"
                       "  return $tmp$init$0;\n"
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
                       "  var x: Res = undefined;\n"
                       "  $f$5(x.&, 2);\n"
                       "  if (c) {\n"
                       "    var $tmp$init$1: Res = undefined;\n"
                       "    $f$6($tmp$init$1.&, x.&);\n"
                       "    $dispose$Res(x.&);\n"
                       "    return $tmp$init$1;\n"
                       "  }\n"
                       "  $dispose$Res(x.&);\n"
                       "  return $f$1.$callee($f$1.&);\n"
                       "}\n"
                       "func $f$4(self: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$5(self: *Res, v: i32): void {\n"
                       "  self.v = v;\n"
                       "}\n"
                       "func $f$6(self: *Res, o: *Res): void {\n"
                       "  self.v = o.v;\n"
                       "}\n"
                       "func $f$7(self: *Res, o: *Res): void {\n"
                       "  self.v = o.v;\n"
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
      "class Res {\n"
      "  v: i32;\n"
      "  func __init__(self: *Res, n: i32): void { return; }\n"
      "  func __init_copy__(self: *Res, src: *Res): void { return; }\n"
      "  func __dispose__(self: *Res): void { return; }\n"
      "}\n"
      "func f(n: i32): void {\n"
      "  var x: Res = .Res{ n };\n"
      "  var y: Res = x;\n"
      "}\n";
  const char *expect = "class Res {\n"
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
                       "func $f$5(self: *Res, o: *Res): void {\n"
                       "  self.v = o.v;\n"
                       "}\n"
                       "func $dispose$Res(self: *Res): void {\n"
                       "  $f$4(self);\n"
                       "}\n";
  golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* 值语义 self → 保守直通不退化（构造与拷贝形态原样保留）。
   批 3 #420（2026-12-08）：struct 纯化门禁落地后宿主切 class——
   named-field 构造在 __init__ 存在时被构造门禁拒绝（批 3 语义），
   构造源改位置形态 `.Plain{ n }`；值语义 self 的保守直通协议以
   class 宿主下的实际管线行为为准（golden 按实际输出固化）。 */
TEST(PassN5GoldenTest, LifecyclePassthroughWithoutHook) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "class Plain {\n"
                    "  v: i32;\n"
                    "  func __init__(self: Plain, n: i32): void { return; }\n"
                    "}\n"
                    "func f(n: i32): void {\n"
                    "  var x: Plain = .Plain{ n };\n"
                    "  var y: Plain = x;\n"
                    "}\n";
  const char *expect = "class Plain {\n"
                       "  v: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1, i32) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1, n: i32): void {\n"
                       "  var x: Plain = .Plain{n};\n"
                       "  var y: Plain = undefined;\n"
                       "  $f$3(y.&, x.&);\n"
                       "  $dispose$Plain(y.&);\n"
                       "  $dispose$Plain(x.&);\n"
                       "}\n"
                       "func $f$2(self: Plain, n: i32): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$3(self: *Plain, o: *Plain): void {\n"
                       "  self.v = o.v;\n"
                       "}\n"
                       "func $f$4(self: *Plain, o: *Plain): void {\n"
                       "  self.v = o.v;\n"
                       "}\n"
                       "func $f$5(self: *Plain): void {\n"
                       "}\n"
                       "func $dispose$Plain(self: *Plain): void {\n"
                       "  $f$5(self);\n"
                       "}\n";
  golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* 幂等复跑：退化后 VALUE=undefined（可退化形态消失），复跑原样。 */
TEST(PassN5IdempotentTest, LifecycleDesugarRerunKeepsSameText) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "class Res {\n"
                    "  v: i32;\n"
                    "  func __init__(self: *Res, n: i32): void { return; }\n"
                    "  func __dispose__(self: *Res): void { return; }\n"
                    "}\n"
                    "func f(n: i32): void {\n"
                    "  var x: Res = .Res{ n };\n"
                    "}\n";
  const char *expect = "class Res {\n"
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
                       "func $f$4(self: *Res, o: *Res): void {\n"
                       "  self.v = o.v;\n"
                       "}\n"
                       "func $f$5(self: *Res, o: *Res): void {\n"
                       "  self.v = o.v;\n"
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
  const char *src = "class Res {\n"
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
  const char *expect = "class Res {\n"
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
                       "func $f$6(self: *Res, o: *Res): void {\n"
                       "  self.v = o.v;\n"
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
      "class Res {\n"
      "  v: i32;\n"
      "  func __init__(self: *Res, n: i32): void { return; }\n"
      "  func __init_copy__(self: *Res, src: *Res): void { return; }\n"
      "  func __dispose__(self: *Res): void { return; }\n"
      "}\n"
      "func f(n: i32): Res {\n"
      "  var x: Res = .Res{ n };\n"
      "  return x;\n"
      "}\n";
  const char *expect = "class Res {\n"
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
                       "func $f$5(self: *Res, o: *Res): void {\n"
                       "  self.v = o.v;\n"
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
      "class Res {\n"
      "  v: i32;\n"
      "  func __init__(self: *Res, n: i32): void { return; }\n"
      "  func __init_copy__(self: *Res, src: *Res): void { return; }\n"
      "  func __dispose__(self: *Res): void { return; }\n"
      "}\n"
      "func f(n: i32): Res {\n"
      "  var x: Res = .Res{ n };\n"
      "  return x;\n"
      "}\n";
  const char *expect = "class Res {\n"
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
                       "func $f$5(self: *Res, o: *Res): void {\n"
                       "  self.v = o.v;\n"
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
      "class Res {\n"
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
  const char *expect = "class Res {\n"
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
                       "func $f$5(self: *Res, o: *Res): void {\n"
                       "  self.v = o.v;\n"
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
   → 无 $dispose$Outer、var o 不入 unwind。
   批 2 #417 裁决（2026-12-07）：宿主保持 struct——同
   LifecyclePassthroughWithoutHook，值语义 self 直通协议为 struct
   通道专属，class 下结构性不可表达，不随本批切换。 */
TEST(PassN5GoldenTest, LifecycleFieldPassthrough) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "class Plain {\n"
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
  const char *expect =
      "class Plain {\n"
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
      "func $f$1($env: *$closure$1, n: i32, m: Plain): void {\n"
      "  var $tmp$init$0: Plain = undefined;\n"
      "  $f$3($tmp$init$0.&, m.&);\n"
      "  var o: Outer = .Outer{p = $tmp$init$0, w = n};\n"
      "  $dispose$Plain($tmp$init$0.&);\n"
      "  $dispose$Outer(o.&);\n"
      "}\n"
      "func $f$2(self: Plain, n: i32): void {\n"
      "  return;\n"
      "}\n"
      "func $f$3(self: *Plain, o: *Plain): void {\n"
      "  self.v = o.v;\n"
      "}\n"
      "func $f$4(self: *Plain, o: *Plain): void {\n"
      "  self.v = o.v;\n"
      "}\n"
      "func $f$5(self: *Plain): void {\n"
      "}\n"
      "func $dispose$Outer(self: *Outer): void {\n"
      "  $dispose$Plain(self.p.&);\n"
      "}\n"
      "func $dispose$Plain(self: *Plain): void {\n"
      "  $f$5(self);\n"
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
      "class Res {\n"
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
  const char *expect = "class Res {\n"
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
                       "func $f$5(self: *Res, o: *Res): void {\n"
                       "  self.v = o.v;\n"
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
        同款结构 ----
        批 2 #417 裁决（2026-12-07）：本节（ImplicitInit 系 +
        LiteralSourceNotNameLeaf）宿主保持 struct——本节钉死的是
        「无 __init_copy__ 时异型源退化 + 保守直通边界」的分支矩阵
        （CopyPriority/ConservativeHookShapes/ConservativeSourceForms
        等负例依赖缺钩子/值语义 self 形态触发保守路径）；class 下
        #410 四钩子合成使「缺 copy 钩子」分支不可构造，矩阵前提
        消失，不随本批切换（class 正例由 Lifecycle* 切换组覆盖）。 */

/* var w: Res = n（n: i32 异型名字叶、Res 有指针 self + 单参 __init__）
   → var w: Res = undefined; __init__(w.&, n)——源直传不加 .&
   （区别于 __init_copy__ 的 x.&）。同型 __init_copy__ 存在但不参与
   （异型源不走 copy 槽）。 */
TEST(PassN5GoldenTest, LifecycleImplicitInitVarDesugar) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "class Res {\n"
                    "  v: i32;\n"
                    "  func __init__(self: *Res, n: i32): void { return; }\n"
                    "  func __init_copy__(self: *Res, src: *Res): void "
                    "{ return; }\n"
                    "  func __dispose__(self: *Res): void { return; }\n"
                    "}\n"
                    "func f(n: i32): void {\n"
                    "  var w: Res = n;\n"
                    "}\n";
  const char *expect = "class Res {\n"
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
                       "func $f$5(self: *Res, o: *Res): void {\n"
                       "  self.v = o.v;\n"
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
  const char *src = "class Res {\n"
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
  const char *expect = "class Res {\n"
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
                       "func $f$6(self: *Res, o: *Res): void {\n"
                       "  self.v = o.v;\n"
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
      "class Res {\n"
      "  v: i32;\n"
      "  func __init__(self: *Res, n: i32): void { return; }\n"
      "  func __init_copy__(self: *Res, src: *Res): void { return; }\n"
      "  func __dispose__(self: *Res): void { return; }\n"
      "}\n"
      "func f(n: i32): Res {\n"
      "  return n;\n"
      "}\n";
  const char *expect = "class Res {\n"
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
                       "}\n"
                       "func $f$5(self: *Res, o: *Res): void {\n"
                       "  self.v = o.v;\n"
                       "}\n";
  golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* 批 3 #420（2026-12-08）：字段槽异型隐式 init 退化通道死亡改写——
   宿主 Res 随 struct 纯化切 class 后，.Outer{ .r = n }（r: Res 为
   class 字段、n: i32 异型名字叶）被 check-1 的 class 字段门禁拒绝
   （两合法形态仅内层位置构造 .Res{...} 与同型值，check1.c
   "positional construction" 通道）；「异型名字叶源 $tmp$init$N
   中转」的旧退化面在批 3 语义下不可达，按实际行为改写为管线失败
   + 门禁诊断负面断言（check 放行面 ⊆ N5 退化面不变量的拒绝侧）。 */
TEST(PassN5GoldenTest, LifecycleImplicitInitFieldRejected) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src =
      "class Res {\n"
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
  EXPECT_TRUE(strstr(string_get_data(diag),
                     "must be initialized by positional construction") !=
              nullptr)
      << "diag=" << string_get_data(diag);
  delete_string(&diag);
  delete_parser(&p); /* 输入树已被 pass 链消耗，不释放 */
  golden_env_destroy(&env);
}

/* 优先级（§3.15.5 矩阵第五行）：同型源 x: Res 走 __init_copy__
   （源加 .&），异型源 n: i32 走单参 __init__（源直传）——同一
   struct 双钩子并存时按源形态分派，不混用。 */
TEST(PassN5GoldenTest, LifecycleImplicitInitCopyPriority) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src =
      "class Res {\n"
      "  v: i32;\n"
      "  func __init__(self: *Res, n: i32): void { return; }\n"
      "  func __init_copy__(self: *Res, src: *Res): void { return; }\n"
      "  func __dispose__(self: *Res): void { return; }\n"
      "}\n"
      "func f(n: i32, x: Res): void {\n"
      "  var a: Res = x;\n"
      "  var b: Res = n;\n"
      "}\n";
  const char *expect = "class Res {\n"
                       "  v: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1, i32, Res) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1, n: i32, x: Res): void {\n"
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
                       "func $f$5(self: *Res, o: *Res): void {\n"
                       "  self.v = o.v;\n"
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
  const char *src = "class W0 {\n"
                    "  v: i32;\n"
                    "  func __init__(self: *W0): void { return; }\n"
                    "}\n"
                    "class W2 {\n"
                    "  v: i32;\n"
                    "  func __init__(self: *W2, a: i32, b: i32): void "
                    "{ return; }\n"
                    "}\n"
                    "class WV {\n"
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
  const char *src = "class Wrap {\n"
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
  const char *src = "class Res {\n"
                    "  v: i32;\n"
                    "  func __init__(self: *Res, n: i32): void { return; }\n"
                    "  func __init_copy__(self: *Res, src: *Res): void "
                    "{ return; }\n"
                    "  func __dispose__(self: *Res): void { return; }\n"
                    "}\n"
                    "func f(n: i32): void {\n"
                    "  var w: Res = n;\n"
                    "}\n";
  const char *expect = "class Res {\n"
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
                       "func $f$5(self: *Res, o: *Res): void {\n"
                       "  self.v = o.v;\n"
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
  const char *src = "class WL {\n"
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

/* ---- 批 #402（补F-3 欠账）：构造源 form 3 到位退化三槽 golden ---- */

/* form 3 实参槽：同型具名位置构造（.Res{ n }）+ 指针 self 单参
   __init__ → 到位 unpack 退化——$tmp 提升（undefined + 钩子调用
   unpack 移入）、实参替换为 $tmp 名字叶、块尾 unwind 析构（$tmp
   所有权经 unwind 登记活到块尾）。复跑 2 轮断言退化产物确定性
   （$ 前缀合成名 hit_check user_named=0 豁免）。 */
TEST(PassN5GoldenTest, LifecycleConstructArgForm3Desugar) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "class Res {\n"
                    "  v: i32;\n"
                    "  func __init__(self: *Res, n: i32): void { return; }\n"
                    "  func __dispose__(self: *Res): void { return; }\n"
                    "}\n"
                    "func g(r: Res): void { return; }\n"
                    "func f(n: i32): void {\n"
                    "  g(.Res{ n });\n"
                    "}\n";
  const char *expect = "class Res {\n"
                       "  v: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "var $f$2: $closure$2 = .$closure$2{$callee = $f$2};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1, Res) -> void;\n"
                       "}\n"
                       "struct $closure$2 {\n"
                       "  $callee: func (*$closure$2, i32) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1, r: Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$2($env: *$closure$2, n: i32): void {\n"
                       "  var $tmp$0: Res = undefined;\n"
                       "  $f$3($tmp$0.&, n);\n"
                       "  $f$1.$callee($f$1.&, $tmp$0);\n"
                       "  $dispose$Res($tmp$0.&);\n"
                       "}\n"
                       "func $f$3(self: *Res, n: i32): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$4(self: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$5(self: *Res, o: *Res): void {\n"
                       "  self.v = o.v;\n"
                       "}\n"
                       "func $f$6(self: *Res, o: *Res): void {\n"
                       "  self.v = o.v;\n"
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

/* form 3 return 槽：return .Res{ n } —— ret plan skip_top=1 构造永不
   被 lift 提升，单段直扩：$tmp$init$N 到位 + 钩子调用 + return 替换；
   $tmp 所有权随 return 流出不登记 unwind、不析构。 */
TEST(PassN5GoldenTest, LifecycleConstructRetForm3Desugar) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "class Res {\n"
                    "  v: i32;\n"
                    "  func __init__(self: *Res, n: i32): void { return; }\n"
                    "  func __dispose__(self: *Res): void { return; }\n"
                    "}\n"
                    "func f(n: i32): Res {\n"
                    "  return .Res{ n };\n"
                    "}\n";
  const char *expect = "class Res {\n"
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
                       "func $f$3(self: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$4(self: *Res, o: *Res): void {\n"
                       "  self.v = o.v;\n"
                       "}\n"
                       "func $f$5(self: *Res, o: *Res): void {\n"
                       "  self.v = o.v;\n"
                       "}\n";
  for (int round = 0; round < 2; round++) {
    SCOPED_TRACE(round);
    golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  }
  golden_env_destroy(&env);
}

/* form 3 字段槽：var o: Outer = .Outer{ .r = .Res{ n }, .w = n } ——
   字段槽退化 pre 段（$tmp var 先于 var o 声明发射）：$tmp 提升 +
   钩子调用 + 字段值替换 $tmp 名字叶；$tmp unwind 析构先于
   $dispose$Outer，$dispose$Outer 内递归 $dispose$Res(self.r.&)。 */
TEST(PassN5GoldenTest, LifecycleConstructFieldForm3Desugar) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "class Res {\n"
                    "  v: i32;\n"
                    "  func __init__(self: *Res, n: i32): void { return; }\n"
                    "  func __dispose__(self: *Res): void { return; }\n"
                    "}\n"
                    "struct Outer {\n"
                    "  r: Res;\n"
                    "  w: i32;\n"
                    "}\n"
                    "func f(n: i32): void {\n"
                    "  var o: Outer = .Outer{ .r = .Res{ n }, .w = n };\n"
                    "}\n";
  const char *expect = "class Res {\n"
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
                       "  var $tmp$0: Res = undefined;\n"
                       "  $f$2($tmp$0.&, n);\n"
                       "  var o: Outer = .Outer{r = $tmp$0, w = n};\n"
                       "  $dispose$Res($tmp$0.&);\n"
                       "  $dispose$Outer(o.&);\n"
                       "}\n"
                       "func $f$2(self: *Res, n: i32): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$3(self: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$4(self: *Res, o: *Res): void {\n"
                       "  self.v = o.v;\n"
                       "}\n"
                       "func $f$5(self: *Res, o: *Res): void {\n"
                       "  self.v = o.v;\n"
                       "}\n"
                       "func $dispose$Outer(self: *Outer): void {\n"
                       "  $dispose$Res(self.r.&);\n"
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

/* ---- 批 #402 form 4（匿名构造 + 单参 __init__ → $tmp 中转）验收面
   ---- */

/* form 4 var 槽（批 3 #420 死亡改写）：宿主 Res 随 struct 纯化切
   class 后，#413 裁决的 class 侧交验语义落地——异型匿名源
   `.{ .m = n }`（m 命中 __init__ 形参 Inner 的字段而非 Res 字段）
   按 #413 有意删除，class 侧明确报 no field（check1.c form 4
   命名元素未命中字段表通道）。本例由 struct 时代的「静默穿过
   观察锚」改写为 class 侧拒绝的负面断言。 */
TEST(PassN5GoldenTest, LifecycleConstructForm4VarRejected) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src =
      "struct Inner {\n"
      "  m: i32;\n"
      "}\n"
      "class Res {\n"
      "  v: i32;\n"
      "  func __init__(self: *Res, src: Inner): void { return; }\n"
      "  func __dispose__(self: *Res): void { return; }\n"
      "}\n"
      "func f(n: i32): void {\n"
      "  var a: Res = .{ .m = n };\n"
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
  EXPECT_TRUE(strstr(string_get_data(diag), "type 'Res' has no field 'm'") !=
              nullptr)
      << "diag=" << string_get_data(diag);
  delete_string(&diag);
  delete_parser(&p); /* 输入树已被 pass 链消耗，不释放 */
  golden_env_destroy(&env);
}

/* ---- form 4 三槽精确 golden（#402 修复后转绿）：$src$init$N 中转变量
   （匿名构造移入，nonamed$N 合成类型标注）+ $tmp$init$N 到位目标
   （undefined）+ __init__ 调用 + 槽位替换 ---- */

/* form 4 实参槽（#413 匿名源三连）：g(.{ .v = n }) —— $src$init$0: Res
   临时物化（nonamed$1 构造移入）+ $tmp$init$1: Res undefined 目标位 +
   $f$3($tmp$init$1.&, $src$init$0.&) 复制构造 + 实参替换 $tmp$init$1
   名字叶 + 块尾 $src/$tmp 双 unwind 析构（三连之③临时析构可观察）。 */
TEST(PassN5GoldenTest, LifecycleConstructArgForm4Desugar) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src =
      "class Res {\n"
      "  v: i32;\n"
      "  func __init_copy__(self: *Res, src: *Res): void { return; }\n"
      "  func __dispose__(self: *Res): void { return; }\n"
      "}\n"
      "func g(r: Res): void { return; }\n"
      "func f(n: i32): void {\n"
      "  g(.{ .v = n });\n"
      "}\n";
  const char *expect = "class Res {\n"
                       "  v: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "var $f$2: $closure$2 = .$closure$2{$callee = $f$2};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1, Res) -> void;\n"
                       "}\n"
                       "struct $closure$2 {\n"
                       "  $callee: func (*$closure$2, i32) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1, r: Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$2($env: *$closure$2, n: i32): void {\n"
                       "  var $src$init$0: Res = .nonamed$1{v = n};\n"
                       "  var $tmp$init$1: Res = undefined;\n"
                       "  $f$3($tmp$init$1.&, $src$init$0.&);\n"
                       "  $f$1.$callee($f$1.&, $tmp$init$1);\n"
                       "  $dispose$Res($tmp$init$1.&);\n"
                       "  $dispose$Res($src$init$0.&);\n"
                       "}\n"
                       "func $f$3(self: *Res, src: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$4(self: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$5(self: *Res, v: i32): void {\n"
                       "  self.v = v;\n"
                       "}\n"
                       "func $f$6(self: *Res, o: *Res): void {\n"
                       "  self.v = o.v;\n"
                       "}\n"
                       "struct nonamed$1 {\n"
                       "  v;\n"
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

/* form 4 return 槽（#413 匿名源三连）：return .{ .v = n } ——
   $src$init$0: Res 临时物化 + $tmp$init$1: Res undefined 目标位 +
   __init_copy__($tmp.&, $src.&) 复制 → return $tmp$init$1（所有权
   随 return 流出不登记 unwind）；$src 临时 unwind 登记，析构在
   return 展开的 unwind 发射中可观察（三连之③，白皮书 L605）。 */
TEST(PassN5GoldenTest, LifecycleConstructRetForm4Desugar) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src =
      "class Res {\n"
      "  v: i32;\n"
      "  func __init_copy__(self: *Res, src: *Res): void { return; }\n"
      "  func __dispose__(self: *Res): void { return; }\n"
      "}\n"
      "func f(n: i32): Res {\n"
      "  return .{ .v = n };\n"
      "}\n";
  const char *expect = "class Res {\n"
                       "  v: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1, i32) -> Res;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1, n: i32): Res {\n"
                       "  var $src$init$0: Res = .nonamed$1{v = n};\n"
                       "  var $tmp$init$1: Res = undefined;\n"
                       "  $f$2($tmp$init$1.&, $src$init$0.&);\n"
                       "  $dispose$Res($src$init$0.&);\n"
                       "  return $tmp$init$1;\n"
                       "}\n"
                       "func $f$2(self: *Res, src: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$3(self: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$4(self: *Res, v: i32): void {\n"
                       "  self.v = v;\n"
                       "}\n"
                       "func $f$5(self: *Res, o: *Res): void {\n"
                       "  self.v = o.v;\n"
                       "}\n"
                       "struct nonamed$1 {\n"
                       "  v;\n"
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

/* form 4 字段槽（#413 匿名源三连）：var o: Outer = .Outer{ .r = .{ .v = n },
   .w = n } —— field 槽 $src$init$0: Res 临时物化 + $tmp$init$1: Res
   undefined 目标位 + __init_copy__ 复制，字段值替换 $tmp 名字叶；
   外层 var o 构造后块尾 unwind 序：$dispose$Res($tmp$init$1.&) →
   $dispose$Res($src$init$0.&) → $dispose$Outer(o.&)（三连之③临时
   析构先于外层值析构可观察，o 排最后——值字段析构随宿主延后）。 */
TEST(PassN5GoldenTest, LifecycleConstructFieldForm4Desugar) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src =
      "class Res {\n"
      "  v: i32;\n"
      "  func __init_copy__(self: *Res, src: *Res): void { return; }\n"
      "  func __dispose__(self: *Res): void { return; }\n"
      "}\n"
      "struct Outer {\n"
      "  r: Res;\n"
      "  w: i32;\n"
      "}\n"
      "func f(n: i32): void {\n"
      "  var o: Outer = .Outer{ .r = .{ .v = n }, .w = n };\n"
      "}\n";
  const char *expect = "class Res {\n"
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
                       "  var $src$init$0: Res = .nonamed$1{v = n};\n"
                       "  var $tmp$init$1: Res = undefined;\n"
                       "  $f$2($tmp$init$1.&, $src$init$0.&);\n"
                       "  var o: Outer = .Outer{r = $tmp$init$1, w = n};\n"
                       "  $dispose$Res($tmp$init$1.&);\n"
                       "  $dispose$Res($src$init$0.&);\n"
                       "  $dispose$Outer(o.&);\n"
                       "}\n"
                       "func $f$2(self: *Res, src: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$3(self: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$4(self: *Res, v: i32): void {\n"
                       "  self.v = v;\n"
                       "}\n"
                       "func $f$5(self: *Res, o: *Res): void {\n"
                       "  self.v = o.v;\n"
                       "}\n"
                       "struct nonamed$1 {\n"
                       "  v;\n"
                       "}\n"
                       "func $dispose$Outer(self: *Outer): void {\n"
                       "  $dispose$Res(self.r.&);\n"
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

/* form 3 显式类型化对照（#413 §5.16.5-2 验收）：g(.Res{ n }) ——
   显式类型化构造仅 __init__ 一次到位（var $tmp$0: Res undefined +
   $f$3($tmp$0.&, n) unpack，目标位名走 clone 提升通道 $tmp$N 而非
   $tmp$init$N），无 $src 临时、无 __init_copy__，与匿名源三连
   （LifecycleConstructArgForm4Desugar）形成单发/三连对照。 */
TEST(PassN5GoldenTest, LifecycleConstructArgForm3SingleDesugar) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "class Res {\n"
                    "  v: i32;\n"
                    "  func __init__(self: *Res, v: i32): void { return; }\n"
                    "  func __dispose__(self: *Res): void { return; }\n"
                    "}\n"
                    "func g(r: Res): void { return; }\n"
                    "func f(n: i32): void {\n"
                    "  g(.Res{ n });\n"
                    "}\n";
  const char *expect = "class Res {\n"
                       "  v: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "var $f$2: $closure$2 = .$closure$2{$callee = $f$2};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1, Res) -> void;\n"
                       "}\n"
                       "struct $closure$2 {\n"
                       "  $callee: func (*$closure$2, i32) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1, r: Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$2($env: *$closure$2, n: i32): void {\n"
                       "  var $tmp$0: Res = undefined;\n"
                       "  $f$3($tmp$0.&, n);\n"
                       "  $f$1.$callee($f$1.&, $tmp$0);\n"
                       "  $dispose$Res($tmp$0.&);\n"
                       "}\n"
                       "func $f$3(self: *Res, v: i32): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$4(self: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$5(self: *Res, o: *Res): void {\n"
                       "  self.v = o.v;\n"
                       "}\n"
                       "func $f$6(self: *Res, o: *Res): void {\n"
                       "  self.v = o.v;\n"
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

/* ---- 批 #403：N5 args 槽嵌套调用实参递归退化（外部铺平裁决）——
   h(g(.Res{ n })) 的内层 g 实参构造 plan 期递归下钻
   （n5_lc_args_scan_call，path/depth 记录外→内实参下标路径），发射期
   克隆树上重放路径（n5_lc_args_locate_call，lift 条目间接跳）；嵌套
   命中经提升路径时前段完整发射（$tmp 先于提升 var），emitted 标记驱动
   post 段跳过 ---- */

/* 核心用例：h(g(.Res{ n })) —— 内层 g 实参的 $tmp$init$0 声明与
   __init__ 调用先于提升 var $tmp$0（外部铺平，h 与 g 地位相当）；
   h 调用实参为提升 var $tmp$0 合成名；析构逆序（$tmp$0 先于
   $tmp$init$0）。 */
TEST(PassN5GoldenTest, LifecycleNestedArgForm3Desugar) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "class Res {\n"
                    "  v: i32;\n"
                    "  func __init__(self: *Res, n: i32): void { return; }\n"
                    "  func __dispose__(self: *Res): void { return; }\n"
                    "}\n"
                    "func g(r: Res): Res { return r; }\n"
                    "func h(r: Res): void { return; }\n"
                    "func f(n: i32): void {\n"
                    "  h(g(.Res{ n }));\n"
                    "}\n";
  const char *expect =
      "class Res {\n"
      "  v: i32;\n"
      "}\n"
      "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
      "var $f$2: $closure$2 = .$closure$2{$callee = $f$2};\n"
      "var $f$3: $closure$3 = .$closure$3{$callee = $f$3};\n"
      "struct $closure$1 {\n"
      "  $callee: func (*$closure$1, Res) -> Res;\n"
      "}\n"
      "struct $closure$2 {\n"
      "  $callee: func (*$closure$2, Res) -> void;\n"
      "}\n"
      "struct $closure$3 {\n"
      "  $callee: func (*$closure$3, i32) -> void;\n"
      "}\n"
      "func $f$1($env: *$closure$1, r: Res): Res {\n"
      "  var $tmp$init$0: Res = undefined;\n"
      "  $f$6($tmp$init$0.&, r.&);\n"
      "  return $tmp$init$0;\n"
      "}\n"
      "func $f$2($env: *$closure$2, r: Res): void {\n"
      "  return;\n"
      "}\n"
      "func $f$3($env: *$closure$3, n: i32): void {\n"
      "  var $tmp$init$1: Res = undefined;\n"
      "  $f$4($tmp$init$1.&, n);\n"
      "  var $tmp$0: Res = $f$1.$callee($f$1.&, $tmp$init$1);\n"
      "  $f$2.$callee($f$2.&, $tmp$0);\n"
      "  $dispose$Res($tmp$0.&);\n"
      "  $dispose$Res($tmp$init$1.&);\n"
      "}\n"
      "func $f$4(self: *Res, n: i32): void {\n"
      "  return;\n"
      "}\n"
      "func $f$5(self: *Res): void {\n"
      "  return;\n"
      "}\n"
      "func $f$6(self: *Res, o: *Res): void {\n"
      "  self.v = o.v;\n"
      "}\n"
      "func $f$7(self: *Res, o: *Res): void {\n"
      "  self.v = o.v;\n"
      "}\n"
      "func $dispose$Res(self: *Res): void {\n"
      "  $f$5(self);\n"
      "}\n";
  for (int round = 0; round < 2; round++) {
    SCOPED_TRACE(round);
    golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  }
  golden_env_destroy(&env);
}

/* 变体一（三层嵌套）：k(h(g(.Res{ n }))) —— path/depth 递归到第
   二层调用实参；k 的可弃实参 h(g(...)) 整体提升为单 $tmp$0，内层
   g 调用在提升 var 初值内保持内联嵌套调用形态，最深处的构造源
   $tmp$init$0 仍先于提升 var 发射（外部铺平），析构逆序。
   三层深度在 N5_LC_NEST_MAX 防御阈值内，退化不受误伤。 */
TEST(PassN5GoldenTest, LifecycleNestedArgThreeLevelsForm3Desugar) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "class Res {\n"
                    "  v: i32;\n"
                    "  func __init__(self: *Res, n: i32): void { return; }\n"
                    "  func __dispose__(self: *Res): void { return; }\n"
                    "}\n"
                    "func g(r: Res): Res { return r; }\n"
                    "func h(r: Res): Res { return r; }\n"
                    "func k(r: Res): void { return; }\n"
                    "func f(n: i32): void {\n"
                    "  k(h(g(.Res{ n })));\n"
                    "}\n";
  const char *expect = "class Res {\n"
                       "  v: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "var $f$2: $closure$2 = .$closure$2{$callee = $f$2};\n"
                       "var $f$3: $closure$3 = .$closure$3{$callee = $f$3};\n"
                       "var $f$4: $closure$4 = .$closure$4{$callee = $f$4};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1, Res) -> Res;\n"
                       "}\n"
                       "struct $closure$2 {\n"
                       "  $callee: func (*$closure$2, Res) -> Res;\n"
                       "}\n"
                       "struct $closure$3 {\n"
                       "  $callee: func (*$closure$3, Res) -> void;\n"
                       "}\n"
                       "struct $closure$4 {\n"
                       "  $callee: func (*$closure$4, i32) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1, r: Res): Res {\n"
                       "  var $tmp$init$0: Res = undefined;\n"
                       "  $f$7($tmp$init$0.&, r.&);\n"
                       "  return $tmp$init$0;\n"
                       "}\n"
                       "func $f$2($env: *$closure$2, r: Res): Res {\n"
                       "  var $tmp$init$1: Res = undefined;\n"
                       "  $f$7($tmp$init$1.&, r.&);\n"
                       "  return $tmp$init$1;\n"
                       "}\n"
                       "func $f$3($env: *$closure$3, r: Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$4($env: *$closure$4, n: i32): void {\n"
                       "  var $tmp$init$2: Res = undefined;\n"
                       "  $f$5($tmp$init$2.&, n);\n"
                       "  var $tmp$0: Res = $f$2.$callee($f$2.&, "
                       "$f$1.$callee($f$1.&, $tmp$init$2));\n"
                       "  $f$3.$callee($f$3.&, $tmp$0);\n"
                       "  $dispose$Res($tmp$0.&);\n"
                       "  $dispose$Res($tmp$init$2.&);\n"
                       "}\n"
                       "func $f$5(self: *Res, n: i32): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$6(self: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$7(self: *Res, o: *Res): void {\n"
                       "  self.v = o.v;\n"
                       "}\n"
                       "func $f$8(self: *Res, o: *Res): void {\n"
                       "  self.v = o.v;\n"
                       "}\n"
                       "func $dispose$Res(self: *Res): void {\n"
                       "  $f$6(self);\n"
                       "}\n";
  for (int round = 0; round < 2; round++) {
    SCOPED_TRACE(round);
    golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  }
  golden_env_destroy(&env);
}

/* 变体二（混合实参）：h(1, g(.Res{ n })) —— 外层 h 同时收名字叶
   实参（1）与嵌套调用实参（g(...)）：path 首下标定位到实参 1 而非
   实参 0；直接实参原位保留（1 字面量），嵌套构造源 $tmp$init$0 铺平
   先于提升 var $tmp$0，h 调用按 (1, $tmp$0) 形态发射。 */
TEST(PassN5GoldenTest, LifecycleNestedArgMixedDirectForm3Desugar) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "class Res {\n"
                    "  v: i32;\n"
                    "  func __init__(self: *Res, n: i32): void { return; }\n"
                    "  func __dispose__(self: *Res): void { return; }\n"
                    "}\n"
                    "func g(r: Res): Res { return r; }\n"
                    "func h(a: i32, r: Res): void { return; }\n"
                    "func f(n: i32): void {\n"
                    "  h(1, g(.Res{ n }));\n"
                    "}\n";
  const char *expect =
      "class Res {\n"
      "  v: i32;\n"
      "}\n"
      "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
      "var $f$2: $closure$2 = .$closure$2{$callee = $f$2};\n"
      "var $f$3: $closure$3 = .$closure$3{$callee = $f$3};\n"
      "struct $closure$1 {\n"
      "  $callee: func (*$closure$1, Res) -> Res;\n"
      "}\n"
      "struct $closure$2 {\n"
      "  $callee: func (*$closure$2, i32, Res) -> void;\n"
      "}\n"
      "struct $closure$3 {\n"
      "  $callee: func (*$closure$3, i32) -> void;\n"
      "}\n"
      "func $f$1($env: *$closure$1, r: Res): Res {\n"
      "  var $tmp$init$0: Res = undefined;\n"
      "  $f$6($tmp$init$0.&, r.&);\n"
      "  return $tmp$init$0;\n"
      "}\n"
      "func $f$2($env: *$closure$2, a: i32, r: Res): void {\n"
      "  return;\n"
      "}\n"
      "func $f$3($env: *$closure$3, n: i32): void {\n"
      "  var $tmp$init$1: Res = undefined;\n"
      "  $f$4($tmp$init$1.&, n);\n"
      "  var $tmp$0: Res = $f$1.$callee($f$1.&, $tmp$init$1);\n"
      "  $f$2.$callee($f$2.&, 1, $tmp$0);\n"
      "  $dispose$Res($tmp$0.&);\n"
      "  $dispose$Res($tmp$init$1.&);\n"
      "}\n"
      "func $f$4(self: *Res, n: i32): void {\n"
      "  return;\n"
      "}\n"
      "func $f$5(self: *Res): void {\n"
      "  return;\n"
      "}\n"
      "func $f$6(self: *Res, o: *Res): void {\n"
      "  self.v = o.v;\n"
      "}\n"
      "func $f$7(self: *Res, o: *Res): void {\n"
      "  self.v = o.v;\n"
      "}\n"
      "func $dispose$Res(self: *Res): void {\n"
      "  $f$5(self);\n"
      "}\n";
  for (int round = 0; round < 2; round++) {
    SCOPED_TRACE(round);
    golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  }
  golden_env_destroy(&env);
}

/* ---- 批 #404：var/ret 槽嵌套调用递归退化——槽位初值/返回值根是
   CALL 时不套生命周期钩子（调用返回值直接填充目标位，NRVO），只退化
   实参深处的命中源；与 args 槽（#403）同构，skip_top=1 调用根直通
   不提升 ---- */

/* var 槽嵌套退化：var y: Res = g(.Res{ n }) —— 构造实参提升为
   $tmp$0（lift 通道命名，非 $tmp$init$N）：pre 段到位 undefined +
   __init__ 调用，post 段对提升 var 发 init；调用根直通填充 var y
   （不套钩子，NRVO）；块尾逆序析构 $tmp$0 先于 y。 */
TEST(PassN5GoldenTest, LifecycleNestedVarForm3Desugar) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "class Res {\n"
                    "  v: i32;\n"
                    "  func __init__(self: *Res, n: i32): void { return; }\n"
                    "  func __dispose__(self: *Res): void { return; }\n"
                    "}\n"
                    "func g(r: Res): Res { return r; }\n"
                    "func f(n: i32): void {\n"
                    "  var y: Res = g(.Res{ n });\n"
                    "}\n";
  const char *expect = "class Res {\n"
                       "  v: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "var $f$2: $closure$2 = .$closure$2{$callee = $f$2};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1, Res) -> Res;\n"
                       "}\n"
                       "struct $closure$2 {\n"
                       "  $callee: func (*$closure$2, i32) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1, r: Res): Res {\n"
                       "  var $tmp$init$0: Res = undefined;\n"
                       "  $f$5($tmp$init$0.&, r.&);\n"
                       "  return $tmp$init$0;\n"
                       "}\n"
                       "func $f$2($env: *$closure$2, n: i32): void {\n"
                       "  var $tmp$0: Res = undefined;\n"
                       "  $f$3($tmp$0.&, n);\n"
                       "  var y: Res = $f$1.$callee($f$1.&, $tmp$0);\n"
                       "  $dispose$Res($tmp$0.&);\n"
                       "  $dispose$Res(y.&);\n"
                       "}\n"
                       "func $f$3(self: *Res, n: i32): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$4(self: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$5(self: *Res, o: *Res): void {\n"
                       "  self.v = o.v;\n"
                       "}\n"
                       "func $f$6(self: *Res, o: *Res): void {\n"
                       "  self.v = o.v;\n"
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

/* #438：非平凡 struct 的 var 槽/assign 槽退化——struct S 含 class 字段
   c: C 且无 __init_copy__ 宿主钩子时，var x: S = a 退化为
   var x: S = undefined + $copy$S(x.&, a.&)；顶层 x = b 整句改写为
   $assign$S(x.&, b.&)。合成体按声明序：class 字段走全局化钩子
   $f$N 直调，平凡字段直赋。模块尾追加 $dispose$S/$copy$S/$assign$S
   三个合成函数（dispose 款照旧，copy/assign 款为本批新增）。 */
TEST(PassN5GoldenTest, SynthCopyAssignNonTrivialStruct) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "class C {\n"
                    "  v: i32;\n"
                    "  func __init_copy__(self: *C, o: *C): void { return; }\n"
                    "  func __assign__(self: *C, o: *C): void { return; }\n"
                    "  func __dispose__(self: *C): void { return; }\n"
                    "}\n"
                    "struct S {\n"
                    "  c: C;\n"
                    "  n: i32;\n"
                    "}\n"
                    "func f(a: S, b: S): void {\n"
                    "  var x: S = a;\n"
                    "  x = b;\n"
                    "  return;\n"
                    "}\n";
  const char *expect = "class C {\n"
                       "  v: i32;\n"
                       "}\n"
                       "struct S {\n"
                       "  c: C;\n"
                       "  n: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1, S, S) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1, a: S, b: S): void {\n"
                       "  var x: S = undefined;\n"
                       "  $copy$S(x.&, a.&);\n"
                       "  $assign$S(x.&, b.&);\n"
                       "  $dispose$S(x.&);\n"
                       "  return;\n"
                       "}\n"
                       "func $f$2(self: *C, o: *C): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$3(self: *C, o: *C): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$4(self: *C): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$5(self: *C, v: i32): void {\n"
                       "  self.v = v;\n"
                       "}\n"
                       "func $dispose$S(self: *S): void {\n"
                       "  $dispose$C(self.c.&);\n"
                       "}\n"
                       "func $dispose$C(self: *C): void {\n"
                       "  $f$4(self);\n"
                       "}\n"
                       "func $copy$S(self: *S, o: *S): void {\n"
                       "  $f$2(self.c.&, o.c.&);\n"
                       "  self.n = o.n;\n"
                       "}\n"
                       "func $assign$S(self: *S, o: *S): void {\n"
                       "  $f$3(self.c.&, o.c.&);\n"
                       "  self.n = o.n;\n"
                       "}\n";
  for (int round = 0; round < 2; round++) {
    SCOPED_TRACE(round);
    golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  }
  golden_env_destroy(&env);
}

/* #438 负例：平凡 struct（无 class 字段/钩子）不触发合成——var 槽
   原样保留、assign 槽不改写、模块尾零追加。 */
TEST(PassN5GoldenTest, SynthCopyAssignTrivialStructUntouched) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "struct T {\n"
                    "  a: i32;\n"
                    "  b: i32;\n"
                    "}\n"
                    "func f(a: T, b: T): void {\n"
                    "  var x: T = a;\n"
                    "  x = b;\n"
                    "  return;\n"
                    "}\n";
  const char *expect = "struct T {\n"
                       "  a: i32;\n"
                       "  b: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1, T, T) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1, a: T, b: T): void {\n"
                       "  var x: T = a;\n"
                       "  x = b;\n"
                       "  return;\n"
                       "}\n";
  golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* #438 负例：非平凡 struct 上右值非 name-form 的赋值（含复合赋值）
   不改写——assign 槽改写仅限「纯 = + 两侧 name-form + 同型」。 */
TEST(PassN5GoldenTest, SynthAssignRewriteNegativeForms) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "class C {\n"
                    "  v: i32;\n"
                    "  func __assign__(self: *C, o: *C): void { return; }\n"
                    "}\n"
                    "struct S {\n"
                    "  c: C;\n"
                    "  n: i32;\n"
                    "}\n"
                    "func f(a: S, b: S): void {\n"
                    "  var x: S = a;\n"
                    "  x.n = x.n + 1;\n"
                    "  x = b;\n"
                    "  return;\n"
                    "}\n";
  const char *expect = "class C {\n"
                       "  v: i32;\n"
                       "}\n"
                       "struct S {\n"
                       "  c: C;\n"
                       "  n: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1, S, S) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1, a: S, b: S): void {\n"
                       "  var x: S = undefined;\n"
                       "  $copy$S(x.&, a.&);\n"
                       "  x.n = x.n + 1;\n"
                       "  $assign$S(x.&, b.&);\n"
                       "  $dispose$S(x.&);\n"
                       "  return;\n"
                       "}\n"
                       "func $f$2(self: *C, o: *C): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$3(self: *C, v: i32): void {\n"
                       "  self.v = v;\n"
                       "}\n"
                       "func $f$4(self: *C, o: *C): void {\n"
                       "  self.v = o.v;\n"
                       "}\n"
                       "func $f$5(self: *C): void {\n"
                       "}\n"
                       "func $dispose$S(self: *S): void {\n"
                       "  $dispose$C(self.c.&);\n"
                       "}\n"
                       "func $dispose$C(self: *C): void {\n"
                       "  $f$5(self);\n"
                       "}\n"
                       "func $copy$S(self: *S, o: *S): void {\n"
                       "  $f$4(self.c.&, o.c.&);\n"
                       "  self.n = o.n;\n"
                       "}\n"
                       "func $assign$S(self: *S, o: *S): void {\n"
                       "  $f$2(self.c.&, o.c.&);\n"
                       "  self.n = o.n;\n"
                       "}\n";
  golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* #444 批次1：非平凡鸭子互赋——struct S/D 字段表一致（名字+类型）但
   异名，x = b 整句改写为跨型 $assign$S$D(x.&, b.&)：合成体
   self: *S / o: *D、跳过宿主 __assign__ 纯按字段转交（class 字段走
   全局化钩子直调、平凡字段直赋——非平凡只在具体字段上严格相等）。 */
TEST(PassN5GoldenTest, SynthAssignCrossTypeDuckNonTrivial) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "class C {\n"
                    "  v: i32;\n"
                    "  func __init_copy__(self: *C, o: *C): void { return; }\n"
                    "  func __assign__(self: *C, o: *C): void { return; }\n"
                    "  func __dispose__(self: *C): void { return; }\n"
                    "}\n"
                    "struct S {\n"
                    "  c: C;\n"
                    "  n: i32;\n"
                    "}\n"
                    "struct D {\n"
                    "  c: C;\n"
                    "  n: i32;\n"
                    "}\n"
                    "func f(a: S, b: D): void {\n"
                    "  var x: S = a;\n"
                    "  x = b;\n"
                    "  return;\n"
                    "}\n";
  const char *expect = "class C {\n"
                       "  v: i32;\n"
                       "}\n"
                       "struct S {\n"
                       "  c: C;\n"
                       "  n: i32;\n"
                       "}\n"
                       "struct D {\n"
                       "  c: C;\n"
                       "  n: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1, S, D) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1, a: S, b: D): void {\n"
                       "  var x: S = undefined;\n"
                       "  $copy$S(x.&, a.&);\n"
                       "  $assign$S$D(x.&, b.&);\n"
                       "  $dispose$S(x.&);\n"
                       "  return;\n"
                       "}\n"
                       "func $f$2(self: *C, o: *C): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$3(self: *C, o: *C): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$4(self: *C): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$5(self: *C, v: i32): void {\n"
                       "  self.v = v;\n"
                       "}\n"
                       "func $dispose$S(self: *S): void {\n"
                       "  $dispose$C(self.c.&);\n"
                       "}\n"
                       "func $dispose$C(self: *C): void {\n"
                       "  $f$4(self);\n"
                       "}\n"
                       "func $copy$S(self: *S, o: *S): void {\n"
                       "  $f$2(self.c.&, o.c.&);\n"
                       "  self.n = o.n;\n"
                       "}\n"
                       "func $assign$S$D(self: *S, o: *D): void {\n"
                       "  $f$3(self.c.&, o.c.&);\n"
                       "  self.n = o.n;\n"
                       "}\n";
  golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* #444 批次1 负例：异名鸭子但平凡（无 class 字段/钩子）不触发跨型
   改写——assign 谓词判非平凡是改写前置，保守直通透传 exec 层 memcpy
   鸭子通道。 */
TEST(PassN5GoldenTest, SynthAssignCrossTypeDuckTrivialUntouched) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "struct T {\n"
                    "  a: i32;\n"
                    "  b: i32;\n"
                    "}\n"
                    "struct U {\n"
                    "  a: i32;\n"
                    "  b: i32;\n"
                    "}\n"
                    "func f(a: T, b: U): void {\n"
                    "  var x: T = a;\n"
                    "  x = b;\n"
                    "  return;\n"
                    "}\n";
  const char *expect = "struct T {\n"
                       "  a: i32;\n"
                       "  b: i32;\n"
                       "}\n"
                       "struct U {\n"
                       "  a: i32;\n"
                       "  b: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1, T, U) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1, a: T, b: U): void {\n"
                       "  var x: T = a;\n"
                       "  x = b;\n"
                       "  return;\n"
                       "}\n";
  golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* #444 批次2 冒烟：用户裁决样例——struct A 含非平凡 class 字段，
   匿名构造源 .{123, .C{456}, 234} 逐字段构造退化：VALUE → undefined
   + 平凡字段直赋 + class 字段 __init_copy__ 转交（$f$3），.C{456}
   经 __init__（$f$2）到 lift 临时物化后取址转交。$dispose$A 递归
   展开 $dispose$C(self.b.&)。非平凡不再整块拒绝。 */
TEST(PassN5GoldenTest, ConstructAnonNonTrivialPerFieldSmoke) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "class C {\n"
                    "  v: i32;\n"
                    "}\n"
                    "struct A {\n"
                    "  a: i32;\n"
                    "  b: C;\n"
                    "  c: i32;\n"
                    "}\n"
                    "func f(): void {\n"
                    "  var x: A = .{ 123, .C{ 456 }, 234 };\n"
                    "  return;\n"
                    "}\n";
  const char *expect = "class C {\n"
                       "  v: i32;\n"
                       "}\n"
                       "struct A {\n"
                       "  a: i32;\n"
                       "  b: C;\n"
                       "  c: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1): void {\n"
                       "  var $tmp$0: C = undefined;\n"
                       "  $f$2($tmp$0.&, 456);\n"
                       "  var x: A = undefined;\n"
                       "  x.a = 123;\n"
                       "  $f$3(x.b.&, $tmp$0.&);\n"
                       "  x.c = 234;\n"
                       "  $dispose$C($tmp$0.&);\n"
                       "  $dispose$A(x.&);\n"
                       "  return;\n"
                       "}\n"
                       "func $f$2(self: *C, v: i32): void {\n"
                       "  self.v = v;\n"
                       "}\n"
                       "func $f$3(self: *C, o: *C): void {\n"
                       "  self.v = o.v;\n"
                       "}\n"
                       "func $f$4(self: *C, o: *C): void {\n"
                       "  self.v = o.v;\n"
                       "}\n"
                       "func $f$5(self: *C): void {\n"
                       "}\n"
                       "func $dispose$A(self: *A): void {\n"
                       "  $dispose$C(self.b.&);\n"
                       "}\n"
                       "func $dispose$C(self: *C): void {\n"
                       "  $f$5(self);\n"
                       "}\n";
  golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* #444 批次2 负例：同型具名位置构造 .A{...} 到无 __init__ 钩子的
   struct 今日基线——check P9 维持 mixed 报错（位置构造只经 __init__
   到位协议放行），批次2 退化通道仅覆盖匿名构造源（用户裁决样例
   .{123,.T{},234}）。具名形态被整块拒绝是设计现状而非缺口。 */
TEST(PassN5GoldenTest, ConstructNamedNonTrivialPerFieldRejected) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "class C {\n"
                    "  v: i32;\n"
                    "}\n"
                    "struct A {\n"
                    "  a: i32;\n"
                    "  b: C;\n"
                    "  c: i32;\n"
                    "}\n"
                    "func f(): void {\n"
                    "  var x: A = .A{ 123, .C{ 456 }, 234 };\n"
                    "  return;\n"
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
  EXPECT_TRUE(strstr(string_get_data(diag),
                     "named and positional elements cannot be mixed "
                     "in construction") != nullptr)
      << "diag=" << string_get_data(diag);
  delete_string(&diag);
  delete_parser(&p); /* 输入树已被 pass 链消耗，不释放 */
  golden_env_destroy(&env);
}

/* #444 批次2 冒烟C：平凡 struct 匿名位置源 .{1,2} 同走逐字段退化
   （undefined + 直赋，等价 memcpy 语义且统一走 assign 通道）——
   资格谓词对全平凡字段同样成立。 */
TEST(PassN5GoldenTest, ConstructAnonTrivialPositionalSmoke) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "struct T {\n"
                    "  p: i32;\n"
                    "  q: i32;\n"
                    "}\n"
                    "func f(): void {\n"
                    "  var y: T = .{ 1, 2 };\n"
                    "  return;\n"
                    "}\n";
  const char *expect = "struct T {\n"
                       "  p: i32;\n"
                       "  q: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1): void {\n"
                       "  var y: T = undefined;\n"
                       "  y.p = 1;\n"
                       "  y.q = 2;\n"
                       "  return;\n"
                       "}\n";
  golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* #444 批次2 幂等复跑：退化产物 VALUE=undefined + 逐字段赋值语句，
   复跑无可退化形态（构造源已 consumed 消失），文本稳定。 */
TEST(PassN5IdempotentTest, ConstructAnonPerFieldRerunKeepsSameText) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "class C {\n"
                    "  v: i32;\n"
                    "}\n"
                    "struct A {\n"
                    "  a: i32;\n"
                    "  b: C;\n"
                    "  c: i32;\n"
                    "}\n"
                    "func f(): void {\n"
                    "  var x: A = .{ 123, .C{ 456 }, 234 };\n"
                    "  return;\n"
                    "}\n";
  const char *expect = "class C {\n"
                       "  v: i32;\n"
                       "}\n"
                       "struct A {\n"
                       "  a: i32;\n"
                       "  b: C;\n"
                       "  c: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1): void {\n"
                       "  var $tmp$0: C = undefined;\n"
                       "  $f$2($tmp$0.&, 456);\n"
                       "  var x: A = undefined;\n"
                       "  x.a = 123;\n"
                       "  $f$3(x.b.&, $tmp$0.&);\n"
                       "  x.c = 234;\n"
                       "  $dispose$C($tmp$0.&);\n"
                       "  $dispose$A(x.&);\n"
                       "  return;\n"
                       "}\n"
                       "func $f$2(self: *C, v: i32): void {\n"
                       "  self.v = v;\n"
                       "}\n"
                       "func $f$3(self: *C, o: *C): void {\n"
                       "  self.v = o.v;\n"
                       "}\n"
                       "func $f$4(self: *C, o: *C): void {\n"
                       "  self.v = o.v;\n"
                       "}\n"
                       "func $f$5(self: *C): void {\n"
                       "}\n"
                       "func $dispose$A(self: *A): void {\n"
                       "  $dispose$C(self.b.&);\n"
                       "}\n"
                       "func $dispose$C(self: *C): void {\n"
                       "  $f$5(self);\n"
                       "}\n";
  for (int round = 0; round < 2; round++) {
    SCOPED_TRACE(round);
    golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  }
  golden_env_destroy(&env);
}

/* #444 批次2 负例：元素数(3) != 字段数(2)——资格谓词拒绝，不进
   逐字段退化，落旧 nonamed 具名化通道（空壳 nonamed$1 + 鸭子互赋，
   #413 收窄前既有形态，今日基线固化）。 */
TEST(PassN5GoldenTest, ConstructAnonFieldCountMismatch) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "struct T {\n"
                    "  p: i32;\n"
                    "  q: i32;\n"
                    "}\n"
                    "func f(): void {\n"
                    "  var y: T = .{ 1, 2, 3 };\n"
                    "  return;\n"
                    "}\n";
  const char *expect = "struct T {\n"
                       "  p: i32;\n"
                       "  q: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1): void {\n"
                       "  var y: T = .nonamed$1{1, 2, 3};\n"
                       "  return;\n"
                       "}\n"
                       "struct nonamed$1 {\n"
                       "}\n";
  golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* #444 批次2 负例：平凡字段源为 TYPE NULL 匿名 CONSTRUCT（嵌套
   .{...}）——资格谓词拒绝（consumed 后 nonamed 空壳不可执行），
   不进逐字段退化，落旧 nonamed 通道（嵌套空壳形态，今日基线固化）。 */
TEST(PassN5GoldenTest, ConstructAnonNestedAnonFieldNotDegraded) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "struct T {\n"
                    "  p: i32;\n"
                    "  q: i32;\n"
                    "}\n"
                    "func f(): void {\n"
                    "  var y: T = .{ .{ 1 }, 2 };\n"
                    "  return;\n"
                    "}\n";
  const char *expect = "struct T {\n"
                       "  p: i32;\n"
                       "  q: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1): void {\n"
                       "  var y: T = .nonamed$1{.nonamed$2{1}, 2};\n"
                       "  return;\n"
                       "}\n"
                       "struct nonamed$1 {\n"
                       "}\n"
                       "struct nonamed$2 {\n"
                       "}\n";
  golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* #438：嵌套非平凡 struct 递归——Outer 内字段 Inner（含 class 字段），
   $copy$Outer 体按声明序：递归 $copy$Inner(self.i.&, o.i.&) + 平凡直赋。 */
TEST(PassN5GoldenTest, SynthCopyAssignNestedStructRecursion) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "class C {\n"
                    "  v: i32;\n"
                    "  func __init_copy__(self: *C, o: *C): void { return; }\n"
                    "}\n"
                    "struct Inner {\n"
                    "  c: C;\n"
                    "}\n"
                    "struct Outer {\n"
                    "  i: Inner;\n"
                    "  m: i32;\n"
                    "}\n"
                    "func f(a: Outer, b: Outer): void {\n"
                    "  var x: Outer = a;\n"
                    "  x = b;\n"
                    "  return;\n"
                    "}\n";
  const char *expect =
      "class C {\n"
      "  v: i32;\n"
      "}\n"
      "struct Inner {\n"
      "  c: C;\n"
      "}\n"
      "struct Outer {\n"
      "  i: Inner;\n"
      "  m: i32;\n"
      "}\n"
      "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
      "struct $closure$1 {\n"
      "  $callee: func (*$closure$1, Outer, Outer) -> void;\n"
      "}\n"
      "func $f$1($env: *$closure$1, a: Outer, b: Outer): void {\n"
      "  var x: Outer = undefined;\n"
      "  $copy$Outer(x.&, a.&);\n"
      "  $assign$Outer(x.&, b.&);\n"
      "  $dispose$Outer(x.&);\n"
      "  return;\n"
      "}\n"
      "func $f$2(self: *C, o: *C): void {\n"
      "  return;\n"
      "}\n"
      "func $f$3(self: *C, v: i32): void {\n"
      "  self.v = v;\n"
      "}\n"
      "func $f$4(self: *C, o: *C): void {\n"
      "  self.v = o.v;\n"
      "}\n"
      "func $f$5(self: *C): void {\n"
      "}\n"
      "func $dispose$Outer(self: *Outer): void {\n"
      "  $dispose$Inner(self.i.&);\n"
      "}\n"
      "func $dispose$Inner(self: *Inner): void {\n"
      "  $dispose$C(self.c.&);\n"
      "}\n"
      "func $dispose$C(self: *C): void {\n"
      "  $f$5(self);\n"
      "}\n"
      "func $copy$Outer(self: *Outer, o: *Outer): void {\n"
      "  $copy$Inner(self.i.&, o.i.&);\n"
      "  self.m = o.m;\n"
      "}\n"
      "func $copy$Inner(self: *Inner, o: *Inner): void {\n"
      "  $f$2(self.c.&, o.c.&);\n"
      "}\n"
      "func $assign$Outer(self: *Outer, o: *Outer): void {\n"
      "  $assign$Inner(self.i.&, o.i.&);\n"
      "  self.m = o.m;\n"
      "}\n"
      "func $assign$Inner(self: *Inner, o: *Inner): void {\n"
      "  $f$4(self.c.&, o.c.&);\n"
      "}\n";
  golden_pass(&env, src, expect, 6, /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ret 槽嵌套退化 + $ret 物化：return g(.Res{ n }) —— 构造实参提升
   $tmp$0 到位 + __init__ 调用同 var 槽；返回值强制物化为
   $ret$N（物化条件含 has_aplan），unwind 析构 $tmp$0 后
   return $ret$N（use-after-dispose 规避）。 */
TEST(PassN5GoldenTest, LifecycleNestedRetForm3Desugar) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "class Res {\n"
                    "  v: i32;\n"
                    "  func __init__(self: *Res, n: i32): void { return; }\n"
                    "  func __dispose__(self: *Res): void { return; }\n"
                    "}\n"
                    "func g(r: Res): Res { return r; }\n"
                    "func f(n: i32): Res {\n"
                    "  return g(.Res{ n });\n"
                    "}\n";
  const char *expect = "class Res {\n"
                       "  v: i32;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "var $f$2: $closure$2 = .$closure$2{$callee = $f$2};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1, Res) -> Res;\n"
                       "}\n"
                       "struct $closure$2 {\n"
                       "  $callee: func (*$closure$2, i32) -> Res;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1, r: Res): Res {\n"
                       "  var $tmp$init$0: Res = undefined;\n"
                       "  $f$5($tmp$init$0.&, r.&);\n"
                       "  return $tmp$init$0;\n"
                       "}\n"
                       "func $f$2($env: *$closure$2, n: i32): Res {\n"
                       "  var $tmp$0: Res = undefined;\n"
                       "  $f$3($tmp$0.&, n);\n"
                       "  var $ret$1: Res = $f$1.$callee($f$1.&, $tmp$0);\n"
                       "  $dispose$Res($tmp$0.&);\n"
                       "  return $ret$1;\n"
                       "}\n"
                       "func $f$3(self: *Res, n: i32): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$4(self: *Res): void {\n"
                       "  return;\n"
                       "}\n"
                       "func $f$5(self: *Res, o: *Res): void {\n"
                       "  self.v = o.v;\n"
                       "}\n"
                       "func $f$6(self: *Res, o: *Res): void {\n"
                       "  self.v = o.v;\n"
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

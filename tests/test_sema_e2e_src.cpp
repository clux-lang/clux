/* sema 端到端黑盒成功路径语料（US202612090001 批0 T0.2，delta-design
   §2.8）。从 81 处既有 golden/test_error 引用提炼，覆盖十面：
   comptime 折叠/剪枝/展开、泛型物化（struct+func）、defer 脱糖、
   foreach 脱糖、闭包退化捕获、RAII 展开、extends 成员迁移、
   out 指针签名清除、局部 out TDZ。

   纯黑盒纪律（delta-spec 5.18.4）：断言只含源码文本与归一化输出
   （EXPECT_STREC 精确断言，防 unparse fallback 掩盖漏分派 kind），
   不引用任何 pass 名/表位/内部结构。期望文本为全管线事实快照：
   本文件是后续批次重组的不许漂基线，结构位移须逐条归因。 */
#include "sema_e2e.h"

#include <gtest/gtest.h>

/* comptime var 常量折叠：初始化器求值落盘、声明本体消隐。 */
TEST(SemaE2eSrcTest, ComptimeVarFolding) {
  golden_env_t env;
  golden_env_create(&env);
  e2e_expect_src(&env,
                 "comptime var x = 1 + 2;\n"
                 "var y = x;\n",
                 "var y: i32 = 3i32;\n");
  golden_env_destroy(&env);
}

/* comptime if 剪枝：真分支保留且提升到模块级。 */
TEST(SemaE2eSrcTest, ComptimeIfPruning) {
  golden_env_t env;
  golden_env_create(&env);
  e2e_expect_src(&env,
                 "comptime if (true) {\n"
                 "  var a = 1;\n"
                 "}\n"
                 "var b = 2;\n",
                 "var a: i32 = 1i32;\n"
                 "var b: i32 = 2i32;\n");
  golden_env_destroy(&env);
}

/* comptime foreach 展开：轮次静态展开为嵌套块。 */
TEST(SemaE2eSrcTest, ComptimeForeachExpansion) {
  golden_env_t env;
  golden_env_create(&env);
  e2e_expect_src(&env,
                 "comptime foreach (var x of <1, 2>) {\n"
                 "  var y = x;\n"
                 "}\n",
                 "{\n"
                 "  {\n"
                 "    var y: i32 = 1i32;\n"
                 "  }\n"
                 "  {\n"
                 "    var y: i32 = 2i32;\n"
                 "  }\n"
                 "}\n");
  golden_env_destroy(&env);
}

/* 泛型 struct 物化：Box[i32] 实例化为 Box$i32 并前插声明。 */
TEST(SemaE2eSrcTest, GenericStructMaterialization) {
  golden_env_t env;
  golden_env_create(&env);
  e2e_expect_src(&env,
                 "struct Box[T] { value: T; }\n"
                 "var b: Box[i32] = .Box[i32]{ .value = 0 };\n",
                 "var b: Box$i32 = .Box$i32{value = 0};\n"
                 "struct Box$i32 {\n"
                 "  value: i32;\n"
                 "}\n");
  golden_env_destroy(&env);
}

/* 泛型 func 物化：id[i32] 实例化 + 调用点闭包化改写。 */
TEST(SemaE2eSrcTest, GenericFuncMaterialization) {
  golden_env_t env;
  golden_env_create(&env);
  e2e_expect_src(&env,
                 "func id[T](x: T): T { return x; }\n"
                 "func main(): void {\n"
                 "  var i = id[i32](1);\n"
                 "  return;\n"
                 "}\n",
                 "var main: $closure$1 = .$closure$1{$callee = main};\n"
                 "var id$i32: $closure$2 = .$closure$2{$callee = id$i32};\n"
                 "struct $closure$1 {\n"
                 "  $callee: func (*$closure$1) -> void;\n"
                 "}\n"
                 "struct $closure$2 {\n"
                 "  $callee: func (*$closure$2, i32) -> i32;\n"
                 "}\n"
                 "func main($env: *$closure$1): void {\n"
                 "  var i: i32 = id$i32.$callee(id$i32.&, 1);\n"
                 "  return;\n"
                 "}\n"
                 "func id$i32($env: *$closure$2, x: i32): i32 {\n"
                 "  return x;\n"
                 "}\n");
  golden_env_destroy(&env);
}

/* defer 脱糖：defer 块提升为 $defer$N 函数对象并前插调用。 */
TEST(SemaE2eSrcTest, DeferDesugaring) {
  golden_env_t env;
  golden_env_create(&env);
  e2e_expect_src(
      &env,
      "func f(): void {\n"
      "  defer { var a = 1; }\n"
      "  return;\n"
      "}\n",
      "var f: $closure$1 = .$closure$1{$callee = f};\n"
      "struct $closure$1 {\n"
      "  $callee: func (*$closure$1) -> void;\n"
      "}\n"
      "struct $closure$2 {\n"
      "  $callee: func (*$closure$2) -> void;\n"
      "}\n"
      "func f($env: *$closure$1): void {\n"
      "  var $defer$1: $closure$2 = .$closure$2{$callee = $defer$1};\n"
      "  $defer$1.$callee($defer$1.&);\n"
      "  return;\n"
      "}\n"
      "func $defer$1($env: *$closure$2): void {\n"
      "  var a: i32 = 1i32;\n"
      "}\n");
  golden_env_destroy(&env);
}

/* foreach 脱糖：iterable 单次求值 + $iter/$i 索引 for。 */
TEST(SemaE2eSrcTest, ForeachDesugaring) {
  golden_env_t env;
  golden_env_create(&env);
  e2e_expect_src(&env,
                 "func f(items: [2]i32): void {\n"
                 "  foreach (var x of items) {\n"
                 "    var y = x;\n"
                 "  }\n"
                 "  return;\n"
                 "}\n",
                 "var f: $closure$1 = .$closure$1{$callee = f};\n"
                 "struct $closure$1 {\n"
                 "  $callee: func (*$closure$1, [2]i32) -> void;\n"
                 "}\n"
                 "func f($env: *$closure$1, items: [2]i32): void {\n"
                 "  {\n"
                 "    var $iter: [2]i32 = items;\n"
                 "    var $i: i32 = 0i32;\n"
                 "    for (; $i < #len($iter); $i = $i + 1) {\n"
                 "      var x: i32 = $iter[$i];\n"
                 "      var y: i32 = x;\n"
                 "    }\n"
                 "  }\n"
                 "  return;\n"
                 "}\n");
  golden_env_destroy(&env);
}

/* 闭包退化：捕获表物化为 $closure env struct + 定义点构造 + 引用改写。 */
TEST(SemaE2eSrcTest, ClosureDegradationCapture) {
  golden_env_t env;
  golden_env_create(&env);
  e2e_expect_src(&env,
                 "func main(): void {\n"
                 "  var c = 1;\n"
                 "  func |(c: i32)| add(a: i32): i32 { return a + c; }\n"
                 "  return;\n"
                 "}\n",
                 "var main: $closure$1 = .$closure$1{$callee = main};\n"
                 "struct $closure$1 {\n"
                 "  $callee: func (*$closure$1) -> void;\n"
                 "}\n"
                 "struct $closure$2 {\n"
                 "  $callee: func (*$closure$2, i32) -> i32;\n"
                 "  c: i32;\n"
                 "}\n"
                 "func main($env: *$closure$1): void {\n"
                 "  var c: i32 = 1i32;\n"
                 "  var add: $closure$2 = .$closure$2{$callee = add, c = c};\n"
                 "  return;\n"
                 "}\n"
                 "func add($env: *$closure$2, a: i32): i32 {\n"
                 "  return a + $env.c;\n"
                 "}\n");
  golden_env_destroy(&env);
}

/* RAII 展开：位置构造改写 __init__ + 作用域尾 $dispose 调用 +
   四钩子默认合成。 */
TEST(SemaE2eSrcTest, RaiiDisposeExpansion) {
  golden_env_t env;
  golden_env_create(&env);
  e2e_expect_src(&env,
                 "class Res {\n"
                 "  v: i32;\n"
                 "  func __dispose__(self: *Res): void { return; }\n"
                 "}\n"
                 "func f(): void {\n"
                 "  var x: Res = .Res{ 1 };\n"
                 "  return;\n"
                 "}\n",
                 "struct Res {\n"
                 "  v: i32;\n"
                 "}\n"
                 "var f: $closure$1 = .$closure$1{$callee = f};\n"
                 "struct $closure$1 {\n"
                 "  $callee: func (*$closure$1) -> void;\n"
                 "}\n"
                 "func f($env: *$closure$1): void {\n"
                 "  var x: Res = undefined;\n"
                 "  Res$__init__(x.&, 1);\n"
                 "  $dispose$Res(x.&);\n"
                 "  return;\n"
                 "}\n"
                 "func Res$__dispose__(self: *Res): void {\n"
                 "  return;\n"
                 "}\n"
                 "func Res$__init__(self: *Res, v: i32): void {\n"
                 "  self.v = v;\n"
                 "}\n"
                 "func Res$__init_copy__(self: *Res, o: *Res): void {\n"
                 "  self.v = o.v;\n"
                 "}\n"
                 "func Res$__assign__(self: *Res, o: *Res): void {\n"
                 "  self.v = o.v;\n"
                 "}\n"
                 "func $dispose$Res(self: *Res): void {\n"
                 "  Res$__dispose__(self);\n"
                 "}\n");
  golden_env_destroy(&env);
}

/* extends 成员迁移：B 展开为平铺字段 + 派生类四钩子带基字段 +
   extends 子句消隐。 */
TEST(SemaE2eSrcTest, ExtendsMemberMigration) {
  golden_env_t env;
  golden_env_create(&env);
  e2e_expect_src(&env,
                 "class A {\n"
                 "  v: i32;\n"
                 "}\n"
                 "class B extends A {\n"
                 "  w: i32;\n"
                 "}\n"
                 "func f(b: *B): i32 {\n"
                 "  return b.v;\n"
                 "}\n",
                 "struct A {\n"
                 "  v: i32;\n"
                 "}\n"
                 "struct B {\n"
                 "  v: i32;\n"
                 "  w: i32;\n"
                 "}\n"
                 "var f: $closure$1 = .$closure$1{$callee = f};\n"
                 "struct $closure$1 {\n"
                 "  $callee: func (*$closure$1, *B) -> i32;\n"
                 "}\n"
                 "func f($env: *$closure$1, b: *B): i32 {\n"
                 "  return b.v;\n"
                 "}\n"
                 "func A$__init__(self: *A, v: i32): void {\n"
                 "  self.v = v;\n"
                 "}\n"
                 "func A$__init_copy__(self: *A, o: *A): void {\n"
                 "  self.v = o.v;\n"
                 "}\n"
                 "func A$__assign__(self: *A, o: *A): void {\n"
                 "  self.v = o.v;\n"
                 "}\n"
                 "func A$__dispose__(self: *A): void {\n"
                 "}\n"
                 "func B$__init__(self: *B, v: i32, w: i32): void {\n"
                 "  self.v = v;\n"
                 "  self.w = w;\n"
                 "}\n"
                 "func B$__init_copy__(self: *B, o: *B): void {\n"
                 "  self.v = o.v;\n"
                 "  self.w = o.w;\n"
                 "}\n"
                 "func B$__assign__(self: *B, o: *B): void {\n"
                 "  self.v = o.v;\n"
                 "  self.w = o.w;\n"
                 "}\n"
                 "func B$__dispose__(self: *B): void {\n"
                 "}\n");
  golden_env_destroy(&env);
}

/* out 指针签名清除：形参 *out i32 降级为 *i32（out 义务已在
   check 期 DFA 验证完毕，输出期标注擦除）。 */
TEST(SemaE2eSrcTest, OutPointerSignatureErasure) {
  golden_env_t env;
  golden_env_create(&env);
  e2e_expect_src(&env,
                 "func g(p: *out i32): void {\n"
                 "  p.* = 1;\n"
                 "  return;\n"
                 "}\n"
                 "var q: i32 = 0;\n",
                 "var g: $closure$1 = .$closure$1{$callee = g};\n"
                 "var q: i32 = 0;\n"
                 "struct $closure$1 {\n"
                 "  $callee: func (*$closure$1, *i32) -> void;\n"
                 "}\n"
                 "func g($env: *$closure$1, p: *i32): void {\n"
                 "  p.* = 1;\n"
                 "  return;\n"
                 "}\n");
  golden_env_destroy(&env);
}

/* 局部 out 整体级 TDZ：声明标注擦除为普通 i32，首赋值构造语义
   已由 DFA 通道保证。 */
TEST(SemaE2eSrcTest, LocalOutTdzErasure) {
  golden_env_t env;
  golden_env_create(&env);
  e2e_expect_src(&env,
                 "func h(): void {\n"
                 "  var x: out i32 = undefined;\n"
                 "  x = 1i32;\n"
                 "  return;\n"
                 "}\n",
                 "var h: $closure$1 = .$closure$1{$callee = h};\n"
                 "struct $closure$1 {\n"
                 "  $callee: func (*$closure$1) -> void;\n"
                 "}\n"
                 "func h($env: *$closure$1): void {\n"
                 "  var x: i32 = undefined;\n"
                 "  x = 1i32;\n"
                 "  return;\n"
                 "}\n");
  golden_env_destroy(&env);
}

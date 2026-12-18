/* 参数包实例化通道白盒单测（US202612170004 T1.5，#518）。
   物化 golden 三面 + 零变动回归：
   - 铺平形参表：rest 形参 `args: ...Args` 物化为 args$0/args$1 具体形参；
   - 折叠体：`#len(args)` 物化期折叠为 N 字面量，常量下标 `args[i]`
     改写为 `args$<i>` 名叶；
   - 拒绝诊断：动态下标消费 rest 形参 → 编译期英文错误拒绝；
   - 非参数包泛型物化零变动回归（id[T]/Box[i32] 既有形态钉死）。

   复用 sema_e2e.h 黑盒双通道：成功路径 unparse 逐字节 golden
   （EXPECT_STREC 纪律），失败路径 {级别, 文本子串, 行:列} 断言。 */
#include "sema_e2e.h"

#include <gtest/gtest.h>

/* 面一+面二：rest 铺平形参表 + #len 折叠。
   pack_count[i32, str] 物化：形参表 (tag, args$0: i32, args$1: str)，
   体内 `#len(args)` 折叠为 `2usize` 字面量。 */
TEST(SemaPackTest, RestParamFlattenAndLenFold) {
  golden_env_t env;
  golden_env_create(&env);
  e2e_expect_src(&env,
                 "func pack_count[...Args](tag: str, args: ...Args): u64 {\n"
                 "  return #len(args);\n"
                 "}\n"
                 "func main(): void {\n"
                 "  var n = pack_count[i32, str](\"t\", 1, \"x\");\n"
                 "  return;\n"
                 "}\n",
                 "var main: $closure$1 = .$closure$1{$callee = main};\n"
                 "var pack_count$i32$str: $closure$2 = "
                 ".$closure$2{$callee = pack_count$i32$str};\n"
                 "struct $closure$1 {\n"
                 "  $callee: func (*$closure$1) -> void;\n"
                 "}\n"
                 "struct $closure$2 {\n"
                 "  $callee: func (*$closure$2, str, i32, str) -> u64;\n"
                 "}\n"
                 "func main($env: *$closure$1): void {\n"
                 "  var n: u64 = pack_count$i32$str.$callee("
                 "pack_count$i32$str.&, \"t\", 1, \"x\");\n"
                 "  return;\n"
                 "}\n"
                 "func pack_count$i32$str($env: *$closure$2, tag: str, "
                 "args$0: i32, args$1: str): u64 {\n"
                 "  return 2usize;\n"
                 "}\n");
  golden_env_destroy(&env);
}

/* 面二：常量下标折叠。`args[0]` 物化期改写为 `args$0` 名叶。 */
TEST(SemaPackTest, RestParamConstIndexFold) {
  golden_env_t env;
  golden_env_create(&env);
  e2e_expect_src(&env,
                 "func first[...Args](args: ...Args): i32 {\n"
                 "  return args[0];\n"
                 "}\n"
                 "func main(): void {\n"
                 "  var f = first[i32, str](1, \"x\");\n"
                 "  return;\n"
                 "}\n",
                 "var main: $closure$1 = .$closure$1{$callee = main};\n"
                 "var first$i32$str: $closure$2 = "
                 ".$closure$2{$callee = first$i32$str};\n"
                 "struct $closure$1 {\n"
                 "  $callee: func (*$closure$1) -> void;\n"
                 "}\n"
                 "struct $closure$2 {\n"
                 "  $callee: func (*$closure$2, i32, str) -> i32;\n"
                 "}\n"
                 "func main($env: *$closure$1): void {\n"
                 "  var f: i32 = first$i32$str.$callee("
                 "first$i32$str.&, 1, \"x\");\n"
                 "  return;\n"
                 "}\n"
                 "func first$i32$str($env: *$closure$2, args$0: i32, "
                 "args$1: str): i32 {\n"
                 "  return args$0;\n"
                 "}\n");
  golden_env_destroy(&env);
}

/* 面三：动态下标拒绝。args[i]（i 为运行期值）物化期产生英文诊断
   （rest / constant 语义）；拒绝后通用克隆保留 args 基名，实例体
   检查通道兜底报 undefined name 'args'。两条诊断均锚在实例检查
   锚点 func 名后的泛型参数表（行 1 列 10），清单经实际输出校准。 */
TEST(SemaPackTest, RestParamDynamicIndexRejected) {
  golden_env_t env;
  golden_env_create(&env);
  const e2e_diag_t diags[] = {
      {CLUX_DIAG_ERROR,
       "rest parameter 'args' requires a compile-time constant index in "
       "an instantiated generic",
       1,
       10},
      {CLUX_DIAG_ERROR, "undefined name 'args'", 1, 10},
  };
  e2e_expect_diag(&env,
                  "func pick[...Args](i: usize, args: ...Args): i32 {\n"
                  "  return args[i];\n"
                  "}\n"
                  "func main(): void {\n"
                  "  var p = pick[i32, str](1usize, 2, \"x\");\n"
                  "  return;\n"
                  "}\n",
                  diags,
                  2);
  golden_env_destroy(&env);
}

/* 面四：非参数包泛型物化零变动回归。普通泛型 id[T]/Box[i32] 物化
   产物与参数包通道引入前形态一致（闭包化改写 + 具名实例）。 */
TEST(SemaPackTest, NonPackMaterializationUnchanged) {
  golden_env_t env;
  golden_env_create(&env);
  e2e_expect_src(&env,
                 "struct Box[T] { value: T; }\n"
                 "func id[T](x: T): T { return x; }\n"
                 "func main(): void {\n"
                 "  var b: Box[i32] = .Box[i32]{ .value = 0 };\n"
                 "  var i = id[i32](1);\n"
                 "  return;\n"
                 "}\n",
                 "var main: $closure$1 = .$closure$1{$callee = main};\n"
                 "struct Box$i32 {\n"
                 "  value: i32;\n"
                 "}\n"
                 "var id$i32: $closure$2 = .$closure$2{$callee = id$i32};\n"
                 "struct $closure$1 {\n"
                 "  $callee: func (*$closure$1) -> void;\n"
                 "}\n"
                 "struct $closure$2 {\n"
                 "  $callee: func (*$closure$2, i32) -> i32;\n"
                 "}\n"
                 "func main($env: *$closure$1): void {\n"
                 "  var b: Box$i32 = .Box$i32{value = 0};\n"
                 "  var i: i32 = id$i32.$callee(id$i32.&, 1);\n"
                 "  return;\n"
                 "}\n"
                 "func id$i32($env: *$closure$2, x: i32): i32 {\n"
                 "  return x;\n"
                 "}\n");
  golden_env_destroy(&env);
}

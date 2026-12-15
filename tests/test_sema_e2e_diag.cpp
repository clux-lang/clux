/* sema 端到端黑盒失败路径语料（US202612090001 批0 T0.3，delta-design
   §2.8）。从 test_error/test_sema_check 既有诊断提炼，覆盖五类：
   类型不匹配（if 条件/实参类型/实参数量/cast）、TDZ（use before
   assignment/undefined name）、out 义务（未履行/先读后赋）、
   可见性（private 成员类外触达）、泛型约束（extends 判定不满足）。

   纯黑盒纪律（delta-spec 5.18.4）：断言只含源码文本 + diag
   {级别, 文本子串, 行:列}，不引用任何 pass 名/表位/内部结构。
   亚稳定通道：诊断文本用 strstr 子串断言（文案演进不破用例），
   位置精确到行:列。位置归因注记逐例标注（dump 采集事实快照）。 */
#include "sema_e2e.h"

#include <gtest/gtest.h>

/* 类型不匹配——if 条件：诊断定位在 func 名字列（函数级检查锚点）。 */
TEST(SemaE2eDiagTest, IfConditionTypeMismatch) {
  golden_env_t env;
  golden_env_create(&env);
  const e2e_diag_t diags[] = {
      {CLUX_DIAG_ERROR, "if condition must be 'bool', got 'i32'", 1, 7},
  };
  e2e_expect_diag(&env,
                  "func f(): void {\n"
                  "  if (1) {\n"
                  "    return;\n"
                  "  }\n"
                  "  return;\n"
                  "}\n",
                  diags,
                  1);
  golden_env_destroy(&env);
}

/* 类型不匹配——实参类型：定位在调用点。 */
TEST(SemaE2eDiagTest, ArgumentTypeMismatch) {
  golden_env_t env;
  golden_env_create(&env);
  const e2e_diag_t diags[] = {
      {CLUX_DIAG_ERROR, "function argument 0 requires type 'i32'", 4, 3},
  };
  e2e_expect_diag(&env,
                  "func g(x: i32): void {\n"
                  "  return;\n"
                  "}\n"
                  "func f(): void {\n"
                  "  g(\"s\");\n"
                  "  return;\n"
                  "}\n",
                  diags,
                  1);
  golden_env_destroy(&env);
}

/* 类型不匹配——实参数量：定位在调用点。 */
TEST(SemaE2eDiagTest, ArgumentCountMismatch) {
  golden_env_t env;
  golden_env_create(&env);
  const e2e_diag_t diags[] = {
      {CLUX_DIAG_ERROR, "function expects 1 argument, got 2", 4, 3},
  };
  e2e_expect_diag(&env,
                  "func g(x: i32): void {\n"
                  "  return;\n"
                  "}\n"
                  "func f(): void {\n"
                  "  g(1, 2);\n"
                  "  return;\n"
                  "}\n",
                  diags,
                  1);
  golden_env_destroy(&env);
}

/* 类型不匹配——cast 通道：跨类别 cast 拒绝，定位在 as 表达式。 */
TEST(SemaE2eDiagTest, UnsafeCastRejected) {
  golden_env_t env;
  golden_env_create(&env);
  const e2e_diag_t diags[] = {
      {CLUX_DIAG_ERROR, "cannot cast 'i32' to 'str'", 2, 16},
  };
  e2e_expect_diag(&env,
                  "func f(): void {\n"
                  "  var x: i32 = 1i32;\n"
                  "  var y: str = x as str;\n"
                  "  return;\n"
                  "}\n",
                  diags,
                  1);
  golden_env_destroy(&env);
}

/* TDZ——先读后赋：undefined 声明的局部在首赋值前被读。 */
TEST(SemaE2eDiagTest, TdzUseBeforeAssignment) {
  golden_env_t env;
  golden_env_create(&env);
  const e2e_diag_t diags[] = {
      {CLUX_DIAG_ERROR, "use before assignment 'x'", 2, 16},
  };
  e2e_expect_diag(&env,
                  "func f(): void {\n"
                  "  var x: i32 = undefined;\n"
                  "  var y: i32 = x;\n"
                  "  x = 1i32;\n"
                  "  return;\n"
                  "}\n",
                  diags,
                  1);
  golden_env_destroy(&env);
}

/* TDZ——未声明名字：名字解析失败。 */
TEST(SemaE2eDiagTest, UndefinedName) {
  golden_env_t env;
  golden_env_create(&env);
  const e2e_diag_t diags[] = {
      {CLUX_DIAG_ERROR, "undefined name 'b'", 1, 16},
  };
  e2e_expect_diag(&env,
                  "func f(): void {\n"
                  "  var y: i32 = b;\n"
                  "  return;\n"
                  "}\n",
                  diags,
                  1);
  golden_env_destroy(&env);
}

/* out 义务——未履行即返回。
   归因：诊断定位在函数形参名（line=0 为函数级合成 loc，非源码
   行），固化为采集事实。 */
TEST(SemaE2eDiagTest, OutParamObligationUnfulfilled) {
  golden_env_t env;
  golden_env_create(&env);
  const e2e_diag_t diags[] = {
      {CLUX_DIAG_ERROR,
       "out parameter 'p' must be initialized before "
       "return",
       0,
       7},
  };
  e2e_expect_diag(&env,
                  "func f(p: *out i32): void {\n"
                  "  return;\n"
                  "}\n",
                  diags,
                  1);
  golden_env_destroy(&env);
}

/* out 义务——目标先读后赋：*out 目标初始化前被读。 */
TEST(SemaE2eDiagTest, OutTargetReadBeforeInit) {
  golden_env_t env;
  golden_env_create(&env);
  const e2e_diag_t diags[] = {
      {CLUX_DIAG_ERROR, "cannot read *out target before initialization", 1, 16},
  };
  e2e_expect_diag(&env,
                  "func f(p: *out i32): void {\n"
                  "  var t: i32 = p.*;\n"
                  "  p.* = 1;\n"
                  "  return;\n"
                  "}\n",
                  diags,
                  1);
  golden_env_destroy(&env);
}

/* 可见性——class 默认 private 字段类外读：命中 private 门而非
   not found。 */
TEST(SemaE2eDiagTest, PrivateFieldOutsideClass) {
  golden_env_t env;
  golden_env_create(&env);
  const e2e_diag_t diags[] = {
      {CLUX_DIAG_ERROR, "member 'x' of class 'P' is private", 5, 16},
  };
  e2e_expect_diag(&env,
                  "class P {\n"
                  "  x: i32;\n"
                  "}\n"
                  "func f(): void {\n"
                  "  var p: P = .P{ 1 };\n"
                  "  var v: i32 = p.x;\n"
                  "}\n",
                  diags,
                  1);
  golden_env_destroy(&env);
}

/* 泛型约束——类型模式约束按 extends 判定：B 字段前缀兼容满足、
   i32 不满足；坏组合剔除后不再对实例体报二次错误。 */
TEST(SemaE2eDiagTest, GenericConstraintUnsatisfied) {
  golden_env_t env;
  golden_env_create(&env);
  const e2e_diag_t diags[] = {
      {CLUX_DIAG_ERROR, "type 'i32' does not satisfy constraint 'A'", 2, 18},
  };
  e2e_expect_diag(&env,
                  "struct A { x: i32; }\n"
                  "struct B { x: i32; y: i32; }\n"
                  "func g[T extends A](t: T): void {\n"
                  "  var z: i32 = t.x;\n"
                  "}\n"
                  "var b: B = undefined;\n"
                  "var i: i32 = 0;\n"
                  "func main(): void {\n"
                  "  var use1 = g[B](b);\n"
                  "  var use2 = g[i32](i);\n"
                  "}\n",
                  diags,
                  1);
  golden_env_destroy(&env);
}

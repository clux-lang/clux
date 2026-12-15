/* 检查期 flowcheck 专属单测（US202611280001 T11，delta-design 2.1/2.10 +
   delta-spec 5.10/5.13/6.7 表行 7）。覆盖：
   - 零变换契约：flowcheck（T2.3-c 起表位 15）输出与 raii 出口逐字一致
     （检查期只检不改），
     含 defer 脱糖形态进检零特判（树上无 STMT_DEFER 残留）；
   - break/continue 位置检查（帧内 loop_depth 深度）；
   - DFA：直线 use before assignment、if 两臂合流（两臂都赋才算赋，
     两臂齐赋后消费为干净路径）、while 体内赋值不提升；
   - no definition：无体 func 前向声明走 fixpoint 表匹配（声明壳名
     保原名的完备性通道）、无体 type 前向声明走模块帧 defined 匹配；
     声明/定义对（5.14 规则 3/4）为干净路径；
   - never-defined：模块级 var 声明无定义 Phase 3 清扫；声明/定义
     对补完为干净路径。
   不在文本用例范围：'$' 声明名（lexer 禁 $ 首字符，用户源码不可达，
   防御面）、undeclared（语义期 typecheck 在 pass 1 已报，flowcheck 的
   flowcheck_reference 是 N 变换后引用面的兜底）。诊断断言：diag 全部为
   flowcheck 产出的用户源码诊断，runner 对已报错误不级联补报——
   总数 = flowcheck 产出数。 */
#include "sema_golden.h"

#include <string.h>
#include <gtest/gtest.h>

/* 跑管线至 last_layer（层名截断，T3.2 #478）并对产物 unparse；失败
   （产物 NULL 或解析失败）返回 NULL。parser/text 在 helper 内闭合释放。 */
static string_t *flowcheck_run_unparse(golden_env_t *env,
                                       const char *src,
                                       const char *last_layer) {
  parser_t *p = create_parser(env->a, "flowcheck.clux", src);
  EXPECT_NE(p, nullptr);
  if (!p) {
    return nullptr;
  }
  node_t *ast = parser_read_program(env->a, p);
  if (!ast) {
    ADD_FAILURE() << "src=" << src;
    delete_parser(&p);
    return nullptr;
  }
  EXPECT_EQ(vec_get_size(parser_get_error(p)), 0u) << "src=" << src;
  node_t *out = pipeline_onion_run(env->sema, ast, last_layer);
  string_t *text = out ? node_unparse(out, env->a, nullptr) : nullptr;
  delete_parser(&p); /* ast 被链消耗、out 归 final arena，均不释放 */
  return text;
}

/* 干净路径：管线跑通、零诊断、产物文本可产出。 */
static void flowcheck_expect_clean(golden_env_t *env, const char *src) {
  string_t *text = flowcheck_run_unparse(env, src, "flowcheck");
  EXPECT_NE(text, nullptr) << "src=" << src;
  EXPECT_FALSE(clux_context_diag_has_error(env->ctx)) << "src=" << src;
  if (text) {
    delete_string(&text);
  }
}

/* 诊断路径：产物 NULL、flowcheck 产出 flowcheck_count 条诊断（已报错误
   不级联补报），每个期望子串至少命中一条。 */
static void flowcheck_expect_diag(golden_env_t *env,
                                  const char *src,
                                  size_t flowcheck_count,
                                  const char *const *subs,
                                  size_t sub_count) {
  parser_t *p = create_parser(env->a, "flowcheck.clux", src);
  ASSERT_NE(p, nullptr);
  node_t *ast = parser_read_program(env->a, p);
  ASSERT_NE(ast, nullptr) << "src=" << src;
  ASSERT_EQ(vec_get_size(parser_get_error(p)), 0u) << "src=" << src;
  EXPECT_EQ(pipeline_onion_run(env->sema, ast, "flowcheck"), nullptr)
      << "src=" << src;
  ASSERT_TRUE(clux_context_diag_has_error(env->ctx)) << "src=" << src;
  EXPECT_EQ(clux_context_diag_count(env->ctx), flowcheck_count)
      << "src=" << src;
  for (size_t s = 0; s < sub_count; s++) {
    bool found = false;
    for (size_t d = 0; d < clux_context_diag_count(env->ctx) && !found; d++) {
      string_t *diag = clux_diag_to_string(
          (clux_diag_t *)clux_context_get_diag(env->ctx, d), env->a);
      if (diag) {
        found = strstr(string_get_data(diag), subs[s]) != nullptr;
        delete_string(&diag);
      }
    }
    EXPECT_TRUE(found) << "expect diag: " << subs[s] << "\nsrc=" << src;
  }
  delete_parser(&p);
}

/* ---- 零变换契约 ---- */

/* flowcheck（表位 15）输出与 raii hoist 出口（表位 14）逐字一致：检查期只检
   不改（identity 移交，verify 树契约同 raii 出口）。 */
TEST(PhaseCGoldenTest, CheckPassLeavesTreeUnchanged) {
  const char *src = "var x = 1;\nfunc f(): void { return; }\n";
  golden_env_t raii_env;
  golden_env_create(&raii_env);
  string_t *raii_text = flowcheck_run_unparse(&raii_env, src, "hoist");
  ASSERT_NE(raii_text, nullptr);
  EXPECT_FALSE(clux_context_diag_has_error(raii_env.ctx));
  golden_env_t c_env;
  golden_env_create(&c_env);
  string_t *c_text = flowcheck_run_unparse(&c_env, src, "flowcheck");
  ASSERT_NE(c_text, nullptr);
  EXPECT_FALSE(clux_context_diag_has_error(c_env.ctx));
  if (raii_text && c_text) {
    EXPECT_STREQ(string_get_data(c_text), string_get_data(raii_text))
        << "flowcheck must not alter the raii-exit tree";
  }
  delete_string(&c_text);
  delete_string(&raii_text);
  golden_env_destroy(&c_env);
  golden_env_destroy(&raii_env);
}

/* 全链 golden（pass 1..14）：最简模块 var 经显式化 + 检查期放行，
   精确文本 + roundtrip（无 $ 合成名，可再解析）。 */
TEST(PhaseCGoldenTest, ModuleVarExplicitFormSurvivesCheck) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env, "var x = 1;\n", "var x: i32 = 1i32;\n", "hoist");
  golden_env_destroy(&env);
}

/* defer 脱糖形态进检零特判：desugar 产物（func 对象 + scope 栈展开）走
   通用帧 walk，树上无 defer 残留。 */
TEST(PhaseCGoldenTest, DeferredSugarCheckedWithoutSpecialCase) {
  golden_env_t env;
  golden_env_create(&env);
  string_t *text = flowcheck_run_unparse(&env,
                                         "func f(): void {\n"
                                         "  defer { var t = 1; }\n"
                                         "  var x = 2;\n"
                                         "  return;\n"
                                         "}\n",
                                         "flowcheck");
  ASSERT_NE(text, nullptr);
  EXPECT_FALSE(clux_context_diag_has_error(env.ctx));
  if (text) {
    /* desugar 产物保留 $defer$N 合成函数名（§1.3 三分法），语法形态
       "defer {" 不复存在。 */
    EXPECT_EQ(strstr(string_get_data(text), "defer {"), nullptr)
        << "desugar must have desugared the defer statement before flowcheck";
    EXPECT_NE(strstr(string_get_data(text), "$defer$1("), nullptr)
        << "desugared defer call site must survive the check pass";
    delete_string(&text);
  }
  golden_env_destroy(&env);
}

/* ---- break/continue 位置 ---- */

TEST(PhaseCDiagTest, BreakOutsideLoopReports) {
  golden_env_t env;
  golden_env_create(&env);
  const char *subs[] = {"break outside of a loop"};
  flowcheck_expect_diag(&env,
                        "func f(): void {\n"
                        "  break;\n"
                        "}\n",
                        1,
                        subs,
                        1);
  golden_env_destroy(&env);
}

TEST(PhaseCDiagTest, ContinueOutsideLoopReports) {
  golden_env_t env;
  golden_env_create(&env);
  const char *subs[] = {"continue outside of a loop"};
  flowcheck_expect_diag(&env,
                        "func f(): void {\n"
                        "  continue;\n"
                        "}\n",
                        1,
                        subs,
                        1);
  golden_env_destroy(&env);
}

/* 循环内 break/continue 合法（loop_depth 正向路径）。 */
TEST(PhaseCDiagTest, LoopBreakAndContinueAreClean) {
  golden_env_t env;
  golden_env_create(&env);
  flowcheck_expect_clean(&env,
                         "func f(c: bool): void {\n"
                         "  while (c) { break; }\n"
                         "  while (c) { continue; }\n"
                         "}\n");
  golden_env_destroy(&env);
}

/* ---- DFA：确定性赋值 ---- */

/* 直线 TDZ：未赋值先消费恰报一次（后续补赋值不掩盖消费点）。 */
TEST(PhaseCDiagTest, UseBeforeAssignmentStraightLine) {
  golden_env_t env;
  golden_env_create(&env);
  const char *subs[] = {"use before assignment 'x'"};
  flowcheck_expect_diag(&env,
                        "func f(): void {\n"
                        "  var x: i32 = undefined;\n"
                        "  var y = x;\n"
                        "  x = 1;\n"
                        "}\n",
                        1,
                        subs,
                        1);
  golden_env_destroy(&env);
}

/* while 体内赋值不提升（快照-恢复）：循环可能零次执行。 */
TEST(PhaseCDiagTest, WhileBodyAssignmentNotPromoted) {
  golden_env_t env;
  golden_env_create(&env);
  const char *subs[] = {"use before assignment 'x'"};
  flowcheck_expect_diag(&env,
                        "func f(c: bool): void {\n"
                        "  var x: i32 = undefined;\n"
                        "  while (c) { x = 1; }\n"
                        "  var y = x;\n"
                        "}\n",
                        1,
                        subs,
                        1);
  golden_env_destroy(&env);
}

/* if 两臂合流：两臂都赋才算赋，两臂齐赋后消费为干净路径。 */
TEST(PhaseCDiagTest, IfBothArmsAssignedMergesClean) {
  golden_env_t env;
  golden_env_create(&env);
  flowcheck_expect_clean(&env,
                         "func f(c: bool): void {\n"
                         "  var x: i32 = undefined;\n"
                         "  if (c) { x = 1; } else { x = 2; }\n"
                         "  var y = x;\n"
                         "}\n");
  golden_env_destroy(&env);
}

/* 匿名构造源 var 定义后消费为干净路径（#444 批次0）：DFA 已赋登记是
   形态级（有初值且非 undefined 即已赋）——匿名构造源 check 演算按设计
   降级返回 NULL（TYPE 槽 NULL），以演算值判已赋会让消费误报 use
   before assignment。pass 15 端到端钉死 typecheck（T2.2 起表位 7）半边。 */
TEST(PhaseCDiagTest, AnonConstructSourceVarConsumeIsClean) {
  golden_env_t env;
  golden_env_create(&env);
  flowcheck_expect_clean(&env,
                         "struct A { a: i32; b: i32; }\n"
                         "func f(): void {\n"
                         "  var x: A = .{.a=1, .b=2};\n"
                         "  var y: i32 = x.b;\n"
                         "  return;\n"
                         "}\n");
  golden_env_destroy(&env);
}

/* ---- no definition：声明/定义分离完备性（5.14 规则 3/4） ---- */

/* 无体 func 前向声明：完备性走 fixpoint 表（display 优先/key 回退；
   声明壳不挂载、名保原名，树上按名匹配失效）。 */
TEST(PhaseCDiagTest, FuncForwardDeclWithoutDefinitionReports) {
  golden_env_t env;
  golden_env_create(&env);
  const char *subs[] = {"func 'f' is declared but has no definition"};
  flowcheck_expect_diag(&env, "func f(x: i32): i32;\n", 1, subs, 1);
  golden_env_destroy(&env);
}

/* 无体 type 前向声明：同名定义须存在于模块帧（defined 匹配）。 */
TEST(PhaseCDiagTest, TypeForwardDeclWithoutDefinitionReports) {
  golden_env_t env;
  golden_env_create(&env);
  const char *subs[] = {"type 'T' is declared but has no definition"};
  flowcheck_expect_diag(&env, "type T;\n", 1, subs, 1);
  golden_env_destroy(&env);
}

/* 声明/定义对干净路径：func 壳名保 f（fixpoint 表命中定义）+ type
   声明由后续定义补完（Phase 1 defined 置位）。 */
TEST(PhaseCDiagTest, DeclDefPairsAreClean) {
  golden_env_t env;
  golden_env_create(&env);
  flowcheck_expect_clean(&env,
                         "func f(x: i32): i32;\n"
                         "func f(x: i32): i32 { return x; }\n"
                         "type T;\n"
                         "type T = i32;\n");
  golden_env_destroy(&env);
}

/* ---- never-defined：模块级 var 清扫已消亡（US202612150001 REMOVED R5）----
   无初始化器声明在 parser 层拒绝（引导 '= undefined'），模块级 var 一律
   定义到位，never-defined 检查失去对象。`var x: i32 = undefined;` 现为
   干净路径（TDZ 消解归 M2 DFA 通道）。 */

TEST(PhaseCDiagTest, ModuleVarUndefinedInitIsClean) {
  golden_env_t env;
  golden_env_create(&env);
  flowcheck_expect_clean(&env, "var x: i32 = undefined;\n");
  golden_env_destroy(&env);
}

/* 声明/定义对补完为干净路径（Phase 1 后续同名语句置位 defined）。 */
TEST(PhaseCDiagTest, ModuleVarDeclDefPairIsClean) {
  golden_env_t env;
  golden_env_create(&env);
  flowcheck_expect_clean(&env,
                         "var x: i32 = undefined;\n"
                         "var x = 1;\n");
  golden_env_destroy(&env);
}

/* ---- class 方法全局化（US202612050001 批 3：dup 撞名回归） ---- */

/* 两 class 各带同名方法 + 各自合成四钩子：方法键带类名限定（"A.m"/
   "B.m"，id + 命名空间容器名），mount 取号互不冲突；closure 对 class 方法
   不条目化（不会合成裸名 callee 提升顶层）、method 全局化后 flowcheck dup
   通道零撞名。批 3 前此源码在 flowcheck 报同名重复定义。id 固化断言：
   mount 先序取号，A.m=$f$1（用户方法先于合成钩子 $f$2-5）、
   B.m=$f$6（钩子 $f$7-10），跨类零复用。 */
TEST(PhaseCClassMethodTest, TwoClassesSameNameMethodsAndHooksAreClean) {
  golden_env_t env;
  golden_env_create(&env);
  string_t *text =
      flowcheck_run_unparse(&env,
                            "class A {\n"
                            "  func m(self: *A): i32 { return 1; }\n"
                            "}\n"
                            "class B {\n"
                            "  func m(self: *B): i32 { return 2; }\n"
                            "}\n",
                            "flowcheck");
  EXPECT_NE(text, nullptr);
  EXPECT_FALSE(clux_context_diag_has_error(env.ctx));
  if (text) {
    const char *s = string_get_data(text);
    EXPECT_NE(strstr(s, "func $f$1("), nullptr); /* A.m */
    EXPECT_NE(strstr(s, "func $f$6("), nullptr); /* B.m */
    delete_string(&text);
  }
  golden_env_destroy(&env);
}

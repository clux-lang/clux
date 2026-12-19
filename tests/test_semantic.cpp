/* 语义期 专属单测（US202611280001 T2+T3，delta-design 2.2）。
   T2 覆盖：comptime var 定义摘除 + 引用点折叠（数值/布尔/字符串/
   函数调用初值）/ 普通 var 引用报错语义保持 / 构造值不可字面量化
   报错 / 无初值 comptime var 报错 / 折叠节点 synthetic 来源标记。
   T3 覆盖：comptime if 剪枝（顶层拼接/嵌套臂块/else-if 链/假臂
   摘除/条件不可判真）/ comptime foreach 展开（顶层单块/嵌套兄弟
   块/元素引用折叠/tuple 校验）/ 普通 var 装饰器材质化（func 包装/
   标记透传/链式/局部/TDZ 静默消费/求值失败报错）/ verify 出口
   契约（pass_verify 无 comptime 构造残留——T2.2 起语义期出口细则
   挂 solidify（表位 6）出口，显式化契约在 typecheck（表位 7）出口）。
   文本→文本 golden 走 sema_golden.h（roundtrip 幂等内建）。
   T7a 起 golden 取挂载后形态（§2.8/2.11）：var TYPE 槽回填 + 无后缀
   整数补 i32 后缀 + 具名函数定义名 $f$N + callee 命中改写；期望含
   $f$N（lexer 禁 $ 首字符）的用例 roundtrip=false。T1.4 起 typecheck
   演算与挂载出列为 typecheck 层（T2.2 起表位 7；旧 run_upto(1) 行为
   = T2.2 起 run_upto(7)），本文件 golden/错误通道一律截断位 7。 */
#include "sema_golden.h"

#include "core/error.h"
#include "core/location.h"
#include "parser/node_program.h"
#include "sema/verify.h"
#include <gtest/gtest.h>
#include <string>

/* ---- 折叠 golden（comptime var 求值 + 定义摘除 + 引用折叠） ---- */

TEST(PhaseAGoldenTest, FoldsNumericComptimeVar) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "comptime var x = 1 + 2;\nvar y = x;\n",
              "var y: i32 = 3i32;\n",
              "typecheck");
  golden_env_destroy(&env);
}

TEST(PhaseAGoldenTest, FoldsBooleanComptimeVar) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "comptime var b = true;\nvar z = b;\nvar w = false;\n",
              "var z: bool = true;\nvar w: bool = false;\n",
              "typecheck");
  golden_env_destroy(&env);
}

TEST(PhaseAGoldenTest, FoldsStringComptimeVar) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "comptime var s = \"hi\";\nvar t = s;\n",
              "var t: str = \"hi\";\n",
              "typecheck");
  golden_env_destroy(&env);
}

TEST(PhaseAGoldenTest, FoldsFuncCallComptimeVar) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "func two(): i32 { return 2; }\ncomptime var v = two();\n"
              "var w = v;\n",
              "func $f$1(): i32 {\n  return 2;\n}\nvar w: i32 = 2i32;\n",
              "typecheck",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* 后定义引用先定义：exec-1 作用域链承载源码序。 */
TEST(PhaseAGoldenTest, FoldsChainedComptimeVars) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "comptime var a = 2;\ncomptime var b = a * 3;\nvar c = b;\n",
              "var c: i32 = 6i32;\n",
              "typecheck");
  golden_env_destroy(&env);
}

/* 普通 var/函数体不折叠：名字不在常量表的原样保留。 */
TEST(PhaseAGoldenTest, KeepsNonComptimeNames) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "var keep = 1;\nfunc f(p: i32): i32 { return p; }\n",
              "var keep: i32 = 1i32;\nfunc $f$1(p: i32): i32 {\n"
              "  return p;\n}\n",
              "typecheck",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ---- 错误通道（semantics 保持 + 语义期快速失败） ---- */

/* comptime 引用普通 var：未安装进 exec-1，报 undeclared（旧语义保持）。 */
TEST(PhaseAErrorTest, RejectsNormalVarReference) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p = create_parser(a, "e.clux", "var q = 1;\ncomptime var r = q;\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_onion_run(env.sema, ast, "typecheck"), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  EXPECT_GE(clux_context_diag_count(env.ctx), 1u);
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  EXPECT_NE(diag, nullptr);
  if (diag) {
    EXPECT_NE(strstr(string_get_data(diag), "q"), nullptr);
    delete_string(&diag);
  }
  delete_parser(&p); /* ast 已被失败路径消耗 */
  golden_env_destroy(&env);
}

/* 构造值不可字面量化：折叠点报 cannot fold。 */
TEST(PhaseAErrorTest, RejectsNonLiteralComptimeValue) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p = create_parser(
      a,
      "e.clux",
      "struct P { x: i32 }\ncomptime var p = P { x: 1 };\nvar u = p;\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_onion_run(env.sema, ast, "typecheck"), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  EXPECT_NE(diag, nullptr);
  if (diag) {
    EXPECT_NE(strstr(string_get_data(diag), "cannot fold"), nullptr);
    delete_string(&diag);
  }
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* 无标注 comptime var 声明（comptime var n;）：声明通道要求类型标注
   （5.14 规则 5——声明登记类型不折叠），exec 声明通道报错经 语义期
   转发。 */
TEST(PhaseAErrorTest, RejectsAnnotationlessComptimeVarDeclaration) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p = create_parser(a, "e.clux", "comptime var n;\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_onion_run(env.sema, ast, "typecheck"), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  EXPECT_NE(diag, nullptr);
  if (diag) {
    EXPECT_NE(strstr(string_get_data(diag), "type annotation"), nullptr);
    delete_string(&diag);
  }
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* 编译期 TDZ（delta-spec 5.14 规则 5 验收）：声明后、定义前引用
   comptime var → exec 求值通道消费检查报错，语义期 转发后语义期失败。 */
TEST(PhaseAErrorTest, RejectsComptimeUseBeforeDefinition) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p = create_parser(a,
                              "e.clux",
                              "comptime var a: i32 = undefined;\ncomptime var "
                              "b = a;\ncomptime var a = 1;\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_onion_run(env.sema, ast, "typecheck"), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  EXPECT_NE(diag, nullptr);
  if (diag) {
    EXPECT_NE(strstr(string_get_data(diag), "before initialization"), nullptr);
    delete_string(&diag);
  }
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* 批 D #456（2026-12-09）构造钩子 self 门禁：__init__ 源级 `*T` self
   拒绝——构造目标未初始化，义务通道缺失即拒（裁决①），文案含迁移
   引导（write 'self: *out C'）。 */
TEST(PhaseAErrorTest, RejectsStarSelfInitHook) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p =
      create_parser(a,
                    "e.clux",
                    "class C {\n"
                    "  v: i32;\n"
                    "  func __init__(self: *C, n: i32): void { return; }\n"
                    "}\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_onion_run(env.sema, ast, "typecheck"), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  EXPECT_NE(diag, nullptr);
  if (diag) {
    const char *s = string_get_data(diag);
    EXPECT_NE(strstr(s,
                     "constructor hook '__init__' of class 'C' must take a "
                     "'*out C' self parameter"),
              nullptr);
    EXPECT_NE(strstr(s, "construction target is uninitialized"), nullptr);
    EXPECT_NE(strstr(s, "write 'self: *out C'"), nullptr);
    delete_string(&diag);
  }
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* 批 D #456 门禁：__init__ 值形态 self 同样拒绝（义务通道两形态
   缺失齐拒）；文案与 `*T` 形态一致（迁移引导同一落点）。 */
TEST(PhaseAErrorTest, RejectsValueSelfInitHook) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p =
      create_parser(a,
                    "e.clux",
                    "class C {\n"
                    "  v: i32;\n"
                    "  func __init__(self: C, n: i32): void { return; }\n"
                    "}\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_onion_run(env.sema, ast, "typecheck"), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  EXPECT_NE(diag, nullptr);
  if (diag) {
    EXPECT_NE(strstr(string_get_data(diag),
                     "constructor hook '__init__' of class 'C' must take a "
                     "'*out C' self parameter"),
              nullptr);
    delete_string(&diag);
  }
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* 批 D #456 门禁：__init_copy__ 覆盖面与 __init__ 同理（构造钩子
   二员），源级 `*T` self 拒绝（裁决①）。 */
TEST(PhaseAErrorTest, RejectsStarSelfInitCopyHook) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p =
      create_parser(a,
                    "e.clux",
                    "class C {\n"
                    "  v: i32;\n"
                    "  func __init_copy__(self: *C, o: *C): void { return; }\n"
                    "}\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_onion_run(env.sema, ast, "typecheck"), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  EXPECT_NE(diag, nullptr);
  if (diag) {
    EXPECT_NE(strstr(string_get_data(diag),
                     "constructor hook '__init_copy__' of class 'C' must take "
                     "a '*out C' self parameter"),
              nullptr);
    delete_string(&diag);
  }
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* 批 D #456 门禁反证：__assign__/__dispose__ self 保持 `*T` 不受门禁
   影响（裁决①——目标已初始化/先读后析构，out 义务语义不成立），
   管线语义期通过。 */
TEST(PhaseAErrorTest, AllowsStarSelfAssignDisposeHooks) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p = create_parser(
      a,
      "e.clux",
      "class C {\n"
      "  v: i32;\n"
      "  func __assign__(self: *C, o: *C): void { self.v = o.v; }\n"
      "  func __dispose__(self: *C): void { return; }\n"
      "}\n"
      "func f(a: C, b: C): void {\n"
      "  var x: C = a;\n"
      "  x = b;\n"
      "}\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_NE(pipeline_onion_run(env.sema, ast, "typecheck"), nullptr);
  EXPECT_FALSE(clux_context_diag_has_error(env.ctx));
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* comptime var 声明/定义分离（5.14 规则 5）：声明语句（无初值）登记
   类型不折叠，定义语句首赋值补完进折叠表；两条语句均摘除，引用点
   按定义值折叠。 */
TEST(PhaseAGoldenTest, FoldsComptimeVarDeclDefPair) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "comptime var a: i32 = undefined;\ncomptime var a = 41 + 1;\nvar "
              "u = a;\n",
              "var u: i32 = 42i32;\n",
              "typecheck");
  golden_env_destroy(&env);
}

/* 无体 func 声明安装签名 + 无体 type 前向声明（5.14 规则 3/4）：
   声明/定义对经 exec-1 原地补完，语句本体全数保留（声明+定义均不
   摘除——只摘 comptime var）。 */
TEST(PhaseAGoldenTest, KeepsFuncAndTypeDeclDefPairs) {
  golden_env_t env;
  golden_env_create(&env);
  /* 声明壳不挂载（名保 f），定义挂 $f$1（§2.11）。 */
  golden_pass(&env,
              "func f(x: i32): i32;\nfunc f(x: i32): i32 { return x; }\n"
              "type T;\ntype T = i32;\n",
              "func f(x: i32): i32;\nfunc $f$1(x: i32): i32 {\n"
              "  return x;\n}\n"
              "type T;\ntype T = i32;\n",
              "typecheck",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* 泛型不可前向声明（5.14 规则 4 修订）：模板无运行时地址，唯一消费
   通道是实例化而实例化需要体——无体泛型声明在 exec 语义层直接拒绝。
   struct/func/type 三个通道逐一断言同一语义化错误。 */
TEST(PhaseAErrorTest, GenericForwardDeclWithoutBodyReports) {
  const char *sources[] = {
      "struct B[T];\n",
      "func g[T](x: T): T;\n",
      "type A[T];\n",
  };
  for (size_t idx = 0; idx < sizeof(sources) / sizeof(sources[0]); idx++) {
    golden_env_t env;
    golden_env_create(&env);
    allocator_t *a = env.a;
    parser_t *p = create_parser(a, "g.clux", sources[idx]);
    node_t *ast = parser_read_program(a, p);
    ASSERT_NE(ast, nullptr);
    EXPECT_EQ(pipeline_onion_run(env.sema, ast, "typecheck"), nullptr)
        << sources[idx];
    EXPECT_TRUE(clux_context_diag_has_error(env.ctx)) << sources[idx];
    clux_diag_t *diag = (clux_diag_t *)clux_context_get_diag(env.ctx, 0);
    ASSERT_NE(diag, nullptr);
    string_t *text = clux_diag_to_string(diag, a);
    ASSERT_NE(text, nullptr);
    EXPECT_NE(strstr(string_get_data(text), "cannot be forward declared"),
              nullptr)
        << sources[idx];
    delete_string(&text);
    delete_parser(&p);
    golden_env_destroy(&env);
  }
}

/* R1（5.14 规则 1）：comptime if 条件引用臂内 comptime var——臂内
   声明不提升到条件位置，严格源码序按 undeclared 拒绝。 */
TEST(PhaseAErrorTest, ComptimeIfConditionCannotUseArmVar) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p = create_parser(
      a, "r1.clux", "comptime if (a > 0) {\n  comptime var a = 1;\n}\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_onion_run(env.sema, ast, "typecheck"), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  clux_diag_t *diag = (clux_diag_t *)clux_context_get_diag(env.ctx, 0);
  ASSERT_NE(diag, nullptr);
  string_t *text = clux_diag_to_string(diag, a);
  ASSERT_NE(text, nullptr);
  EXPECT_NE(strstr(string_get_data(text), "use of undeclared identifier 'a'"),
            nullptr);
  delete_string(&text);
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* ---- 产物结构（synthetic 标记 + verify 契约 + 父指针） ---- */

/* 折叠产的字面量节点：synthetic 标记 + loc 区间指向 arena 文本
   （unparse 原文输出）+ parent 关联完整；同时全树无 comptime
   残留（pass 1 契约直接可验）。 */
static node_t *find_first_synthetic_literal(node_t *node) {
  if (!node) {
    return nullptr;
  }
  node_kind_t kind = node_get_kind(node);
  if ((kind == CLUX_NODE_LITERAL_NUMERIC || kind == CLUX_NODE_LITERAL_BOOLEAN ||
       kind == CLUX_NODE_LITERAL_STRING) &&
      location_is_synthetic(node_get_location(node))) {
    return node;
  }
  vec_t *children = node_get_children(node);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    node_t *hit =
        find_first_synthetic_literal((node_t *)vec_get(children, idx));
    if (hit) {
      return hit;
    }
  }
  return nullptr;
}

TEST(PhaseAProductTest, FoldedLiteralIsSyntheticAndContractClean) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p = create_parser(a, "p.clux", "comptime var x = 1;\nvar y = x;\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  node_t *out = pipeline_onion_run(env.sema, ast, "typecheck");
  ASSERT_NE(out, nullptr);
  EXPECT_EQ(pass_verify(7, out), PASS_VERIFY_OK);  /* 无 comptime 残留 */
  EXPECT_EQ(program_node_get_stmt_count(out), 1u); /* 定义已摘除 */
  node_t *lit = find_first_synthetic_literal(out);
  ASSERT_NE(lit, nullptr) << "x 折叠点应为带 synthetic 标记的字面量";
  EXPECT_NE(node_get_parent(lit), nullptr);
  /* loc 区间文本可读（指向 arena 文本，unparse 原文输出通道）。 */
  const location_t *loc = node_get_location(lit);
  EXPECT_NE(loc->begin.offset, nullptr);
  EXPECT_GE(loc->end.offset, loc->begin.offset);
  delete_parser(&p); /* ast 已消耗、out 归 final arena */
  golden_env_destroy(&env);
}

/* 折叠期望：var y: i32 = 1i32;（数值字面量带类型后缀 + TYPE 槽回填） */
TEST(PhaseAProductTest, FoldedNumericHasTypeSuffix) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "comptime var x = 1;\nvar y = x;\n",
              "var y: i32 = 1i32;\n",
              "typecheck");
  golden_env_destroy(&env);
}

/* ---- T3：comptime if 剪枝 ---- */

/* 顶层真臂：臂块语句拼接升模块级（无块壳），队列接续处理。 */
TEST(PhaseAComptimeIfTest, SplicesTrueArmAtTopLevel) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "comptime if (true) {\n  var a = 1;\n}\nvar b = 2;\n",
              "var a: i32 = 1i32;\nvar b: i32 = 2i32;\n",
              "typecheck");
  golden_env_destroy(&env);
}

/* 顶层假臂无 else：整条摘除。 */
TEST(PhaseAComptimeIfTest, RemovesFalseArmWithoutElse) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "comptime if (false) {\n  var a = 1;\n}\nvar b = 2;\n",
              "var b: i32 = 2i32;\n",
              "typecheck");
  golden_env_destroy(&env);
}

/* 顶层假臂有 else 块：else 臂语句拼接升模块级。 */
TEST(PhaseAComptimeIfTest, SplicesElseArmAtTopLevel) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(
      &env,
      "comptime if (false) {\n  var a = 1;\n} else {\n  var b = 2;\n}\n",
      "var b: i32 = 2i32;\n",
      "typecheck");
  golden_env_destroy(&env);
}

/* else-if 链（嵌套同为 COMPTIME_IF）：追到内层选中臂。 */
TEST(PhaseAComptimeIfTest, ResolvesElseIfChain) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "comptime if (false) {\n  var a = 1;\n} else if (true) {\n"
              "  var b = 2;\n} else {\n  var c = 3;\n}\n",
              "var b: i32 = 2i32;\n",
              "typecheck");
  golden_env_destroy(&env);
}

/* 顶层交织：臂内 func 安装 + 臂内 comptime var 求值后接续折叠。 */
TEST(PhaseAComptimeIfTest, InterleavesArmDeclsAndComptimeVars) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "comptime if (true) {\n  func f(): i32 { return 1; }\n"
              "  comptime var v = f();\n}\nvar w = v;\n",
              "func $f$1(): i32 {\n  return 1;\n}\nvar w: i32 = 1i32;\n",
              "typecheck",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* 条件引用 comptime var：exec-1 环境内按名命中。 */
TEST(PhaseAComptimeIfTest, ResolvesConditionFromComptimeVar) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "comptime var enable = false;\ncomptime if (enable) {\n"
              "  var a = 1;\n}\nvar b = 2;\n",
              "var b: i32 = 2i32;\n",
              "typecheck");
  golden_env_destroy(&env);
}

/* 嵌套位（函数体内）真臂：臂块直接占语句位。 */
TEST(PhaseAComptimeIfTest, KeepsArmBlockInFunctionBody) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "func g(): i32 {\n  comptime if (true) {\n    return 1;\n  }\n"
              "  return 2;\n}\n",
              "func $f$1(): i32 {\n  {\n    return 1;\n  }\n  return 2;\n}\n",
              "typecheck",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* 嵌套位假臂无 else：整条摘除，后续语句前移。 */
TEST(PhaseAComptimeIfTest, RemovesNestedFalseArm) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "func g(): i32 {\n  comptime if (false) {\n    return 1;\n  }\n"
              "  return 2;\n}\n",
              "func $f$1(): i32 {\n  return 2;\n}\n",
              "typecheck",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* 嵌套位 else-if 链：内层选中臂块占语句位。 */
TEST(PhaseAComptimeIfTest, ResolvesNestedElseIfChain) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "func g(): i32 {\n  comptime if (1 > 2) {\n    return 1;\n"
              "  } else if (2 > 1) {\n    return 2;\n  } else {\n"
              "    return 3;\n  }\n}\n",
              "func $f$1(): i32 {\n  {\n    return 2;\n  }\n}\n",
              "typecheck",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ---- T3：comptime foreach 展开 ---- */

/* 顶层：展开为单个 STMT_BLOCK 占位（沿旧 generic clone 包块形态），
   逐元素 body 克隆拼进块内，迭代变量替换为元素源子树。 */
TEST(PhaseAComptimeForeachTest, WrapsTopLevelExpansionInBlock) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "comptime foreach (var x of <1, 2>) {\n  var y = x;\n}\n",
              "{\n  {\n    var y: i32 = 1i32;\n  }\n  {\n"
              "    var y: i32 = 2i32;\n  }\n}\n",
              "typecheck");
  golden_env_destroy(&env);
}

/* 嵌套位（函数体内）：body 块各份占兄弟语句位（不包外块）。 */
TEST(PhaseAComptimeForeachTest, ExpandsNestedIntoSiblingBlocks) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "func g(): i32 {\n  comptime foreach (var x of <1, 2>) {\n"
              "    var y = x;\n  }\n  return 3;\n}\n",
              "func $f$1(): i32 {\n  {\n    var y: i32 = 1i32;\n  }\n  {\n"
              "    var y: i32 = 2i32;\n  }\n  return 3;\n}\n",
              "typecheck",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* 元素引用 comptime var：展开后按名折叠为字面量。 */
TEST(PhaseAComptimeForeachTest, FoldsComptimeVarElement) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "comptime var t = 2;\ncomptime foreach (var x of <1, t>) {\n"
              "  var y = x;\n}\n",
              "{\n  {\n    var y: i32 = 1i32;\n  }\n  {\n"
              "    var y: i32 = 2i32;\n  }\n}\n",
              "typecheck");
  golden_env_destroy(&env);
}

/* 迭代域非 tuple 字面：沿用旧 walk 文案报错。 */
TEST(PhaseAComptimeForeachTest, RejectsNonTupleIterable) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p = create_parser(
      a, "e.clux", "comptime foreach (var x of 1) {\n  var y = x;\n}\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_onion_run(env.sema, ast, "typecheck"), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  EXPECT_NE(diag, nullptr);
  if (diag) {
    EXPECT_NE(strstr(string_get_data(diag), "tuple literal iterable"), nullptr);
    delete_string(&diag);
  }
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* ---- T3：comptime if/foreach 条件与契约（错误 + verify） ---- */

/* 条件值不可判真（字符串）：新文案（实现期校正，delta-design 回写）。 */
TEST(PhaseAComptimeIfTest, RejectsNonTruthyCondition) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p =
      create_parser(a, "e.clux", "comptime if (\"str\") {\n  var a = 1;\n}\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_onion_run(env.sema, ast, "typecheck"), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  EXPECT_NE(diag, nullptr);
  if (diag) {
    EXPECT_NE(
        strstr(string_get_data(diag), "not a compile-time bool, int, or float"),
        nullptr);
    delete_string(&diag);
  }
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* 剪枝+展开+装饰器混合后的产物：语义期出口契约（无任何 comptime
   构造残留）verify 直接过。 */
TEST(PhaseAProductTest, ContractCleanAfterSweep) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p = create_parser(
      a,
      "p.clux",
      "comptime if (true) {\n  var a = 1;\n}\n"
      "func g(): i32 {\n  comptime foreach (var x of <1, 2>) {\n    var y = "
      "x;\n"
      "  }\n  comptime if (false) {\n    return 9;\n  }\n  return 3;\n}\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  node_t *out = pipeline_onion_run(env.sema, ast, "typecheck");
  ASSERT_NE(out, nullptr);
  EXPECT_EQ(pass_verify(7, out), PASS_VERIFY_OK); /* 无 comptime 残留 */
  delete_parser(&p); /* ast 已消耗、out 归 final arena */
  golden_env_destroy(&env);
}

/* ---- T3：普通 var 装饰器材质化 ---- */

/* func 值装饰器（模块级）：D1 折叠收窄（US202612190001）——材质化
   CALL 立即经 exec-1 求值整条链，VALUE 槽收窄为字面量。 */
TEST(PhaseADecoratorTest, RewritesValueWithFuncDecorator) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(
      &env,
      "func twice(n: i32): i32 { return n * 2; }\n[[twice]] var x = 21;\n",
      "func $f$1(n: i32): i32 {\n  return n * 2;\n}\n"
      "var x: i32 = 42i32;\n",
      "typecheck",
      /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* 非 func 值（编译期标记）：透传，树无变化（装饰器消费）。 */
TEST(PhaseADecoratorTest, PassesThroughMarkerValue) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env, "[[7]] var x = 1;\n", "var x: i32 = 1i32;\n", "typecheck");
  golden_env_destroy(&env);
}

/* 链式装饰器按源码序包装：[[d1]] [[d2]] v → d2(d1(v))；模块级逐轮
   折叠幂等，终值收窄为字面量（4i32 = (1+1)*2）。 */
TEST(PhaseADecoratorTest, ChainsDecoratorsInSourceOrder) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "func inc(n: i32): i32 { return n + 1; }\n"
              "func dbl(n: i32): i32 { return n * 2; }\n"
              "[[inc]] [[dbl]] var x = 1;\n",
              "func $f$1(n: i32): i32 {\n  return n + 1;\n}\n"
              "func $f$2(n: i32): i32 {\n  return n * 2;\n}\n"
              "var x: i32 = 4i32;\n",
              "typecheck",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* 局部 var 装饰器：函数体内同样材质化（exec-1 模块作用域可见）。 */
TEST(PhaseADecoratorTest, DecoratesLocalVar) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "func twice(n: i32): i32 { return n * 2; }\n"
              "func g(): i32 {\n  [[twice]] var x = 5;\n  return x;\n}\n",
              "func $f$1(n: i32): i32 {\n  return n * 2;\n}\n"
              "func $f$2(): i32 {\n  var x: i32 = $f$1(5);\n  return x;\n}\n",
              "typecheck",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* TDZ（= undefined）/无初值：不求值不包装，装饰器静默消费。 */
TEST(PhaseADecoratorTest, SkipsDecoratorOnTdzValue) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "[[missing]] var t: i32 = undefined;\n",
              "var t: i32 = undefined;\n",
              "typecheck");
  golden_env_destroy(&env);
}

/* 装饰器表达式求值失败（未声明名）：exec-1 diag 转发中止。 */
TEST(PhaseADecoratorTest, RejectsUndeclaredDecorator) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p = create_parser(a, "e.clux", "[[missing]] var x = 21;\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_onion_run(env.sema, ast, "typecheck"), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  EXPECT_NE(diag, nullptr);
  if (diag) {
    EXPECT_NE(strstr(string_get_data(diag), "missing"), nullptr);
    delete_string(&diag);
  }
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* ---- T4：泛型单态化物化 ---- */

/* 下标使用点物化：实例名 Box$i32 定义尾插（GENERICS 摘除、T 逐形参
   代换）、使用点折为实例名叶、被消费模板定义摘除；roundtrip 内建
   （lexer 允许 $ 作标识符后续字符）。 */
TEST(PhaseAGenericTest, MaterializesSubscriptUse) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(
      &env,
      "struct Box[T] { value: T; }\nvar b: Box[i32] = undefined;\n",
      "var b: Box$i32 = undefined;\nstruct Box$i32 {\n  value: i32;\n}\n",
      "typecheck");
  golden_env_destroy(&env);
}

/* 自引用模板：定义体内 Node[T] 经 self_instant 折为实例名叶
   （实参先逐形参代换再拼名）。 */
TEST(PhaseAGenericTest, MaterializesSelfRecursiveTemplate) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(
      &env,
      "struct Node[T] { next: *Node[T]; }\nvar n: Node[i32] = undefined;\n",
      "var n: Node$i32 = undefined;\nstruct Node$i32 {\n  next: "
      "*Node$i32;\n}\n",
      "typecheck");
  golden_env_destroy(&env);
}

/* 调用点推导（值形参类型标注 = 裸类型参数名）：实参经 exec-1 求值
   取类型名绑定 → 实例 id$i32 物化 + callee 叶折叠（实参保持）。
   调用点放函数体内（T5 起 typecheck 接线：模块级 var 初值的 CALL 属
   运行期求值形态，§8.15 编译期可知性校验拒收——同旧管道语义，故
   模块级裸调用形不得再作合法样例）。 */
TEST(PhaseAGenericTest, InfersAndMaterializesCall) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "func id[T](x: T): T { return x; }\n"
              "func main(): i32 { var r = id(1); return r; }\n",
              "func $f$1(): i32 {\n  var r: i32 = id$i32(1);\n  return r;\n}\n"
              "func id$i32(x: i32): i32 {\n  return x;\n}\n",
              "typecheck",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* 省略槽默认值：T = i32 从右省略，E[bool] 与显式 E[bool, i32] 折叠
   同一实例名 E$bool$i32。 */
TEST(PhaseAGenericTest, FoldsDefaultArgIntoSameInstance) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "struct E[T, U = i32] { a: T; b: U; }\n"
              "var d: E[bool] = undefined;\nvar e: E[bool, i32] = undefined;\n",
              "var d: E$bool$i32 = undefined;\nvar e: E$bool$i32 = undefined;\n"
              "struct E$bool$i32 {\n  a: bool;\n  b: i32;\n}\n",
              "typecheck");
  golden_env_destroy(&env);
}

/* 参数包（...Ts）：包吸收剩余实参逐个拼名，实例名 P$i32$bool$f64；
   物化体内 T 正常代换。 */
TEST(PhaseAGenericTest, MaterializesParameterPackArgs) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(
      &env,
      "struct P[T, ...Ts] { v: T; }\nvar p: P[i32, bool, f64] = undefined;\n",
      "var p: P$i32$bool$f64 = undefined;\n"
      "struct P$i32$bool$f64 {\n  v: i32;\n}\n",
      "typecheck");
  golden_env_destroy(&env);
}

/* 嵌套泛型收敛（不动点第二轮）：Wrap$i32 物化体内 Pair[T] 经形参
   代换显形为 Pair[i32]，下一轮收集登记 Pair$i32 再物化。 */
TEST(PhaseAGenericTest, ConvergesNestedGenericInSecondRound) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(
      &env,
      "struct Pair[T] { a: T; }\nstruct Wrap[T] { p: Pair[T]; }\n"
      "var w: Wrap[i32] = undefined;\n",
      "var w: Wrap$i32 = undefined;\nstruct Wrap$i32 {\n  p: Pair$i32;\n}\n"
      "struct Pair$i32 {\n  a: i32;\n}\n",
      "typecheck");
  golden_env_destroy(&env);
}

/* 无使用点模板：不物化不摘除（保留供复合实参运行期兜底）。 */
TEST(PhaseAGenericTest, KeepsUnusedTemplate) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "struct Unused[T] { v: T; }\nvar keep = 1;\n",
              "struct Unused[T] {\n  v: T;\n}\nvar keep: i32 = 1i32;\n",
              "typecheck");
  golden_env_destroy(&env);
}

/* 复合实参（W[*i32]）：非全名字形态不登记不物化，原样保留
   （运行期实例化兜底通道）。 */
TEST(PhaseAGenericTest, SkipsCompositeArgUse) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(
      &env,
      "struct Box[T] { value: T; }\nvar b: Box[*i32] = undefined;\n",
      "struct Box[T] {\n  value: T;\n}\nvar b: Box[*i32] = undefined;\n",
      "typecheck");
  golden_env_destroy(&env);
}

/* 物化产物 verify 直接过：无 comptime 残留 + 无未物化泛型使用点
   （T4 出口契约）；定义摘除后顶层语句数正确。 */
TEST(PhaseAGenericTest, VerifyContractAfterMaterialization) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p = create_parser(
      a,
      "g.clux",
      "struct Box[T] { value: T; }\nvar b: Box[i32] = undefined;\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  node_t *out = pipeline_onion_run(env.sema, ast, "typecheck");
  ASSERT_NE(out, nullptr);
  EXPECT_EQ(pass_verify(7, out), PASS_VERIFY_OK);
  EXPECT_EQ(program_node_get_stmt_count(out), 2u); /* var b + 实例 */
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* 超数实参：沿用旧管线文案 fail-fast。 */
TEST(PhaseAGenericErrorTest, RejectsTooManyTypeArgs) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p = create_parser(
      a, "e.clux", "struct B[T] { v: T; }\nvar q: B[i32, bool] = undefined;\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_onion_run(env.sema, ast, "typecheck"), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  EXPECT_NE(diag, nullptr);
  if (diag) {
    EXPECT_NE(strstr(string_get_data(diag), "expects 1 type arguments, got 2"),
              nullptr);
    delete_string(&diag);
  }
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* 缺参且无默认值：missing generic argument。 */
TEST(PhaseAGenericErrorTest, RejectsMissingGenericArg) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p = create_parser(
      a, "e.clux", "struct C[T, U] { v: T; }\nvar q: C[i32] = undefined;\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_onion_run(env.sema, ast, "typecheck"), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  EXPECT_NE(diag, nullptr);
  if (diag) {
    EXPECT_NE(strstr(string_get_data(diag), "missing generic argument 'U'"),
              nullptr);
    delete_string(&diag);
  }
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* 推导冲突：同参数两处实参类型不同报冲突。 */
TEST(PhaseAGenericErrorTest, RejectsConflictingInference) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p = create_parser(a,
                              "e.clux",
                              "func pick[T](x: T, y: T): T { return x; }\n"
                              "var r = pick(1, true);\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_onion_run(env.sema, ast, "typecheck"), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  EXPECT_NE(diag, nullptr);
  if (diag) {
    EXPECT_NE(strstr(string_get_data(diag), "conflicting argument types"),
              nullptr);
    delete_string(&diag);
  }
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* ---- ⑦ typecheck 诊断通道（T5：克隆后对固化树演算的值/表达式检查） ---- */

/* 函数体内未定义名：typecheck 名字解析报错（固化树上检查，诊断直达）。 */
TEST(PhaseACheck1Test, RejectsUndefinedNameInFuncBody) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p =
      create_parser(a, "e.clux", "func main(): void { var a = nope; }\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_onion_run(env.sema, ast, "typecheck"), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  EXPECT_NE(diag, nullptr);
  if (diag) {
    EXPECT_NE(strstr(string_get_data(diag), "undefined name"), nullptr);
    delete_string(&diag);
  }
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* 调用参数类型不匹配：check_call_value 签名交验报类型违约。 */
TEST(PhaseACheck1Test, RejectsCallArgumentTypeMismatch) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p = create_parser(
      a,
      "e.clux",
      "func f(n: i32): void { }\nfunc main(): void { f(true); }\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_onion_run(env.sema, ast, "typecheck"), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  EXPECT_NE(diag, nullptr);
  if (diag) {
    EXPECT_NE(strstr(string_get_data(diag), "requires type"), nullptr);
    delete_string(&diag);
  }
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* 调用参数个数不匹配：check_call_value 签名交验报元数违约。 */
TEST(PhaseACheck1Test, RejectsCallArityMismatch) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p = create_parser(
      a,
      "e.clux",
      "func f(a: i32): void { }\nfunc main(): void { f(1, 2); }\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_onion_run(env.sema, ast, "typecheck"), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  EXPECT_NE(diag, nullptr);
  if (diag) {
    EXPECT_NE(strstr(string_get_data(diag), "expects 1 argument"), nullptr);
    delete_string(&diag);
  }
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* §8.15 豁免边界：用户源码 CALL（真实 loc）作模块级 var 初值仍拒——
   synthetic CALL 放行不得放宽用户运行期求值形态。 */
TEST(PhaseACheck1Test, RejectsUserCallAsModuleVarInit) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p =
      create_parser(a, "e.clux", "func f(): i32 { return 1; }\nvar x = f();\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_onion_run(env.sema, ast, "typecheck"), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  EXPECT_NE(diag, nullptr);
  if (diag) {
    EXPECT_NE(strstr(string_get_data(diag), "compile-time constant"), nullptr);
    delete_string(&diag);
  }
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* §1.3 '$' 保留豁免边界：用户源码声明名含 '$' 仍报 reserved（synthetic
   loc 通道只豁免管线物化名 id$i32，不放宽用户命名空间）。 */
TEST(PhaseACheck1Test, RejectsUserDollarDeclarationName) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p = create_parser(a, "e.clux", "var id$x = 1;\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_onion_run(env.sema, ast, "typecheck"), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  EXPECT_NE(diag, nullptr);
  if (diag) {
    EXPECT_NE(strstr(string_get_data(diag), "reserved for compiler-generated"),
              nullptr);
    delete_string(&diag);
  }
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* ==================== #409 extends 成员迁移展开（delta-spec §5.16.3） ==================== */

/* §5.16.1 类扩展即编译期成员迁移：基类成员深克隆前插进子类声明头部，
   extends 槽清空——展开后树上无继承链信息；批 3 起 mount 解除 class
   黑盒（class 退化为 struct+方法），方法名叶照 struct 规则挂 $f$N
   （键 "C.m" 带类名限定，含 $f$N 的 golden 一律 roundtrip=false）。 */
TEST(PhaseAExtendsTest, MigratesFieldsInDeclarationOrder) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "class A {\n"
              "  x: i32;\n"
              "  pub y: str;\n"
              "}\n"
              "class B extends A {\n"
              "  z: i32;\n"
              "}\n",
              "class A {\n"
              "  x: i32;\n"
              "  pub y: str;\n"
              "  func $f$1(self: *out A, x: i32, y: str): void {\n"
              "    self.x = x;\n"
              "    self.y = y;\n"
              "  }\n"
              "  func $f$2(self: *out A, o: *A): void {\n"
              "    self.x = o.x;\n"
              "    self.y = o.y;\n"
              "  }\n"
              "  func $f$3(self: *A, o: *A): void {\n"
              "    self.x = o.x;\n"
              "    self.y = o.y;\n"
              "  }\n"
              "  func $f$4(self: *A): void {\n"
              "  }\n"
              "}\n"
              "class B {\n"
              "  x: i32;\n"
              "  pub y: str;\n"
              "  z: i32;\n"
              "  func $f$5(self: *out B, x: i32, y: str, z: i32): void {\n"
              "    self.x = x;\n"
              "    self.y = y;\n"
              "    self.z = z;\n"
              "  }\n"
              "  func $f$6(self: *out B, o: *B): void {\n"
              "    self.x = o.x;\n"
              "    self.y = o.y;\n"
              "    self.z = o.z;\n"
              "  }\n"
              "  func $f$7(self: *B, o: *B): void {\n"
              "    self.x = o.x;\n"
              "    self.y = o.y;\n"
              "    self.z = o.z;\n"
              "  }\n"
              "  func $f$8(self: *B): void {\n"
              "  }\n"
              "}\n",
              "typecheck",
              false);
  golden_env_destroy(&env);
}

/* 方法成员同样迁移；体内 return 字面量保持原样（字面量显式化仅
   STMT_VAR TYPE 槽回填）。批 3 起方法名挂 $f$N，用户方法在合成钩子
   之前（声明序），B 迁移的 m 与 A 的 m 键不同（"A.m"/"B.m"）id 各
   自独立。 */
TEST(PhaseAExtendsTest, MigratesMethodsIntoSubclass) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "class A {\n"
              "  pub func m(): i32 { return 1; }\n"
              "}\n"
              "class B extends A {\n"
              "  pub func own(): i32 { return 2; }\n"
              "}\n",
              "class A {\n"
              "  pub func $f$1(): i32 {\n"
              "    return 1;\n"
              "  }\n"
              "  func $f$2(self: *out A): void {\n"
              "  }\n"
              "  func $f$3(self: *out A, o: *A): void {\n"
              "  }\n"
              "  func $f$4(self: *A, o: *A): void {\n"
              "  }\n"
              "  func $f$5(self: *A): void {\n"
              "  }\n"
              "}\n"
              "class B {\n"
              "  pub func $f$6(): i32 {\n"
              "    return 1;\n"
              "  }\n"
              "  pub func $f$7(): i32 {\n"
              "    return 2;\n"
              "  }\n"
              "  func $f$8(self: *out B): void {\n"
              "  }\n"
              "  func $f$9(self: *out B, o: *B): void {\n"
              "  }\n"
              "  func $f$10(self: *B, o: *B): void {\n"
              "  }\n"
              "  func $f$11(self: *B): void {\n"
              "  }\n"
              "}\n",
              "typecheck",
              false);
  golden_env_destroy(&env);
}

/* §5.16.3 同名方法覆盖合法：基类副本跳过，子类后写者胜（签名/体
   均以子类版本为准，基类版本不残留）。 */
TEST(PhaseAExtendsTest, OverridesSameNameMethod) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "class A {\n"
              "  pub func m(): i32 { return 1; }\n"
              "}\n"
              "class B extends A {\n"
              "  pub func m(): str { return \"s\"; }\n"
              "}\n",
              "class A {\n"
              "  pub func $f$1(): i32 {\n"
              "    return 1;\n"
              "  }\n"
              "  func $f$2(self: *out A): void {\n"
              "  }\n"
              "  func $f$3(self: *out A, o: *A): void {\n"
              "  }\n"
              "  func $f$4(self: *A, o: *A): void {\n"
              "  }\n"
              "  func $f$5(self: *A): void {\n"
              "  }\n"
              "}\n"
              "class B {\n"
              "  pub func $f$6(): str {\n"
              "    return \"s\";\n"
              "  }\n"
              "  func $f$7(self: *out B): void {\n"
              "  }\n"
              "  func $f$8(self: *out B, o: *B): void {\n"
              "  }\n"
              "  func $f$9(self: *B, o: *B): void {\n"
              "  }\n"
              "  func $f$10(self: *B): void {\n"
              "  }\n"
              "}\n",
              "typecheck",
              false);
  golden_env_destroy(&env);
}

/* 2026-12-05 裁决：同名属性遮罩——子类同名不同类型属性对父类形成
   遮罩（类静态值重写语义），基类属性副本不入子类（后写者胜）。
   ②e 平铺（#421q）：属性解壳为模块级 C$x 前插宿主 class 之前，
   遮罩语义体现在平铺产品（B$x 独立于 A$x）而非类体成员。 */
TEST(PhaseAExtendsTest, ShadowsSameNameAttributeWithDifferentType) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "class A {\n"
              "  var x: i32 = 1;\n"
              "}\n"
              "class B extends A {\n"
              "  var x: str = \"s\";\n"
              "}\n",
              "var A$x: i32 = 1;\n"
              "class A {\n"
              "  func $f$1(self: *out A): void {\n"
              "  }\n"
              "  func $f$2(self: *out A, o: *A): void {\n"
              "  }\n"
              "  func $f$3(self: *A, o: *A): void {\n"
              "  }\n"
              "  func $f$4(self: *A): void {\n"
              "  }\n"
              "}\n"
              "var B$x: str = \"s\";\n"
              "class B {\n"
              "  func $f$5(self: *out B): void {\n"
              "  }\n"
              "  func $f$6(self: *out B, o: *B): void {\n"
              "  }\n"
              "  func $f$7(self: *B, o: *B): void {\n"
              "  }\n"
              "  func $f$8(self: *B): void {\n"
              "  }\n"
              "}\n",
              "typecheck",
              false);
  golden_env_destroy(&env);
}

/* extends 链先展开基类再整体克隆：C 收到 A、B 两层成员，按
   基类链序前插，自有成员殿后。 */
TEST(PhaseAExtendsTest, ExpandsExtendChainInOrder) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "class A { a: i32; }\n"
              "class B extends A { b: i32; }\n"
              "class C extends B { c: i32; }\n",
              "class A {\n"
              "  a: i32;\n"
              "  func $f$1(self: *out A, a: i32): void {\n"
              "    self.a = a;\n"
              "  }\n"
              "  func $f$2(self: *out A, o: *A): void {\n"
              "    self.a = o.a;\n"
              "  }\n"
              "  func $f$3(self: *A, o: *A): void {\n"
              "    self.a = o.a;\n"
              "  }\n"
              "  func $f$4(self: *A): void {\n"
              "  }\n"
              "}\n"
              "class B {\n"
              "  a: i32;\n"
              "  b: i32;\n"
              "  func $f$5(self: *out B, a: i32, b: i32): void {\n"
              "    self.a = a;\n"
              "    self.b = b;\n"
              "  }\n"
              "  func $f$6(self: *out B, o: *B): void {\n"
              "    self.a = o.a;\n"
              "    self.b = o.b;\n"
              "  }\n"
              "  func $f$7(self: *B, o: *B): void {\n"
              "    self.a = o.a;\n"
              "    self.b = o.b;\n"
              "  }\n"
              "  func $f$8(self: *B): void {\n"
              "  }\n"
              "}\n"
              "class C {\n"
              "  a: i32;\n"
              "  b: i32;\n"
              "  c: i32;\n"
              "  func $f$9(self: *out C, a: i32, b: i32, c: i32): void {\n"
              "    self.a = a;\n"
              "    self.b = b;\n"
              "    self.c = c;\n"
              "  }\n"
              "  func $f$10(self: *out C, o: *C): void {\n"
              "    self.a = o.a;\n"
              "    self.b = o.b;\n"
              "    self.c = o.c;\n"
              "  }\n"
              "  func $f$11(self: *C, o: *C): void {\n"
              "    self.a = o.a;\n"
              "    self.b = o.b;\n"
              "    self.c = o.c;\n"
              "  }\n"
              "  func $f$12(self: *C): void {\n"
              "  }\n"
              "}\n",
              "typecheck",
              false);
  golden_env_destroy(&env);
}

/* 后定义基类：声明名表一次预收集（§5.16.3 前向引用），lookup
   有体定义优先。 */
TEST(PhaseAExtendsTest, ResolvesForwardDefinedBase) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "class B extends A { z: i32; }\n"
              "class A { x: i32; }\n",
              "class B {\n"
              "  x: i32;\n"
              "  z: i32;\n"
              "  func $f$1(self: *out B, x: i32, z: i32): void {\n"
              "    self.x = x;\n"
              "    self.z = z;\n"
              "  }\n"
              "  func $f$2(self: *out B, o: *B): void {\n"
              "    self.x = o.x;\n"
              "    self.z = o.z;\n"
              "  }\n"
              "  func $f$3(self: *B, o: *B): void {\n"
              "    self.x = o.x;\n"
              "    self.z = o.z;\n"
              "  }\n"
              "  func $f$4(self: *B): void {\n"
              "  }\n"
              "}\n"
              "class A {\n"
              "  x: i32;\n"
              "  func $f$5(self: *out A, x: i32): void {\n"
              "    self.x = x;\n"
              "  }\n"
              "  func $f$6(self: *out A, o: *A): void {\n"
              "    self.x = o.x;\n"
              "  }\n"
              "  func $f$7(self: *A, o: *A): void {\n"
              "    self.x = o.x;\n"
              "  }\n"
              "  func $f$8(self: *A): void {\n"
              "  }\n"
              "}\n",
              "typecheck",
              false);
  golden_env_destroy(&env);
}

/* 无体声明壳不允许带 extends（2026-12-08 裁决）：class 声明只是占位
   协议，继承信息只属于定义——壳上 extends 是环/不完整类型的静默
   绕过通道，parser 在 ';' 收尾处直接拒绝。 */
TEST(PhaseAExtendsErrorTest, RejectsExtendsOnForwardDecl) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p =
      create_parser(a, "e.clux", "class B extends A;\nclass A { x: i32; }\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  vec_t *errors = parser_get_error(p);
  ASSERT_GE(vec_get_size(errors), 1u);
  EXPECT_STREQ(error_get_message((clux_error_t *)vec_get(errors, 0)),
               "extends clause is not allowed on a class declaration "
               "without a body");
  delete_node(&ast);
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* 深度上限（PA_EXTENDS_MAX_DEPTH=64）：子类先定义（继承序与定义序
   相反）驱动逐类渐进消化失效，展开一次性下探全链，70 类链在栈满处
   报错（静态栈环防御）。 */
TEST(PhaseAExtendsErrorTest, RejectsTooDeepChain) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  std::string src;
  for (int i = 69; i >= 0; i--) {
    src += "class K" + std::to_string(i);
    if (i > 0) {
      src += " extends K" + std::to_string(i - 1);
    }
    src += " { }\n";
  }
  parser_t *p = create_parser(a, "e.clux", src.c_str());
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(vec_get_size(parser_get_error(p)), 0u);
  EXPECT_EQ(pipeline_onion_run(env.sema, ast, "typecheck"), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  EXPECT_NE(diag, nullptr);
  if (diag) {
    EXPECT_NE(strstr(string_get_data(diag), "extends chain too deep"), nullptr);
    delete_string(&diag);
  }
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* ---- #409 诊断（错误路径：首条 diag 文本断言） ---- */

/* §5.16.3 同名字段 = 布局冲突（仅方法可覆盖）。 */
TEST(PhaseAExtendsErrorTest, RejectsDuplicateFieldName) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p = create_parser(
      a, "e.clux", "class A { x: i32; }\nclass B extends A { x: str; }\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_onion_run(env.sema, ast, "typecheck"), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  EXPECT_NE(diag, nullptr);
  if (diag) {
    EXPECT_NE(strstr(string_get_data(diag),
                     "only methods and attributes can be overridden"),
              nullptr);
    delete_string(&diag);
  }
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* 2026-12-05 裁决：同名字段 × 属性跨 kind 组合不构成遮罩（字段占
   实例布局，遮罩语义不成立）——仍报布局冲突。 */
TEST(PhaseAExtendsErrorTest, RejectsFieldNameClashWithAttribute) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p = create_parser(a,
                              "e.clux",
                              "class A { x: i32; }\n"
                              "class B extends A { var x: str = \"s\"; }\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_onion_run(env.sema, ast, "typecheck"), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  EXPECT_NE(diag, nullptr);
  if (diag) {
    EXPECT_NE(strstr(string_get_data(diag),
                     "only methods and attributes can be overridden"),
              nullptr);
    delete_string(&diag);
  }
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* 宾语身份：extends struct 拒绝（only class extends class）。 */
TEST(PhaseAExtendsErrorTest, RejectsExtendsStruct) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p = create_parser(
      a, "e.clux", "struct S { x: i32; }\nclass B extends S { }\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_onion_run(env.sema, ast, "typecheck"), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  EXPECT_NE(diag, nullptr);
  if (diag) {
    EXPECT_NE(
        strstr(string_get_data(diag), "only class extends class is allowed"),
        nullptr);
    delete_string(&diag);
  }
  delete_parser(&p);
  golden_env_destroy(&env);
}

TEST(PhaseAExtendsErrorTest, RejectsUnknownBase) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p = create_parser(a, "e.clux", "class B extends Missing { }\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_onion_run(env.sema, ast, "typecheck"), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  EXPECT_NE(diag, nullptr);
  if (diag) {
    EXPECT_NE(strstr(string_get_data(diag), "unknown base class"), nullptr);
    delete_string(&diag);
  }
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* 自环：class A extends A。 */
TEST(PhaseAExtendsErrorTest, RejectsSelfExtendCycle) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p = create_parser(a, "e.clux", "class A extends A { }\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_onion_run(env.sema, ast, "typecheck"), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  EXPECT_NE(diag, nullptr);
  if (diag) {
    EXPECT_NE(strstr(string_get_data(diag), "extends cycle detected"), nullptr);
    delete_string(&diag);
  }
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* 链环：A extends B + B extends A。 */
TEST(PhaseAExtendsErrorTest, RejectsMutualExtendCycle) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p = create_parser(
      a, "e.clux", "class A extends B { }\nclass B extends A { }\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_onion_run(env.sema, ast, "typecheck"), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  EXPECT_NE(diag, nullptr);
  if (diag) {
    EXPECT_NE(strstr(string_get_data(diag), "extends cycle detected"), nullptr);
    delete_string(&diag);
  }
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* 泛型派生类不参与展开（实例体另有通道，§5.16.2 修订）。 */
TEST(PhaseAExtendsErrorTest, RejectsGenericDerivedClass) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p =
      create_parser(a, "e.clux", "class A { }\nclass B[T] extends A { }\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_onion_run(env.sema, ast, "typecheck"), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  EXPECT_NE(diag, nullptr);
  if (diag) {
    EXPECT_NE(strstr(string_get_data(diag), "extends on generic class"),
              nullptr);
    delete_string(&diag);
  }
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* 泛型基类不可 extends（成员依赖形参，扁平迁移无意义）。 */
TEST(PhaseAExtendsErrorTest, RejectsGenericBaseClass) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p =
      create_parser(a, "e.clux", "class A[T] { }\nclass B extends A { }\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_onion_run(env.sema, ast, "typecheck"), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  EXPECT_NE(diag, nullptr);
  if (diag) {
    EXPECT_NE(strstr(string_get_data(diag), "extends on generic class"),
              nullptr);
    delete_string(&diag);
  }
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* 基类仅前向声明（无体）：迁移无来源可克隆，报错。 */
TEST(PhaseAExtendsErrorTest, RejectsBaseWithoutBody) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p = create_parser(a, "e.clux", "class B extends A { }\nclass A;\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_onion_run(env.sema, ast, "typecheck"), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  EXPECT_NE(diag, nullptr);
  if (diag) {
    EXPECT_NE(strstr(string_get_data(diag), "base class has no body"), nullptr);
    delete_string(&diag);
  }
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* extends 宾语必须是本模块简单名：带实参实例化形态拒收。 */
TEST(PhaseAExtendsErrorTest, RejectsNonSimpleNameBase) {
  golden_env_t env;
  golden_env_create(&env);
  allocator_t *a = env.a;
  parser_t *p = create_parser(
      a, "e.clux", "class A[T] { }\nclass B extends A[i32] { }\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_onion_run(env.sema, ast, "typecheck"), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  string_t *diag =
      clux_diag_to_string((clux_diag_t *)clux_context_get_diag(env.ctx, 0), a);
  EXPECT_NE(diag, nullptr);
  if (diag) {
    EXPECT_NE(strstr(string_get_data(diag), "simple class name"), nullptr);
    delete_string(&diag);
  }
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* ==================== #410 四钩子语义期默认合成（delta-spec §5.16.1 / delta-design §7-1） ==================== */

/* §5.16.1-3 无显式 __init__ 语义期合成默认构造：全字段按声明序作参数 +
   逐字段 self.f = f；copy/assign 缺省同体合成；全非 class 字段 dispose
   退化空体（优化在合成体源头折算，非运行期判型）。 */
TEST(PhaseAHookSynthTest, SynthesizesDefaultCtorAndCopyAssign) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "class C {\n"
              "  a: i32;\n"
              "  pub b: str;\n"
              "}\n",
              "class C {\n"
              "  a: i32;\n"
              "  pub b: str;\n"
              "  func $f$1(self: *out C, a: i32, b: str): void {\n"
              "    self.a = a;\n"
              "    self.b = b;\n"
              "  }\n"
              "  func $f$2(self: *out C, o: *C): void {\n"
              "    self.a = o.a;\n"
              "    self.b = o.b;\n"
              "  }\n"
              "  func $f$3(self: *C, o: *C): void {\n"
              "    self.a = o.a;\n"
              "    self.b = o.b;\n"
              "  }\n"
              "  func $f$4(self: *C): void {\n"
              "  }\n"
              "}\n",
              "typecheck",
              false);
  golden_env_destroy(&env);
}

/* §5.16.1-4 递归析构：class 值字段经其 __dispose__ 递归——Outer 合成体
   含 #dispose(self.inner)；非 class 字段（i32）不产生语句。 */
TEST(PhaseAHookSynthTest, DisposesClassValueFieldsRecursively) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "class Inner {\n"
              "  v: i32;\n"
              "}\n"
              "class Outer {\n"
              "  inner: Inner;\n"
              "  n: i32;\n"
              "}\n",
              "class Inner {\n"
              "  v: i32;\n"
              "  func $f$1(self: *out Inner, v: i32): void {\n"
              "    self.v = v;\n"
              "  }\n"
              "  func $f$2(self: *out Inner, o: *Inner): void {\n"
              "    self.v = o.v;\n"
              "  }\n"
              "  func $f$3(self: *Inner, o: *Inner): void {\n"
              "    self.v = o.v;\n"
              "  }\n"
              "  func $f$4(self: *Inner): void {\n"
              "  }\n"
              "}\n"
              "class Outer {\n"
              "  inner: Inner;\n"
              "  n: i32;\n"
              "  func $f$5(self: *out Outer, inner: Inner, n: i32): void {\n"
              "    $f$3(self.inner.&, inner.&);\n"
              "    self.n = n;\n"
              "  }\n"
              "  func $f$6(self: *out Outer, o: *Outer): void {\n"
              "    $f$3(self.inner.&, o.inner.&);\n"
              "    self.n = o.n;\n"
              "  }\n"
              "  func $f$7(self: *Outer, o: *Outer): void {\n"
              "    $f$3(self.inner.&, o.inner.&);\n"
              "    self.n = o.n;\n"
              "  }\n"
              "  func $f$8(self: *Outer): void {\n"
              "    #dispose(self.inner);\n"
              "  }\n"
              "}\n",
              "typecheck",
              false);
  golden_env_destroy(&env);
}

/* §5.16.1-5 显式定义覆盖：显式 __init_copy__ 存在时该合成体不生成，
   其余三钩子照常合成。 */
TEST(PhaseAHookSynthTest, ExplicitHookOverridesSynthesis) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "class C {\n"
              "  x: i32;\n"
              "  func __init_copy__(self: *out C, o: *C): void {\n"
              "  }\n"
              "}\n",
              "class C {\n"
              "  x: i32;\n"
              "  func $f$1(self: *out C, o: *C): void {\n"
              "  }\n"
              "  func $f$2(self: *out C, x: i32): void {\n"
              "    self.x = x;\n"
              "  }\n"
              "  func $f$3(self: *C, o: *C): void {\n"
              "    self.x = o.x;\n"
              "  }\n"
              "  func $f$4(self: *C): void {\n"
              "  }\n"
              "}\n",
              "typecheck",
              false);
  golden_env_destroy(&env);
}

/* ===== #421q ②e class 内部类型/属性平铺（C$T / C$x，前插宿主
   class 保 declare-before-use）。$ 合成名不可再解析（lexer $ 保留），
   本组用例 roundtrip=false。 ===== */

/* 内部类型 + 属性（含 pub→export 转换）解壳平铺为模块级声明，
   前插宿主 class 之前。 */
TEST(PhaseALiftTest, LiftsInnerTypeAndAttrBeforeHostClass) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "class C {\n"
              "  type Inner = i32;\n"
              "  var x: i32 = 1;\n"
              "  pub var y: i32 = 2;\n"
              "}\n",
              "type C$Inner = i32;\n"
              "var C$x: i32 = 1;\n"
              "export var C$y: i32 = 2;\n"
              "class C {\n"
              "  func $f$1(self: *out C): void {\n"
              "  }\n"
              "  func $f$2(self: *out C, o: *C): void {\n"
              "  }\n"
              "  func $f$3(self: *C, o: *C): void {\n"
              "  }\n"
              "  func $f$4(self: *C): void {\n"
              "  }\n"
              "}\n",
              "typecheck",
              false);
  golden_env_destroy(&env);
}

/* 限定形态引用改写（树上就地上）：类型位置 C.Inner → C$Inner；
   值位置 C.x / C::x → C$x。属性是类型命名空间全局值——模块级
   函数体内的限定访问同路命中。 */
TEST(PhaseALiftTest, RewritesQualifiedReferencesInPlace) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "class C {\n"
              "  type Inner = i32;\n"
              "  var x: i32 = 1;\n"
              "}\n"
              "func g(): void {\n"
              "  var a: C.Inner = 0;\n"
              "  var b: i32 = C.x;\n"
              "  var c: i32 = C::x;\n"
              "}\n",
              "type C$Inner = i32;\n"
              "var C$x: i32 = 1;\n"
              "class C {\n"
              "  func $f$2(self: *out C): void {\n"
              "  }\n"
              "  func $f$3(self: *out C, o: *C): void {\n"
              "  }\n"
              "  func $f$4(self: *C, o: *C): void {\n"
              "  }\n"
              "  func $f$5(self: *C): void {\n"
              "  }\n"
              "}\n"
              "func $f$1(): void {\n"
              "  var a: C$Inner = 0;\n"
              "  var b: i32 = C$x;\n"
              "  var c: i32 = C$x;\n"
              "}\n",
              "typecheck",
              false);
  golden_env_destroy(&env);
}

/* 防撞名回归：类内同名属性（重复声明交 check 层报错，语义期 不
   拒绝）第二个合成名经冲突域 mangled 为 C$x$1。 */
TEST(PhaseALiftTest, ManglesSecondSameNameAttrOnCollision) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "class C {\n"
              "  var x: i32 = 1;\n"
              "  var x: str = \"s\";\n"
              "}\n",
              "var C$x: i32 = 1;\n"
              "var C$x$1: str = \"s\";\n"
              "class C {\n"
              "  func $f$1(self: *out C): void {\n"
              "  }\n"
              "  func $f$2(self: *out C, o: *C): void {\n"
              "  }\n"
              "  func $f$3(self: *C, o: *C): void {\n"
              "  }\n"
              "  func $f$4(self: *C): void {\n"
              "  }\n"
              "}\n",
              "typecheck",
              false);
  golden_env_destroy(&env);
}

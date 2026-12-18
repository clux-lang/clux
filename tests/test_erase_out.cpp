/* E-0 擦除趟端到端单测（US202612080001 批E-0，delta-design §2.6）。
   验收形式化为"擦除同构"：带 OUT/#out 标注的源码与剥掉标注的对应
   plain 源码跑同一截断位（表位 16（T2.3-c 起 raii 拆三趟后移位），擦除趟出口），unparse 文本必须
   逐字节相同——标注只在检查期存活，产物与无标注版本同构（双通道
   合法性的形式化根基）。另覆盖：
   - 残留断言：擦除后产物不含 "#out"/"out " 前缀文本；
   - 契约谓词负例：含 out 前缀的树过 pass_verify(16)（T2.3-c 后表位）报 CONTRACT；
   - roundtrip：擦除后文本可再解析且幂等。
   所有权与 golden_pass 同协议：输入树被链消耗、产物归 final arena，
   本文件只持有 unparse 文本。 */
#include "sema_golden.h"

#include "sema/verify.h"
#include <string.h>
#include <gtest/gtest.h>

/* src → parse（零错误门禁）→ 管线截断至表位 16（T2.3-c 拆三趟后移位，含擦除趟）→
   unparse 文本（失败返 NULL，调用方 delete_string）。 */
static string_t *eo_run(golden_env_t *env, const char *src) {
  parser_t *p = create_parser(env->a, "erase.clux", src);
  EXPECT_NE(p, nullptr) << "src=" << src;
  if (!p) {
    return nullptr;
  }
  node_t *ast = parser_read_program(env->a, p);
  EXPECT_NE(ast, nullptr) << "src=" << src;
  if (ast) {
    EXPECT_EQ(vec_get_size(parser_get_error(p)), 0u) << "src=" << src;
  }
  delete_parser(&p);
  if (!ast) {
    return nullptr;
  }
  node_t *out = pipeline_onion_run(env->sema, ast, "erase_out");
  if (!out) {
    EXPECT_TRUE(clux_context_diag_has_error(env->ctx)) << "src=" << src;
    string_t *diag = clux_diag_to_string(
        (clux_diag_t *)clux_context_get_diag(env->ctx, 0), env->a);
    ADD_FAILURE() << "pipeline diag: " << (diag ? string_get_data(diag) : "?")
                  << "\nsrc=" << src;
    delete_string(&diag);
    return nullptr;
  }
  string_t *text = node_unparse(out, env->a, nullptr);
  EXPECT_NE(text, nullptr) << "src=" << src;
  return text;
}

/* 擦除同构主体：annotated 与 plain（手工剥掉 out 标注）两源码产物
   文本必须相同，且 annotated 产物不得残留 OUT/#out 标注文本。
   每个源码独立 env：out 签名降级等帧内状态按轮持久，同 env 双跑
   会用上一轮的降级签名交验本轮调用点（假失败）；unparse 文本归
   各自 allocator，故两 env 须存活到比较完成后才销毁。 */
static void eo_expect_isomorphic(const char *plain, const char *annotated) {
  golden_env_t plain_env, ann_env;
  golden_env_create(&plain_env);
  golden_env_create(&ann_env);
  string_t *want = eo_run(&plain_env, plain);
  ASSERT_NE(want, nullptr) << "plain=" << plain;
  string_t *got = eo_run(&ann_env, annotated);
  ASSERT_NE(got, nullptr) << "annotated=" << annotated;
  EXPECT_STREQ(string_get_data(got), string_get_data(want))
      << "annotated=" << annotated << "\nplain=" << plain;
  /* 残留断言：擦除后产物为零 OUT/零 #out（与 verify 契约互为镜像）。 */
  EXPECT_EQ(strstr(string_get_data(got), "#out"), nullptr)
      << "annotated=" << annotated;
  EXPECT_EQ(strstr(string_get_data(got), " out "), nullptr)
      << "annotated=" << annotated;
  EXPECT_EQ(strstr(string_get_data(got), "*out "), nullptr)
      << "annotated=" << annotated;
  delete_string(&got);
  delete_string(&want);
  golden_env_destroy(&ann_env);
  golden_env_destroy(&plain_env);
}

/* ---- 类型表达式 out 前缀剥除 ---- */

/* 义务通道唯一正身 *out T 的形参类型擦除（US202612150001 M1-2 后：
   out *T 形态已删除——R1；#out 轨已删除——R3，委托坍缩单通道 x.&）。
   h(o) 转传场景一并覆盖（转传即履行）。 */
TEST(EraseOutTest, ParamTypePrefixesErased) {
  eo_expect_isomorphic("func g(p: *i32): void {\n"
                       "  p.* = 1;\n"
                       "  return;\n"
                       "}\n"
                       "func h(o: *i32): void {\n"
                       "  g(o);\n"
                       "  return;\n"
                       "}\n",
                       "func g(p: *out i32): void {\n"
                       "  p.* = 1;\n"
                       "  return;\n"
                       "}\n"
                       "func h(o: *out i32): void {\n"
                       "  g(o);\n"
                       "  return;\n"
                       "}\n");
}

/* M2-4（规则 12/14）：出生锁定 const 变体 *out const T 的擦除契约。
   规则 2/14 裁定 const 是访问契约本体，擦除只授权剥 out——
   OUT(CONST(T))→CONST(T)，形参擦除为 *const i32（C 签名保留
   const int32_t *）。规则 12 出生写在 mount 层（表位 7，先于擦除）
   改写为 (p as *T).* = v（cast away const，cbe 机械渲 (*(<T> *)(p))=v，
   目标本体是调用方非 const 内存，非 UB）。双源逐字节同构对 mount
   合成的 birth-cast 形态不适用（unparse 对合成 as 节点不加括号，
   文本歧义属 unparse 括号缺陷另行立项），改单源断言：擦除后形参
   类型落 *const i32 + 出生写呈现 cast 包裹 + 零 out 残留。出生写
   行为语义由 test_sema_check.cpp OutParamConst* 四用例白盒覆盖。 */
TEST(EraseOutTest, OutConstParamErasedToConst) {
  golden_env_t env;
  golden_env_create(&env);
  string_t *got = eo_run(&env,
                         "func g(p: *out const i32): void {\n"
                         "  p.* = 1;\n"
                         "  return;\n"
                         "}\n");
  ASSERT_NE(got, nullptr);
  EXPECT_NE(strstr(string_get_data(got), "p: *const i32"), nullptr)
      << string_get_data(got);
  EXPECT_NE(strstr(string_get_data(got), "p as *i32.* = 1"), nullptr)
      << string_get_data(got);
  EXPECT_EQ(strstr(string_get_data(got), "#out"), nullptr);
  EXPECT_EQ(strstr(string_get_data(got), " out "), nullptr);
  EXPECT_EQ(strstr(string_get_data(got), "*out "), nullptr);
  delete_string(&got);
  golden_env_destroy(&env);
}

/* 值 TDZ 形态 out T 的函数体局部 var 声明擦除（首赋值=构造语义，
   两版本共用同款语句序列保证产物同构）。 */
TEST(EraseOutTest, LocalVarValueTypeErased) {
  eo_expect_isomorphic("func f(): void {\n"
                       "  var x: i32 = undefined;\n"
                       "  x = 1i32;\n"
                       "  return;\n"
                       "}\n",
                       "func f(): void {\n"
                       "  var x: out i32 = undefined;\n"
                       "  x = 1i32;\n"
                       "  return;\n"
                       "}\n");
}

/* 模块级 var r: *out i32 形态已随 US202612150001 M1-3 check-1 位置门禁
   拒绝（*out T 仅函数形参位合法；拒绝用例见 test_sema_check.cpp
   OutPtrModuleVarIsRejected）——本用例（12-08 旧稿正例）随裁决删除，
   擦除同构的合法覆盖由形参位/局部值位两用例维持。 */

/* #out(a) 内建已删除（US202612150001 R3）：委托坍缩单通道 x.&，
   f(#out(x)) → f(x.&) 的改写用例随 M1-2 parser 硬切清除，M2-1 按
   x.& 单通道 + 隐式 TDZ 改写门重建。 */

/* ---- 擦除后产物（经输出期）：out 函数擦除面 + plain roundtrip ---- */

/* 两段结构：
   A 段：带体 out 函数过全链 + 输出期，产物断言零 out/#out 残留、形参
   类型以 *i32 呈现（out 前缀在擦除趟剥除）。函数产物保留
   $closure$/$callee 协议名（消解归后续批次），不可再解析，故 out 面
   只做残留断言不做 roundtrip；
   B 段：plain 模块级源码（12-15 裁决后 *out 仅函数形参/局部值位合法，
   均在函数产物内）维持 roundtrip 机制覆盖：全链 + 输出 → 再解析
   零错误 → unparse 幂等。 */
TEST(EraseOutTest, ErasedOutputResidueAndPlainRoundTrips) {
  /* A 段：out 函数输出期擦除面。 */
  {
    golden_env_t env;
    golden_env_create(&env);
    parser_t *p = create_parser(env.a,
                                "rt.clux",
                                "export var s: i32 = 1;\n"
                                "export func g(p: *out i32): void {\n"
                                "  p.* = s;\n"
                                "  return;\n"
                                "}\n");
    ASSERT_NE(p, nullptr);
    node_t *ast = parser_read_program(env.a, p);
    ASSERT_NE(ast, nullptr);
    EXPECT_EQ(vec_get_size(parser_get_error(p)), 0u);
    delete_parser(&p);
    node_t *final = pipeline_run(env.sema, ast);
    ASSERT_NE(final, nullptr);
    program_t *program = pipeline_output(env.sema, final);
    ASSERT_NE(program, nullptr);
    node_t *decls = program_get_decls(program);
    ASSERT_NE(decls, nullptr);
    string_t *text = node_unparse(decls, env.a, nullptr);
    ASSERT_NE(text, nullptr);
    /* 零 out 残留：形参位 out 前缀剥除后以 *i32 呈现。 */
    EXPECT_EQ(strstr(string_get_data(text), "#out"), nullptr);
    EXPECT_EQ(strstr(string_get_data(text), " out "), nullptr);
    EXPECT_NE(strstr(string_get_data(text), "p: *i32"), nullptr)
        << "out param must surface as plain *i32 in erased output";
    delete_string(&text);
    delete_program(&program);
    golden_env_destroy(&env);
  }
  /* B 段：plain 模块级 roundtrip（机制覆盖，out 面与 roundtrip 解耦）。 */
  {
    golden_env_t env;
    golden_env_create(&env);
    parser_t *p = create_parser(env.a,
                                "rt.clux",
                                "var s: i32 = 1;\n"
                                "var t: *i32 = s.&;\n");
    ASSERT_NE(p, nullptr);
    node_t *ast = parser_read_program(env.a, p);
    ASSERT_NE(ast, nullptr);
    EXPECT_EQ(vec_get_size(parser_get_error(p)), 0u);
    delete_parser(&p);
    node_t *final = pipeline_run(env.sema, ast);
    ASSERT_NE(final, nullptr);
    program_t *program = pipeline_output(env.sema, final);
    ASSERT_NE(program, nullptr);
    node_t *decls = program_get_decls(program);
    ASSERT_NE(decls, nullptr);
    string_t *text = node_unparse(decls, env.a, nullptr);
    ASSERT_NE(text, nullptr);
    parser_t *rt_p = create_parser(env.a, "rt2.clux", string_get_data(text));
    ASSERT_NE(rt_p, nullptr);
    node_t *rt_ast = parser_read_program(env.a, rt_p);
    ASSERT_NE(rt_ast, nullptr) << "plain output must re-parse";
    EXPECT_EQ(vec_get_size(parser_get_error(rt_p)), 0u);
    string_t *rt_text = node_unparse(rt_ast, env.a, nullptr);
    ASSERT_NE(rt_text, nullptr);
    EXPECT_STREQ(string_get_data(rt_text), string_get_data(text));
    delete_string(&rt_text);
    delete_node(&rt_ast);
    delete_parser(&rt_p);
    delete_string(&text);
    delete_program(&program);
    golden_env_destroy(&env);
  }
}

/* ---- 泛型实例化 × out（validation §9.3）----

   泛型形参 *out T 物化用例（fill[i32](x.&, x) 传 *out T 形参）已随
   M1-2 清除：已初始化 x.& 的 *i32 传入 *out i32 依赖隐式 TDZ 改写门
   （M2-1 范围，M1-1 删四向表后该调用点暂被类型拒绝）。M2-1 落地后按
   x.& 单通道形态重建。泛型体内 out T 值局部的物化擦除仍有效（下例）。 */

/* 泛型体内 out T 值局部：实例化后代换为 out i32 局部 TDZ 声明，
   首赋值消费后擦除为 i32——与 plain T 版同构。 */
TEST(EraseOutTest, GenericLocalOutValueMaterializesErased) {
  eo_expect_isomorphic("func zero[T](v: T): T {\n"
                       "  var y: T = undefined;\n"
                       "  y = v;\n"
                       "  return y;\n"
                       "}\n"
                       "func main(): void {\n"
                       "  var r: i32 = zero(1);\n"
                       "  return;\n"
                       "}\n",
                       "func zero[T](v: T): T {\n"
                       "  var y: out T = undefined;\n"
                       "  y = v;\n"
                       "  return y;\n"
                       "}\n"
                       "func main(): void {\n"
                       "  var r: i32 = zero(1);\n"
                       "  return;\n"
                       "}\n");
}

/* ---- verify 契约谓词：擦除趟出口零残留（负例） ---- */

/* 含 out 前缀的解析树过 pass_verify(16) 报 CONTRACT——残留扫描是
   pass 边界契约（runner 快速失败），正例由管线内逐 pass 校验覆盖。 */
TEST(EraseOutTest, VerifyRejectsOutResidue) {
  allocator_t *a = create_allocator(malloc, free);
  parser_t *p = create_parser(a, "vt.clux", "var x: out i32 = undefined;\n");
  ASSERT_NE(p, nullptr);
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  node_t *plain = nullptr;
  {
    parser_t *p2 = create_parser(a, "vp.clux", "var x: i32 = undefined;\n");
    ASSERT_NE(p2, nullptr);
    plain = parser_read_program(a, p2);
    ASSERT_NE(plain, nullptr);
    delete_parser(&p2);
  }
  EXPECT_EQ(pass_verify(16, plain), PASS_VERIFY_OK);
  EXPECT_EQ(pass_verify(16, ast), PASS_VERIFY_CONTRACT);
  delete_node(&plain);
  delete_node(&ast);
  delete_parser(&p);
  delete_allocator(&a);
}

/* ---- M3-1 死析构剪除（US202612150001 规则 13，spec F-13） ----
   层序：hoist(14) 块尾插入 dispose → flowcheck(15) 判别目标全路径
   从未初始化（!assigned && !ever）记入 dead 表 → erase_out(16) 克隆
   STMT_BLOCK 时剪除对应 STMT_EXPR。三用例经 eo_run 截断至擦除趟出口，
   以产物中合成析构调用的有无固化验收①②与 maybe-assigned 语义。 */

/* 带 __init__ 钩子的 class 非平凡（钩子存在即非平凡），hoist 会对块内
   局部插块尾 dispose——三用例共用的最小非平凡宿主。 */
#define EO_DEAD_DISPOSE_HOST                                                   \
  "class D {\n"                                                                \
  "  v: i32;\n"                                                                \
  "  func __dispose__(self: *D): void {\n"                                     \
  "    self.v = 999;\n"                                                        \
  "    return;\n"                                                              \
  "  }\n"                                                                      \
  "  func __init__(self: *out D): void {\n"                                    \
  "    self.v = 1;\n"                                                          \
  "    return;\n"                                                              \
  "  }\n"                                                                      \
  "}\n"

/* 验收①：`var x: D = undefined;` 全路径从未赋值离场 → 析构跳过。
   修复前双重缺口在此可观察：逃逸门误报（pipeline 带错早退，eo_run
   ADD_FAILURE）与死析构残留（产物含合成调用）；修复后零诊断且产物
   零合成析构调用。 */
TEST(EraseOutTest, DeadDisposeOfNeverAssignedIsPruned) {
  golden_env_t env;
  golden_env_create(&env);
  string_t *got = eo_run(&env,
                         EO_DEAD_DISPOSE_HOST "func f(): void {\n"
                                              "  var x: D = undefined;\n"
                                              "  return;\n"
                                              "}\n");
  ASSERT_NE(got, nullptr);
  /* 剪除断言按调用形（实参 x.&）而非裸 "$dispose$"：N5 合成的
     $dispose$D 包装定义挂在函数体外层不随剪除，裸子串恒命中。 */
  EXPECT_EQ(strstr(string_get_data(got), "$dispose$D(x.&"), nullptr)
      << string_get_data(got);
  delete_string(&got);
  golden_env_destroy(&env);
}

/* 验收②：完全初始化变量离场 → 析构执行（产物含合成析构调用；
   C 产物中即 $dispose$ 调用，CLI 黑盒冒烟已另行核实）。 */
TEST(EraseOutTest, InitializedVarKeepsDispose) {
  golden_env_t env;
  golden_env_create(&env);
  string_t *got = eo_run(&env,
                         EO_DEAD_DISPOSE_HOST "func f(): void {\n"
                                              "  var x: D = undefined;\n"
                                              "  x = .D{};\n"
                                              "  return;\n"
                                              "}\n");
  ASSERT_NE(got, nullptr);
  EXPECT_NE(strstr(string_get_data(got), "$dispose$D(x.&"), nullptr)
      << string_get_data(got);
  delete_string(&got);
  golden_env_destroy(&env);
}

/* maybe-assigned（分支赋值，离场点 assigned=0 但 ever=1）→ 保留 dispose
   （drop 留口政策：任一路径赋过即析构，跳过分支的运行期风险由语言
   文档化；与验收①的 never-assigned 分野固化 ever 单调位语义）。 */
TEST(EraseOutTest, BranchAssignedVarKeepsDispose) {
  golden_env_t env;
  golden_env_create(&env);
  string_t *got = eo_run(&env,
                         EO_DEAD_DISPOSE_HOST "func f(c: i32): void {\n"
                                              "  var x: D = undefined;\n"
                                              "  if (c > 0) {\n"
                                              "    x = .D{};\n"
                                              "  }\n"
                                              "  return;\n"
                                              "}\n");
  ASSERT_NE(got, nullptr);
  EXPECT_NE(strstr(string_get_data(got), "$dispose$D(x.&"), nullptr)
      << string_get_data(got);
  delete_string(&got);
  golden_env_destroy(&env);
}

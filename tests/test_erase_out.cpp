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

/* ---- 类型表达式 out 前缀剥除：三形态编码全覆盖 ---- */

/* 整体通道 *out T 与义务通道 out *T 的形参类型擦除。义务通道 h(o)
   转传场景一并覆盖（out *T 基为 PTR 吸收路径的源侧形态）。 */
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
                       "func h(o: out *i32): void {\n"
                       "  g(o);\n"
                       "  return;\n"
                       "}\n");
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

/* 模块级 var 初始化器类型位置擦除：*out T 地址常量初始化。 */
TEST(EraseOutTest, ModuleVarPtrOutErased) {
  eo_expect_isomorphic("var s: i32 = 1;\n"
                       "var r: *i32 = s.&;\n",
                       "var s: i32 = 1;\n"
                       "var r: *out i32 = s.&;\n");
}

/* ---- #out(a) 内建改写回 a.&：双通道合法性验收 ---- */

/* 擦除同构断言核心用例：f(#out(x)) 与 f(x.&) 两通道源码产物文本
   相同（§5.17 八用例之用例1/2 的合并验收）。 */
TEST(EraseOutTest, BuiltinCallRewrittenToAddressof) {
  eo_expect_isomorphic("func g(p: *out i32): void {\n"
                       "  p.* = 1;\n"
                       "  return;\n"
                       "}\n"
                       "func f(): void {\n"
                       "  var x: i32 = undefined;\n"
                       "  g(x.&);\n"
                       "  return;\n"
                       "}\n",
                       "func g(p: *out i32): void {\n"
                       "  p.* = 1;\n"
                       "  return;\n"
                       "}\n"
                       "func f(): void {\n"
                       "  var x: i32 = undefined;\n"
                       "  g(#out(x));\n"
                       "  return;\n"
                       "}\n");
}

/* ---- 擦除后产物 roundtrip（经输出期，$f 消解后可再解析） ---- */

/* 表位 16 截断树仍是输出前形态（$closure$ 协议名未消解），roundtrip
   须走完整链：管线全表（含擦除趟）→ pipeline_output → decls unparse
   → 再解析幂等。函数经 closure 退化后产物保留 $closure$/$callee 协议名
   （消解归后续批次），故 roundtrip 取模块级 var 源码。 */
TEST(EraseOutTest, ErasedOutputRoundTrips) {
  golden_env_t env;
  golden_env_create(&env);
  parser_t *p = create_parser(env.a,
                              "rt.clux",
                              "var s: i32 = 1;\n"
                              "var r: *out i32 = s.&;\n");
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
  EXPECT_EQ(strstr(string_get_data(text), "#out"), nullptr);
  parser_t *rt_p = create_parser(env.a, "rt2.clux", string_get_data(text));
  ASSERT_NE(rt_p, nullptr);
  node_t *rt_ast = parser_read_program(env.a, rt_p);
  ASSERT_NE(rt_ast, nullptr) << "erased output must re-parse";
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

/* ---- 泛型实例化 × out：OUT 走类型重放器零改动透传（validation §9.3） ---- */

/* 泛型形参 *out T 物化：显式下标实例化 fill[i32] 绑定 T=i32 后实例体
   签名携带 *out i32（T 代换进 OUT 包装——类型重放器透传），履行后过
   擦除趟剥前缀——与 plain *T 版实例产物同构。已初始化 x.& 传 *out T
   走重写门（收已初始化变量）。 */
TEST(EraseOutTest, GenericParamOutTypeMaterializesErased) {
  eo_expect_isomorphic("func fill[T](p: *T, v: T): void {\n"
                       "  p.* = v;\n"
                       "  return;\n"
                       "}\n"
                       "func main(): void {\n"
                       "  var x: i32 = 1;\n"
                       "  fill[i32](x.&, x);\n"
                       "  return;\n"
                       "}\n",
                       "func fill[T](p: *out T, v: T): void {\n"
                       "  p.* = v;\n"
                       "  return;\n"
                       "}\n"
                       "func main(): void {\n"
                       "  var x: i32 = 1;\n"
                       "  fill[i32](x.&, x);\n"
                       "  return;\n"
                       "}\n");
}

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

/* classdown 趟端到端单测（#547 class 纯化单批）。验收形式：
   ①壳同构——class 源码与等价 struct 源码跑同一截断位（表位 17
   classdown 出口），class 声明语句转写后的 unparse 文本与 struct
   版逐字节相同（STMT_CLASS 逐槽重建为 STMT_STRUCT，class 至此退化为
   纯 sema 侧概念）；②残留断言——产物整树文本零 "class" 残留；③
   verify 契约负例——含 class kind 的解析树过 pass_verify(17) 报
   CONTRACT；④roundtrip——全链产物的 struct 声明子文本可再解析幂等
   （整树含 $f$N 提升钩子，$ 保留字不可再解析，故取 decl 子树）。
   防御面（cd_body 残留非 FIELD / extends 残留 / 裸 EXPR_CLASS_DECL）
   为管线违约 internal error，黑盒源码不可达，由实现内诊断与
   verify 残留扫描守护。
   所有权与 golden_pass 同协议：输入树被链消耗、产物归 final arena，
   本文件只持有 unparse 文本。 */
#include "sema_golden.h"

#include "sema/verify.h"
#include <string.h>
#include <gtest/gtest.h>

/* src → parse（零错误门禁）→ 截断至表位 17 classdown → unparse
   （失败返 NULL，调用方 delete_string）。decl_out 非空时同步产出
   产物程序首语句（类型声明本体）的 unparse 文本。 */
static string_t *
cd_run(golden_env_t *env, const char *src, string_t **decl_out) {
  parser_t *p = create_parser(env->a, "classdown.clux", src);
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
  node_t *out = pipeline_onion_run(env->sema, ast, "classdown");
  if (!out) {
    EXPECT_TRUE(clux_context_diag_has_error(env->ctx)) << "src=" << src;
    string_t *diag = clux_diag_to_string(
        (clux_diag_t *)clux_context_get_diag(env->ctx, 0), env->a);
    ADD_FAILURE() << "pipeline diag: " << (diag ? string_get_data(diag) : "?")
                  << "\nsrc=" << src;
    delete_string(&diag);
    return nullptr;
  }
  if (decl_out) {
    node_t *decl = (node_t *)vec_get(node_get_children(out), 0);
    EXPECT_NE(decl, nullptr) << "src=" << src;
    if (!decl) {
      return nullptr;
    }
    *decl_out = node_unparse(decl, env->a, nullptr);
    EXPECT_NE(*decl_out, nullptr) << "src=" << src;
  }
  string_t *text = node_unparse(out, env->a, nullptr);
  EXPECT_NE(text, nullptr) << "src=" << src;
  return text;
}

/* 壳同构主体：class 与等价 struct 两源码的声明语句产物文本必须相同，
   且 class 整树产物不得残留 class 文本。整树文本不作同构比较——
   classhook 合成钩子经 N4 提升为 $f$N 模块级函数，class 版整树
   携带钩子而 struct 版没有（同构性在声明壳层面验收）。
   每个源码独立 env：$f$N 取号按轮持久，同 env 双跑会串号。
   unparse 文本归各自 allocator，两 env 须存活到比较完成后销毁。 */
static void cd_expect_isomorphic(const char *plain, const char *cls) {
  golden_env_t plain_env, ann_env;
  golden_env_create(&plain_env);
  golden_env_create(&ann_env);
  string_t *want_decl = nullptr;
  string_t *got_decl = nullptr;
  string_t *got = cd_run(&ann_env, cls, &got_decl);
  ASSERT_NE(got, nullptr) << "class=" << cls;
  ASSERT_NE(got_decl, nullptr) << "class=" << cls;
  string_t *want = cd_run(&plain_env, plain, &want_decl);
  ASSERT_NE(want, nullptr) << "plain=" << plain;
  ASSERT_NE(want_decl, nullptr) << "plain=" << plain;
  EXPECT_STREQ(string_get_data(got_decl), string_get_data(want_decl))
      << "class=" << cls << "\nplain=" << plain;
  /* 残留断言：classdown 出口产物零 class 文本（与 verify 契约互为镜像）。 */
  EXPECT_EQ(strstr(string_get_data(got), "class"), nullptr) << "class=" << cls;
  /* 壳前缀断言：转写产物声明以 "struct" 开头（KEYWORD 合成叶）。 */
  EXPECT_EQ(strstr(string_get_data(got_decl), "struct"),
            string_get_data(got_decl))
      << "class=" << cls;
  delete_string(&got_decl);
  delete_string(&want_decl);
  delete_string(&got);
  delete_string(&want);
  golden_env_destroy(&ann_env);
  golden_env_destroy(&plain_env);
}

/* ---- 壳同构：字段型 class → struct ---- */

/* 单字段 class：转写后声明壳与 plain struct 逐字节相同。classhook
   合成钩子已由 N4 提升出体（cd_body 契约：体仅 FIELD 存活）。 */
TEST(ClassdownTest, FieldClassRewrittenToStruct) {
  cd_expect_isomorphic("struct S {\n"
                       "  v: bool;\n"
                       "}\n",
                       "class S {\n"
                       "  v: bool;\n"
                       "}\n");
}

/* 泛型 class 模板原式照转（GENERICS 槽递归克隆）用例暂缺：泛型
   class 全链未支持（挂起，check 期报 use of undeclared identifier
   'T'），待泛型补齐后补转写专项；cd_erase 的 GENERICS 递归路径由
   非泛型用例的逐槽纯克隆间接覆盖。 */

/* ---- verify 契约谓词：classdown 出口零残留（负例） ---- */

/* 含 class kind 的解析树过 pass_verify(17) 报 CONTRACT——残留扫描是
   pass 边界契约（STMT_CLASS/EXPR_CLASS_DECL/CLASS_MEMBERS/
   CLASS_MEMBER 四 kind 均不得存活），正例由管线内逐 pass 校验覆盖。 */
TEST(ClassdownTest, VerifyRejectsClassResidue) {
  allocator_t *a = create_allocator(malloc, free);
  parser_t *p = create_parser(a, "vt.clux", "class S {\n  v: i32;\n}\n");
  ASSERT_NE(p, nullptr);
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  node_t *plain = nullptr;
  {
    parser_t *p2 = create_parser(a, "vp.clux", "struct S {\n  v: i32;\n}\n");
    ASSERT_NE(p2, nullptr);
    plain = parser_read_program(a, p2);
    ASSERT_NE(plain, nullptr);
    delete_parser(&p2);
  }
  EXPECT_EQ(pass_verify(17, plain), PASS_VERIFY_OK);
  EXPECT_EQ(pass_verify(17, ast), PASS_VERIFY_CONTRACT);
  delete_node(&plain);
  delete_node(&ast);
  delete_parser(&p);
  delete_allocator(&a);
}

/* ---- 全链产物的声明壳 roundtrip ---- */

/* pipeline_run 全表（含 classdown）→ pipeline_output → decls 首语句
   unparse → 再解析幂等。整树含 $f$N 提升钩子（lexer $ 保留字不可再
   解析），roundtrip 取声明子文本；整树另作零 class 残留断言。 */
TEST(ClassdownTest, RewrittenStructDeclRoundTrips) {
  golden_env_t env;
  golden_env_create(&env);
  parser_t *p = create_parser(env.a, "rt.clux", "class S {\n  v: bool;\n}\n");
  ASSERT_NE(p, nullptr);
  node_t *ast = parser_read_program(env.a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(vec_get_size(parser_get_error(p)), 0u);
  delete_parser(&p);
  node_t *final = pipeline_run(env.sema, ast);
  ASSERT_NE(final, nullptr);
  EXPECT_FALSE(sema_has_error(env.sema));
  program_t *program = pipeline_output(env.sema, final);
  ASSERT_NE(program, nullptr);
  node_t *decls = program_get_decls(program);
  ASSERT_NE(decls, nullptr);
  string_t *whole = node_unparse(decls, env.a, nullptr);
  ASSERT_NE(whole, nullptr);
  /* 整树产物零 class 残留（cbe 消费面零 class 可见）。 */
  EXPECT_EQ(strstr(string_get_data(whole), "class"), nullptr);
  node_t *decl = (node_t *)vec_get(node_get_children(decls), 0);
  ASSERT_NE(decl, nullptr);
  EXPECT_EQ(node_get_kind(decl), CLUX_NODE_STMT_STRUCT);
  string_t *text = node_unparse(decl, env.a, nullptr);
  ASSERT_NE(text, nullptr);
  parser_t *rt_p = create_parser(env.a, "rt2.clux", string_get_data(text));
  ASSERT_NE(rt_p, nullptr);
  node_t *rt_ast = parser_read_program(env.a, rt_p);
  ASSERT_NE(rt_ast, nullptr) << "rewritten decl must re-parse";
  EXPECT_EQ(vec_get_size(parser_get_error(rt_p)), 0u);
  string_t *rt_text = node_unparse(rt_ast, env.a, nullptr);
  ASSERT_NE(rt_text, nullptr);
  EXPECT_STREQ(string_get_data(rt_text), string_get_data(text));
  delete_string(&rt_text);
  delete_node(&rt_ast);
  delete_parser(&rt_p);
  delete_string(&text);
  delete_string(&whole);
  delete_program(&program);
  golden_env_destroy(&env);
}

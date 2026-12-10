/* 不动点表 + 语义期 收尾挂载器单测（US202611280001 T7a，delta-design
   2.11 / delta-spec 5.15）。覆盖：
   - 表直测：具名类型原名即 id、无名类型 $t$N 序号、同对象指针幂等、
     同键同 id、find/set_display/display、未命中路径；
   - 挂载面 golden：函数定义名挂 $f$N、callee 命中改写 / 变量遮蔽不改
     写、嵌套函数、无体前向声明壳不挂载、var TYPE 槽回填显式化（布尔
     →bool、带后缀数值取后缀、无后缀整数补 i32、显式类型 var 不动）；
   - 幂等回归：同 env 两次 run 同键同 id 同 expect；
   - verify 出口契约：字面量初值 var 缺 TYPE 槽即拒收。
   golden 文本→文本断言走 sema_golden.h（EXPECT_STREC 精确纪律）。 */
#include "sema_golden.h"

#include "engine/interface.h"
#include "engine/type.h"
#include "sema/fixpoint.h"
#include "sema/sema.h"
#include "sema/verify.h"
#include <gtest/gtest.h>

/* ---- 表直测（不经过管线，create_clux_type 造类型对象） ---- */

TEST(FixpointTableTest, NamedTypeUsesNameAsId) {
  golden_env_t env;
  golden_env_create(&env);
  clux_type_t *i32 =
      create_clux_type(env.a, CLUX_TYPE_I32, "i32", 4, 4, nullptr);
  ASSERT_NE(i32, nullptr);
  clux_type_t *box =
      create_clux_type(env.a, CLUX_TYPE_STRUCT, "Box", 8, 8, nullptr);
  ASSERT_NE(box, nullptr);

  sema_fixpoint_t *fp = sema_get_fixpoint(env.sema);
  ASSERT_NE(fp, nullptr);

  EXPECT_STREQ(sema_fixpoint_type_id(fp, i32), "i32");
  EXPECT_STREQ(sema_fixpoint_type_id(fp, box), "Box");
  /* 同对象指针幂等：再取恒同串；find 按 id 命中。 */
  EXPECT_STREQ(sema_fixpoint_type_id(fp, i32), "i32");
  sema_fixpoint_type_t *ent = sema_fixpoint_find_type(fp, "i32");
  ASSERT_NE(ent, nullptr);
  EXPECT_EQ(ent->type, i32);
  EXPECT_EQ(sema_fixpoint_find_type(fp, "nope"), nullptr);

  /* 手工类型对象测试内回收（fixpoint 表只存指针，销毁不解引用）。 */
  delete_clux_type(&i32);
  delete_clux_type(&box);
  golden_env_destroy(&env);
}

/* 深块同名按序定夺（lift 通道，delta-spec 5.12.1 规则 2）：同 id 多条目
   时 set_display 只命中首个，set_type_display_nth 按表序第 nth 次出现
   定夺；越界/未命中返回 -1 不动表。 */
TEST(FixpointTableTest, SetTypeDisplayNthDisambiguates) {
  golden_env_t env;
  golden_env_create(&env);
  clux_type_t *s1 =
      create_clux_type(env.a, CLUX_TYPE_STRUCT, "S", 8, 8, nullptr);
  clux_type_t *s2 =
      create_clux_type(env.a, CLUX_TYPE_STRUCT, "S", 8, 8, nullptr);
  ASSERT_NE(s1, nullptr);
  ASSERT_NE(s2, nullptr);
  /* 两对象两登记：同 id "S" 两条目，表序 = 登记序。 */
  sema_fixpoint_t *fp = sema_get_fixpoint(env.sema);
  ASSERT_NE(fp, nullptr);
  EXPECT_STREQ(sema_fixpoint_type_id(fp, s1), "S");
  EXPECT_STREQ(sema_fixpoint_type_id(fp, s2), "S");
  sema_fixpoint_type_t *first[2] = {nullptr, nullptr};
  size_t count = 0;
  for (size_t idx = 0; idx < vec_get_size(fp->types) && count < 2; idx++) {
    sema_fixpoint_type_t *entry =
        (sema_fixpoint_type_t *)vec_get(fp->types, idx);
    if (entry && strcmp(entry->id, "S") == 0) {
      first[count++] = entry;
    }
  }
  ASSERT_EQ(count, 2u);
  /* 按序定夺：nth=0 命中首个，nth=1 命中第二个，find 恒首个。 */
  EXPECT_EQ(sema_fixpoint_set_type_display_nth(fp, "S", 0, "S$1"), 0);
  EXPECT_EQ(sema_fixpoint_set_type_display_nth(fp, "S", 1, "S$2"), 0);
  EXPECT_STREQ(first[0]->display, "S$1");
  EXPECT_STREQ(first[1]->display, "S$2");
  sema_fixpoint_type_t *found = sema_fixpoint_find_type(fp, "S");
  ASSERT_NE(found, nullptr);
  EXPECT_STREQ(found->display, "S$1");
  /* 越界 nth / 未命中 id 返回 -1 不动表。 */
  EXPECT_EQ(sema_fixpoint_set_type_display_nth(fp, "S", 2, "S$3"), -1);
  EXPECT_EQ(sema_fixpoint_set_type_display_nth(fp, "nope", 0, "X"), -1);
  EXPECT_STREQ(first[1]->display, "S$2");

  delete_clux_type(&s1);
  delete_clux_type(&s2);
  golden_env_destroy(&env);
}

TEST(FixpointTableTest, UnnamedTypeTakesSequenceId) {
  golden_env_t env;
  golden_env_create(&env);
  /* create_clux_type 对 name 无 NULL 防护（strlen 拷贝持有）——"无名"
     语义经空串名构造，fixpoint 的 name&&name[0] 判空走 $t$N 兜底。 */
  clux_type_t *t1 =
      create_clux_type(env.a, CLUX_TYPE_STRUCT, "", 8, 8, nullptr);
  clux_type_t *t2 = create_clux_type(env.a, CLUX_TYPE_PTR, "", 8, 8, nullptr);
  ASSERT_NE(t1, nullptr);
  ASSERT_NE(t2, nullptr);

  sema_fixpoint_t *fp = sema_get_fixpoint(env.sema);
  ASSERT_NE(fp, nullptr);

  EXPECT_STREQ(sema_fixpoint_type_id(fp, t1), "$t$1");
  EXPECT_STREQ(sema_fixpoint_type_id(fp, t2), "$t$2");
  /* 幂等：同对象回到同号。 */
  EXPECT_STREQ(sema_fixpoint_type_id(fp, t1), "$t$1");

  /* 手工类型对象测试内回收（同上：表存裸指针，销毁不解引用）。 */
  delete_clux_type(&t1);
  delete_clux_type(&t2);
  golden_env_destroy(&env);
}

TEST(FixpointTableTest, FuncKeyStableAndFindDisplay) {
  golden_env_t env;
  golden_env_create(&env);
  sema_fixpoint_t *fp = sema_get_fixpoint(env.sema);
  ASSERT_NE(fp, nullptr);

  EXPECT_STREQ(sema_fixpoint_func_id(fp, "f"), "$f$1");
  EXPECT_STREQ(sema_fixpoint_func_id(fp, "g"), "$f$2");
  /* 同键恒同 id——幂等回归锚点。 */
  EXPECT_STREQ(sema_fixpoint_func_id(fp, "f"), "$f$1");

  /* find 命中/未命中。 */
  sema_fixpoint_func_t *ent = sema_fixpoint_find_func(fp, "$f$1");
  ASSERT_NE(ent, nullptr);
  EXPECT_STREQ(ent->key, "f");
  EXPECT_EQ(sema_fixpoint_find_func(fp, "$f$9"), nullptr);

  /* display：未定夺 NULL，set 后可查，覆盖旧值。 */
  EXPECT_EQ(sema_fixpoint_display(fp, "$f$1"), nullptr);
  EXPECT_EQ(sema_fixpoint_set_display(fp, "$f$1", "f"), 0);
  EXPECT_STREQ(sema_fixpoint_display(fp, "$f$1"), "f");
  EXPECT_EQ(sema_fixpoint_set_display(fp, "$f$1", "f$hoist$0"), 0);
  EXPECT_STREQ(sema_fixpoint_display(fp, "$f$1"), "f$hoist$0");
  /* 未命中 id：set 拒收、display 为 NULL。 */
  EXPECT_EQ(sema_fixpoint_set_display(fp, "$f$9", "x"), -1);
  EXPECT_EQ(sema_fixpoint_display(fp, "$f$9"), nullptr);

  golden_env_destroy(&env);
}

/* ---- 挂载面 golden（golden_pass，last_pass_id=7 即 typecheck 收尾挂载：
   T1.4 起 typecheck 演算+挂载从 语义期 出列为 typecheck 层（T2.2 起表位
   7），旧 last_pass_id=1 行为 = T2.2 起 last_pass_id=7） ---- */

/* 基础挂载：两函数先序取号 $f$1/$f$2，callee 命中函数绑定换 id 叶。
   $ 首字符不可再解析——含 $f$N 的 golden 一律 roundtrip=false（T4
   Box$i32 中缀名先例相反：中缀可 roundtrip）。 */
TEST(FixpointMountTest, MountsFuncIdsAndRewritesCallee) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "func f(): i32 { return 1; }\nfunc g(): i32 { return f(); }\n",
              "func $f$1(): i32 {\n  return 1;\n}\n"
              "func $f$2(): i32 {\n  return $f$1();\n}\n",
              "typecheck",
              false);
  golden_env_destroy(&env);
}

/* 嵌套函数：outer 先序取 $f$1，inner 次之 $f$2；体内 callee 命中
   最近帧绑定。 */
TEST(FixpointMountTest, MountsNestedFunc) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "func outer(): i32 {\n"
              "  func inner(): i32 { return 1; }\n"
              "  return inner();\n"
              "}\n",
              "func $f$1(): i32 {\n"
              "  func $f$2(): i32 {\n    return 1;\n  }\n"
              "  return $f$2();\n"
              "}\n",
              "typecheck",
              false);
  golden_env_destroy(&env);
}

/* 变量遮蔽：var f 注册 func_id=NULL 绑定，callee f() 命中遮蔽绑定
   不改写（保持原名=输出期展示名）。 */
TEST(FixpointMountTest, ShadowedCalleeNotRewritten) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "func f(): i32 { return 1; }\n"
              "func main(): i32 {\n"
              "  var f = 2;\n"
              "  return f();\n"
              "}\n",
              "func $f$1(): i32 {\n  return 1;\n}\n"
              "func $f$2(): i32 {\n"
              "  var f: i32 = 2i32;\n"
              "  return f();\n"
              "}\n",
              "typecheck",
              false);
  golden_env_destroy(&env);
}

/* 无体前向声明壳：不挂载不取号不注册——定义名保持原名，引用点
   callee 未命中绑定保持原名（树文本自洽，输出期展示名兜底）。 */
TEST(FixpointMountTest, ForwardDeclNotMounted) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "func cb(): i32;\n"
              "func run(): i32 { return cb(); }\n",
              "func cb(): i32;\n"
              "func $f$1(): i32 {\n  return cb();\n}\n",
              "typecheck",
              false);
  golden_env_destroy(&env);
}

/* var 显式化四形态：布尔→bool、带后缀数值取后缀名、无后缀整数补
   i32 后缀、显式类型 var 原样（后缀完整性不是 语义期 不变量）。 */
TEST(FixpointMountTest, VarExplicitFourForms) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "var a = 1;\nvar b = true;\nvar c = 2u8;\nvar d: i64 = 3;\n",
              "var a: i32 = 1i32;\n"
              "var b: bool = true;\n"
              "var c: u8 = 2u8;\n"
              "var d: i64 = 3;\n",
              "typecheck");
  golden_env_destroy(&env);
}

/* 值位置引用（T12 修①）：callee 之外的值位置名字叶同样命中函数
   绑定换 id 叶——var 初值直接引用函数；局部 var 遮蔽（func_id=NULL）
   不换；前向声明（未挂载）值位置引用不换。 */
TEST(FixpointMountTest, ValuePositionFuncRefRewritten) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "func g(): i32 { return 1; }\n"
              "func main(): i32 {\n"
              "  var fp = g;\n"
              "  var h = 1;\n"
              "  var q = h;\n"
              "  return fp();\n"
              "}\n",
              "func $f$1(): i32 {\n  return 1;\n}\n"
              "func $f$2(): i32 {\n"
              "  var fp = $f$1;\n"
              "  var h: i32 = 1i32;\n"
              "  var q: i32 = h;\n"
              "  return fp();\n"
              "}\n",
              "typecheck",
              false);
  golden_env_destroy(&env);
}

/* 幂等回归：同 env 两次 run——结构化路径键同键同 id，第二次输出与
   第一次完全一致（函数条目表持久、跨 run 复用号段）。 */
TEST(FixpointMountTest, IdempotentAcrossRuns) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "func f(): i32 { return 1; }\n"
                    "func g(): i32 { return f(); }\n";
  const char *expect = "func $f$1(): i32 {\n  return 1;\n}\n"
                       "func $f$2(): i32 {\n  return $f$1();\n}\n";
  golden_pass(&env, src, expect, "typecheck", false);
  golden_pass(&env, src, expect, "typecheck", false);
  golden_env_destroy(&env);
}

/* T12 修③：模块级 comptime 常量取址全链贯通——fold 对 .& 操作数豁免
   保留名字叶 + const_defs 注册 + typecheck modvar 循环安装常量影子 +
   flowcheck 模块帧补收：0 diag，TYPE 槽显式化回填 *i32。 */
TEST(FixpointMountTest, ModuleComptimeAddrOfIsExplicit) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "comptime var K = 3;\nvar pk = K.&;\n",
              "var pk: *i32 = K.&;\n",
              "typecheck");
  golden_env_destroy(&env);
}

/* T12 修③消费点限制：comptime 指针不允许运行期消费——函数体内 K.&
   查无常量影子（安装点在函数体检查之后）→ "undefined name 'K'"
   （用户裁决 2026-12-01）。fail-fast：错误路径固化树被管线消费，
   out 为 NULL 无树断言；后续 "ref requires a value" 为同点级联。 */
TEST(FixpointMountTest, ComptimeAddrOfInFuncBodyRejected) {
  golden_env_t env;
  golden_env_create(&env);
  parser_t *p = create_parser(env.a,
                              "cons.clux",
                              "comptime var K = 3;\n"
                              "func main(): void { var q = K.&; }\n");
  node_t *ast = parser_read_program(env.a, p);
  ASSERT_NE(ast, nullptr);
  ASSERT_EQ(vec_get_size(parser_get_error(p)), 0u);
  node_t *out = pipeline_onion_run(env.sema, ast, "typecheck");
  EXPECT_EQ(out, nullptr);
  EXPECT_GE(clux_context_diag_count(env.ctx), 1u);
  int hit = 0;
  for (size_t d = 0; d < clux_context_diag_count(env.ctx); d++) {
    string_t *dt = clux_diag_to_string(
        (clux_diag_t *)clux_context_get_diag(env.ctx, d), env.a);
    if (dt) {
      if (strstr(string_get_data(dt), "undefined name 'K'")) {
        hit = 1;
      }
      delete_string(&dt);
    }
  }
  EXPECT_EQ(hit, 1);
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* ---- verify 出口契约（scan_var_unexplicit） ---- */

/* 字面量初值 var 缺 TYPE 槽：裸解析树（未经挂载）在 pass 7 边界
   （T1.4 起显式化谓词随 typecheck 出列到 typecheck 出口，T2.2 起表位
   7）被契约拒收。 */
TEST(FixpointVerifyTest, RejectsUnexplicitLiteralVar) {
  allocator_t *a = create_allocator(malloc, free);
  parser_t *p = create_parser(a, "verify.clux", "var x = 1;\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  ASSERT_EQ(vec_get_size(parser_get_error(p)), 0u);
  EXPECT_EQ(pass_verify(7, ast), PASS_VERIFY_CONTRACT);
  delete_node(&ast);
  delete_parser(&p);
  delete_allocator(&a);
}

/* 显式形态可通过：挂载器回填产物满足契约。 */
TEST(FixpointVerifyTest, AcceptsExplicitVar) {
  allocator_t *a = create_allocator(malloc, free);
  parser_t *p = create_parser(a, "verify.clux", "var x: i32 = 1i32;\n");
  node_t *ast = parser_read_program(a, p);
  ASSERT_NE(ast, nullptr);
  ASSERT_EQ(vec_get_size(parser_get_error(p)), 0u);
  EXPECT_EQ(pass_verify(7, ast), PASS_VERIFY_OK);
  delete_node(&ast);
  delete_parser(&p);
  delete_allocator(&a);
}

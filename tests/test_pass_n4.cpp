/* 归一期 N4 struct 方法全局化专属单测（US202611280001 T9，
   delta-design 2.1/2.11 + delta-spec 5.15/6.7）。覆盖：
   - 提升面 golden：STRUCT_MEMBERS 直接子级 STMT_FUNC 摘除、先序追加
     PROGRAM 末尾（N2 闭包产品之后）；树上方法名叶保持 mount 挂载的
     $f$N id 零改写；
   - 调用点固化（mount 期前移，T9 路线 A）：值接收者 callee 换方法
     id 叶 + receiver 包 .& 前置首参；指针接收者 receiver 原样前置；
     方法声明带显式 self 形参（receiver 前置对应声明首参）；
     check-1 对 struct 接收者非方法名硬报错（check_member_call_value
     既有语义），func 值字段调用在源码面不可达，不在本批 golden 内；
   - 跨 struct 同名方法：结构化键 "S.m"/"T.m" 各自独立 id，display
     定夺 "S$m"/"T$m"（中缀 $，名字合成三分法）挂在不动点条目；
   - 无体方法壳：纯形态搬运，名字未挂 id 保持原名，display 落空归
     T11 输出期；
   - 幂等回归：同 env 两次 run 同 expect；
   - verify 出口契约：STRUCT_MEMBERS 直接子级残留 STMT_FUNC 即违约。
   文本→文本 golden 走 sema_golden.h（last_pass_id=5：phase_a + N1 +
   N2 + N3 + N4）。roundtrip=false：$ 合成名 lexer 禁首字符（§1.3 三分
   法），$f$N/$closure$N 产物永不再解析。 */
#include "sema_golden.h"

#include "core/location.h"
#include "parser/node_func_decl.h"
#include "parser/node_stmt_func.h"
#include "parser/node_stmt_struct.h"
#include "parser/node_struct_decl.h"
#include "sema/fixpoint.h"
#include "sema/verify.h"
#include <gtest/gtest.h>

/* ---- 值接收者：callee 固化为方法 id + receiver 包 .&，方法搬运 ---- */
/* 批 2 #419 归因（2026-12-07）：宿主保持 struct——本例锁定 N4 struct
   方法搬运（callee 固化/"S.m" 结构化键定夺）的现行输出；class 方法
   全局化采用「容器名+id」命名协议（#425 裁决），已由 #426/#427 的
   class golden 独立覆盖。struct 方法通道回归面随 #420 struct 删除批
   一并处置。 */

TEST(PassN4GoldenTest, ValueReceiverCallFixedAndMethodsLifted) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "struct S {\n"
              "  v: bool;\n"
              "  func m(self: *S): void {\n"
              "    var x = 1;\n"
              "  }\n"
              "}\n"
              "struct T {\n"
              "  v: bool;\n"
              "  func m(self: *T): void {\n"
              "    var y = 1;\n"
              "  }\n"
              "}\n"
              "func use(): void {\n"
              "  var s: S = .S{ .v = true };\n"
              "  var t: T = .T{ .v = true };\n"
              "  s.m();\n"
              "  t.m();\n"
              "}\n",
              "struct S {\n"
              "  v: bool;\n"
              "}\n"
              "struct T {\n"
              "  v: bool;\n"
              "}\n"
              "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
              "struct $closure$1 {\n"
              "  $callee: func (*$closure$1) -> void;\n"
              "}\n"
              "func $f$1($env: *$closure$1): void {\n"
              "  var s: S = .S{v = true};\n"
              "  var t: T = .T{v = true};\n"
              "  $f$2(s.&);\n"
              "  $f$3(t.&);\n"
              "}\n"
              "func $f$2(self: *S): void {\n"
              "  var x: i32 = 1i32;\n"
              "}\n"
              "func $f$3(self: *T): void {\n"
              "  var y: i32 = 1i32;\n"
              "}\n",
              5,
              /*roundtrip=*/false);
  /* 固化+定夺证据：跨 struct 同名方法 m 经结构化键 "S.m"/"T.m" 各自
     独立取号；树上 id 叶零改写，消歧证据在不动点条目 key/display。
     模块级自由函数（use）经 mount 预登记先取号（5.14 规则 6 全序
     可见），不经 N4 定夺，display 保持 NULL 归 T11。 */
  sema_fixpoint_t *fp = sema_get_fixpoint(env.sema);
  ASSERT_NE(fp, nullptr);
  sema_fixpoint_func_t *s_m = sema_fixpoint_find_func(fp, "$f$2");
  ASSERT_NE(s_m, nullptr);
  EXPECT_STREQ(s_m->key, "S.m");
  EXPECT_STREQ(s_m->display, "S$m");
  sema_fixpoint_func_t *t_m = sema_fixpoint_find_func(fp, "$f$3");
  ASSERT_NE(t_m, nullptr);
  EXPECT_STREQ(t_m->key, "T.m");
  EXPECT_STREQ(t_m->display, "T$m");
  EXPECT_EQ(sema_fixpoint_display(fp, "$f$1"), nullptr);
  golden_env_destroy(&env);
}

/* ---- 指针接收者：receiver 原样前置首参（exec 同构，不取址） ---- */
/* 批 2 #419 归因（2026-12-07）：宿主保持 struct——struct 方法通道
   回归面，class 侧平铺/全局化已独立覆盖，随 #420 一并处置。 */

TEST(PassN4GoldenTest, PointerReceiverPassesRaw) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "struct S {\n"
              "  v: bool;\n"
              "  func m(self: *S): void {\n"
              "    var x = 1;\n"
              "  }\n"
              "}\n"
              "func use(p: *S): void {\n"
              "  p.m();\n"
              "}\n",
              "struct S {\n"
              "  v: bool;\n"
              "}\n"
              "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
              "struct $closure$1 {\n"
              "  $callee: func (*$closure$1, *S) -> void;\n"
              "}\n"
              "func $f$1($env: *$closure$1, p: *S): void {\n"
              "  $f$2(p);\n"
              "}\n"
              "func $f$2(self: *S): void {\n"
              "  var x: i32 = 1i32;\n"
              "}\n",
              5,
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ---- 方法带额外实参：self 前置 + 用户实参按序随行 ---- */
/* 批 2 #419 归因（2026-12-07）：宿主保持 struct——struct 方法通道
   回归面，class 侧平铺/全局化已独立覆盖，随 #420 一并处置。 */

TEST(PassN4GoldenTest, MethodWithExtraArgsKeepsArgOrder) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "struct S {\n"
              "  v: bool;\n"
              "  func m(self: *S, k: i32): void {\n"
              "    var x = k;\n"
              "  }\n"
              "}\n"
              "func use(s: S): void {\n"
              "  s.m(2);\n"
              "}\n",
              "struct S {\n"
              "  v: bool;\n"
              "}\n"
              "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
              "struct $closure$1 {\n"
              "  $callee: func (*$closure$1, S) -> void;\n"
              "}\n"
              "func $f$1($env: *$closure$1, s: S): void {\n"
              "  $f$2(s.&, 2);\n"
              "}\n"
              "func $f$2(self: *S, k: i32): void {\n"
              "  var x: i32 = k;\n"
              "}\n",
              5,
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ---- 无体方法壳：纯形态搬运，原名保持（未挂 id 不定夺） ---- */
/* 批 2 #419 归因（2026-12-07）：宿主保持 struct——struct 方法通道
   回归面，class 侧平铺/全局化已独立覆盖，随 #420 一并处置。 */

TEST(PassN4GoldenTest, BodylessMethodShellLifts) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "struct S {\n"
              "  v: bool;\n"
              "  func m(): void;\n"
              "}\n",
              "struct S {\n"
              "  v: bool;\n"
              "}\n"
              "func m(): void;\n",
              5,
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ---- 幂等复跑：同 sema 上两次 run 文本一致 ---- */
/* 批 2 #419 归因（2026-12-07）：宿主保持 struct——struct 方法通道
   回归面，class 侧平铺/全局化已独立覆盖，随 #420 一并处置。 */

TEST(PassN4IdempotentTest, RerunKeepsSameText) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "struct S {\n"
                    "  v: bool;\n"
                    "  func m(self: *S): void {\n"
                    "    var x = 1;\n"
                    "  }\n"
                    "}\n"
                    "func use(): void {\n"
                    "  var s: S = .S{ .v = true };\n"
                    "  s.m();\n"
                    "}\n";
  const char *expect = "struct S {\n"
                       "  v: bool;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1): void {\n"
                       "  var s: S = .S{v = true};\n"
                       "  $f$2(s.&);\n"
                       "}\n"
                       "func $f$2(self: *S): void {\n"
                       "  var x: i32 = 1i32;\n"
                       "}\n";
  for (int round = 0; round < 2; round++) {
    SCOPED_TRACE(round);
    golden_pass(&env, src, expect, 5, /*roundtrip=*/false);
  }
  golden_env_destroy(&env);
}

/* ---- verify 出口契约：STRUCT_MEMBERS 直系 STMT_FUNC 残留即违约 ---- */

TEST(PassN4VerifyTest, RejectsStructMethodResidue) {
  allocator_t *a = create_allocator(malloc, free);
  /* struct 方法残留 STRUCT_MEMBERS → 违约。 */
  node_t *root = create_node(a, CLUX_NODE_PROGRAM);
  node_t *stmt = create_stmt_struct_node(a);
  node_t *decl = create_struct_decl_node(a);
  node_t *members = create_node(a, CLUX_NODE_STRUCT_MEMBERS);
  node_t *method = create_stmt_func_node(a);
  node_t *method_decl = create_func_decl_node(a);
  stmt_func_node_set_func_decl(method, method_decl);
  node_add_child(members, method);
  struct_decl_node_set_body(decl, members);
  stmt_struct_node_set_struct_decl(stmt, decl);
  node_add_child(root, stmt);
  EXPECT_EQ(pass_verify(5, root), PASS_VERIFY_CONTRACT);
  delete_node(&root);
  /* 干净 struct（无方法）与空树通过。 */
  node_t *clean = create_node(a, CLUX_NODE_PROGRAM);
  node_t *clean_stmt = create_stmt_struct_node(a);
  node_t *clean_decl = create_struct_decl_node(a);
  node_t *clean_members = create_node(a, CLUX_NODE_STRUCT_MEMBERS);
  struct_decl_node_set_body(clean_decl, clean_members);
  stmt_struct_node_set_struct_decl(clean_stmt, clean_decl);
  node_add_child(clean, clean_stmt);
  EXPECT_EQ(pass_verify(5, clean), PASS_VERIFY_OK);
  delete_node(&clean);
  node_t *empty = create_node(a, CLUX_NODE_PROGRAM);
  EXPECT_EQ(pass_verify(5, empty), PASS_VERIFY_OK);
  delete_node(&empty);
  delete_allocator(&a);
}

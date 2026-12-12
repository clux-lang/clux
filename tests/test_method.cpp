/* 归一期 method struct 方法全局化专属单测（US202611280001 T9，
   delta-design 2.1/2.11 + delta-spec 5.15/6.7）。覆盖：
   - 提升面 golden：STRUCT_MEMBERS 直接子级 STMT_FUNC 摘除、先序追加
     PROGRAM 末尾（closure 闭包产品之后）；树上方法名叶保持 mount 挂载的
     $f$N id 零改写；
   - 调用点固化（mount 期前移，T9 路线 A）：值接收者 callee 换方法
     id 叶 + receiver 包 .& 前置首参；指针接收者 receiver 原样前置；
     方法声明带显式 self 形参（receiver 前置对应声明首参）；
     typecheck 对 struct 接收者非方法名硬报错（check_member_call_value
     既有语义），func 值字段调用在源码面不可达，不在本批 golden 内；
   - 跨 struct 同名方法：结构化键 "S.m"/"T.m" 各自独立 id，display
     定夺 "S$m"/"T$m"（中缀 $，名字合成三分法）挂在不动点条目；
   - 无体方法壳：纯形态搬运，名字未挂 id 保持原名，display 落空归
     T11 输出期；
   - 幂等回归：同 env 两次 run 同 expect；
   - verify 出口契约：STRUCT_MEMBERS 直接子级残留 STMT_FUNC 即违约。
   文本→文本 golden 走 sema_golden.h（last_pass_id=11：语义期 +
   typecheck + desugar + closure + lift + method）。roundtrip=false：$ 合成名 lexer
   禁首字符（§1.3 三分法），$f$N/$closure$N 产物永不再解析。 */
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
/* 批 3 #420 struct 纯化：struct 方法通道已死（parser 门禁），宿主
   切 class——方法搬运（callee 固化/"S.m" 结构化键定夺）语义在 class
   宿主下延续验证；#410 字段型 class 自动合成全套钩子，故 golden 含
   __init__/__init_copy__/__assign__/__dispose__ 平铺。 */

TEST(PassN4GoldenTest, ValueReceiverCallFixedAndMethodsLifted) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "class S {\n"
              "  v: bool;\n"
              "  pub func m(self: *S): void {\n"
              "    var x = 1;\n"
              "  }\n"
              "}\n"
              "class T {\n"
              "  v: bool;\n"
              "  pub func m(self: *T): void {\n"
              "    var y = 1;\n"
              "  }\n"
              "}\n"
              "func use(): void {\n"
              "  var s: S = .S{ true };\n"
              "  var t: T = .T{ true };\n"
              "  s.m();\n"
              "  t.m();\n"
              "}\n",
              "class S {\n"
              "  v: bool;\n"
              "}\n"
              "class T {\n"
              "  v: bool;\n"
              "}\n"
              "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
              "struct $closure$1 {\n"
              "  $callee: func (*$closure$1) -> void;\n"
              "}\n"
              "func $f$1($env: *$closure$1): void {\n"
              "  var s: S = .S{true};\n"
              "  var t: T = .T{true};\n"
              "  $f$2(s.&);\n"
              "  $f$7(t.&);\n"
              "}\n"
              "func $f$2(self: *S): void {\n"
              "  var x: i32 = 1i32;\n"
              "}\n"
              "func $f$3(self: out *S, v: bool): void {\n"
              "  self.v = v;\n"
              "}\n"
              "func $f$4(self: out *S, o: *S): void {\n"
              "  self.v = o.v;\n"
              "}\n"
              "func $f$5(self: *S, o: *S): void {\n"
              "  self.v = o.v;\n"
              "}\n"
              "func $f$6(self: *S): void {\n"
              "}\n"
              "func $f$7(self: *T): void {\n"
              "  var y: i32 = 1i32;\n"
              "}\n"
              "func $f$8(self: out *T, v: bool): void {\n"
              "  self.v = v;\n"
              "}\n"
              "func $f$9(self: out *T, o: *T): void {\n"
              "  self.v = o.v;\n"
              "}\n"
              "func $f$10(self: *T, o: *T): void {\n"
              "  self.v = o.v;\n"
              "}\n"
              "func $f$11(self: *T): void {\n"
              "}\n",
              "method",
              /*roundtrip=*/false);
  /* 固化+定夺证据：跨 struct 同名方法 m 经结构化键 "S.m"/"T.m" 各自
     独立取号；树上 id 叶零改写，消歧证据在不动点条目 key/display。
     模块级自由函数（use）经 mount 预登记先取号（5.14 规则 6 全序
     可见），不经 method 定夺，display 保持 NULL 归 T11。 */
  sema_fixpoint_t *fp = sema_get_fixpoint(env.sema);
  ASSERT_NE(fp, nullptr);
  sema_fixpoint_func_t *s_m = sema_fixpoint_find_func(fp, "$f$2");
  ASSERT_NE(s_m, nullptr);
  EXPECT_STREQ(s_m->key, "S.m");
  EXPECT_STREQ(s_m->display, "S$m");
  sema_fixpoint_func_t *t_m = sema_fixpoint_find_func(fp, "$f$7");
  ASSERT_NE(t_m, nullptr);
  EXPECT_STREQ(t_m->key, "T.m");
  EXPECT_STREQ(t_m->display, "T$m");
  EXPECT_EQ(sema_fixpoint_display(fp, "$f$1"), nullptr);
  golden_env_destroy(&env);
}

/* ---- 指针接收者：receiver 原样前置首参（exec 同构，不取址） ---- */
/* 批 3 #420 struct 纯化：struct 方法通道已死（parser 门禁），宿主
   切 class 保语义覆盖；golden 含 #410 合成钩子。 */

TEST(PassN4GoldenTest, PointerReceiverPassesRaw) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "class S {\n"
              "  v: bool;\n"
              "  pub func m(self: *S): void {\n"
              "    var x = 1;\n"
              "  }\n"
              "}\n"
              "func use(p: *S): void {\n"
              "  p.m();\n"
              "}\n",
              "class S {\n"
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
              "}\n"
              "func $f$3(self: out *S, v: bool): void {\n"
              "  self.v = v;\n"
              "}\n"
              "func $f$4(self: out *S, o: *S): void {\n"
              "  self.v = o.v;\n"
              "}\n"
              "func $f$5(self: *S, o: *S): void {\n"
              "  self.v = o.v;\n"
              "}\n"
              "func $f$6(self: *S): void {\n"
              "}\n",
              "method",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ---- 方法带额外实参：self 前置 + 用户实参按序随行 ---- */
/* 批 3 #420 struct 纯化：struct 方法通道已死（parser 门禁），宿主
   切 class 保语义覆盖；golden 含 #410 合成钩子。 */

TEST(PassN4GoldenTest, MethodWithExtraArgsKeepsArgOrder) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "class S {\n"
              "  v: bool;\n"
              "  pub func m(self: *S, k: i32): void {\n"
              "    var x = k;\n"
              "  }\n"
              "}\n"
              "func use(s: S): void {\n"
              "  s.m(2);\n"
              "}\n",
              "class S {\n"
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
              "}\n"
              "func $f$3(self: out *S, v: bool): void {\n"
              "  self.v = v;\n"
              "}\n"
              "func $f$4(self: out *S, o: *S): void {\n"
              "  self.v = o.v;\n"
              "}\n"
              "func $f$5(self: *S, o: *S): void {\n"
              "  self.v = o.v;\n"
              "}\n"
              "func $f$6(self: *S): void {\n"
              "}\n",
              "method",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ---- 无体方法壳：纯形态搬运，原名保持（未挂 id 不定夺） ---- */
/* 批 3 #420 struct 纯化：struct 方法通道已死（parser 门禁），宿主
   切 class 保语义覆盖；golden 含 #410 合成钩子。 */

TEST(PassN4GoldenTest, BodylessMethodShellLifts) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "class S {\n"
              "  v: bool;\n"
              "  func m(): void;\n"
              "}\n",
              "class S {\n"
              "  v: bool;\n"
              "}\n"
              "func m(): void;\n"
              "func $f$1(self: out *S, v: bool): void {\n"
              "  self.v = v;\n"
              "}\n"
              "func $f$2(self: out *S, o: *S): void {\n"
              "  self.v = o.v;\n"
              "}\n"
              "func $f$3(self: *S, o: *S): void {\n"
              "  self.v = o.v;\n"
              "}\n"
              "func $f$4(self: *S): void {\n"
              "}\n",
              "method",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ---- __call__ 调用值固化：名字 callee CLASS 值 → "C.__call__" id + 前置 self ---- */
/* M2-7b 批 30（#532）：callee 为名字叶且类型为 class（有 __call__）→
   callee 换方法 id 叶、原 callee 前置首参（值接收者包 .&），镜像
   mnt_fix_member_call 协议。合法性 check 层独占，此处只固化。 */

TEST(PassN4GoldenTest, ValueCallFixedToCallHook) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "class Adder {\n"
              "  base: i32;\n"
              "  func __call__(self: *Adder, x: i32): i32 {\n"
              "    return self.base + x;\n"
              "  }\n"
              "}\n"
              "func apply(a: Adder, v: i32): i32 {\n"
              "  return a(v);\n"
              "}\n",
              "class Adder {\n"
              "  base: i32;\n"
              "}\n"
              "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
              "struct $closure$1 {\n"
              "  $callee: func (*$closure$1, Adder, i32) -> i32;\n"
              "}\n"
              "func $f$1($env: *$closure$1, a: Adder, v: i32): i32 {\n"
              "  return $f$2(a.&, v);\n"
              "}\n"
              "func $f$2(self: *Adder, x: i32): i32 {\n"
              "  return self.base + x;\n"
              "}\n"
              "func $f$3(self: out *Adder, base: i32): void {\n"
              "  self.base = base;\n"
              "}\n"
              "func $f$4(self: out *Adder, o: *Adder): void {\n"
              "  self.base = o.base;\n"
              "}\n"
              "func $f$5(self: *Adder, o: *Adder): void {\n"
              "  self.base = o.base;\n"
              "}\n"
              "func $f$6(self: *Adder): void {\n"
              "}\n",
              "method",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ---- 幂等复跑：同 sema 上两次 run 文本一致 ---- */
/* 批 3 #420 struct 纯化：struct 方法通道已死（parser 门禁），宿主
   切 class 保语义覆盖；golden 含 #410 合成钩子。 */

TEST(PassN4IdempotentTest, RerunKeepsSameText) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "class S {\n"
                    "  v: bool;\n"
                    "  pub func m(self: *S): void {\n"
                    "    var x = 1;\n"
                    "  }\n"
                    "}\n"
                    "func use(): void {\n"
                    "  var s: S = .S{ true };\n"
                    "  s.m();\n"
                    "}\n";
  const char *expect = "class S {\n"
                       "  v: bool;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1): void {\n"
                       "  var s: S = .S{true};\n"
                       "  $f$2(s.&);\n"
                       "}\n"
                       "func $f$2(self: *S): void {\n"
                       "  var x: i32 = 1i32;\n"
                       "}\n"
                       "func $f$3(self: out *S, v: bool): void {\n"
                       "  self.v = v;\n"
                       "}\n"
                       "func $f$4(self: out *S, o: *S): void {\n"
                       "  self.v = o.v;\n"
                       "}\n"
                       "func $f$5(self: *S, o: *S): void {\n"
                       "  self.v = o.v;\n"
                       "}\n"
                       "func $f$6(self: *S): void {\n"
                       "}\n";
  for (int round = 0; round < 2; round++) {
    SCOPED_TRACE(round);
    golden_pass(&env, src, expect, "method", /*roundtrip=*/false);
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
  EXPECT_EQ(pass_verify(11, root), PASS_VERIFY_CONTRACT);
  delete_node(&root);
  /* 干净 struct（无方法）与空树通过。 */
  node_t *clean = create_node(a, CLUX_NODE_PROGRAM);
  node_t *clean_stmt = create_stmt_struct_node(a);
  node_t *clean_decl = create_struct_decl_node(a);
  node_t *clean_members = create_node(a, CLUX_NODE_STRUCT_MEMBERS);
  struct_decl_node_set_body(clean_decl, clean_members);
  stmt_struct_node_set_struct_decl(clean_stmt, clean_decl);
  node_add_child(clean, clean_stmt);
  EXPECT_EQ(pass_verify(11, clean), PASS_VERIFY_OK);
  delete_node(&clean);
  node_t *empty = create_node(a, CLUX_NODE_PROGRAM);
  EXPECT_EQ(pass_verify(11, empty), PASS_VERIFY_OK);
  delete_node(&empty);
  delete_allocator(&a);
}

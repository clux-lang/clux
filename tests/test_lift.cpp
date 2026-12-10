/* 归一期 lift 局部提升 + mangling 专属单测（US202611280001 T8，
   delta-design 2.10/2.11 + delta-spec 5.12/5.15/6.7）。覆盖：
   - 提升面 golden：函数体内类型声明孤立移动到 PROGRAM 末尾（先序，
     追加在 closure 产品之后）；module 级 struct 与方法本体不动、方法体内
     局部声明照常提升；无体前向声明壳残留 STMT_FUNC 提升（closure shape
     外不退化，名字未挂 id 保持原名）；
   - mangling：F-12 深块同名——同名类型撞模块级既有名，冲突者经
     fixpoint 表按出现序（nth）定夺展示名 S$1/S$2（树上 id 叶零改写，
     golden 文本仍渲染原名，消歧证据在不动点表条目 display）；
   - 幂等回归：同 env 两次 run 同 expect；
   - verify 出口契约：in_func 残留 STMT_FUNC/类型声明即违约；模块级
     struct 的方法（STRUCT_MEMBERS 直系）免判，方法体内 in_func=1。
   文本→文本 golden 走 sema_golden.h（last_pass_id=10：语义期 +
   typecheck + desugar + closure + lift）。roundtrip=false：$ 合成名 lexer 禁首
   字符（§1.3 三分法），$f$N/$closure$N 产物永不再解析。 */
#include "sema_golden.h"

#include "core/location.h"
#include "parser/node_func_decl.h"
#include "parser/node_stmt_func.h"
#include "sema/fixpoint.h"
#include "sema/verify.h"
#include <gtest/gtest.h>

/* ---- 函数体内类型声明孤立移动到模块末尾 ---- */

TEST(PassN3GoldenTest, LocalStructLiftsToModuleEnd) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "func f(): void {\n"
              "  struct S { v: i32; }\n"
              "  var a = 1;\n"
              "}\n",
              "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
              "struct $closure$1 {\n"
              "  $callee: func (*$closure$1) -> void;\n"
              "}\n"
              "func $f$1($env: *$closure$1): void {\n"
              "  var a: i32 = 1i32;\n"
              "}\n"
              "struct S {\n"
              "  v: i32;\n"
              "}\n",
              "lift",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ---- 方法体内局部声明照常提升 ---- */
/* 批 3 #420 struct 纯化：struct 方法通道已死（parser 门禁），宿主
   切 class 保覆盖；class 方法本体条目化不阻断局部 struct 提升行为
   的验证（局部提升仍在，方法体照常提升内部声明）。 */

TEST(PassN3GoldenTest, MethodBodyLocalStructLifts) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "class S {\n"
              "  func m(): void {\n"
              "    struct T { w: i32; }\n"
              "    var a = 1;\n"
              "  }\n"
              "}\n",
              "class S {\n"
              "  func $f$1(): void {\n"
              "    var a: i32 = 1i32;\n"
              "  }\n"
              "  func $f$2(self: out *S): void {\n"
              "  }\n"
              "  func $f$3(self: out *S, o: *S): void {\n"
              "  }\n"
              "  func $f$4(self: *S, o: *S): void {\n"
              "  }\n"
              "  func $f$5(self: *S): void {\n"
              "  }\n"
              "}\n"
              "struct T {\n"
              "  w: i32;\n"
              "}\n",
              "lift",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ---- F-12 深块同名：树上原名零改写，冲突消解证据在不动点表 ---- */

TEST(PassN3GoldenTest, DeepBlockSameNameStructsMangleByNth) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "struct S { a: bool; }\n"
                    "func f(): void {\n"
                    "  if (true) {\n"
                    "    struct S { b: bool; }\n"
                    "    var s1: S = .S{ .b = true };\n"
                    "    var s2 = s1;\n"
                    "  }\n"
                    "  if (true) {\n"
                    "    struct S { c: bool; }\n"
                    "    var t1: S = .S{ .c = true };\n"
                    "    var t2 = t1;\n"
                    "  }\n"
                    "}\n";
  const char *expect = "struct S {\n"
                       "  a: bool;\n"
                       "}\n"
                       "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1): void {\n"
                       "  if (true) {\n"
                       "    var s1: S = .S{b = true};\n"
                       "    var s2: S = s1;\n"
                       "  }\n"
                       "  if (true) {\n"
                       "    var t1: S = .S{c = true};\n"
                       "    var t2: S = t1;\n"
                       "  }\n"
                       "}\n"
                       "struct S {\n"
                       "  b: bool;\n"
                       "}\n"
                       "struct S {\n"
                       "  c: bool;\n"
                       "}\n";
  golden_pass(&env, src, expect, "lift", /*roundtrip=*/false);
  /* mangling 证据：var s2 = s1 / t2 = t1 的 TYPE 槽回填兜底把两个块
     内 S 对象登记进不动点表（登记序 = 使用序 = 块序）；两处提升项均
     撞模块级既有名 S，按出现序定夺 S$1 / S$2（5.12.1 规则 2）。 */
  sema_fixpoint_t *fp = sema_get_fixpoint(env.sema);
  ASSERT_NE(fp, nullptr);
  sema_fixpoint_type_t *entries[2] = {nullptr, nullptr};
  size_t count = 0;
  for (size_t idx = 0; idx < vec_get_size(fp->types) && count < 2; idx++) {
    sema_fixpoint_type_t *entry =
        (sema_fixpoint_type_t *)vec_get(fp->types, idx);
    if (entry && strcmp(entry->id, "S") == 0) {
      entries[count++] = entry;
    }
  }
  ASSERT_EQ(count, 2u) << "两个块内 S 均须经 var 回填兜底登记进表";
  EXPECT_STREQ(entries[0]->display, "S$1");
  EXPECT_STREQ(entries[1]->display, "S$2");
  golden_env_destroy(&env);
}

/* ---- 无体前向声明壳：closure shape 外残留 STMT_FUNC，lift 原名提升 ---- */

TEST(PassN3GoldenTest, BodylessNestedFuncLifts) {
  golden_env_t env;
  golden_env_create(&env);
  golden_pass(&env,
              "func f(): void {\n"
              "  func inner(): void;\n"
              "}\n",
              "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
              "struct $closure$1 {\n"
              "  $callee: func (*$closure$1) -> void;\n"
              "}\n"
              "func $f$1($env: *$closure$1): void {\n"
              "}\n"
              "func inner(): void;\n",
              "lift",
              /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ---- 幂等复跑：同 sema 上两次 run 文本一致 ---- */

TEST(PassN3IdempotentTest, RerunKeepsSameText) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "func f(): void {\n"
                    "  struct S { v: i32; }\n"
                    "  var a = 1;\n"
                    "}\n";
  const char *expect = "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
                       "struct $closure$1 {\n"
                       "  $callee: func (*$closure$1) -> void;\n"
                       "}\n"
                       "func $f$1($env: *$closure$1): void {\n"
                       "  var a: i32 = 1i32;\n"
                       "}\n"
                       "struct S {\n"
                       "  v: i32;\n"
                       "}\n";
  golden_pass(&env, src, expect, "lift", /*roundtrip=*/false);
  golden_pass(&env, src, expect, "lift", /*roundtrip=*/false);
  golden_env_destroy(&env);
}

/* ---- verify 出口契约：in_func 残留声明即违约，方法免判 ---- */

TEST(PassN3VerifyTest, RejectsLocalDeclResidue) {
  allocator_t *a = create_allocator(malloc, free);
  /* 函数体内类型声明 → 违约。 */
  node_t *root = create_node(a, CLUX_NODE_PROGRAM);
  node_t *func = create_stmt_func_node(a);
  node_t *decl = create_func_decl_node(a);
  node_t *body = create_node(a, CLUX_NODE_STMT_BLOCK);
  node_t *local = create_node(a, CLUX_NODE_STMT_STRUCT);
  node_add_child(body, local);
  node_add_child(decl, body);
  stmt_func_node_set_func_decl(func, decl);
  node_add_child(root, func);
  EXPECT_EQ(pass_verify(10, root), PASS_VERIFY_CONTRACT);
  delete_node(&root);
  /* 函数体内残留 STMT_FUNC → 违约。 */
  node_t *r2 = create_node(a, CLUX_NODE_PROGRAM);
  node_t *outer = create_stmt_func_node(a);
  node_t *outer_decl = create_func_decl_node(a);
  node_t *outer_body = create_node(a, CLUX_NODE_STMT_BLOCK);
  node_t *inner = create_stmt_func_node(a);
  node_t *inner_decl = create_func_decl_node(a);
  stmt_func_node_set_func_decl(inner, inner_decl);
  node_add_child(outer_body, inner);
  node_add_child(outer_decl, outer_body);
  stmt_func_node_set_func_decl(outer, outer_decl);
  node_add_child(r2, outer);
  EXPECT_EQ(pass_verify(10, r2), PASS_VERIFY_CONTRACT);
  delete_node(&r2);
  /* 模块级 struct + 方法（STRUCT_MEMBERS 直系）免判：in_func=0 传
     方法本体，干净方法体通过。 */
  node_t *r3 = create_node(a, CLUX_NODE_PROGRAM);
  node_t *struct_stmt = create_node(a, CLUX_NODE_STMT_STRUCT);
  node_t *members = create_node(a, CLUX_NODE_STRUCT_MEMBERS);
  node_t *method = create_stmt_func_node(a);
  node_t *method_decl = create_func_decl_node(a);
  stmt_func_node_set_func_decl(method, method_decl);
  node_add_child(members, method);
  node_add_child(struct_stmt, members);
  node_add_child(r3, struct_stmt);
  EXPECT_EQ(pass_verify(10, r3), PASS_VERIFY_OK);
  /* 方法体内 in_func=1：局部类型声明仍违约。 */
  node_t *method_body = create_node(a, CLUX_NODE_STMT_BLOCK);
  node_add_child(method_body, create_node(a, CLUX_NODE_STMT_STRUCT));
  node_add_child(method_decl, method_body);
  EXPECT_EQ(pass_verify(10, r3), PASS_VERIFY_CONTRACT);
  delete_node(&r3);
  /* 干净模块级函数与空树通过。 */
  node_t *r4 = create_node(a, CLUX_NODE_PROGRAM);
  node_t *plain = create_stmt_func_node(a);
  node_t *plain_decl = create_func_decl_node(a);
  stmt_func_node_set_func_decl(plain, plain_decl);
  node_add_child(r4, plain);
  EXPECT_EQ(pass_verify(10, r4), PASS_VERIFY_OK);
  delete_node(&r4);
  node_t *empty = create_node(a, CLUX_NODE_PROGRAM);
  EXPECT_EQ(pass_verify(10, empty), PASS_VERIFY_OK);
  delete_node(&empty);
  delete_allocator(&a);
}

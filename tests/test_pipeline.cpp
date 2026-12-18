/* sema 归一化管线 B0 骨架批单测（US202611280001 delta-design 2.2）。
   覆盖：identity 链恒等移交 / 层名截断与未知名拒绝（T3.2 #478：
   pipeline_onion_run + onion_run_upto 点名）/ pass_verify 契约
   表框架 / pipeline_output 纯克隆（T11 实装）/ location synthetic
   来源标记传播。T1.5 起 per-pass 编排协议（快速失败/arena 链交替/
   synth 域隔离）内化进洋葱薄壳层 pass_shell——原 run_seq 骨架用例
   随 seam 退役删除，行为由批0 e2e 黑盒语料 + ASAN 全量预跑验收。
   golden 文本→文本断言见 sema_golden.h（原 golden 冒烟用例系
   helper 链路冒烟，T3.3 #479 归因为过程验证使命完成删除——路径
   由各层专属测试的真实调用点全量覆盖；归因清单见 SDD
   t3.3-whitebox-golden-attribution.md）。 */
#include "sema_golden.h"

#include "core/location.h"
#include "engine/module.h"
#include "sema/pass_ctx.h"
#include "sema/sema_internal.h"
#include "sema/verify.h"
#include <gtest/gtest.h>

static node_t *parse_clux(allocator_t *a, parser_t **p, const char *src) {
  *p = create_parser(a, "test.clux", src);
  return parser_read_program(a, *p);
}

/* ---- runner 协议 ---- */

/* T2 起语义期实装契约：语义期 深克隆产固化新树（out != ast），
   输入树被链消耗（不可再释放）、产物归 final arena（不逐释）；
   零变换时 unparse 文本恒等。T7a 起挂载器改写函数名/显式化 var，
   故 fixture 取挂载中性形态（无函数 + 已显式 var）。
   US202612180001 T3.2：全管线尾接 prune 剪枝层（表位 19），无消费方
   的模块级 var 会被合法剪除——等形断言截断到 "classdown"（表位 18），
   prune 行为由 PipelinePruneTest 系白盒验收。 */
TEST(PipelineRunTest, PhaseAProducesFreshEquiformTree) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a, &p, "var x: i32 = 1i32;\n");
  ASSERT_NE(ast, nullptr);
  string_t *before = node_unparse(ast, a, nullptr);
  node_t *out = pipeline_onion_run(sema, ast, "classdown");
  ASSERT_NE(out, nullptr);
  /* 不比较 out != ast：ast 已被 语义期 delete_node 释放，后续 pass
     克隆走同一 malloc 通道，产物根偶发复用 ast 原地址会造成已释放
     指针值的假失败（golden helper 同理，见 sema_golden.h 注释）。
     "产新树"由 runner 逐 pass 的 out != cur 分流保证。 */
  EXPECT_FALSE(clux_context_diag_has_error(ctx));
  string_t *after = node_unparse(out, a, nullptr);
  EXPECT_STREQ(string_get_data(before), string_get_data(after));
  delete_string(&after);
  delete_string(&before);
  /* ast 已被 pass 链消耗，out 归 sema final arena——均不释放 */
  delete_parser(&p);
  sema_destroy(&sema);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 层名截断（T3.2 #478）：pipeline_onion_run(sema, ast, last_layer)
   ——last_layer = §2.6 十九层表位层名（含该层截断），NULL = 全量。
   层名点名到 "closure" 只跑该层及之前；未知名拒绝并产生诊断
   （不消耗输入树——所有权仍在调用方）。原表位族
   pipeline_run_upto/pass_count/pass_name 已从产品头退役
   （delta-spec REMOVED #1）。 */
TEST(PipelineRunTest, RunUptoLayerName) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a, &p, "var x = 1;\n");
  ASSERT_NE(ast, nullptr);
  node_t *out = pipeline_onion_run(sema, ast, "closure");
  ASSERT_NE(out, nullptr);
  /* ast 已被链消耗释放，out != ast 指针比较无语义（同上注释）。 */
  EXPECT_FALSE(clux_context_diag_has_error(ctx));
  /* ast 所有权已转移进管线；未知名用例用新树（被拒不消耗）。 */
  parser_t *p2;
  node_t *ast2 = parse_clux(a, &p2, "var x = 1;\n");
  ASSERT_NE(ast2, nullptr);
  EXPECT_EQ(pipeline_onion_run(sema, ast2, "no_such_layer"), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(ctx));
  delete_node(&ast2);
  delete_parser(&p2);
  delete_parser(&p);
  sema_destroy(&sema);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* 非 PROGRAM 根拒绝：快速失败 + 诊断。 */
TEST(PipelineRunTest, RejectsNonProgramRoot) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a, &p, "var x = 1;\n");
  ASSERT_NE(ast, nullptr);
  node_t *child = (node_t *)vec_get(node_get_children(ast), 0);
  ASSERT_NE(child, nullptr);
  EXPECT_NE(node_get_kind(child), CLUX_NODE_PROGRAM);
  EXPECT_EQ(pipeline_run(sema, child), nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(ctx));
  delete_node(&ast);
  delete_parser(&p);
  sema_destroy(&sema);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* US202612180001 T3.1：test 块入口忽略前移——pipeline_onion_run 在
   last_layer 校验后、洋葱装配前整体丢弃顶层 STMT_TEST（其引用不进
   引用登记表，仅被 test 引用的函数自然 unused 交 prune 层输出期剪除，
   孤儿清扫的完整断言随 T3.2 实装兑现）。产物顶层零 STMT_TEST、其余
   声明保留、零错误诊断。test→export func 翻译契约归 clux test 另立项
   （proposal §2.2 裁决 5）。 */
TEST(PipelineRunTest, DropsTopLevelTestBlocksAtEntry) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  /* fixture 不带 func：模块级具名 func 经闭包退化展开为 var/struct/func
     三件套，顶层计数不稳定；入口丢弃断言与计数断言分离到无 func 语料。
     export 保活 x（全管线尾接 prune，US202612180001 T3.2 剪除归因）。 */
  node_t *ast = parse_clux(
      a, &p, "export var x: i32 = 1i32;\ntest \"t\" { var y: i32 = 2i32; }\n");
  ASSERT_NE(ast, nullptr);
  node_t *out = pipeline_run(sema, ast);
  ASSERT_NE(out, nullptr);
  EXPECT_FALSE(clux_context_diag_has_error(ctx));
  vec_t *children = node_get_children(out);
  ASSERT_NE(children, nullptr);
  EXPECT_EQ(vec_get_size(children), 1u);
  for (size_t i = 0; i < vec_get_size(children); i++) {
    node_t *stmt = (node_t *)vec_get(children, i);
    ASSERT_NE(stmt, nullptr);
    EXPECT_EQ(node_get_kind(stmt), CLUX_NODE_STMT_VAR);
    EXPECT_NE(node_get_kind(stmt), CLUX_NODE_STMT_TEST);
  }
  /* out 归 sema final arena（不逐释）；ast 已被链消耗。 */
  delete_parser(&p);
  sema_destroy(&sema);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* ---- pipeline_output（T11 实装：纯克隆 → program_t） ---- */

TEST(PipelineOutputTest, ClonesPlainTree) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  /* 裸 parse 树（未经管线挂载：无 synthetic 叶）：逐节点纯克隆进
     program_t，顶层语句数一致；错误未清/形态违约返回 NULL 的守卫
     分支由失败路径 diag 语料覆盖（批0 e2e 黑盒双通道）。 */
  node_t *ast = parse_clux(a, &p, "var x = 1;\nfunc f(): void {}\n");
  ASSERT_NE(ast, nullptr);
  ASSERT_FALSE(sema_has_error(sema));
  program_t *program = pipeline_output(sema, ast);
  ASSERT_NE(program, nullptr);
  node_t *decls = program_get_decls(program);
  ASSERT_NE(decls, nullptr);
  EXPECT_EQ(node_get_kind(decls), CLUX_NODE_PROGRAM);
  EXPECT_EQ(vec_get_size(node_get_children(decls)), 2u);
  delete_program(&program);
  delete_node(&ast);
  delete_parser(&p);
  sema_destroy(&sema);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* ---- pass_verify 契约表框架（delta-spec 6.7；细则随 T2+ 填入） ---- */

TEST(PassVerifyTest, RootFormContract) {
  allocator_t *a = create_allocator(malloc, free);
  parser_t *p;
  /* T2.2 起字面量初值 var 全显式化契约随 typecheck 出列到 typecheck
     出口——fixture 取已显式形态，全部 pass 边界均为 OK。循环上界
     19 = 洋葱编排层数（§2.6 g_pipeline 表位 1..19，US202612180001 增
     unused/prune 两层、classdown 顺移 18）；
     T3.2 起 pipeline_pass_count 表位计数已退役，与契约表行数 20 分立。 */
  node_t *ast = parse_clux(a, &p, "var x: i32 = 1i32;\n");
  ASSERT_NE(ast, nullptr);
  node_t *child = (node_t *)vec_get(node_get_children(ast), 0);
  ASSERT_NE(child, nullptr);
  for (int pass_id = 1; pass_id <= 19; pass_id++) {
    EXPECT_EQ(pass_verify(pass_id, ast), PASS_VERIFY_OK);
    EXPECT_EQ(pass_verify(pass_id, NULL), PASS_VERIFY_NULL_TREE);
    EXPECT_EQ(pass_verify(pass_id, child), PASS_VERIFY_BAD_ROOT);
  }
  EXPECT_EQ(pass_verify(0, ast), PASS_VERIFY_BAD_ID);
  /* 输出期在契约表有表位（产物形态在 pipeline_output 内校验），合法
     id 上限是表行数 20（含语义期六层细分、typecheck、raii 三趟细分、
     E-0 擦除趟、unused 检查层、#547 class 退化趟与 prune 剪枝层），
     非洋葱编排层数 19。 */
  EXPECT_EQ(pass_verify(20, ast), PASS_VERIFY_OK);
  EXPECT_EQ(pass_verify(21, ast), PASS_VERIFY_BAD_ID);
  EXPECT_STREQ(pass_verify_message(PASS_VERIFY_OK), "ok");
  EXPECT_STREQ(pass_verify_message(PASS_VERIFY_NULL_TREE),
               "pipeline produced an empty tree");
  EXPECT_STREQ(pass_verify_message(PASS_VERIFY_BAD_ROOT),
               "pipeline lost the program root");
  EXPECT_NE(pass_verify_message(PASS_VERIFY_CONTRACT), nullptr);
  delete_node(&ast);
  delete_parser(&p);
  delete_allocator(&a);
}

/* ---- location synthetic 来源标记（delta-design 3.2 定夺方案 A） ---- */

TEST(LocationSyntheticTest, MarkPropagatesByValueCopy) {
  allocator_t *a = create_allocator(malloc, free);
  parser_t *p;
  node_t *ast = parse_clux(a, &p, "var x = 1;\nvar y = 2;\n");
  ASSERT_NE(ast, nullptr);
  node_t *child = (node_t *)vec_get(node_get_children(ast), 0);
  ASSERT_NE(child, nullptr);
  /* 默认零值 = 用户源码。 */
  EXPECT_FALSE(location_is_synthetic(node_get_location(ast)));
  EXPECT_FALSE(location_is_synthetic(node_get_location(child)));
  EXPECT_FALSE(location_is_synthetic(NULL));
  /* 拷贝源 loc → mark → node_set_location 值拷贝写回。 */
  location_t marked = *node_get_location(ast);
  location_mark_synthetic(&marked);
  EXPECT_TRUE(location_is_synthetic(&marked));
  node_set_location(child, &marked);
  EXPECT_TRUE(location_is_synthetic(node_get_location(child)));
  /* 结构体整体赋值传播。 */
  location_t assigned = *node_get_location(child);
  EXPECT_TRUE(location_is_synthetic(&assigned));
  delete_node(&ast);
  delete_parser(&p);
  delete_allocator(&a);
}

/* ---- 装配协议（US202612160001 T1.6） ---- */

/* "main" 硬编码仅存无编排器直调兜底分支（pipeline_onion_run
   `if (!module)`）：sema 未预挂 module 时 pipeline 自建 "main"。
   既有 pipeline/sema 单测全部走该分支（直调兼容面零改动）。 */
TEST(PipelineAssemblyTest, DirectCallFallbackCreatesMainModule) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a, &p, "var x: i32 = 1i32;\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(sema->module, nullptr);
  node_t *out = pipeline_run(sema, ast);
  ASSERT_NE(out, nullptr);
  EXPECT_FALSE(clux_context_diag_has_error(ctx));
  /* 兜底分支：自建 "main" 并回挂 sema->module。 */
  ASSERT_NE(sema->module, nullptr);
  EXPECT_STREQ(clux_module_get_name(sema->module), "main");
  EXPECT_EQ(clux_context_get_module(ctx, "main"), sema->module);
  /* ast 已被 pass 链消耗，out 归 sema final arena——均不释放 */
  delete_parser(&p);
  sema_destroy(&sema);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* ---- US202612180001 T3.2：prune 层白盒验收（层表位 19，输出期剪枝）----
   四面：
   1. 死根剪除：无消费方的模块级 var 被剪；被调用函数与 main（入口
      豁免）保留；
   2. 豁免/保留面：export 前缀（USE_EXEMPT_EXPORT）与类型声明
      （struct）不剪，未消费函数照剪——豁免面与死根共存互不干扰；
   3. test 孤儿清扫（T3.1 兑现）：test 块入口丢弃后仅被 test 引用的
      函数自然 unused 交 prune 剪除；
   4. registry 缺席 identity：直接调 pass_prune，uses=NULL 时剪枝
      不激活，原树指针直通返回（直调幂等契约）。
   另附 pass_output 零改动断言：prune 尾接后输出期仍纯克隆，final
   与产物 decls 文本一致。 */

/* 面1：helper 被 main 消费保留、main 入口豁免保留、无消费方模块级
   var dead 被剪。管线出口函数名是 $f$N 内部 id（$f 消解归
   pipeline_output），原名文本断言过输出期消解后做。 */
TEST(PipelinePruneTest, PrunesDeadModuleVarKeepsConsumedAndEntry) {
  golden_env_t env;
  golden_env_create(&env);
  parser_t *p = create_parser(env.a,
                              "pr.clux",
                              "func helper(): void {\n"
                              "  return;\n"
                              "}\n"
                              "var dead: i32 = 1i32;\n"
                              "func main(): void {\n"
                              "  helper();\n"
                              "  return;\n"
                              "}\n");
  ASSERT_NE(p, nullptr);
  node_t *ast = parser_read_program(env.a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(vec_get_size(parser_get_error(p)), 0u);
  delete_parser(&p);
  node_t *out = pipeline_run(env.sema, ast);
  ASSERT_NE(out, nullptr);
  EXPECT_FALSE(clux_context_diag_has_error(env.ctx));
  program_t *program = pipeline_output(env.sema, out);
  ASSERT_NE(program, nullptr);
  string_t *text = node_unparse(program_get_decls(program), env.a, nullptr);
  ASSERT_NE(text, nullptr);
  EXPECT_NE(strstr(string_get_data(text), "helper"), nullptr)
      << "consumed function must survive pruning";
  EXPECT_NE(strstr(string_get_data(text), "main"), nullptr)
      << "entry-exempt main must survive pruning";
  EXPECT_EQ(strstr(string_get_data(text), "dead"), nullptr)
      << "unconsumed module-level var must be pruned: "
      << string_get_data(text);
  delete_string(&text);
  delete_program(&program);
  golden_env_destroy(&env);
}

/* 面2：export func（豁免面）与 struct 类型声明保留，未消费函数剪除。
   原名断言同面1 过 pipeline_output 消解后做。 */
TEST(PipelinePruneTest, ExemptExportAndTypeDeclsSurviveDeadFuncPruned) {
  golden_env_t env;
  golden_env_create(&env);
  parser_t *p = create_parser(env.a,
                              "ex.clux",
                              "struct Kept {\n"
                              "  v: i32;\n"
                              "}\n"
                              "export func kept_func(): void {\n"
                              "  return;\n"
                              "}\n"
                              "func gone_func(): void {\n"
                              "  return;\n"
                              "}\n");
  ASSERT_NE(p, nullptr);
  node_t *ast = parser_read_program(env.a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(vec_get_size(parser_get_error(p)), 0u);
  delete_parser(&p);
  node_t *out = pipeline_run(env.sema, ast);
  ASSERT_NE(out, nullptr);
  EXPECT_FALSE(clux_context_diag_has_error(env.ctx));
  program_t *program = pipeline_output(env.sema, out);
  ASSERT_NE(program, nullptr);
  string_t *text = node_unparse(program_get_decls(program), env.a, nullptr);
  ASSERT_NE(text, nullptr);
  EXPECT_NE(strstr(string_get_data(text), "struct Kept"), nullptr)
      << "type declarations are never pruned";
  EXPECT_NE(strstr(string_get_data(text), "kept_func"), nullptr)
      << "export-exempt function must survive pruning";
  EXPECT_EQ(strstr(string_get_data(text), "gone_func"), nullptr)
      << "unconsumed function must be pruned: " << string_get_data(text);
  delete_string(&text);
  delete_program(&program);
  golden_env_destroy(&env);
}

/* 面3：test 块入口丢弃后，仅被 test 引用的 only_tests 自然 unused，
   prune 输出期剪除——T3.1 孤儿清扫的完整断言在此兑现。 */
TEST(PipelinePruneTest, TestOnlyOrphanFuncIsSweptByPrune) {
  golden_env_t env;
  golden_env_create(&env);
  parser_t *p = create_parser(env.a,
                              "ts.clux",
                              "func only_tests(): void {\n"
                              "  return;\n"
                              "}\n"
                              "test \"t\" {\n"
                              "  only_tests();\n"
                              "}\n");
  ASSERT_NE(p, nullptr);
  node_t *ast = parser_read_program(env.a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(vec_get_size(parser_get_error(p)), 0u);
  delete_parser(&p);
  node_t *out = pipeline_run(env.sema, ast);
  ASSERT_NE(out, nullptr);
  EXPECT_FALSE(clux_context_diag_has_error(env.ctx));
  string_t *text = node_unparse(out, env.a, nullptr);
  ASSERT_NE(text, nullptr);
  EXPECT_EQ(strstr(string_get_data(text), "only_tests"), nullptr)
      << "func referenced only by a dropped test block must be pruned: "
      << string_get_data(text);
  EXPECT_EQ(strstr(string_get_data(text), "\"t\""), nullptr)
      << "no test block may survive the pipeline";
  delete_string(&text);
  golden_env_destroy(&env);
}

/* 面4：registry 缺席（uses=NULL）直接调 pass_prune——剪枝不激活，
   输入树指针原样直通返回（幂等 identity，不产生诊断）。 */
TEST(PipelinePruneTest, IdentityWhenRegistryAbsent) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  pass_arena_t *arena = pass_arena_create(a, 1);
  ASSERT_NE(arena, nullptr);
  parser_t *p;
  node_t *ast = parse_clux(a, &p, "var x: i32 = 1i32;\n");
  ASSERT_NE(ast, nullptr);
  pipe_ctx_t pctx;
  memset(&pctx, 0, sizeof(pctx));
  pctx.arena = arena;
  pctx.engine = ctx;
  pctx.uses = nullptr;
  pctx.sema = nullptr;
  EXPECT_EQ(pass_prune(&pctx, ast), ast);
  EXPECT_FALSE(clux_context_diag_has_error(ctx));
  delete_node(&ast);
  pass_arena_destroy(&arena);
  delete_parser(&p);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* pass_output 零改动：prune 尾接后输出期仍纯克隆——final 与产物 decls
   unparse 文本逐字节一致，prune 剪除断言在两侧同时成立。 */
TEST(PipelinePruneTest, PassOutputClonesPrunedTreeUnchanged) {
  golden_env_t env;
  golden_env_create(&env);
  parser_t *p = create_parser(env.a,
                              "po.clux",
                              "export var s: i32 = 1i32;\n"
                              "func gone(): void {\n"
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
  string_t *final_text = node_unparse(final, env.a, nullptr);
  ASSERT_NE(final_text, nullptr);
  string_t *decls_text = node_unparse(decls, env.a, nullptr);
  ASSERT_NE(decls_text, nullptr);
  EXPECT_STREQ(string_get_data(decls_text), string_get_data(final_text))
      << "pass_output must remain a pure clone after prune was appended";
  EXPECT_EQ(strstr(string_get_data(final_text), "gone"), nullptr)
      << "unconsumed func must be pruned before output";
  EXPECT_NE(strstr(string_get_data(final_text), "export var s: i32 = 1i32;"),
            nullptr);
  delete_string(&decls_text);
  delete_string(&final_text);
  delete_program(&program);
  golden_env_destroy(&env);
}

/* orchestrate 预挂 sema->module（文件 stem 命名）后 pipeline 入口
   发现已挂则原样使用（指针不变），不再触发 "main" 自建。 */
TEST(PipelineAssemblyTest, PremountedModuleUsedAsIs) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  clux_module_t *m = clux_context_create_module(ctx, "custom", nullptr);
  ASSERT_NE(m, nullptr);
  sema->module = m;
  parser_t *p;
  node_t *ast = parse_clux(a, &p, "var x: i32 = 1i32;\n");
  ASSERT_NE(ast, nullptr);
  node_t *out = pipeline_run(sema, ast);
  ASSERT_NE(out, nullptr);
  EXPECT_FALSE(clux_context_diag_has_error(ctx));
  /* 预挂模块原样使用：同一指针，"main" 不被自建。 */
  EXPECT_EQ(sema->module, m);
  EXPECT_EQ(clux_context_get_module(ctx, "custom"), m);
  EXPECT_EQ(clux_context_get_module(ctx, "main"), nullptr);
  /* ast 已被 pass 链消耗，out 归 sema final arena——均不释放 */
  delete_parser(&p);
  sema_destroy(&sema);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

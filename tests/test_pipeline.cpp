/* sema 归一化管线 B0 骨架批单测（US202611280001 delta-design 2.2）。
   覆盖：identity 链恒等移交 / run_upto 截断与越界 / run_seq 快速
   失败（含 diag 产生）/ arena 链交替（serial 单调 + identity 空壳）/
   synth_seq 每 pass 语义域隔离 / pass_verify 契约表框架 /
   pipeline_output 纯克隆（T11 实装）/ location synthetic 来源标记传播。
   golden 文本→文本断言见 sema_golden.h（golden_pass 用例在本文件
   末段冒烟，per-pass 专属用例随 T2+ 各批落 test_pass_sN.cpp）。 */
#include "sema_golden.h"

#include "core/location.h"
#include "sema/pass_ctx.h"
#include "sema/verify.h"
#include <gtest/gtest.h>

static node_t *parse_clux(allocator_t *a, parser_t **p, const char *src) {
  *p = create_parser(a, "test.clux", src);
  return parser_read_program(a, *p);
}

/* ---- stub pass 工具（测试 seam 专用） ---- */

static int g_seq_calls = 0;

static node_t *seq_counting_pass(pipe_ctx_t *ctx, node_t *tree) {
  (void)ctx;
  g_seq_calls++;
  return tree;
}

static node_t *seq_failing_pass(pipe_ctx_t *ctx, node_t *tree) {
  (void)ctx;
  (void)tree;
  g_seq_calls++;
  return NULL; /* 不自报错误：runner 须补管线级诊断 */
}

static int g_arena_probes = 0;
static int g_arena_serials[8];
static size_t g_arena_blocks[8];

static node_t *arena_probe_pass(pipe_ctx_t *ctx, node_t *tree) {
  g_arena_serials[g_arena_probes] = pass_arena_serial(ctx->arena);
  g_arena_blocks[g_arena_probes] = pass_arena_block_count(ctx->arena);
  g_arena_probes++;
  return tree;
}

static char g_synth_names[2][2][64];

static node_t *synth_probe_pass(pipe_ctx_t *ctx, node_t *tree) {
  int slot = ctx->pass_id - 1; /* 注入 id 1/2 区分两个 pass 语义域 */
  for (int k = 0; k < 2; k++) {
    char *name = pass_synth_name(ctx, "$defer");
    snprintf(g_synth_names[slot][k],
             sizeof(g_synth_names[slot][k]),
             "%s",
             name ? name : "(null)");
  }
  return tree;
}

/* ---- runner 协议 ---- */

/* T2 起语义期实装契约：phase_a 深克隆产固化新树（out != ast），
   输入树被链消耗（不可再释放）、产物归 final arena（不逐释）；
   零变换时 unparse 文本恒等。T7a 起挂载器改写函数名/显式化 var，
   故 fixture 取挂载中性形态（无函数 + 已显式 var）。 */
TEST(PipelineRunTest, PhaseAProducesFreshEquiformTree) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a, &p, "var x: i32 = 1i32;\n");
  ASSERT_NE(ast, nullptr);
  string_t *before = node_unparse(ast, a, nullptr);
  node_t *out = pipeline_run(sema, ast);
  ASSERT_NE(out, nullptr);
  /* 不比较 out != ast：ast 已被 phase_a delete_node 释放，后续 pass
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

/* run_upto 截断：T1.4 起表位 1 phase_a / 2 typecheck（check-1 出列），
   last_pass_id=4 只跑表位 1..4（phase_a 产新树消耗输入，越界 id 全被
   拒并产生诊断——越界拒绝不消耗树）。 */
TEST(PipelineRunTest, RunUptoBounds) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a, &p, "var x = 1;\n");
  ASSERT_NE(ast, nullptr);
  EXPECT_EQ(pipeline_pass_count(), 9);
  EXPECT_STREQ(pipeline_pass_name(1), "phase_a");
  EXPECT_STREQ(pipeline_pass_name(8), "phase_c");
  /* E-0（US202612080001）：OUT/#out 标注擦除趟，检查期后、输出前。 */
  EXPECT_STREQ(pipeline_pass_name(9), "erase_out");
  EXPECT_EQ(pipeline_pass_name(0), nullptr);
  EXPECT_EQ(pipeline_pass_name(10), nullptr);
  node_t *out = pipeline_run_upto(sema, ast, 4);
  ASSERT_NE(out, nullptr);
  /* ast 已被链消耗释放，out != ast 指针比较无语义（同上注释）。 */
  EXPECT_FALSE(clux_context_diag_has_error(ctx));
  /* ast 所有权已转移进管线；越界用例用新树（被拒不消耗）。 */
  parser_t *p2;
  node_t *ast2 = parse_clux(a, &p2, "var x = 1;\n");
  ASSERT_NE(ast2, nullptr);
  EXPECT_EQ(pipeline_run_upto(sema, ast2, 0), nullptr);
  EXPECT_EQ(pipeline_run_upto(sema, ast2, pipeline_pass_count() + 1), nullptr);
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

/* 快速失败：失败 pass 之后的 pass 不再执行；runner 对未自报的失败
   补管线级诊断（不级联 pass 内错误）。 */
TEST(PipelineRunTest, SeqFastFailStopsChain) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a, &p, "var x: i32 = 1i32;\n");
  ASSERT_NE(ast, nullptr);
  int ids[3] = {1, 2, 3};
  pass_fn fns[3] = {seq_counting_pass, seq_failing_pass, seq_counting_pass};
  g_seq_calls = 0;
  EXPECT_EQ(pipeline_run_seq(sema, ast, ids, fns, 3), nullptr);
  EXPECT_EQ(g_seq_calls, 2); /* 第 3 个 pass 未执行 */
  EXPECT_TRUE(clux_context_diag_has_error(ctx));
  EXPECT_GE(clux_context_diag_count(ctx), 1u);
  delete_node(&ast);
  delete_parser(&p);
  sema_destroy(&sema);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* arena 链交替：逐 pass arena serial 单调递增、每 pass 独立 arena、
   identity 阶段空壳（零块登记）；调用返回即链清空（销毁路径交由
   ASAN 验证）。 */
TEST(PipelineRunTest, ArenaChainAlternation) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a, &p, "var x: i32 = 1i32;\n");
  ASSERT_NE(ast, nullptr);
  int ids[4] = {1, 2, 3, 4};
  pass_fn fns[4] = {
      arena_probe_pass, arena_probe_pass, arena_probe_pass, arena_probe_pass};
  g_arena_probes = 0;
  node_t *out = pipeline_run_seq(sema, ast, ids, fns, 4);
  EXPECT_EQ(out, ast);
  ASSERT_EQ(g_arena_probes, 4);
  for (int idx = 0; idx < 4; idx++) {
    EXPECT_EQ(g_arena_serials[idx], idx) << "serial must be monotonic";
    EXPECT_EQ(g_arena_blocks[idx], 0u) << "identity pass must not produce";
  }
  delete_node(&ast);
  delete_parser(&p);
  sema_destroy(&sema);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* synth_seq 语义域隔离：两个 pass 各自从 1 起号，同名前缀不跨 pass
   撞号（合成名内容须在 arena 销毁前拷出再断言）。 */
TEST(PipelineRunTest, SynthSeqIsolatedPerPass) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p;
  node_t *ast = parse_clux(a, &p, "var x: i32 = 1i32;\n");
  ASSERT_NE(ast, nullptr);
  int ids[2] = {1, 2};
  pass_fn fns[2] = {synth_probe_pass, synth_probe_pass};
  ASSERT_NE(pipeline_run_seq(sema, ast, ids, fns, 2), nullptr);
  EXPECT_STREQ(g_synth_names[0][0], "$defer$1");
  EXPECT_STREQ(g_synth_names[0][1], "$defer$2");
  EXPECT_STREQ(g_synth_names[1][0], "$defer$1"); /* 第二 pass 独立重起 */
  EXPECT_STREQ(g_synth_names[1][1], "$defer$2");
  delete_node(&ast);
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
     分支见 diag 用例（test_pipeline.cpp 骨架单测已有 run_seq 覆盖）。 */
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
  /* T1.4 起字面量初值 var 全显式化契约随 check-1 出列到表位 2 typecheck
     出口——fixture 取已显式形态，全部 pass 边界均为 OK。 */
  node_t *ast = parse_clux(a, &p, "var x: i32 = 1i32;\n");
  ASSERT_NE(ast, nullptr);
  node_t *child = (node_t *)vec_get(node_get_children(ast), 0);
  ASSERT_NE(child, nullptr);
  for (int pass_id = 1; pass_id <= pipeline_pass_count(); pass_id++) {
    EXPECT_EQ(pass_verify(pass_id, ast), PASS_VERIFY_OK);
    EXPECT_EQ(pass_verify(pass_id, NULL), PASS_VERIFY_NULL_TREE);
    EXPECT_EQ(pass_verify(pass_id, child), PASS_VERIFY_BAD_ROOT);
  }
  EXPECT_EQ(pass_verify(0, ast), PASS_VERIFY_BAD_ID);
  /* 输出期在契约表有表位（产物形态在 pipeline_output 内校验），合法
     id 上限是表行数 10（T1.4 含 typecheck 与 E-0 擦除趟），非 runner
     编排数 9。 */
  EXPECT_EQ(pass_verify(10, ast), PASS_VERIFY_OK);
  EXPECT_EQ(pass_verify(11, ast), PASS_VERIFY_BAD_ID);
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

/* ---- golden 冒烟（golden_pass 全链路：parse 门禁 + 截断 +
   产物树断言 + unparse 精确比对 + roundtrip 幂等） ---- */

TEST(PipelineGoldenTest, PhaseAKeepShapeGoldenSmoke) {
  golden_env_t env;
  golden_env_create(&env);
  /* T7 起取 N2 退化形态：模块级零捕获函数同退化（var + struct +
     callee 三件套，$callee 首字段）；$ 合成名不可再解析，关
     roundtrip。 */
  golden_pass(&env,
              "func main(): void { var x = 1; }\n",
              "var $f$1: $closure$1 = .$closure$1{$callee = $f$1};\n"
              "struct $closure$1 {\n"
              "  $callee: func (*$closure$1) -> void;\n"
              "}\n"
              "func $f$1($env: *$closure$1): void {\n"
              "  var x: i32 = 1i32;\n"
              "}\n",
              8,
              /*roundtrip=*/false);
  golden_pass(&env, "var x = 1;\n", "var x: i32 = 1i32;\n", 3);
  golden_env_destroy(&env);
}

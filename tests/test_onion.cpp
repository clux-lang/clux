/* sema 洋葱引擎 T1.1 引擎级单测（US202612090001 delta-design §2.1-§2.4/
   §5.1-§5.2；delta-spec 5.18.1-5.18.3）。纯引擎黑盒：不接真实管线层——
   层体/钩刀/谓词均为本文件桩，观测通道走文件级 g_probe（真实
   pipe_ctx_t 定稿于 pass_ctx.h，其字段是管线实况通道无测试观测位，
   故桩层读文件级状态、ctx 传零值实例）。经 trace 与计数分配器断言
   执行序及所有权。覆盖：pkg 按值交接与 PKG_NULL 直传 / next 游标
   耗尽直传 / 嵌套下行+逆序回栈 / wrap 夹心序与 verify 继承指名 /
   fixpoint 回跳收敛与轮上限段内失败 / 点名截断 run_upto（中段截断、
   末层名全链、未知名拒绝不消费） / 失败 unwind 自清（层失败与
   verify 违约、缺契约三通道）。块数守恒（g_live_blocks 归零基线）
   即泄漏可观测面。 */

#include "sema/onion.h"

#include <gtest/gtest.h>
#include <stdio.h>
#include <string.h>

/* ---- 文件级观测状态：桩层/钩刀/谓词共用的测试通道 ---- */

struct probe_state_t {
  char trace[512];          /* 执行序观测：tag; 逐段追加 */
  int converge_checks;      /* 收敛谓词被调次数 */
  int converge_at;          /* 第几次检查起判收敛；-1 = 恒不收敛 */
  int verify_calls;         /* verify 钩刀被调次数 */
  char verify_names[4][32]; /* 逐次收到的层名（指名语义） */
  bool verify_verdict;      /* 钩刀返回值（false = 违约） */
  int layer_calls;          /* fixpoint 段内层被调计数 */
  int fail_on_round;        /* 段内层第 N 次调用起失败；0 = 不失败 */
  bool inner_passthrough;   /* 末层 call_next 返回与入参同 ast */
  bool layer_invoked;       /* 任意层体被调用过（PKG_NULL 直传不分派面） */
};

static probe_state_t g_probe;

static void probe_reset() {
  memset(&g_probe, 0, sizeof(g_probe));
  g_probe.verify_verdict = true;
  g_probe.converge_at = 1;
}

static void trace_add(const char *tag) {
  size_t len = strlen(g_probe.trace);
  snprintf(g_probe.trace + len, sizeof(g_probe.trace) - len, "%s;", tag);
}

/* 真实 pipe_ctx_t 零值实例：引擎只透传指针、不触碰字段；观测走
   g_probe。 */
static pipe_ctx_t make_ctx() {
  probe_reset();
  pipe_ctx_t ctx;
  memset(&ctx, 0, sizeof(ctx));
  return ctx;
}

/* ---- 计数分配器：块数守恒断言通道 ---- */

static int g_live_blocks;

static void *counting_malloc(size_t size) {
  void *ptr = malloc(size);
  if (ptr) {
    g_live_blocks++;
  }
  return ptr;
}

static void counting_free(void *ptr) {
  if (ptr) {
    g_live_blocks--;
  }
  free(ptr);
}

/* pkg 工厂：树经 arena 门面分配——onion_pkg_destroy 整批释放即块数
   归零（零逐节点销毁纪律的可观测形态）。 */
static pkg_t make_pkg(allocator_t *alloc, int serial) {
  pass_arena_t *arena = pass_arena_create(alloc, serial);
  allocator_t *facade = pass_arena_facade(arena);
  node_t *node = create_node(facade, CLUX_NODE_PROGRAM);
  return pkg_t{node, arena, false};
}

/* ---- 桩层 / 钩刀 / 谓词 ---- */

static bool verify_probe(pipe_ctx_t *ctx, const char *name, pkg_t out) {
  (void)ctx;
  (void)out;
  if (g_probe.verify_calls < 4) {
    snprintf(g_probe.verify_names[g_probe.verify_calls],
             sizeof(g_probe.verify_names[0]),
             "%s",
             name);
  }
  g_probe.verify_calls++;
  return g_probe.verify_verdict;
}

static pkg_t layer_identity(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  (void)ctx;
  (void)next;
  return in; /* do_nothing：直传（所有权原样交出） */
}

static pkg_t
layer_invoked_identity(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  g_probe.layer_invoked = true;
  return layer_identity(ctx, in, next);
}

/* 三层夹心桩：before 段 trace 下行、after 段逆序回栈（§5.1）；next
   返回 PKG_NULL 时跳过 after 变换直传失败（§5.2 层体纪律）。 */
static pkg_t layer_a(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  (void)ctx;
  g_probe.layer_invoked = true;
  trace_add("A-in");
  pkg_t out = onion_call_next(next, in);
  if (pkg_is_null(out)) {
    return PKG_NULL;
  }
  trace_add("A-out");
  return out;
}

static pkg_t layer_b(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  (void)ctx;
  trace_add("B-in");
  pkg_t out = onion_call_next(next, in);
  if (pkg_is_null(out)) {
    return PKG_NULL;
  }
  trace_add("B-out");
  return out;
}

/* 末层：call_next 触达游标耗尽——返回必须与入参同包直传 */
static pkg_t layer_c(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  (void)ctx;
  trace_add("C-in");
  pkg_t out = onion_call_next(next, in);
  g_probe.inner_passthrough = (out.ast == in.ast && out.arena == in.arena);
  if (pkg_is_null(out)) {
    return PKG_NULL;
  }
  trace_add("C-out");
  return out;
}

static pkg_t layer_fail(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  (void)next;
  trace_add("fail");
  return onion_pkg_destroy(ctx, in); /* 层先销毁持有 pkg 后失败（§5.2） */
}

static pkg_t hook_before(pipe_ctx_t *ctx, pkg_t in) {
  (void)ctx;
  trace_add("w-before");
  return in;
}

static pkg_t hook_after(pipe_ctx_t *ctx, pkg_t in) {
  (void)ctx;
  trace_add("w-after");
  return in;
}

static pkg_t layer_core(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  (void)ctx;
  (void)next;
  trace_add("core");
  g_probe.layer_invoked = true;
  return in;
}

/* fixpoint 段内层：每轮被调；须 call_next 触达 END 哨兵驱动轮循环 */
static pkg_t layer_x(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  (void)ctx;
  trace_add("x");
  g_probe.layer_calls++;
  if (g_probe.fail_on_round && g_probe.layer_calls >= g_probe.fail_on_round) {
    return onion_pkg_destroy(ctx, in); /* 段内失败：自毁后 PKG_NULL */
  }
  return onion_call_next(next, in);
}

static bool converge_probe(pipe_ctx_t *ctx) {
  (void)ctx;
  g_probe.converge_checks++;
  if (g_probe.converge_at < 0) {
    return false; /* 恒不收敛：轮上限路径 */
  }
  return g_probe.converge_checks >= g_probe.converge_at;
}

/* ---- pkg 按值协议（5.18.1） ---- */

TEST(OnionEngineTest, PkgHandoffValueSemantics) {
  int base = g_live_blocks; /* 基线不含 allocator 本体（见末尾 delete） */
  allocator_t *alloc = create_allocator(counting_malloc, counting_free);
  onion_t *onion = onion_create(alloc);
  onion_install(onion, "identity", layer_identity);
  onion_layer_set_verify(onion, "identity", verify_probe);
  pipe_ctx_t ctx = make_ctx();
  pkg_t in = make_pkg(alloc, 1);
  node_t *in_ast = in.ast;
  pass_arena_t *in_arena = in.arena;
  pkg_t out = onion_run(onion, &ctx, in);
  ASSERT_FALSE(pkg_is_null(out));
  EXPECT_EQ(out.ast, in_ast);         /* 直传层：树指针恒等 */
  EXPECT_EQ(out.arena, in_arena);     /* 包整体恒等（ast+arena 同进同出） */
  EXPECT_EQ(g_probe.verify_calls, 1); /* 层边界契约经 verify 钩刀 */
  onion_pkg_destroy(&ctx, out);       /* 产物所有权归调用方：销毁即块数归零 */
  onion_destroy(&onion);
  delete_allocator(&alloc); /* allocator 本体也走计数通道：一并归零 */
  EXPECT_EQ(g_live_blocks, base);
}

TEST(OnionEngineTest, NullPkgInPassthroughNoLayer) {
  int base = g_live_blocks;
  allocator_t *alloc = create_allocator(counting_malloc, counting_free);
  onion_t *onion = onion_create(alloc);
  onion_install(onion, "identity", layer_invoked_identity);
  onion_layer_set_verify(onion, "identity", verify_probe);
  pipe_ctx_t ctx = make_ctx();
  pkg_t out = onion_run(onion, &ctx, PKG_NULL);
  EXPECT_TRUE(pkg_is_null(out));
  EXPECT_FALSE(g_probe.layer_invoked); /* 失败包不分派层（下游不执行） */
  onion_destroy(&onion);
  delete_allocator(&alloc);
  EXPECT_EQ(g_live_blocks, base);
}

TEST(OnionEngineTest, EmptyOnionPassthrough) {
  int base = g_live_blocks;
  allocator_t *alloc = create_allocator(counting_malloc, counting_free);
  onion_t *onion = onion_create(alloc);
  pipe_ctx_t ctx = make_ctx();
  pkg_t in = make_pkg(alloc, 2);
  node_t *in_ast = in.ast;
  pkg_t out = onion_run(onion, &ctx, in);
  ASSERT_FALSE(pkg_is_null(out));
  EXPECT_EQ(out.ast, in_ast);
  onion_pkg_destroy(&ctx, out);
  onion_destroy(&onion);
  delete_allocator(&alloc);
  EXPECT_EQ(g_live_blocks, base);
}

/* ---- 栈游标与执行序（5.18.2 规则 4） ---- */

TEST(OnionEngineTest, DirectExhaustedCursorPassthrough) {
  pipe_ctx_t ctx = make_ctx();
  pkg_t in = pkg_t{nullptr, nullptr, false};
  in.ast = (node_t *)0x1; /* 游标耗尽原语不解引用 pkg，哨兵指针即可 */
  layer_next_t exhausted = {nullptr, 0, 0, &ctx};
  pkg_t out = onion_call_next(&exhausted, in);
  EXPECT_EQ(out.ast, in.ast); /* 耗尽 = in 直传 */
}

TEST(OnionEngineTest, NestedDescentAndReverseReturn) {
  int base = g_live_blocks;
  allocator_t *alloc = create_allocator(counting_malloc, counting_free);
  onion_t *onion = onion_create(alloc);
  onion_install(onion, "a", layer_a);
  onion_install(onion, "b", layer_b);
  onion_install(onion, "c", layer_c);
  onion_layer_set_verify(onion, "a", verify_probe);
  onion_layer_set_verify(onion, "b", verify_probe);
  onion_layer_set_verify(onion, "c", verify_probe);
  pipe_ctx_t ctx = make_ctx();
  pkg_t out = onion_run(onion, &ctx, make_pkg(alloc, 3));
  ASSERT_FALSE(pkg_is_null(out));
  /* before 段递归下行（安装序）→ after 段逆序回栈（§5.1）*/
  EXPECT_STREQ(g_probe.trace, "A-in;B-in;C-in;C-out;B-out;A-out;");
  EXPECT_TRUE(g_probe.inner_passthrough); /* 末层 call_next 即耗尽直传 */
  onion_pkg_destroy(&ctx, out);
  onion_destroy(&onion);
  delete_allocator(&alloc);
  EXPECT_EQ(g_live_blocks, base);
}

/* ---- wrap 套皮（5.18.3 规则 8） ---- */

TEST(OnionEngineTest, WrapSandwichOrderAndVerifyInheritance) {
  int base = g_live_blocks;
  allocator_t *alloc = create_allocator(counting_malloc, counting_free);
  onion_t *onion = onion_create(alloc);
  onion_install(onion, "core", layer_core);
  onion_layer_set_verify(onion, "core", verify_probe);
  onion_wrap(onion, "core", "core.logged", hook_before, hook_after);
  pipe_ctx_t ctx = make_ctx();
  pkg_t out = onion_run(onion, &ctx, make_pkg(alloc, 4));
  ASSERT_FALSE(pkg_is_null(out));
  EXPECT_STREQ(g_probe.trace, "w-before;core;w-after;"); /* 夹心序 */
  /* 契约继承：verify 仍触发且指名合成层名 */
  EXPECT_EQ(g_probe.verify_calls, 1);
  EXPECT_STREQ(g_probe.verify_names[0], "core.logged");
  onion_pkg_destroy(&ctx, out);
  onion_destroy(&onion);
  delete_allocator(&alloc);
  EXPECT_EQ(g_live_blocks, base);
}

TEST(OnionEngineTest, WrapInnerFailureSkipsAfter) {
  int base = g_live_blocks;
  allocator_t *alloc = create_allocator(counting_malloc, counting_free);
  onion_t *onion = onion_create(alloc);
  onion_install(onion, "f", layer_fail);
  onion_layer_set_verify(onion, "f", verify_probe);
  onion_wrap(onion, "f", "f.logged", hook_before, hook_after);
  pipe_ctx_t ctx = make_ctx();
  pkg_t out = onion_run(onion, &ctx, make_pkg(alloc, 5));
  EXPECT_TRUE(pkg_is_null(out));
  EXPECT_STREQ(g_probe.trace,
               "w-before;fail;");     /* before 跑、fail 自毁、after 跳过 */
  EXPECT_EQ(g_probe.verify_calls, 0); /* 失败路径不查契约 */
  onion_destroy(&onion);
  delete_allocator(&alloc);
  EXPECT_EQ(g_live_blocks, base); /* 失败层已自毁：无泄漏 */
}

/* ---- 失败 unwind（§5.2） ---- */

TEST(OnionEngineTest, UnwindSkipsOuterAfterAndLeaksNothing) {
  int base = g_live_blocks;
  allocator_t *alloc = create_allocator(counting_malloc, counting_free);
  onion_t *onion = onion_create(alloc);
  onion_install(onion, "a", layer_a);
  onion_install(onion, "fail", layer_fail);
  onion_layer_set_verify(onion, "a", verify_probe);
  onion_layer_set_verify(onion, "fail", verify_probe);
  pipe_ctx_t ctx = make_ctx();
  pkg_t out = onion_run(onion, &ctx, make_pkg(alloc, 6));
  EXPECT_TRUE(pkg_is_null(out));
  EXPECT_STREQ(g_probe.trace, "A-in;fail;"); /* 外层跳过 after 直传失败 */
  onion_destroy(&onion);
  delete_allocator(&alloc);
  EXPECT_EQ(g_live_blocks, base);
}

TEST(OnionEngineTest, VerifyViolationDestroysAtBoundary) {
  int base = g_live_blocks;
  allocator_t *alloc = create_allocator(counting_malloc, counting_free);
  onion_t *onion = onion_create(alloc);
  onion_install(onion, "identity", layer_identity);
  onion_layer_set_verify(onion, "identity", verify_probe);
  pipe_ctx_t ctx = make_ctx();
  g_probe.verify_verdict = false; /* 违约 */
  pkg_t out = onion_run(onion, &ctx, make_pkg(alloc, 7));
  EXPECT_TRUE(pkg_is_null(out));
  EXPECT_EQ(g_probe.verify_calls, 1);
  onion_destroy(&onion);
  delete_allocator(&alloc);
  EXPECT_EQ(g_live_blocks, base); /* 违约边界销毁持有包：无泄漏 */
}

TEST(OnionEngineTest, MissingContractFailsFast) {
  int base = g_live_blocks;
  allocator_t *alloc = create_allocator(counting_malloc, counting_free);
  onion_t *onion = onion_create(alloc);
  onion_install(onion, "identity", layer_identity);
  /* 故意不接 verify：缺契约 = 违约（§6 风险 3：防漏挂静默通过） */
  pipe_ctx_t ctx = make_ctx();
  pkg_t out = onion_run(onion, &ctx, make_pkg(alloc, 8));
  EXPECT_TRUE(pkg_is_null(out));
  onion_destroy(&onion);
  delete_allocator(&alloc);
  EXPECT_EQ(g_live_blocks, base);
}

/* ---- 点名截断运行（§4.2，T1.6 调试 golden seam） ---- */

TEST(OnionEngineTest, RunUptoTruncatesAfterNamedLayer) {
  int base = g_live_blocks;
  allocator_t *alloc = create_allocator(counting_malloc, counting_free);
  onion_t *onion = onion_create(alloc);
  onion_install(onion, "a", layer_a);
  onion_install(onion, "b", layer_b);
  onion_install(onion, "c", layer_c);
  onion_layer_set_verify(onion, "a", verify_probe);
  onion_layer_set_verify(onion, "b", verify_probe);
  onion_layer_set_verify(onion, "c", verify_probe);
  pipe_ctx_t ctx = make_ctx();
  pkg_t out = onion_run_upto(onion, &ctx, make_pkg(alloc, 14), "b");
  ASSERT_FALSE(pkg_is_null(out));
  /* 截到 b（含 b）：c 不执行，b 即末层（其 call_next 耗尽直传） */
  EXPECT_STREQ(g_probe.trace, "A-in;B-in;B-out;A-out;");
  EXPECT_EQ(g_probe.verify_calls, 2); /* c 的边界契约不触发 */
  onion_pkg_destroy(&ctx, out);
  onion_destroy(&onion);
  delete_allocator(&alloc);
  EXPECT_EQ(g_live_blocks, base);
}

TEST(OnionEngineTest, RunUptoLastNameRunsFullChain) {
  int base = g_live_blocks;
  allocator_t *alloc = create_allocator(counting_malloc, counting_free);
  onion_t *onion = onion_create(alloc);
  onion_install(onion, "a", layer_a);
  onion_install(onion, "b", layer_b);
  onion_install(onion, "c", layer_c);
  onion_layer_set_verify(onion, "a", verify_probe);
  onion_layer_set_verify(onion, "b", verify_probe);
  onion_layer_set_verify(onion, "c", verify_probe);
  pipe_ctx_t ctx = make_ctx();
  pkg_t in = make_pkg(alloc, 15);
  node_t *in_ast = in.ast;
  pass_arena_t *in_arena = in.arena;
  pkg_t out = onion_run_upto(onion, &ctx, in, "c");
  ASSERT_FALSE(pkg_is_null(out));
  EXPECT_STREQ(g_probe.trace, "A-in;B-in;C-in;C-out;B-out;A-out;");
  EXPECT_EQ(out.ast, in_ast);     /* 末层名 = 全链：与 onion_run 同产物 */
  EXPECT_EQ(out.arena, in_arena); /* 直传层包整体恒等 */
  onion_pkg_destroy(&ctx, out);
  onion_destroy(&onion);
  delete_allocator(&alloc);
  EXPECT_EQ(g_live_blocks, base);
}

TEST(OnionEngineTest, RunUptoUnknownNameRejectsWithoutConsuming) {
  int base = g_live_blocks;
  allocator_t *alloc = create_allocator(counting_malloc, counting_free);
  onion_t *onion = onion_create(alloc);
  onion_install(onion, "a", layer_invoked_identity);
  onion_layer_set_verify(onion, "a", verify_probe);
  pipe_ctx_t ctx = make_ctx();
  pkg_t in = make_pkg(alloc, 16);
  pkg_t out = onion_run_upto(onion, &ctx, in, "missing");
  EXPECT_TRUE(pkg_is_null(out));   /* 未知名 = 拒绝 */
  EXPECT_STREQ(g_probe.trace, ""); /* 任何层体不执行 */
  EXPECT_FALSE(g_probe.layer_invoked);
  onion_pkg_destroy(&ctx, in); /* 输入未被消费：调用方自毁 */
  onion_destroy(&onion);
  pkg_t out2 = onion_run_upto(onion, &ctx, PKG_NULL, NULL);
  EXPECT_TRUE(pkg_is_null(out2)); /* 参数缺席同拒绝语义 */
  delete_allocator(&alloc);
  EXPECT_EQ(g_live_blocks, base); /* 拒绝路径零泄漏 */
}

/* ---- fixpoint 一等机制（5.18.3 规则 9 / §2.4） ---- */

TEST(OnionEngineTest, FixpointRepeatsUntilConverged) {
  int base = g_live_blocks;
  allocator_t *alloc = create_allocator(counting_malloc, counting_free);
  onion_t *onion = onion_create(alloc);
  onion_fixpoint_begin(onion, "generic", 5, converge_probe);
  onion_install(onion, "x", layer_x);
  onion_fixpoint_end(onion);
  onion_layer_set_verify(onion, "x", verify_probe);
  pipe_ctx_t ctx = make_ctx();
  g_probe.converge_at = 3; /* 第 3 次检查起收敛 */
  pkg_t out = onion_run(onion, &ctx, make_pkg(alloc, 9));
  ASSERT_FALSE(pkg_is_null(out));
  EXPECT_STREQ(g_probe.trace, "x;x;x;"); /* 两轮回跳 + 收敛轮 */
  EXPECT_EQ(g_probe.converge_checks, 3);
  EXPECT_EQ(g_probe.layer_calls, 3);
  onion_pkg_destroy(&ctx, out);
  onion_destroy(&onion);
  delete_allocator(&alloc);
  EXPECT_EQ(g_live_blocks, base);
}

TEST(OnionEngineTest, FixpointImmediateConvergeSinglePass) {
  int base = g_live_blocks;
  allocator_t *alloc = create_allocator(counting_malloc, counting_free);
  onion_t *onion = onion_create(alloc);
  onion_fixpoint_begin(onion, "generic", 5, converge_probe);
  onion_install(onion, "x", layer_x);
  onion_fixpoint_end(onion);
  onion_layer_set_verify(onion, "x", verify_probe);
  pipe_ctx_t ctx = make_ctx();
  g_probe.converge_at = 1; /* 首查即收敛：单轮 */
  pkg_t out = onion_run(onion, &ctx, make_pkg(alloc, 10));
  ASSERT_FALSE(pkg_is_null(out));
  EXPECT_STREQ(g_probe.trace, "x;");
  EXPECT_EQ(g_probe.converge_checks, 1);
  onion_pkg_destroy(&ctx, out);
  onion_destroy(&onion);
  delete_allocator(&alloc);
  EXPECT_EQ(g_live_blocks, base);
}

TEST(OnionEngineTest, FixpointNullConvergeMeansSinglePass) {
  int base = g_live_blocks;
  allocator_t *alloc = create_allocator(counting_malloc, counting_free);
  onion_t *onion = onion_create(alloc);
  onion_fixpoint_begin(onion, "generic", 5, nullptr); /* 恒收敛 */
  onion_install(onion, "x", layer_x);
  onion_fixpoint_end(onion);
  onion_layer_set_verify(onion, "x", verify_probe);
  pipe_ctx_t ctx = make_ctx();
  pkg_t out = onion_run(onion, &ctx, make_pkg(alloc, 11));
  ASSERT_FALSE(pkg_is_null(out));
  EXPECT_STREQ(g_probe.trace, "x;");
  onion_pkg_destroy(&ctx, out);
  onion_destroy(&onion);
  delete_allocator(&alloc);
  EXPECT_EQ(g_live_blocks, base);
}

TEST(OnionEngineTest, FixpointRoundLimitFails) {
  int base = g_live_blocks;
  allocator_t *alloc = create_allocator(counting_malloc, counting_free);
  onion_t *onion = onion_create(alloc);
  onion_fixpoint_begin(onion, "generic", 2, converge_probe);
  onion_install(onion, "x", layer_x);
  onion_fixpoint_end(onion);
  onion_layer_set_verify(onion, "x", verify_probe);
  pipe_ctx_t ctx = make_ctx();
  g_probe.converge_at = -1; /* 恒不收敛：2 轮后达上限 */
  pkg_t out = onion_run(onion, &ctx, make_pkg(alloc, 12));
  EXPECT_TRUE(pkg_is_null(out));
  EXPECT_STREQ(g_probe.trace, "x;x;");
  EXPECT_EQ(g_probe.converge_checks, 2);
  onion_destroy(&onion);
  delete_allocator(&alloc);
  EXPECT_EQ(g_live_blocks, base); /* 轮上限路径销毁段产物：无泄漏 */
}

TEST(OnionEngineTest, FixpointSegmentFailureAbortsLoop) {
  int base = g_live_blocks;
  allocator_t *alloc = create_allocator(counting_malloc, counting_free);
  onion_t *onion = onion_create(alloc);
  onion_fixpoint_begin(onion, "generic", 10, converge_probe);
  onion_install(onion, "x", layer_x);
  onion_fixpoint_end(onion);
  onion_layer_set_verify(onion, "x", verify_probe);
  pipe_ctx_t ctx = make_ctx();
  g_probe.converge_at = -1;
  g_probe.fail_on_round = 2; /* 首轮过、回跳轮失败 */
  pkg_t out = onion_run(onion, &ctx, make_pkg(alloc, 13));
  EXPECT_TRUE(pkg_is_null(out));
  EXPECT_STREQ(g_probe.trace, "x;x;");
  EXPECT_EQ(g_probe.converge_checks, 1); /* 失败出段：不再查收敛 */
  onion_destroy(&onion);
  delete_allocator(&alloc);
  EXPECT_EQ(g_live_blocks, base); /* 段内失败层已自毁：无泄漏 */
}

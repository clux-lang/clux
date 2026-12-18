#include <gtest/gtest.h>
#include "core/allocator.h"
#include "core/location.h"
#include "core/string.h"
#include "engine/context.h"
#include "engine/diag.h"
#include "parser/node_assign.h"
#include "parser/node_stmt_expr.h"
#include "sema/pipeline.h"
#include "sema/use_registry.h"
#include "sema_golden.h"
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

/* US202612180001 T1.1 白盒：引用登记表——登记幂等（spec §5.30 规则 1）、
   可达闭包传递性（D6）、死互递归环收敛、豁免叠加、形参读登记、
   死集合源码序报根 + 级联抑制。 */

namespace {

class UseRegistryTest : public ::testing::Test {
protected:
  allocator_t *alloc = nullptr;
  use_registry_t *reg = nullptr;

  void SetUp() override {
    alloc = create_allocator(malloc, free);
    ASSERT_NE(alloc, nullptr);
    reg = use_registry_create(alloc);
    ASSERT_NE(reg, nullptr);
  }

  void TearDown() override {
    use_registry_destroy(&reg);
    EXPECT_EQ(reg, nullptr);
    delete_allocator(&alloc);
  }
};

} // namespace

TEST_F(UseRegistryTest, CreateRejectsNullChannel) {
  EXPECT_EQ(use_registry_create(nullptr), nullptr);
}

TEST_F(UseRegistryTest, DestroyNullIsNoop) {
  use_registry_t *reg = nullptr;
  use_registry_destroy(&reg);
  EXPECT_EQ(reg, nullptr);
}

/* 登记与复跑幂等（规则 1）：重复 mark_use/exempt/param 后 finalize
   结果与单次登记完全一致。 */
TEST_F(UseRegistryTest, MarkIsIdempotent) {
  /* 模块级引用 caller——无入边无豁免的函数本就不可达 */
  ASSERT_EQ(use_mark_use(reg, nullptr, "caller"), 0);
  ASSERT_EQ(use_mark_use(reg, "caller", "callee"), 0);
  ASSERT_EQ(use_mark_use(reg, "caller", "callee"), 0);
  ASSERT_EQ(use_mark_use(reg, "caller", "callee"), 0);
  ASSERT_EQ(use_mark_exempt(reg, "callee", USE_EXEMPT_EXPORT), 0);
  ASSERT_EQ(use_mark_exempt(reg, "callee", USE_EXEMPT_EXPORT), 0);
  ASSERT_EQ(use_mark_param(reg, "caller", "flags"), 0);
  ASSERT_EQ(use_mark_param(reg, "caller", "flags"), 0);
  ASSERT_EQ(use_registry_finalize(reg), 0);
  EXPECT_TRUE(use_query_reachable(reg, "caller"));
  EXPECT_TRUE(use_query_reachable(reg, "callee"));
  EXPECT_TRUE(use_query_param_read(reg, "caller", "flags"));
  /* finalize 幂等：二次调用结果位不变 */
  ASSERT_EQ(use_registry_finalize(reg), 0);
  EXPECT_TRUE(use_query_reachable(reg, "callee"));
}

/* 可达闭包传递性（D6）：export A → A 调 B → B 调 C，三者全可达；
   未登记实体查询为不可达。 */
TEST_F(UseRegistryTest, ReachableClosureIsTransitive) {
  ASSERT_EQ(use_mark_exempt(reg, "a", USE_EXEMPT_EXPORT), 0);
  ASSERT_EQ(use_mark_use(reg, "a", "b"), 0);
  ASSERT_EQ(use_mark_use(reg, "b", "c"), 0);
  /* 活分支上未被 finalize 前查询恒 false（结果位未写） */
  EXPECT_FALSE(use_query_reachable(reg, "a"));
  ASSERT_EQ(use_registry_finalize(reg), 0);
  EXPECT_TRUE(use_query_reachable(reg, "a"));
  EXPECT_TRUE(use_query_reachable(reg, "b"));
  EXPECT_TRUE(use_query_reachable(reg, "c"));
  /* 未登记实体 = 无引用无豁免 = 不可达（unused 候选） */
  EXPECT_FALSE(use_query_reachable(reg, "unknown"));
  EXPECT_FALSE(use_query_dead_root(reg, "unknown"));
}

/* 模块级引用（referrer=NULL）是活根候选。 */
TEST_F(UseRegistryTest, ModuleReferrerIsLiveRoot) {
  ASSERT_EQ(use_mark_use(reg, nullptr, "init_helper"), 0);
  ASSERT_EQ(use_mark_use(reg, "init_helper", "sink"), 0);
  ASSERT_EQ(use_registry_finalize(reg), 0);
  EXPECT_TRUE(use_query_reachable(reg, "init_helper"));
  EXPECT_TRUE(use_query_reachable(reg, "sink"));
}

/* 死互递归环收敛（规则 5）：ring_p→ring_q→ring_p 无活根——环整体
   不可达，BFS 不死循环，只有源码序首根报 dead root。 */
TEST_F(UseRegistryTest, DeadCycleConvergesAndReportsFirstRoot) {
  /* 登记序：use_mark_use 先建 entity 项再建 referrer 项——先以 ring_q
     为 referrer 使 ring_p 建项在先（登记序=源码序代理）。 */
  ASSERT_EQ(use_mark_use(reg, "ring_q", "ring_p"), 0);
  ASSERT_EQ(use_mark_use(reg, "ring_p", "ring_q"), 0);
  ASSERT_EQ(use_registry_finalize(reg), 0);
  EXPECT_FALSE(use_query_reachable(reg, "ring_p"));
  EXPECT_FALSE(use_query_reachable(reg, "ring_q"));
  /* ring_p 登记序在先 → 源码序首根 */
  EXPECT_TRUE(use_query_dead_root(reg, "ring_p"));
  EXPECT_FALSE(use_query_dead_root(reg, "ring_q"));
}

/* 级联抑制（规则 5）：A 仅被死 B 引用 → 只报根 B，A 不二次报，
   两者均不可达（prune 候选）。 */
TEST_F(UseRegistryTest, CascadeSuppressesNonRootVictims) {
  /* dead_b 先建项（param 登记仅建项，不构成活根）——登记序在 leaf_a 前 */
  ASSERT_EQ(use_mark_param(reg, "dead_b", "seed"), 0);
  ASSERT_EQ(use_mark_use(reg, "dead_b", "leaf_a"), 0);
  ASSERT_EQ(use_registry_finalize(reg), 0);
  EXPECT_FALSE(use_query_reachable(reg, "dead_b"));
  EXPECT_FALSE(use_query_reachable(reg, "leaf_a"));
  EXPECT_TRUE(use_query_dead_root(reg, "dead_b"));
  EXPECT_FALSE(use_query_dead_root(reg, "leaf_a"));
}

/* 孤立死实体各自报根（无级联关系时互不抑制）。orphan 经 param 登记
   建项（无引用无豁免）——报根前提是实体在登记表内有条目。 */
TEST_F(UseRegistryTest, IndependentDeadEntitiesEachReportRoot) {
  ASSERT_EQ(use_mark_param(reg, "orphan_x", "dummy_x"), 0);
  ASSERT_EQ(use_mark_param(reg, "orphan_y", "dummy_y"), 0);
  ASSERT_EQ(use_mark_exempt(reg, "live", USE_EXEMPT_ENTRY), 0);
  ASSERT_EQ(use_registry_finalize(reg), 0);
  EXPECT_TRUE(use_query_dead_root(reg, "orphan_x"));
  EXPECT_TRUE(use_query_dead_root(reg, "orphan_y"));
  /* 活根永不报 */
  EXPECT_FALSE(use_query_dead_root(reg, "live"));
  EXPECT_FALSE(use_query_reachable(reg, "orphan_x"));
}

/* 豁免叠加（规则 6）：多 kind 位图叠加——任一位命中即活根。 */
TEST_F(UseRegistryTest, ExemptKindsStack) {
  ASSERT_EQ(use_mark_exempt(reg, "hook_owner", USE_EXEMPT_MAGIC), 0);
  ASSERT_EQ(use_mark_exempt(reg, "hook_owner", USE_EXEMPT_DECORATOR), 0);
  ASSERT_EQ(use_mark_exempt(reg, "plain_export", USE_EXEMPT_EXPORT), 0);
  ASSERT_EQ(use_mark_exempt(reg, "entry_point", USE_EXEMPT_ENTRY), 0);
  ASSERT_EQ(use_mark_exempt(reg, "meta_target", USE_EXEMPT_REFLECT), 0);
  ASSERT_EQ(use_registry_finalize(reg), 0);
  EXPECT_TRUE(use_query_reachable(reg, "hook_owner"));
  EXPECT_TRUE(use_query_reachable(reg, "plain_export"));
  EXPECT_TRUE(use_query_reachable(reg, "entry_point"));
  EXPECT_TRUE(use_query_reachable(reg, "meta_target"));
  EXPECT_FALSE(use_query_dead_root(reg, "hook_owner"));
}

/* 形参读登记：未登记函数/未读形参返回 false。 */
TEST_F(UseRegistryTest, ParamReadQuery) {
  ASSERT_EQ(use_mark_param(reg, "bar", "used"), 0);
  EXPECT_TRUE(use_query_param_read(reg, "bar", "used"));
  EXPECT_FALSE(use_query_param_read(reg, "bar", "unused"));
  EXPECT_FALSE(use_query_param_read(reg, "unknown_func", "used"));
}

/* 环上带活根：可达传播穿透互递归环（环安全 + 活根传播正交）。 */
TEST_F(UseRegistryTest, LiveRootReachThroughCycle) {
  ASSERT_EQ(use_mark_use(reg, "lp", "lq"), 0);
  ASSERT_EQ(use_mark_use(reg, "lq", "lp"), 0);
  ASSERT_EQ(use_mark_use(reg, "main", "lp"), 0);
  ASSERT_EQ(use_mark_exempt(reg, "main", USE_EXEMPT_ENTRY), 0);
  ASSERT_EQ(use_registry_finalize(reg), 0);
  EXPECT_TRUE(use_query_reachable(reg, "lp"));
  EXPECT_TRUE(use_query_reachable(reg, "lq"));
  EXPECT_FALSE(use_query_dead_root(reg, "lp"));
  EXPECT_FALSE(use_query_dead_root(reg, "lq"));
}

/* 死根的下游（全局 var 仅被死函数读）随闭包抑制——validation §3.2
   建议用例：g 仅被 dead_fn 引用 → 只报 dead_fn 根。 */
TEST_F(UseRegistryTest, DeadRootAbsorbsReferencedVar) {
  /* dead_fn 先建项（param 登记仅建项）——登记序在 g 前 */
  ASSERT_EQ(use_mark_param(reg, "dead_fn", "seed"), 0);
  ASSERT_EQ(use_mark_use(reg, "dead_fn", "g"), 0);
  ASSERT_EQ(use_registry_finalize(reg), 0);
  EXPECT_TRUE(use_query_dead_root(reg, "dead_fn"));
  EXPECT_FALSE(use_query_dead_root(reg, "g"));
  EXPECT_FALSE(use_query_reachable(reg, "g"));
}

/* 参数防御：NULL 注册表/NULL id 拒绝（返回 -1 / false），不崩溃。 */
TEST_F(UseRegistryTest, NullArgumentsRejected) {
  EXPECT_EQ(use_mark_use(reg, "r", nullptr), -1);
  EXPECT_EQ(use_mark_use(nullptr, "r", "e"), -1);
  EXPECT_EQ(use_mark_exempt(reg, nullptr, USE_EXEMPT_EXPORT), -1);
  EXPECT_EQ(use_mark_param(reg, nullptr, "p"), -1);
  EXPECT_FALSE(use_query_reachable(reg, nullptr));
  EXPECT_FALSE(use_query_param_read(reg, nullptr, "p"));
  EXPECT_EQ(use_registry_finalize(nullptr), -1);
}

/* T1.2 WARNING 渲染冒烟（US202612180001 tasks T1.2）：现有诊断通道
   零接线验证——clux_diag_to_string 首 `warning:` 前缀（build_print_
   diags 同款通道）+ 纯 WARNING context 不计 error。无生产改动。 */
TEST(WarningDiagSmoke, WarningPrefixAndErrorCount) {
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  ASSERT_NE(ctx, nullptr);
  clux_context_diag(ctx, CLUX_DIAG_WARNING, nullptr, "unused function 'foo'");
  ASSERT_EQ(clux_context_diag_count(ctx), 1u);
  /* 纯 WARNING 不算硬错误——unused 层 warning 不阻断管线 */
  EXPECT_FALSE(clux_context_diag_has_error(ctx));
  const clux_diag_t *diag = clux_context_get_diag(ctx, 0);
  ASSERT_NE(diag, nullptr);
  EXPECT_EQ(clux_diag_get_level(diag), CLUX_DIAG_WARNING);
  string_t *text = clux_diag_to_string((clux_diag_t *)diag, a);
  ASSERT_NE(text, nullptr);
  /* 只比 8 字节：若比到 NUL（n=9），text[8]=' ' vs '\0' 恒不等，
     且 MSVC strncmp 对不等返回符号化 ±1 而非差值 */
  EXPECT_EQ(strncmp(string_get_data(text), "warning:", 8), 0);
  delete_string(&text);
  delete_clux_context(&ctx);
  delete_allocator(&a);
}

/* ---- T2.2 七层登记接线白盒（tasks T2.2：代表性源码登记状态断言） ----
   经 pass_unused probe seam（pipeline.h）在 registry 销毁前捕获，
   finalize 后查可达/死根/形参读。run_upto("unused") 全层驱动——
   install（export/entry/comptime init）→ ... → typecheck（调用边/
   形参读）→ hoist（合成 callee 补登记）全链接线一次到位。 */

namespace {

/* probe 捕获：registry 只在回调内存活，查询结果拷贝出回调再断言。 */
struct ProbeCapture {
  bool helper_reachable = false;
  bool main_reachable = false;
  bool helper_param_read = false;
  bool dead_fn_dead_root = false;
  bool dead_fn_reachable = false;
  bool g_dead_root = false; /* 死函数引用的 var：级联抑制不报根 */
  bool g_reachable = false;
  bool orphan_var_dead_root = false;
  bool export_var_reachable = false;
  bool comptime_ref_reachable = false; /* init 扫描登记 c 模块级引用 */
  bool y_dead_root = false;            /* y 自身无引用无豁免：声明建项报根 */
};

ProbeCapture *g_capture = nullptr;

void capture_probe(use_registry_t *uses, void * /*user*/) {
  ASSERT_NE(uses, nullptr);
  ASSERT_NE(g_capture, nullptr);
  ASSERT_EQ(use_registry_finalize(uses), 0);
  static const char *kDiag[] = {"helper",
                                "$f$1",
                                "main",
                                "$f$2",
                                "dead_fn",
                                "$f$3",
                                "g",
                                "orphan",
                                "exported",
                                "y",
                                "c",
                                "$f$4",
                                "$f$5"};
  for (size_t i = 0; i < sizeof(kDiag) / sizeof(kDiag[0]); i++) {
    printf("[diag] '%s' reachable=%d dead_root=%d\n",
           kDiag[i],
           (int)use_query_reachable(uses, kDiag[i]),
           (int)use_query_dead_root(uses, kDiag[i]));
  }
  ProbeCapture *c = g_capture;
  c->helper_reachable = use_query_reachable(uses, "$f$1");
  c->main_reachable = use_query_reachable(uses, "$f$2");
  c->helper_param_read = use_query_param_read(uses, "$f$1", "v");
  c->dead_fn_dead_root = use_query_dead_root(uses, "$f$3");
  c->dead_fn_reachable = use_query_reachable(uses, "$f$3");
  c->g_dead_root = use_query_dead_root(uses, "g");
  c->g_reachable = use_query_reachable(uses, "g");
  c->orphan_var_dead_root = use_query_dead_root(uses, "orphan");
  c->export_var_reachable = use_query_reachable(uses, "exported");
  c->comptime_ref_reachable = use_query_reachable(uses, "c");
  c->y_dead_root = use_query_dead_root(uses, "y");
}

/* 代表性源码一炉：手写调用边（main→helper）+ 形参读（v）+ 死函数
   （dead_fn 引用 g——级联抑制面）+ 未引用 var（orphan 死根）+
   export 豁免（exported）+ var init 引用（y 的 init 消费 comptime
   常量 c——init 扫描登记 c 活根；y 自身死根）。$f$N 按源码序：
   helper=$f$1 main=$f$2 dead_fn=$f$3。 */
TEST(UsePipelineWiringTest, RepresentativeSourceRegistersAllFaces) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "func helper(v: i32): i32 { return v; }\n"
                    "func main(): i32 { return helper(2); }\n"
                    "func dead_fn(): i32 { return g; }\n"
                    "var g: i32 = 1;\n"
                    "var orphan: i32 = 5;\n"
                    "export var exported: i32 = 7;\n"
                    "comptime var c = 3;\n"
                    "var y = c;\n";
  parser_t *p = create_parser(env.a, "wiring.clux", src);
  node_t *ast = parser_read_program(env.a, p);
  ASSERT_NE(ast, nullptr);
  ProbeCapture capture;
  g_capture = &capture;
  pass_unused_set_probe(capture_probe, &capture);
  EXPECT_NE(pipeline_onion_run(env.sema, ast, "unused"), nullptr);
  pass_unused_set_probe(nullptr, nullptr);
  g_capture = nullptr;
  /* 手写调用边：main(ENTRY) → helper 可达；形参 v 已读 */
  EXPECT_TRUE(capture.main_reachable);
  EXPECT_TRUE(capture.helper_reachable);
  EXPECT_TRUE(capture.helper_param_read);
  /* 死函数报根；其引用的 g 级联抑制不报 */
  EXPECT_TRUE(capture.dead_fn_dead_root);
  EXPECT_FALSE(capture.dead_fn_reachable);
  EXPECT_FALSE(capture.g_dead_root);
  EXPECT_FALSE(capture.g_reachable);
  /* 未引用 var 死根 */
  EXPECT_TRUE(capture.orphan_var_dead_root);
  /* export 豁免面可达 */
  EXPECT_TRUE(capture.export_var_reachable);
  /* comptime init 引用的 var 活根可达 */
  EXPECT_TRUE(capture.comptime_ref_reachable);
  /* y 自身无引用无豁免——声明建项后报死根（init 引用 c 只救 c 不救 y） */
  EXPECT_TRUE(capture.y_dead_root);
  delete_parser(&p); /* ast 已被管线消耗（截断产物归 final arena） */
  golden_env_destroy(&env);
}

/* ---- T2.3 unused 层实装白盒（tasks T2.3）：warning + discard + 级联
   四面 + 带错免检断言。诊断断言经 clux_context_get_diag 遍历计数
   （has_error 只数 ERROR：WARNING 不阻断编译）。 ---- */

namespace {

size_t count_diag_level(clux_context_t *ctx, clux_diag_level_t level) {
  size_t n = 0;
  for (size_t i = 0; i < clux_context_diag_count(ctx); ++i) {
    if (clux_diag_get_level(clux_context_get_diag(ctx, i)) == level) {
      ++n;
    }
  }
  return n;
}

bool any_diag_contains(clux_context_t *ctx,
                       allocator_t *a,
                       clux_diag_level_t level,
                       const char *needle) {
  for (size_t i = 0; i < clux_context_diag_count(ctx); ++i) {
    const clux_diag_t *diag = clux_context_get_diag(ctx, i);
    if (clux_diag_get_level(diag) != level) {
      continue;
    }
    string_t *text = clux_diag_to_string((clux_diag_t *)diag, a);
    if (!text) {
      continue;
    }
    bool hit = strstr(string_get_data(text), needle) != nullptr;
    delete_string(&text);
    if (hit) {
      return true;
    }
  }
  return false;
}

/* 全树扫描 discard 形态语句（STMT_EXPR(EXPR_ASSIGN(left '_' '=' value))）
   ——output.c po_is_discard_assign 同一判据。 */
void scan_discards(node_t *node,
                   allocator_t *a,
                   size_t *count,
                   std::vector<std::string> *values) {
  if (!node) {
    return;
  }
  if (node_get_kind(node) == CLUX_NODE_STMT_EXPR) {
    node_t *expr = stmt_expr_node_get_expr(node);
    if (expr && node_get_kind(expr) == CLUX_NODE_EXPR_ASSIGN) {
      node_t *left = assign_node_get_left(expr);
      node_t *symbol = assign_node_get_symbol(expr);
      node_t *value = assign_node_get_value(expr);
      if (left && symbol && value &&
          location_is(node_get_location(left), "_") &&
          location_is(node_get_location(symbol), "=")) {
        ++*count;
        char *text = location_get(node_get_location(value), a);
        values->emplace_back(text ? text : "");
        allocator_free(a, (void **)&text);
      }
    }
  }
  vec_t *children = node_get_children(node);
  for (size_t i = 0; i < vec_get_size(children); ++i) {
    scan_discards((node_t *)vec_get(children, i), a, count, values);
  }
}

} // namespace

/* 警告面：死函数 + 未引用 var 各恰一条 warning（g 级联吸收不报），
   has_error 不计 WARNING。 */
TEST(UnusedPassTest, DeadRootsReportExactlyOnce) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "func main(): i32 { return 0; }\n"
                    "func dead_fn(): i32 { return g; }\n"
                    "var g: i32 = 1;\n"
                    "var orphan: i32 = 5;\n";
  parser_t *p = create_parser(env.a, "warn.clux", src);
  node_t *ast = parser_read_program(env.a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_NE(pipeline_onion_run(env.sema, ast, "unused"), nullptr);
  EXPECT_EQ(count_diag_level(env.ctx, CLUX_DIAG_WARNING), 2u);
  EXPECT_FALSE(clux_context_diag_has_error(env.ctx));
  EXPECT_TRUE(any_diag_contains(env.ctx, env.a, CLUX_DIAG_WARNING, "dead_fn"));
  EXPECT_TRUE(any_diag_contains(env.ctx, env.a, CLUX_DIAG_WARNING, "orphan"));
  /* g 仅被死函数引用——级联吸收不报 */
  EXPECT_FALSE(any_diag_contains(env.ctx, env.a, CLUX_DIAG_WARNING, "'g'"));
  EXPECT_FALSE(any_diag_contains(env.ctx, env.a, CLUX_DIAG_WARNING, "'var g'"));
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* 级联面：dead_b→leaf_x 只报根 dead_b；死互递归环 ping/pong 只报源码序
   首根 ping（rule 5 级联 + 环首根）。 */
TEST(UnusedPassTest, CascadeAndCycleSuppressNonRoots) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "func main(): i32 { return 0; }\n"
                    "func dead_b(): i32 { return leaf_x(); }\n"
                    "func leaf_x(): i32 { return 1; }\n"
                    "func ping(): void { pong(); }\n"
                    "func pong(): void { ping(); }\n";
  parser_t *p = create_parser(env.a, "casc.clux", src);
  node_t *ast = parser_read_program(env.a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_NE(pipeline_onion_run(env.sema, ast, "unused"), nullptr);
  EXPECT_EQ(count_diag_level(env.ctx, CLUX_DIAG_WARNING), 2u);
  EXPECT_TRUE(any_diag_contains(env.ctx, env.a, CLUX_DIAG_WARNING, "'dead_b'"));
  EXPECT_FALSE(any_diag_contains(env.ctx, env.a, CLUX_DIAG_WARNING, "leaf_x"));
  EXPECT_TRUE(any_diag_contains(env.ctx, env.a, CLUX_DIAG_WARNING, "'ping'"));
  EXPECT_FALSE(any_diag_contains(env.ctx, env.a, CLUX_DIAG_WARNING, "'pong'"));
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* 豁免面：export 函数/var + main 入口全活——零 warning 零剪枝
   （rule 6）。 */
TEST(UnusedPassTest, ExemptFacesEmitNoWarning) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "export func exp_fn(): i32 { return 1; }\n"
                    "export var exp_var: i32 = 2;\n"
                    "func main(): i32 { return exp_var; }\n";
  parser_t *p = create_parser(env.a, "exempt.clux", src);
  node_t *ast = parser_read_program(env.a, p);
  ASSERT_NE(ast, nullptr);
  EXPECT_NE(pipeline_onion_run(env.sema, ast, "unused"), nullptr);
  EXPECT_EQ(count_diag_level(env.ctx, CLUX_DIAG_WARNING), 0u);
  EXPECT_EQ(clux_context_diag_count(env.ctx), 0u);
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* discard 面：可达函数未读形参 warning + `_ = flags;` 首插（rule 4
   手写 warning + 插）；死函数形参不报不插（dead_fn 的 p 零 discard）。 */
TEST(UnusedPassTest, UnreadParamGetsDiscardAndWarning) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "func helper(flags: i32): void { }\n"
                    "func main(): i32 { helper(1); return 0; }\n"
                    "func dead_fn(p: i32): void { }\n";
  parser_t *p = create_parser(env.a, "disc.clux", src);
  node_t *ast = parser_read_program(env.a, p);
  ASSERT_NE(ast, nullptr);
  node_t *out = pipeline_onion_run(env.sema, ast, "unused");
  ASSERT_NE(out, nullptr);
  /* warning 面：形参 flags（手写 helper）+ 死函数 dead_fn 各一条 */
  EXPECT_EQ(count_diag_level(env.ctx, CLUX_DIAG_WARNING), 2u);
  EXPECT_TRUE(any_diag_contains(env.ctx, env.a, CLUX_DIAG_WARNING, "'flags'"));
  EXPECT_TRUE(
      any_diag_contains(env.ctx, env.a, CLUX_DIAG_NOTE, "discard inserted"));
  EXPECT_TRUE(
      any_diag_contains(env.ctx, env.a, CLUX_DIAG_WARNING, "'dead_fn'"));
  /* 死函数形参 p 不报：param p 无 warning 主体 */
  EXPECT_FALSE(any_diag_contains(env.ctx, env.a, CLUX_DIAG_WARNING, "'p'"));
  /* 树形态：恰一个 discard（flags），死函数 p 未插（首插=体内首语句） */
  size_t discards = 0;
  std::vector<std::string> values;
  scan_discards(out, env.a, &discards, &values);
  ASSERT_EQ(discards, 1u);
  ASSERT_EQ(values.size(), 1u);
  EXPECT_EQ(values[0], "flags");
  delete_parser(&p);
  golden_env_destroy(&env);
}

/* 带错免检（D7）：类型错误的编译单元 unused 层 identity 直通——
   WARNING 数为 0（否则本源码 dead_fn 会报死根 warning）。 */
TEST(UnusedPassTest, ErrorUnitSuppressesWarnings) {
  golden_env_t env;
  golden_env_create(&env);
  const char *src = "func main(): i32 { var x: i32 = \"s\"; return 0; }\n"
                    "func dead_fn(): i32 { return 1; }\n";
  parser_t *p = create_parser(env.a, "err.clux", src);
  node_t *ast = parser_read_program(env.a, p);
  ASSERT_NE(ast, nullptr);
  pipeline_onion_run(env.sema, ast, "unused"); /* 带错树不做产物断言 */
  EXPECT_TRUE(clux_context_diag_has_error(env.ctx));
  EXPECT_EQ(count_diag_level(env.ctx, CLUX_DIAG_WARNING), 0u);
  delete_parser(&p);
  golden_env_destroy(&env);
}

} // namespace

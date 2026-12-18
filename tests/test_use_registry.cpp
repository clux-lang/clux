#include <gtest/gtest.h>
#include "core/allocator.h"
#include "core/string.h"
#include "engine/context.h"
#include "engine/diag.h"
#include "sema/use_registry.h"
#include <stdlib.h>
#include <string.h>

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

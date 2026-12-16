#include <gtest/gtest.h>
#include "core/allocator.h"
#include "core/string.h"
#include "module/graph.h"
#include <stdlib.h>
#include <string.h>

/* ---- 规范路径归一（delta-spec §5.20 规则 1/2） ---- */

class ModulePathTest : public ::testing::Test {
protected:
  allocator_t *a = nullptr;
  void SetUp() override { a = create_allocator(malloc, free); }
  void TearDown() override { delete_allocator(&a); }
};

TEST_F(ModulePathTest, DotSegmentsResolve) {
  /* `./a/../b` → `b`：'.' 折叠 + '..' 回退。 */
  string_t *out = nullptr;
  EXPECT_EQ(module_path_normalize(a, "./a/../b", &out), MODULE_PATH_OK);
  EXPECT_STREQ(string_get_data(out), "b");
  delete_string(&out);
}

TEST_F(ModulePathTest, BackslashNormalized) {
  /* Windows 反斜杠同为段界。 */
  string_t *out = nullptr;
  EXPECT_EQ(module_path_normalize(a, "a\\b\\c", &out), MODULE_PATH_OK);
  EXPECT_STREQ(string_get_data(out), "a/b/c");
  delete_string(&out);
}

TEST_F(ModulePathTest, RedundantSeparatorFolded) {
  string_t *out = nullptr;
  EXPECT_EQ(module_path_normalize(a, "a//b///c", &out), MODULE_PATH_OK);
  EXPECT_STREQ(string_get_data(out), "a/b/c");
  delete_string(&out);
}

TEST_F(ModulePathTest, TrailingSeparatorStripped) {
  string_t *out = nullptr;
  EXPECT_EQ(module_path_normalize(a, "a/b/", &out), MODULE_PATH_OK);
  EXPECT_STREQ(string_get_data(out), "a/b");
  delete_string(&out);
}

TEST_F(ModulePathTest, InteriorDotDotResolved) {
  string_t *out = nullptr;
  EXPECT_EQ(module_path_normalize(a, "a/b/../c/./d", &out), MODULE_PATH_OK);
  EXPECT_STREQ(string_get_data(out), "a/c/d");
  delete_string(&out);
}

TEST_F(ModulePathTest, EscapeDetected) {
  /* '..' 消解越出项目根——首段即 '..' 与回退到根后再 '..' 两种形态。 */
  string_t *out = nullptr;
  EXPECT_EQ(module_path_normalize(a, "../x", &out), MODULE_PATH_ERR_ESCAPE);
  EXPECT_EQ(out, nullptr);
  EXPECT_EQ(module_path_normalize(a, "a/../../x", &out),
            MODULE_PATH_ERR_ESCAPE);
  EXPECT_EQ(out, nullptr);
}

TEST_F(ModulePathTest, AbsolutePathRejected) {
  string_t *out = nullptr;
  EXPECT_EQ(module_path_normalize(a, "/abs/path", &out),
            MODULE_PATH_ERR_ESCAPE);
  EXPECT_EQ(out, nullptr);
  EXPECT_EQ(module_path_normalize(a, "C:/abs", &out), MODULE_PATH_ERR_ESCAPE);
  EXPECT_EQ(out, nullptr);
  EXPECT_EQ(module_path_normalize(a, "c:\\abs", &out), MODULE_PATH_ERR_ESCAPE);
  EXPECT_EQ(out, nullptr);
}

TEST_F(ModulePathTest, InvalidArgs) {
  string_t *out = nullptr;
  EXPECT_EQ(module_path_normalize(nullptr, "a", &out), MODULE_PATH_ERR_INVALID);
  EXPECT_EQ(module_path_normalize(a, nullptr, &out), MODULE_PATH_ERR_INVALID);
  EXPECT_EQ(module_path_normalize(a, "", &out), MODULE_PATH_ERR_INVALID);
  EXPECT_EQ(module_path_normalize(a, "a", nullptr), MODULE_PATH_ERR_INVALID);
}

TEST_F(ModulePathTest, JoinBaseAndRel) {
  string_t *out = nullptr;
  EXPECT_EQ(module_path_join(a, "a/b", "./c.cx", &out), MODULE_PATH_OK);
  EXPECT_STREQ(string_get_data(out), "a/b/c.cx");
  delete_string(&out);
  EXPECT_EQ(module_path_join(a, "a/b", "../c.cx", &out), MODULE_PATH_OK);
  EXPECT_STREQ(string_get_data(out), "a/c.cx");
  delete_string(&out);
  /* base_dir 空 → 等价直接归一 rel_path。 */
  EXPECT_EQ(module_path_join(a, "", "x/y.cx", &out), MODULE_PATH_OK);
  EXPECT_STREQ(string_get_data(out), "x/y.cx");
  delete_string(&out);
  EXPECT_EQ(module_path_join(a, nullptr, "y.cx", &out), MODULE_PATH_OK);
  EXPECT_STREQ(string_get_data(out), "y.cx");
  delete_string(&out);
}

TEST_F(ModulePathTest, JoinEscapeDetected) {
  string_t *out = nullptr;
  EXPECT_EQ(module_path_join(a, "a", "../../x", &out), MODULE_PATH_ERR_ESCAPE);
  EXPECT_EQ(out, nullptr);
}

/* ---- 模块节点 ---- */

class ModuleNodeTest : public ::testing::Test {
protected:
  allocator_t *a = nullptr;
  void SetUp() override { a = create_allocator(malloc, free); }
  void TearDown() override { delete_allocator(&a); }
};

TEST_F(ModuleNodeTest, CreateAndDelete) {
  module_node_t *n = create_module_node(a, "a/util.cx", "util");
  EXPECT_NE(n, nullptr);
  EXPECT_STREQ(module_node_get_key(n), "a/util.cx");
  EXPECT_STREQ(module_node_get_display_name(n), "util");
  EXPECT_EQ(module_node_get_state(n), MODULE_STATE_WHITE);
  EXPECT_EQ(vec_get_size(module_node_get_imports(n)), 0u);
  EXPECT_EQ(vec_get_size(module_node_get_reexports(n)), 0u);
  EXPECT_EQ(vec_get_size(module_node_get_deps(n)), 0u);
  delete_module_node(&n);
  EXPECT_EQ(n, nullptr);
}

TEST_F(ModuleNodeTest, InvalidCreate) {
  EXPECT_EQ(create_module_node(nullptr, "k", "d"), nullptr);
  EXPECT_EQ(create_module_node(a, "", "d"), nullptr);
  EXPECT_EQ(create_module_node(a, nullptr, "d"), nullptr);
  EXPECT_EQ(create_module_node(a, "k", nullptr), nullptr);
}

TEST_F(ModuleNodeTest, AddImportEdge) {
  module_node_t *n = create_module_node(a, "main.cx", "main");
  location_t site;
  memset(&site, 0, sizeof(site));
  module_import_edge_t *e =
      module_node_add_import(n, "util", "./util.cx", &site);
  EXPECT_NE(e, nullptr);
  EXPECT_STREQ(string_get_data(e->alias), "util");
  EXPECT_STREQ(string_get_data(e->path), "./util.cx");
  /* alias 可 NULL。 */
  module_import_edge_t *e2 =
      module_node_add_import(n, nullptr, "x.cx", nullptr);
  EXPECT_NE(e2, nullptr);
  EXPECT_EQ(e2->alias, nullptr);
  /* 非法入参拒绝。 */
  EXPECT_EQ(module_node_add_import(n, "a", "", &site), nullptr);
  EXPECT_EQ(module_node_add_import(n, "a", nullptr, &site), nullptr);
  EXPECT_EQ(vec_get_size(module_node_get_imports(n)), 2u);
  delete_module_node(&n); /* 含边释放（ASAN 验证零泄漏） */
}

TEST_F(ModuleNodeTest, AddReexportEdge) {
  module_node_t *n = create_module_node(a, "main.cx", "main");
  module_reexport_edge_t *e = module_node_add_reexport(n, "./u.cx", nullptr);
  EXPECT_NE(e, nullptr);
  EXPECT_STREQ(string_get_data(e->path), "./u.cx");
  EXPECT_EQ(module_node_add_reexport(n, "", nullptr), nullptr);
  EXPECT_EQ(vec_get_size(module_node_get_reexports(n)), 1u);
  delete_module_node(&n);
}

TEST_F(ModuleNodeTest, SetSourceTakesOwnership) {
  module_node_t *n = create_module_node(a, "main.cx", "main");
  string_t *s = create_string(a);
  string_append_cstr(s, "var x = 1;");
  module_node_set_source(n, s);
  EXPECT_EQ(module_node_get_source(n), s);
  /* 二次接管释放旧值。 */
  string_t *s2 = create_string(a);
  module_node_set_source(n, s2);
  EXPECT_EQ(module_node_get_source(n), s2);
  delete_module_node(&n);
}

TEST_F(ModuleNodeTest, AddDepPointerDedup) {
  module_node_t *a_n = create_module_node(a, "a.cx", "a");
  module_node_t *b_n = create_module_node(a, "b.cx", "b");
  EXPECT_TRUE(module_node_add_dep(a_n, b_n));
  EXPECT_FALSE(module_node_add_dep(a_n, b_n)); /* 指针判重 */
  EXPECT_EQ(vec_get_size(module_node_get_deps(a_n)), 1u);
  /* deps 借用：单独销毁 b 前需先删 a 侧引用（这里只验证登记）。 */
  EXPECT_FALSE(module_node_add_dep(nullptr, b_n));
  EXPECT_FALSE(module_node_add_dep(a_n, nullptr));
  delete_module_node(&a_n);
  delete_module_node(&b_n);
}

TEST_F(ModuleNodeTest, StateMachine) {
  module_node_t *n = create_module_node(a, "a.cx", "a");
  module_node_set_state(n, MODULE_STATE_GRAY);
  EXPECT_EQ(module_node_get_state(n), MODULE_STATE_GRAY);
  module_node_set_state(n, MODULE_STATE_BLACK);
  EXPECT_EQ(module_node_get_state(n), MODULE_STATE_BLACK);
  delete_module_node(&n);
  /* NULL 保护。 */
  EXPECT_EQ(module_node_get_state(nullptr), MODULE_STATE_WHITE);
  module_node_set_state(nullptr, MODULE_STATE_BLACK);
  EXPECT_EQ(module_node_get_key(nullptr), nullptr);
  EXPECT_EQ(module_node_get_source(nullptr), nullptr);
  EXPECT_EQ(module_node_get_ast(nullptr), nullptr);
  EXPECT_EQ(module_node_get_imports(nullptr), nullptr);
  EXPECT_EQ(module_node_get_deps(nullptr), nullptr);
}

/* ---- 模块图 ---- */

class ModuleGraphTest : public ::testing::Test {
protected:
  allocator_t *a = nullptr;
  void SetUp() override { a = create_allocator(malloc, free); }
  void TearDown() override { delete_allocator(&a); }
};

TEST_F(ModuleGraphTest, CreateAndDelete) {
  module_graph_t *g = create_module_graph(a);
  EXPECT_NE(g, nullptr);
  EXPECT_EQ(module_graph_get_node_count(g), 0u);
  EXPECT_EQ(module_graph_get_allocator(g), a);
  delete_module_graph(&g);
  EXPECT_EQ(g, nullptr);
  /* NULL 保护。 */
  delete_module_graph(nullptr);
  module_graph_t *null_g = nullptr;
  delete_module_graph(&null_g);
}

TEST_F(ModuleGraphTest, AddAndFindNode) {
  module_graph_t *g = create_module_graph(a);
  module_node_t *n = create_module_node(a, "a/util.cx", "util");
  EXPECT_TRUE(module_graph_add_node(g, n));
  EXPECT_EQ(module_graph_get_node_count(g), 1u);
  EXPECT_EQ(module_graph_find_node(g, "a/util.cx"), n);
  EXPECT_EQ(module_graph_find_node(g, "missing.cx"), nullptr);
  /* 非法入参。 */
  EXPECT_FALSE(module_graph_add_node(nullptr, n));
  module_node_t *n2 = create_module_node(a, "b/util.cx", "util");
  EXPECT_TRUE(module_graph_add_node(g, n2));
  /* 同 stem 不同目录：图层 key 唯一，不冲突。 */
  EXPECT_NE(module_graph_find_node(g, "a/util.cx"),
            module_graph_find_node(g, "b/util.cx"));
  delete_module_graph(&g);
}

TEST_F(ModuleGraphTest, DuplicateKeyRejected) {
  module_graph_t *g = create_module_graph(a);
  module_node_t *n = create_module_node(a, "a/util.cx", "util");
  EXPECT_TRUE(module_graph_add_node(g, n));
  module_node_t *dup = create_module_node(a, "a/util.cx", "util");
  EXPECT_FALSE(module_graph_add_node(g, dup)); /* 先注册者保留 */
  EXPECT_EQ(module_graph_get_node_count(g), 1u);
  EXPECT_EQ(module_graph_find_node(g, "a/util.cx"), n);
  /* dup 未被接管，调用方自行处置。 */
  delete_module_node(&dup);
  delete_module_graph(&g);
}

TEST_F(ModuleGraphTest, GettersNullGuard) {
  EXPECT_EQ(module_graph_get_node_count(nullptr), 0u);
  EXPECT_EQ(module_graph_get_nodes(nullptr), nullptr);
  EXPECT_EQ(module_graph_get_order(nullptr), nullptr);
  EXPECT_EQ(module_graph_get_allocator(nullptr), nullptr);
  EXPECT_EQ(module_graph_find_node(nullptr, "x"), nullptr);
  EXPECT_EQ(create_module_graph(nullptr), nullptr);
}

/* 全生命周期冒烟：多节点 + 边 + deps 借用 + 图销毁（ASAN 零泄漏验证）。 */
TEST_F(ModuleGraphTest, FullLifecycleNoLeak) {
  module_graph_t *g = create_module_graph(a);
  module_node_t *entry = create_module_node(a, "main.cx", "main");
  module_node_t *util = create_module_node(a, "util.cx", "util");
  module_node_t *lib = create_module_node(a, "lib/lib.cx", "lib");
  ASSERT_TRUE(module_graph_add_node(g, entry));
  ASSERT_TRUE(module_graph_add_node(g, util));
  ASSERT_TRUE(module_graph_add_node(g, lib));
  location_t site;
  memset(&site, 0, sizeof(site));
  module_import_edge_t *e =
      module_node_add_import(entry, "util", "./util.cx", &site);
  ASSERT_NE(e, nullptr);
  ASSERT_NE(module_node_add_import(entry, "lib", "./lib/lib.cx", &site),
            nullptr);
  ASSERT_NE(module_node_add_reexport(util, "./lib/lib.cx", &site), nullptr);
  EXPECT_TRUE(module_node_add_dep(entry, util));
  EXPECT_TRUE(module_node_add_dep(entry, lib));
  EXPECT_TRUE(module_node_add_dep(util, lib));
  string_t *src = create_string(a);
  string_append_cstr(src, "import util from \"./util.cx\";");
  module_node_set_source(entry, src);
  module_node_set_state(entry, MODULE_STATE_GRAY);
  EXPECT_EQ(module_graph_get_node_count(g), 3u);
  delete_module_graph(&g);
}

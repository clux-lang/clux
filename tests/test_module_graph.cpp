#include <gtest/gtest.h>
#include "core/allocator.h"
#include "core/string.h"
#include "engine/context.h"
#include "engine/diag.h"
#include "module/graph.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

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

/* ---- 模块图构建（US202612160001 T1.3，delta-design §2.2/§5.3） ----
   项目根=执行目录：测试 chdir 进 CLUX_TEST_TMP_DIR 独立子目录后用
   相对 entry 构图（绝对路径被归一门拒绝），TearDown 还原工作目录。 */

namespace {

void mgb_chdir(const char *path) {
#ifdef _WIN32
  _chdir(path);
#else
  chdir(path);
#endif
}

void mgb_mkdir(const char *path) {
#ifdef _WIN32
  _mkdir(path);
#else
  mkdir(path, 0755);
#endif
}

void mgb_getcwd(char *buf, size_t cap) {
#ifdef _WIN32
  _getcwd(buf, (int)cap);
#else
  getcwd(buf, cap);
#endif
}

} /* namespace */

class ModuleGraphBuildTest : public ::testing::Test {
protected:
  allocator_t *a = nullptr;
  clux_context_t *ctx = nullptr;
  char saved_cwd[1024];

  void SetUp() override {
    a = create_allocator(malloc, free);
    ctx = create_clux_context(a);
    mgb_getcwd(saved_cwd, sizeof(saved_cwd));
    module_graph_test_reset_parse_count();
  }
  void TearDown() override {
    mgb_chdir(saved_cwd);
    delete_clux_context(&ctx);
    delete_allocator(&a);
  }

  /* 建用例独占目录并切入（CLUX_TEST_TMP_DIR 下）。 */
  void enter_case_dir(const char *name) {
    char dir[1024];
    snprintf(dir, sizeof(dir), "%s/%s", CLUX_TEST_TMP_DIR, name);
    mgb_mkdir(dir);
    mgb_chdir(dir);
  }

  bool write_file(const char *name, const char *text) {
    FILE *file = fopen(name, "wb");
    if (!file) {
      return false;
    }
    fputs(text, file);
    fclose(file);
    return true;
  }

  /* 按下标取诊断消息文本（诊断链：diag -> error -> message）。 */
  const char *diag_message(size_t idx) {
    const clux_diag_t *d = clux_context_get_diag(ctx, idx);
    if (!d) {
      return nullptr;
    }
    return error_get_message((clux_error_t *)clux_diag_get_error(d));
  }
};

/* 验收①单文件特例：单节点、stem 命名、入口 parse 一次。 */
TEST_F(ModuleGraphBuildTest, SingleFileEntry) {
  enter_case_dir("mgb_single");
  ASSERT_TRUE(write_file("main.cx", "var x: i32 = 1;\n"));
  module_graph_t *graph = nullptr;
  ASSERT_EQ(module_graph_build(a, ctx, "main.cx", &graph), 0);
  ASSERT_NE(graph, nullptr);
  EXPECT_EQ(module_graph_get_node_count(graph), 1u);
  module_node_t *node = module_graph_find_node(graph, "main");
  ASSERT_NE(node, nullptr);
  EXPECT_STREQ(module_node_get_display_name(node), "main");
  EXPECT_NE(module_node_get_ast(node), nullptr);
  EXPECT_NE(module_node_get_source(node), nullptr);
  vec_t *order = module_graph_topo_order(graph);
  ASSERT_EQ(vec_get_size(order), 1u);
  EXPECT_EQ(vec_get(order, 0), node);
  EXPECT_EQ(module_graph_test_parse_count(), 1u);
  delete_module_graph(&graph);
}

/* 验收②菱形依赖拓扑序：叶子 c 先行、入口 main 殿后。 */
TEST_F(ModuleGraphBuildTest, DiamondTopoOrder) {
  enter_case_dir("mgb_diamond");
  ASSERT_TRUE(write_file(
      "main.cx", "import a from \"./a.cx\";\nimport b from \"./b.cx\";\n"));
  ASSERT_TRUE(write_file("a.cx", "import c from \"./c.cx\";\n"));
  ASSERT_TRUE(write_file("b.cx", "import c from \"./c.cx\";\n"));
  ASSERT_TRUE(write_file("c.cx", "var v: i32 = 7;\n"));
  module_graph_t *graph = nullptr;
  ASSERT_EQ(module_graph_build(a, ctx, "main", &graph), 0);
  ASSERT_NE(graph, nullptr);
  EXPECT_EQ(module_graph_get_node_count(graph), 4u);
  vec_t *order = module_graph_topo_order(graph);
  ASSERT_EQ(vec_get_size(order), 4u);
  /* 每文件恰好一次（含 c 仅 parse 一次）；无后缀 entry 同样收敛到 key。 */
  EXPECT_EQ(module_graph_test_parse_count(), 4u);
  EXPECT_STREQ(module_node_get_key((module_node_t *)vec_get(order, 0)), "c");
  EXPECT_STREQ(module_node_get_key((module_node_t *)vec_get(order, 3)), "main");
  delete_module_graph(&graph);
}

/* 验收④AST 缓存：同一文件被多入口引用只 parse 一次。 */
TEST_F(ModuleGraphBuildTest, SharedDepParsedOnce) {
  enter_case_dir("mgb_shared");
  ASSERT_TRUE(write_file("main.cx",
                         "import u from \"./u.cx\";\n"
                         "import v from \"./u.cx\";\n"));
  ASSERT_TRUE(write_file("u.cx", "var v: i32 = 1;\n"));
  module_graph_t *graph = nullptr;
  ASSERT_EQ(module_graph_build(a, ctx, "main.cx", &graph), 0);
  /* 重复 import 字面量收敛到同名节点：2 文件、2 次 parse。 */
  EXPECT_EQ(module_graph_test_parse_count(), 2u);
  EXPECT_EQ(module_graph_get_node_count(graph), 2u);
  delete_module_graph(&graph);
}

/* 验收③（T2.3）：import + reexport 同目标——deps 合并指针去重，
   同一依赖节点只出现一次（build 层）。 */
TEST_F(ModuleGraphBuildTest, ImportReexportDepsDedup) {
  enter_case_dir("mgb_i_r_dedup");
  ASSERT_TRUE(write_file("main.cx",
                         "import util from \"./util.cx\";\n"
                         "export * from \"./util.cx\";\n"));
  ASSERT_TRUE(write_file("util.cx", "export var v: i32 = 1;\n"));
  module_graph_t *graph = nullptr;
  ASSERT_EQ(module_graph_build(a, ctx, "main.cx", &graph), 0);
  ASSERT_NE(graph, nullptr);
  EXPECT_EQ(module_graph_get_node_count(graph), 2u);
  EXPECT_EQ(module_graph_test_parse_count(), 2u);
  module_node_t *entry = module_graph_find_node(graph, "main");
  ASSERT_NE(entry, nullptr);
  vec_t *deps = module_node_get_deps(entry);
  ASSERT_EQ(vec_get_size(deps), 1u);
  EXPECT_STREQ(module_node_get_key((module_node_t *)vec_get(deps, 0)), "util");
  delete_module_graph(&graph);
}

/* 验收③环检测：a<->b 报 circular import，不栈溢出不死循环。 */
TEST_F(ModuleGraphBuildTest, CircularImport) {
  enter_case_dir("mgb_cycle");
  ASSERT_TRUE(write_file("a.cx", "import b from \"./b.cx\";\n"));
  ASSERT_TRUE(write_file("b.cx", "import a from \"./a.cx\";\n"));
  module_graph_t *graph = nullptr;
  EXPECT_NE(module_graph_build(a, ctx, "a.cx", &graph), 0);
  EXPECT_EQ(graph, nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(ctx));
  EXPECT_GE(clux_context_diag_count(ctx), 1u);
  const char *msg = diag_message(0);
  ASSERT_NE(msg, nullptr);
  EXPECT_NE(strstr(msg, "circular import: a -> b -> a"), nullptr);
}

/* 缺文件诊断：module not found + import 站点位置 + 站点回溯链。 */
TEST_F(ModuleGraphBuildTest, ModuleNotFound) {
  enter_case_dir("mgb_missing");
  ASSERT_TRUE(write_file("main.cx", "import m from \"./missing.cx\";\n"));
  module_graph_t *graph = nullptr;
  EXPECT_NE(module_graph_build(a, ctx, "main.cx", &graph), 0);
  EXPECT_EQ(graph, nullptr);
  EXPECT_TRUE(clux_context_diag_has_error(ctx));
  const char *msg = diag_message(0);
  ASSERT_NE(msg, nullptr);
  EXPECT_NE(strstr(msg, "module not found: 'missing'"), nullptr);
  /* 回溯链：导入方 = 入口 main。 */
  EXPECT_NE(strstr(msg, "(imported from main)"), nullptr);
  /* 站点位置：import 语句处（offset 指向导入方源码文本，行号 0 基）。 */
  const clux_diag_t *d = clux_context_get_diag(ctx, 0);
  ASSERT_NE(d, nullptr);
  const location_t *loc =
      error_get_location((clux_error_t *)clux_diag_get_error(d));
  ASSERT_NE(loc, nullptr);
  EXPECT_NE(loc->begin.offset, nullptr);
  EXPECT_EQ(loc->begin.line, 0u);
}

/* 深层回溯链：main -> a -> missing，诊断含入口到站点完整 import 链。 */
TEST_F(ModuleGraphBuildTest, DeepImportChain) {
  enter_case_dir("mgb_chain");
  ASSERT_TRUE(write_file("main.cx", "import a from \"./a.cx\";\n"));
  ASSERT_TRUE(write_file("a.cx", "import m from \"./missing.cx\";\n"));
  module_graph_t *graph = nullptr;
  EXPECT_NE(module_graph_build(a, ctx, "main.cx", &graph), 0);
  EXPECT_EQ(graph, nullptr);
  const char *msg = diag_message(0);
  ASSERT_NE(msg, nullptr);
  EXPECT_NE(strstr(msg, "module not found: 'missing'"), nullptr);
  EXPECT_NE(strstr(msg, "(imported from main -> a)"), nullptr);
}

/* 嵌套目录判定（T1.4 验收）：'../' 合法消解到项目根内，'../../'
   越出项目根拒绝。entry 允许带子目录前缀。 */
TEST_F(ModuleGraphBuildTest, NestedEntryParentImport) {
  enter_case_dir("mgb_nest");
  mgb_mkdir("cmd");
  ASSERT_TRUE(write_file("cmd/main.cx", "import x from \"../x.cx\";\n"));
  ASSERT_TRUE(write_file("x.cx", "var v: i32 = 1;\n"));
  module_graph_t *graph = nullptr;
  ASSERT_EQ(module_graph_build(a, ctx, "cmd/main.cx", &graph), 0);
  ASSERT_NE(graph, nullptr);
  EXPECT_EQ(module_graph_get_node_count(graph), 2u);
  EXPECT_NE(module_graph_find_node(graph, "x"), nullptr);
  EXPECT_NE(module_graph_find_node(graph, "cmd/main"), nullptr);
  delete_module_graph(&graph);

  /* 同层再入：'../../y.cx' 从 cmd/ 消解越出项目根。 */
  ASSERT_TRUE(write_file("cmd/main.cx", "import x from \"../../y.cx\";\n"));
  graph = nullptr;
  EXPECT_NE(module_graph_build(a, ctx, "cmd/main.cx", &graph), 0);
  EXPECT_EQ(graph, nullptr);
  const char *msg = diag_message(clux_context_diag_count(ctx) - 1u);
  ASSERT_NE(msg, nullptr);
  EXPECT_NE(strstr(msg, "import path escapes project root"), nullptr);
  EXPECT_NE(strstr(msg, "(imported from cmd/main)"), nullptr);
}

/* import 路径形态门（delta-spec §5.20 规则 1）：裸名拒绝。 */
TEST_F(ModuleGraphBuildTest, ImportPathFormInvalid) {
  enter_case_dir("mgb_form");
  ASSERT_TRUE(write_file("main.cx", "import m from \"mod.cx\";\n"));
  module_graph_t *graph = nullptr;
  EXPECT_NE(module_graph_build(a, ctx, "main.cx", &graph), 0);
  EXPECT_EQ(graph, nullptr);
  const char *msg = diag_message(0);
  ASSERT_NE(msg, nullptr);
  EXPECT_NE(strstr(msg, "import path form invalid"), nullptr);
  /* 入口逃逸：'..' 消解越出项目根。 */
  EXPECT_NE(module_graph_build(a, ctx, "../evil.cx", &graph), 0);
  EXPECT_EQ(graph, nullptr);
  msg = diag_message(clux_context_diag_count(ctx) - 1u);
  ASSERT_NE(msg, nullptr);
  EXPECT_NE(strstr(msg, "entry path escapes project root"), nullptr);
}

/* 参数防线：NULL/空串快速失败，不触文件系统。 */
TEST_F(ModuleGraphBuildTest, InvalidArgs) {
  module_graph_t *graph = nullptr;
  EXPECT_EQ(module_graph_build(nullptr, ctx, "a.cx", &graph), 1);
  EXPECT_EQ(module_graph_build(a, nullptr, "a.cx", &graph), 1);
  EXPECT_EQ(module_graph_build(a, ctx, nullptr, &graph), 1);
  EXPECT_EQ(module_graph_build(a, ctx, "", &graph), 1);
  EXPECT_EQ(module_graph_build(a, ctx, "a.cx", nullptr), 1);
  EXPECT_EQ(module_graph_test_parse_count(), 0u);
  EXPECT_EQ(clux_context_diag_count(ctx), 0u);
}

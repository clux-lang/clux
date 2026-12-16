#include "module/graph.h"
#include "core/error.h"
#include "engine/context.h"
#include "parser/node.h"
#include "parser/node_stmt_import.h"
#include "parser/node_stmt_reexport.h"
#include "parser/parser.h"
#include "parser/program.h"
#include <stdio.h>
#include <string.h>

/* ---- 模块图构建主流程（US202612160001 T1.3，delta-design §2.2/§5.3） ----
   入口完整 parse → DFS import/reexport 边解析 → 依赖 parse 缓存
   （每文件只 parse 一次）。三色标记环检测：GRAY 命中即诊断环路径
   快速失败。诊断走 engine context 托管 diag 表（T1.1 裁决③）。 */

/* ---- 测试钩子：parse 调用计数 ---- */

static size_t g_module_graph_parse_count = 0;

size_t module_graph_test_parse_count(void) {
  return g_module_graph_parse_count;
}

void module_graph_test_reset_parse_count(void) {
  g_module_graph_parse_count = 0;
}

/* ---- 建图上下文 ---- */

typedef struct {
  allocator_t *allocator;  /* 借用 */
  clux_context_t *context; /* 借用（诊断通道） */
  module_graph_t *graph;   /* 归属：失败时由本构建器整体释放 */
  vec_t *stack;            /* DFS 环路径回溯栈（module_node_t* 借用） */
  bool failed;
} graph_build_env_t;

/* ---- 文件读取（与 cmd/build.c 同款：rb 全量读入） ---- */

static char *read_source_file(allocator_t *allocator, const char *path) {
  FILE *file = fopen(path, "rb");
  if (!file) {
    return NULL;
  }
  if (fseek(file, 0, SEEK_END) != 0) {
    fclose(file);
    return NULL;
  }
  long length = ftell(file);
  if (length < 0) {
    fclose(file);
    return NULL;
  }
  rewind(file);
  char *source = allocator_alloc(allocator, (size_t)length + 1);
  size_t read = fread(source, 1, (size_t)length, file);
  fclose(file);
  if (read != (size_t)length) {
    allocator_free(allocator, (void **)&source);
    return NULL;
  }
  source[length] = '\0';
  return source;
}

/* ---- loc 源码文本提取（字面量节点不存值，值在源码 range） ----
   unquote=true 时剥字符串字面量的首尾引号（token 覆盖含引号，
   literal.c validate_string_literal 同款假设）。 */

static char *
loc_text_dup(allocator_t *allocator, const location_t *loc, bool unquote) {
  if (!loc || !loc->begin.offset || !loc->end.offset ||
      loc->end.offset < loc->begin.offset) {
    return NULL;
  }
  const char *begin = loc->begin.offset;
  const char *end = loc->end.offset;
  if (unquote && end - begin >= 2 && *begin == '"' && *(end - 1) == '"') {
    begin++;
    end--;
  }
  size_t len = (size_t)(end - begin);
  char *text = allocator_alloc(allocator, len + 1);
  if (!text) {
    return NULL;
  }
  memcpy(text, begin, len);
  text[len] = '\0';
  return text;
}

/* ---- key 派生 ---- */

/* key 剥尾部 ".cx"（无后缀原样返回，新拷贝归调用方）。 */
static char *key_strip_cx(allocator_t *allocator, const char *key) {
  size_t len = strlen(key);
  if (len > 3 && strcmp(key + len - 3, ".cx") == 0) {
    len -= 3;
  }
  char *out = allocator_alloc(allocator, len + 1);
  if (!out) {
    return NULL;
  }
  memcpy(out, key, len);
  out[len] = '\0';
  return out;
}

/* key 最后一段（文件 stem，无 .cx 后缀）。 */
static const char *key_last_segment(const char *key) {
  const char *base = key;
  for (const char *p = key; *p; p++) {
    if (*p == '/') {
      base = p + 1;
    }
  }
  return base;
}

/* key 所在目录（项目根相对，'/' 之前；根级返回 NULL/空串）。 */
static char *key_base_dir(allocator_t *allocator, const char *key) {
  const char *last = key_last_segment(key);
  size_t len = (size_t)(last - key);
  char *out = allocator_alloc(allocator, len + 1);
  if (!out) {
    return NULL;
  }
  memcpy(out, key, len);
  out[len] = '\0';
  return out;
}

/* import 路径形态门（delta-spec §5.20 规则 1）：必须以 "./" 或
   "../" 开头，裸名/绝对路径一律拒绝，不静默尝试任何解析。 */
static bool import_path_form_ok(const char *path) {
  if (path[0] != '.') {
    return false;
  }
  if (path[1] == '/') {
    return true;
  }
  return path[1] == '.' && path[2] == '/';
}

/* ---- 失败诊断 + import 站点回溯链（T1.4，delta-spec §5.20 规则 4） ----
   消息 = head + " (imported from main -> a)"——回溯链取 DFS 栈（从入口
   到导入方的完整 import 链）。tail 为发起导入但尚未入栈的模块 key
   （load_node 边提取期：导入方正在加载不在栈上），可 NULL。链空且
   tail NULL 时省略括号段。 */
static void report_fail(graph_build_env_t *env,
                        const location_t *site,
                        const char *head,
                        const char *tail) {
  string_t *msg = create_string(env->allocator);
  string_append_cstr(msg, head);
  size_t depth = vec_get_size(env->stack);
  if (depth != 0u || (tail && *tail)) {
    string_append_cstr(msg, " (imported from ");
    for (size_t i = 0; i < depth; i++) {
      module_node_t *n = vec_get(env->stack, i);
      string_append_cstr(msg, module_node_get_key(n));
      if (i + 1 < depth || (tail && *tail)) {
        string_append_cstr(msg, " -> ");
      }
    }
    if (tail && *tail) {
      string_append_cstr(msg, tail);
    }
    string_append_cstr(msg, ")");
  }
  clux_context_diag(
      env->context, CLUX_DIAG_ERROR, site, "%s", string_get_data(msg));
  delete_string(&msg);
  env->failed = true;
}

/* ---- 环诊断路径（栈回溯：a -> b -> a） ---- */

static void report_cycle(graph_build_env_t *env,
                         module_node_t *reenter,
                         const location_t *site) {
  size_t depth = vec_get_size(env->stack);
  size_t start = 0;
  for (size_t i = 0; i < depth; i++) {
    module_node_t *n = vec_get(env->stack, i);
    if (n == reenter) {
      start = i; /* 环起点：GRAY 节点在栈中的最早出现 */
      break;
    }
  }
  string_t *path = create_string(env->allocator);
  for (size_t i = start; i < depth; i++) {
    module_node_t *n = vec_get(env->stack, i);
    string_append_cstr(path, module_node_get_key(n));
    string_append_cstr(path, " -> ");
  }
  string_append_cstr(path, module_node_get_key(reenter));
  clux_context_diag(env->context,
                    CLUX_DIAG_ERROR,
                    site,
                    "circular import: %s",
                    string_get_data(path));
  delete_string(&path);
  env->failed = true;
}

/* ---- 单文件 parse + 边提取 ----
   成功返回新节点（已入图，GRAY 标记，边已登记；依赖递归由
   build_node 完成）。失败返回 NULL：入图前失败就地清理（调用方
   删除整图统一回收），并置 env->failed。site 仅用于诊断定位。 */

static module_node_t *
load_node(graph_build_env_t *env, const char *key, const location_t *site) {
  allocator_t *allocator = env->allocator;
  char *file_path = NULL;
  {
    size_t len = strlen(key);
    file_path = allocator_alloc(allocator, len + 4);
    if (!file_path) {
      env->failed = true;
      return NULL;
    }
    memcpy(file_path, key, len);
    memcpy(file_path + len, ".cx", 4);
  }

  /* 读 + parse（每文件一次；命中缓存时本函数不进入）。 */
  parser_t *parser = NULL;
  node_t *ast = NULL;
  char *source = read_source_file(allocator, file_path);
  allocator_free(allocator, (void **)&file_path);
  if (!source) {
    string_t *head = create_string(env->allocator);
    string_append_cstr(head, "module not found: '");
    string_append_cstr(head, key);
    string_append_cstr(head, "'");
    report_fail(env, site, string_get_data(head), NULL);
    delete_string(&head);
    return NULL;
  }
  parser = create_parser(allocator, key, source);
  ast = parser_read_program(allocator, parser);
  g_module_graph_parse_count++;
  vec_t *perrs = parser_get_error(parser);
  if (!ast || (perrs && vec_get_size(perrs) != 0u)) {
    size_t n = perrs ? vec_get_size(perrs) : 0;
    for (size_t i = 0; i < n; i++) {
      clux_error_t *pe = (clux_error_t *)vec_get(perrs, i);
      clux_context_diag(env->context,
                        CLUX_DIAG_ERROR,
                        error_get_location(pe),
                        "%s",
                        error_get_message(pe));
    }
    delete_node(&ast);
    delete_parser(&parser);
    allocator_free(allocator, (void **)&source);
    env->failed = true;
    return NULL;
  }
  delete_parser(&parser);

  /* 建节点：key/stem/source/AST 归节点所有。原始 source buffer 先移交
     节点保活（AST location offset 指向此处），随后 string 副本另存。 */
  module_node_t *node =
      create_module_node(allocator, key, key_last_segment(key));
  if (!node) {
    delete_node(&ast);
    allocator_free(allocator, (void **)&source);
    env->failed = true;
    return NULL;
  }
  module_node_set_source_buf(node, source);
  string_t *source_text = create_string(allocator);
  string_append_cstr(source_text, source);
  module_node_set_source(node, source_text);
  module_node_set_ast(node, ast);

  /* 边提取：import/reexport 语句 → 边登记 + 形态/逃逸门。 */
  vec_t *stmts = node_get_children(ast);
  for (size_t i = 0; i < vec_get_size(stmts); i++) {
    node_t *stmt = vec_get(stmts, i);
    location_t site_loc;
    memset(&site_loc, 0, sizeof(site_loc));
    bool is_import = node_get_kind(stmt) == CLUX_NODE_STMT_IMPORT;
    bool is_reexport = node_get_kind(stmt) == CLUX_NODE_STMT_REEXPORT;
    if (!is_import && !is_reexport) {
      continue;
    }
    const location_t *stmt_loc = node_get_location(stmt);
    if (stmt_loc) {
      site_loc = *stmt_loc;
    }
    node_t *path_node = is_import ? stmt_import_node_get_path(stmt)
                                  : stmt_reexport_node_get_path(stmt);
    char *path_text =
        path_node ? loc_text_dup(allocator, node_get_location(path_node), true)
                  : NULL;
    if (!path_text || !*path_text) {
      report_fail(env,
                  &site_loc,
                  "import path form invalid: missing path literal",
                  key);
      allocator_free(allocator, (void **)&path_text);
      return node;
    }
    if (!import_path_form_ok(path_text)) {
      string_t *head = create_string(allocator);
      string_append_cstr(head, "import path form invalid: '");
      string_append_cstr(head, path_text);
      string_append_cstr(head, "' (must start with ./ or ../)");
      report_fail(env, &site_loc, string_get_data(head), key);
      delete_string(&head);
      allocator_free(allocator, (void **)&path_text);
      return node;
    }
    /* 逃逸门：join 归一，.. 消解越出项目根/绝对路径即拒绝。 */
    char *base_dir = key_base_dir(allocator, key);
    string_t *joined = NULL;
    module_path_status_t join_status =
        module_path_join(allocator, base_dir, path_text, &joined);
    allocator_free(allocator, (void **)&base_dir);
    delete_string(&joined);
    if (join_status != MODULE_PATH_OK) {
      string_t *head = create_string(allocator);
      string_append_cstr(head, "import path escapes project root: '");
      string_append_cstr(head, path_text);
      string_append_cstr(head, "'");
      report_fail(env, &site_loc, string_get_data(head), key);
      delete_string(&head);
      allocator_free(allocator, (void **)&path_text);
      return node;
    }
    if (is_import) {
      node_t *alias_node = stmt_import_node_get_alias(stmt);
      char *alias_text =
          alias_node
              ? loc_text_dup(allocator, node_get_location(alias_node), false)
              : NULL;
      module_node_add_import(node, alias_text, path_text, &site_loc);
      allocator_free(allocator, (void **)&alias_text);
    } else {
      module_node_add_reexport(node, path_text, &site_loc);
    }
    allocator_free(allocator, (void **)&path_text);
  }
  return node;
}

/* ---- DFS 建图 ----
   命中缓存（含 BLACK/GRAY）直接返回；GRAY 命中即环诊断。
   依赖 key 从边路径字面量重算（join 归一），缺文件诊断带边站点。 */

static module_node_t *
build_node(graph_build_env_t *env, const char *key, const location_t *site) {
  allocator_t *allocator = env->allocator;
  module_node_t *found = module_graph_find_node(env->graph, key);
  if (found) {
    if (module_node_get_state(found) == MODULE_STATE_GRAY) {
      report_cycle(env, found, site);
      return NULL;
    }
    return found;
  }

  module_node_t *node = load_node(env, key, site);
  if (!node) {
    return NULL; /* 失败节点未入图，调用方删图时无此节点；env->failed 已置 */
  }
  module_graph_add_node(env->graph, node);
  module_node_set_state(node, MODULE_STATE_GRAY);
  vec_push(env->stack, node);

  /* 依赖解析：import + reexport 合并 deps（指针去重）。 */
  vec_t *edges[2] = {module_node_get_imports(node),
                     module_node_get_reexports(node)};
  for (size_t e = 0; e < 2u && !env->failed; e++) {
    for (size_t i = 0; i < vec_get_size(edges[e]) && !env->failed; i++) {
      const char *path_text = NULL;
      location_t edge_site;
      memset(&edge_site, 0, sizeof(edge_site));
      if (e == 0u) {
        module_import_edge_t *edge = vec_get(edges[e], i);
        path_text = string_get_data(edge->path);
        edge_site = edge->site;
      } else {
        module_reexport_edge_t *edge = vec_get(edges[e], i);
        path_text = string_get_data(edge->path);
        edge_site = edge->site;
      }
      char *base_dir = key_base_dir(allocator, key);
      string_t *joined = NULL;
      module_path_status_t join_status =
          module_path_join(allocator, base_dir, path_text, &joined);
      allocator_free(allocator, (void **)&base_dir);
      if (join_status != MODULE_PATH_OK) {
        string_t *head = create_string(allocator);
        string_append_cstr(head, "import path escapes project root: '");
        string_append_cstr(head, path_text);
        string_append_cstr(head, "'");
        report_fail(env, &edge_site, string_get_data(head), NULL);
        delete_string(&head);
        break;
      }
      char *dep_key = key_strip_cx(allocator, string_get_data(joined));
      delete_string(&joined);
      module_node_t *dep = build_node(env, dep_key, &edge_site);
      allocator_free(allocator, (void **)&dep_key);
      if (env->failed) {
        break;
      }
      if (dep) {
        module_node_add_dep(node, dep);
      }
    }
  }

  vec_pop(env->stack);
  module_node_set_state(node, MODULE_STATE_BLACK);
  return env->failed ? NULL : node;
}

/* ---- 拓扑排序（DFS 后序，叶子先行；幂等：入口重置三色） ---- */

static void topo_visit(module_node_t *node, vec_t *order) {
  if (module_node_get_state(node) != MODULE_STATE_WHITE) {
    return;
  }
  module_node_set_state(node, MODULE_STATE_GRAY);
  vec_t *deps = module_node_get_deps(node);
  for (size_t i = 0; i < vec_get_size(deps); i++) {
    topo_visit((module_node_t *)vec_get(deps, i), order);
  }
  module_node_set_state(node, MODULE_STATE_BLACK);
  vec_push(order, node);
}

vec_t *module_graph_topo_order(module_graph_t *graph) {
  if (!graph) {
    return NULL;
  }
  while (vec_get_size(graph->order) != 0u) {
    (void)vec_pop(graph->order);
  }
  vec_t *nodes = module_graph_get_nodes(graph);
  for (size_t i = 0; i < vec_get_size(nodes); i++) {
    module_node_set_state((module_node_t *)vec_get(nodes, i),
                          MODULE_STATE_WHITE);
  }
  for (size_t i = 0; i < vec_get_size(nodes); i++) {
    topo_visit((module_node_t *)vec_get(nodes, i), graph->order);
  }
  return graph->order;
}

/* ---- 主入口 ---- */

int module_graph_build(allocator_t *allocator,
                       clux_context_t *context,
                       const char *entry_path,
                       module_graph_t **out_graph) {
  if (!allocator || !context || !entry_path || !*entry_path || !out_graph) {
    return 1;
  }
  /* 入口 key：归一（项目根相对）+ 剥 .cx。归一失败（绝对路径/
     越出项目根）以零位置诊断拒绝。 */
  string_t *norm = NULL;
  module_path_status_t status =
      module_path_normalize(allocator, entry_path, &norm);
  if (status != MODULE_PATH_OK) {
    clux_context_diag(context,
                      CLUX_DIAG_ERROR,
                      NULL,
                      "entry path escapes project root: '%s'",
                      entry_path);
    return 1;
  }
  char *entry_key = key_strip_cx(allocator, string_get_data(norm));
  delete_string(&norm);

  graph_build_env_t env;
  memset(&env, 0, sizeof(env));
  env.allocator = allocator;
  env.context = context;
  env.graph = create_module_graph(allocator);
  env.stack = create_vec(allocator);
  if (!env.graph || !env.stack || !entry_key) {
    clux_context_diag(
        context, CLUX_DIAG_ERROR, NULL, "out of memory building module graph");
    allocator_free(allocator, (void **)&entry_key);
    delete_vec(&env.stack);
    delete_module_graph(&env.graph);
    return 1;
  }

  module_node_t *entry = build_node(&env, entry_key, NULL);
  allocator_free(allocator, (void **)&entry_key);
  delete_vec(&env.stack);
  if (!entry || env.failed) {
    delete_module_graph(&env.graph);
    return 1;
  }
  module_graph_topo_order(env.graph);
  *out_graph = env.graph;
  return 0;
}

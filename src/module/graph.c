#include "module/graph.h"
#include "core/hash.h"
#include <string.h>

/* ---- 规范路径归一 ----
   段级两态扫描：段缓冲只做追加与回退，段起点记入 marks（vec 存 size_t
   编码指针）；'..' 触发回退，marks 空即项目根逃逸。分隔符 '/' 与 '\'
   同为段界（Windows 反斜杠归一，delta-design §6 路径归一行）。 */

static bool path_is_absolute(const char *path) {
  if (path[0] == '/' || path[0] == '\\') {
    return true;
  }
  /* Windows 盘符前缀（X:）——绝对路径按项目根逃逸拒绝。 */
  if (((path[0] >= 'a' && path[0] <= 'z') ||
       (path[0] >= 'A' && path[0] <= 'Z')) &&
      path[1] == ':') {
    return true;
  }
  return false;
}

static module_path_status_t path_normalize_impl(allocator_t *allocator,
                                                const char *path,
                                                string_t **out_path) {
  if (!allocator || !path || !*path || !out_path) {
    return MODULE_PATH_ERR_INVALID;
  }
  if (path_is_absolute(path)) {
    return MODULE_PATH_ERR_ESCAPE;
  }
  string_t *result = create_string(allocator);
  vec_t *marks = create_vec(allocator);
  const char *p = path;
  module_path_status_t status = MODULE_PATH_OK;
  while (*p) {
    /* 跳到下一段首。 */
    while (*p == '/' || *p == '\\') {
      p++;
    }
    const char *seg = p;
    while (*p && *p != '/' && *p != '\\') {
      p++;
    }
    size_t len = (size_t)(p - seg);
    if (len == 0 || (len == 1 && seg[0] == '.')) {
      continue; /* 空段（重复斜杠）与 '.' 段折叠 */
    }
    if (len == 2 && seg[0] == '.' && seg[1] == '.') {
      if (vec_get_size(marks) == 0u) {
        status = MODULE_PATH_ERR_ESCAPE; /* '..' 消解越出项目根 */
        break;
      }
      size_t mark = (size_t)(uintptr_t)vec_get(marks, vec_get_size(marks) - 1u);
      (void)vec_pop(marks);
      string_resize(result, mark);
      continue;
    }
    /* mark 记段首（分隔符之前）；'..' 回退到 mark 后由后续 append 重新
       补分隔符，避免残留悬空 '/'。 */
    size_t mark = string_get_size(result);
    if (mark != 0u) {
      string_append_char(result, '/');
    }
    vec_push(marks, (void *)(uintptr_t)mark);
    string_append(result, seg, len);
  }
  delete_vec(&marks);
  if (status != MODULE_PATH_OK) {
    delete_string(&result);
    return status;
  }
  *out_path = result;
  return MODULE_PATH_OK;
}

module_path_status_t module_path_normalize(allocator_t *allocator,
                                           const char *path,
                                           string_t **out_path) {
  return path_normalize_impl(allocator, path, out_path);
}

module_path_status_t module_path_join(allocator_t *allocator,
                                      const char *base_dir,
                                      const char *rel_path,
                                      string_t **out_path) {
  if (!allocator || !rel_path || !*rel_path || !out_path) {
    return MODULE_PATH_ERR_INVALID;
  }
  if (!base_dir || !*base_dir) {
    return path_normalize_impl(allocator, rel_path, out_path);
  }
  string_t *combined = create_string(allocator);
  string_append_cstr(combined, base_dir);
  string_append_char(combined, '/');
  string_append_cstr(combined, rel_path);
  module_path_status_t status =
      path_normalize_impl(allocator, string_get_data(combined), out_path);
  delete_string(&combined);
  return status;
}

/* ---- 模块节点 ---- */

module_node_t *create_module_node(allocator_t *allocator,
                                  const char *key,
                                  const char *display_name) {
  if (!allocator || !key || !*key || !display_name) {
    return NULL;
  }
  module_node_t *self = allocator_alloc(allocator, sizeof(module_node_t));
  if (!self) {
    return NULL;
  }
  memset(self, 0, sizeof(module_node_t));
  self->allocator =
      allocator; /* 借用（string_t 不透明，销毁取分配器走此字段） */
  self->key = create_string(allocator);
  string_append_cstr(self->key, key);
  self->display_name = create_string(allocator);
  string_append_cstr(self->display_name, display_name);
  self->imports = create_vec(allocator);
  self->reexports = create_vec(allocator);
  self->deps = create_vec(allocator);
  self->state = MODULE_STATE_WHITE;
  return self;
}

void delete_module_node(module_node_t **node) {
  if (!node || !*node) {
    return;
  }
  module_node_t *self = *node;
  allocator_t *allocator = self->allocator;
  delete_string(&self->key);
  delete_string(&self->display_name);
  delete_string(&self->source);
  allocator_free(allocator, (void **)&self->source_buf);
  delete_node(&self->ast);
  for (size_t i = 0; i < vec_get_size(self->imports); i++) {
    module_import_edge_t *edge = vec_get(self->imports, i);
    delete_string(&edge->alias);
    delete_string(&edge->path);
    allocator_free(allocator, (void **)&edge);
  }
  delete_vec(&self->imports);
  for (size_t i = 0; i < vec_get_size(self->reexports); i++) {
    module_reexport_edge_t *edge = vec_get(self->reexports, i);
    delete_string(&edge->path);
    allocator_free(allocator, (void **)&edge);
  }
  delete_vec(&self->reexports);
  /* deps 为借用指针（指向同图 nodes），不释放指向对象。 */
  delete_vec(&self->deps);
  allocator_free(allocator, (void **)&self);
  *node = NULL;
}

static void node_set_owner_string(string_t **slot, string_t *value) {
  if (*slot) {
    delete_string(slot);
  }
  *slot = value;
}

void module_node_set_source(module_node_t *self, string_t *source) {
  if (!self) {
    return;
  }
  node_set_owner_string(&self->source, source);
}

void module_node_set_ast(module_node_t *self, node_t *ast) {
  if (!self) {
    return;
  }
  if (self->ast) {
    delete_node(&self->ast);
  }
  self->ast = ast;
}

void module_node_set_source_buf(module_node_t *self, char *buf) {
  if (!self) {
    return;
  }
  if (self->source_buf) {
    allocator_free(self->allocator, (void **)&self->source_buf);
  }
  self->source_buf = buf;
}

module_import_edge_t *module_node_add_import(module_node_t *self,
                                             const char *alias,
                                             const char *path,
                                             const location_t *site) {
  if (!self || !path || !*path) {
    return NULL;
  }
  allocator_t *allocator = self->allocator;
  module_import_edge_t *edge =
      allocator_alloc(allocator, sizeof(module_import_edge_t));
  if (!edge) {
    return NULL;
  }
  memset(edge, 0, sizeof(module_import_edge_t));
  if (alias && *alias) {
    edge->alias = create_string(allocator);
    string_append_cstr(edge->alias, alias);
  }
  edge->path = create_string(allocator);
  string_append_cstr(edge->path, path);
  if (site) {
    edge->site = *site; /* 值拷贝（filename 指向借用由 parser 生命周期保证） */
  }
  vec_push(self->imports, edge);
  return edge;
}

module_reexport_edge_t *module_node_add_reexport(module_node_t *self,
                                                 const char *path,
                                                 const location_t *site) {
  if (!self || !path || !*path) {
    return NULL;
  }
  allocator_t *allocator = self->allocator;
  module_reexport_edge_t *edge =
      allocator_alloc(allocator, sizeof(module_reexport_edge_t));
  if (!edge) {
    return NULL;
  }
  memset(edge, 0, sizeof(module_reexport_edge_t));
  edge->path = create_string(allocator);
  string_append_cstr(edge->path, path);
  if (site) {
    edge->site = *site;
  }
  vec_push(self->reexports, edge);
  return edge;
}

bool module_node_add_dep(module_node_t *self, module_node_t *dep) {
  if (!self || !dep) {
    return false;
  }
  for (size_t i = 0; i < vec_get_size(self->deps); i++) {
    if (vec_get(self->deps, i) == dep) {
      return false; /* 指针判重：import+reexport 合并 deps 无重复节点 */
    }
  }
  vec_push(self->deps, dep);
  return true;
}

const char *module_node_get_key(module_node_t *self) {
  return self ? string_get_data(self->key) : NULL;
}

const char *module_node_get_display_name(module_node_t *self) {
  return self ? string_get_data(self->display_name) : NULL;
}

string_t *module_node_get_source(module_node_t *self) {
  return self ? self->source : NULL;
}

node_t *module_node_get_ast(module_node_t *self) {
  return self ? self->ast : NULL;
}

vec_t *module_node_get_imports(module_node_t *self) {
  return self ? self->imports : NULL;
}

vec_t *module_node_get_reexports(module_node_t *self) {
  return self ? self->reexports : NULL;
}

vec_t *module_node_get_deps(module_node_t *self) {
  return self ? self->deps : NULL;
}

module_state_t module_node_get_state(module_node_t *self) {
  return self ? self->state : MODULE_STATE_WHITE;
}

void module_node_set_state(module_node_t *self, module_state_t state) {
  if (self) {
    self->state = state;
  }
}

/* ---- 模块图 ---- */

module_graph_t *create_module_graph(allocator_t *allocator) {
  if (!allocator) {
    return NULL;
  }
  module_graph_t *self = allocator_alloc(allocator, sizeof(module_graph_t));
  if (!self) {
    return NULL;
  }
  memset(self, 0, sizeof(module_graph_t));
  self->allocator = allocator;
  self->nodes = create_vec(allocator);
  self->by_key = create_rbtree(allocator);
  self->order = create_vec(allocator);
  return self;
}

/* by_key 桶回调：桶是图在 add 期 create 的 vec，随图销毁逐桶释放
   （桶内 node 指针与 nodes 同批归图释放，桶不释放指向对象）。 */
static void
graph_delete_bucket_callback(uintptr_t key, void *value, void *user_data) {
  (void)key;
  (void)user_data;
  vec_t *bucket = (vec_t *)value;
  delete_vec(&bucket);
}

void delete_module_graph(module_graph_t **graph) {
  if (!graph || !*graph) {
    return;
  }
  module_graph_t *self = *graph;
  for (size_t i = 0; i < vec_get_size(self->nodes); i++) {
    module_node_t *node = vec_get(self->nodes, i);
    delete_module_node(&node);
  }
  delete_vec(&self->nodes);
  /* 桶：hash(规范路径) -> vec_t* 桶（桶内 node 借用）；
     rbtree 无 erase-all API，遍历桶逐删后再删树自身。 */
  rbtree_foreach(self->by_key, graph_delete_bucket_callback, NULL);
  delete_rbtree(&self->by_key);
  delete_vec(&self->order);
  allocator_free(self->allocator, (void **)&self);
  *graph = NULL;
}

bool module_graph_add_node(module_graph_t *graph, module_node_t *node) {
  if (!graph || !node || !module_node_get_key(node)) {
    return false;
  }
  const char *key = module_node_get_key(node);
  uint32_t hash = hash_sdb(key);
  vec_t *bucket = rbtree_find(graph->by_key, hash);
  if (!bucket) {
    bucket = create_vec(graph->allocator);
    rbtree_insert(graph->by_key, hash, bucket);
  } else {
    /* 同键多语义——分桶+谓词判别（hash 冲突/重名靠桶内 strcmp 精确匹配）。 */
    for (size_t i = 0; i < vec_get_size(bucket); i++) {
      module_node_t *existing = vec_get(bucket, i);
      if (strcmp(module_node_get_key(existing), key) == 0) {
        return false; /* 规范路径唯一 key：先注册者保留，本次不入图 */
      }
    }
  }
  vec_push(bucket, node);
  vec_push(graph->nodes, node);
  return true;
}

module_node_t *module_graph_find_node(module_graph_t *graph, const char *key) {
  if (!graph || !key) {
    return NULL;
  }
  vec_t *bucket = rbtree_find(graph->by_key, hash_sdb(key));
  if (!bucket) {
    return NULL;
  }
  for (size_t i = 0; i < vec_get_size(bucket); i++) {
    module_node_t *node = vec_get(bucket, i);
    if (strcmp(module_node_get_key(node), key) == 0) {
      return node;
    }
  }
  return NULL;
}

size_t module_graph_get_node_count(module_graph_t *graph) {
  return graph ? vec_get_size(graph->nodes) : 0u;
}

vec_t *module_graph_get_nodes(module_graph_t *graph) {
  return graph ? graph->nodes : NULL;
}

vec_t *module_graph_get_order(module_graph_t *graph) {
  return graph ? graph->order : NULL;
}

allocator_t *module_graph_get_allocator(module_graph_t *graph) {
  return graph ? graph->allocator : NULL;
}

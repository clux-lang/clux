#ifndef _H_MODULE_GRAPH_
#define _H_MODULE_GRAPH_
#include "core/allocator.h"
#include "core/location.h"
#include "core/rbtree.h"
#include "core/string.h"
#include "core/vec.h"
#include "parser/node.h"
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
/* 编译期模块图（US202612160001 delta-design §2.1/§3.1）：位于 parser 之上、
   cmd 之下的编译期概念——路径归一、import/reexport 边、拓扑序。与
   src/engine/module.c（运行时命名边界对象）同名不同层，物理分离。
   所有权协议：key/display_name/source/ast/imports/reexports 归节点，
   图销毁时随节点 delete；nodes/by_key 桶/order 归图；deps 为借用指针
   （指向本图 nodes 内节点，不转移所有权）。 */

/* ---- 规范路径归一（delta-spec §5.20 规则 1/2，项目根=执行目录分支） ---- */

typedef enum {
  MODULE_PATH_OK = 0,
  MODULE_PATH_ERR_INVALID, /* 入参 NULL/空串/出参 NULL */
  /* `..` 段消解越出项目根（多级 ../ 攀爬越界），或绝对路径（前导 '/'、
     Windows 盘符前缀）——不静默尝试解析项目根外文件。 */
  MODULE_PATH_ERR_ESCAPE,
} module_path_status_t;

/* 分隔符统一正斜杠、`.`/`..` 段消解、重复斜杠折叠、尾部斜杠剥除。
   成功时出参为新建 string_t*（归调用方），失败时出参不写。 */
module_path_status_t module_path_normalize(allocator_t *allocator,
                                           const char *path,
                                           string_t **out_path);

/* 导入路径拼接：base_dir 为导入方文件所在目录（项目根相对规范路径），
   rel_path 为 import 字面量路径。拼接后归一；`..` 消解越出项目根即
   ESCAPE。base_dir 为 NULL/空串时等价于直接归一 rel_path。 */
module_path_status_t module_path_join(allocator_t *allocator,
                                      const char *base_dir,
                                      const char *rel_path,
                                      string_t **out_path);

/* ---- 模块节点 ---- */

typedef enum {
  MODULE_STATE_WHITE = 0, /* 未访问 */
  MODULE_STATE_GRAY,      /* DFS 进行中（环检测标记） */
  MODULE_STATE_BLACK,     /* 完成 */
} module_state_t;

typedef struct _module_import_edge_t {
  string_t *alias; /* 模块别名，可 NULL（容错）；归边所有 */
  string_t *path;  /* import 路径字面量原文；归边所有 */
  location_t site; /* import 语句站点位置（诊断回溯链锚点） */
} module_import_edge_t;

typedef struct _module_reexport_edge_t {
  string_t *path;  /* reexport 路径字面量原文；归边所有 */
  location_t site; /* reexport 语句站点位置 */
} module_reexport_edge_t;

typedef struct _module_node_t {
  allocator_t
      *allocator; /* 借用（string_t 不透明取不到分配器，销毁走此字段） */
  string_t *key;  /* 规范路径（项目根相对，全图唯一 key） */
  string_t *display_name; /* 文件 stem（展示/诊断用） */
  string_t *source;       /* 源码文本副本（建图期读入，可 NULL）；归节点所有 */
  char *source_buf; /* 原始源码缓冲（AST location offset 指向此处，
                       节点生命周期内保活；归节点所有，可 NULL */
  node_t *ast;      /* 缓存的完整 program AST（可 NULL）；归节点所有 */
  vec_t *imports;   /* module_import_edge_t* */
  vec_t *reexports; /* module_reexport_edge_t* */
  vec_t *deps;      /* module_node_t*（借用，import+reexport 合并去重） */
  module_state_t state; /* DFS 三色（环检测） */
} module_node_t;

/* key/display_name 复制入参；节点初始 WHITE，imports/reexports/deps 空。 */
module_node_t *create_module_node(allocator_t *allocator,
                                  const char *key,
                                  const char *display_name);
void delete_module_node(module_node_t **node);

/* 接管所有权（旧值先释放）；NULL 入参等价于清除。 */
void module_node_set_source(module_node_t *self, string_t *source);
void module_node_set_ast(module_node_t *self, node_t *ast);
/* 接管原始源码缓冲所有权（allocator_alloc 块，随节点释放）：
   AST location offset 指向该缓冲，节点生命周期内必须保活——
   建图方读入文件后立即移交，不得提前 allocator_free。 */
void module_node_set_source_buf(module_node_t *self, char *buf);

/* 登记一条 import/reexport 边（返回新建边；path/site 复制入参，alias 可
   NULL），同一节点的 deps 由建图方在建边解析后经 add_dep 合并。 */
module_import_edge_t *module_node_add_import(module_node_t *self,
                                             const char *alias,
                                             const char *path,
                                             const location_t *site);
module_reexport_edge_t *module_node_add_reexport(module_node_t *self,
                                                 const char *path,
                                                 const location_t *site);

/* 依赖去重登记（按指针判等）；重复返回 false，首次登记返回 true。 */
bool module_node_add_dep(module_node_t *self, module_node_t *dep);

const char *module_node_get_key(module_node_t *self);
const char *module_node_get_display_name(module_node_t *self);
string_t *module_node_get_source(module_node_t *self);
node_t *module_node_get_ast(module_node_t *self);
vec_t *module_node_get_imports(module_node_t *self);
vec_t *module_node_get_reexports(module_node_t *self);
vec_t *module_node_get_deps(module_node_t *self);
module_state_t module_node_get_state(module_node_t *self);
void module_node_set_state(module_node_t *self, module_state_t state);

/* ---- 模块图 ---- */

typedef struct _module_graph_t {
  allocator_t *allocator; /* 借用 */
  vec_t *nodes;           /* module_node_t*（入口优先，建图序） */
  rbtree_t *by_key;       /* hash_sdb(key) -> vec_t* 桶，桶内 strcmp 精确匹配 */
  vec_t *order;           /* 拓扑序结果（module_node_t*，叶子先行；建图方填） */
} module_graph_t;

module_graph_t *create_module_graph(allocator_t *allocator);
/* 销毁：逐节点 delete（含 AST/source/边），随后 by_key 桶、order、自身。 */
void delete_module_graph(module_graph_t **graph);

/* 节点入图：key 唯一（hash 桶 + strcmp）；重名返回 false 且不接管节点
   （先注册者保留，调用方自行处置），成功返回 true 且节点归图所有。 */
bool module_graph_add_node(module_graph_t *graph, module_node_t *node);

/* 按规范路径查节点，未找到返回 NULL。 */
module_node_t *module_graph_find_node(module_graph_t *graph, const char *key);

size_t module_graph_get_node_count(module_graph_t *graph);
vec_t *module_graph_get_nodes(module_graph_t *graph);
vec_t *module_graph_get_order(module_graph_t *graph);
allocator_t *module_graph_get_allocator(module_graph_t *graph);

/* ---- 模块图构建（delta-design §2.2/§4.1/§5.3） ---- */

/* engine 层 context（诊断通道，T1.1 裁决③：复用 engine 托管 diag 表，
   与 error 值通道互不相交）；此处前向声明避免拖入 engine 头依赖。 */
typedef struct _clux_context_t clux_context_t;

/* 构建模块图：入口完整 parse → DFS import/reexport 边解析 → 全部
   依赖 parse 缓存（每文件只 parse 一次，delta-design §2.2）。
   key 协议：entry_path 归一后剥 .cx 后缀即模块 key；import 字面量
   以导入方所在目录 join 归一得依赖 key，补 .cx 读文件。
   诊断（全英文）经 context 托管 diag 表快速失败：
   - import path form invalid（非 ./ ../ 开头）
   - import path escapes project root（.. 消解越出项目根/绝对路径）
   - module not found（补 .cx 后文件不存在，含 import 站点位置）
   - circular import（含环路径 a -> b -> a）
   三色标记 GRAY 命中即环，不栈溢出不死循环。返回 0 成功；
   失败返回非 0（内部部分图已整体释放，*out_graph 不写）。 */
int module_graph_build(allocator_t *allocator,
                       clux_context_t *context,
                       const char *entry_path,
                       module_graph_t **out_graph);

/* 拓扑排序：DFS 后序，叶子先行（依赖先于依赖者）。结果写入并返回
   内部 order（借用，module_node_t* 列表）；可重复调用，幂等。 */
vec_t *module_graph_topo_order(module_graph_t *graph);

/* 测试钩子（仅单测观测用）：建图期 parser_read_program 调用计数
   ——「每文件只 parse 一次」验收的计数断言通道。 */
size_t module_graph_test_parse_count(void);
void module_graph_test_reset_parse_count(void);

#ifdef __cplusplus
}
#endif
#endif

#include "sema/use_registry.h"

#include "core/hash.h"
#include "core/rbtree.h"
#include "core/vec.h"
#include <stdlib.h>
#include <string.h>

/* ---- 引用登记表实现（US202612180001 delta-design §3.1/D6） ----
   索引形态沿用「粗键分桶 + 桶内判别」模式：rbtree 按字符串 hash 分桶，
   桶内 vec 线性 strcmp 判别（判别逻辑归语义模块——本模块即容器
   调用方，key 由本模块提供）。编译单元实体规模（函数+全局 var）
   桶内常数级，登记摊还 O(1)。

   幂等不变式（spec §5.30 规则 1）：登记点集合固定 + set 语义 +
   BFS 确定性——同一源码复跑登记表状态与 finalize 结果完全一致。 */

typedef struct use_entry_t {
  char *id;             /* 实体 id 副本（本表持有，随 destroy 释放） */
  unsigned exempt;      /* use_exempt_kind_t 位图（豁免面叠加） */
  bool module_used;     /* referrer=NULL 的模块级/init 引用（活根候选） */
  vec_t *edges;         /* 出边目标 id 副本列表（登记即建边，set 语义） */
  vec_t *params_read;   /* 已读形参名副本列表（set 语义） */
  size_t seq;           /* 首次登记序（报根排序的源码序代理） */
  size_t dead_indegree; /* 死内部入边数（Kahn 剥离计数，仅 finalize 用） */
  bool reachable;       /* finalize 结果位（活根可达闭包） */
  bool suppressed;      /* 死闭包抑制标记（被死根吸收或级联吸收） */
  bool dead_root;       /* 死闭包报根（死入度 0 或残料登记序首） */
  bool is_alias; /* 归并后别名条目：状态已转移至 canonical，
                            不参与死根报点（canonical 单点承载） */
} use_entry_t;

struct _use_registry_t {
  allocator_t *channel; /* 块内存统一通道（借用，不持有） */
  rbtree_t *by_hash;    /* hash_sdb(id) → vec_t* 桶（entry* 列表） */
  vec_t *entries;       /* 全部 entry*（登记序，源码序遍历通道） */
  size_t next_seq;      /* 登记序发号器 */
  bool finalized;       /* finalize 幂等标志（结果位固化） */
};

/* ---- 内部工具 ---- */

static char *use_clone_str(use_registry_t *reg, const char *src) {
  size_t len = strlen(src);
  char *copy = allocator_alloc(reg->channel, len + 1);
  if (!copy) {
    return NULL;
  }
  memcpy(copy, src, len + 1);
  return copy;
}

/* 桶内判别：按 id 精确匹配（谓词归本模块，容器只管粗键）。 */
static use_entry_t *use_bucket_find(const vec_t *bucket, const char *id) {
  for (size_t idx = 0; idx < vec_get_size((vec_t *)bucket); idx++) {
    use_entry_t *entry = vec_get((vec_t *)bucket, idx);
    if (strcmp(entry->id, id) == 0) {
      return entry;
    }
  }
  return NULL;
}

static vec_t *use_bucket_get(use_registry_t *reg, uintptr_t hash) {
  return (vec_t *)rbtree_find(reg->by_hash, hash);
}

static use_entry_t *use_entry_find(use_registry_t *reg, const char *id) {
  vec_t *bucket = use_bucket_get(reg, hash_sdb(id));
  return bucket ? use_bucket_find(bucket, id) : NULL;
}

/* find_or_create：未登记实体首登建项（seq 即源码序代理）。失败路径
   不留半建条目（OOM 时逐块回收后返回 NULL）。 */
static use_entry_t *use_entry_intern(use_registry_t *reg, const char *id) {
  use_entry_t *entry = use_entry_find(reg, id);
  if (entry) {
    return entry;
  }
  uintptr_t hash = hash_sdb(id);
  vec_t *bucket = use_bucket_get(reg, hash);
  if (!bucket) {
    bucket = create_vec(reg->channel);
    if (!bucket) {
      return NULL;
    }
    /* rbtree_insert 新 key 固定返回 NULL（返回值为被替换旧值），此处
       key 必为新（桶不存在才建），失败仅剩 OOM abort 一路。 */
    (void)rbtree_insert(reg->by_hash, hash, bucket);
  }
  entry = allocator_alloc(reg->channel, sizeof(use_entry_t));
  if (!entry) {
    return NULL;
  }
  memset(entry, 0, sizeof(*entry));
  entry->id = use_clone_str(reg, id);
  entry->edges = create_vec(reg->channel);
  entry->params_read = create_vec(reg->channel);
  if (!entry->id || !entry->edges || !entry->params_read) {
    /* allocator 通道 OOM 即 abort，此为防御回滚（不留半建条目） */
    allocator_free(reg->channel, (void **)&entry->id);
    delete_vec(&entry->edges);
    delete_vec(&entry->params_read);
    allocator_free(reg->channel, (void **)&entry);
    return NULL;
  }
  entry->seq = reg->next_seq++;
  vec_push(bucket, entry);
  vec_push(reg->entries, entry);
  return entry;
}

/* 列表内 id 存在性（set 语义幂等判别）。 */
static bool use_list_contains(const vec_t *list, const char *id) {
  for (size_t idx = 0; idx < vec_get_size((vec_t *)list); idx++) {
    if (strcmp((const char *)vec_get((vec_t *)list, idx), id) == 0) {
      return true;
    }
  }
  return false;
}

/* set 语义追加：已存在 no-op；新元素压入副本。 */
static int use_list_add(use_registry_t *reg, vec_t *list, const char *id) {
  if (use_list_contains(list, id)) {
    return 0;
  }
  char *copy = use_clone_str(reg, id);
  if (!copy) {
    return -1;
  }
  vec_push(list, copy);
  return 0;
}

/* ---- 生命周期 ---- */

use_registry_t *use_registry_create(allocator_t *channel) {
  if (!channel) {
    return NULL;
  }
  use_registry_t *reg = allocator_alloc(channel, sizeof(use_registry_t));
  if (!reg) {
    return NULL;
  }
  memset(reg, 0, sizeof(*reg));
  reg->channel = channel;
  reg->by_hash = create_rbtree(channel);
  reg->entries = create_vec(channel);
  if (!reg->by_hash || !reg->entries) {
    delete_rbtree(&reg->by_hash);
    delete_vec(&reg->entries);
    allocator_free(channel, (void **)&reg);
    return NULL;
  }
  return reg;
}

/* 桶销毁回调：桶 vec 本体销毁（entry 已随 entries 通道逐条释放）。 */
static void use_bucket_drop(uintptr_t key, void *value, void *user_data) {
  (void)key;
  allocator_t *channel = (allocator_t *)user_data;
  vec_t *bucket = (vec_t *)value;
  delete_vec(&bucket);
  (void)channel;
}

void use_registry_destroy(use_registry_t **reg) {
  if (!reg || !*reg) {
    return;
  }
  use_registry_t *self = *reg;
  *reg = NULL;
  allocator_t *channel = self->channel;
  for (size_t idx = 0; idx < vec_get_size(self->entries); idx++) {
    use_entry_t *entry = vec_get(self->entries, idx);
    for (size_t e = 0; e < vec_get_size(entry->edges); e++) {
      char *edge = vec_get(entry->edges, e);
      allocator_free(channel, (void **)&edge);
    }
    delete_vec(&entry->edges);
    for (size_t p = 0; p < vec_get_size(entry->params_read); p++) {
      char *param = vec_get(entry->params_read, p);
      allocator_free(channel, (void **)&param);
    }
    delete_vec(&entry->params_read);
    allocator_free(channel, (void **)&entry->id);
    allocator_free(channel, (void **)&entry);
  }
  delete_vec(&self->entries);
  rbtree_foreach(self->by_hash, use_bucket_drop, channel);
  delete_rbtree(&self->by_hash);
  allocator_free(channel, (void **)&self);
}

/* ---- 登记谓词 API ---- */

/* 声明建项：install 层对模块级声明（函数/全局 var）零登记兜底——
   仅入表不置任何标志位，保证「无引用无豁免」实体也有条目可报死根；
   后续 mark/exempt 复用同一条目。与 use_mark_use(NULL, ...) 的区别：
   声明不构成引用（module_used 不置位）。幂等，返回 0 成功。 */
int use_mark_declare(use_registry_t *reg, const char *entity_id) {
  if (!reg || !entity_id) {
    return -1;
  }
  return use_entry_intern(reg, entity_id) ? 0 : -1;
}

int use_mark_use(use_registry_t *reg,
                 const char *referrer_id,
                 const char *entity_id) {
  if (!reg || !entity_id) {
    return -1;
  }
  use_entry_t *entity = use_entry_intern(reg, entity_id);
  if (!entity) {
    return -1;
  }
  if (!referrer_id) {
    /* 模块级/init 引用：entity 直接成为活根候选。 */
    entity->module_used = true;
    return 0;
  }
  use_entry_t *referrer = use_entry_intern(reg, referrer_id);
  if (!referrer) {
    return -1;
  }
  return use_list_add(reg, referrer->edges, entity_id);
}

int use_mark_exempt(use_registry_t *reg,
                    const char *entity_id,
                    use_exempt_kind_t kind) {
  if (!reg || !entity_id) {
    return -1;
  }
  use_entry_t *entry = use_entry_intern(reg, entity_id);
  if (!entry) {
    return -1;
  }
  entry->exempt |= (unsigned)kind;
  return 0;
}

int use_mark_param(use_registry_t *reg,
                   const char *func_id,
                   const char *param) {
  if (!reg || !func_id || !param) {
    return -1;
  }
  use_entry_t *entry = use_entry_intern(reg, func_id);
  if (!entry) {
    return -1;
  }
  return use_list_add(reg, entry->params_read, param);
}

int use_alias(use_registry_t *reg,
              const char *alias_id,
              const char *canonical_id) {
  if (!reg || !alias_id || !canonical_id ||
      strcmp(alias_id, canonical_id) == 0) {
    return -1;
  }
  use_entry_t *alias = use_entry_find(reg, alias_id);
  if (!alias) {
    return 0; /* 无 pre-mount 登记：零转移（多数函数零登记常态） */
  }
  use_entry_t *canonical = use_entry_intern(reg, canonical_id);
  if (!canonical) {
    return -1;
  }
  canonical->exempt |= alias->exempt;
  canonical->module_used = canonical->module_used || alias->module_used;
  for (size_t idx = 0; idx < vec_get_size(alias->edges); idx++) {
    if (use_list_add(reg,
                     canonical->edges,
                     (const char *)vec_get(alias->edges, idx)) != 0) {
      return -1;
    }
  }
  for (size_t idx = 0; idx < vec_get_size(alias->params_read); idx++) {
    if (use_list_add(reg,
                     canonical->params_read,
                     (const char *)vec_get(alias->params_read, idx)) != 0) {
      return -1;
    }
  }
  /* 入边改写：typecheck（mount 前层）登记的边目标是原名文本，他者
     入边存在 referrer 的 edges 列表里、无法随条目状态转移——归并点
     就地把全表出边中的别名文本改写为 canonical id（D2 键协议收口）。
     同条目既有别名边又有 id 边（先别名后 id 两轮登记）时去重释放。 */
  for (size_t idx = 0; idx < vec_get_size(reg->entries); idx++) {
    use_entry_t *entry = vec_get(reg->entries, idx);
    size_t e = 0;
    while (e < vec_get_size(entry->edges)) {
      char *edge = vec_get(entry->edges, e);
      if (strcmp(edge, alias_id) != 0) {
        e++;
        continue;
      }
      if (use_list_contains(entry->edges, canonical_id)) {
        char *dup = vec_erase(entry->edges, e);
        allocator_free(reg->channel, (void **)&dup);
        continue; /* erase 后续元素前移，复检同槽 */
      }
      char *copy = use_clone_str(reg, canonical_id);
      if (!copy) {
        return -1;
      }
      allocator_free(reg->channel, (void **)&edge);
      vec_set(entry->edges, e, copy);
      e++;
    }
  }
  /* 别名条目抽空 + 标记：状态已单点转移到 canonical，别名不重复承载
     （否则 finalize 可达/死根双报）。抽空后幂等复归并零转移。 */
  alias->is_alias = true;
  alias->exempt = 0;
  alias->module_used = false;
  while (vec_get_size(alias->edges) > 0) {
    char *edge = vec_get(alias->edges, vec_get_size(alias->edges) - 1);
    vec_pop(alias->edges);
    allocator_free(reg->channel, (void **)&edge);
  }
  while (vec_get_size(alias->params_read) > 0) {
    char *param =
        vec_get(alias->params_read, vec_get_size(alias->params_read) - 1);
    vec_pop(alias->params_read);
    allocator_free(reg->channel, (void **)&param);
  }
  return 0;
}

/* ---- 闭包计算（delta-design D6，finalize 单点） ---- */

/* 可达传播：worklist BFS 沿出边传播 reachable（O(V+E)，环安全——
   visited 位即入队条件，死互递归环不可达则整体不入队）。 */
static void use_propagate_reachable(use_registry_t *reg) {
  vec_t *worklist = create_vec(reg->channel);
  if (!worklist) {
    return;
  }
  for (size_t idx = 0; idx < vec_get_size(reg->entries); idx++) {
    use_entry_t *entry = vec_get(reg->entries, idx);
    if ((entry->exempt != 0 || entry->module_used) && !entry->reachable) {
      entry->reachable = true;
      vec_push(worklist, entry);
    }
  }
  size_t cursor = 0;
  while (cursor < vec_get_size(worklist)) {
    use_entry_t *entry = vec_get(worklist, cursor++);
    for (size_t e = 0; e < vec_get_size(entry->edges); e++) {
      const char *target_id = vec_get(entry->edges, e);
      use_entry_t *target = use_entry_find(reg, target_id);
      if (target && !target->reachable) {
        target->reachable = true;
        vec_push(worklist, target);
      }
    }
  }
  delete_vec(&worklist);
}

/* 死根报点（D6 级联抑制，序无关变体）：登记序是跨实体混合序
   （callee 先于 referrer intern），不能作源码序报根依据。改用
   Kahn 剥离方向判别：
   1) 死内部入边计数（referrer 与 target 同为不可达才算死内边）；
   2) 死入度 0 者报根（dead_root）入队——「无死实体引用我」方向
      上即为死链源头，与登记序无关；
   3) 剥离中出边目标死入度减一，归零者 suppressed 入队（级联
      吸收——仅被死 B 引用的 A 不报，spec 规则 5）；
   4) 残料（死环及其死可达闭包）按 entries 序取首个未抑制者报根，
      沿死内部边 BFS 抑制连通分量（死环只报源码序首根）。 */
static void use_report_dead_roots(use_registry_t *reg) {
  /* 1) 死内部入边计数。 */
  for (size_t idx = 0; idx < vec_get_size(reg->entries); idx++) {
    use_entry_t *entry = vec_get(reg->entries, idx);
    if (entry->reachable) {
      continue;
    }
    for (size_t e = 0; e < vec_get_size(entry->edges); e++) {
      use_entry_t *target =
          use_entry_find(reg, (const char *)vec_get(entry->edges, e));
      if (target && !target->reachable) {
        target->dead_indegree++;
      }
    }
  }
  /* 2) 死入度 0 者报根入队。 */
  vec_t *worklist = create_vec(reg->channel);
  if (!worklist) {
    return; /* OOM abort 通道兜底，结果位留零值 */
  }
  for (size_t idx = 0; idx < vec_get_size(reg->entries); idx++) {
    use_entry_t *entry = vec_get(reg->entries, idx);
    if (!entry->reachable && entry->dead_indegree == 0 && !entry->is_alias) {
      entry->dead_root = true;
      entry->suppressed = true;
      vec_push(worklist, entry);
    }
  }
  /* 3) 剥离：级联吸收。 */
  size_t cursor = 0;
  while (cursor < vec_get_size(worklist)) {
    use_entry_t *entry = vec_get(worklist, cursor++);
    for (size_t e = 0; e < vec_get_size(entry->edges); e++) {
      use_entry_t *target =
          use_entry_find(reg, (const char *)vec_get(entry->edges, e));
      if (target && !target->reachable && target->dead_indegree > 0) {
        if (--target->dead_indegree == 0 && !target->suppressed) {
          target->suppressed = true;
          vec_push(worklist, target);
        }
      }
    }
  }
  delete_vec(&worklist);
  /* 4) 残料：死环按登记序取首报根，沿死内部边抑制连通分量。 */
  for (size_t idx = 0; idx < vec_get_size(reg->entries); idx++) {
    use_entry_t *entry = vec_get(reg->entries, idx);
    if (entry->reachable || entry->suppressed || entry->is_alias) {
      continue;
    }
    vec_t *chain = create_vec(reg->channel);
    if (!chain) {
      return; /* OOM abort 通道兜底，已固定位不回滚 */
    }
    entry->dead_root = true;
    entry->suppressed = true;
    vec_push(chain, entry);
    size_t chain_cursor = 0;
    while (chain_cursor < vec_get_size(chain)) {
      use_entry_t *node = vec_get(chain, chain_cursor++);
      for (size_t e = 0; e < vec_get_size(node->edges); e++) {
        use_entry_t *target =
            use_entry_find(reg, (const char *)vec_get(node->edges, e));
        if (target && !target->reachable && !target->suppressed) {
          target->suppressed = true;
          vec_push(chain, target);
        }
      }
    }
    delete_vec(&chain);
  }
}

int use_registry_finalize(use_registry_t *reg) {
  if (!reg) {
    return -1;
  }
  if (reg->finalized) {
    return 0; /* 幂等：结果位固化，复跑零漂移 */
  }
  use_propagate_reachable(reg);
  use_report_dead_roots(reg);
  reg->finalized = true;
  return 0;
}

/* ---- 查询 ---- */

bool use_query_reachable(const use_registry_t *reg, const char *entity_id) {
  if (!reg || !entity_id) {
    return false;
  }
  use_entry_t *entry = use_entry_find((use_registry_t *)reg, entity_id);
  /* 未登记实体 = 无引用无豁免 = 不可达（unused 候选）；
     finalize 前所有实体 reachable 位为零值——查询恒 false。 */
  return entry ? entry->reachable : false;
}

bool use_query_dead_root(const use_registry_t *reg, const char *entity_id) {
  if (!reg || !entity_id) {
    return false;
  }
  use_entry_t *entry = use_entry_find((use_registry_t *)reg, entity_id);
  return entry ? entry->dead_root : false;
}

bool use_query_exempt(const use_registry_t *reg, const char *entity_id) {
  if (!reg || !entity_id) {
    return false;
  }
  use_entry_t *entry = use_entry_find((use_registry_t *)reg, entity_id);
  return entry ? entry->exempt != 0 : false;
}

bool use_query_param_read(const use_registry_t *reg,
                          const char *func_id,
                          const char *param) {
  if (!reg || !func_id || !param) {
    return false;
  }
  use_entry_t *entry = use_entry_find((use_registry_t *)reg, func_id);
  if (!entry) {
    return false;
  }
  return use_list_contains(entry->params_read, param);
}

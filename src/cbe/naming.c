/* naming.c——模块前缀 + $ 消解（US202612100001 delta-design D3）。
   规则 1：模块级符号 = "<module_hash>_<name>"；规则 2：合成名 $→_，
   消解后与既有符号碰撞则追加原名的 FNV-1a 短 hash 后缀消歧。
   同 ctx 重复消解幂等（表命中直返副本）；消解表归 ctx，生命周期
   为单次 cbe_emit_program 调用。 */
#include "cbe/cbe_internal.h"
#include <stdio.h>
#include <string.h>

/* FNV-1a 32 位（与 sema 输出期模块锚定同一参数族）。盐区分碰撞
   消歧轮次：第 N 轮后缀 = hash(name, N)，正常一轮即散开。 */
static uint32_t fnv1a_32(const char *data, uint32_t salt) {
  uint32_t hash = 2166136261u ^ salt;
  for (const char *p = data; *p != '\0'; p++) {
    hash ^= (uint32_t)(unsigned char)*p;
    hash *= 16777619u;
  }
  return hash;
}

/* $→_ 逐字符映射追加（D3 规则 2；其余字符原样保留）。 */
static void append_mapped_name(string_t *out, const char *name) {
  for (const char *p = name; *p != '\0'; p++) {
    string_append_char(out, *p == '$' ? '_' : *p);
  }
}

/* 按原 clux 名查表（幂等键）。 */
static cbe_name_entry_t *table_find_by_name(cbe_ctx_t *ctx,
                                            const char *clux_name) {
  if (!ctx->name_table) {
    return NULL;
  }
  size_t size = vec_get_size(ctx->name_table);
  for (size_t i = 0; i < size; i++) {
    cbe_name_entry_t *entry = (cbe_name_entry_t *)vec_get(ctx->name_table, i);
    if (strcmp(string_get_data(entry->clux_name), clux_name) == 0) {
      return entry;
    }
  }
  return NULL;
}

/* 候选 C 符号是否已被占用（值唯一性——碰撞消歧依据）。批 26 双符号：
   函数符号与挂载 var 符号同属一个 C 命名空间，c_symbol/c_symbol_var
   两字段均参与比对（未建侧 NULL 跳过）。补建场景候选尚未写入本条目
   字段，无自撞风险，全表直比即可。 */
static bool symbol_taken(cbe_ctx_t *ctx, const char *candidate) {
  if (!ctx->name_table) {
    return false;
  }
  size_t size = vec_get_size(ctx->name_table);
  for (size_t i = 0; i < size; i++) {
    cbe_name_entry_t *entry = (cbe_name_entry_t *)vec_get(ctx->name_table, i);
    if (entry->c_symbol &&
        strcmp(string_get_data(entry->c_symbol), candidate) == 0) {
      return true;
    }
    if (entry->c_symbol_var &&
        strcmp(string_get_data(entry->c_symbol_var), candidate) == 0) {
      return true;
    }
  }
  return false;
}

/* 候选构造+碰撞消歧（批 26 抽出）：base = "<hash>_" + 映射名 +
   （is_var 时尾 "_m" 与同名函数符号消歧）；与既有符号碰撞则追加
   "_" + FNV-1a(name, round) 8 位 hex，逐轮加盐直到散开。返回新
   string_t（所有权归调用方）。 */
static string_t *alloc_symbol(cbe_ctx_t *ctx, const char *name, bool is_var) {
  for (uint32_t round = 0;; round++) {
    string_t *candidate = create_string(ctx->a);
    if (!candidate) {
      return NULL;
    }
    string_append_cstr(candidate, ctx->module_hash);
    string_append_char(candidate, '_');
    append_mapped_name(candidate, name);
    if (is_var) {
      string_append_cstr(candidate, "_m");
    }
    if (round > 0) {
      char suffix[16];
      snprintf(suffix, sizeof(suffix), "_%08x", fnv1a_32(name, round));
      string_append_cstr(candidate, suffix);
    }
    if (!symbol_taken(ctx, string_get_data(candidate))) {
      return candidate;
    }
    delete_string(&candidate);
  }
}

static string_t *clone_cstr(allocator_t *a, const char *data) {
  string_t *out = create_string(a);
  string_append_cstr(out, data);
  return out;
}

/* 表条目创建（批 26）：clux 名正本 + 双符号独立分配。失败逐项回滚，
   条目走 allocator 通道。 */
static cbe_name_entry_t *entry_create(cbe_ctx_t *ctx,
                                      const char *name,
                                      string_t *c_symbol,
                                      string_t *c_symbol_var) {
  cbe_name_entry_t *entry =
      (cbe_name_entry_t *)allocator_alloc(ctx->a, sizeof(cbe_name_entry_t));
  if (!entry) {
    delete_string(&c_symbol);
    delete_string(&c_symbol_var);
    return NULL;
  }
  entry->clux_name = clone_cstr(ctx->a, name);
  entry->c_symbol = c_symbol;
  entry->c_symbol_var = c_symbol_var;
  if (!entry->clux_name) {
    delete_string(&entry->c_symbol);
    delete_string(&entry->c_symbol_var);
    allocator_free(ctx->a, (void **)&entry);
    return NULL;
  }
  return entry;
}

/* D3 规则 1+2：模块级函数符号 = "<module_hash>_<name>"。条目按 clux
   名共享：挂载 var 先注册建条目（c_symbol NULL）时命中补建，幂等返
   副本（所有权归调用方）。入参非法/hash 缺失返回 NULL。 */
string_t *cbe_naming_module_symbol(cbe_ctx_t *ctx, const char *name) {
  if (!ctx || !ctx->module_hash || !name || name[0] == '\0') {
    return NULL;
  }
  cbe_name_entry_t *hit = table_find_by_name(ctx, name);
  if (hit) {
    if (!hit->c_symbol) {
      hit->c_symbol = alloc_symbol(ctx, name, false);
    }
    return hit->c_symbol ? clone_cstr(ctx->a, string_get_data(hit->c_symbol))
                         : NULL;
  }
  string_t *c_symbol = alloc_symbol(ctx, name, false);
  cbe_name_entry_t *entry = entry_create(ctx, name, c_symbol, NULL);
  if (!entry) {
    return NULL;
  }
  if (!ctx->name_table) {
    ctx->name_table = create_vec(ctx->a);
    if (!ctx->name_table) {
      delete_string(&entry->clux_name);
      delete_string(&entry->c_symbol);
      allocator_free(ctx->a, (void **)&entry);
      return NULL;
    }
  }
  if (!vec_push(ctx->name_table, entry)) {
    delete_string(&entry->clux_name);
    delete_string(&entry->c_symbol);
    allocator_free(ctx->a, (void **)&entry);
    return NULL;
  }
  return clone_cstr(ctx->a, string_get_data(entry->c_symbol));
}

/* 挂载 var 消歧符号（批 26）："<module_hash>_<name>_m"。条目按
   clux 名共享：函数符号先注册建条目（c_symbol_var NULL）时命中补
   建，幂等返副本（所有权归调用方）。入参非法/hash 缺失返 NULL。 */
string_t *cbe_naming_var_symbol(cbe_ctx_t *ctx, const char *name) {
  if (!ctx || !ctx->module_hash || !name || name[0] == '\0') {
    return NULL;
  }
  cbe_name_entry_t *hit = table_find_by_name(ctx, name);
  if (hit) {
    if (!hit->c_symbol_var) {
      hit->c_symbol_var = alloc_symbol(ctx, name, true);
    }
    return hit->c_symbol_var
               ? clone_cstr(ctx->a, string_get_data(hit->c_symbol_var))
               : NULL;
  }
  string_t *c_symbol_var = alloc_symbol(ctx, name, true);
  cbe_name_entry_t *entry = entry_create(ctx, name, NULL, c_symbol_var);
  if (!entry) {
    return NULL;
  }
  if (!ctx->name_table) {
    ctx->name_table = create_vec(ctx->a);
    if (!ctx->name_table) {
      delete_string(&entry->clux_name);
      delete_string(&entry->c_symbol_var);
      allocator_free(ctx->a, (void **)&entry);
      return NULL;
    }
  }
  if (!vec_push(ctx->name_table, entry)) {
    delete_string(&entry->clux_name);
    delete_string(&entry->c_symbol_var);
    allocator_free(ctx->a, (void **)&entry);
    return NULL;
  }
  return clone_cstr(ctx->a, string_get_data(entry->c_symbol_var));
}

/* 只查不注册：按原 clux 名查表，命中返回条目借用（调用方读
   c_symbol 后释放），未命中 NULL。printer 调用点经它消解本模块
   前缀名；未命中（外模块/内建）按原名渲染。 */
cbe_name_entry_t *cbe_naming_lookup(cbe_ctx_t *ctx, const char *name) {
  if (!ctx || !name) {
    return NULL;
  }
  return table_find_by_name(ctx, name);
}

void cbe_naming_table_destroy(cbe_ctx_t *ctx) {
  if (!ctx || !ctx->name_table) {
    return;
  }
  /* 容器不持有元素所有权：vec_erase 逐条取回，三 string + 条目本体
     各自释放（条目走 allocator 通道）。 */
  while (vec_get_size(ctx->name_table) > 0) {
    cbe_name_entry_t *entry = (cbe_name_entry_t *)vec_erase(
        ctx->name_table, vec_get_size(ctx->name_table) - 1);
    delete_string(&entry->clux_name);
    delete_string(&entry->c_symbol);
    delete_string(&entry->c_symbol_var);
    allocator_free(ctx->a, (void **)&entry);
  }
  delete_vec(&ctx->name_table);
}

/* ---- 导出名登记（M2-3 D5 可见性/导出传递性） ---- */

static bool exported_find(cbe_ctx_t *ctx, const char *name) {
  if (!ctx->exported_names) {
    return false;
  }
  size_t size = vec_get_size(ctx->exported_names);
  for (size_t i = 0; i < size; i++) {
    string_t *entry = (string_t *)vec_get(ctx->exported_names, i);
    if (strcmp(string_get_data(entry), name) == 0) {
      return true;
    }
  }
  return false;
}

bool cbe_naming_mark_exported(cbe_ctx_t *ctx, const char *name) {
  if (!ctx || !name || name[0] == '\0') {
    return false;
  }
  if (exported_find(ctx, name)) {
    return true; /* 幂等：重登记只记一次（值类型/函数可多引用面） */
  }
  if (!ctx->exported_names) {
    ctx->exported_names = create_vec(ctx->a);
    if (!ctx->exported_names) {
      return false;
    }
  }
  string_t *owned = create_string(ctx->a);
  if (!owned || string_append_cstr(owned, name) == (size_t)-1) {
    delete_string(&owned);
    return false;
  }
  if (!vec_push(ctx->exported_names, owned)) {
    delete_string(&owned);
    return false;
  }
  return true;
}

bool cbe_naming_is_exported(cbe_ctx_t *ctx, const char *name) {
  if (!ctx || !name) {
    return false;
  }
  return exported_find(ctx, name);
}

void cbe_naming_exported_destroy(cbe_ctx_t *ctx) {
  if (!ctx || !ctx->exported_names) {
    return;
  }
  while (vec_get_size(ctx->exported_names) > 0) {
    string_t *name = (string_t *)vec_erase(
        ctx->exported_names, vec_get_size(ctx->exported_names) - 1);
    delete_string(&name);
  }
  delete_vec(&ctx->exported_names);
}

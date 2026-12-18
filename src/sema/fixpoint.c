/* 不动点表实现（US202611280001 T7a，契约见 include/sema/fixpoint.h）。
   两表分立、单点取号；线性扫描去重（语义期对象量级小，表长 = 源码
   内类型/函数使用面，O(n) 查询可接受；后续如有热点再上哈希桶）。 */
#include "sema/fixpoint.h"

#include <stdio.h>
#include <string.h>

/* 表 allocator 上的字符串副本（含 NUL）。 */
static char *fp_dup(allocator_t *allocator, const char *text) {
  size_t len = strlen(text);
  char *out = allocator_alloc(allocator, len + 1);
  if (out) {
    memcpy(out, text, len + 1);
  }
  return out;
}

void sema_fixpoint_init(sema_fixpoint_t *fp, allocator_t *allocator) {
  fp->allocator = allocator;
  fp->types = create_vec(allocator);
  fp->funcs = create_vec(allocator);
  fp->t_seq = 0; /* id 从 1 起（先 ++ 再取号） */
  fp->f_seq = 0;
}

void sema_fixpoint_destroy(sema_fixpoint_t *fp) {
  if (!fp->allocator) {
    return; /* 未 init 的防御态（init 前销毁） */
  }
  for (size_t idx = 0; idx < vec_get_size(fp->types); idx++) {
    sema_fixpoint_type_t *entry =
        (sema_fixpoint_type_t *)vec_get(fp->types, idx);
    allocator_free(fp->allocator, (void **)&entry->id);
    allocator_free(fp->allocator, (void **)&entry->display);
    allocator_free(fp->allocator, (void **)&entry);
  }
  delete_vec(&fp->types);
  for (size_t idx = 0; idx < vec_get_size(fp->funcs); idx++) {
    sema_fixpoint_func_t *entry =
        (sema_fixpoint_func_t *)vec_get(fp->funcs, idx);
    allocator_free(fp->allocator, (void **)&entry->id);
    allocator_free(fp->allocator, (void **)&entry->key);
    allocator_free(fp->allocator, (void **)&entry->display);
    allocator_free(fp->allocator, (void **)&entry);
  }
  delete_vec(&fp->funcs);
  fp->allocator = NULL;
}

const char *sema_fixpoint_type_id(sema_fixpoint_t *fp, clux_type_t *type) {
  if (!fp->allocator || !type) {
    return NULL;
  }
  /* 指针去重：同对象恒同 id（首查命中即返回，条目单点取号永不变）。 */
  for (size_t idx = 0; idx < vec_get_size(fp->types); idx++) {
    sema_fixpoint_type_t *entry =
        (sema_fixpoint_type_t *)vec_get(fp->types, idx);
    if (entry->type == type) {
      return entry->id;
    }
  }
  const char *name = clux_type_get_name(type);
  char *id = NULL;
  if (name && name[0]) {
    id = fp_dup(fp->allocator, name); /* 原名即 id */
  } else {
    char buf[32];
    snprintf(buf, sizeof(buf), "$t$%zu", ++fp->t_seq);
    id = fp_dup(fp->allocator, buf);
  }
  if (!id) {
    return NULL;
  }
  sema_fixpoint_type_t *entry =
      allocator_alloc(fp->allocator, sizeof(sema_fixpoint_type_t));
  if (!entry) {
    allocator_free(fp->allocator, (void **)&id);
    return NULL;
  }
  entry->id = id;
  entry->type = type;
  entry->display = NULL;
  vec_push(fp->types, entry);
  return id;
}

const char *sema_fixpoint_func_id(sema_fixpoint_t *fp, const char *key) {
  if (!fp->allocator || !key || !key[0]) {
    return NULL;
  }
  for (size_t idx = 0; idx < vec_get_size(fp->funcs); idx++) {
    sema_fixpoint_func_t *entry =
        (sema_fixpoint_func_t *)vec_get(fp->funcs, idx);
    if (strcmp(entry->key, key) == 0) {
      return entry->id; /* 同键恒同 id：幂等复跑的定点 */
    }
  }
  char buf[32];
  snprintf(buf, sizeof(buf), "$f$%zu", ++fp->f_seq);
  char *id = fp_dup(fp->allocator, buf);
  char *key_owned = fp_dup(fp->allocator, key);
  if (!id || !key_owned) {
    allocator_free(fp->allocator, (void **)&id);
    allocator_free(fp->allocator, (void **)&key_owned);
    return NULL;
  }
  sema_fixpoint_func_t *entry =
      allocator_alloc(fp->allocator, sizeof(sema_fixpoint_func_t));
  if (!entry) {
    allocator_free(fp->allocator, (void **)&id);
    allocator_free(fp->allocator, (void **)&key_owned);
    return NULL;
  }
  entry->id = id;
  entry->key = key_owned;
  entry->display = NULL;
  vec_push(fp->funcs, entry);
  return id;
}

const char *sema_fixpoint_func_id_by_key(sema_fixpoint_t *fp,
                                         const char *key) {
  if (!fp->allocator || !key || !key[0]) {
    return NULL;
  }
  for (size_t idx = 0; idx < vec_get_size(fp->funcs); idx++) {
    sema_fixpoint_func_t *entry =
        (sema_fixpoint_func_t *)vec_get(fp->funcs, idx);
    if (strcmp(entry->key, key) == 0) {
      return entry->id;
    }
  }
  return NULL; /* 未取号（嵌套/未挂载形态）：消费方回落原名 */
}

sema_fixpoint_type_t *sema_fixpoint_find_type(sema_fixpoint_t *fp,
                                              const char *id) {
  if (!fp->allocator || !id) {
    return NULL;
  }
  for (size_t idx = 0; idx < vec_get_size(fp->types); idx++) {
    sema_fixpoint_type_t *entry =
        (sema_fixpoint_type_t *)vec_get(fp->types, idx);
    if (strcmp(entry->id, id) == 0) {
      return entry;
    }
  }
  return NULL;
}

sema_fixpoint_func_t *sema_fixpoint_find_func(sema_fixpoint_t *fp,
                                              const char *id) {
  if (!fp->allocator || !id) {
    return NULL;
  }
  for (size_t idx = 0; idx < vec_get_size(fp->funcs); idx++) {
    sema_fixpoint_func_t *entry =
        (sema_fixpoint_func_t *)vec_get(fp->funcs, idx);
    if (strcmp(entry->id, id) == 0) {
      return entry;
    }
  }
  return NULL;
}

int sema_fixpoint_set_display(sema_fixpoint_t *fp,
                              const char *id,
                              const char *display) {
  sema_fixpoint_type_t *type_entry = sema_fixpoint_find_type(fp, id);
  if (type_entry) {
    char *owned = fp_dup(fp->allocator, display);
    if (!owned) {
      return -1;
    }
    allocator_free(fp->allocator, (void **)&type_entry->display);
    type_entry->display = owned;
    return 0;
  }
  sema_fixpoint_func_t *func_entry = sema_fixpoint_find_func(fp, id);
  if (func_entry) {
    char *owned = fp_dup(fp->allocator, display);
    if (!owned) {
      return -1;
    }
    allocator_free(fp->allocator, (void **)&func_entry->display);
    func_entry->display = owned;
    return 0;
  }
  return -1;
}

int sema_fixpoint_set_type_display_nth(sema_fixpoint_t *fp,
                                       const char *id,
                                       size_t nth,
                                       const char *display) {
  if (!fp->allocator || !id || !display) {
    return -1;
  }
  size_t seen = 0;
  for (size_t idx = 0; idx < vec_get_size(fp->types); idx++) {
    sema_fixpoint_type_t *entry =
        (sema_fixpoint_type_t *)vec_get(fp->types, idx);
    if (strcmp(entry->id, id) == 0) {
      if (seen == nth) {
        char *owned = fp_dup(fp->allocator, display);
        if (!owned) {
          return -1;
        }
        allocator_free(fp->allocator, (void **)&entry->display);
        entry->display = owned;
        return 0;
      }
      seen++;
    }
  }
  return -1;
}

const char *sema_fixpoint_display(const sema_fixpoint_t *fp, const char *id) {
  if (!fp->allocator || !id) {
    return NULL;
  }
  for (size_t idx = 0; idx < vec_get_size(fp->types); idx++) {
    sema_fixpoint_type_t *entry =
        (sema_fixpoint_type_t *)vec_get(fp->types, idx);
    if (strcmp(entry->id, id) == 0) {
      return entry->display;
    }
  }
  for (size_t idx = 0; idx < vec_get_size(fp->funcs); idx++) {
    sema_fixpoint_func_t *entry =
        (sema_fixpoint_func_t *)vec_get(fp->funcs, idx);
    if (strcmp(entry->id, id) == 0) {
      return entry->display;
    }
  }
  return NULL;
}

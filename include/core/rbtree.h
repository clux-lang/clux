#ifndef _H_CORE_RBTREE_
#define _H_CORE_RBTREE_
#include "core/allocator.h"
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file rbtree.h
 * @brief Sentinel-based red-black tree keyed by uintptr_t (CLRS).
 *
 * The tree owns only its node memory; keys and values are entirely
 * caller-owned and never dereferenced by the tree.
 */
typedef struct _rbtree_t rbtree_t;

/**
 * @brief Create an empty tree.
 * @return Owned tree; release with delete_rbtree().
 */
rbtree_t *create_rbtree(allocator_t *allocator);

/**
 * @brief Release tree. Idempotent, NULL-safe.
 *
 * Frees the nodes and the container only — **not** the values.
 */
void delete_rbtree(rbtree_t **tree);

/** @brief Number of live entries. */
size_t rbtree_get_size(rbtree_t *self);

/**
 * @brief Insert or replace a key.
 *
 * Keys compare as `uintptr_t`. `value` must be non-NULL. When @p key
 * already exists its entry is replaced: the old value is handed back
 * for the caller to release.
 *
 * @return The replaced old value, or `NULL` when @p key was new (or
 *         @p value was NULL — rejected, tree unchanged).
 */
void *rbtree_insert(rbtree_t *self, uintptr_t key, void *value);

/**
 * @brief Value stored under @p key, or `NULL` when absent.
 */
void *rbtree_find(rbtree_t *self, uintptr_t key);

/**
 * @brief Erase @p key and hand back its value.
 * @return The erased value, or `NULL` when @p key is absent.
 */
void *rbtree_erase(rbtree_t *self, uintptr_t key);

/** @brief Callback for rbtree_foreach(). */
typedef void (*rbtree_callback_t)(uintptr_t key, void *value, void *user_data);

/**
 * @brief Invoke @p callback for every entry in ascending key order.
 */
void rbtree_foreach(rbtree_t *self,
                    rbtree_callback_t callback,
                    void *user_data);

#ifdef __cplusplus
}
#endif
#endif

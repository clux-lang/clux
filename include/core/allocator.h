#ifndef _H_CORE_ALLOCATOR_
#define _H_CORE_ALLOCATOR_
#include <stddef.h>
#include <stdlib.h>
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file allocator.h
 * @brief Hook-based memory allocator: one channel for every dynamic
 *        allocation in the project.
 *
 * Passing every allocation through an explicit allocator keeps
 * modules testable (counting hooks prove leak-freedom) and leaves the
 * allocation policy in one place.
 *
 * ```c
 * allocator_t *a = create_allocator(malloc, free);
 * void *p = allocator_alloc(a, 64);
 * allocator_free(a, &p);   // p is NULL afterwards
 * delete_allocator(&a);
 * ```
 */

typedef struct _allocator_t allocator_t;

/** @brief Allocation hook: return a zero-initialized-free block of
 *         @p size bytes, or NULL on failure (which panics). */
typedef void *(*alloc_fn_t)(size_t size);

/** @brief Release hook: must tolerate NULL. */
typedef void (*free_fn_t)(void *ptr);

/**
 * @brief Create an allocator over the given hooks.
 *
 * @param alloc_fn Required — NULL panics.
 * @param free_fn  Required — NULL panics.
 * @return Owned allocator; release with delete_allocator().
 */
allocator_t *create_allocator(alloc_fn_t alloc, free_fn_t free);

/**
 * @brief Release the allocator. Idempotent, NULL-safe; clears
 *        @p *allocator.
 *
 * @note The allocator itself comes from @p alloc_fn, so releasing it
 *       uses @p free_fn — everything allocated through the channel
 *       is freed by the same channel.
 */
void delete_allocator(allocator_t **allocator);

/**
 * @brief Allocate @p size bytes via the alloc hook.
 *
 * An allocation failure never returns NULL: the hook returning NULL
 * panics with "out of memory", so callers can rely on a non-NULL
 * result.
 *
 * @param size Byte count; the hook's semantics apply (size 0 is
 *             whatever the hook does with it).
 */
void *allocator_alloc(allocator_t *self, size_t size);

/**
 * @brief Free the allocation behind @p *ptr and clear @p *ptr to
 *        NULL.
 *
 * The clear makes double frees structurally impossible and pairs
 * with the idempotent `delete_*` pattern used across the project:
 *
 * - `*ptr == NULL` is a no-op (idempotent);
 * - after the call @p *ptr is NULL, so a stale pointer cannot linger.
 */
void allocator_free(allocator_t *self, void **ptr);

#ifdef __cplusplus
}
#endif
#endif

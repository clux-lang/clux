#ifndef _H_CORE_SAFE_ALLOC_
#define _H_CORE_SAFE_ALLOC_
#include "core/allocator.h"
#include "core/location.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file safe_alloc.h
 * @brief Handle-based memory allocator with use-after-free detection.
 *
 * A handle is an opaque uintptr_t packing a slot index in the low
 * half and a generation counter in the high half. Freeing bumps the
 * generation so stale handles immediately stop resolving, which makes
 * UAF and double-free detectable. All interfaces are single-threaded.
 */
typedef uintptr_t ptr_handle_t;
typedef struct _safe_allocator_t safe_allocator_t;

/** @brief Snapshot of a live allocation, for leak checking. */
typedef struct _safe_alloc_info_t {
  ptr_handle_t handle;
  void *base;
  size_t size;
  bool has_location;
  location_t location;
} safe_alloc_info_t;

/** @brief Create a safe allocator. @return Owned; release with
 *         delete_safe_allocator(). */
safe_allocator_t *create_safe_allocator(allocator_t *allocator);

/**
 * @brief Free every entity still held by this allocator, then destroy
 *         itself. Idempotent, NULL-safe.
 */
void delete_safe_allocator(safe_allocator_t **self);

/**
 * @brief Allocate @p size bytes.
 *
 * @param location Optional allocation site recorded for leak reports.
 * @return Root handle, or 0 when @p size is 0 (zero-size allocations
 *         are rejected, so 0 can be treated as invalid) or the global
 *         handle table is full.
 */
ptr_handle_t
safe_alloc(safe_allocator_t *self, size_t size, const location_t *location);

/**
 * @brief Free the allocation behind a **root** handle.
 *
 * Views onto the root are invalidated automatically.
 *
 * @return false for view handles, stale handles, or double frees.
 */
bool safe_free(ptr_handle_t handle);

/** @brief Whether @p handle currently resolves to a live allocation
 *         (root or view). */
bool ptr_is_valid(ptr_handle_t handle);

/** @brief Size in bytes of the allocation behind @p handle; 0 when
 *         invalid (zero-size allocations are rejected). */
size_t ptr_get_size(ptr_handle_t handle);

/** @brief Raw pointer to `base + offset`; NULL when the handle is
 *         invalid or @p offset is not `< size`. */
void *ptr_to_raw(ptr_handle_t handle, size_t offset);

/**
 * @brief Create a borrowing view: `base + offset`,
 *        `size = original size - offset`.
 *
 * The view keeps the root alive from the reader's perspective: it
 * becomes invalid as soon as the root is freed, and freeing the root
 * releases all of its views.
 *
 * @return View handle, or 0 when @p handle is invalid, the offset is
 *         out of range, or the handle table is full.
 */
ptr_handle_t ptr_offset(ptr_handle_t handle, size_t offset);

/** @brief Number of live root allocations owned by @p self. */
size_t safe_allocator_active_count(const safe_allocator_t *self);

/**
 * @brief Fetch the @p idx-th live root allocation in registration
 *        order.
 * @return false when @p idx is out of range.
 */
bool safe_allocator_get_active(const safe_allocator_t *self,
                               size_t idx,
                               safe_alloc_info_t *out);

#ifdef __cplusplus
}
#endif
#endif

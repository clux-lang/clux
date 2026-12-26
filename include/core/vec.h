#ifndef _H_CORE_VEC_
#define _H_CORE_VEC_
#include "core/allocator.h"
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file vec.h
 * @brief Growable array of pointers (`void *`).
 *
 * The vector stores borrowed pointers: elements are never
 * dereferenced or freed by the container — ownership stays with the
 * caller (deleting elements is a caller concern, e.g. iterate +
 * delete them before delete_vec()).
 *
 * Invariant: `size` counts live slots; `capacity` is at least 8 and
 * only grows; slots in `[0, size)` are meaningful; slots beyond hold
 * stale values and must not be read.
 */
typedef struct _vec_t vec_t;

/**
 * @brief Create an empty vector (min capacity 8).
 * @return Owned vector; release with delete_vec().
 */
vec_t *create_vec(allocator_t *allocator);

/**
 * @brief Release the vector. Idempotent, NULL-safe.
 *
 * Frees the container only, **not** the elements.
 */
void delete_vec(vec_t **vec);

/** @brief Number of live slots. */
size_t vec_get_size(const vec_t *self);

/** @brief Allocated slot count; never shrinks. */
size_t vec_get_capacity(const vec_t *self);

/** @brief Borrow the raw slot array (length: vec_get_size()). */
void **vec_get_data(vec_t *self);

/** @brief Read-only variant of vec_get_data(). */
void *const *vec_get_data_const(const vec_t *self);

/**
 * @brief Set the size; newly exposed slots are zeroed (NULL).
 */
vec_t *vec_resize(vec_t *self, size_t size);

/**
 * @brief Ensure room for at least @p capacity slots.
 *
 * Never shrinks; requests at or below the current capacity are
 * no-ops. The minimum capacity is 8.
 */
vec_t *vec_reserve(vec_t *self, size_t capacity);

/** @brief Element at @p idx, or `NULL` when out of bounds. */
void *vec_get(vec_t *self, size_t idx);

/** @brief Read-only variant of vec_get(). */
const void *vec_get_const(const vec_t *self, size_t idx);

/**
 * @brief Insert @p data at @p idx, shifting the tail right.
 * @return New size; `(size_t)-1` when `idx > size` (vector
 *         unchanged).
 */
size_t vec_insert(vec_t *self, size_t idx, void *data);

/**
 * @brief Erase the element at @p idx, shifting the tail left.
 * @return The removed element, or `NULL` when out of bounds.
 *
 * @note `NULL` is ambiguous (an erased NULL element looks the same);
 *       check the index or the size when it matters.
 */
void *vec_erase(vec_t *self, size_t idx);

/**
 * @brief Replace the element at @p idx.
 * @return The replaced old value, or `NULL` when out of bounds
 *         (vector unchanged; same NULL ambiguity as vec_erase()).
 */
void *vec_set(vec_t *self, size_t idx, void *data);

/**
 * @brief Append @p data at the tail.
 * @return New size.
 */
size_t vec_push(vec_t *self, void *data);

/**
 * @brief Drop the last element (container only; the element pointer
 *        itself is lost — vec_get() it first if you own it).
 * @return New size, or `(size_t)-1` when already empty.
 */
size_t vec_pop(vec_t *self);

#ifdef __cplusplus
}
#endif
#endif

#ifndef _H_CORE_STRING_
#define _H_CORE_STRING_
#include "core/allocator.h"
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file string.h
 * @brief Growable byte string.
 *
 * Invariant: `size` excludes the terminator; `capacity` is the
 * allocated byte count and is always at least `size + 1`; the buffer
 * stays NUL-terminated, i.e. `data[size] == '\0'` at all times.
 * The payload is opaque bytes — nothing here is UTF-8-aware.
 */
typedef struct _string_t string_t;

/**
 * @brief Create an empty string (min capacity 8).
 *
 * @param allocator  Owner of all internal allocations.
 * @return Owned string; release with delete_string().
 */
string_t *create_string(allocator_t *allocator);

/**
 * @brief Release a string. Idempotent, NULL-safe.
 */
void delete_string(string_t **string);

/** @brief Payload length in bytes, excluding the NUL terminator. */
size_t string_get_size(string_t *self);

/** @brief Allocated bytes; always at least size + 1. */
size_t string_get_capacity(string_t *self);

/**
 * @brief Borrow the buffer as a read-only C string.
 *
 * Guaranteed NUL-terminated. The pointer is invalidated by the next
 * mutating operation on the container.
 */
const char *string_get_data(string_t *self);

/**
 * @brief Borrow the buffer for in-place writes.
 *
 * The caller must not change the size, write past `data[size]`, or
 * break the NUL terminator.
 */
char *string_get_data_mut(string_t *self);

/**
 * @brief Ensure room for at least @p capacity bytes.
 *
 * Never shrinks: requests at or below the current capacity are no-ops.
 * The minimum capacity is 8.
 */
string_t *string_reserve(string_t *self, size_t capacity);

/**
 * @brief Set the size; newly exposed bytes are zero-filled.
 *
 * @note `(size_t)-1` is rejected: the function returns `NULL` instead
 *       of a string — a guard against error sentinels from the
 *       append/insert family being blindly forwarded here.
 */
string_t *string_resize(string_t *self, size_t size);

/** @brief Reset to the empty string (capacity unchanged). */
void string_clear(string_t *self);

/** @brief Byte at @p idx, or `'\0'` when out of bounds. */
char string_get(string_t *self, size_t idx);

/**
 * @brief Overwrite the byte at @p idx.
 * @return `false` when @p idx is out of bounds (string unchanged).
 */
bool string_set(string_t *self, size_t idx, char c);

/**
 * @name Append / assign family
 * All return the new size; invalid arguments (NULL data with nonzero
 * length, out-of-bounds index, or an overflow of the size) return
 * `(size_t)-1` and leave the string unchanged. @p data may overlap
 * (alias) the container's own buffer; internally it is re-resolved
 * after any reallocation.
 */
/**@{*/
size_t string_append(string_t *self, const char *data, size_t len);
size_t string_append_cstr(string_t *self, const char *cstr);
size_t string_append_char(string_t *self, char c);
size_t string_assign(string_t *self, const char *data, size_t len);
/**@}*/

/**
 * @name Splice family
 * Insert @p len bytes at / remove @p len bytes from @p idx, returning
 * the new size. `idx > size` (or NULL data with nonzero length) is
 * rejected with `(size_t)-1`; `len == 0` is a no-op returning the
 * size. `string_erase` additionally rejects ranges running past the
 * end.
 */
/**@{*/
size_t string_insert(string_t *self, size_t idx, const char *data, size_t len);
size_t string_erase(string_t *self, size_t idx, size_t len);
/**@}*/

/**
 * @name Stack interface
 * Push/pop a single byte at the tail; return the new size. Popping an
 * empty string returns `(size_t)-1`.
 */
/**@{*/
size_t string_push(string_t *self, char c);
size_t string_pop(string_t *self);
/**@}*/

#ifdef __cplusplus
}
#endif
#endif

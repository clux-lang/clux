#ifndef _H_CORE_LOCATION_
#define _H_CORE_LOCATION_
#include <stdbool.h>
#include <stdint.h>
#include "core/allocator.h"
#include "core/position.h"
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file location.h
 * @brief A half-open source range: [begin, end).
 *
 * Locations are how the compiler talks about *where* something is:
 * tokens, diagnostics, AST nodes. Both endpoints borrow the same
 * NUL-terminated source buffer and are plain value copies.
 */

/**
 * @brief Half-open byte range in a source file.
 */
struct _location_t {
  const char *filename; /**< Borrowed file name (not owned, may be
                             NULL for synthesized input). */
  position_t begin;     /**< Inclusive start of the range. */
  position_t end;       /**< Exclusive end: the cursor position just
                             past the last byte of the range. */
};
typedef struct _location_t location_t;

/**
 * @brief A degenerate empty location at @p pos: begin == end.
 *
 * The canonical way to talk about a *point* rather than a range —
 * diagnostics that flag one precise spot (the token that tripped
 * the parser depth limit, a mismatched closing bracket, ...) take a
 * point location. Readers that grow a span as they consume can also
 * start from this and advance @p end only.
 *
 * @param filename  Borrowed file name (may be NULL for synthesized
 *                  input).
 * @param pos       The point; borrowed content, copied by value.
 * @return A location with both endpoints equal to @p pos.
 */
location_t location_point(const char *filename, const position_t *pos);

/**
 * @brief Copy the text covered by the range into a fresh C string.
 *
 * @pre `loc->begin.offset <= loc->end.offset` (a degenerate empty
 *      range is fine and yields `""`); both endpoints point into the
 *      same buffer or are equal.
 * @post The result is NUL-terminated. Note the copy is **by byte**:
 *       contents are not validated or re-encoded — an illegal UTF-8
 *       range is copied verbatim.
 *
 * @param loc        Range to extract.
 * @param allocator  Allocator owning the returned buffer.
 * @return Malloc-style owned string; the caller frees it via the
 *         same allocator. Panic on OOM.
 */
char *location_get(const location_t *loc, allocator_t *allocator);

/**
 * @brief Test whether the range text equals @p str, byte for byte.
 *
 * Equivalent to `strcmp(location_get(loc), str) == 0` without the
 * allocation. An empty range matches only the empty string. No
 * UTF-8 awareness: byte comparison only.
 *
 * @pre Non-NULL @p str, NUL-terminated.
 * @param loc  Range to test.
 * @param str  Reference string.
 * @return `true` if the range text is exactly @p str.
 */
bool location_is(const location_t *loc, const char *str);

#ifdef __cplusplus
}
#endif
#endif

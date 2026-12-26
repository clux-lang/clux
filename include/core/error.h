#ifndef _H_CORE_ERROR_
#define _H_CORE_ERROR_
#include "core/allocator.h"
#include "core/location.h"
#include "core/string.h"
#include <stdarg.h>
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file error.h
 * @brief Formatted compiler diagnostics with Rust-style rendering.
 *
 * Diagnostics are collected (typically into a `vec_t`) by the lexer
 * and later passes, then rendered on demand.
 */

/**
 * @brief A single diagnostic (error / warning / note).
 *
 * Named `err_t` — not `error_t` — to avoid clashing with glibc's
 * `typedef int error_t` in `<bits/types/error_t.h>`.
 */
typedef struct _err_t err_t;

/**
 * @brief Create a diagnostic from a printf-style format.
 *
 * The formatted message is owned by the diagnostic; @p level and any
 * location contents are copied (the file name is deep-copied so the
 * diagnostic outlives the pass that produced its location).
 *
 * @param allocator  Owner of all error allocations.
 * @param level      Severity literal ("error", "warning", "note", …);
 *                   borrowed, must outlive the diagnostic — use
 *                   static strings.
 * @param loc        Location of the offending text; `NULL` yields a
 *                   zeroed location rendered as `<unknown>` position.
 * @param fmt        printf-style format string.
 * @param ...        Format arguments.
 * @return Owned diagnostic; release with delete_error().
 */
err_t *create_err(allocator_t *allocator,
                  const char *level,
                  const location_t *loc,
                  const char *fmt,
                  ...);

/**
 * @brief va_list variant of create_err() — the channel diag
 *        collectors forward printf-style messages through.
 */
err_t *create_errv(allocator_t *allocator,
                   const char *level,
                   const location_t *loc,
                   const char *fmt,
                   va_list args);

/**
 * @brief Location the diagnostic points at (possibly zeroed).
 */
const location_t *err_get_location(err_t *self);

/**
 * @brief Formatted message (NUL-terminated, owned by the diagnostic).
 */
const char *err_get_message(err_t *self);

/**
 * @brief Render as a Rust-style diagnostic:
 *
 * ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~none
 * error: <message>
 *  --> <file>:<line>:<column>
 *   |
 * <N> | <source line>
 *   |     ^^^
 * ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
 *
 * With @p source available the source line and caret span are shown
 * (tabs expand to the next 4-column stop; code points count as one
 * display column; line/column are 1-based). Without it — or when the
 * diagnostic carries a zeroed location — only the header lines are
 * emitted.
 *
 * @param self       Diagnostic to render.
 * @param allocator  Owner of the returned string.
 * @param source     Full source text the location points into, or
 *                   `NULL` to skip the snippet.
 * @return Owned string_t; caller frees it with delete_string().
 */
string_t *err_to_string(err_t *self, allocator_t *allocator, const char *source);

/**
 * @brief Release a diagnostic. Idempotent, NULL-safe.
 */
void delete_error(err_t **error);

#ifdef __cplusplus
}
#endif
#endif

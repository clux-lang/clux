#ifndef _H_CORE_JSON_
#define _H_CORE_JSON_
#include "core/allocator.h"
#include "core/location.h"
#include "core/string.h"
#include <stdbool.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file json.h
 * @brief Lightweight streaming JSON writer.
 *
 * The writer tracks container state internally and handles commas,
 * indentation (two spaces per level) and string escaping
 * automatically. Each AST node's `to_json` hook only has to emit its
 * own fields in order.
 *
 * Typical usage:
 *
 * ```c
 * json_writer_t *w = create_json_writer(alloc, source);
 * json_writer_begin_object(w);
 * json_writer_field_string(w, "kind", "literal");
 * json_writer_field_number(w, "line", 3);
 * json_writer_end_object(w);
 * string_t *out = json_writer_release(w);
 * delete_json_writer(&w);
 * ```
 */
typedef struct _json_writer_t json_writer_t;

/**
 * @brief Create a writer with an empty output buffer.
 *
 * @param source Optional source text backing `location_t` spans; used
 *               by json_writer_field_span()/field_text() to compute
 *               offsets and extract raw text. May be `NULL`, in which
 *               case spans still render positions but offsets read 0
 *               and `field_text` emits `null`.
 * @return Owned writer; release with delete_json_writer().
 */
json_writer_t *create_json_writer(allocator_t *allocator, const char *source);

/**
 * @brief Release the writer. Idempotent, NULL-safe.
 *
 * The output string is freed too unless it was already taken via
 * json_writer_release().
 */
void delete_json_writer(json_writer_t **self);

/**
 * @brief Hand ownership of the accumulated output to the caller.
 *
 * After this the writer holds no buffer; the caller owns the returned
 * string_t and must delete_string() it. The writer itself still needs
 * delete_json_writer().
 */
string_t *json_writer_release(json_writer_t *self);

/** @brief Open `{`. Every begin must be matched by one end at the
 *         same nesting level. Nesting deeper than 256 levels panics. */
void json_writer_begin_object(json_writer_t *self);

/** @brief Close `}`. Silently ignored when no container is open. */
void json_writer_end_object(json_writer_t *self);

/** @brief Open `[`. Every begin must be matched by one end at the
 *         same nesting level. Nesting deeper than 256 levels panics. */
void json_writer_begin_array(json_writer_t *self);

/** @brief Close `]`. Silently ignored when no container is open. */
void json_writer_end_array(json_writer_t *self);

/**
 * @brief Write an object key (`"key": `) including indentation and
 *        any pending comma.
 *
 * Valid only inside an object; ignored at top level or inside an
 * array. A key **must** be followed by exactly one value call.
 */
void json_writer_key(json_writer_t *self, const char *key);

/**
 * @brief Write a string value (JSON-escaped). `NULL` maps to `null`.
 */
void json_writer_string(json_writer_t *self, const char *value);

/** @brief Write a non-negative integer value. */
void json_writer_number(json_writer_t *self, size_t value);

/** @brief Write the literal `null`. */
void json_writer_null(json_writer_t *self);

/** @brief Convenience: key + string value. */
void json_writer_field_string(json_writer_t *self,
                              const char *key,
                              const char *value);

/** @brief Convenience: key + number value. */
void json_writer_field_number(json_writer_t *self,
                              const char *key,
                              size_t value);

/**
 * @brief Convenience: key `"span"` + object describing @p loc.
 *
 * Emits `null` when @p loc is NULL, otherwise
 * `{"file":…,"begin":{line,column,offset},"end":{…}}`. Position
 * offsets are byte distances into the constructor's `source` (0 when
 * absent or outside it). A NULL filename renders as `null`.
 */
void json_writer_field_span(json_writer_t *self, const location_t *loc);

/**
 * @brief Convenience: key `"text"` + the raw source slice of @p loc,
 *        JSON-escaped (may contain arbitrary bytes).
 *
 * Emits `null` when the constructor had no `source`, @p loc is NULL,
 * either offset is NULL, or the range is inverted.
 */
void json_writer_field_text(json_writer_t *self, const location_t *loc);

#ifdef __cplusplus
}
#endif
#endif

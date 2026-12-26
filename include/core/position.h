#ifndef _H_CORE_POSITION_
#define _H_CORE_POSITION_
#include <stdint.h>
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file position.h
 * @brief UTF-8 source cursor: byte offset plus 1-based line/column.
 *
 * A position is a lightweight value type copied around by the lexer
 * and diagnostics. It borrows the source buffer: `offset` is **not**
 * owned and must outlive the position.
 */

/**
 * @brief A cursor into a NUL-terminated, UTF-8 encoded source buffer.
 */
struct _position_t {
  const char *offset; /**< Borrowed pointer; points at the *next*
                           byte to be consumed. At end of input this
                           points at the NUL terminator. */
  uint32_t column;    /**< 1-based. Counts **code points**, not bytes:
                           a 3-byte CJK character advances the column
                           by 1; a tab also counts as 1. */
  uint32_t line;      /**< 1-based. Incremented by `\n`, by a lone
                           `\r`, and once by a `\r\n` pair. */
};
typedef struct _position_t position_t;

/**
 * @brief Advance the cursor by one code point.
 *
 * Consumes one UTF-8 code point and updates line/column accordingly:
 *
 * - `\n` or a lone `\r`: line++, column = 1;
 * - `\r\n` pair: consumed as a unit, one line++ (column = 1);
 * - any other code point: column++;
 * - illegal UTF-8 byte: **exactly one byte** is consumed and the
 *   column still increments by 1 (recovery keeps the cursor inside
 *   the offending sequence instead of skipping valid bytes).
 *
 * @note The source buffer must be NUL-terminated; the ICU safe macro
 *       never reads past the terminator.
 *
 * @param position  Cursor to advance.
 * @return `true` if a code point was consumed; `false` if the cursor
 *         already sat at the NUL terminator (position unchanged).
 */
bool position_next(position_t *position);

/**
 * @brief Decode the code point at the cursor **without** advancing.
 *
 * @warning **-1 is overloaded**: it is returned both at the NUL
 *   terminator and for an illegal UTF-8 sequence. Callers must
 *   therefore test `*pos->offset == '\0'` first when they need to
 *   tell end-of-input apart from malformed input — this is exactly
 *   how the lexer readers use it. The cursor is never modified.
 *
 * @param pos  Cursor to look at.
 * @return The decoded code point, or `-1` at end of input / on an
 *         illegal sequence.
 */
int32_t position_peek(position_t *pos);

#ifdef __cplusplus
}
#endif
#endif

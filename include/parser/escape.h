#ifndef _H_PARSER_ESCAPE_
#define _H_PARSER_ESCAPE_
#include "core/position.h"
#include <stdbool.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file escape.h
 * @brief Shared backslash-escape scanner for literal rule readers.
 *
 * Accepted escape forms (one byte-sized value per escape):
 *
 * - a C simple escape: `\' \" \? \\ \a \b \f \n \r \t \v`
 * - a hex escape: `\x` plus one or two hex digits
 * - an octal escape: one to three octal digits, value <= 0xFF
 *
 * Scanning is bounded by the literal body, so greedy digit
 * consumption can never run past the closing quote.
 */

/**
 * @brief Scan one backslash escape starting at @p pos->offset (which
 *        must point at the backslash, before @p end).
 *
 * On success @p pos is advanced past the whole escape and NULL is
 * returned. On failure a static reason string is returned ("invalid
 * escape sequence", "missing hex digits", "hex escape out of range",
 * or "octal escape out of range") and @p pos is left in an
 * unspecified state — callers are expected to stop scanning.
 */
const char *escape_scan(position_t *pos, const char *end);

#ifdef __cplusplus
}
#endif
#endif

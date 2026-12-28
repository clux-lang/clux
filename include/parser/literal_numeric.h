#ifndef _H_PARSER_LITERAL_NUMERIC_
#define _H_PARSER_LITERAL_NUMERIC_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file literal_numeric.h
 * @brief Parser rule for numeric literals with optional type postfix.
 *
 * Consumes a NUMERIC token and, when the value shape matches, an
 * adjacent (no whitespace in between) type keyword token that
 * postfixes it. The lexer's numeric shape is
 * digits ['.' digits] ['e' digits], so a '.' or exponent anywhere in
 * the span makes the value floating.
 *
 * Postfix keywords are two disjoint sets: integer suffixes
 * (i8/i16/i32/i64/u8/u16/u32/u64) apply to integer values and float
 * suffixes (f32/f64) to floating values. By design the suffix must
 * be glued to the value with nothing in between; the reader enforces
 * this on the token spans (the keyword must begin exactly where the
 * value ends), so "1234" and "1234 f32" produce no postfix and the
 * keyword stays for the caller.
 *
 * Rule contract (four states, shared by the literal readers):
 * - no match: the lookahead is not a NUMERIC token; returns NULL with
 *   the cursor untouched (zero tokens consumed).
 * - match: returns a NODE_TYPE_LITERAL_NUMERIC node consuming 1-2
 *   tokens. Slot 0 holds a NODE_TYPE_LITERAL_NUMERIC_VALUE child and
 *   slot 1 a NODE_TYPE_LITERAL_NUMERIC_POSTFIX child, or an empty
 *   (NULL) slot when the literal has no postfix.
 * - error: a recognized glued suffix contradicts the value's shape
 *   ("1.5i32", "1f32"); reports "float literal with integer suffix"
 *   or "integer literal with float suffix" through parser_report,
 *   consumes the value and the mismatched suffix, and returns the
 *   node anyway — with the bad suffix as its postfix child — so
 *   callers keep parsing. The top level skips semantic analysis
 *   whenever any diagnostic exists.
 * - end of input: returns NULL.
 */

/** @brief Parse a numeric literal rule at the parser's cursor (see
 *         the @ref file contract above).
 *  @return The owned literal node on match, NULL otherwise. */
node_t *read_literal_numeric(allocator_t *allocator, parser_t *parser);
#ifdef __cplusplus
}
#endif
#endif

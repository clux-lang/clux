#ifndef _H_PARSER_ARRAY_
#define _H_PARSER_ARRAY_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif
/** @brief Child slot of the array node holding the length
 *         expression (a full expression). */
#define ARRAY_LEN 0

/** @brief Child slot of the array node holding the element type
 *         expression (a prefix-level expression, like a field's
 *         type). Stays clear of the ARRAY_LEN slot. */
#define ARRAY_TYPE 1

/**
 * @file array.h
 * @brief Array type rule: "[" length "]" type.
 *
 * Part of the C-language subset alignment: an array is the fixed
 * length form "[len]type" — a bracketed length followed by the
 * element type. The length is a full read_expr so computed lengths
 * and parenthesized forms work; the type is read at the prefix
 * level (like a field's type) so binary operators don't drag the
 * scan past the array.
 *
 * Disambiguation with the subscript arm: both start with "[", and
 * the recursive-descent anticipation decides — in operand position
 * (read_expr_value) "[" opens an array, while after a parsed host
 * (read_expr_postfix) "[" opens a subscript. The same positional
 * split the grammar uses for "<" (tuple vs comparison).
 *
 * Slot layout of the NODE_TYPE_ARRAY node:
 * - ARRAY_LEN (0): the length expression.
 * - ARRAY_TYPE (1): the element type expression.
 *
 * Contract:
 * - no match: the lookahead is not the "[" symbol (including end of
 *   stream); returns NULL with the cursor untouched.
 * - match: consumes "[", one full read_expr (the length), "]" and
 *   the type. Whitespace is skipped around each part. The node's
 *   span starts at "[" and ends at the type's end.
 * - error recovery (length missing): the length read yields nothing
 *   ("[" at end of stream, "[]type"): reports "missing length for
 *   array", rewinds to just after "[", and still returns the node —
 *   the "[" already consumed guarantees progress.
 * - error recovery (closer missing): after the length the lookahead
 *   is not "]" ("[3" at end of stream): reports "missing ']' for
 *   array", rewinds to just after the length, keeps it attached, and
 *   still returns the node.
 * - error recovery (type missing): the type read yields nothing
 *   ("[3]" at end of stream): reports "missing type for array",
 *   rewinds to just after the "]" keeping the length, and still
 *   returns the node.
 * - depth abort: bubbles up as NULL through READ_NODE_KEEP without a
 *   mid-state diagnostic; the partially built array node is released
 *   by the keep-guards.
 */

/** @brief Read the array type at the parser's cursor (see the @ref
 *         file contract above).
 *  @return The owned array node on match, NULL otherwise. */
node_t *read_array(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

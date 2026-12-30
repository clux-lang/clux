#ifndef _H_PARSER_EXPR_DEREF_
#define _H_PARSER_EXPR_DEREF_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif

/** @brief Child slot of the dereference node holding the host (filled
 *         in by the postfix loop, not by read_expr_deref itself). */
#define EXPR_DEREF_HOST 0

/**
 * @file expr_deref.h
 * @brief Postfix rule: the dereference arm, ".*".
 *
 * A dereference expression is <expr_value> ".*" — a chained postfix
 * spelled as the two-symbol marker ".*" — so this rule reads only the
 * ".*" marker and never the host: the caller (read_expr_postfix) loops
 * over the postfix rules greedily and attaches the host afterwards.
 *
 * Slot layout of the NODE_TYPE_EXPR_DEREF node:
 * - EXPR_DEREF_HOST (0): the host expression, left NULL here and
 *   filled in by the postfix loop.
 *
 * Contract:
 * - no match: the lookahead is not the two-symbol marker ".*"
 *   (including end of stream: a lone "." is the member rule's
 *   business, not an error here); returns NULL with the cursor
 *   untouched.
 * - match: consumes "." and "*" as one marker and returns the
 *   dereference node. The node's span covers both tokens, from the
 *   "." start to the "*" end.
 * - error recovery: none — the marker is atomic, so there is no
 *   partial-match state; a non-matching lookahead is simply a no-match.
 */

/** @brief Read the dereference arm at the parser's cursor (see the
 *         @ref file contract above).
 *  @return The owned dereference node on match, NULL otherwise. */
node_t *read_expr_deref(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

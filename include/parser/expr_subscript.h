#ifndef _H_PARSER_EXPR_SUBSCRIPT_
#define _H_PARSER_EXPR_SUBSCRIPT_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif
/** @brief Child slot of the subscript node holding the indexed
 *         expression (the postfix chain host; filled in by the
 *         postfix loop, not by read_expr_subscript itself). */
#define EXPR_SUBSCRIPT_HOST 0

/** @brief Child slot of the subscript node holding the single index
 *         expression. Stays clear of the EXPR_SUBSCRIPT_HOST slot. */
#define EXPR_SUBSCRIPT_ARG 1

/**
 * @file expr_subscript.h
 * @brief Postfix rule: the subscript arm, "[" expr "]".
 *
 * Scope note: this iteration aligns the grammar with a C-language
 * subset, so the subscript is plain indexing — exactly one index
 * expression, no multi-argument form, no ":" slicing. Slices
 * ("[start:end]") and the richer forms (generics, optionals, ...)
 * are deferred to later iterations; when they land they join this
 * arm as distinct lookaheads rather than widening this rule.
 *
 * A subscript expression is <expr_value> "[" expr "]" — a chained
 * postfix — so this rule reads only the bracketed index and never
 * the host: the caller (read_expr_postfix) loops over the postfix
 * rules greedily and attaches the host into EXPR_SUBSCRIPT_HOST
 * afterwards, exactly like the other arms. Consecutive subscripts
 * chain per round, so "a[i][j]" nests
 * SUBSCRIPT(SUBSCRIPT(a, i), j).
 *
 * Slot layout of the NODE_TYPE_EXPR_SUBSCRIPT node:
 * - EXPR_SUBSCRIPT_HOST (0): the indexed expression, filled in by
 *   the postfix loop.
 * - EXPR_SUBSCRIPT_ARG (1): the single index expression.
 *
 * Contract:
 * - no match: the lookahead is not the "[" symbol (including end of
 *   stream); returns NULL with the cursor untouched.
 * - match: consumes "[", one full read_expr (nesting with the whole
 *   expression grammar), then "]". Whitespace is skipped around
 *   "[", around the index, and before "]". The node's span starts
 *   at "[" (the postfix loop later extends it back to the host's
 *   start) and ends at the "]".
 * - error recovery (index missing): read_expr yields nothing ("a["
 *   at end of stream, "a[,]"): reports "missing subscript
 *   expression", rewinds to just before the failed index, still
 *   returns the node — the "[" already consumed guarantees
 *   progress.
 * - error recovery (closer missing): after the index the lookahead
 *   is not "]" ("a[i"): reports "missing ']'", rewinds to just
 *   after the index, keeps it attached, and still returns the
 *   node.
 * - depth abort: bubbles up as NULL through READ_NODE_KEEP without a
 *   mid-state diagnostic; the partially built subscript node is
 *   released by the keep-guard.
 */

/** @brief Read the subscript at the parser's cursor (see the @ref
 *         file contract above).
 *  @return The owned subscript node on match, NULL otherwise. */
node_t *read_expr_subscript(allocator_t *allocator, parser_t *parser);
#ifdef __cplusplus
}
#endif
#endif

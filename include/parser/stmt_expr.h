#ifndef _H_PARSER_STMT_EXPR_
#define _H_PARSER_STMT_EXPR_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif
/** @brief Child slot of the expression statement holding the
 *         expression itself (a full read_expr). */
#define STMT_EXPR_EXPR 0

/**
 * @file stmt_expr.h
 * @brief Statement rule: the expression statement "expr ;".
 *
 * Any expression followed by a semicolon is a statement — the
 * fall-through arm of the statement layer, tried after the
 * keyword-shaped kinds and before giving up. The expression is a
 * full read_expr, so every form the value layer parses is
 * statable: "f(x);", "a[i] = 0;", "cunion { a: i32; };". The
 * trailing ";" is consumed and closes the span.
 *
 * Slot layout of the NODE_TYPE_STMT_EXPR node:
 * - STMT_EXPR_EXPR (0): the expression.
 *
 * Contract:
 * - no match: read_expr yields nothing (end of stream, or a token no
 *   expression starts with — e.g. a stray "}"); returns NULL with
 *   the cursor untouched.
 * - match: consumes the expression and ";". Whitespace is skipped
 *   between them. The node's span starts at the expression's start
 *   and ends at the ";".
 * - error recovery (terminator missing): after the expression the
 *   lookahead is not ";" ("f(x)" at end of stream, "a b;"): reports
 *   "missing ';'", rewinds to just after the expression, keeps it
 *   attached, and still returns the node — the expression already
 *   consumed guarantees progress. The caller (a future block or
 *   program rule) sees the ";" its own scan is looking for left
 *   unconsumed.
 * - depth abort: bubbles up as NULL through READ_NODE without a
 *   mid-state diagnostic — no node has been built yet when the
 *   expression read aborts.
 */

/** @brief Read the expression statement at the parser's cursor (see
 *         the @ref file contract above).
 *  @return The owned expression-statement node on match, NULL
 *          otherwise. */
node_t *read_stmt_expr(allocator_t *allocator, parser_t *parser);
#ifdef __cplusplus
}
#endif
#endif

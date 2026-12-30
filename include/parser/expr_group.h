#ifndef _H_PARSER_EXPR_GROUP_
#define _H_PARSER_EXPR_GROUP_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif

/** @brief Child slot of the group node holding the parenthesized body
 *         expression (NULL when the body is missing). */
#define EXPR_GROUP_BODY 0

/**
 * @file expr_group.h
 * @brief Primary rule: the parenthesized expression group, "(" expr ")".
 *
 * A group is the recursion point of the expression tree: the full
 * read_expr entry (binary ladder included) reparses between the
 * parentheses, so precedence resets inside — "(1 + 2) * 3" groups
 * the sum before the product.
 *
 * Slot layout of the NODE_TYPE_EXPR_GROUP node:
 * - EXPR_GROUP_BODY (0): the body expression node, or an empty (NULL)
 *   slot when the body is missing.
 *
 * Contract:
 * - no match: the lookahead is not the "(" symbol (including end of
 *   stream); returns NULL with the cursor untouched.
 * - match: consumes "(", optional whitespace, the body expression,
 *   optional whitespace, and ")" — whitespace around both is skipped
 *   ("( 1 )" groups the same "1" as "(1)") — and returns the group
 *   node. The node's span starts at "(" and ends at ")" (or at the
 *   body's end when the ")" is missing).
 * - error recovery (body missing): "("* consumed but the body arm
 *   yields nothing ("()" at end of stream, "(,"): reports "missing
 *   expression for group", rewinds to just after the "(", leaves the
 *   body slot empty, and still returns the node. The "(" itself was
 *   consumed, so parsing keeps stepping.
 * - error recovery (closer missing): body present but the ")" arm is
 *   missing ("(1" at end of stream, "(1 ]"): reports "missing ')' for
 *   group", rewinds to just after the body, keeps the body attached,
 *   and still returns the node.
 * - depth abort: bubbles up as NULL without a mid-state diagnostic
 *   (see the abort-ownership rules of READ_NODE).
 */

/** @brief Read the parenthesized group at the parser's cursor (see the
 *         @ref file contract above).
 *  @return The owned group node on match, NULL otherwise. */
node_t *read_expr_group(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

#ifndef _H_PARSER_EXPR_POSTFIX_
#define _H_PARSER_EXPR_POSTFIX_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file expr_postfix.h
 * @brief The postfix layer of the expression grammar:
 *        operand + greedily chained postfix arms.
 *
 * read_expr_postfix parses an operand with read_expr_value and then
 * loops: each round skips inter-token whitespace, trials the next
 * postfix rule (currently only the member arm "." + field; more
 * will join — subscript [value], slice [start:end], call (args)),
 * and on a successful trial attaches the postfix node to the chain.
 * The winning node's span is extended back to the host's start, so
 * the final node spans the whole expression.
 *
 * Trial guard: the cursor before each trial is remembered; when the
 * postfix rule does not match, the cursor is rewound to it — only
 * the operand is consumed and the skipped whitespace is handed back
 * to the caller ("a +b" consumes exactly "a", leaving the space and
 * '+' in place).
 *
 * Contract:
 * - no match: read_expr_value returned NULL; returns NULL with the
 *   cursor untouched.
 * - match: returns the chained node (the operand when no postfix
 *   matched); the cursor sits after the last consumed arm, minus
 *   the rewound trial whitespace.
 * - error recovery: a postfix arm in its error state (e.g. a member
 *   with a missing field) still returns its node with the
 *   diagnostic already recorded, so the chain keeps building; the
 *   top level skips semantic analysis whenever any diagnostic
 *   exists.
 * - end of input: returns NULL.
 */

/** @brief Parse an operand with its postfix chain at the parser's
 *         cursor (see the @ref file contract above).
 *  @return The owned chain node, NULL when no operand matches. */
node_t *read_expr_postfix(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

#ifndef _H_PARSER_EXPR_
#define _H_PARSER_EXPR_
#include "core/allocator.h"
#include "parser/expr_binary.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file expr.h
 * @brief The value layer of the expression grammar (skeleton).
 *
 * read_expr_value parses the smallest self-contained operand of an
 * expression. The eventual shape is a priority chain that first
 * tries a parenthesized group ("(" expr ")", guarded by a prefix
 * check on the opening parenthesis) and then falls back to the
 * literal dispatcher; the group rule waits until the expression
 * tree is complete because it recurses into it.
 *
 * The "undefined" keyword is accepted here but reported: it only
 * belongs to a var statement's initializer clause, so the value
 * path emits "undefined value outside a var initializer" while
 * still returning the node (error recovery — parsing continues and
 * the top level skips semantic analysis whenever any diagnostic
 * exists). The "#none" builtin is handled the same way — it only
 * belongs to an optional assignment, reported as "none value
 * outside an optional assignment" with the node still returned.
 *
 * Contract (inherited from read_literal()):
 * - no match: returns NULL with the cursor untouched.
 * - match: returns the operand node; the cursor reflects the rule
 *   that matched (1-2 tokens).
 * - error recovery: a rule's error state returns the incomplete or
 *   mismatched node with the diagnostic already recorded in the
 *   parser's diag vector; parsing continues and the top level skips
 *   semantic analysis whenever any diagnostic exists.
 * - end of input: returns NULL.
 */

/** @brief Parse an expression value at the parser's cursor (see the
 *         @ref file contract above).
 *  @return The owned operand node, NULL when nothing matches. */
node_t *read_expr_value(allocator_t *allocator, parser_t *parser);

/**
 * @brief The full expression entry: the binary precedence ladder.
 *
 * A thin named alias so recursion points (the group rule reparses a
 * whole expression between its parentheses) read as "an expression"
 * rather than coupling to the binary implementation; adding statement
 * or assignment layers later re-targets this single alias.
 *
 *  @return The owned expression node, NULL when nothing matches.
 */
static inline node_t *read_expr(allocator_t *allocator, parser_t *parser) {
  return read_expr_binary(allocator, parser);
}

#ifdef __cplusplus
}
#endif
#endif

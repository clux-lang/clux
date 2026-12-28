#ifndef _H_PARSER_EXPR_
#define _H_PARSER_EXPR_
#include "core/allocator.h"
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
 * tree is complete because it recurses into it. Until then this is
 * a straight delegation to read_literal().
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

#ifdef __cplusplus
}
#endif
#endif

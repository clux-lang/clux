#ifndef _H_PARSER_EXPR_PREFIX_
#define _H_PARSER_EXPR_PREFIX_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file expr_prefix.h
 * @brief The prefix (unary) rule: a chain of prefix operators
 *        applied to one postfix value.
 */

/**
 * @brief Read a prefix chain plus its operand.
 *
 * The rule consumes zero or more prefix operators (via READ_NODE,
 * so every call edge is depth-guarded — read_expr_plus for '+' and
 * read_expr_neg for '-' today) and then one read_expr_postfix
 * value. Failed trials never consume, so the operators can share
 * one probe. Children chain through each prefix kind's operand slot
 * (EXPR_PLUS_VALUE / EXPR_NEG_VALUE; each future prefix uses its
 * own), and every level's span extends to the operand's end.
 *
 * Contract:
 * - No-match (not even a postfix value): NULL, cursor untouched.
 * - Bare value (no prefix): the postfix node is passed through.
 * - Chain without an operand (e.g. "+" at the end): intermediate
 *   state — the chain is consumed, "missing value for '...'" is
 *   reported, and the chain node is still returned so parsing
 *   keeps stepping.
 * - Whitespace between prefixes and before the value is skipped;
 *   a failed operand trial hands it back to the caller.
 *
 * @return Owned chain node (or the bare value node), or NULL on
 *         no-match / depth abort.
 */
node_t *read_expr_prefix(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

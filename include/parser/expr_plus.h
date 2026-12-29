#ifndef _H_PARSER_EXPR_PLUS_
#define _H_PARSER_EXPR_PLUS_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file expr_plus.h
 * @brief The unary-plus prefix rule: the '+' operator token.
 */

/** @brief Child slot of NODE_TYPE_EXPR_PLUS holding the prefixed
 *         operand (another prefix node, or the postfix value). */
#define EXPR_PLUS_VALUE 0

/**
 * @brief Read one '+' prefix operator — the token only.
 *
 * On match exactly the '+' token is consumed and a PLUS node with
 * an empty EXPR_PLUS_VALUE slot is returned; the operand after it
 * belongs to the caller (read_expr_prefix chains and fills it).
 *
 * @return Owned PLUS node, or NULL on no-match (cursor untouched) /
 *         depth abort.
 */
node_t *read_expr_plus(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

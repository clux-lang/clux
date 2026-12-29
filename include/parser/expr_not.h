#ifndef _H_PARSER_EXPR_NOT_
#define _H_PARSER_EXPR_NOT_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file expr_not.h
 * @brief The bitwise-not prefix rule: the '~' operator token.
 */

/** @brief Child slot of NODE_TYPE_EXPR_NOT holding the inverted
 *         operand (another prefix node, or the postfix value). */
#define EXPR_NOT_VALUE 0

/**
 * @brief Read one '~' prefix operator — the token only.
 *
 * On match exactly the '~' token is consumed and a NOT node with an
 * empty EXPR_NOT_VALUE slot is returned; the operand after it
 * belongs to the caller (read_expr_prefix chains and fills it).
 *
 * @return Owned NOT node, or NULL on no-match (cursor untouched) /
 *         depth abort.
 */
node_t *read_expr_not(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

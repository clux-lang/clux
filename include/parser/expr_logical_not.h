#ifndef _H_PARSER_EXPR_LOGICAL_NOT_
#define _H_PARSER_EXPR_LOGICAL_NOT_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file expr_logical_not.h
 * @brief The logical-not prefix rule: the '!' operator token.
 */

/** @brief Child slot of NODE_TYPE_EXPR_LOGICAL_NOT holding the
 *         negated operand (another prefix node, or the postfix
 *         value). */
#define EXPR_LOGICAL_NOT_VALUE 0

/**
 * @brief Read one '!' prefix operator — the token only.
 *
 * On match exactly the '!' token is consumed and a LOGICAL_NOT node
 * with an empty EXPR_LOGICAL_NOT_VALUE slot is returned; the
 * operand after it belongs to the caller (read_expr_prefix chains
 * and fills it).
 *
 * @return Owned LOGICAL_NOT node, or NULL on no-match (cursor
 *         untouched) / depth abort.
 */
node_t *read_expr_logical_not(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

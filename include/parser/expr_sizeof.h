#ifndef _H_PARSER_EXPR_SIZEOF_
#define _H_PARSER_EXPR_SIZEOF_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file expr_sizeof.h
 * @brief The sizeof prefix rule: the '#sizeof' builtin token.
 */

/** @brief Child slot of NODE_TYPE_EXPR_SIZEOF holding the measured
 *         operand (another prefix node, or the postfix value). */
#define EXPR_SIZEOF_VALUE 0

/**
 * @brief Read one '#sizeof' prefix operator — the token only.
 *
 * On match exactly the '#sizeof' builtin token is consumed and a
 * SIZEOF node with an empty EXPR_SIZEOF_VALUE slot is returned; the
 * operand after it belongs to the caller (read_expr_prefix chains
 * and fills it).
 *
 * @return Owned SIZEOF node, or NULL on no-match (cursor untouched)
 *         / depth abort.
 */
node_t *read_expr_sizeof(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

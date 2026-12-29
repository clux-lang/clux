#ifndef _H_PARSER_EXPR_TYPEOF_
#define _H_PARSER_EXPR_TYPEOF_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file expr_typeof.h
 * @brief The typeof prefix rule: the '#typeof' builtin token.
 */

/** @brief Child slot of NODE_TYPE_EXPR_TYPEOF holding the inspected
 *         operand (another prefix node, or the postfix value). */
#define EXPR_TYPEOF_VALUE 0

/**
 * @brief Read one '#typeof' prefix operator — the token only.
 *
 * On match exactly the '#typeof' builtin token is consumed and a
 * TYPEOF node with an empty EXPR_TYPEOF_VALUE slot is returned; the
 * operand after it belongs to the caller (read_expr_prefix chains
 * and fills it).
 *
 * @return Owned TYPEOF node, or NULL on no-match (cursor untouched)
 *         / depth abort.
 */
node_t *read_expr_typeof(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

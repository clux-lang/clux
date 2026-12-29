#ifndef _H_PARSER_EXPR_MUL_
#define _H_PARSER_EXPR_MUL_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif

/** @file expr_mul.h
 * @brief The multiplication binary operator rule. */

/** @brief Child slot of NODE_TYPE_EXPR_MUL holding the left
 *         operand. */
#define EXPR_MUL_LEFT 0

/** @brief Child slot of NODE_TYPE_EXPR_MUL holding the right
 *         operand. */
#define EXPR_MUL_RIGHT 1

/**
 * @brief Read one '*' binary operator — the token only.
 *
 * On match exactly the '*' token is consumed and a MUL node with
 * both operand slots empty is returned; the operands around it
 * belong to the caller (read_expr_binary's precedence loop chains
 * and fills them, left-associatively).
 *
 * @return Owned MUL node, or NULL on no-match (cursor untouched) /
 *         depth abort.
 */
node_t *read_expr_mul(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

#ifndef _H_PARSER_EXPR_LT_
#define _H_PARSER_EXPR_LT_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif

/** @file expr_lt.h
 * @brief The less-than comparison binary operator rule. */

/**
 * @brief Read one '<' binary operator — the token only.
 *
 * On match exactly the '<' token is consumed and a node with
 * both operand slots empty is returned; the operands around it
 * belong to the caller (read_expr_binary's precedence loop, left-associatively, chains and fills them).
 *
 * @return Owned node, or NULL on no-match (cursor untouched) /
 *         depth abort.
 */
node_t *read_expr_lt(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

#ifndef _H_PARSER_EXPR_XOR_
#define _H_PARSER_EXPR_XOR_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif

/** @file expr_xor.h
 * @brief The bitwise XOR binary operator rule. */

/**
 * @brief Read one '^' binary operator — the token only.
 *
 * On match exactly the '^' token is consumed and a node with
 * both operand slots empty is returned; the operands around it
 * belong to the caller (read_expr_binary's precedence loop, left-associatively, chains and fills them).
 *
 * @return Owned node, or NULL on no-match (cursor untouched) /
 *         depth abort.
 */
node_t *read_expr_xor(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

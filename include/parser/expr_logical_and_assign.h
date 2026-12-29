#ifndef _H_PARSER_EXPR_LOGICAL_AND_ASSIGN_
#define _H_PARSER_EXPR_LOGICAL_AND_ASSIGN_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif

/** @file expr_logical_and_assign.h
 * @brief The logical-AND assignment binary operator rule. */

/**
 * @brief Read one '&&=' binary operator — the token only.
 *
 * On match exactly the '&&=' token is consumed and a node with
 * both operand slots empty is returned; the operands around it
 * belong to the caller (read_expr_binary's right-associative
 * assignment level recurses and fills them).
 *
 * @return Owned node, or NULL on no-match (cursor untouched) /
 *         depth abort.
 */
node_t *read_expr_logical_and_assign(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

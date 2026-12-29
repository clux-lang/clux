#ifndef _H_PARSER_EXPR_ALIGNOF_
#define _H_PARSER_EXPR_ALIGNOF_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file expr_alignof.h
 * @brief The alignof prefix rule: the '#alignof' builtin token.
 */

/** @brief Child slot of NODE_TYPE_EXPR_ALIGNOF holding the measured
 *         operand (another prefix node, or the postfix value). */
#define EXPR_ALIGNOF_VALUE 0

/**
 * @brief Read one '#alignof' prefix operator — the token only.
 *
 * On match exactly the '#alignof' builtin token is consumed and an
 * ALIGNOF node with an empty EXPR_ALIGNOF_VALUE slot is returned;
 * the operand after it belongs to the caller (read_expr_prefix
 * chains and fills it).
 *
 * @return Owned ALIGNOF node, or NULL on no-match (cursor
 *         untouched) / depth abort.
 */
node_t *read_expr_alignof(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

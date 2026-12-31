#ifndef _H_PARSER_VOLATILE_
#define _H_PARSER_VOLATILE_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif
/** @brief Child slot of the volatile node holding the qualified type
 *         expression (a prefix-level expression, like a field's
 *         type). */
#define VOLATILE_TYPE 0

/**
 * @file volatile.h
 * @brief Type qualifier rule: "volatile" type.
 *
 * The sibling of the const rule — the same shape and contract with
 * only the keyword, node type and diagnostic text differing.
 * "volatile" prefixes the qualified type; the type is read at the
 * prefix level, like a field's type, and chains back through
 * postfix into read_expr_value, so qualifying a pointer, array,
 * aggregate or another qualifier all work ("volatile *i32" is
 * VOLATILE(POINTER(i32)), "x: volatile i32;" gives fields qualified
 * types).
 *
 * Slot layout of the NODE_TYPE_VOLATILE node:
 * - VOLATILE_TYPE (0): the qualified type expression.
 *
 * Contract: identical to the const rule (see const.h) with the
 * keyword, node type and error text swapped — "missing type for
 * 'volatile' declaration" on a missing type, no-match returning NULL
 * zero-consume on a non-"volatile" lookahead, the keyword consumed
 * on match, and depth abort bubbling through READ_NODE_KEEP.
 */

/** @brief Read the volatile-qualified type at the parser's cursor
 *         (see the @ref file contract above and const.h for the
 *         shared contract).
 *  @return The owned volatile node on match, NULL otherwise. */
node_t *read_volatile(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

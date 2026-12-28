#ifndef _H_PARSER_LITERAL_BOOL_
#define _H_PARSER_LITERAL_BOOL_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file literal_bool.h
 * @brief Parser rule for boolean literals ("true"/"false" keywords).
 *
 * Rule contract (two states — a bool keyword is always valid, so
 * there is no error state):
 * - no match: the lookahead is neither the "true" nor the "false"
 *   keyword (including end of stream); returns NULL with the cursor
 *   untouched (zero tokens consumed).
 * - match: consumes exactly one KEYWORD token and returns a
 *   NODE_TYPE_LITERAL_BOOL node spanning it. The node has no
 *   children, no postfix, and no body to validate.
 */

/** @brief Parse a boolean literal rule at the parser's cursor (see
 *         the @ref file contract above).
 *  @return The owned literal node on match, NULL otherwise. */
node_t *read_literal_bool(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

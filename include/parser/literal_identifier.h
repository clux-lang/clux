#ifndef _H_PARSER_LITERAL_IDENTIFIER_
#define _H_PARSER_LITERAL_IDENTIFIER_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file literal_identifier.h
 * @brief Grammar rule: an identifier expression literal.
 *
 * Rule readers follow the same three-state contract as the lexer
 * readers, expressed over the parser cursor instead of a position:
 *
 * - **No match**: the upcoming token is neither an IDENTIFIER nor a
 *   KEYWORD naming a builtin type (or the stream is exhausted) —
 *   return NULL and leave the cursor put.
 * - **Match**: consume exactly one token — an IDENTIFIER, or a
 *   KEYWORD whose text is one of the builtin type names (void, bool,
 *   str, i8..i64, u8..u64, f32, f64) — and return a
 *   NODE_TYPE_LITERAL_IDENTIFIER node whose location is that token's
 *   [begin, end) span. Both parse identically: a standalone type name
 *   is an identifier expression.
 *
 * The returned node is owned by the caller; release it with
 * delete_node().
 */

node_t *read_literal_identifier(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

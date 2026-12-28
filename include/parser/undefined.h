#ifndef _H_PARSER_UNDEFINED_
#define _H_PARSER_UNDEFINED_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file undefined.h
 * @brief Grammar rule: the "undefined" keyword value.
 *
 * "undefined" is the placeholder value of a var statement's
 * initializer — the only place it may legally appear. The rule
 * exists so the value layer can parse it; whether its position is
 * legal is the caller's concern (see the TODO in expr.c: the
 * generic value path currently accepts it but will report an error
 * once the statement layer exists).
 *
 * Rule contract (two states — the keyword always parses
 * completely):
 * - no match: the lookahead is not the "undefined" keyword
 *   (including end of stream); returns NULL with the cursor
 *   untouched.
 * - match: consumes exactly one KEYWORD token and returns a
 *   NODE_TYPE_UNDEFINED node spanning it. The node has no children.
 */

/** @brief Parse the "undefined" keyword rule at the parser's cursor
 *         (see the @ref file contract above).
 *  @return The owned undefined node on match, NULL otherwise. */
node_t *read_undefined(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

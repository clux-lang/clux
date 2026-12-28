#ifndef _H_PARSER_NONE_
#define _H_PARSER_NONE_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file none.h
 * @brief Grammar rule: the "#none" builtin value.
 *
 * "#none" is the empty value of an optional — the only place it may
 * legally appear. The rule exists so the value layer can parse it;
 * whether its position is legal is the caller's concern (see
 * expr.c: the generic value path reports it, exactly like
 * "undefined").
 *
 * Rule contract (two states — the builtin always parses completely):
 * - no match: the lookahead is not a BUILTIN token whose text is
 *   "#none" (including end of stream); returns NULL with the cursor
 *   untouched.
 * - match: consumes exactly one BUILTIN token and returns a
 *   NODE_TYPE_NONE node spanning it. The node has no children.
 */

/** @brief Parse the "#none" builtin rule at the parser's cursor (see
 *         the @ref file contract above).
 *  @return The owned none node on match, NULL otherwise. */
node_t *read_none(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

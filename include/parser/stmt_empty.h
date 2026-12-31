#ifndef _H_PARSER_STMT_EMPTY_
#define _H_PARSER_STMT_EMPTY_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif
/**
 * @file stmt_empty.h
 * @brief Statement rule: the empty statement ";".
 *
 * A lone semicolon is a full statement — the no-op. It is the
 * cheapest statement trial (a single-token match), so the dispatcher
 * lists it first.
 *
 * Slot layout: NODE_TYPE_STMT_EMPTY has no children.
 *
 * Contract:
 * - no match: the lookahead is not the ";" symbol (including end of
 *   stream); returns NULL with the cursor untouched.
 * - match: consumes ";" and returns the node; its span is exactly
 *   the ";" token.
 * - no error recovery: the rule consumes nothing until it matches,
 *   so there is no partial state to recover from.
 * - depth abort: moot — the rule reads no children; the entry
 *   short-circuit still returns NULL on an aborted parser.
 */

/** @brief Read the empty statement at the parser's cursor (see the
 *         @ref file contract above).
 *  @return The owned empty-statement node on match, NULL otherwise. */
node_t *read_stmt_empty(allocator_t *allocator, parser_t *parser);
#ifdef __cplusplus
}
#endif
#endif

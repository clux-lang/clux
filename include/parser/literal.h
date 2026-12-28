#ifndef _H_PARSER_LITERAL_
#define _H_PARSER_LITERAL_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file literal.h
 * @brief Dispatcher for the literal grammar rules.
 *
 * Tries the literal rule readers in order — char, string, bool,
 * numeric, then identifier as the catch-all — returning the first
 * non-NULL node. Every reader's match set is disjoint from the
 * others' by token kind, so the order only matters in that the
 * permissive identifier rule runs last.
 *
 * Contract:
 * - no match: no reader matched; returns NULL with the cursor
 *   untouched.
 * - match: returns the winning reader's owned node; the cursor
 *   reflects that reader's consumption (1-2 tokens).
 * - error: a reader in its error state returns an incomplete or
 *   mismatched node with the diagnostic already recorded in the
 *   parser's diag vector — the dispatcher treats it like any other
 *   match and hands it up. Parsing never aborts midway: upper layers
 *   keep building the tree so later errors surface too, and the top
 *   level skips semantic analysis whenever any diagnostic exists.
 * - end of input: returns NULL.
 */

/** @brief Parse any literal rule at the parser's cursor (see the
 *         @ref file contract above).
 *  @return The owned literal node of the first matching rule, NULL
 *          when none matches. */
node_t *read_literal(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

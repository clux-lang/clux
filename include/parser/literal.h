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
 * @brief Skeleton dispatcher for the literal grammar rules.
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
 * - error: any reader's error state — it reported a diagnostic, so
 *   the parser's diag vector grew, consumed the offending token, and
 *   returned NULL — stops the chain immediately and bubbles up as
 *   NULL; later readers are never tried on the advanced cursor.
 *   Callers (expression/statement rules) are expected to propagate
 *   the error the same way: check the diag vector around the call,
 *   and on growth hand the error up instead of continuing.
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

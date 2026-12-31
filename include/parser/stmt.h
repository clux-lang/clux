#ifndef _H_PARSER_STMT_
#define _H_PARSER_STMT_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif
/**
 * @file stmt.h
 * @brief Statement layer dispatcher: one statement, by trial.
 *
 * The statement layer mirrors the value layer's shape: read_stmt
 * trials the statement readers in order and returns the first match.
 * Statement kinds are distinguished by their first token, so the
 * trial order only decides which arm wins on lookahead overlap; a
 * no-match from every arm (e.g. end of stream, or a token no
 * statement starts with) returns NULL with the cursor untouched.
 *
 * This is the layer the future statement-kind rules join — variable
 * declarations, control flow, blocks — each as its own read_stmt_xxx
 * with the same four-state contract as the expression readers, and
 * one more trial line here.
 *
 * Contract:
 * - no match: no statement arm accepts the lookahead (including end
 *   of stream); returns NULL with the cursor untouched.
 * - match: returns the matched statement node; consumption depends
 *   on the winning arm (see its header).
 * - error recovery: delegated to the winning arm — an arm that
 *   recovers still returns its node, so the dispatcher propagates
 *   recovery nodes as matches.
 * - depth abort: each trial is a READ_NODE call edge; an abort
 *   unwinds through the macro's guard and read_stmt returns NULL.
 *   The entry short-circuit keeps an already-aborted parser from
 *   running the remaining arms.
 */

/** @brief Read one statement at the parser's cursor (see the @ref
 *         file contract above).
 *  @return The owned statement node on match, NULL otherwise. */
node_t *read_stmt(allocator_t *allocator, parser_t *parser);
#ifdef __cplusplus
}
#endif
#endif

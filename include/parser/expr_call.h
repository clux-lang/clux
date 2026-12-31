#ifndef _H_PARSER_EXPR_CALL_
#define _H_PARSER_EXPR_CALL_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif

/** @brief Child slot of the call node holding the callee (the
 *         postfix chain host; filled in by the postfix loop, not by
 *         read_expr_call itself). */
#define EXPR_CALL_HOST 0

/** @brief Base child slot of the call node's argument list: argument
 *         @p i lives in EXPR_CALL_ARG0 + i. Must stay clear of the
 *         EXPR_CALL_HOST slot — slot 0 is the callee, never an
 *         argument. */
#define EXPR_CALL_ARG0 1

/**
 * @file expr_call.h
 * @brief Postfix rule: the call arm, "(" args ")".
 *
 * A call expression is <expr_value> "(" [expr {"," expr}] ")" — a
 * chained postfix — so this rule reads only the parenthesized argument
 * list and never the callee: the caller (read_expr_postfix) loops over
 * the postfix rules greedily and attaches the host (callee) into
 * EXPR_CALL_HOST afterwards, exactly like the member/addrof/deref
 * arms. Consecutive calls chain per round, so "f(a)(b)" nests
 * CALL(CALL(f, a), b).
 *
 * Slot layout of the NODE_TYPE_EXPR_CALL node:
 * - EXPR_CALL_HOST (0): the callee expression, filled in by the
 *   postfix loop.
 * - EXPR_CALL_ARG0 + i: the i-th argument expression, in source
 *   order (the list grows on demand; "f()" leaves it empty).
 *
 * Contract:
 * - no match: the lookahead is not the "(" symbol (including end of
 *   stream); returns NULL with the cursor untouched.
 * - match: consumes "(", then either ")" directly (empty call) or a
 *   comma-separated argument list followed by ")". Whitespace is
 *   skipped around "(", between arguments, and before ")"; each
 *   argument is a full read_expr, so calls nest with the whole
 *   expression grammar. The node's span starts at "(" (the postfix
 *   loop later extends it back to the callee's start) and ends at the
 *   ")".
 * - error recovery (argument missing): an argument arm yields nothing
 *   ("f(" at end of stream, "f(a,"): reports "missing ')'", rewinds
 *   to just before the failed argument, keeps the arguments gathered
 *   so far, and still returns the node — the "(" already consumed
 *   guarantees progress.
 * - error recovery (separator missing): after an argument the
 *   lookahead is neither ")" nor "," ("f(a b)"): reports "missing
 *   ','", rewinds to just after that argument, keeps it attached, and
 *   still returns the node.
 * - depth abort: bubbles up as NULL through READ_NODE_KEEP without a
 *   mid-state diagnostic; the partially built call node is released
 *   by the keep-guard.
 */

/** @brief Read the call argument list at the parser's cursor (see the
 *         @ref file contract above).
 *  @return The owned call node on match, NULL otherwise. */
node_t *read_expr_call(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

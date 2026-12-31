#ifndef _H_PARSER_STMT_FUNC_DECLAR_
#define _H_PARSER_STMT_FUNC_DECLAR_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif
/** @brief Child slot of the statement node holding the wrapped
 *         CFUNC_DECLAR node. */
#define STMT_CFUNC_DECLAR_DECLAR 0

/**
 * @file stmt_func_declar.h
 * @brief Function declaration statement:
 *        "cfunc" name "( args )" ":" type ";".
 *
 * The statement-layer claim of the unified cfunc rule's declaration
 * form. The rule itself is form-agnostic (see cfunc.h); this wrapper
 * filters for NODE_TYPE_CFUNC_DECLAR — the only form a statement may
 * absorb here (a CFUNC_IMPL parses as an expression and a
 * CFUNC_TYPE is only reachable as a type) — and consumes the ";"
 * that the rule deliberately left behind. No terminator check is
 * needed: the DECLAR form is only labeled after a passing ";" check
 * (the check is the dispatch condition), so the cursor is always
 * parked on the terminator when the wrapper gets the node.
 *
 * Contract:
 * - no match: the cfunc read yields nothing, or its form is not
 *   DECLAR; returns NULL with the cursor rewound to the entry
 *   position (a non-DECLAR form falls through to the other statement
 *   arms).
 * - match: wraps the declaration node in a NODE_TYPE_STMT_CFUNC_DECLAR
 *   node (child slot STMT_CFUNC_DECLAR_DECLAR) and consumes the ";";
 *   the statement's span runs from "cfunc" to the ";".
 * - depth abort: bubbles up as NULL through READ_NODE without a
 *   mid-state diagnostic.
 */

/** @brief Read the function declaration statement at the parser's
 *         cursor (see the @ref file contract above).
 *  @return The owned statement node on match, NULL otherwise. */
node_t *read_stmt_func_declar(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

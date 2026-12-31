#ifndef _H_PARSER_STMT_STRUCT_DECLAR_
#define _H_PARSER_STMT_STRUCT_DECLAR_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif
/** @brief Child slot of the statement node holding the wrapped
 *         STRUCT_DECLAR node. */
#define STMT_STRUCT_DECLAR_DECLAR 0

/**
 * @file stmt_struct_declar.h
 * @brief Struct declaration statement: "struct" name ";".
 *
 * The exact sibling of read_stmt_func_declar, swapping only the
 * delegated rule (read_struct), the filtered type
 * (NODE_TYPE_STRUCT_DECLAR) and the wrapper type. It filters for the
 * unified struct rule's declaration form and consumes the ";" the
 * rule deliberately left behind. No terminator check is needed: the
 * DECLAR form is only labeled after a passing ";" check (the check
 * is the dispatch condition), so the cursor is always parked on the
 * terminator when the wrapper gets the node. An implementation form
 * ("struct name { ... }") is a value and falls through to the
 * expression-statement arm.
 *
 * Contract:
 * - no match: the struct read yields nothing, or its form is not
 *   DECLAR; returns NULL with the cursor rewound to the entry
 *   position.
 * - match: wraps the declaration node in a
 *   NODE_TYPE_STMT_STRUCT_DECLAR node (child slot
 *   STMT_STRUCT_DECLAR_DECLAR) and consumes the ";"; the statement's
 *   span runs from "struct" to the ";". A declaration node that
 *   already recovered internally (the nameless "struct ;")
 *   keeps its own diagnostic and is wrapped the same way.
 * - depth abort: bubbles up as NULL through READ_NODE without a
 *   mid-state diagnostic.
 */

/** @brief Read the struct declaration statement at the parser's
 *         cursor (see the @ref file contract above).
 *  @return The owned statement node on match, NULL otherwise. */
node_t *read_stmt_struct_declar(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

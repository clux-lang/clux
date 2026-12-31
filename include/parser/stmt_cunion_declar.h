#ifndef _H_PARSER_STMT_CUNION_DECLAR_
#define _H_PARSER_STMT_CUNION_DECLAR_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif
/** @brief Child slot of the statement node holding the wrapped
 *         CUNION_DECLAR node. */
#define STMT_CUNION_DECLAR_DECLAR 0

/**
 * @file stmt_cunion_declar.h
 * @brief Cunion declaration statement: "cunion" name ";".
 *
 * The exact sibling of read_stmt_struct_declar, swapping only the
 * delegated rule (read_cunion), the filtered type
 * (NODE_TYPE_CUNION_DECLAR), the wrapper type and the slot name. It
 * filters for the unified cunion rule's declaration form and
 * consumes the ";" the rule deliberately left behind; the same
 * no-terminator-check invariant applies (the ";" check is the
 * dispatch condition).
 *
 * Contract:
 * - no match: the cunion read yields nothing, or its form is not
 *   DECLAR; returns NULL with the cursor rewound to the entry
 *   position.
 * - match: wraps the declaration node in a
 *   NODE_TYPE_STMT_CUNION_DECLAR node (child slot
 *   STMT_CUNION_DECLAR_DECLAR) and consumes the ";"; the statement's
 *   span runs from "cunion" to the ";". A declaration node that
 *   already recovered internally (the nameless "cunion ;")
 *   keeps its own diagnostic and is wrapped the same way.
 * - depth abort: bubbles up as NULL through READ_NODE without a
 *   mid-state diagnostic.
 */

/** @brief Read the cunion declaration statement at the parser's
 *         cursor (see the @ref file contract above).
 *  @return The owned statement node on match, NULL otherwise. */
node_t *read_stmt_cunion_declar(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

#ifndef _H_PARSER_CUNION_
#define _H_PARSER_CUNION_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif
/** @brief Child slot of the cunion node holding its optional name
 *         identifier; left empty for an anonymous cunion. Shared by
 *         both node types the rule produces. */
#define CUNION_NAME 0

/** @brief Base child slot of the cunion member list: field @p i
 *         lives in CUNION_FIELD0 + i. Must stay clear of the
 *         CUNION_NAME slot. Empty on the declaration form. */
#define CUNION_FIELD0 1

/**
 * @file cunion.h
 * @brief Unified cunion rule: "cunion" [name] "{" fields "}" as an
 *        implementation, "cunion" name ";" as a declaration.
 *
 * The mirror sibling of read_struct (see struct.h): the same shape
 * and contract with only the keyword, node types, slot names and
 * diagnostic text differing. It reads the shared prefix
 * "cunion" [name] permissively, then dispatches on the delimiter
 * that follows the name — "{" starts an implementation body, ";"
 * marks a declaration (a forward declaration: a name with no body).
 * The node starts as NODE_TYPE_CUNION_IMPL and is re-labeled to
 * NODE_TYPE_CUNION_DECLAR via node_set_type on the declaration
 * branch.
 *
 * Slot layout shared by both node types:
 * - CUNION_NAME (0): the optional name identifier (an anonymous
 *   "cunion { ... }" leaves it empty; a declaration requires it).
 * - CUNION_FIELD0 + i: the i-th member field of the body, in source
 *   order (empty on the declaration form and on "{}").
 *
 * Contract:
 * - no match: the lookahead is not the "cunion" keyword (including
 *   end of stream); returns NULL with the cursor untouched.
 * - implementation match: consumes "cunion", the optional name, "{"
 *   and "}" and every field in between. The span runs from the
 *   keyword to the closing "}".
 * - declaration match: consumes "cunion" and the name but NOT the
 *   ";" — the ";" check is the dispatch condition itself, so every
 *   CUNION_DECLAR node is returned with the cursor parked on the
 *   unconsumed terminator, exactly like the cfunc declaration form.
 *   The span covers the keyword and name.
 * - error recovery (delimiter missing): after the keyword and
 *   optional name the lookahead is neither "{" nor ";": reports
 *   "missing '{' for cunion", rewinds to just after what it kept,
 *   and still returns the node — the keyword already consumed
 *   guarantees progress. The node keeps its initial
 *   NODE_TYPE_CUNION_IMPL label (the form is undecidable).
 * - error recovery (nameless declaration): "cunion" ";" matches the
 *   declaration shape with no name: reports "missing name for cunion
 *   declaration" and still returns the NODE_TYPE_CUNION_DECLAR
 *   node.
 * - error recovery (member missing): inside the body read_field
 *   yields nothing: reports "expected cunion member", rewinds to
 *   just before the failed field, keeps the fields gathered so far,
 *   and still returns the node.
 * - depth abort: bubbles up as NULL through READ_NODE_KEEP without a
 *   mid-state diagnostic; the partially built cunion node is
 *   released by the keep-guards.
 */

/** @brief Read the cunion implementation or declaration at the
 *         parser's cursor (see the @ref file contract above).
 *  @return The owned cunion node on match, NULL otherwise. */
node_t *read_cunion(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

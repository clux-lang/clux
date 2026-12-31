#ifndef _H_PARSER_STRUCT_
#define _H_PARSER_STRUCT_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif
/** @brief Child slot of the struct node holding its optional name
 *         identifier; left empty for an anonymous struct. Shared by
 *         both node types the rule produces. */
#define STRUCT_NAME 0

/** @brief Base child slot of the struct member list: field @p i
 *         lives in STRUCT_FIELD0 + i. Must stay clear of the
 *         STRUCT_NAME slot. Empty on the declaration form. */
#define STRUCT_FIELD0 1

/**
 * @file struct.h
 * @brief Unified struct rule: "struct" [name] "{" fields "}" as an
 *        implementation, "struct" name ";" as a declaration.
 *
 * Like read_cfunc this is a unified generator: it reads the shared
 * prefix "struct" [name] permissively, then dispatches on the
 * delimiter that follows the name — "{" starts an implementation
 * body, ";" marks a declaration (a forward declaration: a name with
 * no body). The node starts as NODE_TYPE_STRUCT_IMPL and is
 * re-labeled to NODE_TYPE_STRUCT_DECLAR via node_set_type on the
 * declaration branch.
 *
 * Slot layout shared by both node types:
 * - STRUCT_NAME (0): the optional name identifier (an anonymous
 *   "struct { ... }" leaves it empty; a declaration requires it).
 * - STRUCT_FIELD0 + i: the i-th member field of the body, in source
 *   order (empty on the declaration form and on "{}").
 *
 * Contract:
 * - no match: the lookahead is not the "struct" keyword (including
 *   end of stream); returns NULL with the cursor untouched. The
 *   lexer only produces that keyword when "struct" is registered in
 *   its keyword table.
 * - implementation match: consumes "struct", the optional name, "{"
 *   and "}" and every field in between (a full read_field
 *   "name ":" type ";"" per member). The span runs from the keyword
 *   to the closing "}". Anonymous and named forms both parse — the
 *   name is a legal part of the literal in expression position.
 * - declaration match: consumes "struct" and the name but NOT the
 *   ";" — the ";" check is the dispatch condition itself, so every
 *   STRUCT_DECLAR node is returned with the cursor parked on the
 *   unconsumed terminator, exactly like the cfunc declaration form.
 *   The span covers the keyword and name.
 * - error recovery (delimiter missing): after the keyword and
 *   optional name the lookahead is neither "{" nor ";" (including
 *   end of stream): reports "missing '{' for struct", rewinds to
 *   just after what it kept (the name when one was read, the keyword
 *   otherwise), and still returns the node — the keyword already
 *   consumed guarantees progress. The node keeps its initial
 *   NODE_TYPE_STRUCT_IMPL label (the form is undecidable).
 * - error recovery (nameless declaration): "struct" ";" matches the
 *   declaration shape with no name: reports "missing name for struct
 *   declaration" and still returns the NODE_TYPE_STRUCT_DECLAR node.
 * - error recovery (member missing): inside the body read_field
 *   yields nothing: reports "expected struct member", rewinds to
 *   just before the failed field, keeps the fields gathered so far,
 *   and still returns the node. A field that recovers internally
 *   (e.g. a missing ";") is kept as a member and the loop continues.
 * - depth abort: bubbles up as NULL through READ_NODE_KEEP without a
 *   mid-state diagnostic; the partially built struct node is
 *   released by the keep-guards.
 */

/** @brief Read the struct implementation or declaration at the
 *         parser's cursor (see the @ref file contract above).
 *  @return The owned struct node on match, NULL otherwise. */
node_t *read_struct(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

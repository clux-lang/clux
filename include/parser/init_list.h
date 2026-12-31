#ifndef _H_PARSER_INIT_LIST_
#define _H_PARSER_INIT_LIST_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif
/** @brief Child slot of the init-list node holding its optional
 *         explicit type (read at the prefix level); left empty for
 *         the untyped form ".{ ... }". */
#define INIT_LIST_TYPE 0

/** @brief Base child slot of the initializer list: element @p i
 *         lives in INIT_LIST_FIELD0 + i. Must stay clear of the
 *         INIT_LIST_TYPE slot. */
#define INIT_LIST_FIELD0 1

/**
 * @file init_list.h
 * @brief Initializer list: "." [type] "{" elements "}" — the
 *        designated-initializer expression.
 *
 * Two forms share the "." entry token: the untyped list
 * ".{ ... }" and the typed list ". type { ... }" (the type is a
 * full prefix-level type read via read_expr_prefix, e.g.
 * ". Point { .x = 1; }" — the same shape a struct/cunion
 * implementation or a pointer would parse). Each element is first
 * tried as a named field via read_init_field (".name = expr"),
 * falling back to a full read_expr for positional elements — so
 * C-style positional lists (".{ 1, 2 }") and designated ones
 * (".{ .a = 1 }") mix freely. A trailing comma before "}" is
 * accepted. Nested lists parse as element values through the
 * expression chain (read_init_list is an expr_value arm before
 * read_array).
 *
 * Slot layout of the NODE_TYPE_INIT_LIST node:
 * - INIT_LIST_TYPE (0): the optional type (empty on ".{ ... }").
 * - INIT_LIST_FIELD0 + i: the i-th element, in source order —
 *   either a NODE_TYPE_INIT_FIELD node or a bare expression node.
 *
 * Contract:
 * - no match: the lookahead is not "." (including end of stream);
 *   returns NULL with the cursor untouched.
 * - match: consumes ".", the optional type, "{" and "}" and every
 *   element in between. The span runs from "." to the "}".
 * - error recovery (brace missing): "." is followed by neither a
 *   type nor "{", or the type is followed by something other than
 *   "{": reports "missing '{'", rewinds to just after what it kept
 *   (the type when one was read, the "." otherwise), and still
 *   returns the node — the consumed "." guarantees progress.
 * - error recovery (element missing): inside the braces an element
 *   matches neither read_init_field nor read_expr: reports
 *   "unexpected token", rewinds to just after the last kept
 *   element, keeps the elements gathered so far, and still returns
 *   the node.
 * - error recovery (brace unclosed): after an element the lookahead
 *   is neither "," nor "}": reports "missing '}'", rewinds to just
 *   after the last kept element, and still returns the node.
 * - depth abort: bubbles up as NULL through READ_NODE_KEEP without
 *   a mid-state diagnostic; the partially built list node is
 *   released by the keep-guards.
 */

/** @brief Read the initializer list at the parser's cursor (see the
 *         @ref file contract above).
 *  @return The owned init-list node on match, NULL otherwise. */
node_t *read_init_list(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

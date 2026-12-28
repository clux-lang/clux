#ifndef _H_PARSER_EXPR_MEMBER_
#define _H_PARSER_EXPR_MEMBER_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif

/** @brief Child slot of the member node holding the host (filled in
 *         by the postfix loop, not by read_expr_member itself). */
#define NODE_EXPR_MEMBER_HOST 0
/** @brief Child slot of the member node holding the field
 *         identifier (empty/NULL when the field is missing). */
#define NODE_EXPR_MEMBER_FIELD 1

/**
 * @file expr_member.h
 * @brief Postfix rule: the member access arm, "." + field.
 *
 * A member expression is <expr_value> "." <identifier> — a chained
 * postfix — so this rule reads only the "." + field part and never
 * the host: the caller (read_expr_postfix) loops over the postfix
 * rules greedily and attaches the host afterwards.
 *
 * Slot layout of the NODE_TYPE_EXPR_MEMBER node:
 * - NODE_EXPR_MEMBER_HOST (0): the host expression, left NULL here
 *   and filled in by the postfix loop.
 * - NODE_EXPR_MEMBER_FIELD (1): the field identifier node, or an
 *   empty (NULL) slot when the field is missing.
 *
 * Contract:
 * - no match: the lookahead is not the "." symbol (including end of
 *   stream); returns NULL with the cursor untouched.
 * - match: consumes "." plus optional whitespace plus the field —
 *   whitespace between "." and the name is skipped here ("a. b" has
 *   the same field as "a.b") — and returns the member node. The
 *   node's span starts at "." and grows to the field's end.
 * - error recovery: "." present but the field arm missing ("a." at
 *   end of stream, "a. 5", "a. var") reports "missing member name"
 *   through parser_report, leaves the field slot empty, and still
 *   returns the node. The cursor is rewound to just after the "." —
 *   only the "." is consumed; any skipped whitespace and whatever
 *   follows are handed back to the caller. The postfix loop still
 *   makes progress because the "." itself is consumed.
 */

/** @brief Read the member arm at the parser's cursor (see the @ref
 *         file contract above).
 *  @return The owned member node on match, NULL otherwise. */
node_t *read_expr_member(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

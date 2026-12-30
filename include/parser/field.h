#ifndef _H_PARSER_FIELD_
#define _H_PARSER_FIELD_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif

/** @brief Child slot of the field node holding the field name
 *         identifier. */
#define FIELD_NAME 0

/** @brief Child slot of the field node holding the field type
 *         expression (a prefix-level expression). Stays clear of the
 *         FIELD_NAME slot. */
#define FIELD_TYPE 1

/**
 * @file field.h
 * @brief Struct/union member rule: name ":" type ";".
 *
 * A field is the member declaration of the C-subset aggregate forms:
 * name ":" type ";" — an identifier, a colon, a prefix-level type
 * expression, and a closing semicolon. The type is read with
 * read_expr_prefix so pointer-ish types ("*i32") work while binary
 * operators don't drag the scan past the member.
 *
 * Slot layout of the NODE_TYPE_FIELD node:
 * - FIELD_NAME (0): the field name identifier.
 * - FIELD_TYPE (1): the type expression.
 *
 * Contract:
 * - no match: the lookahead is not an identifier (including end of
 *   stream); returns NULL with the cursor untouched.
 * - match: consumes the name, ":", the type and ";". Whitespace is
 *   skipped around each token. The node's span starts at the name
 *   and ends at the ";".
 * - error recovery (colon missing): after the name the lookahead is
 *   not ":": reports "missing ':' for field declaration", rewinds to
 *   just after the name, keeps it attached, and still returns the
 *   node — the name already consumed guarantees progress.
 * - error recovery (type missing): the type read yields nothing
 *   ("a:" at end of stream): reports "missing type for field
 *   declaration", rewinds to just after the ":", and still returns
 *   the node.
 * - error recovery (terminator missing): after the type the
 *   lookahead is not ";" ("a: b }"): reports "missing ';' for field
 *   declaration", rewinds to just after the type, keeps it attached,
 *   and still returns the node — the aggregate rule's own closer
 *   check sees the terminator that this recovery left unconsumed.
 * - depth abort: bubbles up as NULL through READ_NODE_KEEP without a
 *   mid-state diagnostic; the partially built field node is released
 *   by the keep-guards.
 */

/** @brief Read the member field at the parser's cursor (see the
 *         @ref file contract above).
 *  @return The owned field node on match, NULL otherwise. */
node_t *read_field(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

#ifndef _H_PARSER_POINTER_
#define _H_PARSER_POINTER_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif
/** @brief Child slot of the pointer node holding the pointee type
 *         expression (a prefix-level expression, like a field's
 *         type). */
#define POINTER_TYPE 0

/**
 * @file pointer.h
 * @brief Pointer type rule: "*" type.
 *
 * Part of the C-language subset alignment: a pointer type is the
 * C-style "*" followed by the pointee type. In clux the prefix "*"
 * belongs to this rule alone — prefix dereference is the postfix
 * marker ".*", and the prefix table (+, -, ~, !, #sizeof, #alignof,
 * #typeof) has no "*" row — so the operand-position "*" is
 * unambiguous. The binary "*" never reaches here; the ladder reads
 * it only after a left operand.
 *
 * The type is read at the prefix level, like a field's type, and
 * chains back through postfix into read_expr_value — so the pointee
 * may itself be a pointer, array or aggregate: "**i32" nests
 * POINTER(POINTER(i32)), "*[3]i32" a pointer to an array.
 *
 * Slot layout of the NODE_TYPE_POINTER node:
 * - POINTER_TYPE (0): the pointee type expression.
 *
 * Contract:
 * - no match: the lookahead is not the "*" symbol (including end of
 *   stream); returns NULL with the cursor untouched.
 * - match: consumes "*" and the type. Whitespace is skipped between
 *   them. The node's span starts at "*" and ends at the type's end.
 * - error recovery (type missing): the type read yields nothing
 *   ("*" at end of stream): reports "missing type for pointer",
 *   rewinds to just after "*", and still returns the node — the "*"
 *   already consumed guarantees progress.
 * - depth abort: bubbles up as NULL through READ_NODE_KEEP without a
 *   mid-state diagnostic; the partially built pointer node is
 *   released by the keep-guard.
 */

/** @brief Read the pointer type at the parser's cursor (see the
 *         @ref file contract above).
 *  @return The owned pointer node on match, NULL otherwise. */
node_t *read_pointer(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

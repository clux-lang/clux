#ifndef _H_PARSER_CONST_
#define _H_PARSER_CONST_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif
/** @brief Child slot of the const node holding the qualified type
 *         expression (a prefix-level expression, like a field's
 *         type). */
#define CONST_TYPE 0

/**
 * @file const.h
 * @brief Type qualifier rule: "const" type.
 *
 * Part of the C-language subset alignment: "const" is the C type
 * qualifier prefixing the qualified type. The type is read at the
 * prefix level, like a field's type, and chains back through postfix
 * into read_expr_value — so the qualified type may be a pointer,
 * array, aggregate or another qualifier in source order: "const *i32"
 * is CONST(POINTER(i32)), "const const i32" nests, and
 * "x: const i32;" gives fields qualified types.
 *
 * Slot layout of the NODE_TYPE_CONST node:
 * - CONST_TYPE (0): the qualified type expression.
 *
 * Contract:
 * - no match: the lookahead is not the "const" keyword (including
 *   end of stream); returns NULL with the cursor untouched. The
 *   lexer only produces that keyword when "const" is registered in
 *   its keyword table — a rule that silently never matches usually
 *   means the keyword never got lexed as one.
 * - match: consumes "const" and the type. Whitespace is skipped
 *   between them. The node's span starts at the keyword and ends at
 *   the type's end.
 * - error recovery (type missing): the type read yields nothing
 *   ("const" at end of stream): reports "missing type for 'const'
 *   declaration", rewinds to just after the keyword, and still
 *   returns the node — the keyword already consumed guarantees
 *   progress.
 * - depth abort: bubbles up as NULL through READ_NODE_KEEP without a
 *   mid-state diagnostic; the partially built const node is released
 *   by the keep-guard.
 */

/** @brief Read the const-qualified type at the parser's cursor (see
 *         the @ref file contract above).
 *  @return The owned const node on match, NULL otherwise. */
node_t *read_const(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

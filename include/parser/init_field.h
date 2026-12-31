#ifndef _H_PARSER_INIT_FIELD_
#define _H_PARSER_INIT_FIELD_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif
/** @brief Child slot of the init-field node holding the field name
 *         identifier. */
#define INIT_FIELD_NAME 0

/** @brief Child slot of the init-field node holding the field's
 *         value expression. */
#define INIT_FIELD_VALUE 1

/**
 * @file init_field.h
 * @brief Named initializer field: "." name "=" expr.
 *
 * One element of an initializer list (see init_list.h): the C
 * designated-initializer shape. The value is a full read_expr — any
 * expression the value layer parses, including a nested initializer
 * list — read through READ_NODE_KEEP so the depth guard covers the
 * value subtree and an abort bubbles up instead of being mistaken
 * for a missing value.
 *
 * Slot layout of the NODE_TYPE_INIT_FIELD node:
 * - INIT_FIELD_NAME (0): the field name identifier.
 * - INIT_FIELD_VALUE (1): the value expression.
 *
 * Contract:
 * - no match: the lookahead is not "." (including end of stream);
 *   returns NULL with the cursor untouched.
 * - match: consumes ".", the name, "=" and reads the value through
 *   the guarded edge. The span runs from "." to the value's end.
 * - error recovery (name missing): after the "." the name read
 *   yields nothing: reports "unexpected token", rewinds to just
 *   after the "." and still returns the node — the consumed "."
 *   guarantees progress.
 * - error recovery ("=" missing): after the name the lookahead is
 *   not "=": reports "missing '='", rewinds to just after the name
 *   and still returns the node.
 * - error recovery (value missing): after the "=" the expression
 *   read yields nothing: reports "unexpected token", rewinds to
 *   just after the "=" and still returns the node.
 * - depth abort: bubbles up as NULL through READ_NODE_KEEP without
 *   a mid-state diagnostic; the partially built field node is
 *   released by the keep-guards.
 */

/** @brief Read the named initializer field at the parser's cursor
 *         (see the @ref file contract above).
 *  @return The owned init-field node on match, NULL otherwise. */
node_t *read_init_field(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

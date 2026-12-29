#ifndef _H_PARSER_EXPR_BINARY_
#define _H_PARSER_EXPR_BINARY_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif

#define EXPR_BINARY_LEFT 0
#define EXPR_BINARY_RIGHT 1

/** @file expr_binary.h
 * @brief The binary operator expression rules (precedence climb). */

/**
 * @brief Read a binary operator expression — the full precedence
 *        ladder, lowest binding first.
 *
 * The ladder climbs through per-level rule tables (assignment down
 * to multiplicative); each level parses its operands at the next
 * higher level and folds runs of its own operators per its
 * associativity: left-assoc levels loop (so `a * b * c` nests as
 * `(a * b) * c` without recursion per operand and without
 * expression length counting against the depth guard), while the
 * right-assoc assignment level recurses into itself for the right
 * operand (`a = b = c` nests as `a = (b = c)`, each hop one guarded
 * descent-tree edge). The operand level below the last table row
 * falls back to read_expr_prefix.
 *
 * An operator whose right operand fails to parse ends the run as a
 * mid-state: a "missing right expression for '...'" diagnostic is
 * reported and the incomplete node (left operand attached, right
 * slot NULL) is returned rather than bubbled — the parser already
 * advanced past the operator and the tree above can still fold the
 * fragment.
 *
 * @return Owned expression node, or NULL on no-match (cursor
 *         untouched) / depth abort (bubbles to the file level).
 */
node_t *read_expr_binary(allocator_t *allocator, parser_t *parser);
#ifdef __cplusplus
}
#endif
#endif

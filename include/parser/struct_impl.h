#ifndef _H_PARSER_STRUCT_IMPL_
#define _H_PARSER_STRUCT_IMPL_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif
/** @brief Child slot of the struct node holding its optional name
 *         identifier; left empty for an anonymous struct. */
#define STRUCT_IMPL_NAME 0

/** @brief Base child slot of the struct member list: field @p i
 *         lives in STRUCT_IMPL_FIELD0 + i. Must stay clear of the
 *         STRUCT_IMPL_NAME slot. */
#define STRUCT_IMPL_FIELD0 1

/**
 * @file struct_impl.h
 * @brief C-struct declaration rule: "struct" [name] "{" fields "}".
 *
 * The struct is the sibling of the cunion rule — the same shape and
 * contract with only the keyword and node type differing: "struct"
 * followed by an optional identifier (the struct's name; absent
 * means anonymous) and a braced body of fields (see field.h). Part
 * of the C-language subset alignment; richer forms (generics,
 * scope annotations, ...) are deferred to later iterations.
 *
 * Slot layout of the NODE_TYPE_STRUCT_IMPL node:
 * - STRUCT_IMPL_NAME (0): the optional name identifier ("struct {"
 *   leaves it empty).
 * - STRUCT_IMPL_FIELD0 + i: the i-th member field, in source order
 *   (the list grows on demand; an empty body "struct {}" leaves it
 *   empty).
 *
 * Contract:
 * - no match: the lookahead is not the "struct" keyword (including
 *   end of stream); returns NULL with the cursor untouched. The
 *   lexer only produces that keyword when "struct" is registered in
 *   its keyword table — a rule that silently never matches usually
 *   means the keyword never got lexed as one.
 * - match: consumes "struct", the optional name, "{" and "}".
 *   Whitespace is skipped around each token; the body is a
 *   brace-enclosed field list where each field is a full read_field
 *   (name ":" type ";"). The node's span starts at the keyword and
 *   ends at the closing "}".
 * - error recovery (brace missing): after the keyword and optional
 *   name the lookahead is not "{": reports "missing '{' for
 *   struct", rewinds to just after what it kept (the name when one
 *   was read, the keyword otherwise), and still returns the node —
 *   the keyword already consumed guarantees progress. The node's
 *   span covers the consumed part.
 * - error recovery (member missing): inside the body read_field
 *   yields nothing: reports "expected struct member", rewinds to
 *   just before the failed field, keeps the fields gathered so far,
 *   and still returns the node. A field that recovers internally
 *   (e.g. a missing ";") is kept as a member and the loop continues.
 * - depth abort: bubbles up as NULL through READ_NODE_KEEP without a
 *   mid-state diagnostic; the partially built struct node is
 *   released by the keep-guards.
 */

/** @brief Read the struct declaration at the parser's cursor (see
 *         the @ref file contract above).
 *  @return The owned struct node on match, NULL otherwise. */
node_t *read_struct_impl(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

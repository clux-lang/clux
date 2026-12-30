#ifndef _H_PARSER_CUNION_IMPL_
#define _H_PARSER_CUNION_IMPL_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif

/** @brief Child slot of the cunion node holding its optional name
 *         identifier; left empty for an anonymous cunion. */
#define CUNION_IMPL_NAME 0

/** @brief Base child slot of the cunion member list: field @p i
 *         lives in CUNION_IMPL_FIELD0 + i. Must stay clear of the
 *         CUNION_IMPL_NAME slot. */
#define CUNION_IMPL_FIELD0 1

/**
 * @file cunion_impl.h
 * @brief C-union declaration rule: "cunion" [name] "{" fields "}".
 *
 * Part of the C-language subset alignment: a cunion is the literal C
 * union form, an inline member list of typed fields. It parses as
 * "cunion" followed by an optional identifier (the union's name;
 * absent means anonymous) and a braced body of fields; richer forms
 * (generics, scope annotations, ...) are deferred to later
 * iterations.
 *
 * Slot layout of the NODE_TYPE_CUNION_IMPL node:
 * - CUNION_IMPL_NAME (0): the optional name identifier ("cunion {"
 *   leaves it empty).
 * - CUNION_IMPL_FIELD0 + i: the i-th member field, in source order
 *   (the list grows on demand; an empty body "cunion {}" leaves it
 *   empty).
 *
 * Contract:
 * - no match: the lookahead is not the "cunion" keyword (including
 *   end of stream); returns NULL with the cursor untouched.
 * - match: consumes "cunion", the optional name, "{" and "}".
 *   Whitespace is skipped around each token; the body is a
 *   brace-enclosed field list where each field is a full read_field
 *   (name ":" type ";"). The node's span starts at the keyword and
 *   ends at the closing "}".
 *   Note: the rule does NOT require any terminator after "}" — as an
 *   expr_value arm the surrounding expression grammar keeps parsing.
 * - error recovery (brace missing): after the keyword and optional
 *   name the lookahead is not "{" ("cunion", "cunion x" at end of
 *   stream, "cunion x y"): reports "missing '{' for cunion", rewinds
 *   to just after what it kept (the name when one was read, the
 *   keyword otherwise), and still returns the node — the keyword
 *   already consumed guarantees progress.
 * - error recovery (member missing): inside the body read_field
 *   yields nothing ("cunion { ; }", garbage at the member position):
 *   reports "expected cunion member", rewinds to just before the
 *   failed field, keeps the fields gathered so far, and still
 *   returns the node. A field that recovers internally (e.g. a
 *   missing ";") is kept as a member and the loop continues.
 * - depth abort: bubbles up as NULL through READ_NODE_KEEP without a
 *   mid-state diagnostic; the partially built cunion node is
 *   released by the keep-guards.
 */

/** @brief Read the cunion declaration at the parser's cursor (see
 *         the @ref file contract above).
 *  @return The owned cunion node on match, NULL otherwise. */
node_t *read_cunion_impl(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

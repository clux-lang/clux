#ifndef _H_PARSER_LITERAL_STRING_
#define _H_PARSER_LITERAL_STRING_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file literal_string.h
 * @brief Grammar rule: a string literal ("...", with escapes).
 *
 * Follows the same contract as the other rule readers:
 *
 * - **No match**: the upcoming token is not a STRING literal (or the
 *   stream is exhausted) — return NULL and leave the cursor put.
 * - **Match**: every body element is a plain code point or a
 *   well-formed escape (see parser/escape.h). An empty body is a
 *   valid empty string. Exactly one token is consumed and a
 *   NODE_TYPE_LITERAL_STRING node carrying the token span is
 *   returned.
 * - **Error**: the body holds a bad escape — unknown (`"\q"`), a hex
 *   escape with no digits or more than two, or an octal value above
 *   0xFF. One diagnostic with the exact reason is reported via
 *   parser_report(). Error recovery: the bad token is consumed and
 *   the NODE_TYPE_LITERAL_STRING node is returned anyway (its span
 *   still covers the literal), so callers keep parsing and later
 *   errors surface too; the top level skips semantic analysis
 *   whenever any diagnostic exists.
 *
 * The returned node is owned by the caller; release it with
 * delete_node().
 */

node_t *read_literal_string(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

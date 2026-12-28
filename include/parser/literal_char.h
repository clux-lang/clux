#ifndef _H_PARSER_LITERAL_CHARACTER_
#define _H_PARSER_LITERAL_CHARACTER_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file literal_char.h
 * @brief Grammar rule: a character literal ('c', '\n', ...).
 *
 * Follows the same three-state contract as the other rule readers,
 * plus an error state for tokens that lexed fine but describe an
 * invalid character:
 *
 * - **No match**: the upcoming token is not a CHARACTER literal (or
 *   the stream is exhausted) — return NULL and leave the cursor put.
 * - **Match**: the literal holds exactly one code point, or a
 *   backslash followed by one of the C simple escapes
 *   (`\' \" \? \\ \a \b \f \n \r \t \v`), a hex escape (`\x` plus one
 *   or two hex digits, e.g. `'\x41'`), or an octal escape (one to
 *   three octal digits, e.g. `'\0'`, `'\101'`; values above 0xFF are
 *   rejected). Exactly one token is consumed and a
 *   NODE_TYPE_LITERAL_CHAR node carrying the token span is returned.
 * - **Error**: the token is a CHARACTER literal whose content is
 *   invalid — empty (`''`), a multi-character body (`'ab'`), or an
 *   unknown escape (`'\q'`); a hex escape with no digits (`'\x'`) or
 *   more than two digits, and an octal escape above 0xFF, are also
 *   errors. One diagnostic with the exact reason is reported via
 *   parser_report() ("empty character literal", "too many characters
 *   in character literal", "invalid escape sequence", "missing hex
 *   digits", "hex escape out of range", or "octal escape out of
 *   range"). Error recovery: the bad token is consumed and the
 *   NODE_TYPE_LITERAL_CHAR node is returned anyway (its span still
 *   covers the literal), so callers keep parsing and later errors
 *   surface too; the top level skips semantic analysis whenever any
 *   diagnostic exists.
 *
 * The returned node is owned by the caller; release it with
 * delete_node().
 */

node_t *read_literal_char(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

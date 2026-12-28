#ifndef _H_PARSER_LEXER_
#define _H_PARSER_LEXER_
#include "core/allocator.h"
#include "core/position.h"
#include "core/vec.h"
#include "parser/token.h"
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file lexer.h
 * @brief Hand-written readers, one per token kind.
 *
 * Every `lexer_read_*` function follows the same contract:
 *
 * - **No match, no side effects**: when the upcoming input does not
 *   start a token of this kind, return NULL and leave `*position`
 *   (and @p diags) untouched.
 * - **Match**: consume the token, advance `*position` past it, and
 *   return a token whose [begin, end) location spans exactly the
 *   consumed bytes.
 * - **Lexical error**: append one `err_t *` to @p diags, advance
 *   `*position` to the farthest consumed byte, and return NULL.
 *   Recovery is the caller's business.
 *
 * @p filename, the source buffer, and @p diags are borrowed and must
 * outlive the call. @p position always points into the same
 * NUL-terminated UTF-8 buffer.
 */

/**
 * @brief Read a whitespace run (Unicode-aware via ICU).
 *
 * An illegal UTF-8 byte inside the run is a lexical error; an empty
 * run (next code point is not whitespace) returns NULL.
 */
token_t *lexer_read_whitespace(allocator_t *allocator,
                               position_t *position,
                               const char *filename,
                               vec_t *diags);

/**
 * @brief Read a `//` line comment up to (not including) the line
 *        terminator. Newline-less EOF ends the comment cleanly.
 */
token_t *lexer_read_comment(allocator_t *allocator,
                            position_t *position,
                            const char *filename,
                            vec_t *diags);

/**
 * @brief Read a slash-star block comment.
 *
 * The opening two bytes and the closing star-slash are consumed;
 * unterminated comments reaching EOF are a lexical error. `*` and
 * `/` inside the body are allowed.
 */
token_t *lexer_read_multiline_comment(allocator_t *allocator,
                                      position_t *position,
                                      const char *filename,
                                      vec_t *diags);

/**
 * @brief Read an identifier, keyword, or builtin: `[A-Za-z_$\u...]`
 *        start plus Unicode ID continuation parts (also `_`/`$`).
 *
 * Identifiers matching the keyword table are tagged
 * TOKEN_TYPE_KEYWORD instead of TOKEN_TYPE_IDENTIFIER. A leading `#`
 * marks a compiler builtin: the token is tagged TOKEN_TYPE_BUILTIN
 * and the keyword table is skipped. A `#` not followed by a valid
 * identifier start (including a lone `#` at EOF) is a lexical error
 * ("missing builtin name"), since the `#` already committed the
 * reader to a builtin.
 */
token_t *lexer_read_identifier(allocator_t *allocator,
                               position_t *position,
                               const char *filename,
                               vec_t *diags);

/**
 * @brief Read a `'.'` character literal; `\'` escapes any one code
 *        point. A literal newline or EOF before the closing quote is
 *        a lexical error.
 */
token_t *lexer_read_character(allocator_t *allocator,
                              position_t *position,
                              const char *filename,
                              vec_t *diags);

/**
 * @brief Read a `"..."` string literal; `\"` escapes any one code
 *        point. A literal newline or EOF before the closing quote is
 *        a lexical error.
 */
token_t *lexer_read_string(allocator_t *allocator,
                           position_t *position,
                           const char *filename,
                           vec_t *diags);

/**
 * @brief Read a decimal numeric literal: digits, optionally followed
 *        by a `.` + digits fraction and/or an `e`/`E` + digits
 *        exponent (no exponent sign, no leading dot).
 *
 * `1.` / `.5` / `1e` / `1e+2` shapes are lexical errors.
 */
token_t *lexer_read_numeric(allocator_t *allocator,
                            position_t *position,
                            const char *filename,
                            vec_t *diags);

/**
 * @brief Read an operator or punctuation symbol via longest-match
 *        against the symbol table (3-char assignments like `>>=`,
 *        then 2-char operators, then single chars).
 */
token_t *lexer_read_symbol(allocator_t *allocator,
                           position_t *position,
                           const char *filename,
                           vec_t *diags);

/**
 * @brief Tokenize from @p position through the end of the buffer
 *        (NUL terminator) into a token vector.
 *
 * Every reader is tried in a fixed order per iteration; whitespace
 * and comment tokens stay in the stream. Lexical errors do not stop
 * the loop: the failing reader's diagnostic lands in @p diags and
 * lexing resumes at the reader's recovery point. A code point no
 * reader claims pushes one "invalid or unexpected token" diagnostic
 * and is skipped.
 *
 * @return Owned vector of owned tokens: release each token with
 *         delete_token(), then the vector with delete_vec().
 */
vec_t *lexer_read_tokens(allocator_t *allocator,
                         position_t *position,
                         const char *filename,
                         vec_t *diags);
#ifdef __cplusplus
}
#endif
#endif

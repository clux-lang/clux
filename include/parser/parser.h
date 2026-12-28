#ifndef _H_PARSER_PARSER_
#define _H_PARSER_PARSER_
#include "core/allocator.h"
#include "core/error.h"
#include "core/vec.h"
#include "parser/lexer.h"
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file parser.h
 * @brief A cursor over a fully lexed token stream.
 *
 * Creating a parser lexes @p source once (all diagnostics land in the
 * parser's diag vector); the accessor below then walk the resulting
 * token vector. The cursor always satisfies
 * `position <= token_count`: advancing past the end clamps to the
 * end, and peeking past it yields NULL. Whitespace and comment
 * tokens stay in the stream, so callers are expected to skip them
 * explicitly (e.g. via parser_check()).
 *
 * @p filename and @p source are borrowed and must outlive the
 * parser; @p source must be non-NULL and NUL-terminated.
 */

typedef struct _parser_t parser_t;

/**
 * @brief Create a parser and lex @p source to completion.
 *
 * Lexical diagnostics are collected in the parser (see
 * parser_get_diags()); lexing errors never abort construction.
 *
 * @return Owned parser; release with delete_parser().
 */
parser_t *
create_parser(allocator_t *allocator, const char *filename, const char *source);

/**
 * @brief Release the parser and everything it owns (tokens and
 *        diagnostics). Idempotent, NULL-safe; clears @p *parser.
 */
void delete_parser(parser_t **parser);

/** @brief The lexed token vector (whitespace/comments included).
 *  @return Borrowed vector; valid until delete_parser(). */
const vec_t *parser_get_tokens(const parser_t *self);

/** @brief The source filename passed to create_parser(); borrowed. */
const char *parser_get_filename(const parser_t *self);

/** @brief The source buffer passed to create_parser(); borrowed. */
const char *parser_get_source(const parser_t *self);

/** @brief The cursor position, always in [0, token_count]. */
size_t parser_get_position(const parser_t *self);

/**
 * @brief Set the cursor position directly (e.g. to rewind a failed
 *        trial parse back to a saved parser_get_position() value).
 *
 * A @p position beyond token_count clamps to token_count. Moving
 * both directions is safe; the cursor never leaves
 * [0, token_count].
 */
void parser_set_position(parser_t *self, size_t position);

/**
 * @brief Advance the cursor by @p offset.
 *
 * The cursor clamps to token_count (the end position): an @p offset
 * that would run past the end — including a huge one that would
 * overflow a naive addition — lands exactly on the end. An @p offset
 * of zero is a no-op.
 */
void parser_next(parser_t *self, size_t offset);

/**
 * @brief The token @p offset slots ahead of the cursor.
 *
 * @return Borrowed token, or NULL when the slot lies past the end of
 *         the stream (an overflowed @p offset counts as past it).
 */
const token_t *parser_peek(const parser_t *self, size_t offset);

/**
 * @brief The diagnostics produced by lexing; empty when the source
 *        lexed cleanly.
 *
 * @return Borrowed vector of `err_t *`; valid until delete_parser().
 */
const vec_t *parser_get_diags(const parser_t *self);

/**
 * @brief Append @p err to the parser's diagnostics.
 *
 * The parser takes ownership of @p err (it is released by
 * delete_parser()); passing NULL is a no-op. Rule readers use this
 * to report tokens that lexed fine but are semantically invalid
 * (e.g. an empty character literal).
 */
void parser_report(parser_t *self, err_t *err);

/**
 * @brief Check the token @p offset slots ahead against an expected
 *        @p type and @p str.
 *
 * @return True only when the slot holds a token whose type is
 *         @p type and whose source text equals @p str (compared via
 *         location_is); false when the slot is past the end or
 *         either side mismatches.
 */
bool parser_check(const parser_t *self,
                  size_t offset,
                  token_type_t type,
                  const char *str);

/** @brief Advance the cursor past any run of whitespace and comment
 *         tokens (TOKEN_TYPE_WHITESPACE, TOKEN_TYPE_COMMENT,
 *         TOKEN_TYPE_MULTILINE_COMMENT).
 *
 * Stops at the first token of another kind or at the end of the
 * stream (the cursor may land exactly on token_count).
 */
void parser_skip_whitespace(parser_t *self);
#ifdef __cplusplus
}
#endif
#endif

#ifndef _H_PARSER_TOKEN_
#define _H_PARSER_TOKEN_
#include "core/allocator.h"
#include "core/location.h"
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file token.h
 * @brief The token value produced by the lexer readers.
 *
 * A token is an owned value holding its kind and its [begin, end)
 * source location; the source buffer itself is borrowed through the
 * location and must outlive the token.
 */

typedef enum _token_type_t {
  TOKEN_TYPE_IDENTIFIER,
  /** @brief A compiler builtin: an identifier with a leading '#'. */
  TOKEN_TYPE_BUILTIN,
  TOKEN_TYPE_NUMERIC,
  TOKEN_TYPE_STRING,
  TOKEN_TYPE_CHARACTER,
  TOKEN_TYPE_SYMBOL,
  TOKEN_TYPE_KEYWORD,
  TOKEN_TYPE_COMMENT,
  TOKEN_TYPE_MULTILINE_COMMENT,
  TOKEN_TYPE_WHITESPACE,
} token_type_t;

typedef struct _token_t token_t;

/** @brief Create a token; @p loc may be NULL for a zero location.
 *  @return Owned token; release with delete_token(). */
token_t *
create_token(allocator_t *allocator, token_type_t type, const location_t *loc);

/** @brief Release the token. Idempotent, NULL-safe; clears @p *token. */
void delete_token(token_t **token);

/** @brief The token's kind. */
token_type_t token_get_type(const token_t *token);

/** @brief The token's [begin, end) source location. */
const location_t *token_get_location(const token_t *token);

#ifdef __cplusplus
}
#endif
#endif

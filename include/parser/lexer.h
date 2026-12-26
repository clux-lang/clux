#ifndef _H_PARSER_LEXER_
#define _H_PARSER_LEXER_
#include "core/allocator.h"
#include "core/location.h"
#include "core/position.h"
#include "core/vec.h"
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef enum _token_type_t {
  TOKEN_TYPE_IDENTIFIER,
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
token_t *
create_token(allocator_t *allocator, token_type_t type, const location_t *loc);
void delete_token(token_t **token);
token_type_t token_get_type(const token_t *token);
const location_t *token_get_location(const token_t *token);
token_t *lexer_read_whitespace(allocator_t *allocator,
                               position_t *position,
                               const char *filename,
                               vec_t *diags);
token_t *lexer_read_comment(allocator_t *allocator,
                            position_t *position,
                            const char *filename,
                            vec_t *diags);
token_t *lexer_read_multiline_comment(allocator_t *allocator,
                                      position_t *position,
                                      const char *filename,
                                      vec_t *diags);
token_t *lexer_read_identifier(allocator_t *allocator,
                               position_t *position,
                               const char *filename,
                               vec_t *diags);
token_t *lexer_read_character(allocator_t *allocator,
                              position_t *position,
                              const char *filename,
                              vec_t *diags);
token_t *lexer_read_string(allocator_t *allocator,
                           position_t *position,
                           const char *filename,
                           vec_t *diags);
token_t *lexer_read_numeric(allocator_t *allocator,
                            position_t *position,
                            const char *filename,
                            vec_t *diags);
#ifdef __cplusplus
}
#endif
#endif
#include "core/location.h"
#include "parser/literal_identifier.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"

/* Builtin type names lex as KEYWORD tokens (the lexer's keyword
   table), not IDENTIFIER; the rule accepts them so a standalone type
   name parses as an identifier node. */
static char *internal_types[] = {
    "void",
    "bool",
    "str",
    "i8",
    "i16",
    "i32",
    "i64",
    "u8",
    "u16",
    "u32",
    "u64",
    "f32",
    "f64",
    NULL,
};

/** True when @p token's source text equals one of the @ref
 *  internal_types names (never NULL — callers pass a peeked token). */
static inline bool is_internal_type(const token_t *token) {
  const location_t *loc = token_get_location(token);
  for (size_t idx = 0; internal_types[idx] != NULL; idx++) {
    if (location_is(loc, internal_types[idx])) {
      return true;
    }
  }
  return false;
}

node_t *read_literal_identifier(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  const token_t *token = parser_peek(parser, 0);
  if (!token) {
    return NULL;
  }
  if (token_get_type(token) != TOKEN_TYPE_IDENTIFIER &&
      (token_get_type(token) != TOKEN_TYPE_KEYWORD ||
       !is_internal_type(token))) {
    return NULL;
  }
  const location_t *loc = token_get_location(token);
  node_t *node = create_node(allocator, NODE_TYPE_LITERAL_IDENTIFIER, loc);
  parser_next(parser, 1);
  return node;
}

#include "core/location.h"
#include "parser/literal_identifier.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"

node_t *read_literal_identifier(allocator_t *allocator, parser_t *parser) {
  const token_t *token = parser_peek(parser, 0);
  if (!token || token_get_type(token) != TOKEN_TYPE_IDENTIFIER) {
    return NULL;
  }
  const location_t *loc = token_get_location(token);
  node_t *node = create_node(allocator, NODE_TYPE_LITERAL_IDENTIFIER, loc);
  parser_next(parser, 1);
  return node;
}

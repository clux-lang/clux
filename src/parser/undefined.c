#include "parser/undefined.h"
#include "core/location.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"

node_t *read_undefined(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  const token_t *token = parser_peek(parser, 0);
  if (!token) {
    return NULL;
  }
  const location_t *loc = token_get_location(token);
  if (token_get_type(token) != TOKEN_TYPE_KEYWORD ||
      !location_is(loc, "undefined")) {
    return NULL;
  }
  parser_next(parser, 1);
  return create_node(allocator, NODE_TYPE_UNDEFINED, loc);
}

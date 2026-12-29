#include "parser/expr_neg.h"

node_t *read_expr_neg(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  const token_t *token = parser_peek(parser, 0);
  if (!token) {
    return NULL;
  }
  const location_t *loc = token_get_location(token);
  if (token_get_type(token) != TOKEN_TYPE_SYMBOL || !location_is(loc, "-")) {
    return NULL;
  }
  parser_next(parser, 1);
  node_t *node = create_node(allocator, NODE_TYPE_EXPR_NEG, loc);
  node_set_child(node, EXPR_NEG_VALUE, NULL);
  return node;
}

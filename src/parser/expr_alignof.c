#include "parser/expr_alignof.h"
#include "parser/node.h"
#include "parser/token.h"

node_t *read_expr_alignof(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  const token_t *token = parser_peek(parser, 0);
  if (!token) {
    return NULL;
  }
  const location_t *loc = token_get_location(token);
  if (token_get_type(token) != TOKEN_TYPE_BUILTIN ||
      !location_is(loc, "#alignof")) {
    return NULL;
  }
  parser_next(parser, 1);
  node_t *node = create_node(allocator, NODE_TYPE_EXPR_ALIGNOF, loc);
  node_set_child(node, EXPR_ALIGNOF_VALUE, NULL);
  return node;
}

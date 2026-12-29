#include "parser/expr_logical_and_assign.h"
#include "core/location.h"
#include "parser/expr_binary.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"

node_t *read_expr_logical_and_assign(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  const token_t *token = parser_peek(parser, 0);
  if (!token) {
    return NULL;
  }
  location_t loc = *token_get_location(token);
  if (token_get_type(token) == TOKEN_TYPE_SYMBOL && location_is(&loc, "&&=")) {
    parser_next(parser, 1);
    node_t *node =
        create_node(allocator, NODE_TYPE_EXPR_LOGICAL_AND_ASSIGN, &loc);
    node_set_child(node, EXPR_BINARY_LEFT, NULL);
    node_set_child(node, EXPR_BINARY_RIGHT, NULL);
    return node;
  }
  return NULL;
}

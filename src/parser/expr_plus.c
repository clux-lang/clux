#include "parser/expr_plus.h"
#include "core/location.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"

node_t *read_expr_plus(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  const token_t *token = parser_peek(parser, 0);
  if (!token) {
    return NULL;
  }
  const location_t *loc = token_get_location(token);
  if (token_get_type(token) != TOKEN_TYPE_SYMBOL || !location_is(loc, "+")) {
    return NULL;
  }
  /* Match-and-consume: the '+' token goes into the node and the
     value after it stays for the caller (the prefix rule) to slot
     into EXPR_PLUS_VALUE. */
  parser_next(parser, 1);
  node_t *node = create_node(allocator, NODE_TYPE_EXPR_PLUS, loc);
  node_set_child(node, EXPR_PLUS_VALUE, NULL);
  return node;
}

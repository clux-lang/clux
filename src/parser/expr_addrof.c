#include "parser/expr_addrof.h"
#include "core/location.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"

node_t *read_expr_addrof(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  const token_t *token = parser_peek(parser, 0);
  const token_t *next_token = parser_peek(parser, 1);
  if (!token || !next_token) {
    return NULL;
  }
  const location_t *loc = token_get_location(token);
  const location_t *next_loc = token_get_location(next_token);
  if (token_get_type(token) == TOKEN_TYPE_SYMBOL &&
      token_get_type(next_token) == TOKEN_TYPE_SYMBOL &&
      location_is(loc, ".") && location_is(next_loc, "&")) {
    parser_next(parser, 2);
    /* Span covers both tokens: from the '.' start to the '&' end. */
    location_t span = {
        .filename = loc->filename,
        .begin = loc->begin,
        .end = next_loc->end,
    };
    node_t *node = create_node(allocator, NODE_TYPE_EXPR_ADDROF, &span);
    node_set_child(node, EXPR_ADDROF_HOST, NULL);
    return node;
  }
  return NULL;
}

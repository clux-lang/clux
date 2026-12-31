#include "parser/expr_subscript.h"
#include "parser/expr.h"
#include "parser/parser.h"
#include "parser/token.h"
node_t *read_expr_subscript(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  const token_t *token = parser_peek(parser, 0);
  if (!token) {
    return NULL;
  }
  location_t loc = *token_get_location(token);
  if (token_get_type(token) != TOKEN_TYPE_SYMBOL || !location_is(&loc, "[")) {
    return NULL;
  }
  parser_next(parser, 1);
  node_t *node = create_node(allocator, NODE_TYPE_EXPR_SUBSCRIPT, &loc);
  node_set_child(node, EXPR_SUBSCRIPT_HOST, NULL);
  size_t pos = parser_get_position(parser);
  parser_skip_whitespace(parser);
  node_t *arg = READ_NODE_KEEP(read_expr, node);
  if (!arg) {
    parser_set_position(parser, pos);
    err_t *err =
        create_err(allocator, "error", &loc, "missing subscript expression");
    parser_report(parser, err);
    node_set_location(node, &loc);
    return node;
  }
  node_set_child(node, EXPR_SUBSCRIPT_ARG, arg);
  loc.end = node_get_location(arg)->end;
  pos = parser_get_position(parser);
  parser_skip_whitespace(parser);
  if (!parser_check(parser, 0, TOKEN_TYPE_SYMBOL, "]")) {
    parser_set_position(parser, pos);
    err_t *err = create_err(allocator, "error", &loc, "missing ']'");
    parser_report(parser, err);
    node_set_location(node, &loc);
    return node;
  }
  /* Consume the closer and finish the span on its end — the same
     closing pattern as the call rule: peeking after the consumption
     would already see past the "]" (or end of stream). */
  token = parser_peek(parser, 0);
  loc.end = token_get_location(token)->end;
  parser_next(parser, 1);
  node_set_location(node, &loc);
  return node;
}

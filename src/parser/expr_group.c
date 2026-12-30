#include "parser/expr_group.h"
#include "core/error.h"
#include "core/location.h"
#include "parser/expr.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"

node_t *read_expr_group(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  const token_t *token = parser_peek(parser, 0);
  if (!token) {
    return NULL;
  }
  location_t loc = *token_get_location(token);
  if (token_get_type(token) != TOKEN_TYPE_SYMBOL || !location_is(&loc, "(")) {
    return NULL;
  }
  parser_next(parser, 1);
  size_t pos = parser_get_position(parser);
  parser_skip_whitespace(parser);
  node_t *body = READ_NODE(read_expr);
  if (!body) {
    if (parser_is_aborted(parser)) {
      /* Depth abort: bubble without a mid-state diagnostic — the
         levels above release their partial trees on the way up. */
      return NULL;
    }
    parser_set_position(parser, pos);
    err_t *err =
        create_err(allocator, "error", &loc, "missing expression for group");
    parser_report(parser, err);
    node_t *node = create_node(allocator, NODE_TYPE_EXPR_GROUP, &loc);
    node_set_child(node, EXPR_GROUP_BODY, NULL);
    return node;
  }
  loc.end = node_get_location(body)->end;
  pos = parser_get_position(parser);
  parser_skip_whitespace(parser);
  token = parser_peek(parser, 0);
  if (!token || token_get_type(token) != TOKEN_TYPE_SYMBOL ||
      !location_is(token_get_location(token), ")")) {
    parser_set_position(parser, pos);
    err_t *err = create_err(allocator, "error", &loc, "missing ')' for group");
    parser_report(parser, err);
    node_t *node = create_node(allocator, NODE_TYPE_EXPR_GROUP, &loc);
    node_set_child(node, EXPR_GROUP_BODY, body);
    return node;
  }
  parser_next(parser, 1);
  loc.end = token_get_location(token)->end;
  node_t *node = create_node(allocator, NODE_TYPE_EXPR_GROUP, &loc);
  node_set_child(node, EXPR_GROUP_BODY, body);
  return node;
}

#include "parser/array.h"
#include "core/error.h"
#include "core/location.h"
#include "parser/expr.h"
#include "parser/expr_prefix.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"

node_t *read_array(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  if (!parser_check(parser, 0, TOKEN_TYPE_SYMBOL, "[")) {
    return NULL;
  }
  location_t loc = *token_get_location(parser_peek(parser, 0));
  node_t *node = create_node(allocator, NODE_TYPE_ARRAY, &loc);
  parser_next(parser, 1);
  size_t pos = parser_get_position(parser);
  parser_skip_whitespace(parser);
  node_t *len = READ_NODE_KEEP(read_expr, node);
  if (!len) {
    parser_set_position(parser, pos);
    err_t *err =
        create_err(allocator, "error", &loc, "missing length for array");
    parser_report(parser, err);
    node_set_location(node, &loc);
    return node;
  }
  node_set_child(node, ARRAY_LEN, len);
  loc.end = node_get_location(len)->end;
  pos = parser_get_position(parser);
  parser_skip_whitespace(parser);
  if (!parser_check(parser, 0, TOKEN_TYPE_SYMBOL, "]")) {
    parser_set_position(parser, pos);
    err_t *err = create_err(allocator, "error", &loc, "missing ']' for array");
    parser_report(parser, err);
    node_set_location(node, &loc);
    return node;
  }
  /* Consume the "]" and finish the span fragment on its end — peek 0
     is the closer itself right here; peeking past it would grab the
     next token's end (or dereference NULL at end of stream). */
  loc.end = token_get_location(parser_peek(parser, 0))->end;
  parser_next(parser, 1);
  pos = parser_get_position(parser);
  parser_skip_whitespace(parser);
  node_t *type = READ_NODE_KEEP(read_expr_prefix, node);
  if (!type) {
    parser_set_position(parser, pos);
    err_t *err = create_err(allocator, "error", &loc, "missing type for array");
    parser_report(parser, err);
    node_set_location(node, &loc);
    return node;
  }
  node_set_child(node, ARRAY_TYPE, type);
  loc.end = node_get_location(type)->end;
  node_set_location(node, &loc);
  return node;
}

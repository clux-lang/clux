#include "parser/init_field.h"
#include "core/error.h"
#include "core/location.h"
#include "parser/expr.h"
#include "parser/literal_identifier.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"

node_t *read_init_field(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  if (!parser_check(parser, 0, TOKEN_TYPE_SYMBOL, ".")) {
    return NULL;
  }
  location_t loc = *token_get_location(parser_peek(parser, 0));
  node_t *node = create_node(allocator, NODE_TYPE_INIT_FIELD, NULL);
  parser_next(parser, 1);
  size_t pos = parser_get_position(parser);
  parser_skip_whitespace(parser);
  node_t *name = READ_NODE_KEEP(read_literal_identifier, node);
  if (!name) {
    parser_set_position(parser, pos);
    err_t *err = create_err(allocator, "error", &loc, "unexpected token");
    parser_report(parser, err);
    node_set_location(node, &loc);
    return node;
  }
  node_set_child(node, INIT_FIELD_NAME, name);
  loc.end = node_get_location(name)->end;
  pos = parser_get_position(parser);
  parser_skip_whitespace(parser);
  if (!parser_check(parser, 0, TOKEN_TYPE_SYMBOL, "=")) {
    parser_set_position(parser, pos);
    err_t *err = create_err(allocator, "error", &loc, "missing '='");
    parser_report(parser, err);
    node_set_location(node, &loc);
    return node;
  }
  loc.end = token_get_location(parser_peek(parser, 0))->end;
  parser_next(parser, 1);
  pos = parser_get_position(parser);
  parser_skip_whitespace(parser);
  node_t *value = READ_NODE_KEEP(read_expr, node);
  if (!value) {
    parser_set_position(parser, pos);
    err_t *err = create_err(allocator, "error", &loc, "unexpected token");
    parser_report(parser, err);
    node_set_location(node, &loc);
    return node;
  }
  node_set_child(node, INIT_FIELD_VALUE, value);
  loc.end = node_get_location(value)->end;
  node_set_location(node, &loc);
  return node;
}

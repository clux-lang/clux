#include "parser/field.h"
#include "core/error.h"
#include "core/location.h"
#include "parser/expr_prefix.h"
#include "parser/literal_identifier.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"

node_t *read_field(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  node_t *name = READ_NODE(read_literal_identifier);
  if (!name) {
    return NULL;
  }
  location_t loc = *node_get_location(name);
  node_t *node = create_node(allocator, NODE_TYPE_FIELD, &loc);
  node_set_child(node, FIELD_NAME, name);
  size_t pos = parser_get_position(parser);
  parser_skip_whitespace(parser);
  if (!parser_check(parser, 0, TOKEN_TYPE_SYMBOL, ":")) {
    parser_set_position(parser, pos);
    err_t *err = create_err(
        allocator, "error", &loc, "missing ':' for field declaration");
    parser_report(parser, err);
    node_set_location(node, &loc);
    return node;
  }
  const token_t *token = parser_peek(parser, 0);
  loc.end = token_get_location(token)->end;
  parser_next(parser, 1);
  pos = parser_get_position(parser);
  parser_skip_whitespace(parser);
  node_t *type = READ_NODE_KEEP(read_expr_prefix, node);
  if (!type) {
    parser_set_position(parser, pos);
    err_t *err = create_err(
        allocator, "error", &loc, "missing type for field declaration");
    parser_report(parser, err);
    node_set_location(node, &loc);
    return node;
  }
  node_set_child(node, FIELD_TYPE, type);
  loc.end = node_get_location(type)->end;
  pos = parser_get_position(parser);
  parser_skip_whitespace(parser);
  if (!parser_check(parser, 0, TOKEN_TYPE_SYMBOL, ";")) {
    parser_set_position(parser, pos);
    err_t *err = create_err(
        allocator, "error", &loc, "missing ';' for field declaration");
    parser_report(parser, err);
    node_set_location(node, &loc);
    return node;
  }
  /* Consume the closer and finish the span on its end — the same
     closing pattern as the call and subscript rules: peeking after
     the consumption would already see past the ";" (or end of
     stream). */
  token = parser_peek(parser, 0);
  loc.end = token_get_location(token)->end;
  parser_next(parser, 1);
  node_set_location(node, &loc);
  return node;
}

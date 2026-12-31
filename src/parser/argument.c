#include "parser/argument.h"
#include "core/error.h"
#include "core/location.h"
#include "parser/expr_prefix.h"
#include "parser/literal_identifier.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"

node_t *read_argument(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  size_t pos = parser_get_position(parser);
  /* Zero-consume probe: read the identifier without consuming it,
     then demand the ":" — a named argument needs both, anything
     else is a no-match with the cursor untouched (the caller falls
     back to the anonymous-type arm). */
  node_t *name = READ_NODE(read_literal_identifier);
  if (!name) {
    return NULL;
  }
  parser_skip_whitespace(parser);
  if (!parser_check(parser, 0, TOKEN_TYPE_SYMBOL, ":")) {
    delete_node(&name);
    parser_set_position(parser, pos);
    return NULL;
  }
  location_t loc = *node_get_location(name);
  node_t *node = create_node(allocator, NODE_TYPE_ARGUMENT, &loc);
  node_set_child(node, ARGUMENT_NAME, name);
  pos = parser_get_position(parser);
  parser_skip_whitespace(parser);
  loc.end = token_get_location(parser_peek(parser, 0))->end;
  parser_next(parser, 1);
  pos = parser_get_position(parser);
  parser_skip_whitespace(parser);
  node_t *type = READ_NODE_KEEP(read_expr_prefix, node);
  if (!type) {
    parser_set_position(parser, pos);
    err_t *err =
        create_err(allocator, "error", &loc, "missing type for argument");
    parser_report(parser, err);
    node_set_location(node, &loc);
    return node;
  }
  loc.end = node_get_location(type)->end;
  node_set_child(node, ARGUMENT_TYPE, type);
  node_set_location(node, &loc);
  return node;
}

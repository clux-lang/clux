#include "parser/const.h"
#include "core/error.h"
#include "core/location.h"
#include "parser/expr_prefix.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"

node_t *read_const(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  if (!parser_check(parser, 0, TOKEN_TYPE_KEYWORD, "const")) {
    return NULL;
  }
  location_t loc = *token_get_location(parser_peek(parser, 0));
  node_t *node = create_node(allocator, NODE_TYPE_CONST, &loc);
  parser_next(parser, 1);
  size_t pos = parser_get_position(parser);
  parser_skip_whitespace(parser);
  node_t *type = READ_NODE_KEEP(read_expr_prefix, node);
  if (!type) {
    parser_set_position(parser, pos);
    err_t *err = create_err(
        allocator, "error", &loc, "missing type for 'const' declaration");
    parser_report(parser, err);
    node_set_location(node, &loc);
    return node;
  }
  node_set_child(node, CONST_TYPE, type);
  loc.end = node_get_location(type)->end;
  node_set_location(node, &loc);
  return node;
}

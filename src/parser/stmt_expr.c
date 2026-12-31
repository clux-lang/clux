#include "parser/stmt_expr.h"
#include "core/error.h"
#include "core/location.h"
#include "parser/expr.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"

node_t *read_stmt_expr(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  node_t *expr = READ_NODE(read_expr);
  if (!expr) {
    return NULL;
  }
  location_t loc = *node_get_location(expr);
  node_t *node = create_node(allocator, NODE_TYPE_STMT_EXPR, &loc);
  node_set_child(node, STMT_EXPR_EXPR, expr);
  size_t pos = parser_get_position(parser);
  parser_skip_whitespace(parser);
  if (!parser_check(parser, 0, TOKEN_TYPE_SYMBOL, ";")) {
    parser_set_position(parser, pos);
    err_t *err = create_err(allocator, "error", &loc, "missing ';'");
    parser_report(parser, err);
    node_set_location(node, &loc);
    return node;
  }
  loc.end = token_get_location(parser_peek(parser, 0))->end;
  parser_next(parser, 1);
  node_set_location(node, &loc);
  return node;
}

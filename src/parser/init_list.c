#include "parser/init_list.h"
#include "core/error.h"
#include "core/location.h"
#include "parser/expr.h"
#include "parser/expr_prefix.h"
#include "parser/init_field.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"

node_t *read_init_list(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  if (!parser_check(parser, 0, TOKEN_TYPE_SYMBOL, ".")) {
    return NULL;
  }
  location_t loc = *token_get_location(parser_peek(parser, 0));
  parser_next(parser, 1);
  node_t *node = create_node(allocator, NODE_TYPE_INIT_LIST, NULL);
  size_t pos = parser_get_position(parser);
  parser_skip_whitespace(parser);
  if (!parser_check(parser, 0, TOKEN_TYPE_SYMBOL, "{")) {
    node_t *type = READ_NODE_KEEP(read_expr_prefix, node);
    if (!type) {
      parser_set_position(parser, pos);
      err_t *err = create_err(allocator, "error", &loc, "missing '{'");
      parser_report(parser, err);
      node_set_location(node, &loc);
      return node;
    }
    loc.end = node_get_location(type)->end;
    node_set_child(node, INIT_LIST_TYPE, type);
    pos = parser_get_position(parser);
    parser_skip_whitespace(parser);
  } else {
    node_set_child(node, INIT_LIST_TYPE, NULL);
  }
  if (!parser_check(parser, 0, TOKEN_TYPE_SYMBOL, "{")) {
    parser_set_position(parser, pos);
    err_t *err = create_err(allocator, "error", &loc, "missing '{'");
    parser_report(parser, err);
    node_set_location(node, &loc);
    return node;
  }
  loc.end = token_get_location(parser_peek(parser, 0))->end;
  parser_next(parser, 1);
  pos = parser_get_position(parser);
  parser_skip_whitespace(parser);
  if (!parser_check(parser, 0, TOKEN_TYPE_SYMBOL, "}")) {
    size_t idx = 0;
    for (;;) {
      node_t *field = READ_NODE_KEEP(read_init_field, node);
      if (!field) {
        field = READ_NODE_KEEP(read_expr, node);
      }
      if (!field) {
        parser_set_position(parser, pos);
        err_t *err = create_err(allocator, "error", &loc, "unexpected token");
        parser_report(parser, err);
        node_set_location(node, &loc);
        return node;
      }
      loc.end = node_get_location(field)->end;
      node_set_child(node, INIT_LIST_FIELD0 + idx, field);
      idx++;
      pos = parser_get_position(parser);
      parser_skip_whitespace(parser);
      if (parser_check(parser, 0, TOKEN_TYPE_SYMBOL, ",")) {
        loc.end = token_get_location(parser_peek(parser, 0))->end;
        parser_next(parser, 1);
        pos = parser_get_position(parser);
        parser_skip_whitespace(parser);
        if (parser_check(parser, 0, TOKEN_TYPE_SYMBOL, "}")) {
          break;
        } else {
          continue;
        }
      } else if (parser_check(parser, 0, TOKEN_TYPE_SYMBOL, "}")) {
        break;
      } else {
        parser_set_position(parser, pos);
        err_t *err = create_err(allocator, "error", &loc, "missing '}'");
        parser_report(parser, err);
        node_set_location(node, &loc);
        return node;
      }
    }
  }
  loc.end = token_get_location(parser_peek(parser, 0))->end;
  parser_next(parser, 1);
  node_set_location(node, &loc);
  return node;
}

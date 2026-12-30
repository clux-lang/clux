#include "parser/cunion_impl.h"
#include "core/error.h"
#include "core/location.h"
#include "parser/field.h"
#include "parser/literal_identifier.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"

node_t *read_cunion_impl(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  if (!parser_check(parser, 0, TOKEN_TYPE_KEYWORD, "cunion")) {
    return NULL;
  }
  const token_t *token = parser_peek(parser, 0);
  location_t loc = *token_get_location(token);
  parser_next(parser, 1);
  size_t pos = parser_get_position(parser);
  parser_skip_whitespace(parser);
  node_t *node = create_node(allocator, NODE_TYPE_CUNION_IMPL, &loc);
  token = parser_peek(parser, 0);
  if (token && token_get_type(token) == TOKEN_TYPE_IDENTIFIER) {
    /* If the identifier read still yields nothing here, fall through
       to the "{" check below: with an IDENTIFIER lookahead the read
       only fails on a depth abort, and READ_NODE_KEEP has already
       returned from this rule in that case. */
    node_t *name = READ_NODE_KEEP(read_literal_identifier, node);
    if (name) {
      loc.end = node_get_location(name)->end;
      node_set_child(node, CUNION_IMPL_NAME, name);
      pos = parser_get_position(parser);
      parser_skip_whitespace(parser);
    }
  }
  if (!parser_check(parser, 0, TOKEN_TYPE_SYMBOL, "{")) {
    parser_set_position(parser, pos);
    err_t *err = create_err(allocator, "error", &loc, "missing '{' for cunion");
    parser_report(parser, err);
    node_set_location(node, &loc);
    return node;
  }
  /* Consume the "{" and finish the span fragment on its end — the
     same closing pattern as the field/call/subscript rules: pos must
     sit after the consumed token or the "}" probe below would stare
     at the "{" itself. */
  token = parser_peek(parser, 0);
  loc.end = token_get_location(token)->end;
  parser_next(parser, 1);
  pos = parser_get_position(parser);
  parser_skip_whitespace(parser);
  if (!parser_check(parser, 0, TOKEN_TYPE_SYMBOL, "}")) {
    size_t idx = 0;
    for (;;) {
      node_t *field = READ_NODE_KEEP(read_field, node);
      if (!field) {
        parser_set_position(parser, pos);
        err_t *err =
            create_err(allocator, "error", &loc, "expected cunion member");
        parser_report(parser, err);
        node_set_location(node, &loc);
        return node;
      }
      node_set_child(node, CUNION_IMPL_FIELD0 + idx, field);
      idx++;
      pos = parser_get_position(parser);
      parser_skip_whitespace(parser);
      if (parser_check(parser, 0, TOKEN_TYPE_SYMBOL, "}")) {
        break;
      }
    }
  }
  token = parser_peek(parser, 0);
  loc.end = token_get_location(token)->end;
  parser_next(parser, 1);
  node_set_location(node, &loc);
  return node;
}
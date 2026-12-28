#include "parser/expr_member.h"
#include "core/error.h"
#include "core/location.h"
#include "parser/literal_identifier.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"

node_t *read_expr_member(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  const token_t *token = parser_peek(parser, 0);
  if (!token) {
    return NULL;
  }
  location_t loc = *token_get_location(token);
  if (token_get_type(token) != TOKEN_TYPE_SYMBOL ||
      !location_is(&loc, ".")) {
    return NULL;
  }
  parser_next(parser, 1);
  /* Remember the cursor before the whitespace skip so the error
     branch can hand the skipped whitespace back. */
  size_t after_dot = parser_get_position(parser);
  parser_skip_whitespace(parser);
  node_t *node = create_node(allocator, NODE_TYPE_EXPR_MEMBER, &loc);
  node_set_child(node, NODE_EXPR_MEMBER_HOST, NULL);
  token = parser_peek(parser, 0);
  if (token && token_get_type(token) == TOKEN_TYPE_IDENTIFIER) {
    /* Call edge into the identifier rule: push the depth guard
       around it (see parser_push_stack). */
    location_t here = parser_point_here(parser);
    if (!parser_push_stack(parser, &here)) {
      return NULL;
    }
    node_t *field = read_literal_identifier(allocator, parser);
    parser_pop_stack(parser);
    if (parser_is_aborted(parser)) {
      return NULL;
    }
    node_set_child(node, NODE_EXPR_MEMBER_FIELD, field);
    loc.end = node_get_location(field)->end;
    node_set_location(node, &loc);
  } else {
    node_set_child(node, NODE_EXPR_MEMBER_FIELD, NULL);
    /* The field arm is missing after '.'. Conservative recovery:
       report the diagnostic and rewind the cursor to right after
       the '.' — the skipped whitespace is handed back, so only the
       '.' is consumed and what follows (" 5", " var") stays for the
       caller. The postfix loop still makes progress because the '.'
       itself is consumed. */
    parser_set_position(parser, after_dot);
    err_t *err = create_err(allocator, "error", &loc, "missing member name");
    parser_report(parser, err);
  }
  return node;
}

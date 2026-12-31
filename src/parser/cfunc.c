#include "parser/cfunc.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/argument.h"
#include "parser/expr_prefix.h"
#include "parser/literal_identifier.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/stmt_block.h"
#include "parser/token.h"
node_t *read_cfunc(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  if (!parser_check(parser, 0, TOKEN_TYPE_KEYWORD, "cfunc")) {
    return NULL;
  }
  const token_t *token = parser_peek(parser, 0);
  location_t loc = *token_get_location(token);
  node_t *node = create_node(allocator, NODE_TYPE_CFUNC_TYPE, &loc);
  parser_next(parser, 1);
  size_t pos = parser_get_position(parser);
  parser_skip_whitespace(parser);
  token = parser_peek(parser, 0);
  if (token && token_get_type(token) == TOKEN_TYPE_IDENTIFIER) {
    node_t *name = READ_NODE_KEEP(read_literal_identifier, node);
    loc.end = node_get_location(name)->end;
    node_set_child(node, CFUNC_NAME, name);
    pos = parser_get_position(parser);
    parser_skip_whitespace(parser);
  } else {
    node_set_child(node, CFUNC_NAME, NULL);
  }
  if (!parser_check(parser, 0, TOKEN_TYPE_SYMBOL, "(")) {
    parser_set_position(parser, pos);
    err_t *err = create_err(allocator, "error", &loc, "missing '('");
    parser_report(parser, err);
    node_set_location(node, &loc);
    return node;
  }
  parser_next(parser, 1);
  pos = parser_get_position(parser);
  parser_skip_whitespace(parser);
  if (!parser_check(parser, 0, TOKEN_TYPE_SYMBOL, ")")) {
    size_t idx = 0;
    for (;;) {
      node_t *arg = READ_NODE_KEEP(read_argument, node);
      if (!arg) {
        arg = READ_NODE_KEEP(read_expr_prefix, node);
      }
      if (!arg) {
        parser_set_position(parser, pos);
        err_t *err = create_err(allocator, "error", &loc, "missing ')'");
        parser_report(parser, err);
        node_set_location(node, &loc);
        return node;
      }
      loc.end = node_get_location(arg)->end;
      node_set_child(node, CFUNC_ARG0 + idx, arg);
      idx++;
      pos = parser_get_position(parser);
      parser_skip_whitespace(parser);
      if (parser_check(parser, 0, TOKEN_TYPE_SYMBOL, ")")) {
        break;
      }
      if (parser_check(parser, 0, TOKEN_TYPE_SYMBOL, ",")) {
        loc.end = token_get_location(parser_peek(parser, 0))->end;
        parser_next(parser, 1);
        pos = parser_get_position(parser);
        parser_skip_whitespace(parser);
      } else {
        parser_set_position(parser, pos);
        err_t *err = create_err(allocator, "error", &loc, "missing ')'");
        parser_report(parser, err);
        node_set_location(node, &loc);
        return node;
      }
    }
  }
  loc.end = token_get_location(parser_peek(parser, 0))->end;
  parser_next(parser, 1);
  pos = parser_get_position(parser);
  parser_skip_whitespace(parser);
  if (parser_check(parser, 0, TOKEN_TYPE_SYMBOL, "->")) {
    loc.end = token_get_location(parser_peek(parser, 0))->end;
    parser_next(parser, 1);
    pos = parser_get_position(parser);
    parser_skip_whitespace(parser);
    node_t *type = READ_NODE_KEEP(read_expr_prefix, node);
    if (!type) {
      parser_set_position(parser, pos);
      err_t *err =
          create_err(allocator,
                     "error",
                     &loc,
                     "missing return type for function type declaration");
      parser_report(parser, err);
      node_set_location(node, &loc);
      return node;
    }
    loc.end = node_get_location(type)->end;
    node_set_location(node, &loc);
    node_set_child(node, CFUNC_TYPE, type);
    const node_t *name = node_get_child(node, CFUNC_NAME);
    if (name) {
      err_t *err = create_err(allocator,
                              "error",
                              node_get_location(name),
                              "'name' is not allowed in 'cfunc' type");
      parser_report(parser, err);
      return node;
    }
    const vec_t *children = node_get_children(node);
    for (size_t idx = CFUNC_ARG0; idx < vec_get_size(children); idx++) {
      const node_t *arg = vec_get_const(children, idx);
      if (node_get_type(arg) == NODE_TYPE_ARGUMENT) {
        err_t *err = create_err(allocator,
                                "error",
                                node_get_location(arg),
                                "unexpected parameter definition");
        parser_report(parser, err);
        return node;
      }
    }
    return node;
  } else if (parser_check(parser, 0, TOKEN_TYPE_SYMBOL, ":")) {
    loc.end = token_get_location(parser_peek(parser, 0))->end;
    parser_next(parser, 1);
    pos = parser_get_position(parser);
    parser_skip_whitespace(parser);
    node_t *type = READ_NODE_KEEP(read_expr_prefix, node);
    if (!type) {
      parser_set_position(parser, pos);
      err_t *err = create_err(allocator,
                              "error",
                              &loc,
                              "missing return type for function declaration");
      parser_report(parser, err);
      node_set_location(node, &loc);
      return node;
    }
    loc.end = node_get_location(type)->end;
    node_set_child(node, CFUNC_TYPE, type);
    pos = parser_get_position(parser);
    parser_skip_whitespace(parser);
    if (parser_check(parser, 0, TOKEN_TYPE_SYMBOL, ";")) {
      /* Deliberately leave the ";" unconsumed: an expr-value rule
         never eats the statement terminator — the expression
         statement arm consumes it after this rule returns. */
      node_set_type(node, NODE_TYPE_CFUNC_DECLAR);
      node_set_location(node, &loc);
      const vec_t *children = node_get_children(node);
      for (size_t idx = CFUNC_ARG0; idx < vec_get_size(children); idx++) {
        const node_t *arg = vec_get_const(children, idx);
        if (node_get_type(arg) != NODE_TYPE_ARGUMENT) {
          err_t *err = create_err(allocator,
                                  "error",
                                  node_get_location(arg),
                                  "unexpected parameter definition");
          parser_report(parser, err);
          return node;
        }
      }
      return node;
    } else if (parser_check(parser, 0, TOKEN_TYPE_SYMBOL, "{")) {
      node_set_type(node, NODE_TYPE_CFUNC_IMPL);
      node_t *body = READ_NODE_KEEP(read_stmt_block, node);
      node_set_child(node, CFUNC_BODY, body);
      loc.end = node_get_location(body)->end;
      node_set_location(node, &loc);
      const vec_t *children = node_get_children(node);
      for (size_t idx = CFUNC_ARG0; idx < vec_get_size(children); idx++) {
        const node_t *arg = vec_get_const(children, idx);
        if (node_get_type(arg) != NODE_TYPE_ARGUMENT) {
          err_t *err = create_err(allocator,
                                  "error",
                                  node_get_location(arg),
                                  "unexpected parameter definition");
          parser_report(parser, err);
          return node;
        }
      }
      return node;
    } else {
      parser_set_position(parser, pos);
      err_t *err = create_err(allocator, "error", &loc, "missing '{'");
      parser_report(parser, err);
      node_set_location(node, &loc);
      return node;
    }
  } else {
    parser_set_position(parser, pos);
    err_t *err = create_err(allocator, "error", &loc, "missing ':'");
    parser_report(parser, err);
    node_set_location(node, &loc);
    return node;
  }
}

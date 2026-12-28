#include "parser/expr.h"
#include "core/error.h"
#include "parser/literal.h"
#include "parser/node.h"
#include "parser/none.h"
#include "parser/parser.h"
#include "parser/undefined.h"

node_t *read_expr_value(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  /* TODO: a group rule ("(" expr ")") will be tried here first — it
     needs a prefix check on the opening parenthesis — before falling
     back to the literal rule. It waits until the expression tree is
     complete, since the group rule recurses into it. */
  node_t *node = read_undefined(allocator, parser);
  /* Callee abort check: bubble silently — no node, no diagnostics
     (see parser_is_aborted for the protocol). */
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  if (node) {
    /* "undefined" only belongs to a var statement's initializer
       clause, never the generic value path — report it. Error
       recovery: the node is still returned so parsing continues;
       the top level skips semantic analysis whenever any diagnostic
       exists. */
    err_t *err = create_err(allocator,
                            "error",
                            node_get_location(node),
                            "undefined value outside a var initializer");
    parser_report(parser, err);
    return node;
  }
  node = read_none(allocator, parser);
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  if (node) {
    /* Like "undefined", "#none" has one legal home — an optional
       assignment — and is an error on the generic value path. Error
       recovery: report, still return the node so parsing continues;
       the top level skips semantic analysis whenever any diagnostic
       exists. */
    err_t *err = create_err(allocator,
                            "error",
                            node_get_location(node),
                            "none value outside an optional assignment");
    parser_report(parser, err);
    return node;
  }
  node = read_literal(allocator, parser);
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  return node;
}

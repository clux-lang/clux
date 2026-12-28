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
  /* Every read-to-read call is one C stack frame, so each call edge
     pushes the depth guard — the guard covers the whole descent
     tree, not just recursion cycles. The push also screens the
     already-aborted case, and the post-call pop pairs with it on
     this single exit path. */
  location_t here = parser_point_here(parser);
  if (!parser_push_stack(parser, &here)) {
    return NULL;
  }
  node_t *node = read_undefined(allocator, parser);
  parser_pop_stack(parser);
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
  here = parser_point_here(parser);
  if (!parser_push_stack(parser, &here)) {
    return NULL;
  }
  node = read_none(allocator, parser);
  parser_pop_stack(parser);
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
  here = parser_point_here(parser);
  if (!parser_push_stack(parser, &here)) {
    return NULL;
  }
  node = read_literal(allocator, parser);
  parser_pop_stack(parser);
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  return node;
}

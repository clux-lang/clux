#include "parser/expr.h"
#include "core/error.h"
#include "parser/array.h"
#include "parser/cfunc.h"
#include "parser/const.h"
#include "parser/cunion.h"
#include "parser/expr_group.h"
#include "parser/init_list.h"
#include "parser/literal.h"
#include "parser/node.h"
#include "parser/none.h"
#include "parser/parser.h"
#include "parser/pointer.h"
#include "parser/struct.h"
#include "parser/undefined.h"
#include "parser/volatile.h"

node_t *read_expr_value(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  /* TODO: a group rule ("(" expr ")") will be tried here first — it
     needs a prefix check on the opening parenthesis — before falling
     back to the literal rule. It waits until the expression tree is
     complete, since the group rule recurses into it. */
  /* Every read-to-read call is one C stack frame, so each call edge
     pushes the depth guard via READ_NODE — the guard covers the
     whole descent tree, not just recursion cycles. */
  node_t *node = READ_NODE(read_undefined);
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
  node = READ_NODE(read_none);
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
  node = READ_NODE(read_expr_group);
  if (!node) {
    node = READ_NODE(read_cunion);
    if (node && node_get_type(node) == NODE_TYPE_CUNION_DECLAR) {
      /* The unified cunion rule yields IMPL and DECLAR, but only IMPL
         is legal on the generic value path — a DECLAR form
         ("cunion name;") is a statement. Error recovery: the node is
         still returned so parsing continues; the top level skips
         semantic analysis whenever any diagnostic exists. */
      err_t *err =
          create_err(allocator,
                     "error",
                     node_get_location(node),
                     "'cunion' declaration is not allowed in an expression");
      parser_report(parser, err);
      return node;
    }
  }
  if (!node) {
    node = READ_NODE(read_struct);
    if (node && node_get_type(node) == NODE_TYPE_STRUCT_DECLAR) {
      /* Like the cunion arm above: only the implementation is a
         value; a declaration ("struct name;") is a statement. Error
         recovery: report, still return the node so parsing
         continues. */
      err_t *err =
          create_err(allocator,
                     "error",
                     node_get_location(node),
                     "'struct' declaration is not allowed in an expression");
      parser_report(parser, err);
      return node;
    }
  }
  if (!node) {
    node = READ_NODE(read_init_list);
  }
  if (!node) {
    node = READ_NODE(read_array);
  }
  if (!node) {
    node = READ_NODE(read_pointer);
  }
  if (!node) {
    node = READ_NODE(read_const);
  }
  if (!node) {
    node = READ_NODE(read_volatile);
  }
  if (!node) {
    node = READ_NODE(read_cfunc);
    if (node && node_get_type(node) == NODE_TYPE_CFUNC_DECLAR) {
      /* The unified cfunc rule yields TYPE, DECLAR, and IMPL, but only
         TYPE and IMPL are legal on the generic value path — a DECLAR
         form ("cfunc name(...): type;") is a statement. Error
         recovery: the node is still returned so parsing continues; the
         top level skips semantic analysis whenever any diagnostic
         exists. */
      err_t *err =
          create_err(allocator,
                     "error",
                     node_get_location(node),
                     "'cfunc' declaration is not allowed in an expression");
      parser_report(parser, err);
      return node;
    }
  }
  if (!node) {
    node = READ_NODE(read_literal);
  }
  return node;
}

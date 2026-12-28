#include "parser/expr.h"
#include "core/error.h"
#include "parser/literal.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/undefined.h"

node_t *read_expr_value(allocator_t *allocator, parser_t *parser) {
  /* TODO: a group rule ("(" expr ")") will be tried here first — it
     needs a prefix check on the opening parenthesis — before falling
     back to the literal rule. It waits until the expression tree is
     complete, since the group rule recurses into it. */
  node_t *node = read_undefined(allocator, parser);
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
  return read_literal(allocator, parser);
}

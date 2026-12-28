#include "parser/expr.h"
#include "parser/literal.h"
#include "parser/node.h"
#include "parser/parser.h"

node_t *read_expr_value(allocator_t *allocator, parser_t *parser) {
  /* TODO: a group rule ("(" expr ")") will be tried here first — it
     needs a prefix check on the opening parenthesis — before falling
     back to the literal rule. It waits until the expression tree is
     complete, since the group rule recurses into it. */
  return read_literal(allocator, parser);
}

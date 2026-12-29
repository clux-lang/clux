#include "parser/expr_postfix.h"
#include "core/location.h"
#include "parser/expr.h"
#include "parser/expr_member.h"
#include "parser/node.h"
#include "parser/parser.h"

node_t *read_expr_postfix(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  /* Each read-to-read call edge is one C stack frame: READ_NODE
     pushes the depth guard around it — the guard covers the whole
     descent tree, not just recursion cycles. */
  node_t *node = READ_NODE(read_expr_value);
  if (!node) {
    return NULL;
  }
  /* Greedy postfix chain: each round trials the next postfix rule.
     TODO: more postfix forms join this trial loop — subscript
     ([value]), slice ([start:end]), call ((args)). */
  for (;;) {
    /* Trial guard: skip inter-postfix whitespace, remembering the
       pre-trial cursor. */
    size_t probe = parser_get_position(parser);
    parser_skip_whitespace(parser);
    /* The member trial is a call edge too: READ_NODE_KEEP guards it
       per round and releases the chain so far on abort; the
       iterative chain never accumulates depth, matching the C
       stack (one frame per active call, not one per round). */
    node_t *postfix = READ_NODE_KEEP(read_expr_member, node);
    if (!postfix) {
      /* Trial failed: rewind the skipped whitespace so only the
         operand is consumed — in "a +b" the caller gets back a
         cursor right after "a", with the space and '+' untouched. */
      parser_set_position(parser, probe);
      break;
    }
    /* Trial succeeded: extend the postfix node's span back to the
       host's start and attach the host. */
    location_t loc = *node_get_location(postfix);
    loc.begin = node_get_location(node)->begin;
    node_set_location(postfix, &loc);
    if (node_get_type(postfix) == NODE_TYPE_EXPR_MEMBER) {
      node_set_child(postfix, NODE_EXPR_MEMBER_HOST, node);
    }
    node = postfix;
  }
  return node;
}

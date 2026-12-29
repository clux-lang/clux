#include "parser/expr_prefix.h"
#include "core/error.h"
#include "core/location.h"
#include "parser/expr_plus.h"
#include "parser/expr_postfix.h"
#include "parser/node.h"
#include "parser/parser.h"

/* Extend every PLUS level's span down the chain to @p end: each
   PLUS spans from its '+' to the end of what it prefixes, so all
   levels share the value's end. The walk is iterative on purpose —
   the prefix chain's length stays out of the C stack (the depth
   guard does not count it, so neither may the fix-up). */
static void extend_node_location(node_t *node, const position_t *end) {
  while (node != NULL && node_get_type(node) == NODE_TYPE_EXPR_PLUS) {
    location_t loc = *node_get_location(node);
    loc.end = *end;
    node_set_location(node, &loc);
    /* Construction-time span fix-up on a node this rule owns and is
       still building: dropping node_get_child's const is safe. */
    node = (node_t *)node_get_child(node, EXPR_PLUS_VALUE);
  }
}

node_t *read_expr_prefix(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  node_t *node = NULL;
  node_t *last = NULL;
  for (;;) {
    /* Trial guard: skip inter-prefix whitespace, remembering the
       pre-trial cursor. */
    size_t pos = parser_get_position(parser);
    parser_skip_whitespace(parser);
    /* TODO: more prefix rules (neg, not, logical not, sizeof,
       alignof, typeof) join here as trial reads before the value. */
    node_t *prefix = READ_NODE(read_expr_plus);
    if (!prefix) {
      /* Trial failed: rewind the skipped whitespace so the operand
         (or nothing at all) is what the value read sees. */
      parser_set_position(parser, pos);
      break;
    }
    if (last) {
      if (node_get_type(last) == NODE_TYPE_EXPR_PLUS) {
        node_set_child(last, EXPR_PLUS_VALUE, prefix);
      }
      /* Future prefix kinds chain via their own operand slot. */
    } else {
      node = prefix;
    }
    last = prefix;
  }
  size_t pos = parser_get_position(parser);
  parser_skip_whitespace(parser);
  node_t *value = READ_NODE(read_expr_postfix);
  if (!value) {
    parser_set_position(parser, pos);
    if (node) {
      /* Prefix chain without an operand: intermediate state — the
         chain is consumed, one diagnostic reports the missing
         value, and the node is still returned so parsing keeps
         stepping; the top level skips semantic analysis whenever
         any diagnostic exists. */
      location_t loc = {
          .filename = parser_get_filename(parser),
          .begin = node_get_location(node)->begin,
          .end = node_get_location(last)->end,
      };
      const char *name =
          node_get_type(last) == NODE_TYPE_EXPR_PLUS ? "+" : "<unknown>";
      err_t *err =
          create_err(allocator, "error", &loc, "missing value for '%s'", name);
      parser_report(parser, err);
    }
    return node;
  }
  if (!node) {
    /* Bare operand, no prefix seen: pass it through untouched. */
    return value;
  }
  if (node_get_type(last) == NODE_TYPE_EXPR_PLUS) {
    node_set_child(last, EXPR_PLUS_VALUE, value);
  }
  extend_node_location(node, &node_get_location(value)->end);
  return node;
}

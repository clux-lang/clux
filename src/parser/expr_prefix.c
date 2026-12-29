#include "parser/expr_prefix.h"
#include "core/error.h"
#include "core/location.h"
#include "parser/expr_neg.h"
#include "parser/expr_plus.h"
#include "parser/expr_postfix.h"
#include "parser/node.h"
#include "parser/parser.h"

/* Chain the operand into the prefix node's kind-specific slot. */
static void attach_operand(node_t *prefix, node_t *operand) {
  switch (node_get_type(prefix)) {
  case NODE_TYPE_EXPR_PLUS:
    node_set_child(prefix, EXPR_PLUS_VALUE, operand);
    break;
  case NODE_TYPE_EXPR_NEG:
    node_set_child(prefix, EXPR_NEG_VALUE, operand);
    break;
  default:
    break;
  }
}

/* The prefix node's operand slot content (NULL for non-prefix
   kinds). Construction-time navigation on a node this rule owns:
   dropping node_get_child's const is safe. */
static node_t *operand_of(const node_t *prefix) {
  switch (node_get_type(prefix)) {
  case NODE_TYPE_EXPR_PLUS:
    return (node_t *)node_get_child(prefix, EXPR_PLUS_VALUE);
  case NODE_TYPE_EXPR_NEG:
    return (node_t *)node_get_child(prefix, EXPR_NEG_VALUE);
  default:
    return NULL;
  }
}

/* The operator's source text, for "missing value" diagnostics. */
static const char *name_of(const node_t *prefix) {
  switch (node_get_type(prefix)) {
  case NODE_TYPE_EXPR_PLUS:
    return "+";
  case NODE_TYPE_EXPR_NEG:
    return "-";
  default:
    return "<unknown>";
  }
}

/* Extend every prefix level's span down the chain to @p end: each
   operator spans from its token to the end of what it prefixes, so
   all levels share the operand's end. The walk is iterative on
   purpose — the prefix chain's length stays out of the C stack
   (the depth guard does not count it, so neither may the fix-up). */
static void extend_node_location(node_t *node, const position_t *end) {
  while (node != NULL && (node_get_type(node) == NODE_TYPE_EXPR_PLUS ||
                          node_get_type(node) == NODE_TYPE_EXPR_NEG)) {
    location_t loc = *node_get_location(node);
    loc.end = *end;
    node_set_location(node, &loc);
    /* operand_of's switch keeps the walk on prefix kinds; the
       attached value (never NULL on this path) ends it. */
    node = operand_of(node);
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
    /* TODO: more prefix rules (not, logical not, sizeof, alignof,
       typeof) join here as trial reads before the value. */
    node_t *prefix = READ_NODE(read_expr_plus);
    if (!prefix) {
      /* Failed trials never consume, so the neg read starts from
         the same cursor. */
      prefix = READ_NODE(read_expr_neg);
    }
    if (!prefix) {
      /* Trial failed: rewind the skipped whitespace so the operand
         (or nothing at all) is what the value read sees. */
      parser_set_position(parser, pos);
      break;
    }
    if (last) {
      attach_operand(last, prefix);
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
      err_t *err = create_err(
          allocator, "error", &loc, "missing value for '%s'", name_of(last));
      parser_report(parser, err);
    }
    return node;
  }
  if (!node) {
    /* Bare operand, no prefix seen: pass it through untouched. */
    return value;
  }
  attach_operand(last, value);
  extend_node_location(node, &node_get_location(value)->end);
  return node;
}

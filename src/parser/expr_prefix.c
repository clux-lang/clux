#include "parser/expr_prefix.h"
#include "core/error.h"
#include "core/location.h"
#include "parser/expr_alignof.h"
#include "parser/expr_logical_not.h"
#include "parser/expr_neg.h"
#include "parser/expr_not.h"
#include "parser/expr_plus.h"
#include "parser/expr_postfix.h"
#include "parser/expr_sizeof.h"
#include "parser/expr_typeof.h"
#include "parser/node.h"
#include "parser/parser.h"

/* One row per prefix kind: how to read it, and how a parsed node
   of that kind is wired (its operand slot and its operator's source
   text). Adding a prefix kind is one row here — the trial loop, the
   operand chaining, the chain walk, and the "missing value" name
   all go through this table. Order matters for the trials only in
   readability: the kinds' token sets are disjoint. */
typedef struct {
  node_t *(*reader)(allocator_t *, parser_t *);
  node_type_t type;
  size_t slot;
  const char *name;
} prefix_kind_t;

static const prefix_kind_t kPrefixKinds[] = {
    {read_expr_plus, NODE_TYPE_EXPR_PLUS, EXPR_PLUS_VALUE, "+"},
    {read_expr_neg, NODE_TYPE_EXPR_NEG, EXPR_NEG_VALUE, "-"},
    {read_expr_not, NODE_TYPE_EXPR_NOT, EXPR_NOT_VALUE, "~"},
    {read_expr_logical_not, NODE_TYPE_EXPR_LOGICAL_NOT,
     EXPR_LOGICAL_NOT_VALUE, "!"},
    {read_expr_sizeof, NODE_TYPE_EXPR_SIZEOF, EXPR_SIZEOF_VALUE, "#sizeof"},
    {read_expr_alignof, NODE_TYPE_EXPR_ALIGNOF, EXPR_ALIGNOF_VALUE,
     "#alignof"},
    {read_expr_typeof, NODE_TYPE_EXPR_TYPEOF, EXPR_TYPEOF_VALUE, "#typeof"},
};

#define PREFIX_KIND_COUNT (sizeof(kPrefixKinds) / sizeof(kPrefixKinds[0]))

/* The table row for a node's kind, or NULL when the node is not a
   prefix node (e.g. the operand itself). */
static const prefix_kind_t *kind_of(const node_t *node) {
  for (size_t idx = 0; idx < PREFIX_KIND_COUNT; idx++) {
    if (node_get_type(node) == kPrefixKinds[idx].type) {
      return &kPrefixKinds[idx];
    }
  }
  return NULL;
}

/* Chain the operand into the prefix node's kind-specific slot. */
static void attach_operand(node_t *prefix, node_t *operand) {
  const prefix_kind_t *kind = kind_of(prefix);
  if (kind) {
    node_set_child(prefix, kind->slot, operand);
  }
}

/* The prefix node's operand slot content (NULL for non-prefix
   kinds). Construction-time navigation on a node this rule owns:
   dropping node_get_child's const is safe. */
static node_t *operand_of(const node_t *prefix) {
  const prefix_kind_t *kind = kind_of(prefix);
  if (!kind) {
    return NULL;
  }
  return (node_t *)node_get_child(prefix, kind->slot);
}

/* Extend every prefix level's span down the chain to @p end: each
   operator spans from its token to the end of what it prefixes, so
   all levels share the operand's end. The walk is iterative on
   purpose — the prefix chain's length stays out of the C stack
   (the depth guard does not count it, so neither may the fix-up). */
static void extend_node_location(node_t *node, const position_t *end) {
  while (kind_of(node)) {
    location_t loc = *node_get_location(node);
    loc.end = *end;
    node_set_location(node, &loc);
    /* The attached value (never NULL on this path) is not a prefix
       kind and ends the walk. */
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
    node_t *prefix = NULL;
    for (size_t idx = 0; idx < PREFIX_KIND_COUNT && !prefix; idx++) {
      /* Failed trials never consume, so every kind can share the
         same probe; READ_NODE_KEEP guards each call edge and
         releases the partial chain below on abort. */
      prefix = READ_NODE_KEEP(kPrefixKinds[idx].reader, node);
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
  node_t *value = READ_NODE_KEEP(read_expr_postfix, node);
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
      const prefix_kind_t *kind = kind_of(last);
      const char *name = kind ? kind->name : "<unknown>";
      err_t *err = create_err(
          allocator, "error", &loc, "missing value for '%s'", name);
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

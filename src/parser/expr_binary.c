#include "parser/expr_binary.h"
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "parser/expr_mul.h"
#include "parser/expr_prefix.h"
#include "parser/node.h"
#include "parser/parser.h"

/* One level entry per precedence level, lowest first. Level idx is
 * matched by levels[idx].ops (its operators) and its operands are
 * parsed at level idx + 1; the sentinel entry past the last operator
 * level holds a NULL ops table and read_expr_binary_index falls back
 * to read_expr_prefix for it. Extend by adding readers to a level's
 * ops table (one reader function per operator) — no new climb
 * plumbing needed. */

/** @brief How a run of one level's operators folds. */
typedef enum {
  BINARY_ASSOC_LEFT,  /**< a op b op c folds as (a op b) op c — looped. */
  BINARY_ASSOC_RIGHT, /**< a op b op c folds as a op (b op c) — recursed. */
} binary_assoc_t;

/** @brief One precedence level: its operator readers and folding
 *         direction. */
typedef struct {
  reader_fn_t *ops;      /**< Operator readers, NULL-terminated. */
  binary_assoc_t assoc;  /**< Folding direction of operator runs. */
} binary_level_t;

static reader_fn_t mul_div_mod[] = {read_expr_mul, NULL};
static reader_fn_t add_sub[] = {NULL};
static reader_fn_t shl_shr[] = {NULL};
static reader_fn_t lt_le_gt_ge[] = {NULL};
static reader_fn_t eq_ne[] = {NULL};
static reader_fn_t and[] = {NULL};
static reader_fn_t xor[] = {NULL};
static reader_fn_t or[] = {NULL};
static reader_fn_t logical_and[] = {NULL};
static reader_fn_t logical_or[] = {NULL};
static reader_fn_t assign[] = {NULL};

static binary_level_t levels[] = {
    {assign, BINARY_ASSOC_RIGHT},
    {logical_or, BINARY_ASSOC_LEFT},
    {logical_and, BINARY_ASSOC_LEFT},
    {or, BINARY_ASSOC_LEFT},
    {xor, BINARY_ASSOC_LEFT},
    {and, BINARY_ASSOC_LEFT},
    {eq_ne, BINARY_ASSOC_LEFT},
    {lt_le_gt_ge, BINARY_ASSOC_LEFT},
    {shl_shr, BINARY_ASSOC_LEFT},
    {add_sub, BINARY_ASSOC_LEFT},
    {mul_div_mod, BINARY_ASSOC_LEFT},
    /* The operand level below the ladder; eval_readers falls back
     * to read_expr_prefix for a NULL ops table. */
    {NULL, BINARY_ASSOC_LEFT},
};

/** @brief Try each reader of one precedence level's operator table
 *         in order.
 *
 * @param ops  The level's operator table; never NULL (the sentinel
 *             operand level never reaches here — its readers are
 *             handled by read_expr_binary_index's prefix fallback).
 * @return The first matching reader's owned node, or NULL when none
 *         matched; READ_NODE bubbles a depth abort out as NULL too.
 */
static node_t *
eval_readers(allocator_t *allocator, parser_t *parser, reader_fn_t *ops) {
  node_t *node = NULL;
  for (size_t idx = 0; ops[idx] != NULL; idx++) {
    node = READ_NODE(ops[idx]);
    if (node) {
      break;
    }
  }
  return node;
}

/** @brief The source text of @p node's operator, for diagnostics. */
static const char *binary_op_name(const node_t *node) {
  /* TODO: drive from a node_type -> name table once more operator
   * readers land; one hardcoded case does not scale past the first. */
  if (node_get_type(node) == NODE_TYPE_EXPR_MUL) {
    return "*";
  }
  return "<unknown>";
}

/** @brief Parse one precedence level: an operand (level + 1), then
 *         this level's operators folded per the level's assoc.
 *
 * Left-assoc levels loop over runs of their operators folding left
 * to right: `a * b * c` nests as `(a * b) * c` without recursion per
 * operand. Right-assoc levels (assignment) read one operator and
 * recurse into the same level for the right operand, so `a = b = c`
 * nests as `a = (b = c)`.
 *
 * An operator whose right operand fails to parse stops the level as
 * a mid-state: a diagnostic is reported and the incomplete node
 * keeps its left operand (right slot NULL) and is returned, so the
 * levels above still fold a well-formed chain fragment.
 *
 * @param idx  Index into levels[]; levels[idx] matches this level's
 *             operators, levels[idx + 1] its operands.
 * @return Owned folded node, or NULL on no-match / depth abort.
 */
static node_t *
read_expr_binary_index(allocator_t *allocator, parser_t *parser, size_t idx);

/** @brief One guarded recursion into level @p idx — a descent-tree
 *         edge for the level ladder.
 *
 * The manual READ_NODE pattern (READ_NODE itself cannot pass the
 * extra idx argument): push the depth guard, recurse, pop, bubble
 * the abort. Both right-associative chains and plain operand
 * descent between adjacent levels ride this edge, so the whole
 * ladder counts against the depth guard while runs inside one
 * left-assoc level stay looped (expression length stays free).
 *
 * @return The recursed level's owned node, or NULL on no-match /
 *         depth abort.
 */
static node_t *
eval_level(allocator_t *allocator, parser_t *parser, size_t idx) {
  location_t here = parser_point_here(parser);
  if (!parser_push_stack(parser, &here)) {
    return NULL;
  }
  node_t *node = read_expr_binary_index(allocator, parser, idx);
  parser_pop_stack(parser);
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  return node;
}

static node_t *
read_expr_binary_index(allocator_t *allocator, parser_t *parser, size_t idx) {
  if (levels[idx].ops == NULL) {
    /* The sentinel operand level below the ladder: no operators of
     * its own, just the prefix fallback (levels[] has no entry
     * past it, so the climb must stop recursing here). */
    return READ_NODE(read_expr_prefix);
  }
  node_t *node = eval_level(allocator, parser, idx + 1);
  if (!node) {
    return NULL;
  }
  if (levels[idx].assoc == BINARY_ASSOC_RIGHT) {
    /* Right-assoc: read one operator, then the whole remaining run
     * of this level becomes its right operand via recursion. */
    size_t pos = parser_get_position(parser);
    parser_skip_whitespace(parser);
    node_t *binary = eval_readers(allocator, parser, levels[idx].ops);
    if (!binary) {
      parser_set_position(parser, pos);
      return node;
    }
    /* Chain the left operand in before attempting the right one, so
     * a missing or aborted right operand never orphans it. */
    node_set_child(binary, EXPR_MUL_LEFT, node);
    node = binary;
    pos = parser_get_position(parser);
    parser_skip_whitespace(parser);
    node_t *right = eval_level(allocator, parser, idx);
    if (!right) {
      parser_set_position(parser, pos);
      location_t loc = {
          .filename = parser_get_filename(parser),
          .begin = node_get_location(node)->begin,
          .end = node_get_location(node)->end,
      };
      err_t *err = create_err(allocator, "error", &loc,
                              "missing right expression for '%s'",
                              binary_op_name(node));
      /* Mid-state recovery: the diagnostic is reported and the
       * parser already advanced past the operator, so keep the
       * incomplete node (right slot empty) and return. */
      parser_report(parser, err);
      return node;
    }
    location_t loc = *node_get_location(node);
    loc.end = node_get_location(right)->end;
    node_set_location(node, &loc);
    node_set_child(node, EXPR_MUL_RIGHT, right);
    return node;
  }
  for (;;) {
    size_t pos = parser_get_position(parser);
    parser_skip_whitespace(parser);
    node_t *binary = eval_readers(allocator, parser, levels[idx].ops);
    if (!binary) {
      parser_set_position(parser, pos);
      break;
    }
    /* Chain the left operand in before attempting the right one, so
     * a missing or aborted right operand never orphans it. */
    node_set_child(binary, EXPR_MUL_LEFT, node);
    node = binary;
    pos = parser_get_position(parser);
    parser_skip_whitespace(parser);
    node_t *right = eval_level(allocator, parser, idx + 1);
    if (!right) {
      parser_set_position(parser, pos);
      location_t loc = {
          .filename = parser_get_filename(parser),
          .begin = node_get_location(node)->begin,
          .end = node_get_location(node)->end,
      };
      err_t *err = create_err(allocator, "error", &loc,
                              "missing right expression for '%s'",
                              binary_op_name(node));
      /* Mid-state recovery: the diagnostic is reported and the
       * parser already advanced past the operator, so keep the
       * incomplete node (right slot empty) and return. */
      parser_report(parser, err);
      break;
    }
    location_t loc = *node_get_location(node);
    loc.end = node_get_location(right)->end;
    node_set_location(node, &loc);
    node_set_child(node, EXPR_MUL_RIGHT, right);
  }
  return node;
}

/* See expr_binary.h for the contract. */
node_t *read_expr_binary(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  return read_expr_binary_index(allocator, parser, 0);
}

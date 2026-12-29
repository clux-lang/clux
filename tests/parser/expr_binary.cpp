// Description: Unit tests for the binary-operator precedence ladder
//              (src/parser/expr_binary.c): read_expr_binary climbs the
//              per-level rule tables (assign down to mul_div_mod,
//              lowest binding first) — each level parses its operands
//              at the next level down, empty levels pass the node
//              through, and the entry below the ladder falls back to
//              read_expr_prefix. The mul level's fold loop runs
//              left-to-right (a * b * c nests as (a * b) * c) without
//              counting expression length against the depth guard. An
//              operator whose right operand fails to parse is a
//              mid-state: a "missing right expression for '*'"
//              diagnostic is reported, the incomplete MUL node keeps
//              its left operand (right slot NULL) and is returned, not
//              bubbled. An aborted parser short-circuits at the entry;
//              a depth-guard rejection anywhere in the ladder aborts
//              and bubbles out as NULL.
// Create: 2026-12-29
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/expr_binary.h"
#include "parser/expr_mul.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"
#include <cstdlib>

#include <gtest/gtest.h>

// The counting allocation hooks mirror the TestReadExprPrefix fixture:
// every block is tracked so TearDown can assert every parser/node/err
// block was released (delete_node + delete_parser leak oracle).
// Freeing the folded root proves the LEFT/RIGHT attachment transfers
// ownership of the whole expression tree.
class TestReadExprBinary : public ::testing::Test {
protected:
  static size_t _live_blocks;

  static void *counting_alloc(size_t size) {
    ++_live_blocks;
    return std::malloc(size);
  }

  static void counting_free(void *ptr) {
    if (ptr != nullptr) {
      --_live_blocks;
    }
    std::free(ptr);
  }

  allocator_t *_allocator = nullptr;

  void SetUp() override {
    _live_blocks = 0;
    _allocator = create_allocator(counting_alloc, counting_free);
  }

  void TearDown() override {
    delete_allocator(&_allocator);
    EXPECT_EQ(_live_blocks, 0u)
        << "every parser/node/err block must have been released";
  }

  // Creates a parser over @p source with a stable borrowed filename.
  parser_t *make_parser(const char *source) {
    parser_t *parser = create_parser(_allocator, "test.clx", source);
    EXPECT_NE(parser, nullptr);
    return parser;
  }
};

size_t TestReadExprBinary::_live_blocks = 0;

/**
 * Verifies the prefix fallback on a bare identifier (no operator): on
 * "abc" the ladder descends through the empty levels, the operand
 * level below the table falls back to read_expr_prefix, and the
 * identifier node passes through unwrapped — the returned node is the
 * NODE_TYPE_LITERAL_IDENTIFIER itself, not a MUL — spanning "abc",
 * with exactly the one token consumed and nothing reported.
 */
TEST_F(TestReadExprBinary, BareIdentifierPassesPrefixNodeThrough) {
  parser_t *parser = make_parser("abc");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  node_t *node = read_expr_binary(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "a bare operand must match through the binary ladder";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_IDENTIFIER)
      << "no operator: the prefix node must pass through unwrapped";
  EXPECT_TRUE(location_is(node_get_location(node), "abc"));
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "only the abc token may be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the single-mul happy path on "a*b" (IDENTIFIER, SYMBOL,
 * IDENTIFIER): the fold loop matches the '*' via read_expr_mul, chains
 * the left operand into EXPR_MUL_LEFT, parses the right operand at the
 * prefix fallback level into EXPR_MUL_RIGHT, and extends the MUL
 * node's span end to the right operand's end — so the root is a
 * NODE_TYPE_EXPR_MUL whose location covers "*b" (from the operator to
 * b's end) — and all 3 tokens are consumed with no diagnostics.
 */
TEST_F(TestReadExprBinary, SingleMulBuildsLeftRightOperands) {
  parser_t *parser = make_parser("a*b");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"a*b\" must lex to IDENTIFIER, SYMBOL, IDENTIFIER";
  node_t *node = read_expr_binary(_allocator, parser);
  ASSERT_NE(node, nullptr) << "'a*b' must match the binary ladder";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_MUL);
  EXPECT_EQ(vec_get_size(node_get_children(node)), 2u)
      << "the MUL node must carry both operand slots";
  const node_t *left = node_get_child(node, EXPR_MUL_LEFT);
  ASSERT_NE(left, nullptr) << "the left operand must be attached";
  EXPECT_EQ(node_get_type(left), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(left), "a"));
  const node_t *right = node_get_child(node, EXPR_MUL_RIGHT);
  ASSERT_NE(right, nullptr) << "the right operand must be attached";
  EXPECT_EQ(node_get_type(right), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(right), "b"));
  EXPECT_TRUE(location_is(node_get_location(node), "*b"))
      << "the MUL span must run from the '*' to the right operand's "
         "end";
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "the identifier, the operator, and the right operand must all "
         "be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the left-associative fold on "a*b*c" (5 tokens, no
 * whitespace): the fold loop chains each run operator into the running
 * node, so the outer MUL's EXPR_MUL_LEFT holds an inner MUL (covering
 * "a*b") rather than a plain identifier — (a * b) * c, not
 * a * (b * c) — the outer's EXPR_MUL_RIGHT holds the identifier "c",
 * the inner spans "*b" while the outer spans "*c", and all 5 tokens
 * are consumed with no diagnostics.
 */
TEST_F(TestReadExprBinary, StarRunFoldsLeftAssociative) {
  parser_t *parser = make_parser("a*b*c");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 5u)
      << "\"a*b*c\" must lex to 5 tokens";
  node_t *node = read_expr_binary(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_MUL)
      << "the outermost fold level must be the second '*'";
  const node_t *inner = node_get_child(node, EXPR_MUL_LEFT);
  ASSERT_NE(inner, nullptr) << "the first product must fold into LEFT";
  EXPECT_EQ(node_get_type(inner), NODE_TYPE_EXPR_MUL)
      << "'a*b*c' must fold left-associatively: the outer LEFT is a "
         "MUL, not the identifier 'a'";
  const node_t *inner_left = node_get_child(inner, EXPR_MUL_LEFT);
  ASSERT_NE(inner_left, nullptr);
  EXPECT_EQ(node_get_type(inner_left), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(inner_left), "a"));
  const node_t *inner_right = node_get_child(inner, EXPR_MUL_RIGHT);
  ASSERT_NE(inner_right, nullptr);
  EXPECT_EQ(node_get_type(inner_right), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(inner_right), "b"));
  EXPECT_TRUE(location_is(node_get_location(inner), "*b"))
      << "the inner MUL span must run from the first '*' to b's end";
  const node_t *right = node_get_child(node, EXPR_MUL_RIGHT);
  ASSERT_NE(right, nullptr);
  EXPECT_EQ(node_get_type(right), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(right), "c"));
  EXPECT_TRUE(location_is(node_get_location(node), "*c"))
      << "the outer MUL span must run from the second '*' to c's end";
  EXPECT_EQ(parser_get_position(parser), 5u)
      << "every token of the run must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies whitespace around the operator is skipped by the fold loop:
 * on "a * b" (IDENTIFIER, WHITESPACE, SYMBOL, WHITESPACE,
 * IDENTIFIER) the loop skips the whitespace before matching the '*'
 * and before parsing the right operand, so the structure matches the
 * spaced-out case — MUL with "a" in LEFT and "b" in RIGHT — the
 * extended span covers "* b" (the skipped whitespace lies inside it),
 * and all 5 tokens are consumed.
 */
TEST_F(TestReadExprBinary, WhitespaceAroundOperatorIsSkipped) {
  parser_t *parser = make_parser("a * b");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 5u)
      << "\"a * b\" must lex to IDENTIFIER, WHITESPACE, SYMBOL, "
         "WHITESPACE, IDENTIFIER";
  node_t *node = read_expr_binary(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_MUL);
  const node_t *left = node_get_child(node, EXPR_MUL_LEFT);
  ASSERT_NE(left, nullptr);
  EXPECT_TRUE(location_is(node_get_location(left), "a"));
  const node_t *right = node_get_child(node, EXPR_MUL_RIGHT);
  ASSERT_NE(right, nullptr);
  EXPECT_TRUE(location_is(node_get_location(right), "b"));
  EXPECT_TRUE(location_is(node_get_location(node), "* b"))
      << "the extended span must include the skipped whitespace";
  EXPECT_EQ(parser_get_position(parser), 5u)
      << "the operands, the operator, and both whitespace runs must be "
         "consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the mid-state at the end of the stream on "a*" (IDENTIFIER,
 * SYMBOL): the '*' is matched and the left operand "a" chained into
 * EXPR_MUL_LEFT, but no right operand follows, so the run stops as an
 * incomplete MUL node — EXPR_MUL_RIGHT stays NULL and the node is
 * still returned (not bubbled) — with exactly one "missing right
 * expression for '*'" diagnostic spanning the consumed '*'; both
 * tokens are consumed (position 2).
 */
TEST_F(TestReadExprBinary, TrailingOperatorAtStreamEndIsMidState) {
  parser_t *parser = make_parser("a*");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"a*\" must lex to IDENTIFIER, SYMBOL";
  node_t *node = read_expr_binary(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "mid-state: the incomplete MUL must be returned, not NULL";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_MUL);
  const node_t *left = node_get_child(node, EXPR_MUL_LEFT);
  ASSERT_NE(left, nullptr) << "the left operand must survive the miss";
  EXPECT_TRUE(location_is(node_get_location(left), "a"));
  EXPECT_EQ(node_get_child(node, EXPR_MUL_RIGHT), nullptr)
      << "no right operand followed the '*': the slot stays empty";
  EXPECT_TRUE(location_is(node_get_location(node), "*"))
      << "the MUL span must cover exactly the unconsumed '*'";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly one missing-right diagnostic must be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing right expression for '*'");
  EXPECT_TRUE(location_is(err_get_location(err), "*"))
      << "the diagnostic's span must cover the '*' operator";
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the left operand and the '*' are consumed: the cursor "
         "advances past them";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the mid-state when the right operand starts with a token no
 * operand rule accepts: on "a * )" (IDENTIFIER, WHITESPACE, SYMBOL,
 * WHITESPACE, SYMBOL) the ')' cannot start a prefix expression, so the
 * run stops after the '*' — the returned MUL keeps "a" in
 * EXPR_MUL_LEFT, EXPR_MUL_RIGHT stays NULL, exactly one "missing
 * right expression for '*'" diagnostic is reported, and the cursor
 * sits right after the consumed '*' (position 3 of the 5-token
 * stream); the ')' stays for the caller.
 */
TEST_F(TestReadExprBinary, MissingRightOperandMidState) {
  parser_t *parser = make_parser("a * )");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 5u)
      << "\"a * )\" must lex to IDENTIFIER, WHITESPACE, SYMBOL, "
         "WHITESPACE, SYMBOL";
  ASSERT_TRUE(parser_check(parser, 2, TOKEN_TYPE_SYMBOL, "*"))
      << "precondition: the '*' must be the stream's first SYMBOL";
  node_t *node = read_expr_binary(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "mid-state: the incomplete MUL must be returned, not NULL";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_MUL);
  const node_t *left = node_get_child(node, EXPR_MUL_LEFT);
  ASSERT_NE(left, nullptr);
  EXPECT_TRUE(location_is(node_get_location(left), "a"));
  EXPECT_EQ(node_get_child(node, EXPR_MUL_RIGHT), nullptr)
      << "the ')' cannot be an operand: the right slot stays empty";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr) << "the mid-state must report its recovery";
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly one missing-right diagnostic must be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing right expression for '*'")
      << "the diagnostic must name the '*' operator";
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "the cursor must sit right after the consumed '*' (the failed "
         "operand trial hands the whitespace back to the caller)";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the full no-match on "*a" (SYMBOL, IDENTIFIER): the operand
 * descent reaches the prefix fallback, which cannot start on a '*',
 * so read_expr_binary returns NULL with the cursor untouched and no
 * diagnostics — the whole rule is a no-match the caller must step
 * over.
 */
TEST_F(TestReadExprBinary, NoMatchOnLeadingOperatorConsumesNothing) {
  parser_t *parser = make_parser("*a");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"*a\" must lex to SYMBOL, IDENTIFIER";
  EXPECT_EQ(read_expr_binary(_allocator, parser), nullptr)
      << "a leading '*' is not an operand start: a full no-match";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "a no-match must not move the cursor";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a no-match is not an error and must not report";
  delete_parser(&parser);
}

/**
 * Verifies the aborted entry short-circuit: after a rejected push sets
 * the abort flag, read_expr_binary on "a*b" (which would otherwise
 * fold a MUL) returns NULL without consuming any token and without
 * adding any diagnostic — the entry probe must bail out before the
 * ladder ever runs; the sole diagnostic remains the depth guard's
 * own.
 */
TEST_F(TestReadExprBinary, AbortedEntryShortCircuitsWithoutConsuming) {
  parser_t *parser = make_parser("a*b");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"a*b\" must lex to IDENTIFIER, SYMBOL, IDENTIFIER";
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_FALSE(parser_push_stack(parser, loc))  // depth 0: 0 + 1 >= 1
      << "the first push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_expr_binary(_allocator, parser), nullptr)
      << "an aborted parser must short-circuit at the binary entry, "
         "even though 'a*b' would otherwise fold";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "the aborted short-circuit must not consume any token";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "no secondary diagnostic may join the guard's own";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "expression nesting is too deep (limit is 1)")
      << "the sole diagnostic must be the depth one, proving no "
         "\"missing right expression for '*'\" was reported";
  delete_parser(&parser);
}

/**
 * Verifies the depth guard on the ladder's first guarded edge: with
 * max_depth 1 and a fresh (not aborted) parser over "a*b", the first
 * descending push is rejected, which aborts the parser and
 * read_expr_binary returns NULL immediately — the whole ladder
 * bubbles the abort out as NULL, the sole diagnostic is the depth
 * guard's, and no token is consumed.
 */
TEST_F(TestReadExprBinary, DepthGuardAbortsAndBubblesToNull) {
  parser_t *parser = make_parser("a*b");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"a*b\" must lex to IDENTIFIER, SYMBOL, IDENTIFIER";
  parser_set_max_depth(parser, 1);
  EXPECT_EQ(read_expr_binary(_allocator, parser), nullptr)
      << "the rejected first push must return NULL from the entry";
  EXPECT_TRUE(parser_is_aborted(parser))
      << "the rejected push must abort the parser";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "the aborted ladder must not consume any token";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the depth diagnostic may exist";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "expression nesting is too deep (limit is 1)");
  delete_parser(&parser);
}

/**
 * Verifies that a long operator run folds in the loop without paying
 * one depth-guard level per operator: on
 * "a*b*c*d*e*f*g*h*i*j" (10 identifiers, 9 '*' operators, 19 tokens,
 * default depth limit) the ladder folds the run left-associatively
 * into a left
 * spine — the root is a MUL whose RIGHT holds "j", and walking
 * EXPR_MUL_LEFT down exactly 9 MUL levels reaches the identifier "a"
 * — every token is consumed and nothing is reported.
 */
TEST_F(TestReadExprBinary, LongRunFoldsInLoopAtDefaultDepth) {
  parser_t *parser = make_parser("a*b*c*d*e*f*g*h*i*j");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 19u)
      << "10 identifiers and 9 operators make 19 tokens";
  node_t *node = read_expr_binary(_allocator, parser);
  ASSERT_NE(node, nullptr) << "the long run must fold at default depth";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_MUL);
  const node_t *right = node_get_child(node, EXPR_MUL_RIGHT);
  ASSERT_NE(right, nullptr);
  EXPECT_TRUE(location_is(node_get_location(right), "j"))
      << "the last operand must sit in the root's RIGHT slot";
  const node_t *walk = node;
  for (size_t level = 0; level < 9u; ++level) {
    ASSERT_NE(walk, nullptr) << "the left spine must survive 9 folds";
    EXPECT_EQ(node_get_type(walk), NODE_TYPE_EXPR_MUL)
        << "every spine level must be a folded MUL";
    walk = node_get_child(walk, EXPR_MUL_LEFT);
  }
  ASSERT_NE(walk, nullptr);
  EXPECT_EQ(node_get_type(walk), NODE_TYPE_LITERAL_IDENTIFIER)
      << "the spine's bottom must be the first operand";
  EXPECT_TRUE(location_is(node_get_location(walk), "a"));
  EXPECT_EQ(parser_get_position(parser), 19u)
      << "every operand and operator must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the abort bubbling through the ladder when the depth guard
 * trips deep inside a level rather than on eval_level's own edge: on
 * "+a" with max_depth 13, the eleven level-descent pushes plus the
 * sentinel level's read_expr_prefix push (12 in total) all succeed,
 * so the rejection lands on read_expr_prefix's first trial probe —
 * the abort then unwinds through every eval_level's post-pop bubble
 * check: read_expr_binary returns NULL, the parser stays aborted, no
 * token is consumed (position 0), and the sole diagnostic is the
 * depth guard's own (no "missing value" style recovery may run).
 */
TEST_F(TestReadExprBinary, DeepAbortInsidePrefixBubblesThroughLevels) {
  parser_t *parser = make_parser("+a");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"+a\" must lex to SYMBOL + IDENTIFIER";
  parser_set_max_depth(parser, 13);
  EXPECT_EQ(read_expr_binary(_allocator, parser), nullptr)
      << "the rejected prefix-probe push must bubble out as NULL";
  EXPECT_TRUE(parser_is_aborted(parser))
      << "the deep rejection must leave the parser aborted";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "the abort happens before the '+' is consumed: no token may "
         "be consumed";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the depth diagnostic may exist";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "expression nesting is too deep (limit is 13)");
  delete_parser(&parser);
}

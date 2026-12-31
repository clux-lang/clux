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
//              and bubbles out as NULL. The assignment level (the
//              fused-assign readers: "=", "+=", "&&=", ...) folds
//              RIGHT-associatively: its right operand recurses into
//              the same level, so "a=b=c" nests as a=(b=c), each
//              chain hop one guarded eval_level edge; a missing right
//              operand there is the same mid-state (the diagnostic
//              names the operator, e.g. "missing right expression
//              for '+='").
// Create: 2026-12-29
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/expr_addrof.h"
#include "parser/expr_binary.h"
#include "parser/expr_deref.h"
#include "parser/expr_mul.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"
#include <cstdlib>
#include <string>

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
 * the left operand into EXPR_BINARY_LEFT, parses the right operand at the
 * prefix fallback level into EXPR_BINARY_RIGHT, and extends the MUL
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
  const node_t *left = node_get_child(node, EXPR_BINARY_LEFT);
  ASSERT_NE(left, nullptr) << "the left operand must be attached";
  EXPECT_EQ(node_get_type(left), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(left), "a"));
  const node_t *right = node_get_child(node, EXPR_BINARY_RIGHT);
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
 * node, so the outer MUL's EXPR_BINARY_LEFT holds an inner MUL (covering
 * "a*b") rather than a plain identifier — (a * b) * c, not
 * a * (b * c) — the outer's EXPR_BINARY_RIGHT holds the identifier "c",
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
  const node_t *inner = node_get_child(node, EXPR_BINARY_LEFT);
  ASSERT_NE(inner, nullptr) << "the first product must fold into LEFT";
  EXPECT_EQ(node_get_type(inner), NODE_TYPE_EXPR_MUL)
      << "'a*b*c' must fold left-associatively: the outer LEFT is a "
         "MUL, not the identifier 'a'";
  const node_t *inner_left = node_get_child(inner, EXPR_BINARY_LEFT);
  ASSERT_NE(inner_left, nullptr);
  EXPECT_EQ(node_get_type(inner_left), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(inner_left), "a"));
  const node_t *inner_right = node_get_child(inner, EXPR_BINARY_RIGHT);
  ASSERT_NE(inner_right, nullptr);
  EXPECT_EQ(node_get_type(inner_right), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(inner_right), "b"));
  EXPECT_TRUE(location_is(node_get_location(inner), "*b"))
      << "the inner MUL span must run from the first '*' to b's end";
  const node_t *right = node_get_child(node, EXPR_BINARY_RIGHT);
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
  const node_t *left = node_get_child(node, EXPR_BINARY_LEFT);
  ASSERT_NE(left, nullptr);
  EXPECT_TRUE(location_is(node_get_location(left), "a"));
  const node_t *right = node_get_child(node, EXPR_BINARY_RIGHT);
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
 * EXPR_BINARY_LEFT, but no right operand follows, so the run stops as an
 * incomplete MUL node — EXPR_BINARY_RIGHT stays NULL and the node is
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
  const node_t *left = node_get_child(node, EXPR_BINARY_LEFT);
  ASSERT_NE(left, nullptr) << "the left operand must survive the miss";
  EXPECT_TRUE(location_is(node_get_location(left), "a"));
  EXPECT_EQ(node_get_child(node, EXPR_BINARY_RIGHT), nullptr)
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
 * EXPR_BINARY_LEFT, EXPR_BINARY_RIGHT stays NULL, exactly one "missing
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
  const node_t *left = node_get_child(node, EXPR_BINARY_LEFT);
  ASSERT_NE(left, nullptr);
  EXPECT_TRUE(location_is(node_get_location(left), "a"));
  EXPECT_EQ(node_get_child(node, EXPR_BINARY_RIGHT), nullptr)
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
 * Verifies the full no-match on a leading operator that no operand
 * rule accepts: on "/a" (SYMBOL, IDENTIFIER) the operand descent
 * reaches the prefix fallback, which cannot start on a '/', so
 * read_expr_binary returns NULL with the cursor untouched and no
 * diagnostics — the whole rule is a no-match the caller must step
 * over. Historical note: this test sampled a leading '*' before the
 * "*type" pointer rule landed; that sample is now intentionally
 * replaced by '/' because a leading '*' is claimed by the value
 * layer's pointer disjunct and parses as a pointer instead.
 */
TEST_F(TestReadExprBinary, NoMatchOnLeadingOperatorConsumesNothing) {
  parser_t *parser = make_parser("/a");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"/a\" must lex to SYMBOL, IDENTIFIER";
  EXPECT_EQ(read_expr_binary(_allocator, parser), nullptr)
      << "a leading '/' is not an operand start: a full no-match";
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
 * EXPR_BINARY_LEFT down exactly 9 MUL levels reaches the identifier "a"
 * — every token is consumed and nothing is reported.
 */
TEST_F(TestReadExprBinary, LongRunFoldsInLoopAtDefaultDepth) {
  parser_t *parser = make_parser("a*b*c*d*e*f*g*h*i*j");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 19u)
      << "10 identifiers and 9 operators make 19 tokens";
  node_t *node = read_expr_binary(_allocator, parser);
  ASSERT_NE(node, nullptr) << "the long run must fold at default depth";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_MUL);
  const node_t *right = node_get_child(node, EXPR_BINARY_RIGHT);
  ASSERT_NE(right, nullptr);
  EXPECT_TRUE(location_is(node_get_location(right), "j"))
      << "the last operand must sit in the root's RIGHT slot";
  const node_t *walk = node;
  for (size_t level = 0; level < 9u; ++level) {
    ASSERT_NE(walk, nullptr) << "the left spine must survive 9 folds";
    EXPECT_EQ(node_get_type(walk), NODE_TYPE_EXPR_MUL)
        << "every spine level must be a folded MUL";
    walk = node_get_child(walk, EXPR_BINARY_LEFT);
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

/**
 * Verifies the ADD/MUL precedence interleave on "a+b*c" (5 tokens, no
 * whitespace): the mul level binds tighter, so the '+' run's right
 * operand is parsed one level down and folds the whole "b*c" run —
 * the root is NODE_TYPE_EXPR_ADD whose EXPR_BINARY_LEFT holds the
 * identifier "a" and whose EXPR_BINARY_RIGHT holds a
 * NODE_TYPE_EXPR_MUL (LEFT "b", RIGHT "c") — a + (b * c), and all 5
 * tokens are consumed with no diagnostics.
 */
TEST_F(TestReadExprBinary, AddBindsLooserThanMul) {
  parser_t *parser = make_parser("a+b*c");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 5u)
      << "\"a+b*c\" must lex to 5 tokens";
  node_t *node = read_expr_binary(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_ADD)
      << "the looser '+' must be the root: a + (b * c)";
  const node_t *left = node_get_child(node, EXPR_BINARY_LEFT);
  ASSERT_NE(left, nullptr);
  EXPECT_EQ(node_get_type(left), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(left), "a"));
  const node_t *mul = node_get_child(node, EXPR_BINARY_RIGHT);
  ASSERT_NE(mul, nullptr)
      << "the tighter '*' run must fold into the ADD's right operand";
  EXPECT_EQ(node_get_type(mul), NODE_TYPE_EXPR_MUL);
  const node_t *mul_left = node_get_child(mul, EXPR_BINARY_LEFT);
  ASSERT_NE(mul_left, nullptr);
  EXPECT_EQ(node_get_type(mul_left), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(mul_left), "b"));
  const node_t *mul_right = node_get_child(mul, EXPR_BINARY_RIGHT);
  ASSERT_NE(mul_right, nullptr);
  EXPECT_EQ(node_get_type(mul_right), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(mul_right), "c"));
  EXPECT_EQ(parser_get_position(parser), 5u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the assign level's right operand is the whole tighter
 * expression on "a=b+c" (5 tokens): the right-assoc branch recurses
 * into the assign level for the right operand, which finds no '=' of
 * its own but descends and folds the ADD — the root is
 * NODE_TYPE_EXPR_ASSIGN whose EXPR_BINARY_LEFT holds "a" and whose
 * EXPR_BINARY_RIGHT holds a NODE_TYPE_EXPR_ADD (LEFT "b", RIGHT "c")
 * — and all 5 tokens are consumed with no diagnostics.
 */
TEST_F(TestReadExprBinary, AssignRightOperandIsWholeAddExpression) {
  parser_t *parser = make_parser("a=b+c");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 5u)
      << "\"a=b+c\" must lex to 5 tokens";
  node_t *node = read_expr_binary(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_ASSIGN);
  const node_t *left = node_get_child(node, EXPR_BINARY_LEFT);
  ASSERT_NE(left, nullptr);
  EXPECT_EQ(node_get_type(left), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(left), "a"));
  const node_t *add = node_get_child(node, EXPR_BINARY_RIGHT);
  ASSERT_NE(add, nullptr) << "the '+' must fold into the assign's right";
  EXPECT_EQ(node_get_type(add), NODE_TYPE_EXPR_ADD);
  const node_t *add_left = node_get_child(add, EXPR_BINARY_LEFT);
  ASSERT_NE(add_left, nullptr);
  EXPECT_EQ(node_get_type(add_left), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(add_left), "b"));
  const node_t *add_right = node_get_child(add, EXPR_BINARY_RIGHT);
  ASSERT_NE(add_right, nullptr);
  EXPECT_EQ(node_get_type(add_right), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(add_right), "c"));
  EXPECT_EQ(parser_get_position(parser), 5u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the lt/eq precedence interleave on "a<b==c" (5 tokens): the
 * eq level sits above the relational level, so the '==' run's left
 * operand is parsed one level down and folds the whole "a<b" — the
 * root is NODE_TYPE_EXPR_EQ whose EXPR_BINARY_LEFT holds a
 * NODE_TYPE_EXPR_LT (LEFT "a", RIGHT "b") and whose
 * EXPR_BINARY_RIGHT holds the identifier "c" — (a < b) == c, not
 * a < (b == c), and all 5 tokens are consumed with no diagnostics.
 */
TEST_F(TestReadExprBinary, LtFeedsEqComparator) {
  parser_t *parser = make_parser("a<b==c");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 5u)
      << "\"a<b==c\" must lex to 5 tokens";
  node_t *node = read_expr_binary(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_EQ)
      << "the looser '==' must be the root: (a < b) == c";
  const node_t *lt = node_get_child(node, EXPR_BINARY_LEFT);
  ASSERT_NE(lt, nullptr) << "the tighter '<' must fold into the EQ's left";
  EXPECT_EQ(node_get_type(lt), NODE_TYPE_EXPR_LT);
  const node_t *lt_left = node_get_child(lt, EXPR_BINARY_LEFT);
  ASSERT_NE(lt_left, nullptr);
  EXPECT_EQ(node_get_type(lt_left), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(lt_left), "a"));
  const node_t *lt_right = node_get_child(lt, EXPR_BINARY_RIGHT);
  ASSERT_NE(lt_right, nullptr);
  EXPECT_EQ(node_get_type(lt_right), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(lt_right), "b"));
  const node_t *eq_right = node_get_child(node, EXPR_BINARY_RIGHT);
  ASSERT_NE(eq_right, nullptr);
  EXPECT_EQ(node_get_type(eq_right), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(eq_right), "c"));
  EXPECT_EQ(parser_get_position(parser), 5u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the right-associative fold of the assign level on "a=b=c"
 * (5 tokens, no whitespace): the right-assoc branch reads the '=' then
 * recurses into the assign level for its right operand, so the root is
 * NODE_TYPE_EXPR_ASSIGN whose EXPR_BINARY_LEFT holds the identifier
 * "a" and whose EXPR_BINARY_RIGHT holds a second
 * NODE_TYPE_EXPR_ASSIGN (LEFT "b", RIGHT "c") — a = (b = c), not
 * (a = b) = c — all 5 tokens are consumed and nothing is reported.
 */
TEST_F(TestReadExprBinary, AssignChainFoldsRightAssociative) {
  parser_t *parser = make_parser("a=b=c");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 5u)
      << "\"a=b=c\" must lex to 5 tokens";
  node_t *node = read_expr_binary(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_ASSIGN)
      << "the first '=' must be the root";
  const node_t *left = node_get_child(node, EXPR_BINARY_LEFT);
  ASSERT_NE(left, nullptr);
  EXPECT_EQ(node_get_type(left), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(left), "a"))
      << "'a' must stay the outer assign's left operand";
  const node_t *inner = node_get_child(node, EXPR_BINARY_RIGHT);
  ASSERT_NE(inner, nullptr)
      << "'a=b=c' must fold right-associatively: the outer RIGHT is a "
         "nested ASSIGN, not the identifier 'b'";
  EXPECT_EQ(node_get_type(inner), NODE_TYPE_EXPR_ASSIGN);
  const node_t *inner_left = node_get_child(inner, EXPR_BINARY_LEFT);
  ASSERT_NE(inner_left, nullptr);
  EXPECT_EQ(node_get_type(inner_left), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(inner_left), "b"));
  const node_t *inner_right = node_get_child(inner, EXPR_BINARY_RIGHT);
  ASSERT_NE(inner_right, nullptr);
  EXPECT_EQ(node_get_type(inner_right), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(inner_right), "c"));
  EXPECT_TRUE(location_is(node_get_location(inner), "=c"))
      << "the inner ASSIGN span must run from the second '=' to c's end";
  EXPECT_TRUE(location_is(node_get_location(node), "=b=c"))
      << "the outer ASSIGN span must run from the first '=' to c's end";
  EXPECT_EQ(parser_get_position(parser), 5u)
      << "both '=' operators and all three operands must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the right-associative fold through a compound-assign reader
 * on "a+=b=c" (5 tokens): "+=" rides the same right-assoc assign
 * level as "=", so the root is NODE_TYPE_EXPR_ADD_ASSIGN whose
 * EXPR_BINARY_LEFT holds "a" and whose EXPR_BINARY_RIGHT holds a
 * NODE_TYPE_EXPR_ASSIGN (LEFT "b", RIGHT "c") — a += (b = c) — and
 * all 5 tokens are consumed with no diagnostics.
 */
TEST_F(TestReadExprBinary, CompoundAssignChainFoldsRightAssociative) {
  parser_t *parser = make_parser("a+=b=c");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 5u)
      << "\"a+=b=c\" must lex to 5 tokens";
  node_t *node = read_expr_binary(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_ADD_ASSIGN)
      << "the compound '+=' must be the right-assoc level's root";
  const node_t *left = node_get_child(node, EXPR_BINARY_LEFT);
  ASSERT_NE(left, nullptr);
  EXPECT_EQ(node_get_type(left), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(left), "a"));
  const node_t *inner = node_get_child(node, EXPR_BINARY_RIGHT);
  ASSERT_NE(inner, nullptr)
      << "the remaining '=' run must nest into the '+=' right operand";
  EXPECT_EQ(node_get_type(inner), NODE_TYPE_EXPR_ASSIGN);
  const node_t *inner_left = node_get_child(inner, EXPR_BINARY_LEFT);
  ASSERT_NE(inner_left, nullptr);
  EXPECT_EQ(node_get_type(inner_left), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(inner_left), "b"));
  const node_t *inner_right = node_get_child(inner, EXPR_BINARY_RIGHT);
  ASSERT_NE(inner_right, nullptr);
  EXPECT_EQ(node_get_type(inner_right), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(inner_right), "c"));
  EXPECT_EQ(parser_get_position(parser), 5u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the assign-level mid-state at the end of the stream on
 * "a=" (IDENTIFIER, SYMBOL): the '=' is matched and "a" chained into
 * EXPR_BINARY_LEFT, but no right operand follows at the stream's end,
 * so the right-assoc branch reports exactly one "missing right
 * expression for '='" diagnostic (the op_names[] text for the ASSIGN
 * row) spanning the '=' and still returns the incomplete
 * NODE_TYPE_EXPR_ASSIGN (EXPR_BINARY_RIGHT NULL, not bubbled), with
 * both tokens consumed (position 2).
 */
TEST_F(TestReadExprBinary, AssignMissingRightAtStreamEndIsMidState) {
  parser_t *parser = make_parser("a=");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"a=\" must lex to IDENTIFIER, SYMBOL";
  node_t *node = read_expr_binary(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "mid-state: the incomplete ASSIGN must be returned, not NULL";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_ASSIGN);
  const node_t *left = node_get_child(node, EXPR_BINARY_LEFT);
  ASSERT_NE(left, nullptr) << "the left operand must survive the miss";
  EXPECT_TRUE(location_is(node_get_location(left), "a"));
  EXPECT_EQ(node_get_child(node, EXPR_BINARY_RIGHT), nullptr)
      << "no right operand followed the '=': the slot stays empty";
  EXPECT_TRUE(location_is(node_get_location(node), "="))
      << "the ASSIGN span must cover exactly the unconsumed '='";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly one missing-right diagnostic must be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing right expression for '='")
      << "the op_names[] table must name the '=' operator";
  EXPECT_TRUE(location_is(err_get_location(err), "="))
      << "the diagnostic's span must cover the '=' operator";
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the left operand and the '=' are consumed";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the assign-level mid-state when a bad token heads the right
 * operand on "a=)" (IDENTIFIER, SYMBOL, SYMBOL): the ')' cannot start
 * an operand, so the right-assoc branch stops after the '=' with
 * exactly one "missing right expression for '='" diagnostic, the
 * incomplete NODE_TYPE_EXPR_ASSIGN keeps "a" in EXPR_BINARY_LEFT with
 * EXPR_BINARY_RIGHT NULL, the cursor sits right after the consumed
 * '=' (position 2 of the 3-token stream), and the ')' stays for the
 * caller.
 */
TEST_F(TestReadExprBinary, AssignMissingRightOnUnoperandTokenIsMidState) {
  parser_t *parser = make_parser("a=)");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"a=)\" must lex to IDENTIFIER, SYMBOL, SYMBOL";
  node_t *node = read_expr_binary(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "mid-state: the incomplete ASSIGN must be returned, not NULL";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_ASSIGN);
  const node_t *left = node_get_child(node, EXPR_BINARY_LEFT);
  ASSERT_NE(left, nullptr);
  EXPECT_TRUE(location_is(node_get_location(left), "a"));
  EXPECT_EQ(node_get_child(node, EXPR_BINARY_RIGHT), nullptr)
      << "the ')' cannot be an operand: the right slot stays empty";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly one missing-right diagnostic must be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing right expression for '='");
  EXPECT_TRUE(location_is(err_get_location(err), "="))
      << "the diagnostic's span must cover the '=' operator";
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the '=' is consumed; the ')' stays for the caller";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the mid-state diagnostic names a compound-assign operator:
 * on "a+=" (IDENTIFIER, SYMBOL) the fused "+=" token is matched by
 * read_expr_add_assign, and the missing right operand is reported as
 * exactly one "missing right expression for '+='" (the op_names[] text
 * for the ADD_ASSIGN row) spanning the "+="; the incomplete
 * NODE_TYPE_EXPR_ADD_ASSIGN keeps "a" in EXPR_BINARY_LEFT with
 * EXPR_BINARY_RIGHT NULL and both tokens are consumed (position 2).
 */
TEST_F(TestReadExprBinary, CompoundAssignMissingRightNamesPlusEquals) {
  parser_t *parser = make_parser("a+=");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"a+=\" must lex to IDENTIFIER, SYMBOL (fused \"+=\")";
  node_t *node = read_expr_binary(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "mid-state: the incomplete ADD_ASSIGN must be returned";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_ADD_ASSIGN);
  const node_t *left = node_get_child(node, EXPR_BINARY_LEFT);
  ASSERT_NE(left, nullptr);
  EXPECT_TRUE(location_is(node_get_location(left), "a"));
  EXPECT_EQ(node_get_child(node, EXPR_BINARY_RIGHT), nullptr)
      << "no right operand followed the '+=': the slot stays empty";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly one missing-right diagnostic must be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing right expression for '+='")
      << "the op_names[] table must name the compound '+=' operator";
  EXPECT_TRUE(location_is(err_get_location(err), "+="))
      << "the diagnostic's span must cover the '+=' operator";
  EXPECT_EQ(parser_get_position(parser), 2u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the exact depth budget of the right-associative assign
 * chain from the accept side: a bare identifier's descent from the
 * ladder entry peaks at 16 pushes (the 11 level edges, the prefix
 * edge, the postfix edge, and the expr_value/literal dispatch
 * trials measured by the probe this test was calibrated with), and
 * each assign chain hop holds one more eval_level edge while its
 * operand descends — so "a=b" parses at exactly max_depth 18 (peak
 * push 17) and "a=b=c" at exactly max_depth 19 (peak 18), each
 * folding the full right-nested tree with no diagnostics and no
 * abort. One depth unit below the budget the guard rejects; the
 * reject side is asserted by AssignChainDepthRejectReturnsHalfNode
 * below (the aborted right fold hands a half node up, no "missing
 * right expression" is reported, and every half-built node is
 * released on the way).
 */
TEST_F(TestReadExprBinary, AssignChainRunsAtExactDepthMinimums) {
  // "a=b" at the exact minimum budget max_depth 18 (peak push 17).
  parser_t *parser = make_parser("a=b");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u);
  parser_set_max_depth(parser, 18);
  node_t *node = read_expr_binary(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "peak push depth 17 must fit inside max_depth 18";
  EXPECT_FALSE(parser_is_aborted(parser))
      << "the exact-budget chain must not trip the guard";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_ASSIGN);
  const node_t *left = node_get_child(node, EXPR_BINARY_LEFT);
  ASSERT_NE(left, nullptr);
  EXPECT_EQ(node_get_type(left), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(left), "a"));
  const node_t *right = node_get_child(node, EXPR_BINARY_RIGHT);
  ASSERT_NE(right, nullptr);
  EXPECT_EQ(node_get_type(right), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(right), "b"));
  EXPECT_EQ(parser_get_position(parser), 3u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);

  // "a=b=c" at the exact minimum budget max_depth 19 (one held
  // eval_level edge more than "a=b", peak push 18).
  parser_t *chain = make_parser("a=b=c");
  ASSERT_EQ(vec_get_size(parser_get_tokens(chain)), 5u);
  parser_set_max_depth(chain, 19);
  node_t *chain_node = read_expr_binary(_allocator, chain);
  ASSERT_NE(chain_node, nullptr)
      << "peak push depth 18 must fit inside max_depth 19";
  EXPECT_FALSE(parser_is_aborted(chain));
  EXPECT_EQ(node_get_type(chain_node), NODE_TYPE_EXPR_ASSIGN);
  const node_t *inner = node_get_child(chain_node, EXPR_BINARY_RIGHT);
  ASSERT_NE(inner, nullptr)
      << "the exact-budget chain must still fold right-associatively";
  EXPECT_EQ(node_get_type(inner), NODE_TYPE_EXPR_ASSIGN);
  const node_t *inner_left = node_get_child(inner, EXPR_BINARY_LEFT);
  ASSERT_NE(inner_left, nullptr);
  EXPECT_EQ(node_get_type(inner_left), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(inner_left), "b"));
  const node_t *inner_right = node_get_child(inner, EXPR_BINARY_RIGHT);
  ASSERT_NE(inner_right, nullptr);
  EXPECT_EQ(node_get_type(inner_right), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(inner_right), "c"));
  EXPECT_EQ(parser_get_position(chain), 5u);
  EXPECT_EQ(vec_get_size(parser_get_diags(chain)), 0u);
  delete_node(&chain_node);
  delete_parser(&chain);
}

/**
 * Verifies a long right-associative assign chain folds at the default
 * depth limit: on "a=b=c=d=e=f=g=h" (8 identifiers, 7 '=' operators,
 * 15 tokens) the chain nests as a right spine — the root is an ASSIGN
 * and walking EXPR_BINARY_RIGHT down exactly 7 ASSIGN levels reaches
 * the identifier "h", each spine level's LEFT holding the identifiers
 * "a".."g" in order — every token is consumed and nothing is
 * reported, proving each chain hop costs just one guarded edge
 * against PARSER_MAX_STACK_DEPTH (1024).
 */
TEST_F(TestReadExprBinary, LongAssignChainFoldsRightAtDefaultDepth) {
  const char *kIds[] = {"a", "b", "c", "d", "e", "f", "g", "h"};
  parser_t *parser = make_parser("a=b=c=d=e=f=g=h");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 15u)
      << "8 identifiers and 7 operators make 15 tokens";
  node_t *node = read_expr_binary(_allocator, parser);
  ASSERT_NE(node, nullptr) << "the long chain must fold at default depth";
  const node_t *walk = node;
  for (size_t hop = 0; hop < 7u; ++hop) {
    ASSERT_NE(walk, nullptr) << "the right spine must survive 7 folds";
    EXPECT_EQ(node_get_type(walk), NODE_TYPE_EXPR_ASSIGN)
        << "every spine level must be a folded ASSIGN";
    const node_t *left = node_get_child(walk, EXPR_BINARY_LEFT);
    ASSERT_NE(left, nullptr);
    EXPECT_EQ(node_get_type(left), NODE_TYPE_LITERAL_IDENTIFIER);
    EXPECT_TRUE(location_is(node_get_location(left), kIds[hop]))
        << "spine level " << hop << " must hold operand '"
        << kIds[hop] << "' in LEFT";
    walk = node_get_child(walk, EXPR_BINARY_RIGHT);
  }
  ASSERT_NE(walk, nullptr);
  EXPECT_EQ(node_get_type(walk), NODE_TYPE_LITERAL_IDENTIFIER)
      << "the spine's bottom must be the last operand";
  EXPECT_TRUE(location_is(node_get_location(walk), "h"));
  EXPECT_EQ(parser_get_position(parser), 15u)
      << "every operand and operator must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Finds the minimal max_depth at which read_expr_binary parses @p src
 * into a complete tree (a non-NULL node on a non-aborted parser), by
 * scanning budgets upward. Reject-side tests use the found minimum
 * minus one, so they sit exactly one unit below the real budget
 * without hard-coding the ladder's internal push accounting. Every
 * scan iteration releases its parser and node, so against the
 * counting allocator this helper doubles as a leak probe for every
 * rejected budget below the minimum.
 */
static size_t minimal_depth_for(allocator_t *allocator, const char *src) {
  for (size_t depth = 1; depth <= 64u; depth++) {
    parser_t *parser = create_parser(allocator, "test.clx", src);
    parser_set_max_depth(parser, depth);
    node_t *node = read_expr_binary(allocator, parser);
    const bool ok = node != nullptr && !parser_is_aborted(parser);
    delete_node(&node);
    delete_parser(&parser);
    if (ok) {
      return depth;
    }
  }
  return 0u;
}

// One reject-side row: the source, its measured minimal budget, and
// what read_expr_binary must return one unit below that budget (a
// half-built ASSIGN handed up, or NULL when the abort unwinds through
// the first-operand guards).
struct depth_reject_row_t {
  const char *src;     /**< Source whose deepest push trips the guard. */
  size_t minimal;      /**< Measured minimal budget (calibrated). */
  bool half_node;      /**< Whether a half node crosses the top. */
  const char *message; /**< Expected sole diagnostic message suffix. */
};

/**
 * Verifies the reject side of the depth boundary on abort paths: one
 * unit below each source's measured minimal budget, the guard rejects
 * the deepest push and the abort must unwind leak-free with the depth
 * diagnostic as the ONLY report — no "missing right expression" may
 * piggyback on the abort (the aborted check in the missing-right
 * branches skips the mid-state recovery). The right-associative
 * assign chains ("a=b", "a=b=c") hand their half-built ASSIGN root up
 * through the top (left operand attached, right slot NULL) for the
 * caller to release. The plain operand case ("a*#typeof b": its
 * prefix chain builds iteratively, so its budget equals a bare
 * operand's) trips inside the FIRST operand's literal descent and
 * unwinds as NULL through every level's first-operand guard. Every
 * case asserts the calibrated minimum itself (18/19 for the assign
 * chain, mirroring AssignChainRunsAtExactDepthMinimums).
 */
TEST_F(TestReadExprBinary, DepthRejectAtBoundaryIsLeakFreeAndSingleDiagnostic) {
  const depth_reject_row_t rows[] = {
      {"a=b", 18u, true, "expression nesting is too deep (limit is 17)"},
      {"a=b=c", 19u, true, "expression nesting is too deep (limit is 18)"},
      {"a*#typeof b", 0u, false, ""},
  };
  for (const auto &row : rows) {
    const size_t minimal = minimal_depth_for(_allocator, row.src);
    EXPECT_NE(minimal, 0u) << "source must parse eventually: " << row.src;
    if (row.minimal != 0u) {
      EXPECT_EQ(minimal, row.minimal)
          << "calibration drift for: " << row.src;
    }
    parser_t *parser = make_parser(row.src);
    parser_set_max_depth(parser, minimal - 1u);
    node_t *node = read_expr_binary(_allocator, parser);
    EXPECT_TRUE(parser_is_aborted(parser))
        << "one unit below the budget must abort: " << row.src;
    const vec_t *diags = parser_get_diags(parser);
    ASSERT_EQ(vec_get_size(diags), 1u)
        << "only the depth diagnostic may exist on the reject side, no "
           "missing-right recovery may report: "
        << row.src;
    err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
    ASSERT_NE(err, nullptr);
    if (row.message[0] != '\0') {
      EXPECT_STREQ(err_get_message(err), row.message) << row.src;
    } else {
      EXPECT_STREQ(err_get_message(err),
                   ("expression nesting is too deep (limit is " +
                    std::to_string(minimal - 1u) + ")")
                       .c_str())
          << row.src;
    }
    if (row.half_node) {
      ASSERT_NE(node, nullptr)
          << "the right-assoc chain must hand its half root up: " << row.src;
      EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_ASSIGN) << row.src;
      const node_t *left = node_get_child(node, EXPR_BINARY_LEFT);
      ASSERT_NE(left, nullptr) << row.src;
      EXPECT_EQ(node_get_type(left), NODE_TYPE_LITERAL_IDENTIFIER)
          << row.src;
      EXPECT_TRUE(location_is(node_get_location(left), "a")) << row.src;
      EXPECT_EQ(node_get_child(node, EXPR_BINARY_RIGHT), nullptr)
          << "the rejected right operand must leave the right slot empty: "
          << row.src;
    } else {
      EXPECT_EQ(node, nullptr)
          << "an abort inside the first operand's descent must unwind "
             "as NULL through every level's first-operand guard: "
          << row.src;
    }
    delete_node(&node);
    delete_parser(&parser); // Leak sentinel runs in TearDown.
  }
}

/**
 * Verifies the reject side for a prefix chain through the ladder: one
 * unit below "~~!#typeof a"'s minimal budget, the guard rejects the
 * deepest push inside the value descent, and the abort must unwind
 * with read_expr_prefix's partial four-level chain released by the
 * value edge's READ_NODE_KEEP (keep = the chain root) — read_expr_
 * binary returns NULL, and the ONLY diagnostic is the depth guard's
 * own; in particular no "missing value for '#typeof'" mid-state
 * recovery may run on the abort path.
 */
TEST_F(TestReadExprBinary, PrefixChainDepthRejectReleasesChainSilently) {
  const size_t minimal = minimal_depth_for(_allocator, "~~!#typeof a");
  ASSERT_NE(minimal, 0u);
  EXPECT_EQ(minimal, minimal_depth_for(_allocator, "a"))
      << "the prefix chain is built iteratively (one pushed edge per "
         "trial, popped before the next), so its length must stay out "
         "of the depth guard entirely";
  parser_t *parser = make_parser("~~!#typeof a");
  ASSERT_GT(vec_get_size(parser_get_tokens(parser)), 4u);
  parser_set_max_depth(parser, minimal - 1u);
  EXPECT_EQ(read_expr_binary(_allocator, parser), nullptr)
      << "one unit below the budget must bubble NULL through the ladder";
  EXPECT_TRUE(parser_is_aborted(parser));
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "only the depth diagnostic may exist, no missing-value "
         "recovery may report";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               ("expression nesting is too deep (limit is " +
                std::to_string(minimal - 1u) + ")")
                   .c_str());
  delete_parser(&parser);
}

/**
 * Verifies the dot-split deref-assign reaches the binary ladder whole:
 * "a.*=b" (5 tokens: IDENTIFIER "a", SYMBOL ".", SYMBOL "*", SYMBOL
 * "=", IDENTIFIER "b" — the lexer splits the "*=" after the ".") parses
 * via read_expr_binary into a NODE_TYPE_EXPR_ASSIGN whose
 * EXPR_BINARY_LEFT is a NODE_TYPE_EXPR_DEREF holding host "a" in
 * EXPR_DEREF_HOST, and whose EXPR_BINARY_RIGHT is the identifier "b" —
 * (a.*) = b — with all 5 tokens consumed and no diagnostics.
 */
TEST_F(TestReadExprBinary, DotStarEqualsParsesAsDerefAssign) {
  parser_t *parser = make_parser("a.*=b");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 5u)
      << "\"a.*=b\" must lex to a, '.', '*', '=', b (the '*=' is split)";
  node_t *node = read_expr_binary(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_ASSIGN)
      << "the '=' after the split deref marker must fold as the assign";
  const node_t *deref = node_get_child(node, EXPR_BINARY_LEFT);
  ASSERT_NE(deref, nullptr) << "the deref must fold into the assign's left";
  EXPECT_EQ(node_get_type(deref), NODE_TYPE_EXPR_DEREF);
  EXPECT_TRUE(location_is(node_get_location(deref), "a.*"))
      << "the postfix loop extends the deref span back to the host's "
         "begin";
  const node_t *host = node_get_child(deref, EXPR_DEREF_HOST);
  ASSERT_NE(host, nullptr) << "the postfix loop attaches the host 'a'";
  EXPECT_EQ(node_get_type(host), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(host), "a"));
  const node_t *right = node_get_child(node, EXPR_BINARY_RIGHT);
  ASSERT_NE(right, nullptr);
  EXPECT_EQ(node_get_type(right), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(right), "b"));
  EXPECT_EQ(parser_get_position(parser), 5u)
      << "all five tokens are consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the dot-split addrof plus merged and-assign reaches the
 * ladder whole: "a.&&=b" (5 tokens: IDENTIFIER "a", SYMBOL ".", SYMBOL
 * "&", SYMBOL "&=", IDENTIFIER "b" — the lexer peels one "&" off the
 * "&&=" and keeps "&=" merged) parses via read_expr_binary into a
 * NODE_TYPE_EXPR_AND_ASSIGN ("&=" row of the assign table) whose
 * EXPR_BINARY_LEFT is a NODE_TYPE_EXPR_ADDROF holding host "a" in
 * EXPR_ADDROF_HOST, and whose EXPR_BINARY_RIGHT is the identifier "b"
 * — (a.&) &= b — with all 5 tokens consumed and no diagnostics.
 */
TEST_F(TestReadExprBinary, DotAmpAmpEqualsParsesAsAddrofAndAssign) {
  parser_t *parser = make_parser("a.&&=b");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 5u)
      << "\"a.&&=b\" must lex to a, '.', '&', '&=', b (one '&' peeled, "
         "'&=' merged)";
  node_t *node = read_expr_binary(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_AND_ASSIGN)
      << "the merged '&=' must fold as the and-assign table row";
  const node_t *addrof = node_get_child(node, EXPR_BINARY_LEFT);
  ASSERT_NE(addrof, nullptr) << "the addrof must fold into the left slot";
  EXPECT_EQ(node_get_type(addrof), NODE_TYPE_EXPR_ADDROF);
  EXPECT_TRUE(location_is(node_get_location(addrof), "a.&"))
      << "the postfix loop extends the addrof span back to the host's "
         "begin";
  const node_t *host = node_get_child(addrof, EXPR_ADDROF_HOST);
  ASSERT_NE(host, nullptr) << "the postfix loop attaches the host 'a'";
  EXPECT_EQ(node_get_type(host), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(host), "a"));
  const node_t *right = node_get_child(node, EXPR_BINARY_RIGHT);
  ASSERT_NE(right, nullptr);
  EXPECT_EQ(node_get_type(right), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(right), "b"));
  EXPECT_EQ(parser_get_position(parser), 5u)
      << "all five tokens are consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

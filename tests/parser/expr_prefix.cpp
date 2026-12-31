// Description: Unit tests for the prefix (unary) rule
//              (src/parser/expr_prefix.c): read_expr_prefix loops
//              guarded probe trials of read_expr_plus and then
//              read_expr_neg (each through READ_NODE, so every prefix
//              edge is depth-guarded with the probe/skip/rewind
//              pattern — a failed plus trial shares its probe with the
//              neg trial from the same cursor), then reads one postfix
//              value. Contract under test: a bare value passes through
//              as the postfix node itself; a chain like "+ + a" nests
//              PLUS nodes level by level through EXPR_PLUS_VALUE and
//              every level's span end extends to the value's end;
//              whitespace between prefixes and before the value is
//              skipped; a chain with no value (the stream ends after
//              the pluses) is an intermediate state — the chain node is
//              returned with exactly one "missing value for '+'" and
//              the cursor advances past the consumed pluses; no-match
//              returns NULL with the cursor untouched; an aborted
//              parser short-circuits at the entry and a rejected
//              edge push aborts the whole rule — on the abort path
//              the value edge's READ_NODE_KEEP releases both the
//              callee's half tree and the local chain root, so the
//              reject side leaks nothing and reports only the depth
//              overflow (no missing-value recovery runs).
// Create: 2026-12-29
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/expr_alignof.h"
#include "parser/expr_logical_not.h"
#include "parser/expr_neg.h"
#include "parser/expr_not.h"
#include "parser/expr_plus.h"
#include "parser/expr_sizeof.h"
#include "parser/expr_typeof.h"
#include "parser/expr_postfix.h"
#include "parser/expr_prefix.h"
#include "parser/node.h"
#include "parser/pointer.h"
#include "parser/parser.h"
#include "parser/token.h"
#include <cstdlib>

#include <gtest/gtest.h>

// The counting allocation hooks mirror the TestReadExprPostfix fixture:
// every block is tracked so TearDown can assert every parser/node/err
// block was released (delete_node + delete_parser leak oracle).
// Freeing the chain root proves the nested plus/value attachment
// transfers ownership of the whole tree.
class TestReadExprPrefix : public ::testing::Test {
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

size_t TestReadExprPrefix::_live_blocks = 0;

/**
 * Verifies the bare-value pass-through on "abc" (a single IDENTIFIER):
 * with no prefix matched the rule returns the postfix node itself — a
 * NODE_TYPE_LITERAL_IDENTIFIER spanning "abc", not wrapped in a PLUS —
 * and the cursor consumes exactly the one token. Cross-checked against
 * read_expr_postfix: same type, same span, so the node passes through
 * untouched.
 */
TEST_F(TestReadExprPrefix, BareIdentifierPassesPostfixNodeThrough) {
  parser_t *parser = make_parser("abc");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  node_t *postfix = read_expr_postfix(_allocator, parser);
  ASSERT_NE(postfix, nullptr) << "precondition: 'abc' must match postfix";
  parser_set_position(parser, 0); // Rewind for the rule under test.
  node_t *node = read_expr_prefix(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "a bare operand must match through the prefix rule";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_IDENTIFIER)
      << "no prefix: the postfix node must pass through unwrapped";
  EXPECT_EQ(node_get_type(node), node_get_type(postfix));
  EXPECT_TRUE(location_is(node_get_location(node), "abc"));
  EXPECT_EQ(node_get_location(node)->begin.offset,
            node_get_location(postfix)->begin.offset)
      << "the pass-through node must keep the postfix node's span";
  EXPECT_EQ(node_get_location(node)->end.offset,
            node_get_location(postfix)->end.offset)
      << "the pass-through node must keep the postfix node's span end";
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "only the abc token may be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&postfix);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the bare-literal pass-through on "5" (a single NUMERIC): no
 * prefix matched, so the returned node is the numeric literal itself —
 * same type and span as what read_expr_postfix yields, position 1, no
 * PLUS wrapper, no diagnostics.
 */
TEST_F(TestReadExprPrefix, BareNumericPassesPostfixNodeThrough) {
  parser_t *parser = make_parser("5");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  node_t *node = read_expr_prefix(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_NUMERIC)
      << "no prefix: the numeric literal is the whole expression";
  EXPECT_TRUE(location_is(node_get_location(node), "5"));
  EXPECT_EQ(parser_get_position(parser), 1u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the single-level chain on "+a" (SYMBOL + IDENTIFIER): the
 * root is a NODE_TYPE_EXPR_PLUS whose EXPR_PLUS_VALUE holds the
 * identifier "a", the root's span runs from the '+' to a's end ("+a"),
 * and both tokens are consumed (position 2).
 */
TEST_F(TestReadExprPrefix, SinglePlusPrefixesValue) {
  parser_t *parser = make_parser("+a");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"+a\" must lex to SYMBOL + IDENTIFIER";
  node_t *node = read_expr_prefix(_allocator, parser);
  ASSERT_NE(node, nullptr) << "'+a' must match the prefix rule";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_PLUS);
  const node_t *value = node_get_child(node, EXPR_PLUS_VALUE);
  ASSERT_NE(value, nullptr) << "the value must be attached into the slot";
  EXPECT_EQ(node_get_type(value), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(value), "a"));
  EXPECT_TRUE(location_is(node_get_location(node), "+a"))
      << "the level's span must extend from the '+' to the value's end";
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the whole '+' + operand must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the nested chain on "+ + a" (SYMBOL, WHITESPACE, SYMBOL,
 * WHITESPACE, IDENTIFIER): the first '+' is the root PLUS and its slot
 * holds the second PLUS, whose slot holds the identifier "a"; every
 * level's span end is iteratively extended to the value's end, so both
 * plus levels span "+ + a" and the cursor consumes all 5 tokens.
 */
TEST_F(TestReadExprPrefix, NestedPlusChainExtendsEveryLevelSpan) {
  parser_t *parser = make_parser("+ + a");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 5u)
      << "\"+ + a\" must lex to SYMBOL, WHITESPACE, SYMBOL, WHITESPACE, "
         "IDENTIFIER";
  node_t *node = read_expr_prefix(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_PLUS)
      << "the first '+' must be the outermost prefix level";
  const node_t *inner = node_get_child(node, EXPR_PLUS_VALUE);
  ASSERT_NE(inner, nullptr) << "level 1's slot must hold level 2";
  EXPECT_EQ(node_get_type(inner), NODE_TYPE_EXPR_PLUS);
  const node_t *value = node_get_child(inner, EXPR_PLUS_VALUE);
  ASSERT_NE(value, nullptr) << "level 2's slot must hold the value";
  EXPECT_EQ(node_get_type(value), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(value), "a"));
  EXPECT_TRUE(location_is(node_get_location(node), "+ + a"))
      << "the outer level's span must reach the value's end";
  EXPECT_TRUE(location_is(node_get_location(inner), "+ a"))
      << "the inner level's span must reach the value's end too";
  EXPECT_EQ(parser_get_position(parser), 5u)
      << "both pluses, the whitespace, and the value must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies whitespace between the prefix and the value is skipped: on
 * "+  5" (SYMBOL, WHITESPACE, NUMERIC — the lexer collapses the two
 * spaces into one whitespace token) the value arm skips the whitespace
 * token, the PLUS node slots the numeric literal
 * "5", and the level's span covers the whole "+  5" (the skipped
 * whitespace lies inside the extended span).
 */
TEST_F(TestReadExprPrefix, WhitespaceBeforeValueIsSkipped) {
  parser_t *parser = make_parser("+  5");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"+  5\" must lex to SYMBOL, WHITESPACE(collapsed run), NUMERIC";
  node_t *node = read_expr_prefix(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_PLUS);
  const node_t *value = node_get_child(node, EXPR_PLUS_VALUE);
  ASSERT_NE(value, nullptr);
  EXPECT_EQ(node_get_type(value), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_TRUE(location_is(node_get_location(value), "5"));
  EXPECT_TRUE(location_is(node_get_location(node), "+  5"))
      << "the extended span must include the skipped whitespace";
  EXPECT_EQ(parser_get_position(parser), 3u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the chain-without-value intermediate state at the end of the
 * stream: on "+" (a single SYMBOL) the plus is consumed and the PLUS
 * node is still returned so parsing keeps stepping, with exactly one
 * "missing value for '+'" diagnostic spanning the consumed '+'; the
 * cursor advances past the plus (position 1), and the value slot stays
 * empty.
 */
TEST_F(TestReadExprPrefix, TrailingPlusReportsMissingValue) {
  parser_t *parser = make_parser("+");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  node_t *node = read_expr_prefix(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "intermediate state: the chain node must be returned";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_PLUS);
  EXPECT_EQ(node_get_child(node, EXPR_PLUS_VALUE), nullptr)
      << "no value followed the plus: the slot stays empty";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly one missing-value diagnostic must be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing value for '+'");
  EXPECT_TRUE(location_is(err_get_location(err), "+"))
      << "the diagnostic's span must cover the consumed '+'";
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the '+' is consumed: the cursor advances past it";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the two-level chain without a value: on "+ +" (SYMBOL,
 * WHITESPACE, SYMBOL) both pluses are consumed and chained (level 1's
 * slot holds level 2, level 2's slot stays empty), and the single
 * "missing value for '+'" diagnostic spans from the head plus to the
 * tail plus's end ("+ +"), proving the chain-head-to-tail span; the
 * cursor advances past both pluses (position 3).
 */
TEST_F(TestReadExprPrefix, DoubleTrailingPlusChainsAndReportsOnce) {
  parser_t *parser = make_parser("+ +");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"+ +\" must lex to SYMBOL, WHITESPACE, SYMBOL";
  node_t *node = read_expr_prefix(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "intermediate state: the chain node must be returned";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_PLUS);
  const node_t *inner = node_get_child(node, EXPR_PLUS_VALUE);
  ASSERT_NE(inner, nullptr) << "the two pluses must be chained";
  EXPECT_EQ(node_get_type(inner), NODE_TYPE_EXPR_PLUS);
  EXPECT_EQ(node_get_child(inner, EXPR_PLUS_VALUE), nullptr)
      << "no value: the innermost slot stays empty";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "the whole chain reports one missing value, not one per level";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing value for '+'");
  EXPECT_TRUE(location_is(err_get_location(err), "+ +"))
      << "the diagnostic's span must run from the head '+' to the tail "
         "'+' end";
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "both pluses and the whitespace are consumed";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the single-level NEG chain on "-a" (SYMBOL + IDENTIFIER):
 * the plus trial fails and the neg trial matches the '-', so the root
 * is a NODE_TYPE_EXPR_NEG whose EXPR_NEG_VALUE holds the identifier
 * "a", the root's span runs from the '-' to a's end ("-a"), and both
 * tokens are consumed (position 2).
 */
TEST_F(TestReadExprPrefix, NegSinglePrefixesValue) {
  parser_t *parser = make_parser("-a");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"-a\" must lex to SYMBOL + IDENTIFIER";
  node_t *node = read_expr_prefix(_allocator, parser);
  ASSERT_NE(node, nullptr) << "'-a' must match the prefix rule";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_NEG);
  const node_t *value = node_get_child(node, EXPR_NEG_VALUE);
  ASSERT_NE(value, nullptr) << "the value must be attached into the slot";
  EXPECT_EQ(node_get_type(value), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(value), "a"));
  EXPECT_TRUE(location_is(node_get_location(node), "-a"))
      << "the level's span must extend from the '-' to the value's end";
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the whole '-' + operand must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the "*" at the value start routes through the pointer arm
 * (historical note: this test was NoMatchOnStarReturnsNullZeroConsume
 * and asserted a full no-match on "*a" — that premise is now
 * intentionally overturned by the "*type" pointer rule): on "*a"
 * (SYMBOL + IDENTIFIER) the plus probe fails, the neg probe fails
 * ('*' is not a prefix), but the postfix value read now claims the
 * "*" through read_expr_value's pointer disjunct and finishes the "a"
 * as the pointee, so read_expr_prefix returns the pass-through
 * NODE_TYPE_POINTER node (unwrapped: no PLUS/NEG level) whose
 * POINTER_TYPE slot holds the identifier "a", spanning the whole
 * "*a", with both tokens consumed and no diagnostics.
 */
TEST_F(TestReadExprPrefix, LeadingStarBuildsPointerThroughValueArm) {
  parser_t *parser = make_parser("*a");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"*a\" must lex to SYMBOL + IDENTIFIER";
  node_t *node = read_expr_prefix(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the '*' must be claimed by the value layer's pointer arm, no "
         "longer a no-match";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_POINTER)
      << "no prefix matched: the pointer node must pass through "
         "unwrapped";
  const node_t *type = node_get_child(node, POINTER_TYPE);
  ASSERT_NE(type, nullptr) << "the pointee identifier must be attached";
  EXPECT_EQ(node_get_type(type), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(type), "a"));
  EXPECT_TRUE(location_is(node_get_location(node), "*a"))
      << "the pointer's span must run from the '*' to the type's end";
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the whole '*a' must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a well-formed pointer start is not an error and must not "
         "report";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the aborted entry short-circuit: after a rejected push sets
 * the abort flag, read_expr_prefix on "+a" (which would otherwise
 * match the plus and the operand) returns NULL without consuming any
 * token and without adding any diagnostic — the entry probe must bail
 * out before the plus trial or the value read ever run.
 */
TEST_F(TestReadExprPrefix, AbortedEntryShortCircuitsSilently) {
  parser_t *parser = make_parser("+a");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u);
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_FALSE(parser_push_stack(parser, loc))  // depth 0: 0 + 1 >= 1
      << "the first push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_expr_prefix(_allocator, parser), nullptr)
      << "an aborted parser must short-circuit at the prefix entry, "
         "even though '+a' would otherwise match";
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
         "\"missing value for '+'\" was reported";
  delete_parser(&parser);
}

/**
 * Verifies the depth guard on the plus probe edge itself: with
 * max_depth 1 and a fresh (not aborted) parser over "+ a", the first
 * READ_NODE(read_expr_plus) push fails (depth 0 + 1 >= 1), which
 * returns NULL from the rule immediately and aborts the parser — the
 * sole diagnostic is the depth guard's, no token is consumed, and the
 * missing-value recovery never runs.
 */
TEST_F(TestReadExprPrefix, DepthGuardAbortsOnPlusEdge) {
  parser_t *parser = make_parser("+ a");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"+ a\" must lex to SYMBOL, WHITESPACE, IDENTIFIER";
  parser_set_max_depth(parser, 1);
  EXPECT_EQ(read_expr_prefix(_allocator, parser), nullptr)
      << "the rejected plus-edge push must return NULL from the rule";
  EXPECT_TRUE(parser_is_aborted(parser))
      << "the rejected push must abort the parser";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "the aborted edge must not consume any token";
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
 * Verifies the mixed chain on "-+a" (SYMBOL, SYMBOL, IDENTIFIER): the
 * neg trial matches the '-' first, then the plus trial matches the '+'
 * on the next round, so the root is a NODE_TYPE_EXPR_NEG whose
 * EXPR_NEG_VALUE holds a NODE_TYPE_EXPR_PLUS whose EXPR_PLUS_VALUE
 * holds the identifier "a" — each level slots into its own kind's
 * slot, and every level's span end extends to the value's end (the NEG
 * spans "-+a", the inner PLUS spans "+a"); all 3 tokens are consumed.
 */
TEST_F(TestReadExprPrefix, MixedNegPlusChainSlotsEachKind) {
  parser_t *parser = make_parser("-+a");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"-+a\" must lex to SYMBOL, SYMBOL, IDENTIFIER";
  node_t *node = read_expr_prefix(_allocator, parser);
  ASSERT_NE(node, nullptr) << "'-+a' must match the prefix rule";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_NEG)
      << "the '-' must be the outermost prefix level";
  const node_t *inner = node_get_child(node, EXPR_NEG_VALUE);
  ASSERT_NE(inner, nullptr) << "the NEG level's slot must hold the PLUS";
  EXPECT_EQ(node_get_type(inner), NODE_TYPE_EXPR_PLUS);
  const node_t *value = node_get_child(inner, EXPR_PLUS_VALUE);
  ASSERT_NE(value, nullptr) << "the PLUS level's slot must hold the value";
  EXPECT_EQ(node_get_type(value), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(value), "a"));
  EXPECT_TRUE(location_is(node_get_location(inner), "+a"))
      << "the inner PLUS span must reach the value's end";
  EXPECT_TRUE(location_is(node_get_location(node), "-+a"))
      << "the outer NEG span must reach the value's end";
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "both operators and the value must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the mirrored mixed chain on "+-a" (SYMBOL, SYMBOL,
 * IDENTIFIER): the plus trial matches the '+' first, then the neg
 * trial matches the '-', so the root is a NODE_TYPE_EXPR_PLUS whose
 * EXPR_PLUS_VALUE holds a NODE_TYPE_EXPR_NEG whose EXPR_NEG_VALUE
 * holds the identifier "a"; every level's span end extends to the
 * value's end (the PLUS spans "+-a", the inner NEG spans "-a"); all 3
 * tokens are consumed.
 */
TEST_F(TestReadExprPrefix, MixedPlusNegChainSlotsEachKind) {
  parser_t *parser = make_parser("+-a");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"+-a\" must lex to SYMBOL, SYMBOL, IDENTIFIER";
  node_t *node = read_expr_prefix(_allocator, parser);
  ASSERT_NE(node, nullptr) << "'+-a' must match the prefix rule";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_PLUS)
      << "the '+' must be the outermost prefix level";
  const node_t *inner = node_get_child(node, EXPR_PLUS_VALUE);
  ASSERT_NE(inner, nullptr) << "the PLUS level's slot must hold the NEG";
  EXPECT_EQ(node_get_type(inner), NODE_TYPE_EXPR_NEG);
  const node_t *value = node_get_child(inner, EXPR_NEG_VALUE);
  ASSERT_NE(value, nullptr) << "the NEG level's slot must hold the value";
  EXPECT_EQ(node_get_type(value), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(value), "a"));
  EXPECT_TRUE(location_is(node_get_location(inner), "-a"))
      << "the inner NEG span must reach the value's end";
  EXPECT_TRUE(location_is(node_get_location(node), "+-a"))
      << "the outer PLUS span must reach the value's end";
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "both operators and the value must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the double-negation chain on "--a" (SYMBOL, SYMBOL,
 * IDENTIFIER): both '-' trials match, so the root is a NODE_TYPE_EXPR_NEG
 * whose EXPR_NEG_VALUE holds a second NODE_TYPE_EXPR_NEG whose
 * EXPR_NEG_VALUE holds the identifier "a"; every level's span end
 * extends to the value's end (root spans "--a", inner spans "-a"); all
 * 3 tokens are consumed.
 */
TEST_F(TestReadExprPrefix, DoubleNegChainNestsTwoLevels) {
  parser_t *parser = make_parser("--a");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"--a\" must lex to SYMBOL, SYMBOL, IDENTIFIER";
  node_t *node = read_expr_prefix(_allocator, parser);
  ASSERT_NE(node, nullptr) << "'--a' must match the prefix rule";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_NEG)
      << "the first '-' must be the outermost prefix level";
  const node_t *inner = node_get_child(node, EXPR_NEG_VALUE);
  ASSERT_NE(inner, nullptr) << "the outer NEG's slot must hold the inner";
  EXPECT_EQ(node_get_type(inner), NODE_TYPE_EXPR_NEG);
  const node_t *value = node_get_child(inner, EXPR_NEG_VALUE);
  ASSERT_NE(value, nullptr) << "the inner NEG's slot must hold the value";
  EXPECT_EQ(node_get_type(value), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(value), "a"));
  EXPECT_TRUE(location_is(node_get_location(inner), "-a"))
      << "the inner NEG span must reach the value's end";
  EXPECT_TRUE(location_is(node_get_location(node), "--a"))
      << "the outer NEG span must reach the value's end";
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "both minuses and the value must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies whitespace between the neg prefix and the value is skipped:
 * on "-  5" (SYMBOL, WHITESPACE, NUMERIC — the lexer collapses the two
 * spaces into one whitespace token) the value arm skips the whitespace
 * token, the NEG node slots the numeric literal "5", and the level's
 * span covers the whole "-  5" (the skipped whitespace lies inside the
 * extended span).
 */
TEST_F(TestReadExprPrefix, WhitespaceAfterNegIsSkippedBeforeValue) {
  parser_t *parser = make_parser("-  5");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"-  5\" must lex to SYMBOL, WHITESPACE(collapsed run), NUMERIC";
  node_t *node = read_expr_prefix(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_NEG);
  const node_t *value = node_get_child(node, EXPR_NEG_VALUE);
  ASSERT_NE(value, nullptr);
  EXPECT_EQ(node_get_type(value), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_TRUE(location_is(node_get_location(value), "5"));
  EXPECT_TRUE(location_is(node_get_location(node), "-  5"))
      << "the extended span must include the skipped whitespace";
  EXPECT_EQ(parser_get_position(parser), 3u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the chain-without-value intermediate state at the end of the
 * stream: on "-" (a single SYMBOL) the minus is consumed and the NEG
 * node is still returned so parsing keeps stepping, with exactly one
 * "missing value for '-'" diagnostic spanning the consumed '-'; the
 * cursor advances past the minus (position 1), and the value slot stays
 * empty.
 */
TEST_F(TestReadExprPrefix, TrailingNegReportsMissingValue) {
  parser_t *parser = make_parser("-");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  node_t *node = read_expr_prefix(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "intermediate state: the chain node must be returned";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_NEG);
  EXPECT_EQ(node_get_child(node, EXPR_NEG_VALUE), nullptr)
      << "no value followed the minus: the slot stays empty";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly one missing-value diagnostic must be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing value for '-'");
  EXPECT_TRUE(location_is(err_get_location(err), "-"))
      << "the diagnostic's span must cover the consumed '-'";
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the '-' is consumed: the cursor advances past it";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the mixed chain without a value: on "+ -" (SYMBOL,
 * WHITESPACE, SYMBOL) the plus and the minus are consumed and chained
 * (the PLUS's EXPR_PLUS_VALUE holds the NEG, whose EXPR_NEG_VALUE
 * stays empty), and the single "missing value for '-'" diagnostic —
 * named after the chain TAIL's kind, not the head — spans from the
 * head plus to the tail minus's end ("+ -"); the cursor advances past
 * both operators (position 3).
 */
TEST_F(TestReadExprPrefix, MixedTrailingChainNamesTailOperator) {
  parser_t *parser = make_parser("+ -");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"+ -\" must lex to SYMBOL, WHITESPACE, SYMBOL";
  node_t *node = read_expr_prefix(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "intermediate state: the chain node must be returned";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_PLUS)
      << "the head '+' must be the outermost level";
  const node_t *inner = node_get_child(node, EXPR_PLUS_VALUE);
  ASSERT_NE(inner, nullptr) << "the plus and minus must be chained";
  EXPECT_EQ(node_get_type(inner), NODE_TYPE_EXPR_NEG);
  EXPECT_EQ(node_get_child(inner, EXPR_NEG_VALUE), nullptr)
      << "no value: the innermost slot stays empty";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "the whole chain reports one missing value, not one per level";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing value for '-'")
      << "the message must name the tail '-' operator, not the head '+'";
  EXPECT_TRUE(location_is(err_get_location(err), "+ -"))
      << "the diagnostic's span must run from the head '+' to the tail "
         "'-' end";
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "both operators and the whitespace are consumed";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the single-level NOT chain on "~a" (SYMBOL + IDENTIFIER):
 * the bitwise-not trial in the kind table matches the '~', so the root
 * is a NODE_TYPE_EXPR_NOT whose EXPR_NOT_VALUE holds the identifier
 * "a", the root's span runs from the '~' to a's end ("~a"), and both
 * tokens are consumed (position 2).
 */
TEST_F(TestReadExprPrefix, TildeSinglePrefixesValue) {
  parser_t *parser = make_parser("~a");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"~a\" must lex to SYMBOL + IDENTIFIER";
  node_t *node = read_expr_prefix(_allocator, parser);
  ASSERT_NE(node, nullptr) << "'~a' must match the prefix rule";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_NOT);
  const node_t *value = node_get_child(node, EXPR_NOT_VALUE);
  ASSERT_NE(value, nullptr) << "the value must be attached into the slot";
  EXPECT_EQ(node_get_type(value), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(value), "a"));
  EXPECT_TRUE(location_is(node_get_location(node), "~a"))
      << "the level's span must extend from the '~' to the value's end";
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the whole '~' + operand must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the single-level LOGICAL_NOT chain on "!b" (SYMBOL +
 * IDENTIFIER): the logical-not trial in the kind table matches the
 * '!', so the root is a NODE_TYPE_EXPR_LOGICAL_NOT whose
 * EXPR_LOGICAL_NOT_VALUE holds the identifier "b", the root's span
 * runs from the '!' to b's end ("!b"), and both tokens are consumed
 * (position 2).
 */
TEST_F(TestReadExprPrefix, BangSinglePrefixesValue) {
  parser_t *parser = make_parser("!b");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"!b\" must lex to SYMBOL + IDENTIFIER";
  node_t *node = read_expr_prefix(_allocator, parser);
  ASSERT_NE(node, nullptr) << "'!b' must match the prefix rule";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_LOGICAL_NOT);
  const node_t *value = node_get_child(node, EXPR_LOGICAL_NOT_VALUE);
  ASSERT_NE(value, nullptr) << "the value must be attached into the slot";
  EXPECT_EQ(node_get_type(value), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(value), "b"));
  EXPECT_TRUE(location_is(node_get_location(node), "!b"))
      << "the level's span must extend from the '!' to the value's end";
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the whole '!' + operand must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the single-level SIZEOF chain on "#sizeof 5" (BUILTIN,
 * WHITESPACE, NUMERIC): the sizeof trial in the kind table matches the
 * '#sizeof' builtin, the value arm skips the whitespace, and the root
 * is a NODE_TYPE_EXPR_SIZEOF whose EXPR_SIZEOF_VALUE holds the numeric
 * literal "5"; the root's span covers the whole "#sizeof 5" (the
 * skipped whitespace lies inside the extended span) and all 3 tokens
 * are consumed.
 */
TEST_F(TestReadExprPrefix, SizeofSinglePrefixesNumericValue) {
  parser_t *parser = make_parser("#sizeof 5");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"#sizeof 5\" must lex to BUILTIN, WHITESPACE, NUMERIC";
  node_t *node = read_expr_prefix(_allocator, parser);
  ASSERT_NE(node, nullptr) << "'#sizeof 5' must match the prefix rule";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_SIZEOF);
  const node_t *value = node_get_child(node, EXPR_SIZEOF_VALUE);
  ASSERT_NE(value, nullptr) << "the value must be attached into the slot";
  EXPECT_EQ(node_get_type(value), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_TRUE(location_is(node_get_location(value), "5"));
  EXPECT_TRUE(location_is(node_get_location(node), "#sizeof 5"))
      << "the level's span must extend from the '#sizeof' to the "
         "value's end";
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "the builtin, the whitespace, and the value must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the single-level ALIGNOF chain on "#alignof x" (BUILTIN,
 * WHITESPACE, IDENTIFIER): the alignof trial in the kind table matches
 * the '#alignof' builtin, the value arm skips the whitespace, and the
 * root is a NODE_TYPE_EXPR_ALIGNOF whose EXPR_ALIGNOF_VALUE holds the
 * identifier "x"; the root's span covers the whole "#alignof x" and
 * all 3 tokens are consumed.
 */
TEST_F(TestReadExprPrefix, AlignofSinglePrefixesIdentifierValue) {
  parser_t *parser = make_parser("#alignof x");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"#alignof x\" must lex to BUILTIN, WHITESPACE, IDENTIFIER";
  node_t *node = read_expr_prefix(_allocator, parser);
  ASSERT_NE(node, nullptr) << "'#alignof x' must match the prefix rule";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_ALIGNOF);
  const node_t *value = node_get_child(node, EXPR_ALIGNOF_VALUE);
  ASSERT_NE(value, nullptr) << "the value must be attached into the slot";
  EXPECT_EQ(node_get_type(value), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(value), "x"));
  EXPECT_TRUE(location_is(node_get_location(node), "#alignof x"))
      << "the level's span must extend from the '#alignof' to the "
         "value's end";
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "the builtin, the whitespace, and the value must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the single-level TYPEOF chain on "#typeof y" (BUILTIN,
 * WHITESPACE, IDENTIFIER): the typeof trial in the kind table matches
 * the '#typeof' builtin, the value arm skips the whitespace, and the
 * root is a NODE_TYPE_EXPR_TYPEOF whose EXPR_TYPEOF_VALUE holds the
 * identifier "y"; the root's span covers the whole "#typeof y" and all
 * 3 tokens are consumed.
 */
TEST_F(TestReadExprPrefix, TypeofSinglePrefixesIdentifierValue) {
  parser_t *parser = make_parser("#typeof y");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"#typeof y\" must lex to BUILTIN, WHITESPACE, IDENTIFIER";
  node_t *node = read_expr_prefix(_allocator, parser);
  ASSERT_NE(node, nullptr) << "'#typeof y' must match the prefix rule";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_TYPEOF);
  const node_t *value = node_get_child(node, EXPR_TYPEOF_VALUE);
  ASSERT_NE(value, nullptr) << "the value must be attached into the slot";
  EXPECT_EQ(node_get_type(value), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(value), "y"));
  EXPECT_TRUE(location_is(node_get_location(node), "#typeof y"))
      << "the level's span must extend from the '#typeof' to the "
         "value's end";
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "the builtin, the whitespace, and the value must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the cross-table mixed chain on "!~#typeof a" (SYMBOL,
 * SYMBOL, BUILTIN, WHITESPACE, IDENTIFIER): the logical-not, not, and
 * typeof trials match in sequence, so the root is a
 * NODE_TYPE_EXPR_LOGICAL_NOT whose EXPR_LOGICAL_NOT_VALUE holds a
 * NODE_TYPE_EXPR_NOT whose EXPR_NOT_VALUE holds a
 * NODE_TYPE_EXPR_TYPEOF whose EXPR_TYPEOF_VALUE holds the identifier
 * "a" — each level slots into its own kind's slot, and every level's
 * span end extends to the value's end (the LOGICAL_NOT spans
 * "!~#typeof a", the NOT spans "~#typeof a", the TYPEOF spans
 * "#typeof a"); all 5 tokens are consumed.
 */
TEST_F(TestReadExprPrefix, MixedBangTildeTypeofChainSlotsEachKind) {
  parser_t *parser = make_parser("!~#typeof a");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 5u)
      << "\"!~#typeof a\" must lex to SYMBOL, SYMBOL, BUILTIN, "
         "WHITESPACE, IDENTIFIER";
  node_t *node = read_expr_prefix(_allocator, parser);
  ASSERT_NE(node, nullptr) << "'!~#typeof a' must match the prefix rule";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_LOGICAL_NOT)
      << "the '!' must be the outermost prefix level";
  const node_t *not_node = node_get_child(node, EXPR_LOGICAL_NOT_VALUE);
  ASSERT_NE(not_node, nullptr)
      << "the LOGICAL_NOT level's slot must hold the NOT";
  EXPECT_EQ(node_get_type(not_node), NODE_TYPE_EXPR_NOT);
  const node_t *typeof_node = node_get_child(not_node, EXPR_NOT_VALUE);
  ASSERT_NE(typeof_node, nullptr)
      << "the NOT level's slot must hold the TYPEOF";
  EXPECT_EQ(node_get_type(typeof_node), NODE_TYPE_EXPR_TYPEOF);
  const node_t *value = node_get_child(typeof_node, EXPR_TYPEOF_VALUE);
  ASSERT_NE(value, nullptr)
      << "the TYPEOF level's slot must hold the value";
  EXPECT_EQ(node_get_type(value), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(value), "a"));
  EXPECT_TRUE(location_is(node_get_location(typeof_node), "#typeof a"))
      << "the TYPEOF span must reach the value's end";
  EXPECT_TRUE(location_is(node_get_location(not_node), "~#typeof a"))
      << "the NOT span must reach the value's end";
  EXPECT_TRUE(location_is(node_get_location(node), "!~#typeof a"))
      << "the LOGICAL_NOT span must reach the value's end";
  EXPECT_EQ(parser_get_position(parser), 5u)
      << "both symbols, the builtin, the whitespace, and the value must "
         "be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the trailing-#sizeof intermediate state at the end of the
 * stream: on "#sizeof" (a single BUILTIN) the builtin is consumed and
 * the SIZEOF node is still returned so parsing keeps stepping, with
 * exactly one "missing value for '#sizeof'" diagnostic (the kind
 * table's name for the chain tail) spanning the consumed builtin; the
 * cursor advances past it (position 1), and the value slot stays
 * empty.
 */
TEST_F(TestReadExprPrefix, TrailingSizeofReportsMissingValue) {
  parser_t *parser = make_parser("#sizeof");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  node_t *node = read_expr_prefix(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "intermediate state: the chain node must be returned";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_SIZEOF);
  EXPECT_EQ(node_get_child(node, EXPR_SIZEOF_VALUE), nullptr)
      << "no value followed the builtin: the slot stays empty";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly one missing-value diagnostic must be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing value for '#sizeof'");
  EXPECT_TRUE(location_is(err_get_location(err), "#sizeof"))
      << "the diagnostic's span must cover the consumed '#sizeof'";
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the '#sizeof' is consumed: the cursor advances past it";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the depth-abort reject on the value edge with a chain
 * attached (the READ_NODE_KEEP keep path): on "~~a" with max_depth 2
 * the two '~' trials fit their single-level pushes, so the NOT chain
 * is built, but the value edge's postfix descent trips the guard one
 * level deeper — the value edge's READ_NODE_KEEP releases BOTH the
 * callee's half-built tree and the keep (the two-level NOT chain)
 * before returning NULL, read_expr_prefix bubbles NULL without any
 * "missing value" recovery, and the ONLY diagnostic is the depth
 * guard's own. The leak sentinel in TearDown proves the chain was
 * released, not orphaned.
 */
TEST_F(TestReadExprPrefix, DepthRejectOnValueEdgeReleasesBuiltChain) {
  parser_t *parser = make_parser("~~a");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"~~a\" must lex to SYMBOL, SYMBOL, IDENTIFIER";
  parser_set_max_depth(parser, 2);
  EXPECT_EQ(read_expr_prefix(_allocator, parser), nullptr)
      << "the rejected value descent must bubble NULL";
  EXPECT_TRUE(parser_is_aborted(parser))
      << "the guard trip inside the value edge must abort the parser";
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the two '~' were legitimately consumed while the chain built; "
         "the abort inside the value descent may not rewind them";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "only the depth diagnostic may exist, no missing-value "
         "recovery may report";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "expression nesting is too deep (limit is 2)");
  delete_parser(&parser);
}

/**
 * Verifies the depth-abort reject on the very first trial push (the
 * READ_NODE_KEEP keep path with keep still NULL): on "a" with
 * max_depth 1 the first trial probe's push is rejected before any
 * prefix matches, so every remaining trial short-circuits on the
 * already-aborted parser with keep=NULL throughout (deleting NULL
 * must stay safe) — read_expr_prefix returns NULL with the cursor
 * untouched, one depth diagnostic, and no missing-value report.
 */
TEST_F(TestReadExprPrefix, DepthRejectOnFirstTrialWithNullKeepIsSafe) {
  parser_t *parser = make_parser("a");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  parser_set_max_depth(parser, 1);
  EXPECT_EQ(read_expr_prefix(_allocator, parser), nullptr)
      << "the rejected first-trial push must bubble NULL";
  EXPECT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "the abort must not consume any token";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "only the depth diagnostic may exist";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "expression nesting is too deep (limit is 1)");
  delete_parser(&parser);
}

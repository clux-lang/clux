// Description: Unit tests for the boolean literal grammar rule reader
//              (src/parser/literal_bool.c): the two-state reader
//              contract — match ("true"/"false" KEYWORD at the cursor)
//              consumes exactly one token and returns a
//              NODE_TYPE_LITERAL_BOOL node spanning it, with no
//              children and no diagnostics; no match (any other token
//              or an exhausted stream) returns NULL without moving the
//              cursor. There is no error state: a bool keyword is
//              always valid, so no case may report diagnostics.
// Create: 2026-12-28
#include "core/allocator.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/literal_bool.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"
#include <cstdlib>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// The counting allocation hooks live inside the fixture below: every
// block is tracked so TearDown can assert every parser/node block was
// released (delete_node + delete_parser leak oracle).
class TestReadLiteralBool : public ::testing::Test {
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
        << "every parser/node block must have been released";
  }

  // Creates a parser over @p source with a stable borrowed filename.
  parser_t *make_parser(const char *source) {
    parser_t *parser = create_parser(_allocator, "test.clx", source);
    EXPECT_NE(parser, nullptr);
    return parser;
  }
};

size_t TestReadLiteralBool::_live_blocks = 0;

/**
 * Verifies the match path for "true": a single KEYWORD token is
 * consumed (position 0 to 1) and the reader returns a
 * NODE_TYPE_LITERAL_BOOL node whose span covers exactly "true", with
 * an empty children view, no child slot, and no diagnostics.
 */
TEST_F(TestReadLiteralBool, MatchTrueConsumesKeywordAsBoolNode) {
  parser_t *parser = make_parser("true");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "\"true\" must lex to a single KEYWORD token";
  node_t *node = read_literal_bool(_allocator, parser);
  ASSERT_NE(node, nullptr) << "the true keyword at the cursor must match";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_BOOL);
  EXPECT_TRUE(location_is(node_get_location(node), "true"))
      << "the node's span must cover exactly \"true\"";
  EXPECT_EQ(vec_get_size(node_get_children(node)), 0u)
      << "a bool literal node has no children";
  EXPECT_EQ(node_get_child(node, 0), nullptr)
      << "slot 0 must be empty on a bool literal node";
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "a bool match must consume exactly one token";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a valid bool literal must not report anything";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the match path for "false": same contract as "true" — one
 * KEYWORD token consumed (position 0 to 1), a NODE_TYPE_LITERAL_BOOL
 * node spanning exactly "false", no children, no diagnostics.
 */
TEST_F(TestReadLiteralBool, MatchFalseConsumesKeywordAsBoolNode) {
  parser_t *parser = make_parser("false");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "\"false\" must lex to a single KEYWORD token";
  node_t *node = read_literal_bool(_allocator, parser);
  ASSERT_NE(node, nullptr) << "the false keyword at the cursor must match";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_BOOL);
  EXPECT_TRUE(location_is(node_get_location(node), "false"))
      << "the node's span must cover exactly \"false\"";
  EXPECT_EQ(vec_get_size(node_get_children(node)), 0u)
      << "a bool literal node has no children";
  EXPECT_EQ(node_get_child(node, 0), nullptr);
  EXPECT_EQ(parser_get_position(parser), 1u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the no-match path on an IDENTIFIER: with the cursor on
 * "abc" the reader returns NULL, the cursor stays at slot 0, and no
 * diagnostic is reported (a no-match is not an error in this rule).
 */
TEST_F(TestReadLiteralBool, NoMatchIdentifierKeepsCursor) {
  parser_t *parser = make_parser("abc");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  EXPECT_EQ(read_literal_bool(_allocator, parser), nullptr)
      << "an IDENTIFIER must not match the bool literal rule";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "a no-match must not move the cursor";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a no-match must not report a diagnostic";
  delete_parser(&parser);
}

/**
 * Verifies the no-match path on a non-bool KEYWORD: "var" lexes to a
 * KEYWORD token but is neither "true" nor "false", so the reader
 * returns NULL with the cursor untouched at slot 0.
 */
TEST_F(TestReadLiteralBool, NoMatchNonBoolKeywordKeepsCursor) {
  parser_t *parser = make_parser("var");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_KEYWORD)
      << "precondition: \"var\" must lex as a KEYWORD";
  EXPECT_EQ(read_literal_bool(_allocator, parser), nullptr)
      << "a KEYWORD that is not true/false must not match";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "a non-bool keyword must not move the cursor";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the no-match path on other literal token kinds: a NUMERIC
 * ("123"), a STRING ("\"hi\""), and a CHAR ("'c'") at the cursor each
 * make the reader return NULL with the cursor still at slot 0.
 */
TEST_F(TestReadLiteralBool, NoMatchOtherLiteralsKeepsCursor) {
  const std::vector<std::string> sources = {"123", "\"hi\"", "'c'"};
  for (const std::string &source : sources) {
    parser_t *parser = make_parser(source.c_str());
    ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
        << "each candidate must lex to one token: " << source;
    EXPECT_EQ(read_literal_bool(_allocator, parser), nullptr)
        << "a non-keyword literal must not match: " << source;
    EXPECT_EQ(parser_get_position(parser), 0u) << source;
    delete_parser(&parser);
  }
}

/**
 * Verifies the no-match path at an exhausted stream: after clamping
 * the cursor past the last token (peek(0) NULL), the reader returns
 * NULL without crashing and the cursor stays at the clamped position.
 */
TEST_F(TestReadLiteralBool, NoMatchAtExhaustedStream) {
  parser_t *parser = make_parser("true");
  parser_next(parser, SIZE_MAX); // Clamp the cursor to the token count.
  const size_t clamped = parser_get_position(parser);
  EXPECT_EQ(parser_peek(parser, 0), nullptr)
      << "precondition: the stream must be exhausted";
  EXPECT_EQ(read_literal_bool(_allocator, parser), nullptr)
      << "an exhausted stream must not match";
  EXPECT_EQ(parser_get_position(parser), clamped)
      << "an end-of-stream no-match must not move the cursor";
  delete_parser(&parser);
}

/**
 * Verifies a match consumes only the bool token: in "true var"
 * (KEYWORD, WHITESPACE, KEYWORD) the reader consumes exactly "true"
 * (position 0 to 1) and leaves the "var" keyword (peek(1) from the new
 * cursor) untouched for the caller.
 */
TEST_F(TestReadLiteralBool, MatchLeavesTrailingTokenForCaller) {
  parser_t *parser = make_parser("true var");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"true var\" must lex to KEYWORD, WHITESPACE, KEYWORD";
  node_t *node = read_literal_bool(_allocator, parser);
  ASSERT_NE(node, nullptr) << "the leading true keyword must match";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_BOOL);
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "only the bool token may be consumed";
  const token_t *keyword = parser_peek(parser, 1);
  ASSERT_NE(keyword, nullptr) << "the var keyword must stay for the caller";
  EXPECT_EQ(token_get_type(keyword), TOKEN_TYPE_KEYWORD);
  EXPECT_TRUE(location_is(token_get_location(keyword), "var"))
      << "the unconsumed token must still be the var keyword";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies two consecutive bool reads: in "true false" (KEYWORD,
 * WHITESPACE, KEYWORD) the first read consumes "true" (position 0 to
 * 1), a whitespace hop lands on "false", and the second read consumes
 * it (position 2 to 3); each node carries its own keyword's span.
 */
TEST_F(TestReadLiteralBool, ConsecutiveMatchesSpanIndependent) {
  parser_t *parser = make_parser("true false");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"true false\" must lex to KEYWORD, WHITESPACE, KEYWORD";
  node_t *first = read_literal_bool(_allocator, parser);
  ASSERT_NE(first, nullptr) << "the leading true keyword must match";
  EXPECT_EQ(node_get_type(first), NODE_TYPE_LITERAL_BOOL);
  EXPECT_TRUE(location_is(node_get_location(first), "true"))
      << "the first node's span must cover \"true\"";
  EXPECT_EQ(parser_get_position(parser), 1u);
  parser_next(parser, 1); // Skip the whitespace between the keywords.
  ASSERT_EQ(parser_get_position(parser), 2u);
  node_t *second = read_literal_bool(_allocator, parser);
  ASSERT_NE(second, nullptr) << "the false keyword must match after the hop";
  EXPECT_EQ(node_get_type(second), NODE_TYPE_LITERAL_BOOL);
  EXPECT_TRUE(location_is(node_get_location(second), "false"))
      << "the second node's span must cover \"false\"";
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "the second read must consume the false keyword";
  delete_node(&first);
  delete_node(&second);
  delete_parser(&parser);
}

/**
 * Verifies a bool match followed by a non-bool literal: in "true 123"
 * the reader consumes "true" (position 0 to 1), and a second read at
 * the NUMERIC token returns NULL with the cursor left at slot 1 —
 * the numeric stays for whichever rule can consume it.
 */
TEST_F(TestReadLiteralBool, MatchFollowedByNumericToken) {
  parser_t *parser = make_parser("true 123");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"true 123\" must lex to KEYWORD, WHITESPACE, NUMERIC";
  node_t *node = read_literal_bool(_allocator, parser);
  ASSERT_NE(node, nullptr) << "the leading true keyword must match";
  EXPECT_EQ(parser_get_position(parser), 1u);
  parser_next(parser, 1); // Skip the whitespace onto the NUMERIC.
  ASSERT_EQ(parser_get_position(parser), 2u);
  EXPECT_EQ(read_literal_bool(_allocator, parser), nullptr)
      << "a NUMERIC must not match the bool literal rule";
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the no-match on the numeric must not move the cursor";
  EXPECT_TRUE(location_is(node_get_location(node), "true"))
      << "the true node's span is unaffected by the second read";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the aborted entry short-circuit: after a rejected push sets
 * the abort flag (exactly one depth diagnostic), read_literal_bool
 * returns NULL without matching the "true" keyword, without moving the
 * cursor, and without adding any diagnostic — the entry probe must bail
 * out before anything else.
 */
TEST_F(TestReadLiteralBool, AbortedEntryShortCircuitsWithoutConsuming) {
  parser_t *parser = make_parser("true");
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_FALSE(parser_push_stack(parser, loc))  // depth 0: 0 + 1 >= 1
      << "the first push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_literal_bool(_allocator, parser), nullptr)
      << "an aborted parser must short-circuit at the bool entry";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "the aborted short-circuit must not consume any token";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 1u)
      << "only the guard's own depth diagnostic may exist";
  delete_parser(&parser);
}

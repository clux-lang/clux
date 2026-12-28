// Description: Unit tests for the identifier literal grammar rule
//              reader (src/parser/literal_identifier.c): the three-state
//              reader contract over the parser cursor — match consumes
//              exactly one IDENTIFIER token and returns a
//              NODE_TYPE_LITERAL_IDENTIFIER node with that token's span,
//              no match (wrong token type or exhausted stream) returns
//              NULL without moving the cursor.
// Create: 2026-12-28
#include "core/allocator.h"
#include "core/location.h"
#include "parser/literal_identifier.h"
#include "parser/node.h"
#include "parser/parser.h"
#include <cstdlib>
#include <gtest/gtest.h>

// The counting allocation hooks live inside the fixture below: every
// block is tracked so TearDown can assert every parser/node/vec block
// was released (delete_node + delete_parser leak oracle).

class TestReadLiteralIdentifier : public ::testing::Test {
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

size_t TestReadLiteralIdentifier::_live_blocks = 0;

/**
 * Verifies the match path: with the cursor on the IDENTIFIER "a" of
 * "var a = 1;" (position 2 after the keyword and whitespace tokens),
 * read_literal_identifier returns a NODE_TYPE_LITERAL_IDENTIFIER node
 * whose location spans exactly "a" and consumes exactly one token
 * (position advances from 2 to 3).
 */
TEST_F(TestReadLiteralIdentifier, MatchConsumesOneTokenAndReturnsNode) {
  parser_t *parser = make_parser("var a = 1;");
  parser_next(parser, 2); // Skip "var" (keyword) and " " (whitespace).
  ASSERT_EQ(parser_get_position(parser), 2u);
  node_t *node = read_literal_identifier(_allocator, parser);
  ASSERT_NE(node, nullptr) << "an IDENTIFIER at the cursor must match";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(node), "a"))
      << "the node's location must be the matched token's span";
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "a match must consume exactly one token";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the no-match path for non-identifier tokens: with the cursor
 * on the KEYWORD "var", the NUMERIC "1", or the SYMBOL ";" of
 * "var a = 1;", the reader returns NULL and the cursor stays put.
 */
TEST_F(TestReadLiteralIdentifier, NoMatchOnNonIdentifierKeepsCursor) {
  parser_t *parser = make_parser("var a = 1;");
  // Position 0: KEYWORD "var".
  EXPECT_EQ(read_literal_identifier(_allocator, parser), nullptr);
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "a keyword mismatch must not move the cursor";
  // Position 6: NUMERIC "1".
  parser_next(parser, 6);
  EXPECT_EQ(read_literal_identifier(_allocator, parser), nullptr);
  EXPECT_EQ(parser_get_position(parser), 6u)
      << "a numeric mismatch must not move the cursor";
  // Position 7: SYMBOL ";".
  parser_next(parser, 1);
  EXPECT_EQ(read_literal_identifier(_allocator, parser), nullptr);
  EXPECT_EQ(parser_get_position(parser), 7u)
      << "a symbol mismatch must not move the cursor";
  delete_parser(&parser);
}

/**
 * Verifies the no-match path at an exhausted stream: with the cursor
 * clamped to the token count (peek(0) returns NULL) — and on an empty
 * source lexed to zero tokens — the reader returns NULL without
 * dereferencing the NULL peek and without moving the cursor.
 * Regression test for the fixed NULL-peek crash.
 */
TEST_F(TestReadLiteralIdentifier, NoMatchAtStreamEndReturnsNullSafely) {
  // Cursor clamped to the end: peek(0) is NULL.
  parser_t *parser = make_parser("a");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  parser_next(parser, SIZE_MAX);
  const size_t end = parser_get_position(parser);
  ASSERT_EQ(end, 1u);
  EXPECT_EQ(read_literal_identifier(_allocator, parser), nullptr)
      << "an exhausted stream must not match and must not crash";
  EXPECT_EQ(parser_get_position(parser), end)
      << "an end-of-stream mismatch must not move the cursor";
  delete_parser(&parser);
  // Empty source: zero tokens, peek(0) is NULL from the start.
  parser_t *empty = make_parser("");
  ASSERT_EQ(vec_get_size(parser_get_tokens(empty)), 0u);
  EXPECT_EQ(read_literal_identifier(_allocator, empty), nullptr);
  EXPECT_EQ(parser_get_position(empty), 0u);
  delete_parser(&empty);
}

/**
 * Verifies two consecutive matches each consume exactly one token: in
 * "a b" (IDENTIFIER, WHITESPACE, IDENTIFIER) the first read consumes
 * "a" (position 0 to 1), a whitespace hop lands on "b", and the second
 * read consumes "b" (position 2 to 3); both nodes carry their own
 * token's span.
 */
TEST_F(TestReadLiteralIdentifier, ConsecutiveMatchesEachConsumeOneToken) {
  parser_t *parser = make_parser("a b");
  node_t *first = read_literal_identifier(_allocator, parser);
  ASSERT_NE(first, nullptr);
  EXPECT_TRUE(location_is(node_get_location(first), "a"));
  EXPECT_EQ(parser_get_position(parser), 1u);
  parser_next(parser, 1); // Skip the whitespace between the identifiers.
  ASSERT_EQ(parser_get_position(parser), 2u);
  node_t *second = read_literal_identifier(_allocator, parser);
  ASSERT_NE(second, nullptr);
  EXPECT_TRUE(location_is(node_get_location(second), "b"));
  EXPECT_EQ(parser_get_position(parser), 3u);
  delete_node(&first);
  delete_node(&second);
  delete_parser(&parser);
}

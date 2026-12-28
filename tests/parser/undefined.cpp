// Description: Unit tests for the "undefined" keyword grammar rule
//              reader (src/parser/undefined.c): the two-state reader
//              contract — match (the "undefined" KEYWORD at the cursor)
//              consumes exactly one token and returns a
//              NODE_TYPE_UNDEFINED node spanning it, with no children
//              and no diagnostics; no match (any other token,
//              including an exhausted stream) returns NULL without
//              moving the cursor. Two production bug fixes are nailed
//              down by regressions: (1) the end-of-stream path must
//              not dereference the NULL peek result, and (2) a match
//              must actually consume the keyword token.
// Create: 2026-12-28
#include "core/allocator.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"
#include "parser/undefined.h"
#include <cstdlib>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// The counting allocation hooks live inside the fixture below: every
// block is tracked so TearDown can assert every parser/node block was
// released (delete_node + delete_parser leak oracle). Mirrors the
// TestReadLiteralBool fixture so all two-state readers share one
// oracle pattern.
class TestReadUndefined : public ::testing::Test {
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

size_t TestReadUndefined::_live_blocks = 0;

/**
 * Verifies the match path: on "undefined" (a single KEYWORD token) the
 * reader consumes exactly one token (position 0 to 1) and returns a
 * NODE_TYPE_UNDEFINED node whose span covers exactly "undefined", with
 * an empty children view, no child slot, and no diagnostics. The
 * position assertion is the regression nail for the "match must
 * consume" fix: before it, the keyword was matched without advancing
 * the cursor.
 */
TEST_F(TestReadUndefined, MatchConsumesKeywordAsUndefinedNode) {
  parser_t *parser = make_parser("undefined");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "\"undefined\" must lex to a single KEYWORD token";
  node_t *node = read_undefined(_allocator, parser);
  ASSERT_NE(node, nullptr) << "the undefined keyword at the cursor must match";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_UNDEFINED);
  EXPECT_TRUE(location_is(node_get_location(node), "undefined"))
      << "the node's span must cover exactly \"undefined\"";
  EXPECT_EQ(vec_get_size(node_get_children(node)), 0u)
      << "an undefined node has no children";
  EXPECT_EQ(node_get_child(node, 0), nullptr)
      << "slot 0 must be empty on an undefined node";
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "an undefined match must consume exactly one token";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a valid undefined keyword must not report anything";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies a match consumes only the undefined keyword: in
 * "undefined abc" (KEYWORD, WHITESPACE, IDENTIFIER) the reader
 * consumes exactly "undefined" (position 0 to 1) and leaves the
 * trailing tokens untouched — peek(0) from the new cursor is the
 * WHITESPACE the cursor sits on and peek(1) the "abc" IDENTIFIER, so
 * the caller sees the identifier afterwards.
 */
TEST_F(TestReadUndefined, MatchLeavesTrailingTokenForCaller) {
  parser_t *parser = make_parser("undefined abc");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"undefined abc\" must lex to KEYWORD, WHITESPACE, IDENTIFIER";
  node_t *node = read_undefined(_allocator, parser);
  ASSERT_NE(node, nullptr) << "the leading undefined keyword must match";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_UNDEFINED);
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "only the undefined keyword may be consumed";
  const token_t *whitespace = parser_peek(parser, 0);
  ASSERT_NE(whitespace, nullptr) << "the whitespace must stay for the caller";
  EXPECT_EQ(token_get_type(whitespace), TOKEN_TYPE_WHITESPACE);
  const token_t *identifier = parser_peek(parser, 1);
  ASSERT_NE(identifier, nullptr) << "the identifier must stay for the caller";
  EXPECT_EQ(token_get_type(identifier), TOKEN_TYPE_IDENTIFIER);
  EXPECT_TRUE(location_is(token_get_location(identifier), "abc"))
      << "the unconsumed token must still be the abc identifier";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the no-match path on an IDENTIFIER: with the cursor on
 * "abc" the reader returns NULL, the cursor stays at slot 0, and no
 * diagnostic is reported (a no-match is not an error in this rule).
 */
TEST_F(TestReadUndefined, NoMatchIdentifierKeepsCursor) {
  parser_t *parser = make_parser("abc");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  EXPECT_EQ(read_undefined(_allocator, parser), nullptr)
      << "an IDENTIFIER must not match the undefined rule";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "a no-match must not move the cursor";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a no-match must not report a diagnostic";
  delete_parser(&parser);
}

/**
 * Verifies the no-match path on non-undefined KEYWORDs: "var" and
 * "true" each lex to a KEYWORD token, but neither text equals
 * "undefined", so the reader returns NULL with the cursor untouched
 * at slot 0.
 */
TEST_F(TestReadUndefined, NoMatchNonUndefinedKeywordKeepsCursor) {
  const std::vector<std::string> sources = {"var", "true"};
  for (const std::string &source : sources) {
    parser_t *parser = make_parser(source.c_str());
    ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
        << "each candidate must lex to one token: " << source;
    const token_t *token = parser_peek(parser, 0);
    ASSERT_NE(token, nullptr);
    EXPECT_EQ(token_get_type(token), TOKEN_TYPE_KEYWORD)
        << "precondition: \"" << source << "\" must lex as a KEYWORD token";
    EXPECT_EQ(read_undefined(_allocator, parser), nullptr)
        << "a KEYWORD that is not \"undefined\" must not match: " << source;
    EXPECT_EQ(parser_get_position(parser), 0u)
        << "a non-undefined keyword must not move the cursor: " << source;
    EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
    delete_parser(&parser);
  }
}

/**
 * Verifies the no-match path on a NUMERIC token: "1234" makes the
 * reader return NULL with the cursor still at slot 0.
 */
TEST_F(TestReadUndefined, NoMatchNumericKeepsCursor) {
  parser_t *parser = make_parser("1234");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_NUMERIC)
      << "precondition: \"1234\" must lex as a NUMERIC token";
  EXPECT_EQ(read_undefined(_allocator, parser), nullptr)
      << "a NUMERIC must not match the undefined rule";
  EXPECT_EQ(parser_get_position(parser), 0u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the no-match path at an exhausted stream: an empty source
 * lexes to zero tokens, so peek(0) returns NULL. The reader must
 * return NULL without crashing and leave the cursor at 0. This is the
 * regression nail for the end-of-stream fix: before it, the reader
 * dereferenced the NULL peek result and crashed.
 */
TEST_F(TestReadUndefined, NoMatchAtExhaustedStream) {
  parser_t *parser = make_parser("");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 0u)
      << "an empty source must lex to zero tokens";
  EXPECT_EQ(parser_peek(parser, 0), nullptr)
      << "precondition: the stream must be exhausted";
  EXPECT_EQ(read_undefined(_allocator, parser), nullptr)
      << "an exhausted stream must not match and must not crash";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "an end-of-stream no-match must not move the cursor";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the combined end-of-stream regression: on a single-token
 * "undefined" source the first read matches and consumes the keyword
 * (position 0 to 1), and a second read at the now-exhausted stream
 * (peek(0) NULL) must return NULL without crashing. Before the fixes,
 * this sequence either crashed on the NULL peek or reported a match
 * while leaving the cursor unmoved.
 */
TEST_F(TestReadUndefined, NoMatchAfterEofFollowUpRead) {
  parser_t *parser = make_parser("undefined");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  node_t *node = read_undefined(_allocator, parser);
  ASSERT_NE(node, nullptr) << "the undefined keyword must match";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_UNDEFINED)
      << "the matched node must be an undefined node";
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the first read must consume the keyword";
  EXPECT_EQ(parser_peek(parser, 0), nullptr)
      << "precondition: the stream is exhausted after the consumption";
  EXPECT_EQ(read_undefined(_allocator, parser), nullptr)
      << "a follow-up read at EOF must not match and must not crash";
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the end-of-stream no-match must not move the cursor";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the aborted entry short-circuit: after a rejected push sets
 * the abort flag (exactly one depth diagnostic), read_undefined returns
 * NULL without matching, without moving the cursor, and without adding
 * any diagnostic — the entry probe must bail out before anything else.
 */
TEST_F(TestReadUndefined, AbortedEntryShortCircuitsWithoutConsuming) {
  parser_t *parser = make_parser("undefined");
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_FALSE(parser_push_stack(parser, loc))  // depth 0: 0 + 1 >= 1
      << "the first push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_undefined(_allocator, parser), nullptr)
      << "an aborted parser must short-circuit at the read_undefined entry";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "the aborted short-circuit must not consume any token";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 1u)
      << "only the guard's own depth diagnostic may exist";
  delete_parser(&parser);
}

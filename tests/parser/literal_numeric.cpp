// Description: Unit tests for the numeric literal grammar rule reader
//              (src/parser/literal_numeric.c): the four-state reader
//              contract — match consumes a NUMERIC token plus, when the
//              value shape matches, an adjacent type keyword (no
//              whitespace in between) and returns a
//              NODE_TYPE_LITERAL_NUMERIC node with slot 0 holding a
//              NODE_TYPE_LITERAL_NUMERIC_VALUE child and slot 1 a
//              NODE_TYPE_LITERAL_NUMERIC_POSTFIX child (or an empty NULL
//              slot when the literal has no postfix); no match (wrong
//              token type or exhausted stream) returns NULL without
//              moving the cursor; a recognized type keyword whose
//              integer/float kind contradicts the value's lexed shape
//              ("1.5i32", "1f32") reports exactly one diagnostic with
//              the exact reason, consumes the value and the mismatched
//              keyword, and returns the NUMERIC node anyway — with the
//              bad suffix as its slot 1 postfix child (error recovery)
//              so parsing continues.
// Create: 2026-12-28
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/literal_numeric.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"
#include <cstdlib>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// The counting allocation hooks live inside the fixture below: every
// block is tracked so TearDown can assert every parser/node/err block
// was released (delete_node + delete_parser leak oracle) — this also
// proves the error path hands err ownership to the parser.
class TestReadLiteralNumeric : public ::testing::Test {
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

  // Asserts the parser holds exactly one diagnostic carrying the exact
  // message — pins both the diag count and the message wording.
  void expect_single_diag(const parser_t *parser, const char *message) {
    const vec_t *diags = parser_get_diags(parser);
    ASSERT_NE(diags, nullptr);
    ASSERT_EQ(vec_get_size(diags), 1u)
        << "a suffix/shape mismatch must report exactly one diagnostic";
    err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
    ASSERT_NE(err, nullptr);
    EXPECT_STREQ(err_get_message(err), message);
  }
};

size_t TestReadLiteralNumeric::_live_blocks = 0;

/**
 * Verifies the match path for a plain integer: on "1234" (a single
 * NUMERIC token) the reader returns a NODE_TYPE_LITERAL_NUMERIC node
 * whose slot 0 is a NODE_TYPE_LITERAL_NUMERIC_VALUE child spanning
 * exactly "1234", slot 1 is an empty (NULL) slot (node_get_child beyond
 * a NULL slot stays NULL), exactly one token is consumed (position 0 to
 * 1), and no diagnostics are reported.
 */
TEST_F(TestReadLiteralNumeric, MatchPlainIntegerValueOnlySlot) {
  parser_t *parser = make_parser("1234");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "1234 must lex to a single NUMERIC token";
  node_t *node = read_literal_numeric(_allocator, parser);
  ASSERT_NE(node, nullptr) << "a NUMERIC at the cursor must match";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_NUMERIC);
  const node_t *value = node_get_child(node, 0);
  ASSERT_NE(value, nullptr) << "slot 0 must hold the value child";
  EXPECT_EQ(node_get_type(value), NODE_TYPE_LITERAL_NUMERIC_VALUE);
  EXPECT_TRUE(location_is(node_get_location(value), "1234"))
      << "the value child's span must cover \"1234\"";
  EXPECT_EQ(node_get_child(node, 1), nullptr)
      << "slot 1 must be an empty slot when there is no postfix";
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "a value-only match must consume exactly one token";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a valid literal must not report anything";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the match path for both floating shapes of the lexer's
 * numeric grammar digits['.'digits]['e'digits]: "1.5" (fraction) and
 * "1e3" (exponent) each lex to one NUMERIC token that matches as a
 * value-only node spanning the whole literal, with an empty slot 1 and
 * no diagnostics.
 */
TEST_F(TestReadLiteralNumeric, MatchFloatValueBothShapes) {
  const std::vector<std::string> sources = {"1.5", "1e3"};
  for (const std::string &source : sources) {
    parser_t *parser = make_parser(source.c_str());
    ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
        << "each float shape must lex to one NUMERIC token: " << source;
    node_t *node = read_literal_numeric(_allocator, parser);
    ASSERT_NE(node, nullptr) << "a float NUMERIC must match: " << source;
    EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_NUMERIC) << source;
    const node_t *value = node_get_child(node, 0);
    ASSERT_NE(value, nullptr) << source;
    EXPECT_EQ(node_get_type(value), NODE_TYPE_LITERAL_NUMERIC_VALUE)
        << source;
    EXPECT_TRUE(location_is(node_get_location(value), source.c_str()))
        << "the value child's span must cover " << source;
    EXPECT_EQ(node_get_child(node, 1), nullptr)
        << "a bare float has no postfix: " << source;
    EXPECT_EQ(parser_get_position(parser), 1u) << source;
    EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u) << source;
    delete_node(&node);
    delete_parser(&parser);
  }
}

/**
 * Verifies the match path with an integer type suffix: in "1234i32" and
 * "1234u64" the lexer produces an adjacent NUMERIC + KEYWORD pair (no
 * whitespace in between), and the reader consumes both tokens (position
 * 0 to 2) returning slot 1 as a NODE_TYPE_LITERAL_NUMERIC_POSTFIX child
 * whose span is the suffix keyword, with the combined node span running
 * from the value's begin to the postfix's end (the whole source text).
 */
TEST_F(TestReadLiteralNumeric, MatchIntegerPostfixConsumesTwoTokens) {
  const std::vector<std::string> sources = {"1234i32", "1234u64"};
  for (const std::string &source : sources) {
    parser_t *parser = make_parser(source.c_str());
    ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
        << "a glued suffix must lex to NUMERIC + KEYWORD: " << source;
    node_t *node = read_literal_numeric(_allocator, parser);
    ASSERT_NE(node, nullptr) << "an integer value + integer suffix must "
                                "match: "
                             << source;
    EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_NUMERIC) << source;
    const node_t *value = node_get_child(node, 0);
    ASSERT_NE(value, nullptr) << source;
    EXPECT_EQ(node_get_type(value), NODE_TYPE_LITERAL_NUMERIC_VALUE)
        << source;
    EXPECT_TRUE(location_is(node_get_location(value), "1234")) << source;
    const node_t *postfix = node_get_child(node, 1);
    ASSERT_NE(postfix, nullptr)
        << "slot 1 must hold the postfix child: " << source;
    EXPECT_EQ(node_get_type(postfix), NODE_TYPE_LITERAL_NUMERIC_POSTFIX)
        << source;
    EXPECT_TRUE(location_is(node_get_location(node), source.c_str()))
        << "the combined span must run from the value's begin to the "
           "postfix's end: "
        << source;
    EXPECT_EQ(parser_get_position(parser), 2u)
        << "value + postfix must consume both tokens: " << source;
    EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u) << source;
    delete_node(&node);
    delete_parser(&parser);
  }
}

/**
 * Verifies the match path with a float type suffix: in "1.5f32" and
 * "1e3f64" the NUMERIC value's shape is floating (a '.' or exponent in
 * the span) and the adjacent float suffix keyword matches its kind, so
 * the reader consumes both tokens and returns slot 1 as a
 * NODE_TYPE_LITERAL_NUMERIC_POSTFIX child with the combined span
 * covering the whole literal.
 */
TEST_F(TestReadLiteralNumeric, MatchFloatPostfixBothShapes) {
  const std::vector<std::string> sources = {"1.5f32", "1e3f64"};
  for (const std::string &source : sources) {
    parser_t *parser = make_parser(source.c_str());
    ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
        << "a glued float suffix must lex to NUMERIC + KEYWORD: "
        << source;
    node_t *node = read_literal_numeric(_allocator, parser);
    ASSERT_NE(node, nullptr)
        << "a float value + float suffix must match: " << source;
    EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_NUMERIC) << source;
    const node_t *value = node_get_child(node, 0);
    ASSERT_NE(value, nullptr) << source;
    EXPECT_EQ(node_get_type(value), NODE_TYPE_LITERAL_NUMERIC_VALUE)
        << source;
    const node_t *postfix = node_get_child(node, 1);
    ASSERT_NE(postfix, nullptr) << source;
    EXPECT_EQ(node_get_type(postfix), NODE_TYPE_LITERAL_NUMERIC_POSTFIX)
        << source;
    EXPECT_TRUE(location_is(node_get_location(node), source.c_str()))
        << "the combined span must cover " << source;
    EXPECT_EQ(parser_get_position(parser), 2u) << source;
    EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u) << source;
    delete_node(&node);
    delete_parser(&parser);
  }
}

/**
 * Verifies the error-recovery path for a float value with an integer
 * suffix: in "1.5i32" the adjacent "i32" keyword is a recognized
 * integer suffix but the value's shape is floating, so the reader
 * reports exactly one diagnostic with the exact message "float literal
 * with integer suffix" whose span runs from the value's begin to the
 * suffix's end (the whole "1.5i32"), consumes both tokens, and returns
 * the NUMERIC node anyway (error recovery) — slot 1 holds the
 * erroneous "i32" as a NODE_TYPE_LITERAL_NUMERIC_POSTFIX child and the
 * combined node span covers "1.5i32".
 */
TEST_F(TestReadLiteralNumeric, ErrorFloatValueWithIntegerSuffix) {
  parser_t *parser = make_parser("1.5i32");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"1.5i32\" must lex to NUMERIC + KEYWORD";
  node_t *node = read_literal_numeric(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the numeric node must be returned despite the "
         "diagnostic";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_NUMERIC);
  const node_t *value = node_get_child(node, 0);
  ASSERT_NE(value, nullptr) << "slot 0 must hold the value child";
  EXPECT_EQ(node_get_type(value), NODE_TYPE_LITERAL_NUMERIC_VALUE);
  EXPECT_TRUE(location_is(node_get_location(value), "1.5"))
      << "the value child's span must cover \"1.5\"";
  const node_t *postfix = node_get_child(node, 1);
  ASSERT_NE(postfix, nullptr)
      << "slot 1 must hold the erroneous postfix child";
  EXPECT_EQ(node_get_type(postfix), NODE_TYPE_LITERAL_NUMERIC_POSTFIX);
  EXPECT_TRUE(location_is(node_get_location(postfix), "i32"))
      << "the erroneous postfix child must span the \"i32\" keyword";
  EXPECT_TRUE(location_is(node_get_location(node), "1.5i32"))
      << "the combined span must run from the value's begin to the "
         "erroneous suffix's end";
  expect_single_diag(parser, "float literal with integer suffix");
  err_t *err =
      (err_t *)vec_get(const_cast<vec_t *>(parser_get_diags(parser)), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_TRUE(location_is(err_get_location(err), "1.5i32"))
      << "the error span must run from the value's begin to the "
         "mismatched suffix's end";
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the value and the mismatched suffix must both be consumed";
  EXPECT_EQ(parser_peek(parser, 0), nullptr)
      << "the consumed suffix keyword must not still be at the cursor";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the error-recovery path for an integer value with a float
 * suffix: in "1f32" the adjacent "f32" keyword is a recognized float
 * suffix but the value "1" is an integer shape, so the reader reports
 * exactly one diagnostic "integer literal with float suffix" spanning
 * "1f32" (value begin to suffix end), consumes both tokens, and
 * returns the NUMERIC node anyway (error recovery) — slot 1 holds the
 * erroneous "f32" as a NODE_TYPE_LITERAL_NUMERIC_POSTFIX child and the
 * combined node span covers "1f32".
 */
TEST_F(TestReadLiteralNumeric, ErrorIntegerValueWithFloatSuffix) {
  parser_t *parser = make_parser("1f32");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"1f32\" must lex to NUMERIC + KEYWORD";
  node_t *node = read_literal_numeric(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the numeric node must be returned despite the "
         "diagnostic";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_NUMERIC);
  const node_t *value = node_get_child(node, 0);
  ASSERT_NE(value, nullptr) << "slot 0 must hold the value child";
  EXPECT_EQ(node_get_type(value), NODE_TYPE_LITERAL_NUMERIC_VALUE);
  EXPECT_TRUE(location_is(node_get_location(value), "1"))
      << "the value child's span must cover \"1\"";
  const node_t *postfix = node_get_child(node, 1);
  ASSERT_NE(postfix, nullptr)
      << "slot 1 must hold the erroneous postfix child";
  EXPECT_EQ(node_get_type(postfix), NODE_TYPE_LITERAL_NUMERIC_POSTFIX);
  EXPECT_TRUE(location_is(node_get_location(postfix), "f32"))
      << "the erroneous postfix child must span the \"f32\" keyword";
  EXPECT_TRUE(location_is(node_get_location(node), "1f32"))
      << "the combined span must run from the value's begin to the "
         "erroneous suffix's end";
  expect_single_diag(parser, "integer literal with float suffix");
  err_t *err =
      (err_t *)vec_get(const_cast<vec_t *>(parser_get_diags(parser)), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_TRUE(location_is(err_get_location(err), "1f32"))
      << "the error span must run from the value's begin to the "
         "mismatched suffix's end";
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the value and the mismatched suffix must both be consumed";
  EXPECT_EQ(parser_peek(parser, 0), nullptr)
      << "the consumed suffix keyword must not still be at the cursor";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies that a type keyword separated by whitespace is not a
 * postfix: in "1234 f32" (NUMERIC, WHITESPACE, KEYWORD) the "f32"
 * keyword is not adjacent (the lexer inserts a WHITESPACE token), so
 * the reader returns a valid value-only node with an empty slot 1,
 * consumes only the NUMERIC (position 0 to 1), and leaves the "f32"
 * keyword for the caller — peek(1) still lands on the keyword with its
 * "f32" text.
 */
TEST_F(TestReadLiteralNumeric, WhitespaceSeparatedKeywordIsNotPostfix) {
  parser_t *parser = make_parser("1234 f32");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"1234 f32\" must lex to NUMERIC, WHITESPACE, KEYWORD";
  node_t *node = read_literal_numeric(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the numeric value itself must still match";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_EQ(node_get_child(node, 1), nullptr)
      << "a whitespace-separated keyword must not become a postfix";
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "only the value token may be consumed";
  const token_t *keyword = parser_peek(parser, 1);
  ASSERT_NE(keyword, nullptr)
      << "the f32 keyword must stay for the caller";
  EXPECT_EQ(token_get_type(keyword), TOKEN_TYPE_KEYWORD);
  EXPECT_TRUE(location_is(token_get_location(keyword), "f32"))
      << "the unconsumed keyword must still be the f32 token";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies that a non-type keyword is not consumed: in "1234 var" the
 * adjacent-looking "var" keyword is not in either suffix table, so the
 * reader returns a valid value-only node that consumes only the NUMERIC
 * (position 0 to 1) and leaves "var" untouched for the caller.
 */
TEST_F(TestReadLiteralNumeric, NonTypeKeywordIsNotConsumed) {
  parser_t *parser = make_parser("1234 var");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"1234 var\" must lex to NUMERIC, WHITESPACE, KEYWORD";
  node_t *node = read_literal_numeric(_allocator, parser);
  ASSERT_NE(node, nullptr) << "the numeric value itself must still match";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_EQ(node_get_child(node, 1), nullptr)
      << "a non-type keyword must not become a postfix";
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "only the value token may be consumed";
  const token_t *keyword = parser_peek(parser, 1);
  ASSERT_NE(keyword, nullptr) << "the var keyword must stay for the caller";
  EXPECT_EQ(token_get_type(keyword), TOKEN_TYPE_KEYWORD);
  EXPECT_TRUE(location_is(token_get_location(keyword), "var"))
      << "the unconsumed keyword must still be the var token";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the no-match path: with the cursor on an IDENTIFIER ("abc")
 * or a non-numeric keyword ("var") or at an exhausted stream (peek(0)
 * NULL), the reader returns NULL and the cursor stays at the same slot
 * (zero tokens consumed).
 */
TEST_F(TestReadLiteralNumeric, NoMatchOnNonNumericKeepsCursor) {
  parser_t *ident = make_parser("abc");
  ASSERT_EQ(vec_get_size(parser_get_tokens(ident)), 1u);
  EXPECT_EQ(read_literal_numeric(_allocator, ident), nullptr)
      << "an IDENTIFIER must not match the numeric literal rule";
  EXPECT_EQ(parser_get_position(ident), 0u)
      << "a type mismatch must not move the cursor";
  delete_parser(&ident);
  parser_t *keyword_parser = make_parser("var");
  ASSERT_EQ(vec_get_size(parser_get_tokens(keyword_parser)), 1u);
  EXPECT_EQ(read_literal_numeric(_allocator, keyword_parser), nullptr)
      << "a KEYWORD must not match the numeric literal rule";
  EXPECT_EQ(parser_get_position(keyword_parser), 0u);
  delete_parser(&keyword_parser);
  parser_t *end = make_parser("1234");
  parser_next(end, SIZE_MAX); // Clamp the cursor to the token count.
  const size_t clamped = parser_get_position(end);
  EXPECT_EQ(read_literal_numeric(_allocator, end), nullptr)
      << "an exhausted stream must not match";
  EXPECT_EQ(parser_get_position(end), clamped)
      << "an end-of-stream mismatch must not move the cursor";
  delete_parser(&end);
}

/**
 * Verifies the end-of-input arm after a value match: with "1234" as the
 * stream's only token the postfix peek (peek(0) after consuming the
 * value) is NULL, and the reader must handle it without crashing — the
 * result is a valid value-only node with an empty slot 1.
 */
TEST_F(TestReadLiteralNumeric, ValueAtStreamEndPeekNullIsSafe) {
  parser_t *parser = make_parser("1234");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "\"1234\" alone must lex to a single NUMERIC token";
  node_t *node = read_literal_numeric(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the trailing NULL peek after the value must not crash";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_EQ(node_get_type(node_get_child(node, 0)),
            NODE_TYPE_LITERAL_NUMERIC_VALUE);
  EXPECT_EQ(node_get_child(node, 1), nullptr)
      << "slot 1 stays empty when the stream ends after the value";
  EXPECT_EQ(parser_get_position(parser), 1u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies two consecutive numeric reads: in "1234 5678" (NUMERIC,
 * WHITESPACE, NUMERIC) the first read consumes "1234" (position 0 to
 * 1), a whitespace hop lands on "5678", and the second read consumes
 * it (position 2 to 3); both nodes are value-only with an empty slot 1
 * and each carries its own token's span.
 */
TEST_F(TestReadLiteralNumeric, ConsecutiveMatchesEachConsumeTheirValue) {
  parser_t *parser = make_parser("1234 5678");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"1234 5678\" must lex to NUMERIC, WHITESPACE, NUMERIC";
  node_t *first = read_literal_numeric(_allocator, parser);
  ASSERT_NE(first, nullptr);
  const node_t *first_value = node_get_child(first, 0);
  ASSERT_NE(first_value, nullptr);
  EXPECT_TRUE(location_is(node_get_location(first_value), "1234"));
  EXPECT_EQ(parser_get_position(parser), 1u);
  parser_next(parser, 1); // Skip the whitespace between the literals.
  ASSERT_EQ(parser_get_position(parser), 2u);
  node_t *second = read_literal_numeric(_allocator, parser);
  ASSERT_NE(second, nullptr);
  const node_t *second_value = node_get_child(second, 0);
  ASSERT_NE(second_value, nullptr);
  EXPECT_TRUE(location_is(node_get_location(second_value), "5678"));
  EXPECT_EQ(parser_get_position(parser), 3u);
  delete_node(&first);
  delete_node(&second);
  delete_parser(&parser);
}

/**
 * Verifies the parser-level adjacency invariant when the lexer no
 * longer separates tokens with whitespace: the suffix check must
 * compare spans directly (candidate->begin.offset ==
 * value->end.offset), not rely on a WHITESPACE token sitting in
 * between. The "1234 f32" stream is rebuilt by hand — the WHITESPACE
 * slot is replaced with a KEYWORD token whose text is "f32" (a real
 * float suffix name) but whose span starts one byte past the value's
 * end (offset 5 vs. 4) — so the candidate is a genuine suffix keyword
 * that is NOT glued to the value. The reader must return a valid
 * value-only node with an empty slot 1, consume only the NUMERIC
 * (position 0 to 1), report nothing, and leave the detached "f32"
 * keyword for the caller (peek(0) at position 1 is that keyword).
 */
TEST_F(TestReadLiteralNumeric, DetachedSuffixKeywordIsNotPostfix) {
  parser_t *parser = make_parser("1234 f32");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"1234 f32\" must lex to NUMERIC, WHITESPACE, KEYWORD";
  // Hand-build the detached suffix keyword: span covers the "f32"
  // text (offset 5-8) so location_is matches the float suffix table,
  // but begin.offset (5) differs from the value's end.offset (4).
  const char *source = parser_get_source(parser);
  location_t loc = {
      "test.clx",
      {source + 5, 6, 1},
      {source + 8, 9, 1},
  };
  token_t *detached = create_token(_allocator, TOKEN_TYPE_KEYWORD, &loc);
  ASSERT_NE(detached, nullptr);
  vec_t *tokens = const_cast<vec_t *>(parser_get_tokens(parser));
  token_t *old = (token_t *)vec_set(tokens, 1, detached);
  delete_token(&old); // Release the replaced WHITESPACE token.
  node_t *node = read_literal_numeric(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the numeric value itself must still match";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_EQ(node_get_child(node, 1), nullptr)
      << "a non-adjacent suffix keyword must not become a postfix";
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "only the value token may be consumed";
  const token_t *keyword = parser_peek(parser, 0);
  ASSERT_NE(keyword, nullptr)
      << "the detached f32 keyword must stay for the caller";
  EXPECT_EQ(token_get_type(keyword), TOKEN_TYPE_KEYWORD);
  EXPECT_TRUE(location_is(token_get_location(keyword), "f32"))
      << "the unconsumed keyword must still be the f32 token";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a detached suffix is not an error, just not a postfix";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the aborted entry short-circuit: after a rejected push sets
 * the abort flag (exactly one depth diagnostic), read_literal_numeric
 * returns NULL without matching the NUMERIC token, without moving the
 * cursor, and without adding any diagnostic — the entry probe must bail
 * out before anything else.
 */
TEST_F(TestReadLiteralNumeric, AbortedEntryShortCircuitsWithoutConsuming) {
  parser_t *parser = make_parser("1");
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_FALSE(parser_push_stack(parser, loc))  // depth 0: 0 + 1 >= 1
      << "the first push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_literal_numeric(_allocator, parser), nullptr)
      << "an aborted parser must short-circuit at the numeric entry";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "the aborted short-circuit must not consume any token";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 1u)
      << "only the guard's own depth diagnostic may exist";
  delete_parser(&parser);
}

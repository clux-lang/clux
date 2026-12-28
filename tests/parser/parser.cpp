// Description: Unit tests for the parser token-cursor container
//              (src/parser/parser.c): construction-time lexing, the
//              borrowed accessors, cursor advancement with the
//              subtraction-form end clamp (no SIZE_MAX wrap-around),
//              peek past end, type+text checks, and lexer diagnostics
//              integration.
// Create: 2026-12-28
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/lexer.h"
#include "parser/parser.h"
#include <cstdlib>
#include <gtest/gtest.h>

namespace {

// Heap allocation hooks: plain std::malloc/std::free.
void *heap_alloc(size_t size) { return std::malloc(size); }
void heap_free(void *ptr) { std::free(ptr); }

} // namespace

class TestParser : public ::testing::Test {
protected:
  allocator_t *_allocator = nullptr;

  void SetUp() override { _allocator = create_allocator(heap_alloc, heap_free); }

  void TearDown() override { delete_allocator(&_allocator); }

  // Creates a parser over @p source with a stable borrowed filename.
  parser_t *make_parser(const char *source) {
    parser_t *parser = create_parser(_allocator, "test.clx", source);
    EXPECT_NE(parser, nullptr);
    return parser;
  }

  // Asserts the token at @p index of @p tokens exists, has @p type, and
  // its location spans exactly @p text. Pins the stream shape without
  // per-token boilerplate.
  void expect_token(const vec_t *tokens, size_t index, token_type_t type,
                    const char *text) {
    ASSERT_LT(index, vec_get_size(tokens)) << "index " << index;
    // The C vector API is not const-correct; the vector is only read.
    token_t *token = (token_t *)vec_get(const_cast<vec_t *>(tokens), index);
    ASSERT_NE(token, nullptr) << "index " << index;
    EXPECT_EQ(token_get_type(token), type) << "index " << index;
    EXPECT_TRUE(location_is(token_get_location(token), text))
        << "index " << index;
  }

  // Asserts the diagnostic at @p index carries the exact message.
  void expect_diag_message(const vec_t *diags, size_t index,
                           const char *expected_message) {
    ASSERT_LT(index, vec_get_size(diags)) << "index " << index;
    err_t *err =
        (err_t *)vec_get(const_cast<vec_t *>(diags), index);
    ASSERT_NE(err, nullptr) << "index " << index;
    EXPECT_STREQ(err_get_message(err), expected_message) << "index " << index;
  }
};

/**
 * Verifies construction lexes the source immediately (borrowed
 * filename/source are returned unchanged, cursor starts at zero) and
 * delete_parser clears the caller's pointer.
 */
TEST_F(TestParser, CreateLexesSourceAndBorrowsInputs) {
  static const char *src = "var a = 1;";
  parser_t *parser = make_parser(src);
  ASSERT_NE(parser, nullptr);
  EXPECT_EQ(parser_get_filename(parser), "test.clx")
      << "filename is borrowed, not copied";
  EXPECT_EQ(parser_get_source(parser), src)
      << "source is borrowed, not copied";
  EXPECT_NE(parser_get_tokens(parser), nullptr);
  EXPECT_EQ(vec_get_size(parser_get_tokens(parser)), 8u)
      << "construction must lex to completion: 8 tokens in 'var a = 1;'";
  EXPECT_EQ(parser_get_position(parser), 0u);
  delete_parser(&parser);
  EXPECT_EQ(parser, nullptr) << "delete must clear the caller's pointer";
}

/**
 * Verifies delete_parser is idempotent and NULL-safe: a double delete
 * after the pointer is cleared, and delete on a NULL handle, do
 * nothing harmful.
 */
TEST_F(TestParser, DeleteIsIdempotentAndNullSafe) {
  parser_t *parser = make_parser("var a = 1;");
  ASSERT_NE(parser, nullptr);
  delete_parser(&parser);
  EXPECT_EQ(parser, nullptr);
  delete_parser(&parser);  // second delete: *parser is NULL, no-op
  delete_parser(nullptr);  // NULL handle, no-op
}

/**
 * Verifies the full token-stream shape of "var a = 1;": keyword,
 * identifier, symbol, numeric are interleaved with WHITESPACE tokens
 * that construction kept in the stream (8 tokens total).
 */
TEST_F(TestParser, LexerIntegrationStreamShape) {
  parser_t *parser = make_parser("var a = 1;");
  ASSERT_NE(parser, nullptr);
  const vec_t *tokens = parser_get_tokens(parser);
  ASSERT_NE(tokens, nullptr);
  ASSERT_EQ(vec_get_size(tokens), 8u);
  expect_token(tokens, 0, TOKEN_TYPE_KEYWORD, "var");
  expect_token(tokens, 1, TOKEN_TYPE_WHITESPACE, " ");
  expect_token(tokens, 2, TOKEN_TYPE_IDENTIFIER, "a");
  expect_token(tokens, 3, TOKEN_TYPE_WHITESPACE, " ");
  expect_token(tokens, 4, TOKEN_TYPE_SYMBOL, "=");
  expect_token(tokens, 5, TOKEN_TYPE_WHITESPACE, " ");
  expect_token(tokens, 6, TOKEN_TYPE_NUMERIC, "1");
  expect_token(tokens, 7, TOKEN_TYPE_SYMBOL, ";");
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a clean source must lex without diagnostics";
  delete_parser(&parser);
}

/**
 * Verifies parser_get_tokens returns the same backing vector peek
 * indexes into: the token at peek(0) is the vector's first element.
 */
TEST_F(TestParser, GetTokensReturnsBorrowedVector) {
  parser_t *parser = make_parser("var a = 1;");
  ASSERT_NE(parser_get_tokens(parser), nullptr);
  const token_t *peeked = parser_peek(parser, 0);
  ASSERT_NE(peeked, nullptr);
  EXPECT_EQ(peeked,
            vec_get(const_cast<vec_t *>(parser_get_tokens(parser)), 0))
      << "get_tokens and peek must share one backing vector";
  delete_parser(&parser);
}

/**
 * Verifies a freshly created parser reports position 0.
 */
TEST_F(TestParser, GetPositionStartsAtZero) {
  parser_t *parser = make_parser("var a = 1;");
  EXPECT_EQ(parser_get_position(parser), 0u);
  delete_parser(&parser);
}

/**
 * Verifies parser_next advances the cursor by exactly the offset.
 */
TEST_F(TestParser, NextAdvancesByOffset) {
  parser_t *parser = make_parser("var a = 1;");
  parser_next(parser, 1);
  EXPECT_EQ(parser_get_position(parser), 1u);
  parser_next(parser, 2);
  EXPECT_EQ(parser_get_position(parser), 3u);
  delete_parser(&parser);
}

/**
 * Verifies parser_next with offset 0 leaves the cursor untouched.
 */
TEST_F(TestParser, NextOffsetZeroIsNoOp) {
  parser_t *parser = make_parser("var a = 1;");
  parser_next(parser, 0);
  EXPECT_EQ(parser_get_position(parser), 0u);
  parser_next(parser, 3);
  parser_next(parser, 0);
  EXPECT_EQ(parser_get_position(parser), 3u);
  delete_parser(&parser);
}

/**
 * Verifies an offset far past the end clamps the cursor to
 * token_count, and further advancement stays pinned at the end.
 */
TEST_F(TestParser, NextClampsToTokenCount) {
  parser_t *parser = make_parser("var a = 1;");
  const size_t count = vec_get_size(parser_get_tokens(parser));
  ASSERT_EQ(count, 8u);
  parser_next(parser, 1000);
  EXPECT_EQ(parser_get_position(parser), count)
      << "overshooting offset must clamp to the end, not beyond";
  parser_next(parser, 1);
  EXPECT_EQ(parser_get_position(parser), count)
      << "advancing at the end must stay at the end";
  delete_parser(&parser);
}

/**
 * Verifies SIZE_MAX does not wrap around: the subtraction-form clamp
 * (size - position) must pin the cursor to the end instead of the
 * naive addition overflowing. Regression test for the fixed bug.
 */
TEST_F(TestParser, NextSizeMaxClampsWithoutWrapAround) {
  parser_t *parser = make_parser("var a = 1;");
  const size_t count = vec_get_size(parser_get_tokens(parser));
  parser_next(parser, SIZE_MAX);
  EXPECT_EQ(parser_get_position(parser), count)
      << "SIZE_MAX must clamp to the end, never wrap the position";
  const token_t *token = parser_peek(parser, 0);
  EXPECT_EQ(token, nullptr)
      << "after clamping to the end, peek(0) must yield NULL";
  delete_parser(&parser);
}

/**
 * Verifies next() on an empty stream (size 0, position 0, size -
 * position == 0) never moves the cursor, whatever the offset.
 */
TEST_F(TestParser, NextOnEmptyStreamStaysAtZero) {
  parser_t *parser = make_parser("");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 0u);
  parser_next(parser, 1);
  EXPECT_EQ(parser_get_position(parser), 0u);
  parser_next(parser, SIZE_MAX);
  EXPECT_EQ(parser_get_position(parser), 0u);
  delete_parser(&parser);
}

/**
 * Verifies peek returns the borrowed token at cursor+offset with the
 * right type and text, and does not move the cursor.
 */
TEST_F(TestParser, PeekReturnsTokenWithoutMovingCursor) {
  parser_t *parser = make_parser("var a = 1;");
  const token_t *first = parser_peek(parser, 0);
  ASSERT_NE(first, nullptr);
  EXPECT_EQ(token_get_type(first), TOKEN_TYPE_KEYWORD);
  EXPECT_TRUE(location_is(token_get_location(first), "var"));
  const token_t *second = parser_peek(parser, 1);
  ASSERT_NE(second, nullptr);
  EXPECT_EQ(token_get_type(second), TOKEN_TYPE_WHITESPACE);
  EXPECT_TRUE(location_is(token_get_location(second), " "));
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "peek must not advance the cursor";
  delete_parser(&parser);
}

/**
 * Verifies peek past the end of the stream returns NULL, including an
 * overflow-magnitude offset like SIZE_MAX.
 */
TEST_F(TestParser, PeekOutOfBoundsReturnsNull) {
  parser_t *parser = make_parser("var a = 1;");
  const size_t count = vec_get_size(parser_get_tokens(parser));
  EXPECT_EQ(parser_peek(parser, count), nullptr)
      << "peek exactly at the end is out of bounds";
  EXPECT_EQ(parser_peek(parser, count + 1), nullptr);
  EXPECT_EQ(parser_peek(parser, SIZE_MAX), nullptr)
      << "overflow-magnitude offset must not index-wrap";
  delete_parser(&parser);
}

/**
 * Verifies peek(0) returns NULL once the cursor has been advanced to
 * the end position.
 */
TEST_F(TestParser, PeekAtEndPositionReturnsNull) {
  parser_t *parser = make_parser("var a = 1;");
  parser_next(parser, SIZE_MAX);
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)));
  EXPECT_EQ(parser_peek(parser, 0), nullptr);
  delete_parser(&parser);
}

/**
 * Verifies parser_check is true only when both the type and the
 * location text match: the keyword at offset 0, and (offset 1) the
 * identifier reached across the whitespace token.
 */
TEST_F(TestParser, CheckTrueOnTypeAndTextMatch) {
  parser_t *parser = make_parser("var a = 1;");
  EXPECT_TRUE(parser_check(parser, 0, TOKEN_TYPE_KEYWORD, "var"));
  EXPECT_TRUE(parser_check(parser, 2, TOKEN_TYPE_IDENTIFIER, "a"))
      << "check uses the raw stream: offset must count the whitespace";
  EXPECT_TRUE(parser_check(parser, 6, TOKEN_TYPE_NUMERIC, "1"));
  EXPECT_TRUE(parser_check(parser, 7, TOKEN_TYPE_SYMBOL, ";"));
  delete_parser(&parser);
}

/**
 * Verifies parser_check is false when the type mismatches, and false
 * when the location text mismatches.
 */
TEST_F(TestParser, CheckFalseOnMismatch) {
  parser_t *parser = make_parser("var a = 1;");
  EXPECT_FALSE(parser_check(parser, 0, TOKEN_TYPE_IDENTIFIER, "var"))
      << "type mismatch must fail even with matching text";
  EXPECT_FALSE(parser_check(parser, 0, TOKEN_TYPE_KEYWORD, "let"))
      << "text mismatch must fail even with matching type";
  EXPECT_FALSE(parser_check(parser, 0, TOKEN_TYPE_KEYWORD, "va"))
      << "partial text must not pass as a prefix match";
  delete_parser(&parser);
}

/**
 * Verifies parser_check returns false when the slot lies past the end
 * of the stream, including overflow-magnitude offsets.
 */
TEST_F(TestParser, CheckFalseWhenOutOfBounds) {
  parser_t *parser = make_parser("var a = 1;");
  const size_t count = vec_get_size(parser_get_tokens(parser));
  EXPECT_FALSE(parser_check(parser, count, TOKEN_TYPE_SYMBOL, ";"));
  EXPECT_FALSE(parser_check(parser, SIZE_MAX, TOKEN_TYPE_KEYWORD, "var"));
  delete_parser(&parser);
}

/**
 * Verifies lexical errors do not abort construction: "var #@" still
 * yields a parser with the tokens lexed before the errors and exactly
 * the two expected diagnostics ("missing builtin name" for the lone
 * '#', "invalid or unexpected token" for the unclaimed '@').
 */
TEST_F(TestParser, LexerErrorsStillConstructWithDiagsAndTokens) {
  parser_t *parser = make_parser("var #@");
  ASSERT_NE(parser, nullptr);
  const vec_t *tokens = parser_get_tokens(parser);
  ASSERT_NE(tokens, nullptr);
  ASSERT_EQ(vec_get_size(tokens), 2u)
      << "only the tokens before the errors are produced";
  expect_token(tokens, 0, TOKEN_TYPE_KEYWORD, "var");
  expect_token(tokens, 1, TOKEN_TYPE_WHITESPACE, " ");
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 2u);
  expect_diag_message(diags, 0, "missing builtin name");
  expect_diag_message(diags, 1, "invalid or unexpected token");
  delete_parser(&parser);
}

/**
 * Verifies an empty source lexes to an empty token vector with no
 * diagnostics, and peek(0) is NULL from the start.
 */
TEST_F(TestParser, EmptySourceYieldsEmptyStream) {
  parser_t *parser = make_parser("");
  EXPECT_EQ(vec_get_size(parser_get_tokens(parser)), 0u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  EXPECT_EQ(parser_peek(parser, 0), nullptr);
  delete_parser(&parser);
}

/**
 * Verifies a pure-whitespace source collapses into exactly one
 * WHITESPACE token (the reader consumes the whole run, newline
 * included) with no diagnostics.
 */
TEST_F(TestParser, WhitespaceOnlySourceYieldsOneWhitespaceToken) {
  parser_t *parser = make_parser(" \n\t ");
  const vec_t *tokens = parser_get_tokens(parser);
  ASSERT_NE(tokens, nullptr);
  ASSERT_EQ(vec_get_size(tokens), 1u);
  expect_token(tokens, 0, TOKEN_TYPE_WHITESPACE, " \n\t ");
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

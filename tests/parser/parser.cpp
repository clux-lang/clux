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

/**
 * Verifies parser_skip_whitespace is a no-op when the cursor already
 * sits on a non-skippable token: in "a b" (IDENTIFIER, WHITESPACE,
 * IDENTIFIER) the cursor at slot 0 is on the IDENTIFIER "a", so skip
 * leaves the position at 0 and peek(0) still returns that
 * non-whitespace token.
 */
TEST_F(TestParser, SkipWhitespaceOnNonWhitespaceKeepsCursor) {
  parser_t *parser = make_parser("a b");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"a b\" must lex to IDENTIFIER, WHITESPACE, IDENTIFIER";
  EXPECT_EQ(parser_get_position(parser), 0u);
  parser_skip_whitespace(parser);
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "a cursor on a non-skippable token must not move";
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr)
      << "peek(0) after the skip must still resolve";
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_IDENTIFIER)
      << "the token after the skip must be a non-whitespace token";
  EXPECT_TRUE(location_is(token_get_location(token), "a"));
  delete_parser(&parser);
}

/**
 * Verifies parser_skip_whitespace hops a leading WHITESPACE token and
 * stops on the next non-skippable token: in "  a" (WHITESPACE,
 * IDENTIFIER) skipping advances the cursor from 0 to 1, where peek(0)
 * is the IDENTIFIER "a" — the first token that is not whitespace.
 */
TEST_F(TestParser, SkipWhitespaceStopsOnIdentifier) {
  parser_t *parser = make_parser("  a");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"  a\" must lex to WHITESPACE, IDENTIFIER";
  parser_skip_whitespace(parser);
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the skip must consume the leading whitespace and stop";
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr)
      << "peek(0) after the skip must land on a real token";
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_IDENTIFIER);
  EXPECT_TRUE(location_is(token_get_location(token), "a"))
      << "the first non-whitespace token must be the identifier \"a\"";
  delete_parser(&parser);
}

/**
 * Verifies parser_skip_whitespace walks a mixed chain of comment and
 * whitespace tokens: on a source of a multiline comment, then one
 * space, then "a" (lexing to MULTILINE_COMMENT, WHITESPACE,
 * IDENTIFIER) the skip consumes both skippable tokens and stops on the
 * IDENTIFIER "a" (position 0 to 2, peek(0) non-whitespace).
 */
TEST_F(TestParser, SkipWhitespaceCrossesCommentAndWhitespaceChain) {
  parser_t *parser = make_parser("/*x*/ a");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"/*x*/ a\" must lex to MULTILINE_COMMENT, WHITESPACE, "
         "IDENTIFIER";
  expect_token(parser_get_tokens(parser), 0, TOKEN_TYPE_MULTILINE_COMMENT,
               "/*x*/");
  parser_skip_whitespace(parser);
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the whole comment+whitespace chain must be skipped";
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_IDENTIFIER)
      << "the skip must stop on a non-whitespace, non-comment token";
  EXPECT_TRUE(location_is(token_get_location(token), "a"));
  delete_parser(&parser);
}

/**
 * Verifies parser_skip_whitespace runs to the end of the stream and
 * stays there on a repeated call (idempotent, never past the end): in
 * " // line\n" (WHITESPACE, COMMENT, WHITESPACE) the skip lands exactly
 * on token_count (3) with peek(0) NULL, and a second skip keeps the
 * position there; a pure-whitespace source (" \n\t ", one WHITESPACE
 * token) behaves the same way (position 1 == token_count, stable).
 */
TEST_F(TestParser, SkipWhitespaceToStreamEndIsIdempotent) {
  parser_t *parser = make_parser(" // line\n");
  const size_t count = vec_get_size(parser_get_tokens(parser));
  ASSERT_EQ(count, 3u)
      << "\" // line\\n\" must lex to WHITESPACE, COMMENT, WHITESPACE";
  expect_token(parser_get_tokens(parser), 0, TOKEN_TYPE_WHITESPACE, " ");
  expect_token(parser_get_tokens(parser), 1, TOKEN_TYPE_COMMENT, "// line");
  expect_token(parser_get_tokens(parser), 2, TOKEN_TYPE_WHITESPACE, "\n");
  parser_skip_whitespace(parser);
  EXPECT_EQ(parser_get_position(parser), count)
      << "a fully skippable stream must skip to the end position";
  EXPECT_EQ(parser_peek(parser, 0), nullptr)
      << "at the end position peek(0) must yield NULL";
  parser_skip_whitespace(parser);
  EXPECT_EQ(parser_get_position(parser), count)
      << "skipping at the end must stay at the end, never past it";
  delete_parser(&parser);
  // Pure-whitespace source: one WHITESPACE token, same end behavior.
  parser_t *ws = make_parser(" \n\t ");
  ASSERT_EQ(vec_get_size(parser_get_tokens(ws)), 1u);
  parser_skip_whitespace(ws);
  EXPECT_EQ(parser_get_position(ws), 1u)
      << "the whitespace run must be skipped to the end";
  parser_skip_whitespace(ws);
  EXPECT_EQ(parser_get_position(ws), 1u)
      << "a second skip must be a stable no-op at the end";
  delete_parser(&ws);
}

/**
 * Verifies parser_set_position rewinds the cursor: after advancing to
 * position 2, setting back to 0 restores peek(0) to the first token
 * ("var") with the position reported as 0.
 */
TEST_F(TestParser, SetPositionRewindsAndRestoresFirstToken) {
  parser_t *parser = make_parser("var a = 1;");
  parser_next(parser, 2);
  ASSERT_EQ(parser_get_position(parser), 2u);
  parser_set_position(parser, 0);
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "set_position must move the cursor backwards";
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_KEYWORD);
  EXPECT_TRUE(location_is(token_get_location(token), "var"))
      << "peek(0) after the rewind must resolve to the first token";
  delete_parser(&parser);
}

/**
 * Verifies reading continues correctly after a rewind: the cursor is
 * advanced to 4, rewound to 2, and the continued reads (next + peek)
 * walk the same stream as a fresh parse — position 2's identifier "a"
 * then position 3's whitespace.
 */
TEST_F(TestParser, SetPositionRewindThenContinueReadsCorrectTokens) {
  parser_t *parser = make_parser("var a = 1;");
  parser_next(parser, 4);
  ASSERT_EQ(parser_get_position(parser), 4u);
  parser_set_position(parser, 2);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_IDENTIFIER);
  EXPECT_TRUE(location_is(token_get_location(token), "a"))
      << "the rewound cursor must resume at position 2";
  parser_next(parser, 1);
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "advancement after the rewind must continue from position 2";
  const token_t *next = parser_peek(parser, 0);
  ASSERT_NE(next, nullptr);
  EXPECT_EQ(token_get_type(next), TOKEN_TYPE_WHITESPACE);
  delete_parser(&parser);
}

/**
 * Verifies an out-of-range set clamps to token_count: setting a huge
 * position (SIZE_MAX) lands exactly on the end, peek(0) there yields
 * NULL, and the clamped position equals the token count.
 */
TEST_F(TestParser, SetPositionClampsToTokenCount) {
  parser_t *parser = make_parser("var a = 1;");
  const size_t count = vec_get_size(parser_get_tokens(parser));
  ASSERT_EQ(count, 8u);
  parser_set_position(parser, SIZE_MAX);
  EXPECT_EQ(parser_get_position(parser), count)
      << "a position beyond token_count must clamp to token_count";
  EXPECT_EQ(parser_peek(parser, 0), nullptr)
      << "peek at the clamped end position must yield NULL";
  parser_set_position(parser, count + 1);
  EXPECT_EQ(parser_get_position(parser), count)
      << "a one-past set must clamp to the end as well";
  delete_parser(&parser);
}

/**
 * Verifies set_position is legal on an empty stream (token_count 0):
 * setting 0 keeps the position at 0, and setting past it clamps to 0
 * as well.
 */
TEST_F(TestParser, SetPositionOnEmptyStreamStaysAtZero) {
  parser_t *parser = make_parser("");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 0u);
  parser_set_position(parser, 0);
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "set(0) on an empty stream must be a legal no-op";
  parser_set_position(parser, SIZE_MAX);
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "an out-of-range set on an empty stream must clamp to 0";
  delete_parser(&parser);
}

/**
 * Verifies parser_skip_whitespace on an empty source (zero tokens,
 * peek(0) NULL from the start) leaves the cursor at 0.
 */
TEST_F(TestParser, SkipWhitespaceOnEmptySourceStaysAtZero) {
  parser_t *parser = make_parser("");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 0u);
  parser_skip_whitespace(parser);
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "an empty source has nothing to skip";
  EXPECT_EQ(parser_peek(parser, 0), nullptr);
  delete_parser(&parser);
}

// ===========================================================================
// Parser Depth Guard
// The recursion-depth guard API (push/pop, abort flag, depth-limit
// override). These tests exercise the API in isolation; the group rule
// wiring will use it later.
// ===========================================================================

/**
 * Verifies the guard's initial state: a fresh parser is not aborted
 * and starts at the PARSER_MAX_STACK_DEPTH limit (1024).
 */
TEST_F(TestParser, DepthGuardStartsUnabortedAtDefaultLimit) {
  parser_t *parser = make_parser("var a = 1;");
  EXPECT_FALSE(parser_is_aborted(parser))
      << "a fresh parser must not be aborted";
  EXPECT_EQ(parser_get_max_depth(parser), PARSER_MAX_STACK_DEPTH);
  EXPECT_EQ(PARSER_MAX_STACK_DEPTH, 1024);
  delete_parser(&parser);
}

/**
 * Verifies balanced push/pop pairs never trip the guard: eight pushes
 * all succeed without aborting, eight pops unwind them, and pushing
 * again afterwards still succeeds. Regression note: a push must not
 * permanently consume budget — paired pops return the depth to zero,
 * so the guard never trips when depth stays at zero.
 */
TEST_F(TestParser, DepthGuardPushPopPairsNeverTrip) {
  parser_t *parser = make_parser("var a = 1;");
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  for (int i = 0; i < 8; ++i) {
    EXPECT_TRUE(parser_push_stack(parser, loc)) << "push " << i;
  }
  EXPECT_FALSE(parser_is_aborted(parser))
      << "pushes far below the 1024 limit must not abort";
  for (int i = 0; i < 8; ++i) {
    parser_pop_stack(parser);
  }
  EXPECT_TRUE(parser_push_stack(parser, loc))
      << "the guard never trips when depth stays at zero";
  EXPECT_FALSE(parser_is_aborted(parser));
  parser_pop_stack(parser);
  delete_parser(&parser);
}

/**
 * Verifies the limit semantics with counted pushes at max_depth 4:
 * three pushes succeed (depth 0 -> 3), the fourth returns false and
 * aborts, with exactly one diagnostic rendered precisely — including
 * the %zu substitution of the limit.
 */
TEST_F(TestParser, DepthGuardLimitAbortsWithSingleDiagnostic) {
  parser_t *parser = make_parser("var a = 1;");
  parser_set_max_depth(parser, 4);
  const token_t *token = parser_peek(parser, 2);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  EXPECT_TRUE(parser_push_stack(parser, loc));  // depth 0 -> 1
  EXPECT_TRUE(parser_push_stack(parser, loc));  // depth 1 -> 2
  EXPECT_TRUE(parser_push_stack(parser, loc));  // depth 2 -> 3
  EXPECT_FALSE(parser_is_aborted(parser))
      << "three pushes at limit 4 stay below it";
  EXPECT_FALSE(parser_push_stack(parser, loc))  // 3 + 1 >= 4: limit
      << "the 4th push at max_depth 4 must hit the limit";
  EXPECT_TRUE(parser_is_aborted(parser))
      << "a rejected push must set the abort flag";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 1u);
  expect_diag_message(parser_get_diags(parser), 0,
                      "expression nesting is too deep (limit is 4)");
  delete_parser(&parser);
}

/**
 * Verifies the abort-episode reporting semantics: a push rejected at
 * the limit flips aborted false -> true and reports exactly one
 * diagnostic; every further rejected push within the same episode
 * still returns false and keeps aborted set, but adds no diagnostic
 * (no cascading messages on the bail-out path — the reader call sites
 * probe the guard repeatedly while unwinding).
 */
TEST_F(TestParser, DepthGuardRepeatedAbortedPushStaysSilent) {
  parser_t *parser = make_parser("var a = 1;");
  parser_set_max_depth(parser, 4);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  for (int i = 0; i < 3; ++i) {
    ASSERT_TRUE(parser_push_stack(parser, loc));
  }
  ASSERT_FALSE(parser_push_stack(parser, loc));
  ASSERT_EQ(vec_get_size(parser_get_diags(parser)), 1u);
  EXPECT_FALSE(parser_push_stack(parser, loc))
      << "an aborted parser must keep rejecting pushes";
  EXPECT_TRUE(parser_is_aborted(parser))
      << "a repeated rejected push must keep the abort flag set";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 1u)
      << "only the aborted false -> true transition reports; further "
         "rejected pushes in the same episode stay silent";
  expect_diag_message(parser_get_diags(parser), 0,
                      "expression nesting is too deep (limit is 4)");
  delete_parser(&parser);
}

/**
 * Verifies the limit diagnostic's span is exactly the location passed
 * to the rejected push: begin/end offsets (borrowed source pointers)
 * and per-endpoint line/column match field by field, and the filename
 * matches by content (create_err deep-copies it, so the pointer may
 * differ).
 */
TEST_F(TestParser, DepthGuardDiagnosticSpanMatchesPassedLocation) {
  parser_t *parser = make_parser("var a = 1;");
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 2);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_NE(loc, nullptr);
  EXPECT_FALSE(parser_push_stack(parser, loc));
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err =
      (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  const location_t *span = err_get_location(err);
  ASSERT_NE(span, nullptr);
  EXPECT_EQ(span->begin.offset, loc->begin.offset);
  EXPECT_EQ(span->end.offset, loc->end.offset);
  EXPECT_EQ(span->begin.column, loc->begin.column);
  EXPECT_EQ(span->end.column, loc->end.column);
  EXPECT_EQ(span->begin.line, loc->begin.line);
  EXPECT_EQ(span->end.line, loc->end.line);
  EXPECT_STREQ(span->filename, loc->filename)
      << "filename is deep-copied, so compare by content";
  delete_parser(&parser);
}

/**
 * Verifies parser_reset_aborted clears the flag and the parser keeps
 * working: after reset the limit is raised to 8 and, because rejected
 * pushes never grew the depth (still 3 from the three successful
 * pushes), exactly four more pushes fit before the limit rejects
 * again.
 */
TEST_F(TestParser, DepthGuardResetRestoresUsability) {
  parser_t *parser = make_parser("var a = 1;");
  parser_set_max_depth(parser, 4);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  for (int i = 0; i < 3; ++i) {
    ASSERT_TRUE(parser_push_stack(parser, loc));  // depth 0 -> 3
  }
  ASSERT_FALSE(parser_push_stack(parser, loc));  // 3 + 1 >= 4
  ASSERT_TRUE(parser_is_aborted(parser));
  parser_reset_aborted(parser);
  EXPECT_FALSE(parser_is_aborted(parser))
      << "reset must clear the abort flag";
  parser_set_max_depth(parser, 8);
  EXPECT_TRUE(parser_push_stack(parser, loc));   // depth 3 -> 4
  EXPECT_TRUE(parser_push_stack(parser, loc));   // depth 4 -> 5
  EXPECT_TRUE(parser_push_stack(parser, loc));   // depth 5 -> 6
  EXPECT_TRUE(parser_push_stack(parser, loc))    // depth 6 -> 7
      << "rejected pushes must not have grown the depth";
  EXPECT_FALSE(parser_push_stack(parser, loc))   // 7 + 1 >= 8
      << "depth is still 3 after reset: only four more pushes fit";
  delete_parser(&parser);
}

/**
 * Verifies a stray pop on zero depth clamps instead of wrapping: three
 * pops on a fresh parser leave the depth usable, and with max_depth 2
 * the push sequence is true, false, false. A wrapped depth (SIZE_MAX)
 * would overflow depth + 1 to 0 and keep the second push succeeding,
 * so this sequence pins the clamp exactly.
 */
TEST_F(TestParser, DepthGuardStrayPopClampsAtZero) {
  parser_t *parser = make_parser("var a = 1;");
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  for (int i = 0; i < 3; ++i) {
    parser_pop_stack(parser);  // depth stays clamped at 0
  }
  parser_set_max_depth(parser, 2);
  EXPECT_TRUE(parser_push_stack(parser, loc))  // depth 0 -> 1
      << "a clamped stray pop must not brick the depth guard";
  EXPECT_FALSE(parser_push_stack(parser, loc))  // 1 + 1 >= 2
      << "depth must be exactly 1 here, proving pops clamped at 0";
  EXPECT_FALSE(parser_push_stack(parser, loc))
      << "a rejected push does not grow depth, so this fails too";
  delete_parser(&parser);
}

/**
 * Verifies max_depth 1 permits no nesting at all: the very first push
 * is rejected (depth 0: 0 + 1 >= 1), aborts the parser, and reports
 * the limit rendered as 1.
 */
TEST_F(TestParser, DepthGuardMaxDepthOneRejectsFirstPush) {
  parser_t *parser = make_parser("var a = 1;");
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  EXPECT_FALSE(parser_push_stack(parser, loc))
      << "at max_depth 1 even the first push (0 + 1 >= 1) is over";
  EXPECT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 1u);
  expect_diag_message(parser_get_diags(parser), 0,
                      "expression nesting is too deep (limit is 1)");
  delete_parser(&parser);
}

/**
 * Verifies parser_set_max_depth round-trips through
 * parser_get_max_depth: each override is reported back verbatim.
 */
TEST_F(TestParser, DepthGuardSetMaxDepthRoundTrips) {
  parser_t *parser = make_parser("var a = 1;");
  parser_set_max_depth(parser, 7);
  EXPECT_EQ(parser_get_max_depth(parser), 7u);
  parser_set_max_depth(parser, 16);
  EXPECT_EQ(parser_get_max_depth(parser), 16u);
  delete_parser(&parser);
}

// ===========================================================================
// Parser Point Here
// The zero-span point of the current token (the location the depth
// guard reports when a call edge is rejected mid-descent).
// ===========================================================================

/**
 * Verifies parser_point_here with a token at the cursor: on "true" it
 * returns a degenerate zero-span location whose begin equals the
 * "true" token's begin field by field (borrowed source offset, line,
 * column), whose end equals its begin, and whose filename is the
 * parser's borrowed one — the canonical point location for
 * point-style diagnostics such as the depth-limit report.
 */
TEST_F(TestParser, PointHereAtCursorTokenIsZeroSpanPoint) {
  parser_t *parser = make_parser("true");
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_NE(loc, nullptr);
  location_t here = parser_point_here(parser);
  EXPECT_EQ(here.begin.offset, loc->begin.offset)
      << "the point must sit at the cursor token's begin offset";
  EXPECT_EQ(here.begin.line, loc->begin.line);
  EXPECT_EQ(here.begin.column, loc->begin.column);
  EXPECT_EQ(here.end.offset, here.begin.offset)
      << "a point is degenerate: end must equal begin";
  EXPECT_EQ(here.end.line, here.begin.line);
  EXPECT_EQ(here.end.column, here.begin.column);
  EXPECT_STREQ(here.filename, parser_get_filename(parser))
      << "the point borrows the parser's filename";
  delete_parser(&parser);
}

/**
 * Verifies parser_point_here on an exhausted stream: on "" (zero
 * tokens, peek(0) NULL) it returns the zero location — NULL filename,
 * NULL offset on both endpoints, and zero line/column — so callers
 * handling end-of-input get an all-zero value, never a fabricated
 * position.
 */
TEST_F(TestParser, PointHereOnEmptySourceIsZeroLocation) {
  parser_t *parser = make_parser("");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 0u)
      << "precondition: \"\" must lex to an empty token stream";
  location_t here = parser_point_here(parser);
  EXPECT_EQ(here.filename, nullptr)
      << "an exhausted stream has no file to point at";
  EXPECT_EQ(here.begin.offset, nullptr);
  EXPECT_EQ(here.begin.line, 0u);
  EXPECT_EQ(here.begin.column, 0u);
  EXPECT_EQ(here.end.offset, nullptr);
  EXPECT_EQ(here.end.line, 0u);
  EXPECT_EQ(here.end.column, 0u);
  delete_parser(&parser);
}

// Description: Unit tests for the parser lexer module (the eight
//              hand-written token readers in src/parser/lexer.c plus the
//              token_t create/get/delete API).
// Create: 2026-12-26
#include "core/error.h"
#include "core/location.h"
#include "core/position.h"
#include "core/vec.h"
#include "parser/lexer.h"
#include <cstdlib>
#include <gtest/gtest.h>

// Contract under test (mirrors the Doxygen block in
// include/parser/lexer.h):
//   - No match, no side effects: return NULL and leave *position (and
//     diags) untouched.
//   - Match: consume the token, advance *position past it, return a
//     token whose [begin, end) location spans exactly the consumed
//     bytes.
//   - Lexical error: push exactly one err_t* to diags, advance
//     *position to the farthest consumed byte, return NULL.
//
// The dispatch loop (lexer_read_tokens) has its own section below: the
// fixed reader order, error recovery without re-reporting, and exactly
// one "invalid or unexpected token" per unclaimed code point.
//
// position_peek's -1 is overloaded (NUL terminator vs illegal UTF-8);
// several cases below pin how each reader disambiguates them.

namespace {

// Heap allocation hooks: plain std::malloc/std::free.
void *heap_alloc(size_t size) { return std::malloc(size); }
void heap_free(void *ptr) { std::free(ptr); }

} // namespace

class TestLexer : public ::testing::Test {
protected:
  allocator_t *_allocator = nullptr;
  vec_t *_diags = nullptr;

  void SetUp() override {
    _allocator = create_allocator(heap_alloc, heap_free);
    _diags = create_vec(_allocator);
  }

  void TearDown() override {
    // Release any diagnostics a failed case left behind, then the
    // containers themselves (leak-check style cleanup).
    for (size_t i = 0; i < vec_get_size(_diags); i++) {
      err_t *err = (err_t *)vec_get(_diags, i);
      delete_err(&err);
    }
    delete_vec(&_diags);
    delete_allocator(&_allocator);
  }

  // Builds an initial cursor over a NUL-terminated source with 1-based
  // line/column.
  static position_t make_position(const char *src) {
    position_t pos;
    pos.offset = src;
    pos.column = 1;
    pos.line = 1;
    return pos;
  }

  // Asserts the shared no-match contract: NULL token, position fully
  // unchanged (offset, line, column), and no diagnostic pushed.
  void expect_no_match(token_t *token, const position_t &pos, const char *src) {
    EXPECT_EQ(token, nullptr);
    EXPECT_EQ(pos.offset, src) << "no match must not move the cursor";
    EXPECT_EQ(pos.line, 1u) << "no match must not touch the line";
    EXPECT_EQ(pos.column, 1u) << "no match must not touch the column";
    EXPECT_EQ(vec_get_size(_diags), 0u)
        << "no match must not push a diagnostic";
  }

  // Asserts the shared lexical-error contract: exactly one diagnostic
  // with the exact message, then releases it so TearDown sees a clean
  // vector.
  void assert_single_diag(const char *expected_message) {
    ASSERT_EQ(vec_get_size(_diags), 1u)
        << "a lexical error must push exactly one diagnostic";
    err_t *err = (err_t *)vec_get(_diags, 0);
    ASSERT_NE(err, nullptr);
    EXPECT_STREQ(err_get_message(err), expected_message);
    delete_err(&err);
    (void)vec_pop(_diags);
  }

  // Asserts the token at @p index exists, has @p type, and its
  // location spans exactly @p text. read_tokens cases use this to pin
  // the whole token stream shape without per-token boilerplate.
  void expect_token(vec_t *tokens, size_t index, token_type_t type,
                    const char *text) {
    ASSERT_LT(index, vec_get_size(tokens)) << "index " << index;
    token_t *token = (token_t *)vec_get(tokens, index);
    ASSERT_NE(token, nullptr) << "index " << index;
    EXPECT_EQ(token_get_type(token), type) << "index " << index;
    EXPECT_TRUE(location_is(token_get_location(token), text))
        << "index " << index;
  }

  // Asserts the diagnostic at @p index carries the exact message.
  // Unlike assert_single_diag this does NOT drain: read_tokens cases
  // may push several diagnostics and TearDown releases them.
  void expect_diag_message(size_t index, const char *expected_message) {
    ASSERT_LT(index, vec_get_size(_diags)) << "index " << index;
    err_t *err = (err_t *)vec_get(_diags, index);
    ASSERT_NE(err, nullptr) << "index " << index;
    EXPECT_STREQ(err_get_message(err), expected_message) << "index " << index;
  }

  // Releases a token vector following the documented ownership order:
  // every element is an owned token deleted individually, then the
  // vector itself goes to delete_vec. Doubles as the ownership check:
  // any token the loop failed to own properly crashes or leaks here.
  void delete_all_tokens(vec_t **tokens) {
    ASSERT_NE(tokens, nullptr);
    ASSERT_NE(*tokens, nullptr);
    for (size_t i = 0; i < vec_get_size(*tokens); i++) {
      token_t *token = (token_t *)vec_get(*tokens, i);
      delete_token(&token);
    }
    delete_vec(tokens);
    EXPECT_EQ(*tokens, nullptr);
  }
};

// ---------------------------------------------------------------------------
// token_t API: create_token / delete_token / token_get_type /
// token_get_location
// ---------------------------------------------------------------------------

/**
 * Verifies create_token with a NULL location yields a token whose
 * location is fully zeroed (filename, both offsets, line/column), and
 * that the type round-trips.
 */
TEST_F(TestLexer, CreateTokenWithNullLocYieldsZeroedLocation) {
  token_t *token = create_token(_allocator, TOKEN_TYPE_KEYWORD, nullptr);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_KEYWORD);
  const location_t *loc = token_get_location(token);
  ASSERT_NE(loc, nullptr);
  EXPECT_EQ(loc->filename, nullptr);
  EXPECT_EQ(loc->begin.offset, nullptr);
  EXPECT_EQ(loc->begin.line, 0u);
  EXPECT_EQ(loc->begin.column, 0u);
  EXPECT_EQ(loc->end.offset, nullptr);
  EXPECT_EQ(loc->end.line, 0u);
  EXPECT_EQ(loc->end.column, 0u);
  delete_token(&token);
}

/**
 * Verifies create_token copies the given location by value and the
 * getters expose it: type round-trips, filename is the borrowed
 * pointer, and the span text matches via location_is.
 */
TEST_F(TestLexer, CreateTokenRoundTripsTypeAndLocation) {
  const char *src = "abc";
  location_t loc;
  loc.filename = "test.clux";
  loc.begin = make_position(src);
  loc.end = make_position(src + 3);
  loc.end.column = 4;
  token_t *token = create_token(_allocator, TOKEN_TYPE_IDENTIFIER, &loc);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_IDENTIFIER);
  const location_t *got = token_get_location(token);
  ASSERT_NE(got, nullptr);
  EXPECT_EQ(got->filename, loc.filename);
  EXPECT_EQ(got->begin.offset, src);
  EXPECT_EQ(got->end.offset, src + 3);
  EXPECT_EQ(got->end.column, 4u);
  EXPECT_TRUE(location_is(got, "abc"));
  delete_token(&token);
}

/**
 * Verifies delete_token's idempotence claim covers the NULL-safe
 * paths: repeated calls with a NULL double-pointer and repeated calls
 * through a pointer to a NULL token are all harmless no-ops. (The
 * stale non-NULL out-param path is NOT idempotent — delete_token does
 * not null the caller's variable — so it is deliberately not
 * exercised; see the contract note in the module report.)
 */
TEST_F(TestLexer, DeleteTokenIsIdempotent) {
  delete_token(nullptr); // NULL double-pointer, twice.
  delete_token(nullptr);
  token_t *token = nullptr;
  delete_token(&token); // Pointer to NULL token, twice.
  delete_token(&token);
  EXPECT_EQ(token, nullptr);
}

/**
 * Verifies delete_token is NULL-safe in both shapes: a NULL
 * double-pointer and a non-NULL pointer to a NULL token.
 */
TEST_F(TestLexer, DeleteTokenWithNullArgumentsIsSafe) {
  delete_token(nullptr); // NULL double-pointer.
  token_t *token = nullptr;
  delete_token(&token); // Pointer to NULL token.
  EXPECT_EQ(token, nullptr);
}

// ---------------------------------------------------------------------------
// lexer_read_whitespace
// ---------------------------------------------------------------------------

/**
 * Verifies an empty run at end of input returns NULL with no side
 * effects (the first byte being the NUL terminator).
 */
TEST_F(TestLexer, WhitespaceEmptyInputReturnsNull) {
  const char *src = "";
  position_t pos = make_position(src);
  token_t *token = lexer_read_whitespace(_allocator, &pos, "f", _diags);
  expect_no_match(token, pos, src);
}

/**
 * Verifies a non-whitespace first code point ('x') returns NULL with
 * no side effects (empty run, nothing consumed).
 */
TEST_F(TestLexer, WhitespaceNonSpaceFirstCharReturnsNull) {
  const char *src = "x  ";
  position_t pos = make_position(src);
  token_t *token = lexer_read_whitespace(_allocator, &pos, "f", _diags);
  expect_no_match(token, pos, src);
}

/**
 * Verifies a plain space run is consumed as one WHITESPACE token
 * spanning exactly the spaces, leaving the cursor at the letter.
 */
TEST_F(TestLexer, WhitespaceSpaceRunAdvancesCursor) {
  const char *src = "   x";
  position_t pos = make_position(src);
  token_t *token = lexer_read_whitespace(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_WHITESPACE);
  EXPECT_TRUE(location_is(token_get_location(token), "   "));
  EXPECT_EQ(pos.offset, src + 3);
  EXPECT_EQ(pos.line, 1u);
  EXPECT_EQ(pos.column, 4u);
  delete_token(&token);
}

/**
 * Verifies a mixed tab/newline/space run: the token covers all of it
 * and line/column track ('\n' moves to line 2, following spaces count
 * columns).
 */
TEST_F(TestLexer, WhitespaceTabNewlineRunTracksLineColumn) {
  const char *src = "\t\n  x";
  position_t pos = make_position(src);
  token_t *token = lexer_read_whitespace(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_WHITESPACE);
  EXPECT_TRUE(location_is(token_get_location(token), "\t\n  "));
  EXPECT_EQ(pos.offset, src + 4);
  EXPECT_EQ(pos.line, 2u) << "'\\n' inside a run must increment the line";
  EXPECT_EQ(pos.column, 3u) << "two spaces after the newline: col 1->3";
  delete_token(&token);
}

/**
 * Verifies a CRLF run: the pair counts as one line increment and the
 * following space advances the column.
 */
TEST_F(TestLexer, WhitespaceCrlfRunCountsSingleLine) {
  const char *src = "\r\n x";
  position_t pos = make_position(src);
  token_t *token = lexer_read_whitespace(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_WHITESPACE);
  EXPECT_TRUE(location_is(token_get_location(token), "\r\n "));
  EXPECT_EQ(pos.offset, src + 3);
  EXPECT_EQ(pos.line, 2u) << "CRLF must count as exactly one line";
  EXPECT_EQ(pos.column, 2u);
  delete_token(&token);
}

/**
 * Verifies the multi-byte Unicode whitespace U+3000 (ideographic
 * space) is accepted: 3 bytes consumed, column grows by 1 code point.
 */
TEST_F(TestLexer, WhitespaceUnicodeIdeographicSpaceAccepted) {
  const char *src = "\xE3\x80\x80x"; // U+3000 + 'x'
  position_t pos = make_position(src);
  token_t *token = lexer_read_whitespace(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_WHITESPACE);
  EXPECT_TRUE(location_is(token_get_location(token), "\xE3\x80\x80"));
  EXPECT_EQ(pos.offset, src + 3) << "U+3000 spans exactly 3 bytes";
  EXPECT_EQ(pos.column, 2u) << "one code point counts as one column";
  delete_token(&token);
}

/**
 * Verifies a whitespace run ending at EOF is still a valid token and
 * the cursor lands on the NUL terminator.
 */
TEST_F(TestLexer, WhitespaceRunAtEofIsToken) {
  const char *src = " \t";
  position_t pos = make_position(src);
  token_t *token = lexer_read_whitespace(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_WHITESPACE);
  EXPECT_TRUE(location_is(token_get_location(token), " \t"));
  EXPECT_EQ(pos.offset, src + 2);
  EXPECT_EQ(*pos.offset, '\0');
  delete_token(&token);
}

/**
 * Verifies an illegal UTF-8 byte at the very start of the run is a
 * lexical error: one diagnostic with the offending byte in hex, the
 * cursor advanced exactly one recovery byte, NULL returned.
 */
TEST_F(TestLexer, WhitespaceIllegalUtf8FirstByteIsError) {
  const char *src = "\x80 ";
  position_t pos = make_position(src);
  token_t *token = lexer_read_whitespace(_allocator, &pos, "f", _diags);
  EXPECT_EQ(token, nullptr);
  assert_single_diag("invalid unicode code: 0x80");
  EXPECT_EQ(pos.offset, src + 1)
      << "recovery consumes exactly one illegal byte";
  EXPECT_EQ(pos.column, 2u);
}

/**
 * Verifies an illegal UTF-8 byte in the middle of an otherwise valid
 * run: the error is raised, the cursor advances past the valid prefix
 * plus one recovery byte, and the diagnostic names the bad byte.
 */
TEST_F(TestLexer, WhitespaceIllegalUtf8MidRunIsError) {
  const char *src = "  \x80 x";
  position_t pos = make_position(src);
  token_t *token = lexer_read_whitespace(_allocator, &pos, "f", _diags);
  EXPECT_EQ(token, nullptr);
  assert_single_diag("invalid unicode code: 0x80");
  EXPECT_EQ(pos.offset, src + 3) << "two valid spaces plus one recovery byte";
  EXPECT_EQ(pos.column, 4u);
}

// ---------------------------------------------------------------------------
// lexer_read_comment
// ---------------------------------------------------------------------------

/**
 * Verifies the reader requires exactly "//" to match: a plain letter,
 * a lone '/', and a slash followed by something else all return NULL
 * with no side effects.
 */
TEST_F(TestLexer, CommentNoMatchReturnsNull) {
  const char *src = "x//y";
  position_t pos = make_position(src);
  expect_no_match(lexer_read_comment(_allocator, &pos, "f", _diags), pos, src);

  const char *slash = "/ /";
  position_t pos2 = make_position(slash);
  expect_no_match(
      lexer_read_comment(_allocator, &pos2, "f", _diags), pos2, slash);

  const char *slashStar = "/*";
  position_t pos3 = make_position(slashStar);
  expect_no_match(
      lexer_read_comment(_allocator, &pos3, "f", _diags), pos3, slashStar);
}

/**
 * Verifies a simple line comment terminated by '\n': the token spans
 * "// hello" and the cursor stops ON the newline (not consuming it).
 */
TEST_F(TestLexer, CommentStopsBeforeNewline) {
  const char *src = "// hello\nx";
  position_t pos = make_position(src);
  token_t *token = lexer_read_comment(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_COMMENT);
  EXPECT_TRUE(location_is(token_get_location(token), "// hello"));
  EXPECT_EQ(pos.offset, src + 8);
  EXPECT_EQ(*pos.offset, '\n') << "the newline must not be consumed";
  EXPECT_EQ(pos.line, 1u);
  EXPECT_EQ(pos.column, 9u);
  delete_token(&token);
}

/**
 * Verifies a comment at EOF without any newline is still a valid
 * token (the NUL terminator ends it cleanly).
 */
TEST_F(TestLexer, CommentAtEofWithoutNewlineIsToken) {
  const char *src = "// eof";
  position_t pos = make_position(src);
  token_t *token = lexer_read_comment(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_COMMENT);
  EXPECT_TRUE(location_is(token_get_location(token), "// eof"));
  EXPECT_EQ(pos.offset, src + 6);
  EXPECT_EQ(*pos.offset, '\0');
  delete_token(&token);
}

/**
 * Verifies a lone '\r' also terminates a line comment, again without
 * being consumed.
 */
TEST_F(TestLexer, CommentStopsBeforeCarriageReturn) {
  const char *src = "//x\ry";
  position_t pos = make_position(src);
  token_t *token = lexer_read_comment(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_COMMENT);
  EXPECT_TRUE(location_is(token_get_location(token), "//x"));
  EXPECT_EQ(pos.offset, src + 3);
  EXPECT_EQ(*pos.offset, '\r') << "the CR must not be consumed";
  delete_token(&token);
}

/**
 * Verifies the minimal empty comment "//": token spans exactly the two
 * slashes and the cursor stops at the newline.
 */
TEST_F(TestLexer, CommentEmptyBodyIsToken) {
  const char *src = "//\nx";
  position_t pos = make_position(src);
  token_t *token = lexer_read_comment(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_COMMENT);
  EXPECT_TRUE(location_is(token_get_location(token), "//"));
  EXPECT_EQ(pos.offset, src + 2);
  delete_token(&token);
}

/**
 * Verifies a multi-byte UTF-8 body is accepted (peek decodes a valid
 * code point and the whole comment becomes one token).
 */
TEST_F(TestLexer, CommentUtf8BodyIsToken) {
  const char *src = "// \xE4\xB8\xAD\nx"; // "// 中\nx"
  position_t pos = make_position(src);
  token_t *token = lexer_read_comment(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_COMMENT);
  EXPECT_TRUE(location_is(token_get_location(token), "// \xE4\xB8\xAD"));
  EXPECT_EQ(pos.offset, src + 6);
  delete_token(&token);
}

/**
 * Verifies an illegal UTF-8 byte inside the comment body is a lexical
 * error: one diagnostic naming the byte, cursor advanced past the
 * slashes plus one recovery byte, NULL returned.
 */
TEST_F(TestLexer, CommentIllegalUtf8InBodyIsError) {
  const char *src = "// \x80\n";
  position_t pos = make_position(src);
  token_t *token = lexer_read_comment(_allocator, &pos, "f", _diags);
  EXPECT_EQ(token, nullptr);
  assert_single_diag("invalid unicode code: 0x80");
  EXPECT_EQ(pos.offset, src + 4) << "'//', a space, then one recovery byte";
}

// ---------------------------------------------------------------------------
// lexer_read_multiline_comment
// ---------------------------------------------------------------------------

/**
 * Verifies the reader requires exactly a slash followed by a star to
 * match: a letter, a lone slash, and a double-slash line comment all
 * return NULL with no side effects.
 */
TEST_F(TestLexer, MultilineCommentNoMatchReturnsNull) {
  const char *src = "x/*";
  position_t pos = make_position(src);
  expect_no_match(
      lexer_read_multiline_comment(_allocator, &pos, "f", _diags), pos, src);

  const char *slash = " /";
  position_t pos2 = make_position(slash);
  expect_no_match(lexer_read_multiline_comment(_allocator, &pos2, "f", _diags),
                  pos2,
                  slash);

  const char *lineComment = "//x";
  position_t pos3 = make_position(lineComment);
  expect_no_match(lexer_read_multiline_comment(_allocator, &pos3, "f", _diags),
                  pos3,
                  lineComment);
}

/**
 * Verifies the minimal open-pair + star + closer sequence is consumed
 * whole (the body star is immediately followed by the closing
 * star-slash).
 */
TEST_F(TestLexer, MultilineCommentMinimalIsToken) {
  const char *src = "/**/x";
  position_t pos = make_position(src);
  token_t *token = lexer_read_multiline_comment(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_MULTILINE_COMMENT);
  EXPECT_TRUE(location_is(token_get_location(token), "/**/"));
  EXPECT_EQ(pos.offset, src + 4);
  delete_token(&token);
}

/**
 * Verifies a nested-looking body (a second open pair inside) closes
 * at the FIRST star-slash (nesting is not tracked): the token spans 8
 * bytes and the cursor lands on the trailing 'x'.
 */
TEST_F(TestLexer, MultilineCommentNestedLookingClosesAtFirstStarSlash) {
  const char *src = "/* /* */x";
  position_t pos = make_position(src);
  token_t *token = lexer_read_multiline_comment(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_MULTILINE_COMMENT);
  EXPECT_TRUE(location_is(token_get_location(token), "/* /* */"));
  EXPECT_EQ(pos.offset, src + 8);
  EXPECT_EQ(*pos.offset, 'x');
  delete_token(&token);
}

/**
 * Verifies '*' and '/' inside the body that do not form the closing
 * pair are consumed as body bytes.
 */
TEST_F(TestLexer, MultilineCommentBodyWithStarsAndSlashes) {
  const char *src = "/*a*b/c*/x";
  position_t pos = make_position(src);
  token_t *token = lexer_read_multiline_comment(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_MULTILINE_COMMENT);
  EXPECT_TRUE(location_is(token_get_location(token), "/*a*b/c*/"));
  EXPECT_EQ(pos.offset, src + 9) << "the closing */ must be consumed";
  EXPECT_EQ(*pos.offset, 'x');
  delete_token(&token);
}

/**
 * Verifies a body star directly before the closer (open pair, star,
 * star, slash) is consumed whole: the star at the body position sees
 * a slash behind it, so the comment closes there.
 */
TEST_F(TestLexer, MultilineCommentTripleStarIsToken) {
  const char *src = "/***/x";
  position_t pos = make_position(src);
  token_t *token = lexer_read_multiline_comment(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_MULTILINE_COMMENT);
  EXPECT_TRUE(location_is(token_get_location(token), "/***/"));
  EXPECT_EQ(pos.offset, src + 5);
  delete_token(&token);
}

/**
 * Verifies a comment whose closing star-slash sits exactly at EOF is a
 * valid token and the cursor lands on the NUL terminator.
 */
TEST_F(TestLexer, MultilineCommentCloseAtEofIsToken) {
  const char *src = "/*x*/";
  position_t pos = make_position(src);
  token_t *token = lexer_read_multiline_comment(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_MULTILINE_COMMENT);
  EXPECT_TRUE(location_is(token_get_location(token), "/*x*/"));
  EXPECT_EQ(pos.offset, src + 5);
  EXPECT_EQ(*pos.offset, '\0');
  delete_token(&token);
}

/**
 * Verifies an unterminated comment reaching EOF is a lexical error:
 * one diagnostic with the "unterminated" message and the cursor at the
 * NUL terminator.
 */
TEST_F(TestLexer, MultilineCommentUnterminatedAtEofIsError) {
  const char *src = "/*abc";
  position_t pos = make_position(src);
  token_t *token = lexer_read_multiline_comment(_allocator, &pos, "f", _diags);
  EXPECT_EQ(token, nullptr);
  assert_single_diag("unterminated /* comment");
  EXPECT_EQ(pos.offset, src + 5);
  EXPECT_EQ(*pos.offset, '\0');
}

/**
 * Verifies the bare slash-star opener at EOF is already an
 * unterminated error with the cursor advanced past the two opener
 * bytes.
 */
TEST_F(TestLexer, MultilineCommentBareOpenAtEofIsError) {
  const char *src = "/*";
  position_t pos = make_position(src);
  token_t *token = lexer_read_multiline_comment(_allocator, &pos, "f", _diags);
  EXPECT_EQ(token, nullptr);
  assert_single_diag("unterminated /* comment");
  EXPECT_EQ(pos.offset, src + 2);
}

/**
 * Verifies a trailing '*' without a following '/' does NOT close the
 * comment: it is consumed as body and the run then hits EOF as an
 * unterminated error.
 */
TEST_F(TestLexer, MultilineCommentTrailingStarWithoutSlashIsError) {
  const char *src = "/*ab*";
  position_t pos = make_position(src);
  token_t *token = lexer_read_multiline_comment(_allocator, &pos, "f", _diags);
  EXPECT_EQ(token, nullptr);
  assert_single_diag("unterminated /* comment");
  EXPECT_EQ(pos.offset, src + 5)
      << "the lone trailing '*' is consumed as body, then EOF";
}

/**
 * Verifies an illegal UTF-8 byte inside the body is a lexical error:
 * one diagnostic naming the byte, cursor past the opener plus one
 * recovery byte.
 */
TEST_F(TestLexer, MultilineCommentIllegalUtf8InBodyIsError) {
  const char *src = "/*\x80*/";
  position_t pos = make_position(src);
  token_t *token = lexer_read_multiline_comment(_allocator, &pos, "f", _diags);
  EXPECT_EQ(token, nullptr);
  assert_single_diag("invalid unicode code: 0x80");
  EXPECT_EQ(pos.offset, src + 3);
}

// ---------------------------------------------------------------------------
// lexer_read_identifier
// ---------------------------------------------------------------------------

/**
 * Verifies the reader rejects non-start code points: end of input, a
 * digit, and punctuation all return NULL with no side effects.
 */
TEST_F(TestLexer, IdentifierNonStartCharsReturnNull) {
  const char *empty = "";
  position_t pos = make_position(empty);
  expect_no_match(
      lexer_read_identifier(_allocator, &pos, "f", _diags), pos, empty);

  const char *digit = "1abc";
  position_t pos2 = make_position(digit);
  expect_no_match(
      lexer_read_identifier(_allocator, &pos2, "f", _diags), pos2, digit);

  const char *plus = "+abc";
  position_t pos3 = make_position(plus);
  expect_no_match(
      lexer_read_identifier(_allocator, &pos3, "f", _diags), pos3, plus);

  const char *paren = "(abc)";
  position_t pos4 = make_position(paren);
  expect_no_match(
      lexer_read_identifier(_allocator, &pos4, "f", _diags), pos4, paren);
}

/**
 * Verifies a plain ASCII identifier is consumed up to the first
 * non-part code point (the space) with exact byte/column accounting.
 */
TEST_F(TestLexer, IdentifierAsciiAdvancesCursor) {
  const char *src = "abc x";
  position_t pos = make_position(src);
  token_t *token = lexer_read_identifier(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_IDENTIFIER);
  EXPECT_TRUE(location_is(token_get_location(token), "abc"));
  EXPECT_EQ(pos.offset, src + 3);
  EXPECT_EQ(pos.line, 1u);
  EXPECT_EQ(pos.column, 4u);
  delete_token(&token);
}

/**
 * Verifies '_' and '$' are valid both as the start and as continuation
 * characters, alongside digits.
 */
TEST_F(TestLexer, IdentifierUnderscoreDollarStartAndParts) {
  const char *src = "_$a1 x";
  position_t pos = make_position(src);
  token_t *token = lexer_read_identifier(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_IDENTIFIER);
  EXPECT_TRUE(location_is(token_get_location(token), "_$a1"));
  EXPECT_EQ(pos.offset, src + 4);

  const char *dollar = "$x y";
  position_t pos2 = make_position(dollar);
  token_t *token2 = lexer_read_identifier(_allocator, &pos2, "f", _diags);
  ASSERT_NE(token2, nullptr);
  EXPECT_EQ(token_get_type(token2), TOKEN_TYPE_IDENTIFIER);
  EXPECT_TRUE(location_is(token_get_location(token2), "$x"));
  delete_token(&token);
  delete_token(&token2);
}

/**
 * Verifies an exact keyword match is tagged TOKEN_TYPE_KEYWORD.
 */
TEST_F(TestLexer, IdentifierExactKeywordTaggedKeyword) {
  const char *src = "if x";
  position_t pos = make_position(src);
  token_t *token = lexer_read_identifier(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_KEYWORD);
  EXPECT_TRUE(location_is(token_get_location(token), "if"));
  EXPECT_EQ(pos.offset, src + 2);
  delete_token(&token);
}

/**
 * Verifies the "struct" keyword is registered in the keyword table:
 * through the real token stream (lexer_read_tokens) "struct x" must
 * lex to KEYWORD("struct"), WHITESPACE, IDENTIFIER("x") — the
 * regression nail for the cunion-round bug class where a new keyword
 * missed its keywords[] entry and lexed as an IDENTIFIER, leaving the
 * parser rule that matches on it unreachable.
 */
TEST_F(TestLexer, StructKeywordRegisteredTaggedKeywordInStream) {
  const char *src = "struct x";
  position_t pos = make_position(src);
  vec_t *tokens = lexer_read_tokens(_allocator, &pos, "f", _diags);
  ASSERT_EQ(vec_get_size(_diags), 0u);
  ASSERT_EQ(vec_get_size(tokens), 3u)
      << "\"struct x\" must lex to KEYWORD, WHITESPACE, IDENTIFIER";
  expect_token(tokens, 0, TOKEN_TYPE_KEYWORD, "struct");
  expect_token(tokens, 1, TOKEN_TYPE_WHITESPACE, " ");
  expect_token(tokens, 2, TOKEN_TYPE_IDENTIFIER, "x");
  delete_all_tokens(&tokens);
}

/**
 * Verifies a keyword consumed entirely at EOF still resolves via the
 * keyword table ("while" with no trailing character).
 */
TEST_F(TestLexer, IdentifierKeywordAtEofTaggedKeyword) {
  const char *src = "while";
  position_t pos = make_position(src);
  token_t *token = lexer_read_identifier(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_KEYWORD);
  EXPECT_TRUE(location_is(token_get_location(token), "while"));
  EXPECT_EQ(pos.offset, src + 5);
  EXPECT_EQ(*pos.offset, '\0');
  delete_token(&token);
}

/**
 * Verifies a keyword-prefixed identifier stays TOKEN_TYPE_IDENTIFIER
 * ("iffy" must match the full span, not just the prefix "if").
 * Regression nail for the keyword boundary logic.
 */
TEST_F(TestLexer, IdentifierKeywordPrefixStaysIdentifier) {
  const char *src = "iffy x";
  position_t pos = make_position(src);
  token_t *token = lexer_read_identifier(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_IDENTIFIER);
  EXPECT_TRUE(location_is(token_get_location(token), "iffy"));
  EXPECT_EQ(pos.offset, src + 4);
  delete_token(&token);
}

/**
 * Verifies a keyword followed by an identifier part character stays an
 * identifier ("true1": the continuation scan eats the digit so the
 * span no longer equals "true").
 */
TEST_F(TestLexer, IdentifierKeywordWithDigitSuffixStaysIdentifier) {
  const char *src = "true1 x";
  position_t pos = make_position(src);
  token_t *token = lexer_read_identifier(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_IDENTIFIER);
  EXPECT_TRUE(location_is(token_get_location(token), "true1"));
  EXPECT_EQ(pos.offset, src + 5);
  delete_token(&token);
}

/**
 * Verifies a Unicode (CJK) identifier is accepted: 2 code points = 6
 * bytes, column grows by 2 (code points, not bytes).
 */
TEST_F(TestLexer, IdentifierUnicodeCjkAccepted) {
  const char *src = "\xE5\x8F\x98\xE9\x87\x8F x"; // "变量 x"
  position_t pos = make_position(src);
  token_t *token = lexer_read_identifier(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_IDENTIFIER);
  EXPECT_TRUE(
      location_is(token_get_location(token), "\xE5\x8F\x98\xE9\x87\x8F"));
  EXPECT_EQ(pos.offset, src + 6);
  EXPECT_EQ(pos.column, 3u) << "two CJK code points advance col 1->3";
  delete_token(&token);
}

/**
 * Verifies an illegal UTF-8 byte at the identifier start is a lexical
 * error: one diagnostic, cursor advanced one recovery byte.
 */
TEST_F(TestLexer, IdentifierIllegalUtf8StartIsError) {
  const char *src = "\x80"
                    "bc";
  position_t pos = make_position(src);
  token_t *token = lexer_read_identifier(_allocator, &pos, "f", _diags);
  EXPECT_EQ(token, nullptr);
  assert_single_diag("invalid unicode code: 0x80");
  EXPECT_EQ(pos.offset, src + 1);
}

/**
 * Verifies an illegal UTF-8 byte after a valid prefix is a lexical
 * error and the cursor keeps the valid prefix consumed.
 */
TEST_F(TestLexer, IdentifierIllegalUtf8MidIdentifierIsError) {
  const char *src = "ab\x80"
                    "c";
  position_t pos = make_position(src);
  token_t *token = lexer_read_identifier(_allocator, &pos, "f", _diags);
  EXPECT_EQ(token, nullptr);
  assert_single_diag("invalid unicode code: 0x80");
  EXPECT_EQ(pos.offset, src + 3) << "'a', 'b', then one recovery byte";
}

/**
 * Verifies an identifier running to EOF (no terminator) is a valid
 * token with the cursor on the NUL byte.
 */
TEST_F(TestLexer, IdentifierAtEofIsToken) {
  const char *src = "abc";
  position_t pos = make_position(src);
  token_t *token = lexer_read_identifier(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_IDENTIFIER);
  EXPECT_TRUE(location_is(token_get_location(token), "abc"));
  EXPECT_EQ(pos.offset, src + 3);
  EXPECT_EQ(*pos.offset, '\0');
  delete_token(&token);
}

/**
 * Verifies a '#'-prefixed identifier is tagged TOKEN_TYPE_BUILTIN: the
 * location span includes the leading '#' (loc->begin sits on it), the
 * cursor advances past all four bytes of "#foo", and the column counts
 * the '#' as one column.
 */
TEST_F(TestLexer, BuiltinHashPrefixIsBuiltinToken) {
  const char *src = "#foo x";
  position_t pos = make_position(src);
  token_t *token = lexer_read_identifier(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_BUILTIN);
  const location_t *loc = token_get_location(token);
  ASSERT_NE(loc, nullptr);
  EXPECT_EQ(loc->begin.offset, src) << "the span must start at the '#'";
  EXPECT_TRUE(location_is(loc, "#foo"));
  EXPECT_EQ(pos.offset, src + 4);
  EXPECT_EQ(pos.column, 5u) << "'#' plus three letters: column 1 -> 5";
  delete_token(&token);
}

/**
 * Verifies a '#'-prefixed token whose text collides with a keyword
 * ("#for", "#bool") is still TOKEN_TYPE_BUILTIN: the leading '#' skips
 * the keyword table entirely.
 */
TEST_F(TestLexer, BuiltinKeywordTextAfterHashStaysBuiltin) {
  const char *src = "#for x";
  position_t pos = make_position(src);
  token_t *token = lexer_read_identifier(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_BUILTIN)
      << "'#'-prefixed text must skip the keyword table";
  EXPECT_TRUE(location_is(token_get_location(token), "#for"));
  delete_token(&token);

  const char *boolSrc = "#bool x";
  position_t pos2 = make_position(boolSrc);
  token_t *token2 = lexer_read_identifier(_allocator, &pos2, "f", _diags);
  ASSERT_NE(token2, nullptr);
  EXPECT_EQ(token_get_type(token2), TOKEN_TYPE_BUILTIN);
  EXPECT_TRUE(location_is(token_get_location(token2), "#bool"));
  delete_token(&token2);
}

/**
 * Verifies the builtin's identifier part follows the same start rules
 * as plain identifiers: '_' and '$' ("#_x", "#$x") and a Unicode
 * IDStart ("#变量") are all accepted and tagged TOKEN_TYPE_BUILTIN.
 */
TEST_F(TestLexer, BuiltinIdentifierPartAcceptsUnderscoreDollarUnicode) {
  const char *underscore = "#_x y";
  position_t pos = make_position(underscore);
  token_t *token = lexer_read_identifier(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_BUILTIN);
  EXPECT_TRUE(location_is(token_get_location(token), "#_x"));
  delete_token(&token);

  const char *dollar = "#$x y";
  position_t pos2 = make_position(dollar);
  token_t *token2 = lexer_read_identifier(_allocator, &pos2, "f", _diags);
  ASSERT_NE(token2, nullptr);
  EXPECT_EQ(token_get_type(token2), TOKEN_TYPE_BUILTIN);
  EXPECT_TRUE(location_is(token_get_location(token2), "#$x"));
  delete_token(&token2);

  const char *cjk = "#\xE5\x8F\x98\xE9\x87\x8F x"; // "#变量 x"
  position_t pos3 = make_position(cjk);
  token_t *token3 = lexer_read_identifier(_allocator, &pos3, "f", _diags);
  ASSERT_NE(token3, nullptr);
  EXPECT_EQ(token_get_type(token3), TOKEN_TYPE_BUILTIN);
  EXPECT_TRUE(
      location_is(token_get_location(token3), "#\xE5\x8F\x98\xE9\x87\x8F"));
  EXPECT_EQ(pos3.offset, cjk + 7) << "'#' plus 6 CJK bytes";
  EXPECT_EQ(pos3.column, 4u) << "'#' and two code points: column 1 -> 4";
  delete_token(&token3);
}

/**
 * Verifies a lone '#' at EOF is a lexical error: the consumed '#' has
 * already committed the reader to a builtin, so exactly one "missing
 * builtin name" diagnostic is pushed, the '#' counts as consumed (the
 * cursor sits on the NUL terminator), and NULL is returned.
 */
TEST_F(TestLexer, BuiltinLoneHashAtEofIsError) {
  const char *src = "#";
  position_t pos = make_position(src);
  token_t *token = lexer_read_identifier(_allocator, &pos, "f", _diags);
  EXPECT_EQ(token, nullptr);
  assert_single_diag("missing builtin name");
  EXPECT_EQ(pos.offset, src + 1) << "the '#' is consumed";
  EXPECT_EQ(*pos.offset, '\0');
  EXPECT_EQ(pos.column, 2u) << "the consumed '#' advanced the column";
}

/**
 * Verifies '#' followed by a non-identifier-start byte ('(', '1', ' ')
 * is the same "missing builtin name" lexical error, NOT a no-match:
 * exactly one diagnostic per input, the cursor advanced past only the
 * '#' (the offending byte stays unconsumed as the recovery point), and
 * NULL returned.
 */
TEST_F(TestLexer, BuiltinHashFollowedByNonIdStartIsError) {
  const char *paren = "#(x";
  position_t pos = make_position(paren);
  token_t *token = lexer_read_identifier(_allocator, &pos, "f", _diags);
  EXPECT_EQ(token, nullptr);
  assert_single_diag("missing builtin name");
  EXPECT_EQ(pos.offset, paren + 1) << "only the '#' is consumed";
  EXPECT_EQ(*pos.offset, '(') << "the '(' must stay unconsumed";
  EXPECT_EQ(pos.column, 2u);

  const char *digit = "#1x";
  position_t pos2 = make_position(digit);
  token = lexer_read_identifier(_allocator, &pos2, "f", _diags);
  EXPECT_EQ(token, nullptr);
  assert_single_diag("missing builtin name");
  EXPECT_EQ(pos2.offset, digit + 1) << "only the '#' is consumed";
  EXPECT_EQ(*pos2.offset, '1') << "the digit must stay unconsumed";

  const char *space = "# x";
  position_t pos3 = make_position(space);
  token = lexer_read_identifier(_allocator, &pos3, "f", _diags);
  EXPECT_EQ(token, nullptr);
  assert_single_diag("missing builtin name");
  EXPECT_EQ(pos3.offset, space + 1) << "only the '#' is consumed";
  EXPECT_EQ(*pos3.offset, ' ') << "the space must stay unconsumed";
}

/**
 * Verifies '#' followed by an illegal UTF-8 byte takes the existing
 * lexical-error path: exactly one "invalid unicode code" diagnostic,
 * the cursor advances past the '#' plus one recovery byte, NULL
 * returned.
 */
TEST_F(TestLexer, BuiltinHashFollowedByIllegalUtf8IsError) {
  const char *src = "#\x80"
                    "c";
  position_t pos = make_position(src);
  token_t *token = lexer_read_identifier(_allocator, &pos, "f", _diags);
  EXPECT_EQ(token, nullptr);
  assert_single_diag("invalid unicode code: 0x80");
  EXPECT_EQ(pos.offset, src + 2) << "'#' plus one recovery byte";
}

/**
 * Verifies the success write-back of *position across builtin reads:
 * "#ab#cd" first yields a BUILTIN "#ab", and the second call, resuming
 * from the written-back cursor, reads "#cd" as another BUILTIN whose
 * begin sits on the original src+3 — then lands on the NUL terminator.
 * Also pins BUILTIN tokens running into EOF.
 */
TEST_F(TestLexer, BuiltinWriteBackLetsNextReadSeeNextHash) {
  const char *src = "#ab#cd";
  position_t pos = make_position(src);
  token_t *token = lexer_read_identifier(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_BUILTIN);
  EXPECT_TRUE(location_is(token_get_location(token), "#ab"));
  EXPECT_EQ(pos.offset, src + 3);
  EXPECT_EQ(pos.column, 4u);
  delete_token(&token);

  token_t *token2 = lexer_read_identifier(_allocator, &pos, "f", _diags);
  ASSERT_NE(token2, nullptr) << "the second read must resume at the next '#'";
  EXPECT_EQ(token_get_type(token2), TOKEN_TYPE_BUILTIN);
  const location_t *loc = token_get_location(token2);
  ASSERT_NE(loc, nullptr);
  EXPECT_EQ(loc->begin.offset, src + 3);
  EXPECT_TRUE(location_is(loc, "#cd"));
  EXPECT_EQ(pos.offset, src + 6);
  EXPECT_EQ(*pos.offset, '\0');
  EXPECT_EQ(pos.column, 7u);
  delete_token(&token2);
}

/**
 * Verifies '_' is accepted as an identifier CONTINUATION character by
 * the scan loop: "ab_c" stays one TOKEN_TYPE_IDENTIFIER and "#a_b"
 * stays one TOKEN_TYPE_BUILTIN (no split at the underscore).
 */
TEST_F(TestLexer, IdentifierUnderscoreInContinuationAccepted) {
  const char *src = "ab_c x";
  position_t pos = make_position(src);
  token_t *token = lexer_read_identifier(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_IDENTIFIER);
  EXPECT_TRUE(location_is(token_get_location(token), "ab_c"));
  EXPECT_EQ(pos.offset, src + 4);
  delete_token(&token);

  const char *builtin = "#a_b x";
  position_t pos2 = make_position(builtin);
  token_t *token2 = lexer_read_identifier(_allocator, &pos2, "f", _diags);
  ASSERT_NE(token2, nullptr);
  EXPECT_EQ(token_get_type(token2), TOKEN_TYPE_BUILTIN);
  EXPECT_TRUE(location_is(token_get_location(token2), "#a_b"));
  EXPECT_EQ(pos2.offset, builtin + 4);
  delete_token(&token2);
}

// ---------------------------------------------------------------------------
// lexer_read_character
// ---------------------------------------------------------------------------

/**
 * Verifies the reader only matches an opening single quote: a letter
 * and a double quote both return NULL with no side effects.
 */
TEST_F(TestLexer, CharacterNoMatchReturnsNull) {
  const char *src = "x'a'";
  position_t pos = make_position(src);
  expect_no_match(
      lexer_read_character(_allocator, &pos, "f", _diags), pos, src);

  const char *dquote = "\"a\"";
  position_t pos2 = make_position(dquote);
  expect_no_match(
      lexer_read_character(_allocator, &pos2, "f", _diags), pos2, dquote);
}

/**
 * Verifies a simple 'a' literal: token spans the 3 bytes including
 * both quotes.
 */
TEST_F(TestLexer, CharacterSimpleLiteral) {
  const char *src = "'a'x";
  position_t pos = make_position(src);
  token_t *token = lexer_read_character(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_CHARACTER);
  EXPECT_TRUE(location_is(token_get_location(token), "'a'"));
  EXPECT_EQ(pos.offset, src + 3);
  EXPECT_EQ(pos.column, 4u);
  delete_token(&token);
}

/**
 * Verifies the empty literal '' is accepted as a complete CHARACTER
 * token spanning both quotes (pins the actual close-quote behavior:
 * the loop sees the second quote immediately and breaks).
 */
TEST_F(TestLexer, CharacterEmptyLiteralIsToken) {
  const char *src = "''x";
  position_t pos = make_position(src);
  token_t *token = lexer_read_character(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_CHARACTER);
  EXPECT_TRUE(location_is(token_get_location(token), "''"));
  EXPECT_EQ(pos.offset, src + 2);
  delete_token(&token);
}

/**
 * Verifies the backslash-escaped quote '\'' consumes both the escape
 * and the quote as ONE code point, then the real closer ends the
 * token.
 */
TEST_F(TestLexer, CharacterEscapedQuoteIsToken) {
  const char *src = "'\\''x"; // bytes: ' \ ' ' x
  position_t pos = make_position(src);
  token_t *token = lexer_read_character(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_CHARACTER);
  EXPECT_TRUE(location_is(token_get_location(token), "'\\''"));
  EXPECT_EQ(pos.offset, src + 4);
  delete_token(&token);
}

/**
 * Verifies the escaped backslash '\\': the escape pair is consumed as
 * one unit and the following quote closes the literal.
 */
TEST_F(TestLexer, CharacterEscapedBackslashIsToken) {
  const char *src = "'\\\\'x"; // bytes: ' \ \ ' x
  position_t pos = make_position(src);
  token_t *token = lexer_read_character(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_CHARACTER);
  EXPECT_TRUE(location_is(token_get_location(token), "'\\\\'"));
  EXPECT_EQ(pos.offset, src + 4);
  delete_token(&token);
}

/**
 * Verifies a multi-byte character literal '中': 5 bytes total, column
 * grows by 3 (open quote, one code point, close quote).
 */
TEST_F(TestLexer, CharacterMultiByteLiteral) {
  const char *src = "'\xE4\xB8\xAD'x"; // '中'x
  position_t pos = make_position(src);
  token_t *token = lexer_read_character(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_CHARACTER);
  EXPECT_TRUE(location_is(token_get_location(token), "'\xE4\xB8\xAD'"));
  EXPECT_EQ(pos.offset, src + 5);
  EXPECT_EQ(pos.column, 4u);
  delete_token(&token);
}

/**
 * Verifies EOF inside the literal is an error: peek returns -1 at the
 * NUL terminator, the "missing terminating" diagnostic is pushed, and
 * the cursor stays at the farthest consumed byte.
 */
TEST_F(TestLexer, CharacterEofInsideLiteralIsError) {
  const char *src = "'a";
  position_t pos = make_position(src);
  token_t *token = lexer_read_character(_allocator, &pos, "f", _diags);
  EXPECT_EQ(token, nullptr);
  assert_single_diag("missing terminating ' character");
  EXPECT_EQ(pos.offset, src + 2);
  EXPECT_EQ(*pos.offset, '\0');
}

/**
 * Verifies a literal '\n' before the closing quote is an error, and
 * the newline itself is consumed as part of the failed read (line
 * moves to 2).
 */
TEST_F(TestLexer, CharacterNewlineInsideLiteralIsError) {
  const char *src = "'a\nb";
  position_t pos = make_position(src);
  token_t *token = lexer_read_character(_allocator, &pos, "f", _diags);
  EXPECT_EQ(token, nullptr);
  assert_single_diag("missing terminating ' character");
  EXPECT_EQ(pos.offset, src + 3);
  EXPECT_EQ(pos.line, 2u) << "the offending newline is consumed";
  EXPECT_EQ(pos.column, 1u);
}

/**
 * Verifies a literal '\r' before the closing quote is the same
 * "missing terminating" error with the CR consumed.
 */
TEST_F(TestLexer, CharacterCarriageReturnInsideLiteralIsError) {
  const char *src = "'a\rb";
  position_t pos = make_position(src);
  token_t *token = lexer_read_character(_allocator, &pos, "f", _diags);
  EXPECT_EQ(token, nullptr);
  assert_single_diag("missing terminating ' character");
  EXPECT_EQ(pos.offset, src + 3);
  EXPECT_EQ(pos.line, 2u);
  EXPECT_EQ(pos.column, 1u);
}

/**
 * Verifies a trailing backslash at EOF: the escape branch consumes one
 * code point, position_next then hits the NUL terminator (peek's -1
 * overload), and the read fails with the missing-quote error without
 * advancing past EOF. Pins the peek -1 disambiguation.
 */
TEST_F(TestLexer, CharacterBackslashAtEofIsError) {
  const char *src = "'a\\"; // bytes: ' a backslash NUL
  position_t pos = make_position(src);
  token_t *token = lexer_read_character(_allocator, &pos, "f", _diags);
  EXPECT_EQ(token, nullptr);
  assert_single_diag("missing terminating ' character");
  EXPECT_EQ(pos.offset, src + 3) << "escape consumed, EOF not moved past";
  EXPECT_EQ(pos.column, 4u);
}

// ---------------------------------------------------------------------------
// lexer_read_string
// ---------------------------------------------------------------------------

/**
 * Verifies the reader only matches an opening double quote: a letter
 * and a single-quoted literal both return NULL with no side effects.
 */
TEST_F(TestLexer, StringNoMatchReturnsNull) {
  const char *src = "x\"a\"";
  position_t pos = make_position(src);
  expect_no_match(lexer_read_string(_allocator, &pos, "f", _diags), pos, src);

  const char *squote = "'a'";
  position_t pos2 = make_position(squote);
  expect_no_match(
      lexer_read_string(_allocator, &pos2, "f", _diags), pos2, squote);
}

/**
 * Verifies a simple "abc" literal: STRING token, span includes both
 * quotes, cursor after the closer.
 */
TEST_F(TestLexer, StringSimpleLiteral) {
  const char *src = "\"abc\"x";
  position_t pos = make_position(src);
  token_t *token = lexer_read_string(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_STRING);
  EXPECT_TRUE(location_is(token_get_location(token), "\"abc\""));
  EXPECT_EQ(pos.offset, src + 5);
  EXPECT_EQ(pos.column, 6u);
  delete_token(&token);
}

/**
 * Verifies the escaped quote "a\"b": the backslash pair is one unit,
 * the inner quote does not close the string.
 */
TEST_F(TestLexer, StringEscapedQuoteIsToken) {
  const char *src = "\"a\\\"b\"x"; // bytes: " a \ " b " x
  position_t pos = make_position(src);
  token_t *token = lexer_read_string(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_STRING);
  EXPECT_TRUE(location_is(token_get_location(token), "\"a\\\"b\""));
  EXPECT_EQ(pos.offset, src + 6);
  delete_token(&token);
}

/**
 * Verifies the escaped backslash "a\\b" consumes both backslashes as
 * one unit and the final quote still closes.
 */
TEST_F(TestLexer, StringEscapedBackslashIsToken) {
  const char *src = "\"a\\\\b\"x"; // bytes: " a \ \ b " x
  position_t pos = make_position(src);
  token_t *token = lexer_read_string(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_STRING);
  EXPECT_TRUE(location_is(token_get_location(token), "\"a\\\\b\""));
  EXPECT_EQ(pos.offset, src + 6);
  delete_token(&token);
}

/**
 * Verifies the empty string "" is a valid STRING token spanning both
 * quotes.
 */
TEST_F(TestLexer, StringEmptyLiteralIsToken) {
  const char *src = "\"\"x";
  position_t pos = make_position(src);
  token_t *token = lexer_read_string(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_STRING);
  EXPECT_TRUE(location_is(token_get_location(token), "\"\""));
  EXPECT_EQ(pos.offset, src + 2);
  delete_token(&token);
}

/**
 * Verifies EOF inside the string is an error with the exact
 * "missing terminating \" message and the cursor left at the farthest
 * consumed byte.
 */
TEST_F(TestLexer, StringEofInsideLiteralIsError) {
  const char *src = "\"abc";
  position_t pos = make_position(src);
  token_t *token = lexer_read_string(_allocator, &pos, "f", _diags);
  EXPECT_EQ(token, nullptr);
  assert_single_diag("missing terminating \" character");
  EXPECT_EQ(pos.offset, src + 4);
  EXPECT_EQ(*pos.offset, '\0');
}

/**
 * Verifies a literal newline inside the string is an error and the
 * offending newline is consumed (line moves to 2).
 */
TEST_F(TestLexer, StringNewlineInsideLiteralIsError) {
  const char *src = "\"ab\nc";
  position_t pos = make_position(src);
  token_t *token = lexer_read_string(_allocator, &pos, "f", _diags);
  EXPECT_EQ(token, nullptr);
  assert_single_diag("missing terminating \" character");
  EXPECT_EQ(pos.offset, src + 4);
  EXPECT_EQ(pos.line, 2u);
  EXPECT_EQ(pos.column, 1u);
}

/**
 * Verifies a literal carriage return inside the string is the same
 * missing-quote error as '\n' (both line terminators are rejected
 * inside string literals), with the CR consumed.
 */
TEST_F(TestLexer, StringCarriageReturnInsideLiteralIsError) {
  const char *src = "\"ab\rc";
  position_t pos = make_position(src);
  token_t *token = lexer_read_string(_allocator, &pos, "f", _diags);
  EXPECT_EQ(token, nullptr);
  assert_single_diag("missing terminating \" character");
  EXPECT_EQ(pos.offset, src + 4);
  EXPECT_EQ(pos.line, 2u);
  EXPECT_EQ(pos.column, 1u);
}

/**
 * Verifies a trailing backslash at EOF inside the string: the escape
 * consumes one code point, the second position_next hits EOF, and the
 * missing-quote error fires with the cursor at the last byte.
 */
TEST_F(TestLexer, StringBackslashAtEofIsError) {
  const char *src = "\"a\\";
  position_t pos = make_position(src);
  token_t *token = lexer_read_string(_allocator, &pos, "f", _diags);
  EXPECT_EQ(token, nullptr);
  assert_single_diag("missing terminating \" character");
  EXPECT_EQ(pos.offset, src + 3);
}

// ---------------------------------------------------------------------------
// lexer_read_numeric
// ---------------------------------------------------------------------------

/**
 * Verifies the reader only matches a leading decimal digit: a letter,
 * a leading '.', a minus, and a space all return NULL with no side
 * effects (leading-dot floats are not numerics at all).
 */
TEST_F(TestLexer, NumericNoMatchReturnsNull) {
  const char *letter = "x12";
  position_t pos = make_position(letter);
  expect_no_match(
      lexer_read_numeric(_allocator, &pos, "f", _diags), pos, letter);

  const char *dot = ".5";
  position_t pos2 = make_position(dot);
  expect_no_match(
      lexer_read_numeric(_allocator, &pos2, "f", _diags), pos2, dot);

  const char *minus = "-1";
  position_t pos3 = make_position(minus);
  expect_no_match(
      lexer_read_numeric(_allocator, &pos3, "f", _diags), pos3, minus);

  const char *space = " 1";
  position_t pos4 = make_position(space);
  expect_no_match(
      lexer_read_numeric(_allocator, &pos4, "f", _diags), pos4, space);
}

/**
 * Verifies a plain integer run consumed up to the first non-digit.
 */
TEST_F(TestLexer, NumericIntegerAdvancesCursor) {
  const char *src = "123 x";
  position_t pos = make_position(src);
  token_t *token = lexer_read_numeric(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_NUMERIC);
  EXPECT_TRUE(location_is(token_get_location(token), "123"));
  EXPECT_EQ(pos.offset, src + 3);
  EXPECT_EQ(pos.column, 4u);
  delete_token(&token);
}

/**
 * Verifies the single digit "0" is a valid numeric and digits at EOF
 * end cleanly on the NUL terminator.
 */
TEST_F(TestLexer, NumericSingleDigitAtEofIsToken) {
  const char *src = "0";
  position_t pos = make_position(src);
  token_t *token = lexer_read_numeric(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_NUMERIC);
  EXPECT_TRUE(location_is(token_get_location(token), "0"));
  EXPECT_EQ(pos.offset, src + 1);
  EXPECT_EQ(*pos.offset, '\0');
  delete_token(&token);
}

/**
 * Verifies a full float "123.456" consumes the fraction digits too.
 */
TEST_F(TestLexer, NumericFloatFractionIsToken) {
  const char *src = "123.456 x";
  position_t pos = make_position(src);
  token_t *token = lexer_read_numeric(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_NUMERIC);
  EXPECT_TRUE(location_is(token_get_location(token), "123.456"));
  EXPECT_EQ(pos.offset, src + 7);
  delete_token(&token);
}

/**
 * Verifies both exponent cases 'e' and 'E' are accepted ("123e5" and
 * "123E5") with the digits consumed.
 */
TEST_F(TestLexer, NumericExponentLowerAndUpperIsToken) {
  const char *src = "123e5 x";
  position_t pos = make_position(src);
  token_t *token = lexer_read_numeric(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_NUMERIC);
  EXPECT_TRUE(location_is(token_get_location(token), "123e5"));
  EXPECT_EQ(pos.offset, src + 5);
  delete_token(&token);

  const char *upper = "123E5x";
  position_t pos2 = make_position(upper);
  token_t *token2 = lexer_read_numeric(_allocator, &pos2, "f", _diags);
  ASSERT_NE(token2, nullptr);
  EXPECT_EQ(token_get_type(token2), TOKEN_TYPE_NUMERIC);
  EXPECT_TRUE(location_is(token_get_location(token2), "123E5"));
  EXPECT_EQ(pos2.offset, upper + 5) << "the reader must stop at 'x'";
  delete_token(&token2);
}

/**
 * Verifies a fraction directly followed by a byte ABOVE '9' ("1.5;"
 * where ';' is 0x3B) ends the numeric at the lower-bound side of the
 * digit check: the token is "1.5" and the ';' stays unconsumed.
 * Complements NumericSecondDotNotConsumed, whose '.' fails the check
 * from the upper side (below '0').
 */
TEST_F(TestLexer, NumericFractionFollowedByByteAboveNineStopsToken) {
  const char *src = "1.5;";
  position_t pos = make_position(src);
  token_t *token = lexer_read_numeric(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_NUMERIC);
  EXPECT_TRUE(location_is(token_get_location(token), "1.5"));
  EXPECT_EQ(pos.offset, src + 3);
  EXPECT_EQ(*pos.offset, ';') << "the ';' must stay unconsumed";
  delete_token(&token);
}

/**
 * Verifies "1.5.6": the token is "1.5" and the cursor is left on the
 * second '.' (only one fraction group is consumed).
 * Regression nail for the number boundary fix.
 */
TEST_F(TestLexer, NumericSecondDotNotConsumed) {
  const char *src = "1.5.6 ";
  position_t pos = make_position(src);
  token_t *token = lexer_read_numeric(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_NUMERIC);
  EXPECT_TRUE(location_is(token_get_location(token), "1.5"));
  EXPECT_EQ(pos.offset, src + 3);
  EXPECT_EQ(*pos.offset, '.') << "the second '.' must be left unconsumed";
  delete_token(&token);
}

/**
 * Verifies digits run into identifier characters: "123abc" stops the
 * numeric token at 'a'.
 */
TEST_F(TestLexer, NumericStopsBeforeIdentifierChar) {
  const char *src = "123abc ";
  position_t pos = make_position(src);
  token_t *token = lexer_read_numeric(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_NUMERIC);
  EXPECT_TRUE(location_is(token_get_location(token), "123"));
  EXPECT_EQ(pos.offset, src + 3);
  EXPECT_EQ(*pos.offset, 'a');
  delete_token(&token);
}

/**
 * Verifies "123." followed by a non-digit is the "invalid floating
 * numeric" error; the offending non-digit byte is also consumed
 * (error path advances one byte past the '.').
 */
/**
 * Verifies "123.x": the non-digit after '.' fails the fraction check
 * from the upper side (byte > '9', unlike the space case which is
 * < '0'), triggering the same floating error with 'x' consumed.
 */
TEST_F(TestLexer, NumericDotFollowedByHighByteIsError) {
  const char *src = "123.x";
  position_t pos = make_position(src);
  token_t *token = lexer_read_numeric(_allocator, &pos, "f", _diags);
  EXPECT_EQ(token, nullptr);
  assert_single_diag("invalid floating numeric");
  EXPECT_EQ(pos.offset, src + 5) << "digits, the dot, and 'x' consumed";
}

TEST_F(TestLexer, NumericDotWithoutFractionIsError) {
  const char *src = "123. x";
  position_t pos = make_position(src);
  token_t *token = lexer_read_numeric(_allocator, &pos, "f", _diags);
  EXPECT_EQ(token, nullptr);
  assert_single_diag("invalid floating numeric");
  EXPECT_EQ(pos.offset, src + 5)
      << "digits, the dot, and one offending byte consumed";
}

/**
 * Verifies "123." at EOF yields the same floating error with the
 * cursor at the NUL terminator (the extra position_next cannot move
 * past EOF).
 */
TEST_F(TestLexer, NumericDotAtEofIsError) {
  const char *src = "123.";
  position_t pos = make_position(src);
  token_t *token = lexer_read_numeric(_allocator, &pos, "f", _diags);
  EXPECT_EQ(token, nullptr);
  assert_single_diag("invalid floating numeric");
  EXPECT_EQ(pos.offset, src + 4);
  EXPECT_EQ(*pos.offset, '\0');
}

/**
 * Verifies "1e" followed by a non-digit is the "invalid exp numeric"
 * error; the offending byte after 'e' is consumed.
 */
TEST_F(TestLexer, NumericExpWithoutDigitsIsError) {
  const char *src = "1e;x";
  position_t pos = make_position(src);
  token_t *token = lexer_read_numeric(_allocator, &pos, "f", _diags);
  EXPECT_EQ(token, nullptr);
  assert_single_diag("invalid exp numeric");
  EXPECT_EQ(pos.offset, src + 3);
}

/**
 * Verifies "1e" at EOF yields the exponent error with the cursor at
 * the terminator.
 */
TEST_F(TestLexer, NumericExpAtEofIsError) {
  const char *src = "1e";
  position_t pos = make_position(src);
  token_t *token = lexer_read_numeric(_allocator, &pos, "f", _diags);
  EXPECT_EQ(token, nullptr);
  assert_single_diag("invalid exp numeric");
  EXPECT_EQ(pos.offset, src + 2);
  EXPECT_EQ(*pos.offset, '\0');
}

/**
 * Verifies "1e+2" is an error: the grammar has NO exponent sign, so
 * '+' after 'e' fails with the exp message ('+' consumed).
 */
TEST_F(TestLexer, NumericExponentSignNotSupportedIsError) {
  const char *src = "1e+2 ";
  position_t pos = make_position(src);
  token_t *token = lexer_read_numeric(_allocator, &pos, "f", _diags);
  EXPECT_EQ(token, nullptr);
  assert_single_diag("invalid exp numeric");
  EXPECT_EQ(pos.offset, src + 3) << "'1', 'e', and the '+' consumed";
}

// ---------------------------------------------------------------------------
// Shared contract across all seven readers: a successful read copies
// the fully advanced cursor into *position AND mirrors it in
// loc->end (line/column included), with the filename borrowed.
// ---------------------------------------------------------------------------

/**
 * Verifies the success contract's position/location mirror on a token
 * whose read crosses a line boundary: a leading-newline whitespace run
 * moves line 1->2, and the token location's end position equals the
 * final cursor in offset, line, and column, with the filename
 * borrowed as-is.
 */
TEST_F(TestLexer, SuccessMirrorsAdvancedPositionInLocationEnd) {
  const char *src = "\n  x";
  position_t pos = make_position(src);
  token_t *token = lexer_read_whitespace(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_NE(loc, nullptr);
  EXPECT_STREQ(loc->filename, "f") << "filename is borrowed as-is";
  EXPECT_EQ(loc->end.offset, pos.offset) << "loc->end must mirror *position";
  EXPECT_EQ(loc->end.line, pos.line);
  EXPECT_EQ(loc->end.column, pos.column);
  EXPECT_EQ(pos.line, 2u) << "the leading newline advanced the line";
  delete_token(&token);
}

// ---------------------------------------------------------------------------
// lexer_read_symbol
// ---------------------------------------------------------------------------

// The production symbol table, mirrored verbatim (46 entries; the
// compound comparators "==", "!=", "<=", ">=" and the compound logical
// assignments "&&=", "||=" were added in the same order as
// src/parser/lexer.c — 3-char entries first, then 2-char, then
// 1-char — so the exhaustive test below walks every real entry,
// including the six newest ones).
static const char *const kSymbolTable[] = {
    ">>=", "<<=", "&&=", "||=", ">>", "<<", "+=", "-=", "*=", "/=", "%=",
    "&=",  "|=",  "^=",  "~=",  "==", "!=", "<=", ">=", "::", "->", "&&",
    "||",  "+",   "-",   "*",   "/",  "%",  ":",  "=",  ";",  "(",  ")",
    "[",   "]",   "{",   "}",   ".",   ",",  "&",  "|",  "^",  "!",  "?",
    "~",   ">",   "<",
};

/**
 * Parses one symbol at *pos and asserts the success contract: a
 * TOKEN_TYPE_SYMBOL token whose span is exactly @p text, the cursor
 * advanced @p len bytes with column += len (symbols are single-byte
 * ASCII), the line unchanged (no symbol contains a newline), and no
 * diagnostic pushed. Returns the token for caller-side extra asserts;
 * the caller must delete it. Returns nullptr if the read did not match
 * (the failure is already reported through EXPECT).
 */
static token_t *expect_symbol(allocator_t *allocator,
                              vec_t *diags,
                              position_t *pos,
                              const char *text,
                              size_t len) {
  const char *before = pos->offset;
  const size_t line_before = pos->line;
  const size_t column_before = pos->column;
  token_t *token = lexer_read_symbol(allocator, pos, "f", diags);
  EXPECT_NE(token, nullptr) << "expected a match for: " << text;
  if (token == nullptr) {
    return nullptr;
  }
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_SYMBOL);
  EXPECT_TRUE(location_is(token_get_location(token), text))
      << "expected span: " << text;
  EXPECT_EQ(pos->offset, before + len)
      << "cursor must advance exactly the symbol's byte length";
  EXPECT_EQ(pos->line, line_before) << "symbols never contain a newline";
  EXPECT_EQ(pos->column, column_before + len)
      << "each single-byte ASCII symbol byte advances one column";
  EXPECT_EQ(vec_get_size(diags), 0u) << "a match must not push a diagnostic";
  return token;
}

/**
 * Verifies EVERY entry of the symbol table parses alone at EOF:
 * TOKEN_TYPE_SYMBOL, location_is matches the exact symbol text, the
 * cursor advances by exactly its byte length onto the NUL terminator
 * (3-char entries also pin that trailing-byte comparisons read the NUL
 * but never match past it), column advances by the byte count, and no
 * diagnostic is pushed.
 */
TEST_F(TestLexer, SymbolEveryTableEntryMatchesAtEof) {
  for (size_t i = 0; i < sizeof(kSymbolTable) / sizeof(kSymbolTable[0]); i++) {
    const char *symbol = kSymbolTable[i];
    size_t len = 0;
    while (symbol[len] != '\0') {
      len++;
    }
    position_t pos = make_position(symbol);
    token_t *token = lexer_read_symbol(_allocator, &pos, "f", _diags);
    ASSERT_NE(token, nullptr) << "table entry must match itself: " << symbol;
    EXPECT_EQ(token_get_type(token), TOKEN_TYPE_SYMBOL) << symbol;
    EXPECT_TRUE(location_is(token_get_location(token), symbol)) << symbol;
    EXPECT_EQ(pos.offset, symbol + len) << symbol;
    EXPECT_EQ(*pos.offset, '\0') << symbol;
    EXPECT_EQ(pos.line, 1u) << symbol;
    EXPECT_EQ(pos.column, 1u + len) << symbol;
    EXPECT_EQ(vec_get_size(_diags), 0u) << symbol;
    delete_token(&token);
  }
}

/**
 * Verifies longest-match prefers the 3-char assignments over their
 * 2-char prefixes (">>=" over ">>"), that a 2-char operator wins when
 * the third byte breaks the assignment (">>x" -> ">>"), and that
 * ">>>" lexes as ">>" followed by ">" (no 3-char entry applies once
 * the third byte is not '=').
 */
TEST_F(TestLexer, SymbolLongestMatchPrefersThreeCharOverTwoChar) {
  const char *src = ">>=";
  position_t pos = make_position(src);
  token_t *token = expect_symbol(_allocator, _diags, &pos, ">>=", 3);
  ASSERT_NE(token, nullptr);
  delete_token(&token);

  const char *shl = "<<=";
  position_t pos2 = make_position(shl);
  token_t *token2 = expect_symbol(_allocator, _diags, &pos2, "<<=", 3);
  ASSERT_NE(token2, nullptr);
  delete_token(&token2);

  const char *broken = ">>x";
  position_t pos3 = make_position(broken);
  token_t *token3 = expect_symbol(_allocator, _diags, &pos3, ">>", 2);
  ASSERT_NE(token3, nullptr);
  EXPECT_EQ(*pos3.offset, 'x') << "the trailing 'x' must stay unconsumed";
  delete_token(&token3);

  // ">>>": ">>" first, then the remaining ">" at EOF lexes as ">".
  const char *three = ">>>";
  position_t pos4 = make_position(three);
  token_t *token4 = expect_symbol(_allocator, _diags, &pos4, ">>", 2);
  ASSERT_NE(token4, nullptr);
  delete_token(&token4);
  token_t *token5 = expect_symbol(_allocator, _diags, &pos4, ">", 1);
  ASSERT_NE(token5, nullptr);
  delete_token(&token5);
  EXPECT_EQ(*pos4.offset, '\0');
}

/**
 * Verifies the 2-char operators win over their 1-char prefixes:
 * assignment forms ("+=", "~="), the pure operator ("+x" -> "+",
 * "~x" -> "~"), and the "::" scope colon versus a lone colon
 * (":x" -> ":").
 */
TEST_F(TestLexer, SymbolTwoCharAssignmentAndColonPreferredOverSingle) {
  const char *assign = "+=";
  position_t pos = make_position(assign);
  token_t *token = expect_symbol(_allocator, _diags, &pos, "+=", 2);
  ASSERT_NE(token, nullptr);
  delete_token(&token);

  const char *plus = "+x";
  position_t pos2 = make_position(plus);
  token_t *token2 = expect_symbol(_allocator, _diags, &pos2, "+", 1);
  ASSERT_NE(token2, nullptr);
  EXPECT_EQ(*pos2.offset, 'x');
  delete_token(&token2);

  const char *tildeAssign = "~=";
  position_t pos3 = make_position(tildeAssign);
  token_t *token3 = expect_symbol(_allocator, _diags, &pos3, "~=", 2);
  ASSERT_NE(token3, nullptr);
  delete_token(&token3);

  const char *tilde = "~x";
  position_t pos4 = make_position(tilde);
  token_t *token4 = expect_symbol(_allocator, _diags, &pos4, "~", 1);
  ASSERT_NE(token4, nullptr);
  delete_token(&token4);

  const char *scope = "::";
  position_t pos5 = make_position(scope);
  token_t *token5 = expect_symbol(_allocator, _diags, &pos5, "::", 2);
  ASSERT_NE(token5, nullptr);
  delete_token(&token5);

  const char *colon = ":x";
  position_t pos6 = make_position(colon);
  token_t *token6 = expect_symbol(_allocator, _diags, &pos6, ":", 1);
  ASSERT_NE(token6, nullptr);
  delete_token(&token6);
}

/**
 * Verifies the three-way longest-match for the '&' and '|' families:
 * assignment ("&=a" -> "&="), logical ("&&b" -> "&&"), and the bare
 * single char ("&c" -> "&"); likewise for '|'.
 */
TEST_F(TestLexer, SymbolAmpersandAndPipeFamiliesLongestMatch) {
  struct {
    const char *src;
    const char *text;
    size_t len;
  } cases[] = {
      {"&=a", "&=", 2},
      {"&&b", "&&", 2},
      {"&c", "&", 1},
      {"|=a", "|=", 2},
      {"||b", "||", 2},
      {"|c", "|", 1},
  };
  for (const auto &item : cases) {
    position_t pos = make_position(item.src);
    token_t *token =
        expect_symbol(_allocator, _diags, &pos, item.text, item.len);
    ASSERT_NE(token, nullptr) << "input: " << item.src;
    delete_token(&token);
  }
}

/**
 * Verifies "==" is a table entry that wins longest-match against the
 * single "=" entry: the input lexes as ONE two-byte token, and the
 * next read at the stream end returns NULL (no phantom remainder).
 */
TEST_F(TestLexer, SymbolDoubleEqualsLexesAsOneToken) {
  const char *src = "==";
  position_t pos = make_position(src);
  token_t *token = expect_symbol(_allocator, _diags, &pos, "==", 2);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(pos.offset, src + 2);
  EXPECT_EQ(*pos.offset, '\0');
  delete_token(&token);

  EXPECT_EQ(lexer_read_symbol(_allocator, &pos, "f", _diags), nullptr)
      << "no phantom remainder past the stream end";
}

/**
 * Verifies the four comparator entries ("==", "!=", "<=", ">=") win
 * longest-match over their 1-char prefixes: each parses alone at EOF
 * as ONE token of its exact length, each still wins with a trailing
 * operand byte ("==x", "<=x", ... — the 'x' stays unconsumed), and
 * the 1-char fallback fires only when the second byte breaks the
 * compound ("=x" -> "=", "<x" -> "<", ">x" -> ">", "!x" -> "!").
 */
TEST_F(TestLexer, SymbolEqualityOrderingComparatorsLexLongestMatch) {
  struct {
    const char *src;
    const char *text;
    size_t len;
    char trailing; // The byte that must remain unconsumed ('\0' at EOF).
  } cases[] = {
      {"==", "==", 2, '\0'},
      {"!=", "!=", 2, '\0'},
      {"<=", "<=", 2, '\0'},
      {">=", ">=", 2, '\0'},
      {"==x", "==", 2, 'x'},
      {"!=x", "!=", 2, 'x'},
      {"<=x", "<=", 2, 'x'},
      {">=x", ">=", 2, 'x'},
      {"=x", "=", 1, 'x'},
      {"<x", "<", 1, 'x'},
      {">x", ">", 1, 'x'},
      {"!x", "!", 1, 'x'},
  };
  for (const auto &item : cases) {
    position_t pos = make_position(item.src);
    token_t *token =
        expect_symbol(_allocator, _diags, &pos, item.text, item.len);
    ASSERT_NE(token, nullptr) << "input: " << item.src;
    EXPECT_EQ(*pos.offset, item.trailing)
        << "input: " << item.src << " — exactly the token may be consumed";
    delete_token(&token);
  }
}

/**
 * Verifies the compound logical assignments "&&=" and "||=" lex as
 * ONE three-byte token each (never "&&" + "=" or "||" + "=") and that
 * the 2- and 1-char fallbacks fire only when the third byte breaks
 * the compound: "&&x" -> "&&", "&&=x" -> "&&=" with 'x' unconsumed,
 * "||x" -> "||", "||=x" -> "||=", "&=x" -> "&=", "|=x" -> "|=",
 * "&x" -> "&", "|x" -> "|".
 */
TEST_F(TestLexer, SymbolLogicalCompoundAssignLexesAsSingleToken) {
  struct {
    const char *src;
    const char *text;
    size_t len;
    char trailing; // The byte that must remain unconsumed ('\0' at EOF).
  } cases[] = {
      {"&&=", "&&=", 3, '\0'},
      {"||=", "||=", 3, '\0'},
      {"&&=x", "&&=", 3, 'x'},
      {"||=x", "||=", 3, 'x'},
      {"&&x", "&&", 2, 'x'},
      {"||x", "||", 2, 'x'},
      {"&=x", "&=", 2, 'x'},
      {"|=x", "|=", 2, 'x'},
      {"&x", "&", 1, 'x'},
      {"|x", "|", 1, 'x'},
  };
  for (const auto &item : cases) {
    position_t pos = make_position(item.src);
    token_t *token =
        expect_symbol(_allocator, _diags, &pos, item.text, item.len);
    ASSERT_NE(token, nullptr) << "input: " << item.src;
    EXPECT_EQ(*pos.offset, item.trailing)
        << "input: " << item.src << " — exactly the token may be consumed";
    delete_token(&token);
  }

  // "&&=" at EOF must leave no phantom remainder: the next read at the
  // stream end is a no-match.
  position_t pos = make_position("&&=");
  token_t *fused = expect_symbol(_allocator, _diags, &pos, "&&=", 3);
  ASSERT_NE(fused, nullptr);
  EXPECT_EQ(*pos.offset, '\0');
  delete_token(&fused);
  EXPECT_EQ(lexer_read_symbol(_allocator, &pos, "f", _diags), nullptr)
      << "no phantom remainder past the fused '&&=' token";
}

/**
 * Verifies the no-match contract for every non-symbol start class: a
 * letter, a digit, both quote characters, whitespace, an empty buffer,
 * and a multi-byte UTF-8 sequence all return NULL with *position
 * byte-identical (offset/line/column unchanged) and diags untouched.
 */
TEST_F(TestLexer, SymbolNoMatchLeavesPositionAndDiagsUntouched) {
  const char *letter = "abc";
  position_t pos = make_position(letter);
  expect_no_match(
      lexer_read_symbol(_allocator, &pos, "f", _diags), pos, letter);

  const char *digit = "0";
  position_t pos2 = make_position(digit);
  expect_no_match(
      lexer_read_symbol(_allocator, &pos2, "f", _diags), pos2, digit);

  const char *dquote = "\"s\"";
  position_t pos3 = make_position(dquote);
  expect_no_match(
      lexer_read_symbol(_allocator, &pos3, "f", _diags), pos3, dquote);

  const char *squote = "'c'";
  position_t pos4 = make_position(squote);
  expect_no_match(
      lexer_read_symbol(_allocator, &pos4, "f", _diags), pos4, squote);

  const char *space = "  ";
  position_t pos5 = make_position(space);
  expect_no_match(
      lexer_read_symbol(_allocator, &pos5, "f", _diags), pos5, space);

  const char *empty = "";
  position_t pos6 = make_position(empty);
  expect_no_match(
      lexer_read_symbol(_allocator, &pos6, "f", _diags), pos6, empty);

  const char *utf8 = "\xC3\xA9"; // U+00E9 'e-acute'
  position_t pos7 = make_position(utf8);
  expect_no_match(
      lexer_read_symbol(_allocator, &pos7, "f", _diags), pos7, utf8);
}

/**
 * Verifies sequential symbol reads track columns and spans exactly:
 * ">>=<<=" lexes as ">>=" (column 1 -> 4) then "<<=" (column 4 -> 7),
 * the first token's location has the borrowed filename, begin at the
 * original cursor, and end mirroring the advanced position.
 */
TEST_F(TestLexer, SymbolSequentialSymbolsAdvanceColumnsAndSpanExactly) {
  const char *src = ">>=<<=";
  position_t pos = make_position(src);
  token_t *token = lexer_read_symbol(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_SYMBOL);
  const location_t *loc = token_get_location(token);
  ASSERT_NE(loc, nullptr);
  EXPECT_STREQ(loc->filename, "f") << "filename is borrowed as-is";
  EXPECT_EQ(loc->begin.offset, src);
  EXPECT_EQ(loc->begin.line, 1u);
  EXPECT_EQ(loc->begin.column, 1u);
  EXPECT_TRUE(location_is(loc, ">>="));
  EXPECT_EQ(pos.offset, src + 3);
  EXPECT_EQ(pos.line, 1u);
  EXPECT_EQ(pos.column, 4u) << "three bytes: column 1 -> 4";
  EXPECT_EQ(loc->end.offset, pos.offset) << "loc->end must mirror *position";
  EXPECT_EQ(loc->end.column, 4u);
  delete_token(&token);

  token_t *token2 = expect_symbol(_allocator, _diags, &pos, "<<=", 3);
  ASSERT_NE(token2, nullptr);
  EXPECT_EQ(pos.offset, src + 6);
  EXPECT_EQ(pos.column, 7u) << "three more bytes: column 4 -> 7";
  delete_token(&token2);
}

/**
 * Verifies the reader never touches the line field when the cursor
 * already sits mid-line: starting at line 2, ">>" advances offset and
 * column only, and the token's location records begin/end on line 2
 * with the exact columns.
 */
TEST_F(TestLexer, SymbolDoesNotTouchLineWhenStartingMidLine) {
  const char *src = "x\n>> y";
  position_t pos;
  pos.offset = src + 2;
  pos.line = 2;
  pos.column = 1;
  token_t *token = expect_symbol(_allocator, _diags, &pos, ">>", 2);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_NE(loc, nullptr);
  EXPECT_EQ(loc->begin.line, 2u);
  EXPECT_EQ(loc->begin.column, 1u);
  EXPECT_EQ(loc->end.line, 2u) << "no newline consumed inside a symbol";
  EXPECT_EQ(loc->end.column, 3u);
  EXPECT_EQ(*pos.offset, ' ');
  delete_token(&token);
}

/**
 * Verifies the success write-back of *position (regression nail for
 * the old missing "*position = *current" bug): after lexing ">>=" the
 * next call must see the trailing ">" and return a ">" token instead
 * of replaying the input.
 */
TEST_F(TestLexer, SymbolWriteBackLetsNextReadSeeNextByte) {
  const char *src = ">>=>"; // ">>=" then a leftover ">".
  position_t pos = make_position(src);
  token_t *token = expect_symbol(_allocator, _diags, &pos, ">>=", 3);
  ASSERT_NE(token, nullptr);
  delete_token(&token);

  token_t *token2 = expect_symbol(_allocator, _diags, &pos, ">", 1);
  ASSERT_NE(token2, nullptr) << "the second read must see the real '>'";
  EXPECT_EQ(pos.offset, src + 4);
  EXPECT_EQ(*pos.offset, '\0');
  delete_token(&token2);
}

/**
 * Verifies consecutive distinct single-char symbols each advance the
 * cursor by exactly one byte: ".," lexes as "." then ",", ending on
 * the NUL terminator.
 */
TEST_F(TestLexer, SymbolConsecutiveSingleCharTokensEachAdvanceOneByte) {
  const char *src = ".,";
  position_t pos = make_position(src);
  token_t *token = expect_symbol(_allocator, _diags, &pos, ".", 1);
  ASSERT_NE(token, nullptr);
  delete_token(&token);

  token_t *token2 = expect_symbol(_allocator, _diags, &pos, ",", 1);
  ASSERT_NE(token2, nullptr);
  EXPECT_EQ(pos.offset, src + 2);
  EXPECT_EQ(*pos.offset, '\0');
  delete_token(&token2);
}

/**
 * Verifies '$' is accepted as an identifier CONTINUATION character in
 * the scan loop: "a$b" stays one TOKEN_TYPE_IDENTIFIER (the
 * mid-identifier '$' does not split the token), unlike the start
 * position already covered above.
 */
TEST_F(TestLexer, IdentifierDollarInContinuationAccepted) {
  const char *src = "a$b x";
  position_t pos = make_position(src);
  token_t *token = lexer_read_identifier(_allocator, &pos, "f", _diags);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_IDENTIFIER);
  EXPECT_TRUE(location_is(token_get_location(token), "a$b"));
  EXPECT_EQ(pos.offset, src + 3);
  EXPECT_EQ(pos.column, 4u);
  delete_token(&token);
}

// ---------------------------------------------------------------------------
// lexer_read_tokens (the dispatch loop)
// ---------------------------------------------------------------------------

/**
 * Verifies an empty input produces an empty token vector: the loop sees
 * the NUL terminator immediately, so zero tokens, zero diagnostics, and
 * the cursor does not move.
 */
TEST_F(TestLexer, ReadTokensEmptyInputYieldsEmptyVector) {
  const char *src = "";
  position_t pos = make_position(src);
  vec_t *tokens = lexer_read_tokens(_allocator, &pos, "f", _diags);
  ASSERT_NE(tokens, nullptr);
  EXPECT_EQ(vec_get_size(tokens), 0u);
  EXPECT_EQ(vec_get_size(_diags), 0u);
  EXPECT_EQ(pos.offset, src) << "the cursor must not move on empty input";
  delete_all_tokens(&tokens);
}

/**
 * Verifies a pure-whitespace input collapses into exactly one
 * WHITESPACE token that includes the embedded newline and tab, and the
 * cursor lands on the NUL terminator with line/column advanced: the two
 * spaces stay on line 1, the '\n' opens line 2 at column 1, and the
 * trailing tab lands on line 2 column 2.
 */
TEST_F(TestLexer, ReadTokensPureWhitespaceIsSingleWhitespaceToken) {
  const char *src = "  \n\t";
  position_t pos = make_position(src);
  vec_t *tokens = lexer_read_tokens(_allocator, &pos, "f", _diags);
  ASSERT_EQ(vec_get_size(_diags), 0u);
  ASSERT_EQ(vec_get_size(tokens), 1u);
  expect_token(tokens, 0, TOKEN_TYPE_WHITESPACE, "  \n\t");
  EXPECT_EQ(pos.offset, src + 4);
  EXPECT_EQ(*pos.offset, '\0');
  EXPECT_EQ(pos.line, 2u) << "the embedded newline advanced the line";
  EXPECT_EQ(pos.column, 2u) << "the tab after the newline is column 2";
  delete_all_tokens(&tokens);
}

/**
 * Verifies one pass over a mixed stream interleaves every token kind in
 * order and keeps the trivia in the stream: WHITESPACE, COMMENT, and
 * MULTILINE_COMMENT tokens stay between the payload tokens, the '#foo'
 * builtin skips the keyword table, the line comment stops before its
 * newline (the newline itself becomes the next WHITESPACE token), and
 * adjacent '+' and ';' symbols lex separately. Also spot-checks the
 * locations: the borrowed filename, begin columns, and the line switch
 * after the newline.
 */
TEST_F(TestLexer, ReadTokensMixedStreamKeepsEveryKindAndLocation) {
  const char *src = "if #foo 1.5 \"s\" 'c' // note\n/*blk*/ +;";
  position_t pos = make_position(src);
  vec_t *tokens = lexer_read_tokens(_allocator, &pos, "f", _diags);
  ASSERT_EQ(vec_get_size(_diags), 0u);
  ASSERT_EQ(vec_get_size(tokens), 16u);
  expect_token(tokens, 0, TOKEN_TYPE_KEYWORD, "if");
  expect_token(tokens, 1, TOKEN_TYPE_WHITESPACE, " ");
  expect_token(tokens, 2, TOKEN_TYPE_BUILTIN, "#foo");
  expect_token(tokens, 3, TOKEN_TYPE_WHITESPACE, " ");
  expect_token(tokens, 4, TOKEN_TYPE_NUMERIC, "1.5");
  expect_token(tokens, 5, TOKEN_TYPE_WHITESPACE, " ");
  expect_token(tokens, 6, TOKEN_TYPE_STRING, "\"s\"");
  expect_token(tokens, 7, TOKEN_TYPE_WHITESPACE, " ");
  expect_token(tokens, 8, TOKEN_TYPE_CHARACTER, "'c'");
  expect_token(tokens, 9, TOKEN_TYPE_WHITESPACE, " ");
  expect_token(tokens, 10, TOKEN_TYPE_COMMENT, "// note");
  expect_token(tokens, 11, TOKEN_TYPE_WHITESPACE, "\n");
  expect_token(tokens, 12, TOKEN_TYPE_MULTILINE_COMMENT, "/*blk*/");
  expect_token(tokens, 13, TOKEN_TYPE_WHITESPACE, " ");
  expect_token(tokens, 14, TOKEN_TYPE_SYMBOL, "+");
  expect_token(tokens, 15, TOKEN_TYPE_SYMBOL, ";");

  const location_t *loc =
      token_get_location((token_t *)vec_get(tokens, 0));
  EXPECT_STREQ(loc->filename, "f") << "filename is borrowed as-is";
  EXPECT_EQ(loc->begin.column, 1u);
  loc = token_get_location((token_t *)vec_get(tokens, 2));
  EXPECT_EQ(loc->begin.column, 4u) << "'#foo' starts right after \"if \"";
  loc = token_get_location((token_t *)vec_get(tokens, 12));
  EXPECT_EQ(loc->begin.line, 2u) << "the multiline comment is on line 2";
  EXPECT_EQ(pos.offset, src + 38);
  EXPECT_EQ(*pos.offset, '\0');
  EXPECT_EQ(pos.line, 2u);
  delete_all_tokens(&tokens);
}

/**
 * Verifies a code point no reader claims ('@') pushes exactly one
 * "invalid or unexpected token" diagnostic and the loop KEEPS lexing
 * after skipping it: the keyword before the '@' and the whitespace plus
 * identifier after it are all produced normally.
 */
TEST_F(TestLexer, ReadTokensUnclaimedCharDiagnosedOnceAndLexingContinues) {
  const char *src = "var @ x";
  position_t pos = make_position(src);
  vec_t *tokens = lexer_read_tokens(_allocator, &pos, "f", _diags);
  ASSERT_EQ(vec_get_size(tokens), 4u);
  expect_token(tokens, 0, TOKEN_TYPE_KEYWORD, "var");
  expect_token(tokens, 1, TOKEN_TYPE_WHITESPACE, " ");
  expect_token(tokens, 2, TOKEN_TYPE_WHITESPACE, " ");
  expect_token(tokens, 3, TOKEN_TYPE_IDENTIFIER, "x");
  ASSERT_EQ(vec_get_size(_diags), 1u);
  expect_diag_message(0, "invalid or unexpected token");
  EXPECT_EQ(pos.offset, src + 7);
  EXPECT_EQ(*pos.offset, '\0');
  delete_all_tokens(&tokens);
}

/**
 * Verifies every unclaimed or illegal code point gets its OWN
 * diagnostic, with no batching and no swallowing: a run of three '@'
 * yields three "invalid or unexpected token" diagnostics, and an '@'
 * followed by an illegal UTF-8 byte yields one "invalid or unexpected
 * token" (the '@') plus one "invalid unicode code" (the lone byte,
 * diagnosed by the whitespace reader and recovered one byte). Zero
 * tokens come out of either input.
 */
TEST_F(TestLexer, ReadTokensEachIllegalCodePointDiagnosedSeparately) {
  const char *src = "@@@";
  position_t pos = make_position(src);
  vec_t *tokens = lexer_read_tokens(_allocator, &pos, "f", _diags);
  EXPECT_EQ(vec_get_size(tokens), 0u);
  ASSERT_EQ(vec_get_size(_diags), 3u) << "one diagnostic per '@'";
  expect_diag_message(0, "invalid or unexpected token");
  expect_diag_message(1, "invalid or unexpected token");
  expect_diag_message(2, "invalid or unexpected token");
  EXPECT_EQ(pos.offset, src + 3);
  delete_all_tokens(&tokens);

  // The '@@@' diagnostics above stay in _diags (TearDown drains at case
  // end), so the second block asserts the increment, not the total.
  const size_t diags_before = vec_get_size(_diags);
  const char *mixed = "@\x80";
  position_t pos2 = make_position(mixed);
  vec_t *tokens2 = lexer_read_tokens(_allocator, &pos2, "f", _diags);
  EXPECT_EQ(vec_get_size(tokens2), 0u);
  ASSERT_EQ(vec_get_size(_diags), diags_before + 2u)
      << "one diagnostic per illegal byte";
  expect_diag_message(diags_before, "invalid or unexpected token");
  expect_diag_message(diags_before + 1, "invalid unicode code: 0x80");
  EXPECT_EQ(pos2.offset, mixed + 2) << "the illegal byte was recovered";
  EXPECT_EQ(*pos2.offset, '\0');
  delete_all_tokens(&tokens2);
}

/**
 * Verifies a reader's lexical error is NOT re-reported by the dispatch
 * loop: "var #" ends in a lone '#' whose "missing builtin name" error
 * from lexer_read_identifier is the ONLY diagnostic (no second
 * "invalid or unexpected token" for the already-diagnosed position),
 * and the tokens before the error — the keyword and the whitespace —
 * are still produced.
 */
TEST_F(TestLexer, ReadTokensReaderErrorNotReReportedMissingBuiltin) {
  const char *src = "var #";
  position_t pos = make_position(src);
  vec_t *tokens = lexer_read_tokens(_allocator, &pos, "f", _diags);
  ASSERT_EQ(vec_get_size(tokens), 2u);
  expect_token(tokens, 0, TOKEN_TYPE_KEYWORD, "var");
  expect_token(tokens, 1, TOKEN_TYPE_WHITESPACE, " ");
  ASSERT_EQ(vec_get_size(_diags), 1u);
  expect_diag_message(0, "missing builtin name");
  EXPECT_EQ(pos.offset, src + 5) << "the '#' was consumed by the reader";
  EXPECT_EQ(*pos.offset, '\0');
  delete_all_tokens(&tokens);
}

/**
 * Verifies the same no-re-report contract for the string reader: an
 * unterminated "abc literal pushes exactly one "missing terminating \"
 * character" diagnostic (not a second unexpected-token error), and the
 * identifier plus whitespace before it are still produced.
 */
TEST_F(TestLexer, ReadTokensReaderErrorNotReReportedUnterminatedString) {
  const char *src = "x \"abc";
  position_t pos = make_position(src);
  vec_t *tokens = lexer_read_tokens(_allocator, &pos, "f", _diags);
  ASSERT_EQ(vec_get_size(tokens), 2u);
  expect_token(tokens, 0, TOKEN_TYPE_IDENTIFIER, "x");
  expect_token(tokens, 1, TOKEN_TYPE_WHITESPACE, " ");
  ASSERT_EQ(vec_get_size(_diags), 1u);
  expect_diag_message(0, "missing terminating \" character");
  EXPECT_EQ(pos.offset, src + 6);
  EXPECT_EQ(*pos.offset, '\0');
  delete_all_tokens(&tokens);
}

/**
 * Verifies the recovery-point semantics after an unterminated block
 * comment: "ab" still lexes as an identifier, the comment reader then
 * consumes the whole tail to EOF and pushes exactly one "unterminated
 * comment" diagnostic, and the loop resumes at the reader's recovery
 * point — the NUL terminator — without any unexpected-token error.
 */
TEST_F(TestLexer, ReadTokensUnterminatedMultilineCommentAfterIdentifier) {
  const char *src = "ab/*x";
  position_t pos = make_position(src);
  vec_t *tokens = lexer_read_tokens(_allocator, &pos, "f", _diags);
  ASSERT_EQ(vec_get_size(tokens), 1u);
  expect_token(tokens, 0, TOKEN_TYPE_IDENTIFIER, "ab");
  ASSERT_EQ(vec_get_size(_diags), 1u);
  expect_diag_message(0, "unterminated /* comment");
  EXPECT_EQ(pos.offset, src + 5) << "the comment reader ate the tail";
  EXPECT_EQ(*pos.offset, '\0');
  delete_all_tokens(&tokens);
}

/**
 * Verifies a small assignment statement lexes into exactly 8 tokens
 * with the trivia preserved: keyword, whitespace, identifier,
 * whitespace, symbol, whitespace, numeric, symbol — each span matching
 * its source text — and the returned vector is fully released in the
 * documented order (every token deleted, then the vector).
 */
TEST_F(TestLexer, ReadTokenList) {
  const char *src = "var a = 1;";
  position_t pos = make_position(src);
  vec_t *tokens = lexer_read_tokens(_allocator, &pos, "<internal>", _diags);
  ASSERT_EQ(vec_get_size(_diags), 0);
  ASSERT_EQ(vec_get_size(tokens), 8);
  token_t *token = NULL;
  const location_t *loc = NULL;
  token = (token_t *)vec_get(tokens, 0);
  ASSERT_EQ(token_get_type(token), TOKEN_TYPE_KEYWORD);
  loc = token_get_location(token);
  ASSERT_TRUE(location_is(loc, "var"));
  token = (token_t *)vec_get(tokens, 1);
  ASSERT_EQ(token_get_type(token), TOKEN_TYPE_WHITESPACE);
  loc = token_get_location(token);
  ASSERT_TRUE(location_is(loc, " "));
  token = (token_t *)vec_get(tokens, 2);
  ASSERT_EQ(token_get_type(token), TOKEN_TYPE_IDENTIFIER);
  loc = token_get_location(token);
  ASSERT_TRUE(location_is(loc, "a"));
  token = (token_t *)vec_get(tokens, 3);
  ASSERT_EQ(token_get_type(token), TOKEN_TYPE_WHITESPACE);
  loc = token_get_location(token);
  ASSERT_TRUE(location_is(loc, " "));
  token = (token_t *)vec_get(tokens, 4);
  ASSERT_EQ(token_get_type(token), TOKEN_TYPE_SYMBOL);
  loc = token_get_location(token);
  ASSERT_TRUE(location_is(loc, "="));
  token = (token_t *)vec_get(tokens, 5);
  ASSERT_EQ(token_get_type(token), TOKEN_TYPE_WHITESPACE);
  loc = token_get_location(token);
  ASSERT_TRUE(location_is(loc, " "));
  token = (token_t *)vec_get(tokens, 6);
  ASSERT_EQ(token_get_type(token), TOKEN_TYPE_NUMERIC);
  loc = token_get_location(token);
  ASSERT_TRUE(location_is(loc, "1"));
  token = (token_t *)vec_get(tokens, 7);
  ASSERT_EQ(token_get_type(token), TOKEN_TYPE_SYMBOL);
  loc = token_get_location(token);
  ASSERT_TRUE(location_is(loc, ";"));
  for (size_t idx = 0; idx < vec_get_size(tokens); idx++) {
    token_t *token = (token_t *)vec_get(tokens, idx);
    delete_token(&token);
  }
  delete_vec(&tokens);
}

// ---------------------------------------------------------------------------
// lexer_read_tokens: dot-context "*/&" split
//
// After a "." only the dot-introduced postfixes may follow, so a
// "*/"/"&="/"&&=" right after a "." is always a deref/addrof marker tail
// ("*" or "&") followed by "=" (or "&="), never a compound assignment.
// The loop emits just the first character and the next rounds lex the
// rest. Bare "&&" after a "." is NOT split, and an identifier (or no
// token at all) before "*=" leaves the compound merged.
// ---------------------------------------------------------------------------

/**
 * Verifies "a.*=b" splits into 5 tokens — IDENTIFIER "a", SYMBOL ".",
 * SYMBOL "*", SYMBOL "=", IDENTIFIER "b" — so the deref-assign reading
 * "(a.*) = b" is reachable: the "*=" must not be swallowed as a
 * mul-assign. Also pins the split token's exact location span by
 * offset: the "*" covers exactly [src+2, src+3) and the "=" exactly
 * [src+3, src+4).
 */
TEST_F(TestLexer, ReadTokensDotStarEqualsSplitsIntoDerefMarkerAndAssign) {
  const char *src = "a.*=b";
  position_t pos = make_position(src);
  vec_t *tokens = lexer_read_tokens(_allocator, &pos, "f", _diags);
  ASSERT_EQ(vec_get_size(_diags), 0u);
  ASSERT_EQ(vec_get_size(tokens), 5u);
  expect_token(tokens, 0, TOKEN_TYPE_IDENTIFIER, "a");
  expect_token(tokens, 1, TOKEN_TYPE_SYMBOL, ".");
  expect_token(tokens, 2, TOKEN_TYPE_SYMBOL, "*");
  expect_token(tokens, 3, TOKEN_TYPE_SYMBOL, "=");
  expect_token(tokens, 4, TOKEN_TYPE_IDENTIFIER, "b");
  const location_t *star =
      token_get_location((token_t *)vec_get(tokens, 2));
  EXPECT_EQ(star->begin.offset, src + 2) << "the split '*' starts at 2";
  EXPECT_EQ(star->end.offset, src + 3) << "the split '*' spans one char";
  const location_t *eq = token_get_location((token_t *)vec_get(tokens, 3));
  EXPECT_EQ(eq->begin.offset, src + 3) << "the '=' starts right after '*'";
  EXPECT_EQ(eq->end.offset, src + 4) << "the '=' spans one char";
  delete_all_tokens(&tokens);
}

/**
 * Verifies "a.&=b" splits into 5 tokens — IDENTIFIER "a", SYMBOL ".",
 * SYMBOL "&", SYMBOL "=", IDENTIFIER "b" — so the addrof-assign reading
 * "(a.&) = b" is reachable: the "&=" must not be swallowed as an
 * and-assign. Pins the split marker's exact span: the "&" covers [src+2,
 * src+3), the "=" covers [src+3, src+4).
 */
TEST_F(TestLexer, ReadTokensDotAmpEqualsSplitsIntoAddrofMarkerAndAssign) {
  const char *src = "a.&=b";
  position_t pos = make_position(src);
  vec_t *tokens = lexer_read_tokens(_allocator, &pos, "f", _diags);
  ASSERT_EQ(vec_get_size(_diags), 0u);
  ASSERT_EQ(vec_get_size(tokens), 5u);
  expect_token(tokens, 0, TOKEN_TYPE_IDENTIFIER, "a");
  expect_token(tokens, 1, TOKEN_TYPE_SYMBOL, ".");
  expect_token(tokens, 2, TOKEN_TYPE_SYMBOL, "&");
  expect_token(tokens, 3, TOKEN_TYPE_SYMBOL, "=");
  expect_token(tokens, 4, TOKEN_TYPE_IDENTIFIER, "b");
  const location_t *amp = token_get_location((token_t *)vec_get(tokens, 2));
  EXPECT_EQ(amp->begin.offset, src + 2) << "the split '&' starts at 2";
  EXPECT_EQ(amp->end.offset, src + 3) << "the split '&' spans one char";
  const location_t *eq = token_get_location((token_t *)vec_get(tokens, 3));
  EXPECT_EQ(eq->begin.offset, src + 3);
  EXPECT_EQ(eq->end.offset, src + 4);
  delete_all_tokens(&tokens);
}

/**
 * Verifies "a.&&=b" splits into 5 tokens — IDENTIFIER "a", SYMBOL ".",
 * SYMBOL "&", SYMBOL "&=", IDENTIFIER "b" — the addrof marker plus a
 * merged and-assign: only the FIRST "&" is peeled off the "&&=" run,
 * and the remaining "&=" lexes as one compound symbol. Pins both spans
 * by offset: the "&" covers [src+2, src+3), the "&=" covers [src+3,
 * src+5).
 */
TEST_F(TestLexer, ReadTokensDotAmpAmpEqualsSplitsIntoAddrofMarkerAndAndAssign) {
  const char *src = "a.&&=b";
  position_t pos = make_position(src);
  vec_t *tokens = lexer_read_tokens(_allocator, &pos, "f", _diags);
  ASSERT_EQ(vec_get_size(_diags), 0u);
  ASSERT_EQ(vec_get_size(tokens), 5u);
  expect_token(tokens, 0, TOKEN_TYPE_IDENTIFIER, "a");
  expect_token(tokens, 1, TOKEN_TYPE_SYMBOL, ".");
  expect_token(tokens, 2, TOKEN_TYPE_SYMBOL, "&");
  expect_token(tokens, 3, TOKEN_TYPE_SYMBOL, "&=");
  expect_token(tokens, 4, TOKEN_TYPE_IDENTIFIER, "b");
  const location_t *amp = token_get_location((token_t *)vec_get(tokens, 2));
  EXPECT_EQ(amp->begin.offset, src + 2) << "the split '&' starts at 2";
  EXPECT_EQ(amp->end.offset, src + 3) << "the split '&' spans one char";
  const location_t *amp_eq =
      token_get_location((token_t *)vec_get(tokens, 3));
  EXPECT_EQ(amp_eq->begin.offset, src + 3) << "the '&=' starts right after";
  EXPECT_EQ(amp_eq->end.offset, src + 5) << "the '&=' spans two chars";
  delete_all_tokens(&tokens);
}

/**
 * Verifies a bare "&&" after a "." is NOT split: "a.&&b" lexes to
 * IDENTIFIER "a", SYMBOL ".", SYMBOL "&&", IDENTIFIER "b" — the "&&"
 * stays one merged token because no split prefix ("*=", "&=", "&&=")
 * matches, keeping the member-rule error path (see
 * DoubleAmpersandFallsToMemberError) exactly as before the split
 * landed.
 */
TEST_F(TestLexer, ReadTokensBareAmpAmpAfterDotStaysMerged) {
  const char *src = "a.&&b";
  position_t pos = make_position(src);
  vec_t *tokens = lexer_read_tokens(_allocator, &pos, "f", _diags);
  ASSERT_EQ(vec_get_size(_diags), 0u);
  ASSERT_EQ(vec_get_size(tokens), 4u);
  expect_token(tokens, 0, TOKEN_TYPE_IDENTIFIER, "a");
  expect_token(tokens, 1, TOKEN_TYPE_SYMBOL, ".");
  expect_token(tokens, 2, TOKEN_TYPE_SYMBOL, "&&");
  expect_token(tokens, 3, TOKEN_TYPE_IDENTIFIER, "b");
  delete_all_tokens(&tokens);
}

/**
 * Verifies an identifier before "*=" blocks the split: "a.b*=c" lexes
 * to IDENTIFIER "a", SYMBOL ".", IDENTIFIER "b", SYMBOL "*=",
 * IDENTIFIER "c" — inside a member chain a following "*=" is a real
 * mul-assign, so the compound must stay merged.
 */
TEST_F(TestLexer, ReadTokensStarEqualsAfterMemberFieldStaysMerged) {
  const char *src = "a.b*=c";
  position_t pos = make_position(src);
  vec_t *tokens = lexer_read_tokens(_allocator, &pos, "f", _diags);
  ASSERT_EQ(vec_get_size(_diags), 0u);
  ASSERT_EQ(vec_get_size(tokens), 5u);
  expect_token(tokens, 0, TOKEN_TYPE_IDENTIFIER, "a");
  expect_token(tokens, 1, TOKEN_TYPE_SYMBOL, ".");
  expect_token(tokens, 2, TOKEN_TYPE_IDENTIFIER, "b");
  expect_token(tokens, 3, TOKEN_TYPE_SYMBOL, "*=");
  expect_token(tokens, 4, TOKEN_TYPE_IDENTIFIER, "c");
  delete_all_tokens(&tokens);
}

/**
 * Verifies the split decision skips whitespace back to the ".":
 * "a . *= b" lexes to IDENTIFIER "a", WHITESPACE, SYMBOL ".", WHITESPACE,
 * SYMBOL "*", SYMBOL "=", WHITESPACE, IDENTIFIER "b" (8 tokens) — the
 * "*=" still splits even though a space sits between the "." and the
 * marker tail. Pins the split "*" span by offset: [src+4, src+5).
 */
TEST_F(TestLexer, ReadTokensDotWhitespaceStarEqualsStillSplits) {
  const char *src = "a . *= b";
  position_t pos = make_position(src);
  vec_t *tokens = lexer_read_tokens(_allocator, &pos, "f", _diags);
  ASSERT_EQ(vec_get_size(_diags), 0u);
  ASSERT_EQ(vec_get_size(tokens), 8u);
  expect_token(tokens, 0, TOKEN_TYPE_IDENTIFIER, "a");
  expect_token(tokens, 1, TOKEN_TYPE_WHITESPACE, " ");
  expect_token(tokens, 2, TOKEN_TYPE_SYMBOL, ".");
  expect_token(tokens, 3, TOKEN_TYPE_WHITESPACE, " ");
  expect_token(tokens, 4, TOKEN_TYPE_SYMBOL, "*");
  expect_token(tokens, 5, TOKEN_TYPE_SYMBOL, "=");
  expect_token(tokens, 6, TOKEN_TYPE_WHITESPACE, " ");
  expect_token(tokens, 7, TOKEN_TYPE_IDENTIFIER, "b");
  const location_t *star =
      token_get_location((token_t *)vec_get(tokens, 4));
  EXPECT_EQ(star->begin.offset, src + 4) << "the split '*' starts at 4";
  EXPECT_EQ(star->end.offset, src + 5) << "the split '*' spans one char";
  delete_all_tokens(&tokens);
}

/**
 * Verifies the split decision skips comments back to the ".":
 * "a.//c\n*=b" lexes to IDENTIFIER "a", SYMBOL ".", COMMENT "//c",
 * WHITESPACE "\n", SYMBOL "*", SYMBOL "=", IDENTIFIER "b" (7 tokens) —
 * a line comment (and its trailing newline) between the "." and the
 * "*=" does not turn the compound back on.
 */
TEST_F(TestLexer, ReadTokensDotCommentStarEqualsStillSplits) {
  const char *src = "a.//c\n*=b";
  position_t pos = make_position(src);
  vec_t *tokens = lexer_read_tokens(_allocator, &pos, "f", _diags);
  ASSERT_EQ(vec_get_size(_diags), 0u);
  ASSERT_EQ(vec_get_size(tokens), 7u);
  expect_token(tokens, 0, TOKEN_TYPE_IDENTIFIER, "a");
  expect_token(tokens, 1, TOKEN_TYPE_SYMBOL, ".");
  expect_token(tokens, 2, TOKEN_TYPE_COMMENT, "//c");
  expect_token(tokens, 3, TOKEN_TYPE_WHITESPACE, "\n");
  expect_token(tokens, 4, TOKEN_TYPE_SYMBOL, "*");
  expect_token(tokens, 5, TOKEN_TYPE_SYMBOL, "=");
  expect_token(tokens, 6, TOKEN_TYPE_IDENTIFIER, "b");
  delete_all_tokens(&tokens);
}

/**
 * Verifies "*=" at the very start of the file is NOT split: with no
 * preceding token at all there is no dot context, so "*=b" lexes to
 * SYMBOL "*=", IDENTIFIER "b" — a plain mul-assign, exactly as before.
 */
TEST_F(TestLexer, ReadTokensStarEqualsAtFileStartStaysMerged) {
  const char *src = "*=b";
  position_t pos = make_position(src);
  vec_t *tokens = lexer_read_tokens(_allocator, &pos, "f", _diags);
  ASSERT_EQ(vec_get_size(_diags), 0u);
  ASSERT_EQ(vec_get_size(tokens), 2u);
  expect_token(tokens, 0, TOKEN_TYPE_SYMBOL, "*=");
  expect_token(tokens, 1, TOKEN_TYPE_IDENTIFIER, "b");
  delete_all_tokens(&tokens);
}

/**
 * Verifies consecutive dots do not break the dot context: "..*=" lexes
 * to four single SYMBOL tokens ".", ".", "*", "=" — when the loop
 * reaches the "*=" the last significant token is the SECOND ".", so
 * the split still fires (the rule keys on the immediately preceding
 * ".", whatever came before it).
 */
TEST_F(TestLexer, ReadTokensDotDotStarEqualsSplitsAfterSecondDot) {
  const char *src = "..*=";
  position_t pos = make_position(src);
  vec_t *tokens = lexer_read_tokens(_allocator, &pos, "f", _diags);
  ASSERT_EQ(vec_get_size(_diags), 0u);
  ASSERT_EQ(vec_get_size(tokens), 4u);
  expect_token(tokens, 0, TOKEN_TYPE_SYMBOL, ".");
  expect_token(tokens, 1, TOKEN_TYPE_SYMBOL, ".");
  expect_token(tokens, 2, TOKEN_TYPE_SYMBOL, "*");
  expect_token(tokens, 3, TOKEN_TYPE_SYMBOL, "=");
  delete_all_tokens(&tokens);
}

/**
 * Verifies a leading "." opens the dot context by itself: ".&&=" lexes
 * to SYMBOL ".", SYMBOL "&", SYMBOL "&=" — after the lone "." the
 * "&&=" run still peels just its first "&", leaving a merged "&=".
 */
TEST_F(TestLexer, ReadTokensLeadingDotAmpAmpEqualsSplitsAfterTheDot) {
  const char *src = ".&&=";
  position_t pos = make_position(src);
  vec_t *tokens = lexer_read_tokens(_allocator, &pos, "f", _diags);
  ASSERT_EQ(vec_get_size(_diags), 0u);
  ASSERT_EQ(vec_get_size(tokens), 3u);
  expect_token(tokens, 0, TOKEN_TYPE_SYMBOL, ".");
  expect_token(tokens, 1, TOKEN_TYPE_SYMBOL, "&");
  expect_token(tokens, 2, TOKEN_TYPE_SYMBOL, "&=");
  delete_all_tokens(&tokens);
}

/**
 * Verifies "&=" after a member field stays merged: "a.b &= c" lexes to
 * IDENTIFIER "a", SYMBOL ".", IDENTIFIER "b", WHITESPACE, SYMBOL "&=",
 * WHITESPACE, IDENTIFIER "c" (7 tokens) — the and-assign compound is
 * untouched because the last significant token before it is the
 * identifier "b", not a ".".
 */
TEST_F(TestLexer, ReadTokensAmpEqualsAfterMemberFieldStaysMerged) {
  const char *src = "a.b &= c";
  position_t pos = make_position(src);
  vec_t *tokens = lexer_read_tokens(_allocator, &pos, "f", _diags);
  ASSERT_EQ(vec_get_size(_diags), 0u);
  ASSERT_EQ(vec_get_size(tokens), 7u);
  expect_token(tokens, 0, TOKEN_TYPE_IDENTIFIER, "a");
  expect_token(tokens, 1, TOKEN_TYPE_SYMBOL, ".");
  expect_token(tokens, 2, TOKEN_TYPE_IDENTIFIER, "b");
  expect_token(tokens, 3, TOKEN_TYPE_WHITESPACE, " ");
  expect_token(tokens, 4, TOKEN_TYPE_SYMBOL, "&=");
  expect_token(tokens, 5, TOKEN_TYPE_WHITESPACE, " ");
  expect_token(tokens, 6, TOKEN_TYPE_IDENTIFIER, "c");
  delete_all_tokens(&tokens);
}

/**
 * Verifies whitespace INSIDE the marker tail yields the same stream
 * shape as the split: "a .& = b" lexes to IDENTIFIER "a", WHITESPACE,
 * SYMBOL ".", SYMBOL "&", WHITESPACE, SYMBOL "=", WHITESPACE,
 * IDENTIFIER "b" (8 tokens) — with a space between the "." and the "&"
 * no compound ever forms, so the deref/addrof-then-assign reading
 * stays reachable even when the marker is spelled apart.
 */
TEST_F(TestLexer, ReadTokensDotAmpWhitespaceEqualsLexesAsSeparateSymbols) {
  const char *src = "a .& = b";
  position_t pos = make_position(src);
  vec_t *tokens = lexer_read_tokens(_allocator, &pos, "f", _diags);
  ASSERT_EQ(vec_get_size(_diags), 0u);
  ASSERT_EQ(vec_get_size(tokens), 8u);
  expect_token(tokens, 0, TOKEN_TYPE_IDENTIFIER, "a");
  expect_token(tokens, 1, TOKEN_TYPE_WHITESPACE, " ");
  expect_token(tokens, 2, TOKEN_TYPE_SYMBOL, ".");
  expect_token(tokens, 3, TOKEN_TYPE_SYMBOL, "&");
  expect_token(tokens, 4, TOKEN_TYPE_WHITESPACE, " ");
  expect_token(tokens, 5, TOKEN_TYPE_SYMBOL, "=");
  expect_token(tokens, 6, TOKEN_TYPE_WHITESPACE, " ");
  expect_token(tokens, 7, TOKEN_TYPE_IDENTIFIER, "b");
  delete_all_tokens(&tokens);
}

/**
 * Verifies the "->" symbol regression nail: on "->x" the lexer must
 * produce the single two-char TOKEN_TYPE_SYMBOL "->" (not "-" followed
 * by ">"), span exactly the two bytes, advance the cursor and column
 * by exactly 2 with the line unchanged, leave the trailing 'x'
 * unconsumed, and push no diagnostic.
 */
TEST_F(TestLexer, SymbolArrowLexesAsSingleTwoCharToken) {
  const char *src = "->x";
  position_t pos = make_position(src);
  token_t *token = expect_symbol(_allocator, _diags, &pos, "->", 2);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(*pos.offset, 'x')
      << "the 'x' must stay unconsumed after the two-char symbol";
  delete_token(&token);
}

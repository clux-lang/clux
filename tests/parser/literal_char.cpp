// Description: Unit tests for the character literal grammar rule reader
//              (src/parser/literal_char.c) and the parser_report API it
//              depends on (src/parser/parser.c): the three-state reader
//              contract plus the error state — match consumes exactly one
//              CHARACTER token and returns a NODE_TYPE_LITERAL_CHAR node
//              with that token's span, no match (wrong token type or
//              exhausted stream) returns NULL without moving the cursor,
//              and a malformed literal (empty, multi-character, or unknown
//              escape body) reports exactly one diagnostic, consumes the
//              bad token as the recovery point, and returns the
//              NODE_TYPE_LITERAL_CHAR node anyway (error recovery: its
//              span still covers the literal) so parsing continues.
// Create: 2026-12-28
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/literal_char.h"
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
// proves parser_report hands err ownership to the parser.

class TestReadLiteralChar : public ::testing::Test {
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
        << "a malformed literal must report exactly one diagnostic";
    err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
    ASSERT_NE(err, nullptr);
    EXPECT_STREQ(err_get_message(err), message);
  }
};

size_t TestReadLiteralChar::_live_blocks = 0;

/**
 * Verifies the match path for a plain ASCII literal: on "'a'" (a single
 * CHARACTER token) the reader returns a NODE_TYPE_LITERAL_CHAR node whose
 * location spans exactly "'a'", consumes exactly one token (position 0 to
 * 1), and reports no diagnostics.
 */
TEST_F(TestReadLiteralChar, MatchSingleAsciiConsumesOneTokenReturnsNode) {
  parser_t *parser = make_parser("'a'");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "'a' must lex to a single CHARACTER token";
  node_t *node = read_literal_char(_allocator, parser);
  ASSERT_NE(node, nullptr) << "a CHARACTER at the cursor must match";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_CHAR);
  EXPECT_TRUE(location_is(node_get_location(node), "'a'"))
      << "the node's location must be the matched token's span";
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "a match must consume exactly one token";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a valid literal must not report anything";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the match path for a multi-byte literal: "'变'" (one UTF-8
 * code point, three bytes inside the quotes) is a single CHARACTER token
 * whose body is exactly one code point, so the reader matches and
 * consumes it like the ASCII case.
 */
TEST_F(TestReadLiteralChar, MatchUtf8CodePointConsumesOneToken) {
  parser_t *parser = make_parser("'变'");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  node_t *node = read_literal_char(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "a single multi-byte code point body must match";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_CHAR);
  EXPECT_TRUE(location_is(node_get_location(node), "'变'"));
  EXPECT_EQ(parser_get_position(parser), 1u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the match path for every C simple escape the body checker
 * accepts: each of \' \" \? \\ \a \b \f \n \r \t \v forms a valid
 * two-character body, so the reader returns a node of the right type
 * spanning the whole literal and consumes one token without diagnostics.
 */
TEST_F(TestReadLiteralChar, MatchAllSimpleEscapes) {
  const std::vector<std::string> escapes = {
      "'\\''",  "'\\\"'", "'\\?'",  "'\\\\'", "'\\a'",
      "'\\b'",  "'\\f'",  "'\\n'",  "'\\r'",  "'\\t'",
      "'\\v'",
  };
  for (const std::string &source : escapes) {
    parser_t *parser = make_parser(source.c_str());
    ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
        << "each escape literal must lex to one CHARACTER token: "
        << source;
    node_t *node = read_literal_char(_allocator, parser);
    ASSERT_NE(node, nullptr) << "a simple escape must match: " << source;
    EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_CHAR) << source;
    EXPECT_TRUE(location_is(node_get_location(node), source.c_str()))
        << "the node's span must equal the literal " << source;
    EXPECT_EQ(parser_get_position(parser), 1u) << source;
    EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u) << source;
    delete_node(&node);
    delete_parser(&parser);
  }
}

/**
 * Verifies two consecutive matches each consume exactly one token: in
 * "'a' 'b'" (CHARACTER, WHITESPACE, CHARACTER) the first read consumes
 * "'a'" (position 0 to 1), a whitespace hop lands on "'b'", and the
 * second read consumes "'b'" (position 2 to 3); both nodes carry their
 * own token's span.
 */
TEST_F(TestReadLiteralChar, ConsecutiveMatchesEachConsumeOneToken) {
  parser_t *parser = make_parser("'a' 'b'");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u);
  node_t *first = read_literal_char(_allocator, parser);
  ASSERT_NE(first, nullptr);
  EXPECT_TRUE(location_is(node_get_location(first), "'a'"));
  EXPECT_EQ(parser_get_position(parser), 1u);
  parser_next(parser, 1); // Skip the whitespace between the literals.
  ASSERT_EQ(parser_get_position(parser), 2u);
  node_t *second = read_literal_char(_allocator, parser);
  ASSERT_NE(second, nullptr);
  EXPECT_TRUE(location_is(node_get_location(second), "'b'"));
  EXPECT_EQ(parser_get_position(parser), 3u);
  delete_node(&first);
  delete_node(&second);
  delete_parser(&parser);
}

/**
 * Verifies the no-match path for non-CHARACTER tokens: with the cursor
 * on the STRING "\"a\"" or the IDENTIFIER "abc", the reader returns NULL
 * and the cursor stays put at the same slot.
 */
TEST_F(TestReadLiteralChar, NoMatchOnNonCharacterKeepsCursor) {
  // A STRING token shares the quote-based shape but a different type.
  parser_t *str = make_parser("\"a\"");
  ASSERT_EQ(vec_get_size(parser_get_tokens(str)), 1u);
  EXPECT_EQ(read_literal_char(_allocator, str), nullptr)
      << "a STRING token must not match the character literal rule";
  EXPECT_EQ(parser_get_position(str), 0u)
      << "a type mismatch must not move the cursor";
  delete_parser(&str);
  // An IDENTIFIER token mismatches by type as well.
  parser_t *ident = make_parser("abc");
  ASSERT_EQ(vec_get_size(parser_get_tokens(ident)), 1u);
  EXPECT_EQ(read_literal_char(_allocator, ident), nullptr);
  EXPECT_EQ(parser_get_position(ident), 0u);
  delete_parser(&ident);
}

/**
 * Verifies the no-match path at an exhausted stream: with the cursor
 * clamped to the token count (peek(0) returns NULL) — and on an empty
 * source lexed to zero tokens — the reader returns NULL without
 * dereferencing the NULL peek and without moving the cursor.
 */
TEST_F(TestReadLiteralChar, NoMatchAtStreamEndReturnsNullSafely) {
  // Cursor clamped to the end: peek(0) is NULL.
  parser_t *parser = make_parser("'a'");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  parser_next(parser, SIZE_MAX);
  const size_t end = parser_get_position(parser);
  ASSERT_EQ(end, 1u);
  EXPECT_EQ(read_literal_char(_allocator, parser), nullptr)
      << "an exhausted stream must not match and must not crash";
  EXPECT_EQ(parser_get_position(parser), end)
      << "an end-of-stream mismatch must not move the cursor";
  delete_parser(&parser);
  // Empty source: zero tokens, peek(0) is NULL from the start.
  parser_t *empty = make_parser("");
  ASSERT_EQ(vec_get_size(parser_get_tokens(empty)), 0u);
  EXPECT_EQ(read_literal_char(_allocator, empty), nullptr);
  EXPECT_EQ(parser_get_position(empty), 0u);
  delete_parser(&empty);
}

/**
 * Verifies the error path for an empty body: "''" lexes to one CHARACTER
 * token whose body is empty, so the reader returns NULL, reports exactly
 * one diagnostic with the exact message "empty character literal", and
 * consumes the bad token (position 0 to 1) as the recovery point.
 */
TEST_F(TestReadLiteralChar, ErrorEmptyBodyReportsDiagnosticAndConsumesToken) {
  parser_t *parser = make_parser("''");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "the lexer must produce a CHARACTER token for ''";
  node_t *node = read_literal_char(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the char node must be returned despite the "
         "diagnostic";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_CHAR);
  EXPECT_TRUE(location_is(node_get_location(node), "''"))
      << "the error node's span must still cover the literal";
  expect_single_diag(parser, "empty character literal");
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the bad token must be consumed as the recovery point";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the error path for a multi-character body: "'ab'" lexes to one
 * CHARACTER token, but the body spans two code points, so the reader
 * returns NULL, reports exactly one diagnostic with the exact message
 * "too many characters in character literal", and consumes the token.
 */
TEST_F(TestReadLiteralChar, ErrorTooManyCharactersReportsDiagnostic) {
  parser_t *parser = make_parser("'ab'");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "the lexer must swallow the whole 'ab' into one CHARACTER token";
  node_t *node = read_literal_char(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the char node must be returned despite the "
         "diagnostic";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_CHAR);
  EXPECT_TRUE(location_is(node_get_location(node), "'ab'"))
      << "the error node's span must still cover the literal";
  expect_single_diag(parser,
                     "too many characters in character literal");
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the bad token must be consumed as the recovery point";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the error path for an unknown escape: "'\q'" lexes to one
 * CHARACTER token (the lexer consumes the backslash pair blindly), but
 * 'q' is not one of the C simple escapes, so the reader returns NULL,
 * reports exactly one diagnostic with the exact message "invalid escape
 * sequence", and consumes the token.
 */
TEST_F(TestReadLiteralChar, ErrorUnknownEscapeReportsDiagnostic) {
  parser_t *parser = make_parser("'\\q'");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "the lexer must consume '\\q' as an escape pair inside the token";
  node_t *node = read_literal_char(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the char node must be returned despite the "
         "diagnostic";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_CHAR);
  EXPECT_TRUE(location_is(node_get_location(node), "'\\q'"))
      << "the error node's span must still cover the literal";
  expect_single_diag(parser, "invalid escape sequence");
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the bad token must be consumed as the recovery point";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the recovery contract of the error path: in "'' 'a'"
 * (CHARACTER, WHITESPACE, CHARACTER) the malformed first literal is
 * consumed (position 0 to 1), and after the caller skips the whitespace
 * the following valid literal matches normally — the cursor lands on a
 * well-defined recovery point instead of being stuck on the bad token.
 */
TEST_F(TestReadLiteralChar, RecoveryAfterErrorLandsOnNextToken) {
  parser_t *parser = make_parser("'' 'a'");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u);
  node_t *bad = read_literal_char(_allocator, parser);
  ASSERT_NE(bad, nullptr)
      << "error recovery: the char node must be returned despite the "
         "diagnostic";
  EXPECT_EQ(node_get_type(bad), NODE_TYPE_LITERAL_CHAR);
  EXPECT_TRUE(location_is(node_get_location(bad), "''"))
      << "the error node's span must still cover the literal";
  expect_single_diag(parser, "empty character literal");
  EXPECT_EQ(parser_get_position(parser), 1u);
  delete_node(&bad);
  parser_next(parser, 1); // Skip the whitespace to the good literal.
  node_t *node = read_literal_char(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the reader must recover and match the next literal";
  EXPECT_TRUE(location_is(node_get_location(node), "'a'"));
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 1u)
      << "the recovered match must not add a second diagnostic";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies parser_report's non-NULL arm on a clean parser: appending two
 * err objects grows the diag vector to exactly two and preserves both
 * messages; delete_parser must release them (proven by the counting
 * allocator's zero-live-blocks oracle in TearDown — ownership passes to
 * the parser with no manual delete_err).
 */
TEST_F(TestReadLiteralChar, ReportAppendsOwnedErrorsReleasedByParser) {
  parser_t *parser = make_parser("'a'");
  ASSERT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a clean source must start with an empty diag vector";
  // Borrow a real token's location so the errs are well-formed.
  const location_t *loc = token_get_location(parser_peek(parser, 0));
  ASSERT_NE(loc, nullptr);
  err_t *first = create_err(_allocator, "error", loc, "first %d", 1);
  err_t *second = create_err(_allocator, "error", loc, "%s", "second");
  ASSERT_NE(first, nullptr);
  ASSERT_NE(second, nullptr);
  parser_report(parser, first);
  parser_report(parser, second);
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_EQ(vec_get_size(diags), 2u);
  EXPECT_STREQ(err_get_message((err_t *)vec_get(
                                  const_cast<vec_t *>(diags), 0)),
               "first 1")
      << "report must preserve order and the formatted message";
  EXPECT_STREQ(err_get_message((err_t *)vec_get(
                                  const_cast<vec_t *>(diags), 1)),
               "second");
  delete_parser(&parser); // TearDown's leak oracle proves both released.
}

/**
 * Verifies the match path for valid hex escapes: each of '\x41' '\xff'
 * '\x4' '\x27' carries a backslash, 'x', and one or two hex digits, so
 * the body checker accepts it and the reader returns a
 * NODE_TYPE_LITERAL_CHAR node spanning the whole literal, consumes one
 * token, and reports no diagnostics. '\x27' (0x27 == the ASCII code of
 * the closing quote character) pins that digits are interpreted as an
 * escape value, not as a literal quote that would break the body span.
 */
TEST_F(TestReadLiteralChar, MatchHexEscapes) {
  const std::vector<std::string> escapes = {
      "'\\x41'", "'\\xff'", "'\\x4'", "'\\x27'",
  };
  for (const std::string &source : escapes) {
    parser_t *parser = make_parser(source.c_str());
    ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
        << "each hex escape literal must lex to one CHARACTER token: "
        << source;
    node_t *node = read_literal_char(_allocator, parser);
    ASSERT_NE(node, nullptr) << "a valid hex escape must match: " << source;
    EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_CHAR) << source;
    EXPECT_TRUE(location_is(node_get_location(node), source.c_str()))
        << "the node's span must equal the literal " << source;
    EXPECT_EQ(parser_get_position(parser), 1u) << source;
    EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u) << source;
    delete_node(&node);
    delete_parser(&parser);
  }
}

/**
 * Verifies the match path for valid octal escapes: each of '\0' '\7'
 * '\101' '\377' carries a backslash followed by one to three octal
 * digits whose value stays within one byte (0, 7, 0o101, 0o377 == 255),
 * so the reader returns a NODE_TYPE_LITERAL_CHAR node spanning the
 * whole literal, consumes one token, and reports no diagnostics.
 */
TEST_F(TestReadLiteralChar, MatchOctalEscapes) {
  const std::vector<std::string> escapes = {
      "'\\0'", "'\\7'", "'\\101'", "'\\377'",
  };
  for (const std::string &source : escapes) {
    parser_t *parser = make_parser(source.c_str());
    ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
        << "each octal escape literal must lex to one CHARACTER token: "
        << source;
    node_t *node = read_literal_char(_allocator, parser);
    ASSERT_NE(node, nullptr) << "a valid octal escape must match: " << source;
    EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_CHAR) << source;
    EXPECT_TRUE(location_is(node_get_location(node), source.c_str()))
        << "the node's span must equal the literal " << source;
    EXPECT_EQ(parser_get_position(parser), 1u) << source;
    EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u) << source;
    delete_node(&node);
    delete_parser(&parser);
  }
}

/**
 * Verifies the hex-escape error arm for zero digits: "'\x'" lexes to one
 * CHARACTER token (the lexer swallows the backslash pair blindly), but
 * the body holds no hex digit after 'x', so the reader returns NULL,
 * reports exactly one diagnostic with the exact message "missing hex
 * digits", and consumes the bad token (position 0 to 1).
 */
TEST_F(TestReadLiteralChar, ErrorHexEscapeMissingDigits) {
  parser_t *parser = make_parser("'\\x'");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "the lexer must consume '\\x' as an escape pair inside the token";
  node_t *node = read_literal_char(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the char node must be returned despite the "
         "diagnostic";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_CHAR);
  EXPECT_TRUE(location_is(node_get_location(node), "'\\x'"))
      << "the error node's span must still cover the literal";
  expect_single_diag(parser, "missing hex digits");
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the bad token must be consumed as the recovery point";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the hex-escape error arm for more than two digits: the digits
 * after '\x' are consumed greedily, so "'\x414'" collects three digits
 * and trips the length limit; the reader returns NULL with exactly one
 * diagnostic "hex escape out of range" and consumes the token.
 */
TEST_F(TestReadLiteralChar, ErrorHexEscapeOutOfRange) {
  parser_t *parser = make_parser("'\\x414'");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  node_t *node = read_literal_char(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the char node must be returned despite the "
         "diagnostic";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_CHAR);
  EXPECT_TRUE(location_is(node_get_location(node), "'\\x414'"))
      << "the error node's span must still cover the literal";
  expect_single_diag(parser, "hex escape out of range");
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the bad token must be consumed as the recovery point";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the hex-digit loop stops at a non-hex character: in "'\x2g'"
 * only '2' counts as a hex digit, the escape itself is valid (one digit
 * is in range), but the residual 'g' fails the trailing-body check, so
 * the reader returns NULL with exactly one diagnostic "too many
 * characters in character literal" and consumes the token.
 */
TEST_F(TestReadLiteralChar, ErrorHexEscapeResidualAfterNonHexStop) {
  parser_t *parser = make_parser("'\\x2g'");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  node_t *node = read_literal_char(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the char node must be returned despite the "
         "diagnostic";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_CHAR);
  EXPECT_TRUE(location_is(node_get_location(node), "'\\x2g'"))
      << "the error node's span must still cover the literal";
  expect_single_diag(parser,
                     "too many characters in character literal");
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the bad token must be consumed as the recovery point";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the octal-escape error arm for values above 0xFF: both
 * "'\400'" (0o400 == 256) and "'\777'" (0o777 == 511) accumulate three
 * octal digits into a value exceeding one byte, so the reader returns
 * NULL with exactly one diagnostic "octal escape out of range" and
 * consumes the token. '\777' also exercises the loop exit via the
 * three-digit cap rather than end of body.
 */
TEST_F(TestReadLiteralChar, ErrorOctalEscapeOutOfRange) {
  const std::vector<std::string> escapes = {"'\\400'", "'\\777'"};
  for (const std::string &source : escapes) {
    parser_t *parser = make_parser(source.c_str());
    ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
        << "each octal literal must lex to one CHARACTER token: " << source;
    node_t *node = read_literal_char(_allocator, parser);
    ASSERT_NE(node, nullptr)
        << "error recovery: the char node must be returned despite the "
           "diagnostic: "
        << source;
    EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_CHAR) << source;
    EXPECT_TRUE(location_is(node_get_location(node), source.c_str()))
        << "the error node's span must still cover the literal: " << source;
    expect_single_diag(parser, "octal escape out of range");
    EXPECT_EQ(parser_get_position(parser), 1u)
        << "the bad token must be consumed as the recovery point";
    delete_node(&node);
    delete_parser(&parser);
  }
}

/**
 * Verifies the octal-digit loop stops at a character that is not an
 * octal digit: in "'\08'" the escape consumes only '0', the residual
 * '8' (C semantics: a NUL + '8' two-character constant) then fails the
 * trailing-body check, so the reader returns NULL with exactly one
 * diagnostic "too many characters in character literal" and consumes
 * the token.
 */
TEST_F(TestReadLiteralChar, ErrorOctalEscapeResidualAfterNonOctalStop) {
  parser_t *parser = make_parser("'\\08'");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  node_t *node = read_literal_char(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the char node must be returned despite the "
         "diagnostic";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_CHAR);
  EXPECT_TRUE(location_is(node_get_location(node), "'\\08'"))
      << "the error node's span must still cover the literal";
  expect_single_diag(parser,
                     "too many characters in character literal");
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the bad token must be consumed as the recovery point";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies that a digit that is neither octal nor a simple escape still
 * lands on the unknown-escape arm: "'\8'" (the lexer consumes the
 * backslash pair blindly) is not an octal escape because '8' is outside
 * [0-7], and '8' is not one of the C simple escapes either, so the
 * reader returns NULL with exactly one diagnostic "invalid escape
 * sequence" and consumes the token.
 */
TEST_F(TestReadLiteralChar, ErrorDigit8AfterBackslashIsInvalidEscape) {
  parser_t *parser = make_parser("'\\8'");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "the lexer must consume '\\8' as an escape pair inside the token";
  node_t *node = read_literal_char(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the char node must be returned despite the "
         "diagnostic";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_CHAR);
  EXPECT_TRUE(location_is(node_get_location(node), "'\\8'"))
      << "the error node's span must still cover the literal";
  expect_single_diag(parser, "invalid escape sequence");
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the bad token must be consumed as the recovery point";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies parser_report's NULL arm: passing NULL is documented as a
 * no-op, so the diag vector of a clean parser stays empty.
 */
TEST_F(TestReadLiteralChar, ReportNullIsNoOp) {
  parser_t *parser = make_parser("'a'");
  parser_report(parser, nullptr);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a NULL err must be a no-op, not a stored entry";
  delete_parser(&parser);
}

/**
 * Verifies the aborted entry short-circuit: after a rejected push sets
 * the abort flag (exactly one depth diagnostic), read_literal_char
 * returns NULL without matching the CHARACTER token, without moving the
 * cursor, and without adding any diagnostic — the entry probe must bail
 * out before the body validation runs.
 */
TEST_F(TestReadLiteralChar, AbortedEntryShortCircuitsWithoutConsuming) {
  parser_t *parser = make_parser("'a'");
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_FALSE(parser_push_stack(parser, loc))  // depth 0: 0 + 1 >= 1
      << "the first push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_literal_char(_allocator, parser), nullptr)
      << "an aborted parser must short-circuit at the char entry";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "the aborted short-circuit must not consume any token";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 1u)
      << "only the guard's own depth diagnostic may exist";
  delete_parser(&parser);
}

// Description: Unit tests for the string literal grammar rule reader
//              (src/parser/literal_string.c): the three-state reader
//              contract — match consumes exactly one STRING token and
//              returns a NODE_TYPE_LITERAL_STRING node with that token's
//              span (the empty body "" is a valid empty string, unlike
//              the character literal rule), no match (wrong token type
//              or exhausted stream) returns NULL without moving the
//              cursor, and a malformed body (unknown escape, hex escape
//              with no digits or more than two, octal value above 0xFF)
//              reports exactly one diagnostic with the exact reason,
//              consumes the bad token as the recovery point, and
//              returns the NODE_TYPE_LITERAL_STRING node anyway (error
//              recovery: its span still covers the literal) so parsing
//              continues.
// Create: 2026-12-28
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/literal_string.h"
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
// proves the error path's err is owned and freed by the parser.
class TestReadLiteralString : public ::testing::Test {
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

size_t TestReadLiteralString::_live_blocks = 0;

/**
 * Verifies the match path for a plain ASCII body: on "\"hello\"" (a
 * single STRING token) the reader returns a NODE_TYPE_LITERAL_STRING
 * node whose location spans exactly "\"hello\"", consumes exactly one
 * token (position 0 to 1), and reports no diagnostics.
 */
TEST_F(TestReadLiteralString, MatchPlainAsciiConsumesOneTokenReturnsNode) {
  parser_t *parser = make_parser("\"hello\"");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "\"hello\" must lex to a single STRING token";
  node_t *node = read_literal_string(_allocator, parser);
  ASSERT_NE(node, nullptr) << "a STRING at the cursor must match";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_STRING);
  EXPECT_TRUE(location_is(node_get_location(node), "\"hello\""))
      << "the node's location must be the matched token's span";
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "a match must consume exactly one token";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a valid literal must not report anything";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the match path for the empty body: "\"\"" lexes to one
 * STRING token whose body is empty, and — the key difference from the
 * character literal rule — the empty body is a valid empty string, so
 * the reader returns a node of the right type spanning the quotes,
 * consumes one token, and reports nothing.
 */
TEST_F(TestReadLiteralString, MatchEmptyBodyIsValidEmptyString) {
  parser_t *parser = make_parser("\"\"");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "the lexer must produce a STRING token for \"\"";
  node_t *node = read_literal_string(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "an empty string body must be a match, not an error";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_STRING);
  EXPECT_TRUE(location_is(node_get_location(node), "\"\""))
      << "the node's span must cover both quotes of the empty literal";
  EXPECT_EQ(parser_get_position(parser), 1u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the match path for a multi-byte body: "\"变量\"" (two UTF-8
 * code points, six bytes inside the quotes) is a single STRING token,
 * so the reader matches it like the ASCII case and returns a node
 * spanning the whole literal.
 */
TEST_F(TestReadLiteralString, MatchUtf8BodyConsumesOneToken) {
  parser_t *parser = make_parser("\"变量\"");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  node_t *node = read_literal_string(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "a multi-byte code point body must match";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_STRING);
  EXPECT_TRUE(location_is(node_get_location(node), "\"变量\""));
  EXPECT_EQ(parser_get_position(parser), 1u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the match path for every C simple escape inside a string
 * body: each of \' \" \? \\ \a \b \f \n \r \t \v forms a valid escape
 * element between the quotes, so the reader returns a node of the
 * right type spanning the whole literal and consumes one token without
 * diagnostics. The '"' case also pins that an escaped closing quote
 * does not terminate the token.
 */
TEST_F(TestReadLiteralString, MatchAllSimpleEscapes) {
  const std::vector<std::string> escapes = {
      "\\'", "\\\"", "\\?",  "\\\\", "\\a",
      "\\b", "\\f",  "\\n",  "\\r",  "\\t",
      "\\v",
  };
  for (const std::string &escape : escapes) {
    const std::string source = "\"" + escape + "\"";
    parser_t *parser = make_parser(source.c_str());
    ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
        << "each escape literal must lex to one STRING token: " << source;
    node_t *node = read_literal_string(_allocator, parser);
    ASSERT_NE(node, nullptr)
        << "a simple escape inside a string must match: " << source;
    EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_STRING) << source;
    EXPECT_TRUE(location_is(node_get_location(node), source.c_str()))
        << "the node's span must equal the literal " << source;
    EXPECT_EQ(parser_get_position(parser), 1u) << source;
    EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u) << source;
    delete_node(&node);
    delete_parser(&parser);
  }
}

/**
 * Verifies the match path for a body mixing plain characters with all
 * three escape forms: in "\"a\nb\x41\101\\\"" the elements are the
 * plain 'a', the simple escape '\n', the plain 'b', the two-digit hex
 * escape '\x41', the three-digit octal escape '\101', and the escaped
 * backslash '\\' — a valid arbitrary-length sequence, so the reader
 * returns a node spanning the whole literal, consumes one token, and
 * reports nothing.
 */
TEST_F(TestReadLiteralString, MatchMixedPlainAndEscapeElements) {
  const std::string source = "\"a\\nb\\x41\\101\\\\\"";
  parser_t *parser = make_parser(source.c_str());
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "the mixed body must lex to one STRING token";
  node_t *node = read_literal_string(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "a mixed plain/escape body must match as a whole";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_STRING);
  EXPECT_TRUE(location_is(node_get_location(node), source.c_str()))
      << "the node's span must cover every body element";
  EXPECT_EQ(parser_get_position(parser), 1u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the boundary between an octal escape and a following plain
 * character: in "\"\08\"" the octal scanner stops at '8' (not an octal
 * digit) so the escape is '\0' and the leftover '8' is a separate plain
 * body element — a valid two-element body, and unlike the character
 * literal rule (which rejects the second element) the string rule
 * accepts it, so the reader returns a node, not an error.
 */
TEST_F(TestReadLiteralString, MatchOctalEscapeStopsAtNonOctalDigit) {
  parser_t *parser = make_parser("\"\\08\"");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  node_t *node = read_literal_string(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "'\\0' plus a plain '8' is a valid two-element string body";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_STRING);
  EXPECT_TRUE(location_is(node_get_location(node), "\"\\08\""));
  EXPECT_EQ(parser_get_position(parser), 1u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "the residual plain character must not raise a diagnostic";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies two consecutive matches each consume exactly one token: in
 * "\"a\" \"b\"" (STRING, WHITESPACE, STRING) the first read consumes
 * "\"a\"" (position 0 to 1), a whitespace hop lands on "\"b\"", and the
 * second read consumes "\"b\"" (position 2 to 3); both nodes carry
 * their own token's span.
 */
TEST_F(TestReadLiteralString, ConsecutiveMatchesEachConsumeOneToken) {
  parser_t *parser = make_parser("\"a\" \"b\"");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u);
  node_t *first = read_literal_string(_allocator, parser);
  ASSERT_NE(first, nullptr);
  EXPECT_TRUE(location_is(node_get_location(first), "\"a\""));
  EXPECT_EQ(parser_get_position(parser), 1u);
  parser_next(parser, 1); // Skip the whitespace between the literals.
  ASSERT_EQ(parser_get_position(parser), 2u);
  node_t *second = read_literal_string(_allocator, parser);
  ASSERT_NE(second, nullptr);
  EXPECT_TRUE(location_is(node_get_location(second), "\"b\""));
  EXPECT_EQ(parser_get_position(parser), 3u);
  delete_node(&first);
  delete_node(&second);
  delete_parser(&parser);
}

/**
 * Verifies the no-match path for non-STRING tokens: with the cursor on
 * the CHARACTER token "'a'" or the IDENTIFIER "abc", the reader returns
 * NULL and the cursor stays put at the same slot.
 */
TEST_F(TestReadLiteralString, NoMatchOnNonStringKeepsCursor) {
  // A CHARACTER token shares the quote-based shape but a different type.
  parser_t *chr = make_parser("'a'");
  ASSERT_EQ(vec_get_size(parser_get_tokens(chr)), 1u);
  EXPECT_EQ(read_literal_string(_allocator, chr), nullptr)
      << "a CHARACTER token must not match the string literal rule";
  EXPECT_EQ(parser_get_position(chr), 0u)
      << "a type mismatch must not move the cursor";
  delete_parser(&chr);
  // An IDENTIFIER token mismatches by type as well.
  parser_t *ident = make_parser("abc");
  ASSERT_EQ(vec_get_size(parser_get_tokens(ident)), 1u);
  EXPECT_EQ(read_literal_string(_allocator, ident), nullptr);
  EXPECT_EQ(parser_get_position(ident), 0u);
  delete_parser(&ident);
}

/**
 * Verifies the no-match path at an exhausted stream: with the cursor
 * clamped to the token count (peek(0) returns NULL) — and on an empty
 * source lexed to zero tokens — the reader returns NULL without
 * dereferencing the NULL peek and without moving the cursor.
 */
TEST_F(TestReadLiteralString, NoMatchAtStreamEndReturnsNullSafely) {
  // Cursor clamped to the end: peek(0) is NULL.
  parser_t *parser = make_parser("\"a\"");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  parser_next(parser, SIZE_MAX);
  const size_t end = parser_get_position(parser);
  ASSERT_EQ(end, 1u);
  EXPECT_EQ(read_literal_string(_allocator, parser), nullptr)
      << "an exhausted stream must not match and must not crash";
  EXPECT_EQ(parser_get_position(parser), end)
      << "an end-of-stream mismatch must not move the cursor";
  delete_parser(&parser);
  // Empty source: zero tokens, peek(0) is NULL from the start.
  parser_t *empty = make_parser("");
  ASSERT_EQ(vec_get_size(parser_get_tokens(empty)), 0u);
  EXPECT_EQ(read_literal_string(_allocator, empty), nullptr);
  EXPECT_EQ(parser_get_position(empty), 0u);
  delete_parser(&empty);
}

/**
 * Verifies the error path for an unknown escape both at the start and
 * in the middle of the body: "\"\q\"" fails on the first element, while
 * in "\"abc\qdef\"" the plain prefix 'abc' scans fine and the failure
 * happens at the body's fourth element — proving the checker keeps
 * scanning past plain characters instead of only inspecting the first
 * one. Both report exactly one diagnostic with the exact message
 * "invalid escape sequence" and consume the bad token (position 0 to
 * 1) as the recovery point.
 */
TEST_F(TestReadLiteralString, ErrorUnknownEscapeReportsDiagnostic) {
  const std::vector<std::string> sources = {"\"\\q\"", "\"abc\\qdef\""};
  for (const std::string &source : sources) {
    parser_t *parser = make_parser(source.c_str());
    ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
        << "the lexer must consume the backslash pair inside the token: "
        << source;
    node_t *node = read_literal_string(_allocator, parser);
    ASSERT_NE(node, nullptr)
        << "error recovery: the string node must be returned despite the "
           "diagnostic: "
        << source;
    EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_STRING) << source;
    EXPECT_TRUE(location_is(node_get_location(node), source.c_str()))
        << "the error node's span must still cover the literal: " << source;
    expect_single_diag(parser, "invalid escape sequence");
    EXPECT_EQ(parser_get_position(parser), 1u)
        << "the bad token must be consumed as the recovery point";
    delete_node(&node);
    delete_parser(&parser);
  }
}

/**
 * Verifies the hex-escape error arm for zero digits: "\"\x\"" (end of
 * body right after 'x') and "\"\x/\"" ('/' is not a hex digit and also
 * exercises the is_hex_digit arms for a character below '0' and below
 * 'A') each lex to one STRING token, but the body holds no hex digit
 * after 'x', so the reader returns NULL, reports exactly one
 * diagnostic with the exact message "missing hex digits", and consumes
 * the bad token (position 0 to 1).
 */
TEST_F(TestReadLiteralString, ErrorHexEscapeMissingDigits) {
  const std::vector<std::string> sources = {"\"\\x\"", "\"\\x/\""};
  for (const std::string &source : sources) {
    parser_t *parser = make_parser(source.c_str());
    ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
        << "the lexer must keep the backslash pair inside one token: "
        << source;
    node_t *node = read_literal_string(_allocator, parser);
    ASSERT_NE(node, nullptr)
        << "error recovery: the string node must be returned despite the "
           "diagnostic: "
        << source;
    EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_STRING) << source;
    EXPECT_TRUE(location_is(node_get_location(node), source.c_str()))
        << "the error node's span must still cover the literal: " << source;
    expect_single_diag(parser, "missing hex digits");
    EXPECT_EQ(parser_get_position(parser), 1u)
        << "the bad token must be consumed as the recovery point";
    delete_node(&node);
    delete_parser(&parser);
  }
}

/**
 * Verifies the hex-escape error arm for more than two digits: the
 * digits after '\x' are consumed greedily, so "\"\x414\"" collects
 * three digits and trips the length limit; the reader returns NULL
 * with exactly one diagnostic "hex escape out of range" and consumes
 * the token.
 */
TEST_F(TestReadLiteralString, ErrorHexEscapeOutOfRange) {
  parser_t *parser = make_parser("\"\\x414\"");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  node_t *node = read_literal_string(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the string node must be returned despite the "
         "diagnostic";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_STRING);
  EXPECT_TRUE(location_is(node_get_location(node), "\"\\x414\""))
      << "the error node's span must still cover the literal";
  expect_single_diag(parser, "hex escape out of range");
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the bad token must be consumed as the recovery point";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the octal-escape error arm for values above 0xFF: both
 * "\"\400\"" (0o400 == 256) and "\"\777\"" (0o777 == 511) accumulate
 * three octal digits into a value exceeding one byte, so the reader
 * returns NULL with exactly one diagnostic "octal escape out of range"
 * and consumes the token. '\777' also exercises the loop exit via the
 * three-digit cap rather than end of body.
 */
TEST_F(TestReadLiteralString, ErrorOctalEscapeOutOfRange) {
  const std::vector<std::string> sources = {"\"\\400\"", "\"\\777\""};
  for (const std::string &source : sources) {
    parser_t *parser = make_parser(source.c_str());
    ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
        << "each octal literal must lex to one STRING token: " << source;
    node_t *node = read_literal_string(_allocator, parser);
    ASSERT_NE(node, nullptr)
        << "error recovery: the string node must be returned despite the "
           "diagnostic: "
        << source;
    EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_STRING) << source;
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
 * Verifies the recovery contract of the error path: in "\"\q\" \"ok\""
 * (STRING, WHITESPACE, STRING) the malformed first literal is consumed
 * (position 0 to 1) with one diagnostic, and after the caller skips
 * the whitespace the following valid literal matches normally — the
 * cursor lands on a well-defined recovery point instead of being stuck
 * on the bad token.
 */
TEST_F(TestReadLiteralString, RecoveryAfterErrorLandsOnNextToken) {
  parser_t *parser = make_parser("\"\\q\" \"ok\"");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u);
  node_t *bad = read_literal_string(_allocator, parser);
  ASSERT_NE(bad, nullptr)
      << "error recovery: the string node must be returned despite the "
         "diagnostic";
  EXPECT_EQ(node_get_type(bad), NODE_TYPE_LITERAL_STRING);
  EXPECT_TRUE(location_is(node_get_location(bad), "\"\\q\""))
      << "the error node's span must still cover the literal";
  expect_single_diag(parser, "invalid escape sequence");
  EXPECT_EQ(parser_get_position(parser), 1u);
  delete_node(&bad);
  parser_next(parser, 1); // Skip the whitespace to the good literal.
  node_t *node = read_literal_string(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the reader must recover and match the next literal";
  EXPECT_TRUE(location_is(node_get_location(node), "\"ok\""));
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 1u)
      << "the recovered match must not add a second diagnostic";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the aborted entry short-circuit: after a rejected push sets
 * the abort flag (exactly one depth diagnostic), read_literal_string
 * returns NULL without matching the STRING token, without moving the
 * cursor, and without adding any diagnostic — the entry probe must bail
 * out before the body validation runs.
 */
TEST_F(TestReadLiteralString, AbortedEntryShortCircuitsWithoutConsuming) {
  parser_t *parser = make_parser("\"hi\"");
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_FALSE(parser_push_stack(parser, loc))  // depth 0: 0 + 1 >= 1
      << "the first push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_literal_string(_allocator, parser), nullptr)
      << "an aborted parser must short-circuit at the string entry";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "the aborted short-circuit must not consume any token";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 1u)
      << "only the guard's own depth diagnostic may exist";
  delete_parser(&parser);
}

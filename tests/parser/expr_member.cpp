// Description: Unit tests for the member access postfix rule
//              (src/parser/expr_member.c): read_expr_member reads only
//              the "." + field part (the host is attached by the
//              upstream postfix loop, so slot 0 must stay NULL), skips
//              whitespace between "." and the field internally, accepts
//              only an IDENTIFIER as the field, and on a missing field
//              reports "missing member name" but still returns the
//              node, rewinding the cursor to just after the "." (the
//              skipped whitespace is handed back to the caller).
// Create: 2026-12-28
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/expr_member.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"
#include <cstdlib>

#include <gtest/gtest.h>

// The counting allocation hooks mirror the TestReadExprValue fixture:
// every block is tracked so TearDown can assert every parser/node/err
// block was released (delete_node + delete_parser leak oracle).
class TestReadExprMember : public ::testing::Test {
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

size_t TestReadExprMember::_live_blocks = 0;

/**
 * Verifies the plain match on ".b" (SYMBOL + IDENTIFIER, no whitespace):
 * read_expr_member returns a NODE_TYPE_EXPR_MEMBER node with slot 0
 * (host) left NULL for the upstream postfix loop and slot 1 holding the
 * field as a LITERAL_IDENTIFIER spanning "b"; the node's span runs from
 * "." to the field's end (".b"), and exactly the two tokens are
 * consumed (position 0 to 2).
 */
TEST_F(TestReadExprMember, DotAndFieldBuildsMemberNode) {
  parser_t *parser = make_parser(".b");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\".b\" must lex to SYMBOL + IDENTIFIER";
  node_t *node = read_expr_member(_allocator, parser);
  ASSERT_NE(node, nullptr) << "'.' at the cursor must match the member rule";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_MEMBER);
  EXPECT_EQ(node_get_child(node, NODE_EXPR_MEMBER_HOST), nullptr)
      << "the host slot must stay NULL: the postfix loop attaches it";
  const node_t *field = node_get_child(node, NODE_EXPR_MEMBER_FIELD);
  ASSERT_NE(field, nullptr) << "the field slot must hold the identifier";
  EXPECT_EQ(node_get_type(field), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(field), "b"))
      << "the field node's span must cover \"b\"";
  EXPECT_EQ(vec_get_size(node_get_children(node)), 2u)
      << "both slots must exist (host hole + field)";
  EXPECT_TRUE(location_is(node_get_location(node), ".b"))
      << "the node's span must run from '.' to the field's end";
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "a match must consume exactly '.' + IDENTIFIER (2 tokens)";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies whitespace between "." and the field is skipped internally:
 * on ". b" (SYMBOL, WHITESPACE, IDENTIFIER) the rule consumes all three
 * tokens and the field still decodes to "b" — "a. b" and "a.b" share
 * the same field.
 */
TEST_F(TestReadExprMember, WhitespaceBeforeFieldIsSkipped) {
  parser_t *parser = make_parser(". b");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\". b\" must lex to SYMBOL, WHITESPACE, IDENTIFIER";
  node_t *node = read_expr_member(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_MEMBER);
  const node_t *field = node_get_child(node, NODE_EXPR_MEMBER_FIELD);
  ASSERT_NE(field, nullptr);
  EXPECT_EQ(node_get_type(field), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(field), "b"))
      << "the internal skip must reach the field across the whitespace";
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "the whitespace between '.' and the field is consumed here";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the no-match on a non-"." SYMBOL: on "+" read_expr_member
 * returns NULL, the cursor stays at slot 0, and nothing is reported.
 */
TEST_F(TestReadExprMember, NoMatchOnOtherSymbolKeepsCursor) {
  parser_t *parser = make_parser("+");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_SYMBOL)
      << "precondition: \"+\" must lex as a SYMBOL token";
  EXPECT_EQ(read_expr_member(_allocator, parser), nullptr)
      << "only \".\" may open the member rule";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "a no-match must not move the cursor";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a no-match is not an error and must not report";
  delete_parser(&parser);
}

/**
 * Verifies the no-match on an IDENTIFIER at the cursor: on "b" the rule
 * returns NULL with the cursor unmoved — the member rule must be
 * entered through its "." prefix only.
 */
TEST_F(TestReadExprMember, NoMatchOnIdentifierKeepsCursor) {
  parser_t *parser = make_parser("b");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  EXPECT_EQ(read_expr_member(_allocator, parser), nullptr);
  EXPECT_EQ(parser_get_position(parser), 0u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the no-match on a NUMERIC at the cursor: on "1234" the rule
 * returns NULL with the cursor unmoved and no diagnostics.
 */
TEST_F(TestReadExprMember, NoMatchOnNumericKeepsCursor) {
  parser_t *parser = make_parser("1234");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  EXPECT_EQ(read_expr_member(_allocator, parser), nullptr);
  EXPECT_EQ(parser_get_position(parser), 0u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the no-match at an exhausted stream: with the cursor clamped
 * to the token count (peek(0) NULL), read_expr_member returns NULL
 * without crashing and the cursor stays at the clamped position.
 */
TEST_F(TestReadExprMember, NoMatchAtEndOfStreamKeepsCursor) {
  parser_t *parser = make_parser("abc");
  parser_next(parser, SIZE_MAX); // Clamp the cursor to the token count.
  const size_t clamped = parser_get_position(parser);
  EXPECT_EQ(parser_peek(parser, 0), nullptr)
      << "precondition: the stream must be exhausted";
  EXPECT_EQ(read_expr_member(_allocator, parser), nullptr)
      << "an exhausted stream must not match";
  EXPECT_EQ(parser_get_position(parser), clamped);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the missing-field recovery on ". 5": the "." is consumed,
 * but the NUMERIC "5" is not a valid field, so the rule reports exactly
 * one "missing member name" diagnostic spanning the "." and still
 * returns the member node with an empty field slot. The error branch
 * rewinds the cursor to just after the "." (position 1 of the SYMBOL,
 * WHITESPACE, NUMERIC stream): the whitespace the rule had skipped is
 * handed back to the caller, so peek(0) is the WHITESPACE token and
 * the offending "5" is left untouched at slot 1.
 */
TEST_F(TestReadExprMember, MissingFieldReportsAndRewindsSkippedWhitespace) {
  parser_t *parser = make_parser(". 5");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\". 5\" must lex to SYMBOL, WHITESPACE, NUMERIC";
  node_t *node = read_expr_member(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the member node must be returned despite the "
         "missing field";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_MEMBER);
  EXPECT_EQ(node_get_child(node, NODE_EXPR_MEMBER_HOST), nullptr);
  EXPECT_EQ(node_get_child(node, NODE_EXPR_MEMBER_FIELD), nullptr)
      << "the field slot must stay empty when the field is missing";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the missing-field diagnostic must be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing member name");
  EXPECT_TRUE(location_is(err_get_location(err), "."))
      << "the diagnostic's span must cover the '.'";
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the error branch rewinds to just after the '.': the skipped "
         "whitespace is handed back to the caller";
  const token_t *rewound = parser_peek(parser, 0);
  ASSERT_NE(rewound, nullptr);
  EXPECT_EQ(token_get_type(rewound), TOKEN_TYPE_WHITESPACE)
      << "peek(0) must be the WHITESPACE the rule had skipped";
  const token_t *offending = parser_peek(parser, 1);
  ASSERT_NE(offending, nullptr);
  EXPECT_EQ(token_get_type(offending), TOKEN_TYPE_NUMERIC)
      << "the offending '5' must be left untouched at slot 1";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the missing-field recovery at the end of the stream: on "a."
 * with the cursor on the "." (position 1 of IDENTIFIER + SYMBOL), the
 * rule consumes the "." and reports "missing member name" spanning it,
 * but still returns the member node with an empty field slot; the
 * cursor lands on the end position (2 == token_count).
 */
TEST_F(TestReadExprMember, MissingFieldAtEndOfStreamStillReturnsNode) {
  parser_t *parser = make_parser("a.");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"a.\" must lex to IDENTIFIER + SYMBOL";
  parser_set_position(parser, 1); // Place the cursor on the '.'.
  node_t *node = read_expr_member(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the member node must be returned at the end of "
         "the stream";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_MEMBER);
  EXPECT_EQ(node_get_child(node, NODE_EXPR_MEMBER_HOST), nullptr);
  EXPECT_EQ(node_get_child(node, NODE_EXPR_MEMBER_FIELD), nullptr);
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing member name");
  EXPECT_TRUE(location_is(err_get_location(err), "."));
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the consumed '.' is the last token: the cursor sits at the end";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the field accepts IDENTIFIER tokens only: on ". i32" the
 * "i32" lexes as a KEYWORD, so the field arm does not match and the
 * rule takes the missing-field branch — one "missing member name"
 * diagnostic, an empty field slot, and the returned node. The error
 * branch rewinds the cursor to just after the "." (position 1): the
 * skipped whitespace is handed back to the caller, so peek(0) is the
 * WHITESPACE token and the KEYWORD is left untouched at slot 1.
 */
TEST_F(TestReadExprMember, KeywordFieldTakesMissingBranch) {
  parser_t *parser = make_parser(". i32");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\". i32\" must lex to SYMBOL, WHITESPACE, KEYWORD";
  node_t *node = read_expr_member(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the node must be returned despite the keyword "
         "field";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_MEMBER);
  EXPECT_EQ(node_get_child(node, NODE_EXPR_MEMBER_FIELD), nullptr)
      << "a KEYWORD must not be accepted as the field";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing member name");
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the error branch rewinds to just after the '.': the skipped "
         "whitespace is handed back to the caller";
  const token_t *rewound = parser_peek(parser, 0);
  ASSERT_NE(rewound, nullptr);
  EXPECT_EQ(token_get_type(rewound), TOKEN_TYPE_WHITESPACE)
      << "peek(0) must be the WHITESPACE the rule had skipped";
  const token_t *offending = parser_peek(parser, 1);
  ASSERT_NE(offending, nullptr);
  EXPECT_EQ(token_get_type(offending), TOKEN_TYPE_KEYWORD)
      << "the 'i32' KEYWORD must be left untouched at slot 1";
  EXPECT_TRUE(location_is(token_get_location(offending), "i32"));
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the aborted entry short-circuit: after a rejected push sets
 * the abort flag, read_expr_member on "." (no field after it) returns
 * NULL — not the usual error-recovery node — without consuming any
 * token and without reporting "missing member name": the entry probe
 * must bail out before the missing-field branch is ever reached.
 */
TEST_F(TestReadExprMember, AbortedEntryShortCircuitsWithoutDiagnostic) {
  parser_t *parser = make_parser(".");
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_FALSE(parser_push_stack(parser, loc))  // depth 0: 0 + 1 >= 1
      << "the first push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_expr_member(_allocator, parser), nullptr)
      << "an aborted parser must short-circuit at the member entry, even "
         "though the '.' rule would otherwise take error recovery";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "the aborted short-circuit must not consume any token";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "no secondary diagnostic may join the guard's own";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "expression nesting is too deep (limit is 1)")
      << "the sole diagnostic must be the depth one, proving no "
         "\"missing member name\" was reported";
  delete_parser(&parser);
}

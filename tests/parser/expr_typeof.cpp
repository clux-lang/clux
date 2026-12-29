// Description: Unit tests for the typeof prefix rule
//              (src/parser/expr_typeof.c): read_expr_typeof matches
//              only a BUILTIN token whose full text is "#typeof" —
//              on match the token is consumed and an EXPR_TYPEOF node
//              with an empty EXPR_TYPEOF_VALUE slot is returned (the
//              operand after it belongs to the caller, the prefix
//              rule, to slot in); anything else (a sibling BUILTIN
//              such as "#alignof", a longer BUILTIN like "#typeof1"
//              that only shares the prefix text, an identifier, the
//              end of the stream) is a no-match returning NULL with
//              the cursor untouched; an aborted parser short-circuits
//              at the entry before any token is consumed.
// Create: 2026-12-29
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/expr_typeof.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"
#include <cstdlib>

#include <gtest/gtest.h>

// The counting allocation hooks mirror the TestReadExprNeg fixture:
// every block is tracked so TearDown can assert every parser/node/err
// block was released (delete_node + delete_parser leak oracle).
class TestReadExprTypeof : public ::testing::Test {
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

size_t TestReadExprTypeof::_live_blocks = 0;

/**
 * Verifies the match-and-consume on "#typeof y" (BUILTIN, WHITESPACE,
 * IDENTIFIER): read_expr_typeof returns a NODE_TYPE_EXPR_TYPEOF node
 * spanning exactly "#typeof" with the EXPR_TYPEOF_VALUE slot present
 * but empty (a NULL hole — the caller slots the operand in), and only
 * the builtin token is consumed (position 1 of the 3-token stream, the
 * whitespace and the 'y' stay for the caller).
 */
TEST_F(TestReadExprTypeof, MatchConsumesOnlyBuiltinToken) {
  parser_t *parser = make_parser("#typeof y");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"#typeof y\" must lex to BUILTIN, WHITESPACE, IDENTIFIER";
  node_t *node = read_expr_typeof(_allocator, parser);
  ASSERT_NE(node, nullptr) << "'#typeof' at the cursor must match";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_TYPEOF);
  EXPECT_TRUE(location_is(node_get_location(node), "#typeof"))
      << "the node's span must cover exactly the '#typeof' token";
  EXPECT_EQ(vec_get_size(node_get_children(node)), 1u)
      << "the EXPR_TYPEOF_VALUE slot must exist (a NULL hole)";
  EXPECT_EQ(node_get_child(node, EXPR_TYPEOF_VALUE), nullptr)
      << "the value slot must stay empty: the operand belongs to the "
         "caller";
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "a match must consume exactly the '#typeof' (1 token)";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the no-match on a sibling BUILTIN: on "#alignof x"
 * (BUILTIN, WHITESPACE, IDENTIFIER) read_expr_typeof returns NULL, the
 * cursor stays at slot 0, and nothing is reported — the typeof rule
 * must not swallow the alignof token (read_expr_alignof owns it).
 */
TEST_F(TestReadExprTypeof, NoMatchOnAlignofBuiltinKeepsCursor) {
  parser_t *parser = make_parser("#alignof x");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"#alignof x\" must lex to BUILTIN, WHITESPACE, IDENTIFIER";
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_BUILTIN)
      << "precondition: \"#alignof\" must lex as a BUILTIN token";
  EXPECT_EQ(read_expr_typeof(_allocator, parser), nullptr)
      << "only '#typeof' may match, never the sibling '#alignof'";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "a no-match must not move the cursor";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a no-match is not an error and must not report";
  delete_parser(&parser);
}

/**
 * Verifies the full-text match discipline on a longer BUILTIN: on
 * "#typeof1" (a single legal BUILTIN token — digits are identifier
 * parts, so the lexer greedily keeps them after the '#')
 * read_expr_typeof returns NULL with the cursor at 0 — location_is
 * compares the whole token text, so a token that merely starts with
 * "#typeof" must not match.
 */
TEST_F(TestReadExprTypeof, NoMatchOnLongerBuiltinPrefixTextKeepsCursor) {
  parser_t *parser = make_parser("#typeof1");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "\"#typeof1\" must lex as one BUILTIN token";
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_BUILTIN)
      << "precondition: the lexer must accept '#typeof1' as a BUILTIN";
  ASSERT_TRUE(location_is(token_get_location(token), "#typeof1"))
      << "precondition: the token's full text must be \"#typeof1\"";
  EXPECT_EQ(read_expr_typeof(_allocator, parser), nullptr)
      << "the '#typeof' match is on full text: '#typeof1' must not "
         "match";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "a no-match must not move the cursor";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the no-match on an IDENTIFIER at the cursor: on "abc" the
 * rule returns NULL with the cursor unmoved — the typeof rule opens
 * only on its "#typeof" builtin token, not on identifiers.
 */
TEST_F(TestReadExprTypeof, NoMatchOnIdentifierKeepsCursor) {
  parser_t *parser = make_parser("abc");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  EXPECT_EQ(read_expr_typeof(_allocator, parser), nullptr);
  EXPECT_EQ(parser_get_position(parser), 0u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the no-match at an exhausted stream: with the cursor clamped
 * to the token count (peek(0) NULL), read_expr_typeof returns NULL
 * without crashing and the cursor stays at the clamped position.
 */
TEST_F(TestReadExprTypeof, NoMatchAtEndOfStreamKeepsCursor) {
  parser_t *parser = make_parser("#typeof");
  parser_next(parser, SIZE_MAX); // Clamp the cursor to the token count.
  const size_t clamped = parser_get_position(parser);
  EXPECT_EQ(parser_peek(parser, 0), nullptr)
      << "precondition: the stream must be exhausted";
  EXPECT_EQ(read_expr_typeof(_allocator, parser), nullptr)
      << "an exhausted stream must not match";
  EXPECT_EQ(parser_get_position(parser), clamped);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the aborted entry short-circuit: after a rejected push sets
 * the abort flag, read_expr_typeof on "#typeof y" (which would
 * otherwise match and consume the builtin) returns NULL without
 * consuming any token and without adding any diagnostic — the entry
 * probe must bail out before the match branch is ever reached.
 */
TEST_F(TestReadExprTypeof, AbortedEntryShortCircuitsWithoutMatching) {
  parser_t *parser = make_parser("#typeof y");
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_FALSE(parser_push_stack(parser, loc))  // depth 0: 0 + 1 >= 1
      << "the first push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_expr_typeof(_allocator, parser), nullptr)
      << "an aborted parser must short-circuit at the entry, even "
         "though '#typeof' would otherwise match";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "the aborted short-circuit must not consume any token";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "no secondary diagnostic may join the guard's own";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "expression nesting is too deep (limit is 1)")
      << "the sole diagnostic must be the depth one";
  delete_parser(&parser);
}

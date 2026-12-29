// Description: Unit tests for the multiplication operator rule
//              (src/parser/expr_mul.c): read_expr_mul matches only a
//              '*' SYMBOL token — on match exactly the '*' token is
//              consumed and a NODE_TYPE_EXPR_MUL node with both
//              operand slots (EXPR_BINARY_LEFT / EXPR_BINARY_RIGHT) present
//              but empty is returned (the operands around the operator
//              belong to the caller, read_expr_binary's precedence
//              loop, to chain in); anything else (another symbol, an
//              identifier, the end of the stream) is a no-match
//              returning NULL with the cursor untouched; an aborted
//              parser short-circuits at the entry before any token is
//              consumed.
// Create: 2026-12-29
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/expr_binary.h"
#include "parser/expr_mul.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"
#include <cstdlib>

#include <gtest/gtest.h>

// The counting allocation hooks mirror the TestReadExprNeg fixture:
// every block is tracked so TearDown can assert every parser/node/err
// block was released (delete_node + delete_parser leak oracle).
class TestReadExprMul : public ::testing::Test {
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

size_t TestReadExprMul::_live_blocks = 0;

/**
 * Verifies the match-and-consume on "*a" (SYMBOL + IDENTIFIER):
 * read_expr_mul returns a NODE_TYPE_EXPR_MUL node spanning exactly
 * "*" with both operand slots present but empty (NULL holes — the
 * precedence loop chains the operands in), and only the '*' token is
 * consumed (position 1 of the 2-token stream, the 'a' stays for the
 * caller).
 */
TEST_F(TestReadExprMul, MatchConsumesOnlyStarToken) {
  parser_t *parser = make_parser("*a");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"*a\" must lex to SYMBOL + IDENTIFIER";
  node_t *node = read_expr_mul(_allocator, parser);
  ASSERT_NE(node, nullptr) << "'*' at the cursor must match the mul rule";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_MUL);
  EXPECT_TRUE(location_is(node_get_location(node), "*"))
      << "the node's span must cover exactly the '*' token";
  EXPECT_EQ(vec_get_size(node_get_children(node)), 2u)
      << "both operand slots must exist (created as NULL holes)";
  EXPECT_EQ(node_get_child(node, EXPR_BINARY_LEFT), nullptr)
      << "the left slot must stay empty: the operand belongs to the "
         "caller's fold";
  EXPECT_EQ(node_get_child(node, EXPR_BINARY_RIGHT), nullptr)
      << "the right slot must stay empty: the operand belongs to the "
         "caller's fold";
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "a match must consume exactly the '*' (1 token)";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the no-match on a non-"*" SYMBOL: on "+a" (SYMBOL +
 * IDENTIFIER, plus, not star) read_expr_mul returns NULL, the cursor
 * stays at slot 0, and nothing is reported — match is on the exact
 * "*" text, not on any symbol.
 */
TEST_F(TestReadExprMul, NoMatchOnPlusSymbolKeepsCursor) {
  parser_t *parser = make_parser("+a");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"+a\" must lex to SYMBOL + IDENTIFIER";
  EXPECT_EQ(read_expr_mul(_allocator, parser), nullptr)
      << "only '*' may match the mul rule";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "a no-match must not move the cursor";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a no-match is not an error and must not report";
  delete_parser(&parser);
}

/**
 * Verifies the no-match on another operator SYMBOL: on "/" (a single
 * SYMBOL token) read_expr_mul returns NULL with the cursor unmoved
 * and no diagnostics — sibling operators never satisfy the rule.
 */
TEST_F(TestReadExprMul, NoMatchOnSlashSymbolKeepsCursor) {
  parser_t *parser = make_parser("/");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_SYMBOL)
      << "precondition: \"/\" must lex as a SYMBOL token";
  EXPECT_EQ(read_expr_mul(_allocator, parser), nullptr);
  EXPECT_EQ(parser_get_position(parser), 0u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the no-match on an IDENTIFIER at the cursor: on "abc" the
 * rule returns NULL with the cursor unmoved — the mul rule opens only
 * on its "*" operator token.
 */
TEST_F(TestReadExprMul, NoMatchOnIdentifierKeepsCursor) {
  parser_t *parser = make_parser("abc");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  EXPECT_EQ(read_expr_mul(_allocator, parser), nullptr);
  EXPECT_EQ(parser_get_position(parser), 0u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the no-match at an exhausted stream: with the cursor
 * clamped to the token count (peek(0) NULL), read_expr_mul returns
 * NULL without crashing and the cursor stays at the clamped position.
 */
TEST_F(TestReadExprMul, NoMatchAtEndOfStreamKeepsCursor) {
  parser_t *parser = make_parser("*");
  parser_next(parser, SIZE_MAX); // Clamp the cursor to the token count.
  const size_t clamped = parser_get_position(parser);
  EXPECT_EQ(parser_peek(parser, 0), nullptr)
      << "precondition: the stream must be exhausted";
  EXPECT_EQ(read_expr_mul(_allocator, parser), nullptr)
      << "an exhausted stream must not match";
  EXPECT_EQ(parser_get_position(parser), clamped);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the aborted entry short-circuit: after a rejected push sets
 * the abort flag, read_expr_mul on "*a" (which would otherwise match
 * and consume the '*') returns NULL without consuming any token and
 * without adding any diagnostic — the entry probe must bail out
 * before the match branch is ever reached.
 */
TEST_F(TestReadExprMul, AbortedEntryShortCircuitsWithoutMatching) {
  parser_t *parser = make_parser("*a");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u);
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_FALSE(parser_push_stack(parser, loc))  // depth 0: 0 + 1 >= 1
      << "the first push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_expr_mul(_allocator, parser), nullptr)
      << "an aborted parser must short-circuit at the mul entry, even "
         "though '*' would otherwise match";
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

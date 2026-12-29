// Description: Unit tests for the alignof prefix rule
//              (src/parser/expr_alignof.c): read_expr_alignof matches
//              only a BUILTIN token whose full text is "#alignof" —
//              on match the token is consumed and an EXPR_ALIGNOF node
//              with an empty EXPR_ALIGNOF_VALUE slot is returned (the
//              operand after it belongs to the caller, the prefix
//              rule, to slot in); anything else (a sibling BUILTIN
//              such as "#sizeof", a longer BUILTIN like "#alignof_x"
//              that only shares the prefix text, an identifier, the
//              end of the stream) is a no-match returning NULL with
//              the cursor untouched; an aborted parser short-circuits
//              at the entry before any token is consumed.
// Create: 2026-12-29
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/expr_alignof.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"
#include <cstdlib>

#include <gtest/gtest.h>

// The counting allocation hooks mirror the TestReadExprNeg fixture:
// every block is tracked so TearDown can assert every parser/node/err
// block was released (delete_node + delete_parser leak oracle).
class TestReadExprAlignof : public ::testing::Test {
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

size_t TestReadExprAlignof::_live_blocks = 0;

/**
 * Verifies the match-and-consume on "#alignof x" (BUILTIN, WHITESPACE,
 * IDENTIFIER): read_expr_alignof returns a NODE_TYPE_EXPR_ALIGNOF node
 * spanning exactly "#alignof" with the EXPR_ALIGNOF_VALUE slot present
 * but empty (a NULL hole — the caller slots the operand in), and only
 * the builtin token is consumed (position 1 of the 3-token stream, the
 * whitespace and the 'x' stay for the caller).
 */
TEST_F(TestReadExprAlignof, MatchConsumesOnlyBuiltinToken) {
  parser_t *parser = make_parser("#alignof x");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"#alignof x\" must lex to BUILTIN, WHITESPACE, IDENTIFIER";
  node_t *node = read_expr_alignof(_allocator, parser);
  ASSERT_NE(node, nullptr) << "'#alignof' at the cursor must match";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_ALIGNOF);
  EXPECT_TRUE(location_is(node_get_location(node), "#alignof"))
      << "the node's span must cover exactly the '#alignof' token";
  EXPECT_EQ(vec_get_size(node_get_children(node)), 1u)
      << "the EXPR_ALIGNOF_VALUE slot must exist (a NULL hole)";
  EXPECT_EQ(node_get_child(node, EXPR_ALIGNOF_VALUE), nullptr)
      << "the value slot must stay empty: the operand belongs to the "
         "caller";
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "a match must consume exactly the '#alignof' (1 token)";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the no-match on a sibling BUILTIN: on "#sizeof 5"
 * (BUILTIN, WHITESPACE, NUMERIC) read_expr_alignof returns NULL, the
 * cursor stays at slot 0, and nothing is reported — the alignof rule
 * must not swallow the sizeof token (read_expr_sizeof owns it).
 */
TEST_F(TestReadExprAlignof, NoMatchOnSizeofBuiltinKeepsCursor) {
  parser_t *parser = make_parser("#sizeof 5");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"#sizeof 5\" must lex to BUILTIN, WHITESPACE, NUMERIC";
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_BUILTIN)
      << "precondition: \"#sizeof\" must lex as a BUILTIN token";
  EXPECT_EQ(read_expr_alignof(_allocator, parser), nullptr)
      << "only '#alignof' may match, never the sibling '#sizeof'";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "a no-match must not move the cursor";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a no-match is not an error and must not report";
  delete_parser(&parser);
}

/**
 * Verifies the full-text match discipline on a longer BUILTIN: on
 * "#alignof_x" (a single legal BUILTIN token — the lexer greedily
 * takes identifier characters after the '#') read_expr_alignof
 * returns NULL with the cursor at 0 — location_is compares the whole
 * token text, so a token that merely starts with "#alignof" must not
 * match.
 */
TEST_F(TestReadExprAlignof, NoMatchOnLongerBuiltinPrefixTextKeepsCursor) {
  parser_t *parser = make_parser("#alignof_x");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "\"#alignof_x\" must lex as one BUILTIN token";
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_BUILTIN)
      << "precondition: the lexer must accept '#alignof_x' as a "
         "BUILTIN";
  ASSERT_TRUE(location_is(token_get_location(token), "#alignof_x"))
      << "precondition: the token's full text must be \"#alignof_x\"";
  EXPECT_EQ(read_expr_alignof(_allocator, parser), nullptr)
      << "the '#alignof' match is on full text: '#alignof_x' must not "
         "match";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "a no-match must not move the cursor";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the no-match on an IDENTIFIER at the cursor: on "abc" the
 * rule returns NULL with the cursor unmoved — the alignof rule opens
 * only on its "#alignof" builtin token, not on identifiers.
 */
TEST_F(TestReadExprAlignof, NoMatchOnIdentifierKeepsCursor) {
  parser_t *parser = make_parser("abc");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  EXPECT_EQ(read_expr_alignof(_allocator, parser), nullptr);
  EXPECT_EQ(parser_get_position(parser), 0u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the no-match at an exhausted stream: with the cursor clamped
 * to the token count (peek(0) NULL), read_expr_alignof returns NULL
 * without crashing and the cursor stays at the clamped position.
 */
TEST_F(TestReadExprAlignof, NoMatchAtEndOfStreamKeepsCursor) {
  parser_t *parser = make_parser("#alignof");
  parser_next(parser, SIZE_MAX); // Clamp the cursor to the token count.
  const size_t clamped = parser_get_position(parser);
  EXPECT_EQ(parser_peek(parser, 0), nullptr)
      << "precondition: the stream must be exhausted";
  EXPECT_EQ(read_expr_alignof(_allocator, parser), nullptr)
      << "an exhausted stream must not match";
  EXPECT_EQ(parser_get_position(parser), clamped);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the aborted entry short-circuit: after a rejected push sets
 * the abort flag, read_expr_alignof on "#alignof x" (which would
 * otherwise match and consume the builtin) returns NULL without
 * consuming any token and without adding any diagnostic — the entry
 * probe must bail out before the match branch is ever reached.
 */
TEST_F(TestReadExprAlignof, AbortedEntryShortCircuitsWithoutMatching) {
  parser_t *parser = make_parser("#alignof x");
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_FALSE(parser_push_stack(parser, loc))  // depth 0: 0 + 1 >= 1
      << "the first push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_expr_alignof(_allocator, parser), nullptr)
      << "an aborted parser must short-circuit at the entry, even "
         "though '#alignof' would otherwise match";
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

// Description: Unit tests for the skeleton literal dispatcher
//              (src/parser/literal.c): each literal token kind is
//              dispatched to its own rule reader (char, string, bool,
//              numeric, then identifier as the catch-all — including
//              the builtin type keywords), a no-match token (non-type
//              keyword, symbol, exhausted stream) returns NULL with
//              the cursor untouched, and a reader's error state (it
//              reported a diagnostic and consumed the bad token)
//              hands the dispatcher an error node that is returned
//              like any other match — parsing continues so later
//              errors surface too.
// Create: 2026-12-28
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/literal.h"
#include "parser/node.h"
#include "parser/parser.h"
#include <cstdlib>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// The counting allocation hooks live inside the fixture below: every
// block is tracked so TearDown can assert every parser/node/err block
// was released (delete_node + delete_parser leak oracle).
class TestReadLiteral : public ::testing::Test {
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

size_t TestReadLiteral::_live_blocks = 0;

/**
 * Verifies the dispatch for a character literal: on "'a'" (a single
 * CHARACTER token) the dispatcher returns the char reader's
 * NODE_TYPE_LITERAL_CHAR node spanning exactly "'a'", consumes exactly
 * one token (position 0 to 1), and reports no diagnostics.
 */
TEST_F(TestReadLiteral, DispatchCharLiteralReturnsCharNode) {
  parser_t *parser = make_parser("'a'");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "\"'a'\" must lex to a single CHARACTER token";
  node_t *node = read_literal(_allocator, parser);
  ASSERT_NE(node, nullptr) << "a CHARACTER at the cursor must dispatch";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_CHAR);
  EXPECT_TRUE(location_is(node_get_location(node), "'a'"))
      << "the node's span must cover \"'a'\"";
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "a char match must consume exactly one token";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the dispatch for a string literal: on "\"abc\"" (a single
 * STRING token) the dispatcher returns the string reader's
 * NODE_TYPE_LITERAL_STRING node spanning the quoted text, consumes
 * exactly one token, and reports no diagnostics.
 */
TEST_F(TestReadLiteral, DispatchStringLiteralReturnsStringNode) {
  parser_t *parser = make_parser("\"abc\"");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "\"\\\"abc\\\"\" must lex to a single STRING token";
  node_t *node = read_literal(_allocator, parser);
  ASSERT_NE(node, nullptr) << "a STRING at the cursor must dispatch";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_STRING);
  EXPECT_TRUE(location_is(node_get_location(node), "\"abc\""));
  EXPECT_EQ(parser_get_position(parser), 1u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the dispatch for both boolean literals: on "true" and
 * "false" (a single KEYWORD token each) the dispatcher returns the
 * bool reader's NODE_TYPE_LITERAL_BOOL node spanning the keyword,
 * consumes exactly one token, and reports no diagnostics.
 */
TEST_F(TestReadLiteral, DispatchBoolLiteralsReturnBoolNode) {
  const std::vector<std::string> sources = {"true", "false"};
  for (const std::string &source : sources) {
    parser_t *parser = make_parser(source.c_str());
    ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
        << "each bool keyword must lex to one KEYWORD token: " << source;
    node_t *node = read_literal(_allocator, parser);
    ASSERT_NE(node, nullptr) << "a bool keyword must dispatch: " << source;
    EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_BOOL) << source;
    EXPECT_TRUE(location_is(node_get_location(node), source.c_str()))
        << "the node's span must cover " << source;
    EXPECT_EQ(parser_get_position(parser), 1u) << source;
    EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u) << source;
    delete_node(&node);
    delete_parser(&parser);
  }
}

/**
 * Verifies the dispatch for a plain integer: on "1234" (a single
 * NUMERIC token) the dispatcher returns the numeric reader's
 * NODE_TYPE_LITERAL_NUMERIC node and consumes exactly one token
 * (position 0 to 1).
 */
TEST_F(TestReadLiteral, DispatchNumericReturnsNumericNode) {
  parser_t *parser = make_parser("1234");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  node_t *node = read_literal(_allocator, parser);
  ASSERT_NE(node, nullptr) << "a NUMERIC at the cursor must dispatch";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "a value-only numeric must consume exactly one token";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the dispatch for a numeric with a float suffix: on "1.5f32"
 * (a glued NUMERIC + KEYWORD pair) the dispatcher returns the numeric
 * reader's NODE_TYPE_LITERAL_NUMERIC node and consumes both tokens
 * (position 0 to 2).
 */
TEST_F(TestReadLiteral, DispatchNumericWithPostfixConsumesTwoTokens) {
  parser_t *parser = make_parser("1.5f32");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"1.5f32\" must lex to NUMERIC + KEYWORD";
  node_t *node = read_literal(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "a float value + float suffix must dispatch to the numeric rule";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "value + postfix must consume both tokens";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the dispatch for a plain identifier: on "abc" (a single
 * IDENTIFIER token) the dispatcher falls through the literal rules to
 * the identifier catch-all and returns a NODE_TYPE_LITERAL_IDENTIFIER
 * node, consuming exactly one token.
 */
TEST_F(TestReadLiteral, DispatchIdentifierReturnsIdentifierNode) {
  parser_t *parser = make_parser("abc");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  node_t *node = read_literal(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "an IDENTIFIER must be caught by the catch-all rule";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(node), "abc"));
  EXPECT_EQ(parser_get_position(parser), 1u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the dispatch for a builtin type keyword: on "i32" (a KEYWORD
 * token naming a builtin type) no earlier literal rule matches, and the
 * identifier catch-all accepts it, returning a
 * NODE_TYPE_LITERAL_IDENTIFIER node spanning "i32" and consuming
 * exactly one token.
 */
TEST_F(TestReadLiteral, DispatchBuiltinTypeKeywordGoesToIdentifier) {
  parser_t *parser = make_parser("i32");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "\"i32\" must lex to a single KEYWORD token";
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_KEYWORD)
      << "precondition: a builtin type name lexes as a KEYWORD";
  node_t *node = read_literal(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "a builtin type keyword must be caught by the identifier rule";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(node), "i32"))
      << "the node's span must cover \"i32\"";
  EXPECT_EQ(parser_get_position(parser), 1u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the no-match path for a non-type KEYWORD: on "var" none of
 * the five rules match (bool is not true/false, identifier rejects
 * non-type keywords), so the dispatcher returns NULL, the cursor stays
 * at slot 0, and nothing is reported.
 */
TEST_F(TestReadLiteral, NoMatchOnNonTypeKeywordKeepsCursor) {
  parser_t *parser = make_parser("var");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  EXPECT_EQ(read_literal(_allocator, parser), nullptr)
      << "a non-type keyword must not match any literal rule";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "a full no-match must not move the cursor";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a no-match is not an error and must not report";
  delete_parser(&parser);
}

/**
 * Verifies the no-match path for a SYMBOL: on "+" (a single SYMBOL
 * token) the dispatcher returns NULL with the cursor still at slot 0
 * and no diagnostics.
 */
TEST_F(TestReadLiteral, NoMatchOnSymbolKeepsCursor) {
  parser_t *parser = make_parser("+");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_SYMBOL)
      << "precondition: \"+\" must lex as a SYMBOL token";
  EXPECT_EQ(read_literal(_allocator, parser), nullptr)
      << "a SYMBOL must not match any literal rule";
  EXPECT_EQ(parser_get_position(parser), 0u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the no-match path at an exhausted stream: with the cursor
 * clamped to the token count (peek(0) NULL), the dispatcher returns
 * NULL without crashing and the cursor stays at the clamped position.
 */
TEST_F(TestReadLiteral, NoMatchAtEndOfStreamKeepsCursor) {
  parser_t *parser = make_parser("abc");
  parser_next(parser, SIZE_MAX); // Clamp the cursor to the token count.
  const size_t clamped = parser_get_position(parser);
  EXPECT_EQ(parser_peek(parser, 0), nullptr)
      << "precondition: the stream must be exhausted";
  EXPECT_EQ(read_literal(_allocator, parser), nullptr)
      << "an exhausted stream must not match";
  EXPECT_EQ(parser_get_position(parser), clamped)
      << "an end-of-stream no-match must not move the cursor";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the dispatcher's error-recovery path on "1.5i32": the
 * numeric rule consumes both tokens (position 0 to 2), reports "float
 * literal with integer suffix", and returns its NUMERIC node anyway —
 * with slot 1 holding the erroneous "i32" as a
 * NODE_TYPE_LITERAL_NUMERIC_POSTFIX child and the combined span
 * covering "1.5i32". The dispatcher returns that error node like any
 * other match instead of bubbling up NULL.
 */
TEST_F(TestReadLiteral, ErrorRecoveryReturnsNumericNodeWithErroneousPostfix) {
  parser_t *parser = make_parser("1.5i32");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"1.5i32\" must lex to NUMERIC + KEYWORD";
  node_t *node = read_literal(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the numeric node must be returned despite the "
         "diagnostic";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_TRUE(location_is(node_get_location(node), "1.5i32"))
      << "the combined span must run from the value's begin to the "
         "erroneous suffix's end";
  const node_t *postfix = node_get_child(node, 1);
  ASSERT_NE(postfix, nullptr)
      << "slot 1 must hold the erroneous postfix child";
  EXPECT_EQ(node_get_type(postfix), NODE_TYPE_LITERAL_NUMERIC_POSTFIX);
  EXPECT_TRUE(location_is(node_get_location(postfix), "i32"))
      << "the erroneous postfix child must span the \"i32\" keyword";
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the failing numeric rule's consumption (2 tokens) must be "
         "preserved";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the numeric rule's diagnostic must be present";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "float literal with integer suffix");
  EXPECT_EQ(parser_peek(parser, 0), nullptr)
      << "both tokens are consumed, so the cursor sits at the stream's end";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies that a recovered error node never falls through onto the
 * advanced cursor: on "1.5i32 abc" (NUMERIC, KEYWORD, WHITESPACE,
 * IDENTIFIER) the numeric rule consumes the first two tokens, reports
 * "float literal with integer suffix", and returns its NUMERIC node —
 * the identifier catch-all must never be retried on the remaining
 * "abc" token and produce a second node. The cursor stays at 2,
 * exactly one diagnostic is reported, and "abc" is left unconsumed in
 * the stream.
 */
TEST_F(TestReadLiteral, ErrorRecoveryLeavesIdentifierUnconsumed) {
  parser_t *parser = make_parser("1.5i32 abc");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 4u)
      << "\"1.5i32 abc\" must lex to NUMERIC + KEYWORD + WHITESPACE + "
         "IDENTIFIER";
  node_t *node = read_literal(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the numeric error node must be handed up, not "
         "replaced by a later reader's match";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the cursor must stop where the recovered reader advanced it, "
         "never reaching \"abc\"";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "only the numeric rule's diagnostic may be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "float literal with integer suffix");
  const token_t *next = parser_peek(parser, 0);
  ASSERT_NE(next, nullptr)
      << "the stream after the error must not be exhausted";
  EXPECT_EQ(token_get_type(next), TOKEN_TYPE_WHITESPACE)
      << "the token at the cursor must still be the whitespace before "
         "\"abc\"";
  const token_t *abc = parser_peek(parser, 1);
  ASSERT_NE(abc, nullptr)
      << "\"abc\" must still sit unconsumed in the stream";
  EXPECT_EQ(token_get_type(abc), TOKEN_TYPE_IDENTIFIER);
  EXPECT_TRUE(location_is(token_get_location(abc), "abc"))
      << "the untouched token must be the identifier \"abc\" itself";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the aborted entry short-circuit: after a rejected push sets
 * the abort flag, read_literal returns NULL without dispatching to any
 * per-kind reader, without moving the cursor, and without adding any
 * diagnostic beyond the guard's own — the entry probe must bail out
 * before the dispatch loop runs.
 */
TEST_F(TestReadLiteral, AbortedEntryShortCircuitsDispatcher) {
  parser_t *parser = make_parser("1");
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_FALSE(parser_push_stack(parser, loc))  // depth 0: 0 + 1 >= 1
      << "the first push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_literal(_allocator, parser), nullptr)
      << "an aborted parser must short-circuit at the read_literal entry";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "the aborted short-circuit must not consume any token";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "only the guard's own depth diagnostic may exist";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "expression nesting is too deep (limit is 1)");
  delete_parser(&parser);
}

/**
 * Verifies the dispatch loop's own call-edge guard: with max_depth 1
 * the very first dispatched reader (the char reader) never runs — its
 * call-edge push is rejected at depth 0 (0 + 1 >= 1) — so read_literal
 * returns NULL from inside the loop (not from the entry probe), the
 * cursor stays at 0, the abort flag is set, and exactly one depth
 * diagnostic is reported. This pins that every dispatch round pushes
 * the whole-tree depth guard, so max_depth counts read-call edges of
 * the entire tree, not just recursion cycles.
 */
TEST_F(TestReadLiteral, CharEdgePushAtDepthLimitAbortsDispatchLoop) {
  parser_t *parser = make_parser("true");
  parser_set_max_depth(parser, 1);
  EXPECT_EQ(read_literal(_allocator, parser), nullptr)
      << "the first dispatch round's call-edge push (0 + 1 >= 1) must "
         "abort the loop before the char reader runs";
  EXPECT_TRUE(parser_is_aborted(parser))
      << "the rejected call-edge push must set the abort flag";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "the aborted dispatch must not consume any token";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "only the guard's own depth diagnostic may exist";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "expression nesting is too deep (limit is 1)");
  delete_parser(&parser);
}

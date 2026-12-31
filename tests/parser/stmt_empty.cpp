// Description: Unit tests for the empty statement rule
//              (src/parser/stmt_empty.c): read_stmt_empty reads the
//              single-token no-op statement ";" — a lone semicolon is
//              a full statement. Slot layout under test:
//              NODE_TYPE_STMT_EMPTY has no children. Contract: a
//              no-match (any lookahead other than the ";" symbol,
//              including end of stream) returns NULL with the cursor
//              untouched; a match consumes ";" and returns the node
//              whose span is exactly the ";" token. There is no error
//              recovery (the rule consumes nothing until it matches),
//              and the depth abort is moot — the rule reads no
//              children via READ_NODE, so it hangs no guarded edge of
//              its own; only the entry short-circuit (an already
//              aborted parser returns NULL) applies. The counting
//              allocator asserts every parser/node/err block is
//              released (delete_node + delete_parser leak oracle).
// Create: 2026-12-31
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/stmt_empty.h"
#include "parser/token.h"
#include <cstdlib>

#include <gtest/gtest.h>

// The counting allocation hooks mirror the TestReadPointer fixture:
// every block is tracked so TearDown can assert every parser/node/err
// block was released (delete_node + delete_parser leak oracle).
class TestReadStmtEmpty : public ::testing::Test {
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

size_t TestReadStmtEmpty::_live_blocks = 0;

/**
 * Verifies the canonical empty statement: on ";" (a single SYMBOL
 * token) read_stmt_empty returns a NODE_TYPE_STMT_EMPTY node with no
 * child slot at all (children size 0), whose span is exactly the ";"
 * token, with the semicolon consumed and nothing reported.
 */
TEST_F(TestReadStmtEmpty, CanonicalEmptyStmtSpansSemicolonExactly) {
  parser_t *parser = make_parser(";");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "\";\" must lex to a single SYMBOL";
  node_t *node = read_stmt_empty(_allocator, parser);
  ASSERT_NE(node, nullptr) << "the ';' at the cursor must match";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_STMT_EMPTY);
  EXPECT_EQ(vec_get_size(node_get_children(node)), 0u)
      << "the empty statement holds no child slot at all";
  EXPECT_EQ(node_get_child(node, 0), nullptr)
      << "slot 0 must not exist on a childless node";
  EXPECT_TRUE(location_is(node_get_location(node), ";"))
      << "the span must be exactly the ';' token";
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the semicolon must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a clean match must not report";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the no-match on a non-";" lookahead: on "a" (an
 * identifier no empty statement starts with) read_stmt_empty returns
 * NULL, the cursor stays at slot 0, and nothing is reported — a
 * no-match is a trial answer, not an error.
 */
TEST_F(TestReadStmtEmpty, NoMatchOnNonSemicolonKeepsCursor) {
  parser_t *parser = make_parser("a");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  EXPECT_EQ(read_stmt_empty(_allocator, parser), nullptr)
      << "only ';' may open the empty statement rule";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "a no-match must not move the cursor";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a no-match is not an error and must not report";
  delete_parser(&parser);
}

/**
 * Verifies the no-match at an exhausted stream: with the cursor
 * clamped to the token count (peek(0) NULL), read_stmt_empty returns
 * NULL without crashing and the cursor stays at the clamped position —
 * the semicolon check must refuse before anything is dereferenced.
 */
TEST_F(TestReadStmtEmpty, NoMatchAtEndOfStreamKeepsCursor) {
  parser_t *parser = make_parser(";");
  parser_next(parser, SIZE_MAX); // Clamp the cursor to the token count.
  const size_t clamped = parser_get_position(parser);
  EXPECT_EQ(parser_peek(parser, 0), nullptr)
      << "precondition: the stream must be exhausted";
  EXPECT_EQ(read_stmt_empty(_allocator, parser), nullptr)
      << "an exhausted stream must not match";
  EXPECT_EQ(parser_get_position(parser), clamped);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the aborted entry short-circuit: after a rejected push sets
 * the abort flag, read_stmt_empty on ";" (a source that would
 * otherwise match) returns NULL without consuming any token and
 * without reporting anything — the entry probe must bail out before
 * the semicolon branch is ever reached, and the sole diagnostic stays
 * the depth guard's own.
 */
TEST_F(TestReadStmtEmpty, AbortedEntryShortCircuitsWithoutConsuming) {
  parser_t *parser = make_parser(";");
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_FALSE(parser_push_stack(parser, loc)) // depth 0: 0 + 1 >= 1
      << "the first push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_stmt_empty(_allocator, parser), nullptr)
      << "an aborted parser must short-circuit at the rule entry, even "
         "though the ';' would otherwise match";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "the aborted short-circuit must not consume any token";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "no secondary diagnostic may join the guard's own";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "expression nesting is too deep (limit is 1)");
  delete_parser(&parser);
}

/**
 * Verifies the depth-abort contract's "moot" clause: the rule reads
 * no children (no READ_NODE call edge), so at max_depth 1 — where any
 * guarded edge would be rejected — read_stmt_empty on ";" still
 * matches and consumes the semicolon. The parser stays non-aborted;
 * only the dispatcher's wrapper (READ_NODE(read_stmt_empty) in
 * read_stmt) hangs a guarded edge above this rule.
 */
TEST_F(TestReadStmtEmpty, MatchesWithoutGuardedEdgeAtMaxDepthOne) {
  parser_t *parser = make_parser(";");
  parser_set_max_depth(parser, 1);
  node_t *node = read_stmt_empty(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the pushless rule must not be affected by the depth guard";
  EXPECT_FALSE(parser_is_aborted(parser));
  EXPECT_EQ(node_get_type(node), NODE_TYPE_STMT_EMPTY);
  EXPECT_EQ(parser_get_position(parser), 1u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

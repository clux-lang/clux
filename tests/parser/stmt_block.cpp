// Description: Unit tests for the block statement rule
//              (src/parser/stmt_block.c): read_stmt_block reads
//              "{" stmts "}" — the scoping unit of the statement
//              layer. Slot layout under test: STMT_BLOCK_ITEM0 + i =
//              i (the i-th body item, a full read_stmt product, in
//              source order; "{}" leaves the list empty). The span
//              runs from "{" to "}", and empty bodies consume both
//              braces in one step. Error recovery: when a body
//              read_stmt yields nothing (a token no statement starts
//              with, or end of stream) the rule reports one
//              "missing '}'", rewinds to just after the last
//              completed item (or the "{" for an empty prefix), keeps
//              the items gathered so far and still returns the node —
//              the "{" already consumed guarantees progress; the
//              offending lookahead stays visible to the caller. A
//              body item that recovers internally (an expression
//              statement missing its ";") is kept as an item and the
//              loop continues to its "}". The stmt_block -> read_stmt
//              -> stmt_block recursion rides the depth guard one C
//              frame per level through READ_NODE_KEEP: a depth abort
//              bubbles up as NULL without a mid-state diagnostic, and
//              the partially built block (with every item) is
//              released by the keep-guards (leak oracle). The
//              counting allocator asserts every parser/node/err block
//              is released.
// Create: 2026-12-31
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/stmt_block.h"
#include "parser/token.h"
#include <cstdlib>
#include <string>

#include <gtest/gtest.h>

// The counting allocation hooks mirror the TestReadStmt fixture:
// every block is tracked so TearDown can assert every parser/node/err
// block was released (delete_node + delete_parser leak oracle).
class TestReadStmtBlock : public ::testing::Test {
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

  // Finds the minimal max_depth at which read_stmt_block parses @p
  // src into a node (non-NULL on a non-aborted parser), scanning
  // budgets upward. Every scan iteration releases its parser and
  // node, so against the counting allocator this helper doubles as a
  // leak probe for every rejected budget below the minimum.
  size_t minimal_block_depth(const char *src) {
    for (size_t depth = 1; depth <= 128u; depth++) {
      parser_t *parser = create_parser(_allocator, "test.clx", src);
      parser_set_max_depth(parser, depth);
      node_t *node = read_stmt_block(_allocator, parser);
      const bool ok = node != nullptr && !parser_is_aborted(parser);
      delete_node(&node);
      delete_parser(&parser);
      if (ok) {
        return depth;
      }
    }
    return 0u;
  }
};

size_t TestReadStmtBlock::_live_blocks = 0;

/**
 * Verifies the empty body: on "{}" the rule consumes both braces in
 * one step (the "}" check right after the "{" succeeds without ever
 * entering the item loop), so the node holds zero item slots, the
 * span covers exactly "{}", both tokens are consumed, and nothing is
 * reported.
 */
TEST_F(TestReadStmtBlock, EmptyBodyConsumesBothBracesZeroItems) {
  parser_t *parser = make_parser("{}");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"{}\" must lex to SYMBOL, SYMBOL";
  node_t *node = read_stmt_block(_allocator, parser);
  ASSERT_NE(node, nullptr) << "the '{' at the cursor must match";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_STMT_BLOCK);
  EXPECT_EQ(vec_get_size(node_get_children(node)), 0u)
      << "an empty body must leave no item slot";
  EXPECT_EQ(node_get_child(node, STMT_BLOCK_ITEM0), nullptr);
  EXPECT_TRUE(location_is(node_get_location(node), "{}"))
      << "the span must run from the '{' to the '}'";
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "both braces must be consumed in the one step";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the single-item body: on "{ a; }" the loop reads one full
 * read_stmt product — the expression statement "a;" — attaches it in
 * slot STMT_BLOCK_ITEM0 (slot 0) as a NODE_TYPE_STMT_EXPR whose own
 * span is "a;", leaves no slot 1, spans the whole "{ a; }" from the
 * "{" to the "}", and consumes every token with nothing reported.
 */
TEST_F(TestReadStmtBlock, SingleExprItemInSlotZero) {
  parser_t *parser = make_parser("{ a; }");
  node_t *node = read_stmt_block(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_STMT_BLOCK);
  const node_t *item = node_get_child(node, STMT_BLOCK_ITEM0);
  ASSERT_NE(item, nullptr) << "the one body statement must be attached";
  EXPECT_EQ(node_get_type(item), NODE_TYPE_STMT_EXPR)
      << "each item must be a full read_stmt product";
  EXPECT_TRUE(location_is(node_get_location(item), "a;"));
  const node_t *expr = node_get_child(item, 0);
  ASSERT_NE(expr, nullptr);
  EXPECT_EQ(node_get_type(expr), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(expr), "a"));
  EXPECT_EQ(node_get_child(node, STMT_BLOCK_ITEM0 + 1), nullptr)
      << "a one-item body must have no second item slot";
  EXPECT_EQ(vec_get_size(node_get_children(node)), 1u);
  EXPECT_TRUE(location_is(node_get_location(node), "{ a; }"));
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the whole block including the '}' must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the multi-item body with newline formatting: on
 * "{\n  a;\n  ;\n  b;\n}" the items attach in source order in slots
 * STMT_BLOCK_ITEM0 + i — an expression statement "a;", an empty
 * statement ";", another expression statement "b;" — each a full
 * statement node with its own span, the item count stays exactly
 * three, the span covers the whole newline-bearing text, and the
 * whole input is consumed with no diagnostics.
 */
TEST_F(TestReadStmtBlock, ItemsInSourceOrderWithNewlines) {
  parser_t *parser = make_parser("{\n  a;\n  ;\n  b;\n}");
  node_t *node = read_stmt_block(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_STMT_BLOCK);
  const node_type_t item_types[3] = {NODE_TYPE_STMT_EXPR,
                                     NODE_TYPE_STMT_EMPTY,
                                     NODE_TYPE_STMT_EXPR};
  const char *item_spans[3] = {"a;", ";", "b;"};
  for (size_t idx = 0; idx < 3u; idx++) {
    const node_t *item = node_get_child(node, STMT_BLOCK_ITEM0 + idx);
    ASSERT_NE(item, nullptr) << "item " << idx << " must be attached";
    EXPECT_EQ(node_get_type(item), item_types[idx])
        << "item " << idx << " must keep its statement kind";
    EXPECT_TRUE(location_is(node_get_location(item), item_spans[idx]))
        << "item " << idx << " must keep its own span";
  }
  EXPECT_EQ(vec_get_size(node_get_children(node)), 3u)
      << "the body must hold exactly the three item slots";
  EXPECT_TRUE(
      location_is(node_get_location(node), "{\n  a;\n  ;\n  b;\n}"))
      << "the span must run from the '{' to the '}' across newlines";
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)));
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the nested block rides the stmt_block -> read_stmt ->
 * stmt_block recursion: on "{ { } }" the outer block's single body
 * item (slot STMT_BLOCK_ITEM0) is itself a NODE_TYPE_STMT_BLOCK for
 * the inner "{ }" — with the inner span covering "{ }" and zero inner
 * items — while the outer span covers the whole "{ { } }" and every
 * token is consumed with nothing reported.
 */
TEST_F(TestReadStmtBlock, NestedInnerBlockIsItem) {
  parser_t *parser = make_parser("{ { } }");
  node_t *node = read_stmt_block(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_STMT_BLOCK);
  const node_t *inner = node_get_child(node, STMT_BLOCK_ITEM0);
  ASSERT_NE(inner, nullptr) << "the inner block must be the one item";
  EXPECT_EQ(node_get_type(inner), NODE_TYPE_STMT_BLOCK)
      << "the item must be the product of the recursive read_stmt arm";
  EXPECT_TRUE(location_is(node_get_location(inner), "{ }"))
      << "the inner block's span must start at its own '{'";
  EXPECT_EQ(vec_get_size(node_get_children(inner)), 0u)
      << "the inner empty body must have no item";
  EXPECT_TRUE(location_is(node_get_location(node), "{ { } }"));
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)));
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the mixed statement sequence nests cleanly: on
 * "{ a; { b; } ; }" the three items attach in source order — an
 * expression statement "a;", an inner block "{ b; }" (itself holding
 * one expression statement "b;"), an empty statement ";" — proving
 * the body loop interleaves recursive blocks with the other statement
 * arms, and the outer span covers the whole text with everything
 * consumed and nothing reported.
 */
TEST_F(TestReadStmtBlock, MixedSequenceExprBlockEmpty) {
  parser_t *parser = make_parser("{ a; { b; } ; }");
  node_t *node = read_stmt_block(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_STMT_BLOCK);
  const node_t *first = node_get_child(node, STMT_BLOCK_ITEM0);
  ASSERT_NE(first, nullptr);
  EXPECT_EQ(node_get_type(first), NODE_TYPE_STMT_EXPR);
  EXPECT_TRUE(location_is(node_get_location(first), "a;"));
  const node_t *second = node_get_child(node, STMT_BLOCK_ITEM0 + 1);
  ASSERT_NE(second, nullptr) << "the middle item must be the inner block";
  EXPECT_EQ(node_get_type(second), NODE_TYPE_STMT_BLOCK);
  EXPECT_TRUE(location_is(node_get_location(second), "{ b; }"));
  const node_t *inner_item = node_get_child(second, STMT_BLOCK_ITEM0);
  ASSERT_NE(inner_item, nullptr);
  EXPECT_EQ(node_get_type(inner_item), NODE_TYPE_STMT_EXPR);
  EXPECT_TRUE(location_is(node_get_location(inner_item), "b;"));
  const node_t *third = node_get_child(node, STMT_BLOCK_ITEM0 + 2);
  ASSERT_NE(third, nullptr);
  EXPECT_EQ(node_get_type(third), NODE_TYPE_STMT_EMPTY);
  EXPECT_TRUE(location_is(node_get_location(third), ";"));
  EXPECT_EQ(vec_get_size(node_get_children(node)), 3u);
  EXPECT_TRUE(location_is(node_get_location(node), "{ a; { b; } ; }"));
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)));
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the no-match on a non-"{" lookahead: on ";" (a token the
 * block rule does not start with) read_stmt_block returns NULL, the
 * cursor stays at slot 0 and nothing is reported — a no-match is not
 * an error.
 */
TEST_F(TestReadStmtBlock, NoMatchOnNonBraceKeepsCursor) {
  parser_t *parser = make_parser(";");
  EXPECT_EQ(read_stmt_block(_allocator, parser), nullptr)
      << "a ';' must not open a block";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "a no-match must leave the cursor untouched";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the no-match at an exhausted stream: on an empty source
 * (peek(0) NULL) read_stmt_block returns NULL without dereferencing
 * the missing lookahead — the entry check must refuse before any peek
 * is used — with the cursor at 0 and no diagnostic.
 */
TEST_F(TestReadStmtBlock, NoMatchAtEndOfStreamKeepsCursor) {
  parser_t *parser = make_parser("");
  EXPECT_EQ(parser_peek(parser, 0), nullptr)
      << "precondition: the stream must be empty";
  EXPECT_EQ(read_stmt_block(_allocator, parser), nullptr)
      << "end of stream must not match the block rule";
  EXPECT_EQ(parser_get_position(parser), 0u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the "missing '}'" recovery on a garbage item in an empty
 * prefix: on "{ ) }" the body loop's first read_stmt yields nothing
 * (the ")" starts no statement), so the rule rewinds the cursor to
 * just after the "{" (position 1), reports exactly one "missing '}'"
 * diagnostic, keeps zero item slots, spans just the consumed "{" and
 * still returns the node — while the offending ")" stays visible to
 * the caller for its own scan.
 */
TEST_F(TestReadStmtBlock, GarbageItemEmptyPrefixReportsMissingCloseBrace) {
  parser_t *parser = make_parser("{ ) }");
  node_t *node = read_stmt_block(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the consumed '{' guarantees progress, so the "
         "node must be returned";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_STMT_BLOCK);
  EXPECT_EQ(node_get_child(node, STMT_BLOCK_ITEM0), nullptr)
      << "no item was gathered, so no item slot may exist";
  EXPECT_EQ(vec_get_size(node_get_children(node)), 0u);
  EXPECT_TRUE(location_is(node_get_location(node), "{"))
      << "the recovery span must cover the consumed '{' only";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly one missing-'}' diagnostic must be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing '}'");
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the cursor must rewind to just after the '{'";
  const token_t *offending = parser_peek(parser, 1);
  ASSERT_NE(offending, nullptr);
  EXPECT_TRUE(location_is(token_get_location(offending), ")"))
      << "the ')' that defeated read_stmt must stay visible";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the recovery keeps the items gathered before the failure:
 * on "{ a; ) }" the first expression statement parses whole, but the
 * next body read_stmt yields nothing on the ")", so the rule rewinds
 * the cursor to just after the completed item's ";" (position 5),
 * keeps that item attached in slot STMT_BLOCK_ITEM0, reports exactly
 * one "missing '}'", and spans "{ a;" — the recovery span ending on
 * the last completed item while the ")" stays visible.
 */
TEST_F(TestReadStmtBlock, GarbageAfterCompletedItemKeepsEarlierItems) {
  parser_t *parser = make_parser("{ a; ) }");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 8u)
      << "\"{ a; ) }\" must lex to SYMBOL, WS, IDENTIFIER, SYMBOL, WS, "
         "SYMBOL, WS, SYMBOL";
  node_t *node = read_stmt_block(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_STMT_BLOCK);
  const node_t *item = node_get_child(node, STMT_BLOCK_ITEM0);
  ASSERT_NE(item, nullptr)
      << "the item gathered before the failure must stay attached";
  EXPECT_EQ(node_get_type(item), NODE_TYPE_STMT_EXPR);
  EXPECT_TRUE(location_is(node_get_location(item), "a;"));
  EXPECT_EQ(node_get_child(node, STMT_BLOCK_ITEM0 + 1), nullptr);
  EXPECT_TRUE(location_is(node_get_location(node), "{ a;"))
      << "the recovery span must end on the last completed item";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing '}'");
  EXPECT_EQ(parser_get_position(parser), 4u)
      << "the cursor must rewind to just after the completed ';'";
  const token_t *offending = parser_peek(parser, 1);
  ASSERT_NE(offending, nullptr);
  EXPECT_TRUE(location_is(token_get_location(offending), ")"))
      << "the ')' that defeated read_stmt must stay visible";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the recovery at end of stream after a completed item: on
 * "{ a;" the body loop's "}" check peeks past the end (NULL, no
 * crash) and the following read_stmt also faces the exhausted stream,
 * so the rule reports exactly one "missing '}'", keeps the expression
 * statement attached, spans "{ a;" and rewinds the cursor to just
 * after the ";" — the stream's end.
 */
TEST_F(TestReadStmtBlock, EndOfStreamAfterItemReportsMissingCloseBrace) {
  parser_t *parser = make_parser("{ a;");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 4u)
      << "\"{ a;\" must lex to SYMBOL, WS, IDENTIFIER, SYMBOL";
  node_t *node = read_stmt_block(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the consumed '{' guarantees progress";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_STMT_BLOCK);
  const node_t *item = node_get_child(node, STMT_BLOCK_ITEM0);
  ASSERT_NE(item, nullptr);
  EXPECT_EQ(node_get_type(item), NODE_TYPE_STMT_EXPR);
  EXPECT_TRUE(location_is(node_get_location(item), "a;"));
  EXPECT_TRUE(location_is(node_get_location(node), "{ a;"));
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing '}'");
  EXPECT_EQ(parser_get_position(parser), 4u)
      << "the cursor must rewind to just after the ';', the stream's end";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies an item's internal recovery still closes the body: on
 * "{ f(x) }" the expression statement parses "f(x)" but its "missing
 * ';'" recovery fires on the "}" lookahead — the rule reports its
 * diagnostic and returns its node anyway — so read_stmt_block keeps
 * that recovered node as the item, the body loop then sees the "}",
 * breaks and consumes it: the block spans the whole "{ f(x) }",
 * everything is consumed, and exactly the one "missing ';'"
 * diagnostic is reported (never "missing '}'").
 */
TEST_F(TestReadStmtBlock, InternallyRecoveredItemStillClosesBody) {
  parser_t *parser = make_parser("{ f(x) }");
  node_t *node = read_stmt_block(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the recovered item is a legal body statement, so the block "
         "must parse";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_STMT_BLOCK);
  const node_t *item = node_get_child(node, STMT_BLOCK_ITEM0);
  ASSERT_NE(item, nullptr)
      << "the internally recovered statement must be kept as an item";
  EXPECT_EQ(node_get_type(item), NODE_TYPE_STMT_EXPR);
  EXPECT_TRUE(location_is(node_get_location(item), "f(x)"))
      << "the recovered item's span must end on its expression";
  EXPECT_TRUE(location_is(node_get_location(node), "{ f(x) }"))
      << "the block's span must cover through the consumed '}'";
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the '}' must be consumed by the block";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the item's missing-';' diagnostic";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing ';'");
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies a recovered item composes with a following clean one: on
 * "{ a b; }" the first expression statement recovers from its missing
 * ";" (the lookahead is the "b"), reports "missing ';'" and returns
 * its node — which the block keeps as item 0; the body loop
 * continues, reads the second statement "b;" cleanly as item 1, then
 * meets the "}" and closes: the block spans the whole text, exactly
 * one diagnostic is reported (the first item's; the second read is
 * clean), two items sit in source order, and everything is consumed.
 */
TEST_F(TestReadStmtBlock, RecoveredItemThenCleanItemCompose) {
  parser_t *parser = make_parser("{ a b; }");
  node_t *node = read_stmt_block(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the recovered first item plus the clean second must close "
         "the block";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_STMT_BLOCK);
  const node_t *first = node_get_child(node, STMT_BLOCK_ITEM0);
  ASSERT_NE(first, nullptr) << "the recovered first item must be kept";
  EXPECT_EQ(node_get_type(first), NODE_TYPE_STMT_EXPR);
  EXPECT_TRUE(location_is(node_get_location(first), "a"))
      << "the recovered first item's span must end on its expression";
  const node_t *second = node_get_child(node, STMT_BLOCK_ITEM0 + 1);
  ASSERT_NE(second, nullptr) << "the clean second item must follow";
  EXPECT_EQ(node_get_type(second), NODE_TYPE_STMT_EXPR);
  EXPECT_TRUE(location_is(node_get_location(second), "b;"));
  EXPECT_EQ(vec_get_size(node_get_children(node)), 2u);
  EXPECT_TRUE(location_is(node_get_location(node), "{ a b; }"));
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the block must consume everything through the '}'";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "only the first item's missing-';' diagnostic may be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing ';'");
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the aborted entry short-circuit: after a rejected push sets
 * the abort flag, read_stmt_block on "{ }" (a source that would
 * otherwise match the empty body) returns NULL — not the block node —
 * without consuming any token and without reporting "missing '}'":
 * the entry probe must bail out before the "{" branch is ever
 * reached, so the only diagnostic stays the depth guard's own.
 */
TEST_F(TestReadStmtBlock, AbortedEntryShortCircuitsWithoutDiagnostic) {
  parser_t *parser = make_parser("{ }");
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_FALSE(parser_push_stack(parser, loc)) // depth 0: 0 + 1 >= 1
      << "the first push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_stmt_block(_allocator, parser), nullptr)
      << "an aborted parser must short-circuit at the block entry, "
         "even though the '{' would otherwise match";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "the aborted short-circuit must not consume any token";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "no block diagnostic may join the guard's own";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "expression nesting is too deep (limit is 1)")
      << "the sole diagnostic must be the depth one, proving no "
         "\"missing '}'\" was reported";
  delete_parser(&parser);
}

/**
 * Verifies the depth guard rejects the block's own guarded edge at
 * the item site: on "{ a" with max_depth 1 the "{" is consumed
 * without any push, so the very first push the rule performs — the
 * READ_NODE_KEEP(read_stmt) at the item position — is rejected (depth
 * 0: 0 + 1 >= 1). The keep-guard must release the half-built block
 * and return NULL: the abort flag is set, the consumption up to the
 * skipped whitespace stays (the "a" itself unconsumed), and the only
 * diagnostic is the guard's own — no "missing '}'" may follow the
 * abort. The counting allocator's TearDown oracle proves the released
 * block leaks nothing.
 */
TEST_F(TestReadStmtBlock, ItemEdgePushRejectedAtDepthOneUnwindsLeakFree) {
  parser_t *parser = make_parser("{ a");
  parser_set_max_depth(parser, 1);
  EXPECT_EQ(read_stmt_block(_allocator, parser), nullptr)
      << "the item-site push at depth 0 must be rejected and the rule "
         "must return NULL";
  EXPECT_TRUE(parser_is_aborted(parser))
      << "the rejected push must have set the abort flag";
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the '{' and the skipped whitespace stay consumed; the 'a' "
         "itself never advances past the rejected edge";
  const token_t *next = parser_peek(parser, 0);
  ASSERT_NE(next, nullptr);
  EXPECT_TRUE(location_is(token_get_location(next), "a"))
      << "the item identifier must stay unconsumed";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "the unwind must stay silent: only the guard's own diagnostic";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "expression nesting is too deep (limit is 1)")
      << "no \"missing '}'\" may be reported after the abort";
  delete_parser(&parser); // Leak oracle runs in TearDown.
}

/**
 * Verifies the nested recursion hangs one guarded chain per nesting
 * level: "{ { { } } }"'s measured minimal budget must exceed the
 * empty "{ }"'s (each nesting level adds the block's item edge plus
 * the dispatcher's block-arm edge). One unit below the measured
 * budget the deepest push is rejected and the abort must unwind
 * completely through every READ_NODE_KEEP on the recursion path:
 * read_stmt_block returns NULL, the parser ends aborted, the only
 * diagnostic is the depth guard's own (no "missing '}'" from any
 * half-open body on the way out), and the counting allocator's
 * TearDown oracle proves every partially built block along the chain
 * leaked nothing.
 */
TEST_F(TestReadStmtBlock, NestedRecursionHangsDepthAbortsSilentlyLeakFree) {
  const size_t minimal_plain = minimal_block_depth("{ }");
  ASSERT_NE(minimal_plain, 0u) << "\"{ }\" must parse at some budget";
  const size_t minimal_nested = minimal_block_depth("{ { { } } }");
  ASSERT_NE(minimal_nested, 0u)
      << "\"{ { { } } }\" must parse at some budget";
  EXPECT_GT(minimal_nested, minimal_plain)
      << "every nesting level must add guarded read-call edges";
  parser_t *parser = make_parser("{ { { } } }");
  parser_set_max_depth(parser, minimal_nested - 1u);
  EXPECT_EQ(read_stmt_block(_allocator, parser), nullptr)
      << "one unit below the budget the whole chain must bubble as NULL";
  EXPECT_TRUE(parser_is_aborted(parser))
      << "the rejected push must have set the abort flag";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "the abort must stay silent: only the guard's own diagnostic";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               ("expression nesting is too deep (limit is " +
                    std::to_string(minimal_nested - 1u) + ")")
                   .c_str())
      << "no \"missing '}'\" may be reported from any half-open body "
         "while the abort unwinds";
  delete_parser(&parser); // Leak oracle runs in TearDown.
}

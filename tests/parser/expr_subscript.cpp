// Description: Unit tests for the subscript postfix rule
//              (src/parser/expr_subscript.c): read_expr_subscript reads
//              only the "[" expr "]" part (the indexed host is attached
//              by the upstream postfix loop, so slot 0 must stay NULL),
//              skips whitespace before the index and before "]", and
//              parses the index through the full read_expr entry, so an
//              index nests with the whole expression grammar. This
//              iteration is the C-subset alignment: exactly one index
//              expression — no multi-argument form, no ":" slicing — so
//              slice-ish or multi-arg inputs must land in one of the two
//              error-recovery branches, never in a wider parse. Slot
//              layout under test: EXPR_SUBSCRIPT_HOST = 0 (indexed
//              expression, NULL from this rule), EXPR_SUBSCRIPT_ARG = 1
//              (the single index). Two production pins: the node type is
//              NODE_TYPE_EXPR_SUBSCRIPT (never NODE_TYPE_EXPR_CALL), and
//              the "]" is consumed on the success path (cursor lands
//              after it, so "a[i][j]" chains through the postfix loop).
//              Error recovery: a missing index ("[", "[]") reports
//              "missing subscript expression", rewinds to just before
//              the failed index, and still returns the node (the
//              consumed "[" guarantees progress); a missing closer
//              ("[i", "[i,]") reports "missing ']'", rewinds to just
//              after the index, and keeps the index attached. A depth
//              abort bubbles up as NULL through READ_NODE_KEEP without
//              any mid-state diagnostic, and the half-built subscript
//              node is released (leak oracle).
// Create: 2026-12-30
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/expr.h"
#include "parser/expr_call.h"
#include "parser/expr_subscript.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"
#include <cstdlib>
#include <string>

#include <gtest/gtest.h>

// The counting allocation hooks mirror the TestReadExprCall fixture:
// every block is tracked so TearDown can assert every parser/node/err
// block was released (delete_node + delete_parser leak oracle).
class TestReadExprSubscript : public ::testing::Test {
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

  // Finds the minimal max_depth at which read_expr_subscript parses
  // @p src into a node (non-NULL on a non-aborted parser), scanning
  // budgets upward. The abort-side test uses the found minimum minus
  // one, so it sits exactly one unit below the real budget without
  // hard-coding the guarded edge accounting inside the index read_expr
  // descents. Every scan iteration releases its parser and node, so
  // against the counting allocator this helper doubles as a leak probe
  // for every rejected budget below the minimum.
  size_t minimal_subscript_depth(const char *src) {
    for (size_t depth = 1; depth <= 128u; depth++) {
      parser_t *parser = create_parser(_allocator, "test.clx", src);
      parser_set_max_depth(parser, depth);
      node_t *node = read_expr_subscript(_allocator, parser);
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

size_t TestReadExprSubscript::_live_blocks = 0;

/**
 * Verifies the canonical subscript "[i]" (SYMBOL + IDENTIFIER + SYMBOL,
 * no whitespace): the rule returns a NODE_TYPE_EXPR_SUBSCRIPT node
 * (pin for the node-type fix: it must never be NODE_TYPE_EXPR_CALL)
 * whose host slot (EXPR_SUBSCRIPT_HOST = 0) stays NULL — the postfix
 * loop attaches the indexed expression — and whose index lands in
 * EXPR_SUBSCRIPT_ARG (slot 1, above the host hole), with the children
 * vector holding exactly those two slots. The span covers exactly
 * "[i]", all three tokens are consumed (pin for the "]" consumption
 * fix: the regressed rule only peeked the closer and left position 2),
 * and nothing is reported.
 */
TEST_F(TestReadExprSubscript, SingleIndexBuildsSubscriptNode) {
  parser_t *parser = make_parser("[i]");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"[i]\" must lex to SYMBOL + IDENTIFIER + SYMBOL";
  node_t *node = read_expr_subscript(_allocator, parser);
  ASSERT_NE(node, nullptr) << "'[' at the cursor must match the subscript rule";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_SUBSCRIPT)
      << "pin: a subscript must build NODE_TYPE_EXPR_SUBSCRIPT, never "
         "NODE_TYPE_EXPR_CALL";
  EXPECT_EQ(node_get_child(node, EXPR_SUBSCRIPT_HOST), nullptr)
      << "the host slot must stay NULL: the postfix loop attaches it";
  const node_t *arg = node_get_child(node, EXPR_SUBSCRIPT_ARG);
  ASSERT_NE(arg, nullptr) << "the index must be attached in slot 1";
  EXPECT_EQ(node_get_type(arg), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(arg), "i"));
  EXPECT_EQ(vec_get_size(node_get_children(node)), 2u)
      << "the vector must hold the host hole plus exactly one index slot";
  EXPECT_TRUE(location_is(node_get_location(node), "[i]"))
      << "the span must run from '[' to ']'";
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "pin: the ']' must be consumed — the cursor lands after it, "
         "not before";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the index is a full expression parsed through read_expr: on
 * "[x + 1]" the index slot holds a NODE_TYPE_EXPR_ADD whose left
 * operand is the identifier "x" and whose right operand is the numeric
 * "1" — the binary grammar runs inside the brackets — while the host
 * slot stays NULL, the span covers the whole "[x + 1]", and every token
 * of the stream is consumed with no diagnostics.
 */
TEST_F(TestReadExprSubscript, IndexIsFullExpression) {
  parser_t *parser = make_parser("[x + 1]");
  node_t *node = read_expr_subscript(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_SUBSCRIPT);
  EXPECT_EQ(node_get_child(node, EXPR_SUBSCRIPT_HOST), nullptr);
  const node_t *sum = node_get_child(node, EXPR_SUBSCRIPT_ARG);
  ASSERT_NE(sum, nullptr) << "the binary index must be attached";
  EXPECT_EQ(node_get_type(sum), NODE_TYPE_EXPR_ADD)
      << "the index must parse as a full binary tree, not just a value";
  const node_t *left = node_get_child(sum, EXPR_BINARY_LEFT);
  ASSERT_NE(left, nullptr);
  EXPECT_TRUE(location_is(node_get_location(left), "x"));
  const node_t *right = node_get_child(sum, EXPR_BINARY_RIGHT);
  ASSERT_NE(right, nullptr);
  EXPECT_TRUE(location_is(node_get_location(right), "1"));
  EXPECT_TRUE(location_is(node_get_location(node), "[x + 1]"));
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the whole index expression must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the postfix machinery runs inside the index: on "[i[j]]"
 * (nested subscripting) the outer index slot holds a
 * NODE_TYPE_EXPR_SUBSCRIPT whose own host is the identifier "i" and
 * whose index is "j" — the inner subscript is built by the full
 * read_expr descent, with its host attached by the inner postfix loop.
 * The outer rule consumes the whole six-token nested input.
 */
TEST_F(TestReadExprSubscript, NestedSubscriptInsideIndex) {
  parser_t *parser = make_parser("[i[j]]");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 6u)
      << "\"[i[j]]\" must lex to SYMBOL, IDENTIFIER, SYMBOL, IDENTIFIER, "
         "SYMBOL, SYMBOL";
  node_t *node = read_expr_subscript(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_SUBSCRIPT);
  EXPECT_EQ(node_get_child(node, EXPR_SUBSCRIPT_HOST), nullptr);
  const node_t *inner = node_get_child(node, EXPR_SUBSCRIPT_ARG);
  ASSERT_NE(inner, nullptr) << "the nested index must be attached";
  EXPECT_EQ(node_get_type(inner), NODE_TYPE_EXPR_SUBSCRIPT)
      << "\"i[j]\" must parse as a subscript inside the index";
  const node_t *i = node_get_child(inner, EXPR_SUBSCRIPT_HOST);
  ASSERT_NE(i, nullptr) << "the inner postfix loop must attach the host";
  EXPECT_EQ(node_get_type(i), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(i), "i"));
  const node_t *j = node_get_child(inner, EXPR_SUBSCRIPT_ARG);
  ASSERT_NE(j, nullptr);
  EXPECT_TRUE(location_is(node_get_location(j), "j"));
  EXPECT_TRUE(location_is(node_get_location(inner), "i[j]"))
      << "the inner subscript's span must cover its own brackets";
  EXPECT_EQ(parser_get_position(parser), 6u)
      << "the nested input must be consumed to the end";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies whitespace tolerance around the index: on "[ a ]" the rule
 * skips the whitespace after "[" and before "]", so the tree is
 * identical to "[a]" — host slot NULL, index "a" in slot 1 — while the
 * span covers the whole whitespace-bearing text and every token of the
 * stream is consumed.
 */
TEST_F(TestReadExprSubscript, WhitespaceAroundIndexIsSkipped) {
  parser_t *parser = make_parser("[ a ]");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 5u)
      << "\"[ a ]\" must lex to SYMBOL, WHITESPACE, IDENTIFIER, "
         "WHITESPACE, SYMBOL";
  node_t *node = read_expr_subscript(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_SUBSCRIPT);
  EXPECT_EQ(node_get_child(node, EXPR_SUBSCRIPT_HOST), nullptr);
  const node_t *arg = node_get_child(node, EXPR_SUBSCRIPT_ARG);
  ASSERT_NE(arg, nullptr);
  EXPECT_EQ(node_get_type(arg), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(arg), "a"));
  EXPECT_TRUE(location_is(node_get_location(node), "[ a ]"))
      << "the span must cover the whole whitespace-bearing input";
  EXPECT_EQ(parser_get_position(parser), 5u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies whitespace spanning newlines is skipped: on "[\na\n]" the
 * rule crosses the newline whitespace after "[" and after the index,
 * attaches "a" as the index, still returns a node whose span covers the
 * whole text, and consumes every token of the stream.
 */
TEST_F(TestReadExprSubscript, NewlineWhitespaceAroundIndexIsSkipped) {
  parser_t *parser = make_parser("[\na\n]");
  node_t *node = read_expr_subscript(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_SUBSCRIPT);
  const node_t *arg = node_get_child(node, EXPR_SUBSCRIPT_ARG);
  ASSERT_NE(arg, nullptr);
  EXPECT_EQ(node_get_type(arg), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(arg), "a"));
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the newline whitespace must be crossed and the whole input "
         "consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the no-match on a non-"[" SYMBOL: on "]" the rule returns
 * NULL, the cursor stays at slot 0, and nothing is reported — the rule
 * must not claim the closer of an enclosing construct.
 */
TEST_F(TestReadExprSubscript, NoMatchOnClosingBracketKeepsCursor) {
  parser_t *parser = make_parser("]");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_SYMBOL)
      << "precondition: \"]\" must lex as a SYMBOL token";
  EXPECT_EQ(read_expr_subscript(_allocator, parser), nullptr)
      << "only \"[\" may open the subscript rule";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "a no-match must not move the cursor";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a no-match is not an error and must not report";
  delete_parser(&parser);
}

/**
 * Verifies the no-match on a NUMERIC at the cursor: on "1234" the rule
 * returns NULL with the cursor unmoved and no diagnostics — a literal
 * is a sibling disjunct in the value layer, never a subscript opener.
 */
TEST_F(TestReadExprSubscript, NoMatchOnNumericKeepsCursor) {
  parser_t *parser = make_parser("1234");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  EXPECT_EQ(read_expr_subscript(_allocator, parser), nullptr);
  EXPECT_EQ(parser_get_position(parser), 0u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the no-match at an exhausted stream: with the cursor clamped
 * to the token count (peek(0) NULL), the rule returns NULL without
 * crashing and the cursor stays at the clamped position.
 */
TEST_F(TestReadExprSubscript, NoMatchAtEndOfStreamKeepsCursor) {
  parser_t *parser = make_parser("[i]");
  parser_next(parser, SIZE_MAX); // Clamp the cursor to the token count.
  const size_t clamped = parser_get_position(parser);
  EXPECT_EQ(parser_peek(parser, 0), nullptr)
      << "precondition: the stream must be exhausted";
  EXPECT_EQ(read_expr_subscript(_allocator, parser), nullptr)
      << "an exhausted stream must not match";
  EXPECT_EQ(parser_get_position(parser), clamped);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies error recovery A (index missing) with the closer as the
 * failed index lookahead: on "[]" the "[" is consumed but read_expr
 * yields nothing ("]" starts no expression), so the rule reports
 * exactly one "missing subscript expression" diagnostic spanning the
 * "[", keeps the returned node with only the host hole (children size
 * 1, no index slot), rewinds the cursor to just after the "[" (position
 * 1 — the consumed "[" still guarantees progress), and still returns
 * the node. The C-subset pin: an empty index list is an error-recovery
 * input, never a wider parse.
 */
TEST_F(TestReadExprSubscript, EmptyIndexReportsMissingSubscriptExpression) {
  parser_t *parser = make_parser("[]");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"[]\" must lex to SYMBOL + SYMBOL";
  node_t *node = read_expr_subscript(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the subscript node must be returned despite "
         "the missing index";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_SUBSCRIPT);
  EXPECT_EQ(node_get_child(node, EXPR_SUBSCRIPT_HOST), nullptr);
  EXPECT_EQ(node_get_child(node, EXPR_SUBSCRIPT_ARG), nullptr)
      << "no index was parsed, so no index slot may exist";
  EXPECT_EQ(vec_get_size(node_get_children(node)), 1u)
      << "the node must hold only the host hole";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the missing-index diagnostic must be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing subscript expression");
  EXPECT_TRUE(location_is(err_get_location(err), "["))
      << "the diagnostic's span must cover the \"[\"";
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the cursor rewinds to just after the \"[\" so the consumed "
         "token still guarantees progress";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies error recovery A at the end of the stream: on "[" the "[" is
 * consumed but the peek inside the index read sees EOF and yields
 * nothing, so the rule reports exactly one "missing subscript
 * expression" diagnostic, rewinds to position 1, and still returns the
 * node with only the host hole — the EOF peek must stay safe on this
 * path.
 */
TEST_F(TestReadExprSubscript, MissingIndexAtEofReportsMissingSubscriptExpression) {
  parser_t *parser = make_parser("[");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "\"[\" must lex to a single SYMBOL";
  node_t *node = read_expr_subscript(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the subscript node must be returned despite "
         "the missing index at EOF";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_SUBSCRIPT);
  EXPECT_EQ(node_get_child(node, EXPR_SUBSCRIPT_ARG), nullptr);
  EXPECT_EQ(vec_get_size(node_get_children(node)), 1u);
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing subscript expression");
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the cursor rewinds to just after the \"[\"";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies error recovery B (closer missing): on "[i" the index "i" is
 * parsed and attached, but the peek after it sees EOF instead of "]",
 * so the rule reports exactly one "missing ']'" diagnostic, keeps the
 * index attached in EXPR_SUBSCRIPT_ARG, rewinds the cursor to just
 * after the index (position 2, the end of the stream), and still
 * returns the node — the EOF peek inside the closer check must stay
 * safe.
 */
TEST_F(TestReadExprSubscript, MissingCloserKeepsIndexAndRewinds) {
  parser_t *parser = make_parser("[i");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"[i\" must lex to SYMBOL + IDENTIFIER";
  node_t *node = read_expr_subscript(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the subscript node must be returned despite "
         "the missing closer";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_SUBSCRIPT);
  const node_t *arg = node_get_child(node, EXPR_SUBSCRIPT_ARG);
  ASSERT_NE(arg, nullptr) << "the parsed index must stay attached";
  EXPECT_EQ(node_get_type(arg), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(arg), "i"));
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the missing-closer diagnostic must be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing ']'");
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the cursor rewinds to just after the index — the end of this "
         "stream";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the C-subset pin: a multi-argument-looking input "[i,]"
 * falls into error recovery B, never into a multi-index parse. The
 * index "i" is parsed, the lookahead is the "," (not "]"), so the rule
 * reports exactly one "missing ']'" diagnostic, keeps "i" attached in
 * the index slot, and rewinds the cursor to just after the index
 * (position 2), leaving the "," untouched at peek(0) for the enclosing
 * construct.
 */
TEST_F(TestReadExprSubscript, CommaAfterIndexFallsToMissingCloser) {
  parser_t *parser = make_parser("[i,]");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 4u)
      << "\"[i,]\" must lex to SYMBOL, IDENTIFIER, SYMBOL, SYMBOL";
  node_t *node = read_expr_subscript(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the subscript node must be returned — a "
         "C-subset parser takes the recovery branch, not a wider parse";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_SUBSCRIPT);
  const node_t *arg = node_get_child(node, EXPR_SUBSCRIPT_ARG);
  ASSERT_NE(arg, nullptr) << "the index before the \",\" must stay attached";
  EXPECT_EQ(node_get_type(arg), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(arg), "i"));
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the missing-closer diagnostic must be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing ']'");
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the cursor rewinds to just after the index";
  const token_t *comma = parser_peek(parser, 0);
  ASSERT_NE(comma, nullptr);
  EXPECT_TRUE(location_is(token_get_location(comma), ","))
      << "the \",\" must be left untouched for the enclosing construct";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the aborted entry short-circuit: after a rejected push sets
 * the abort flag, read_expr_subscript on "[" (an input that would
 * otherwise take the missing-index recovery) returns NULL — not the
 * error-recovery node — without consuming any token and without
 * reporting "missing subscript expression": the entry probe must bail
 * out before the index branch is ever reached.
 */
TEST_F(TestReadExprSubscript, AbortedEntryShortCircuitsWithoutDiagnostic) {
  parser_t *parser = make_parser("[");
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_FALSE(parser_push_stack(parser, loc)) // depth 0: 0 + 1 >= 1
      << "the first push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_expr_subscript(_allocator, parser), nullptr)
      << "an aborted parser must short-circuit at the subscript entry, "
         "even though the '[' would otherwise take error recovery";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "the aborted short-circuit must not consume any token";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "no secondary diagnostic may join the guard's own";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "expression nesting is too deep (limit is 1)")
      << "the sole diagnostic must be the depth one, proving no "
         "\"missing subscript expression\" was reported";
  delete_parser(&parser);
}

/**
 * Verifies the mid-descent depth abort: each nested call inside the
 * index adds guarded read-call edges to the descent tree, so
 * "[f(f(1))]"'s measured minimal budget must exceed "[f(1)]"'s (index
 * nesting hangs real depth). One unit below the measured budget the
 * guard rejects the deepest push inside the inner call and the abort
 * must unwind completely: read_expr_subscript returns NULL, the parser
 * ends aborted, and the ONLY diagnostic is the depth guard's own — in
 * particular no "missing ']'" may follow the abort (the READ_NODE_KEEP
 * edge returns from the rule before the recovery branch can report).
 * The counting allocator's TearDown oracle then proves the half-built
 * subscript node (and every index subtree) leaks nothing.
 */
TEST_F(TestReadExprSubscript, NestingHangsDepthAndAbortsSilentlyLeakFree) {
  const size_t minimal_plain = minimal_subscript_depth("[f(1)]");
  ASSERT_NE(minimal_plain, 0u) << "\"[f(1)]\" must parse at some budget";
  const size_t minimal_nested = minimal_subscript_depth("[f(f(1))]");
  ASSERT_NE(minimal_nested, 0u)
      << "\"[f(f(1))]\" must parse at some budget";
  EXPECT_GT(minimal_nested, minimal_plain)
      << "every nested call inside the index must add guarded edges: "
         "nested calls must cost more depth than a single one";
  parser_t *parser = make_parser("[f(f(1))]");
  parser_set_max_depth(parser, minimal_nested - 1u);
  EXPECT_EQ(read_expr_subscript(_allocator, parser), nullptr)
      << "one unit below the budget the whole chain must bubble as NULL";
  EXPECT_TRUE(parser_is_aborted(parser))
      << "the rejected push must have set the abort flag";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "the abort must stay silent: only the guard's own diagnostic, "
         "no \"missing ']'\" may follow";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               ("expression nesting is too deep (limit is " +
                    std::to_string(minimal_nested - 1u) + ")")
                   .c_str());
  delete_parser(&parser); // Leak oracle runs in TearDown.
}

// Description: Unit tests for the array type rule
//              (src/parser/array.c): read_array reads the fixed-length
//              form "[len]type" of the C-subset alignment — a bracketed
//              length followed by the element type. The length is a
//              full read_expr (computed lengths, parenthesized forms and
//              even subscript-bearing lengths nest with the whole
//              expression grammar), the type is read at the prefix level
//              (like a field's type) so binary operators don't drag the
//              scan past the array. Slot layout under test: ARRAY_LEN = 0
//              (the length expression), ARRAY_TYPE = 1 (the element type
//              expression). Error recovery: a missing length ("[" at end
//              of stream, "[]type") reports "missing length for array",
//              rewinds to just after the "[", and still returns the node
//              (the consumed "[" guarantees progress); a missing closer
//              ("[3" at end of stream) reports "missing ']' for array",
//              rewinds to just after the length, and keeps the length
//              attached; a missing type ("[3]" at end of stream,
//              "[3]]") reports "missing type for array", rewinds to just
//              after the "]" keeping the length, and still returns the
//              node. The "[3]" end-of-stream case is the crash
//              regression nail: the closer span must end on the "]"
//              itself (peek 0), never dereference the NULL lookahead
//              past the end of the stream. A depth abort bubbles up as
//              NULL through READ_NODE_KEEP without a mid-state
//              diagnostic, and the partially built array node is
//              released (leak oracle).
// Create: 2026-12-30
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/array.h"
#include "parser/expr.h"
#include "parser/expr_subscript.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"
#include <cstdlib>
#include <string>

#include <gtest/gtest.h>

// The counting allocation hooks mirror the TestReadStructImpl fixture:
// every block is tracked so TearDown can assert every parser/node/err
// block was released (delete_node + delete_parser leak oracle).
class TestReadArray : public ::testing::Test {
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

  // Finds the minimal max_depth at which read_array parses @p src into
  // a node (non-NULL on a non-aborted parser), scanning budgets upward.
  // Every scan iteration releases its parser and node, so against the
  // counting allocator this helper doubles as a leak probe for every
  // rejected budget below the minimum.
  size_t minimal_array_depth(const char *src) {
    for (size_t depth = 1; depth <= 128u; depth++) {
      parser_t *parser = create_parser(_allocator, "test.clx", src);
      parser_set_max_depth(parser, depth);
      node_t *node = read_array(_allocator, parser);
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

size_t TestReadArray::_live_blocks = 0;

/**
 * Verifies the canonical fixed-length form: on "[3]i32" (SYMBOL,
 * NUMERIC, SYMBOL, KEYWORD) read_array returns a NODE_TYPE_ARRAY node
 * whose ARRAY_LEN slot (0) holds the numeric literal "3", whose
 * ARRAY_TYPE slot (1) holds the identifier "i32", whose children vector
 * holds exactly those two slots, whose span covers the whole "[3]i32"
 * (from the "[" to the type's end), with all four tokens consumed and
 * nothing reported.
 */
TEST_F(TestReadArray, CanonicalArrayBuildsLenAndTypeSlots) {
  parser_t *parser = make_parser("[3]i32");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 4u)
      << "\"[3]i32\" must lex to SYMBOL, NUMERIC, SYMBOL, KEYWORD";
  node_t *node = read_array(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the '[' at the cursor must match the array rule";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_ARRAY);
  const node_t *len = node_get_child(node, ARRAY_LEN);
  ASSERT_NE(len, nullptr) << "the length must be attached in slot 0";
  EXPECT_EQ(node_get_type(len), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_TRUE(location_is(node_get_location(len), "3"));
  const node_t *type = node_get_child(node, ARRAY_TYPE);
  ASSERT_NE(type, nullptr) << "the element type must be attached in slot 1";
  EXPECT_EQ(node_get_type(type), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(type), "i32"));
  EXPECT_EQ(vec_get_size(node_get_children(node)), 2u)
      << "the array must hold exactly the length and type slots";
  EXPECT_TRUE(location_is(node_get_location(node), "[3]i32"))
      << "the span must run from the '[' to the type's end";
  EXPECT_EQ(parser_get_position(parser), 4u)
      << "the whole array including the type must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the length is a full expression: on "[n+1]i32" the ARRAY_LEN
 * slot holds a NODE_TYPE_EXPR_ADD whose left operand is the identifier
 * "n" and whose right operand is the numeric "1" — the binary grammar
 * runs inside the brackets — while the type slot still holds the plain
 * "i32", the span covers the whole "[n+1]i32", and every token of the
 * stream is consumed with no diagnostics.
 */
TEST_F(TestReadArray, ComputedLengthIsFullExpression) {
  parser_t *parser = make_parser("[n+1]i32");
  node_t *node = read_array(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_ARRAY);
  const node_t *len = node_get_child(node, ARRAY_LEN);
  ASSERT_NE(len, nullptr) << "the computed length must be attached";
  EXPECT_EQ(node_get_type(len), NODE_TYPE_EXPR_ADD)
      << "the length must parse as a full binary tree, not just a value";
  const node_t *left = node_get_child(len, EXPR_BINARY_LEFT);
  ASSERT_NE(left, nullptr);
  EXPECT_TRUE(location_is(node_get_location(left), "n"));
  const node_t *right = node_get_child(len, EXPR_BINARY_RIGHT);
  ASSERT_NE(right, nullptr);
  EXPECT_TRUE(location_is(node_get_location(right), "1"));
  const node_t *type = node_get_child(node, ARRAY_TYPE);
  ASSERT_NE(type, nullptr);
  EXPECT_TRUE(location_is(node_get_location(type), "i32"));
  EXPECT_EQ(vec_get_size(node_get_children(node)), 2u)
      << "the computed-length array must hold exactly the length and "
         "type slots";
  EXPECT_TRUE(location_is(node_get_location(node), "[n+1]i32"));
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the whole computed-length array must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies a parenthesized length stays a group: on "[(x)]i32" the
 * ARRAY_LEN slot holds a NODE_TYPE_EXPR_GROUP node spanning "(x)" — the
 * full read_expr entry routes through the group rule — while the type
 * slot holds the plain "i32" and the whole input is consumed with no
 * diagnostics.
 */
TEST_F(TestReadArray, ParenthesizedLengthIsGroup) {
  parser_t *parser = make_parser("[(x)]i32");
  node_t *node = read_array(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_ARRAY);
  const node_t *len = node_get_child(node, ARRAY_LEN);
  ASSERT_NE(len, nullptr);
  EXPECT_EQ(node_get_type(len), NODE_TYPE_EXPR_GROUP)
      << "the parenthesized length must parse as a group node";
  EXPECT_TRUE(location_is(node_get_location(len), "(x)"));
  const node_t *type = node_get_child(node, ARRAY_TYPE);
  ASSERT_NE(type, nullptr);
  EXPECT_TRUE(location_is(node_get_location(type), "i32"));
  EXPECT_TRUE(location_is(node_get_location(node), "[(x)]i32"));
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)));
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies a subscript-bearing length closes the recursion loop: on
 * "[a[1]]i32" the full read_expr length parses "a[1]" into a
 * NODE_TYPE_EXPR_SUBSCRIPT with host "a" (EXPR_SUBSCRIPT_HOST) and
 * index "1" (EXPR_SUBSCRIPT_ARG) — the array rule's own value arm is
 * reachable from inside its length — and the following "]" closes the
 * length and the trailing "i32" lands in the type slot, with the whole
 * seven-token input consumed and no diagnostics.
 */
TEST_F(TestReadArray, SubscriptLengthRecursesThroughValueLoop) {
  parser_t *parser = make_parser("[a[1]]i32");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 7u)
      << "\"[a[1]]i32\" must lex to SYMBOL, IDENTIFIER, SYMBOL, NUMERIC,"
         " SYMBOL, SYMBOL, KEYWORD";
  node_t *node = read_array(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_ARRAY);
  const node_t *len = node_get_child(node, ARRAY_LEN);
  ASSERT_NE(len, nullptr) << "the subscript length must be attached";
  EXPECT_EQ(node_get_type(len), NODE_TYPE_EXPR_SUBSCRIPT)
      << "\"a[1]\" must parse as a subscript inside the length";
  const node_t *host = node_get_child(len, EXPR_SUBSCRIPT_HOST);
  ASSERT_NE(host, nullptr);
  EXPECT_TRUE(location_is(node_get_location(host), "a"));
  const node_t *index = node_get_child(len, EXPR_SUBSCRIPT_ARG);
  ASSERT_NE(index, nullptr);
  EXPECT_TRUE(location_is(node_get_location(index), "1"));
  const node_t *type = node_get_child(node, ARRAY_TYPE);
  ASSERT_NE(type, nullptr);
  EXPECT_TRUE(location_is(node_get_location(type), "i32"));
  EXPECT_TRUE(location_is(node_get_location(node), "[a[1]]i32"));
  EXPECT_EQ(parser_get_position(parser), 7u)
      << "the whole nested input must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies whitespace and newlines are skipped around each part: on
 * "[ 3 ]\ni32" the rule skips the whitespace inside the brackets and
 * the newline whitespace before the type, so the tree matches the
 * canonical "[3]i32" (length "3" in slot 0, type "i32" in slot 1) while
 * the span covers the whole whitespace-bearing text and every token of
 * the stream is consumed with no diagnostics.
 */
TEST_F(TestReadArray, WhitespaceAndNewlinesAroundParts) {
  parser_t *parser = make_parser("[ 3 ]\ni32");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 7u)
      << "\"[ 3 ]\\ni32\" must lex to seven tokens including the "
         "whitespace";
  node_t *node = read_array(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_ARRAY);
  const node_t *len = node_get_child(node, ARRAY_LEN);
  ASSERT_NE(len, nullptr);
  EXPECT_TRUE(location_is(node_get_location(len), "3"));
  const node_t *type = node_get_child(node, ARRAY_TYPE);
  ASSERT_NE(type, nullptr);
  EXPECT_TRUE(location_is(node_get_location(type), "i32"));
  EXPECT_EQ(vec_get_size(node_get_children(node)), 2u)
      << "the whitespace-crossed array must hold exactly the length and "
         "type slots";
  EXPECT_TRUE(location_is(node_get_location(node), "[ 3 ]\ni32"))
      << "the span must cover the whole whitespace-bearing input";
  EXPECT_EQ(parser_get_position(parser), 7u)
      << "the whitespace-crossed input must be consumed to the end";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies a nested element type parses as an array: on "[2][3]i32" the
 * type read (read_expr_prefix -> read_expr_postfix -> read_expr_value)
 * reaches the array arm again, so the outer ARRAY_TYPE slot holds a
 * whole NODE_TYPE_ARRAY node spanning "[3]i32" with its own length "3"
 * and type "i32" — an array of arrays is expressible by juxtaposition
 * — and the outer span covers the whole seven-token input with no
 * diagnostics.
 */
TEST_F(TestReadArray, NestedElementTypeIsArray) {
  parser_t *parser = make_parser("[2][3]i32");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 7u)
      << "\"[2][3]i32\" must lex to SYMBOL, NUMERIC, SYMBOL, SYMBOL, "
         "NUMERIC, SYMBOL, KEYWORD";
  node_t *node = read_array(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the outer array must parse and the type read must claim the "
         "inner '[' via the value layer";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_ARRAY);
  const node_t *len = node_get_child(node, ARRAY_LEN);
  ASSERT_NE(len, nullptr);
  EXPECT_TRUE(location_is(node_get_location(len), "2"));
  const node_t *inner = node_get_child(node, ARRAY_TYPE);
  ASSERT_NE(inner, nullptr) << "the element type must be attached";
  EXPECT_EQ(node_get_type(inner), NODE_TYPE_ARRAY)
      << "the element type read must reach the array arm again";
  EXPECT_TRUE(location_is(node_get_location(inner), "[3]i32"))
      << "the inner array must span its own brackets and type";
  const node_t *inner_len = node_get_child(inner, ARRAY_LEN);
  ASSERT_NE(inner_len, nullptr);
  EXPECT_TRUE(location_is(node_get_location(inner_len), "3"));
  const node_t *inner_type = node_get_child(inner, ARRAY_TYPE);
  ASSERT_NE(inner_type, nullptr);
  EXPECT_TRUE(location_is(node_get_location(inner_type), "i32"));
  EXPECT_EQ(vec_get_size(node_get_children(inner)), 2u)
      << "the inner array must hold exactly its own length and type slots";
  EXPECT_TRUE(location_is(node_get_location(node), "[2][3]i32"))
      << "the outer span must run from the outer '[' to the inner "
         "type's end";
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the whole nested array must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the no-match on a non-"[" SYMBOL: on "+" the rule returns
 * NULL, the cursor stays at slot 0, and nothing is reported — the rule
 * must not claim any symbol other than its own opening bracket.
 */
TEST_F(TestReadArray, NoMatchOnNonBracketSymbolKeepsCursor) {
  parser_t *parser = make_parser("+");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_SYMBOL);
  EXPECT_EQ(read_array(_allocator, parser), nullptr)
      << "only \"[\" may open the array rule";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "a no-match must not move the cursor";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a no-match is not an error and must not report";
  delete_parser(&parser);
}

/**
 * Verifies the no-match at an exhausted stream: with the cursor clamped
 * to the token count (peek(0) NULL), read_array returns NULL without
 * crashing and the cursor stays at the clamped position — the bracket
 * check must refuse before any peek is dereferenced.
 */
TEST_F(TestReadArray, NoMatchAtEndOfStreamKeepsCursor) {
  parser_t *parser = make_parser("[3]i32");
  parser_next(parser, SIZE_MAX); // Clamp the cursor to the token count.
  const size_t clamped = parser_get_position(parser);
  EXPECT_EQ(parser_peek(parser, 0), nullptr)
      << "precondition: the stream must be exhausted";
  EXPECT_EQ(read_array(_allocator, parser), nullptr)
      << "an exhausted stream must not match";
  EXPECT_EQ(parser_get_position(parser), clamped);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies error recovery A at the end of stream: on "[" the bracket is
 * consumed but the length read yields nothing (peek sees EOF), so the
 * rule reports exactly one "missing length for array" diagnostic,
 * returns the NODE_TYPE_ARRAY node with no child slot at all (children
 * size 0), spans just "[", and rewinds the cursor to just after the
 * consumed "[" (position 1, the end of the 1-token stream) — the
 * consumed "[" still guarantees progress. The EOF peek must stay safe
 * on this path.
 */
TEST_F(TestReadArray, MissingLengthAtEofReportsAndRewinds) {
  parser_t *parser = make_parser("[");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "\"[\" must lex to a single SYMBOL";
  node_t *node = read_array(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the consumed '[' guarantees progress, so the "
         "node must be returned";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_ARRAY);
  EXPECT_EQ(node_get_child(node, ARRAY_LEN), nullptr)
      << "no length was parsed, so no length slot may exist";
  EXPECT_EQ(vec_get_size(node_get_children(node)), 0u)
      << "the recovery node must hold no child slot at all";
  EXPECT_TRUE(location_is(node_get_location(node), "["))
      << "the recovery span must cover the consumed bracket only";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the missing-length diagnostic must be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing length for array");
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the cursor rewinds to just after the \"[\"";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies error recovery A with the closer as the failed length: on
 * "[]i32" the length read yields nothing ("]" starts no expression), so
 * the rule reports exactly one "missing length for array" diagnostic,
 * returns the node with no child slot, spans just "[", and rewinds the
 * cursor to just after the "[" (position 1) — the offending "]" stays
 * visible at peek(0), so an enclosing construct can still consume it.
 */
TEST_F(TestReadArray, EmptyLengthReportsMissingLength) {
  parser_t *parser = make_parser("[]i32");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"[]i32\" must lex to SYMBOL, SYMBOL, KEYWORD";
  node_t *node = read_array(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_ARRAY);
  EXPECT_EQ(node_get_child(node, ARRAY_LEN), nullptr);
  EXPECT_EQ(vec_get_size(node_get_children(node)), 0u);
  EXPECT_TRUE(location_is(node_get_location(node), "["));
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing length for array");
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the cursor rewinds to just after the \"[\"";
  const token_t *offending = parser_peek(parser, 0);
  ASSERT_NE(offending, nullptr);
  EXPECT_TRUE(location_is(token_get_location(offending), "]"))
      << "the \"]\" that failed the length read must stay visible";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies error recovery B at the end of stream: on "[3" the length
 * "3" is parsed and attached in ARRAY_LEN, but the peek after it sees
 * EOF instead of "]", so the rule reports exactly one "missing ']' for
 * array" diagnostic, keeps the length attached, spans "[3" (the span
 * ends on the length), and rewinds the cursor to just after the length
 * (position 2, the end of the stream) — the EOF peek inside the closer
 * check must stay safe.
 */
TEST_F(TestReadArray, MissingCloserAtEofKeepsLength) {
  parser_t *parser = make_parser("[3");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"[3\" must lex to SYMBOL + NUMERIC";
  node_t *node = read_array(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the array node must be returned despite the "
         "missing closer";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_ARRAY);
  const node_t *len = node_get_child(node, ARRAY_LEN);
  ASSERT_NE(len, nullptr) << "the parsed length must stay attached";
  EXPECT_EQ(node_get_type(len), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_TRUE(location_is(node_get_location(len), "3"));
  EXPECT_EQ(node_get_child(node, ARRAY_TYPE), nullptr)
      << "no type was scanned without the closer";
  EXPECT_TRUE(location_is(node_get_location(node), "[3"))
      << "the recovery span must end on the kept length";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the missing-closer diagnostic must be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing ']' for array");
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the cursor rewinds to just after the length — the end of this "
         "stream";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies error recovery C at the end of stream — the crash regression
 * nail: on "[3]" (nothing after the closer) the type read yields
 * nothing, so the rule reports exactly one "missing type for array"
 * diagnostic, keeps the length "3" attached in ARRAY_LEN, leaves no
 * type slot, spans exactly "[3]" (the span's end is the "]" itself —
 * peek 0 — never the NULL lookahead past the end of the stream, the
 * old peek(1) crashed exactly here), and rewinds the cursor to just
 * after the consumed "]" (position 3, the end of the 3-token stream).
 */
TEST_F(TestReadArray, MissingTypeAtEofNoCrashRegression) {
  parser_t *parser = make_parser("[3]");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"[3]\" must lex to SYMBOL, NUMERIC, SYMBOL";
  node_t *node = read_array(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the array node must be returned — and the "
         "EOF peek past the closer must be guarded, not dereferenced "
         "(regression: peek(1) crashed here)";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_ARRAY);
  const node_t *len = node_get_child(node, ARRAY_LEN);
  ASSERT_NE(len, nullptr) << "the parsed length must stay attached";
  EXPECT_EQ(node_get_type(len), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_TRUE(location_is(node_get_location(len), "3"));
  EXPECT_EQ(node_get_child(node, ARRAY_TYPE), nullptr)
      << "no type was parsed, so no type slot may exist";
  EXPECT_EQ(vec_get_size(node_get_children(node)), 1u)
      << "the node must hold only the length slot";
  EXPECT_TRUE(location_is(node_get_location(node), "[3]"))
      << "the recovery span must end exactly on the \"]\"'s end — the "
         "closer's own location, not the next token's";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the missing-type diagnostic must be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing type for array");
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "the cursor rewinds to just after the \"]\" — the end of this "
         "stream";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies error recovery C with a following non-type token: on "[3]]"
 * the type read yields nothing ("]" starts no prefix or value
 * expression), so the rule reports exactly one "missing type for
 * array" diagnostic, keeps the length attached, spans "[3]" (the span
 * ends on the consumed closer), and rewinds the cursor to just after
 * the first "]" (position 3) — the second "]" stays visible at peek(0)
 * for the enclosing construct.
 */
TEST_F(TestReadArray, MissingTypeWithNonTypeTokenRewinds) {
  parser_t *parser = make_parser("[3]]");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 4u)
      << "\"[3]]\" must lex to SYMBOL, NUMERIC, SYMBOL, SYMBOL";
  node_t *node = read_array(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_ARRAY);
  const node_t *len = node_get_child(node, ARRAY_LEN);
  ASSERT_NE(len, nullptr);
  EXPECT_TRUE(location_is(node_get_location(len), "3"));
  EXPECT_EQ(node_get_child(node, ARRAY_TYPE), nullptr);
  EXPECT_TRUE(location_is(node_get_location(node), "[3]"))
      << "the recovery span must end on the consumed \"]\"";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing type for array");
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "the cursor rewinds to just after the first \"]\"";
  const token_t *offending = parser_peek(parser, 0);
  ASSERT_NE(offending, nullptr);
  EXPECT_TRUE(location_is(token_get_location(offending), "]"))
      << "the second \"]\" that failed the type read must stay visible";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the aborted entry short-circuit: after a rejected push sets
 * the abort flag, read_array on "[" (a source that would otherwise
 * take the missing-length recovery) returns NULL — not the
 * error-recovery node — without consuming any token and without
 * reporting "missing length for array": the entry probe must bail out
 * before the bracket branch is ever reached.
 */
TEST_F(TestReadArray, AbortedEntryShortCircuitsWithoutDiagnostic) {
  parser_t *parser = make_parser("[");
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_FALSE(parser_push_stack(parser, loc)) // depth 0: 0 + 1 >= 1
      << "the first push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_array(_allocator, parser), nullptr)
      << "an aborted parser must short-circuit at the array entry, even "
         "though the '[' would otherwise take error recovery";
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
         "\"missing length for array\" was reported";
  delete_parser(&parser);
}

/**
 * Verifies the depth guard rejects the array's own guarded edge at the
 * length site: on "[3]i32" with max_depth 1 the "[" is consumed
 * without any push, so the very first push the rule performs — the
 * READ_NODE_KEEP(read_expr) at the length position — is rejected
 * (depth 0: 0 + 1 >= 1). The keep-guard must release the half-built
 * array node and return NULL with the abort flag set, the cursor
 * keeping the consumption up to the "[" (position 1), and the only
 * diagnostic the guard's own — no "missing length for array" may
 * follow (the keep-guard returns from the rule before the recovery
 * branch can report). The counting allocator's TearDown oracle then
 * proves the half-built array node leaks nothing.
 */
TEST_F(TestReadArray, PushRejectionAtLenEdgeUnwindsLeakFree) {
  parser_t *parser = make_parser("[3]i32");
  parser_set_max_depth(parser, 1);
  EXPECT_EQ(read_array(_allocator, parser), nullptr)
      << "the length-site push at depth 0 must be rejected and the rule "
         "must return NULL";
  EXPECT_TRUE(parser_is_aborted(parser))
      << "the rejected push must have set the abort flag";
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the '[' stays consumed; the cursor never advances past the "
         "rejected edge";
  const token_t *next = parser_peek(parser, 0);
  ASSERT_NE(next, nullptr);
  EXPECT_TRUE(location_is(token_get_location(next), "3"))
      << "the length numeric must stay unconsumed";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "the unwind must stay silent: only the guard's own diagnostic";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "expression nesting is too deep (limit is 1)");
  delete_parser(&parser); // Leak oracle runs in TearDown.
}

/**
 * Verifies the mid-descent depth abort: each nested call inside the
 * length hangs real read-call edges on the descent tree, so
 * "[f(f(1))]i32"'s measured minimal budget must exceed "[3]i32"'s
 * (call nesting hangs depth). One unit below the measured budget the
 * guard rejects the deepest push inside the length and the abort must
 * unwind completely: read_array returns NULL, the parser ends aborted,
 * and the ONLY diagnostic is the depth guard's own — in particular no
 * "missing ']' for array" may follow the abort (the READ_NODE_KEEP
 * edge returns from the rule before the recovery branch can report).
 * The counting allocator's TearDown oracle then proves the partially
 * built array node (and every length subtree) leaks nothing.
 */
TEST_F(TestReadArray, NestingHangsDepthAndAbortsSilentlyLeakFree) {
  const size_t minimal_plain = minimal_array_depth("[3]i32");
  ASSERT_NE(minimal_plain, 0u) << "\"[3]i32\" must parse at some budget";
  const size_t minimal_nested = minimal_array_depth("[f(f(1))]i32");
  ASSERT_NE(minimal_nested, 0u)
      << "\"[f(f(1))]i32\" must parse at some budget";
  EXPECT_GT(minimal_nested, minimal_plain)
      << "every nested call inside the length must add guarded "
         "read-call edges";
  parser_t *parser = make_parser("[f(f(1))]i32");
  parser_set_max_depth(parser, minimal_nested - 1u);
  EXPECT_EQ(read_array(_allocator, parser), nullptr)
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
                   .c_str());
  delete_parser(&parser); // Leak oracle runs in TearDown.
}

/**
 * Verifies the mid-descent depth abort on the TYPE side: each nested
 * call inside the element type hangs real read-call edges on the
 * descent tree, so "[3]f(f(1))"'s measured minimal budget must exceed
 * "[3]i32"'s (type nesting hangs depth). One unit below the measured
 * budget the guard rejects the deepest push INSIDE the type read and
 * the abort must unwind through the type-site READ_NODE_KEEP: the
 * keep-guard releases the half-built array node (length already
 * attached), read_array returns NULL, the parser ends aborted, and the
 * ONLY diagnostic is the depth guard's own — in particular no
 * "missing type for array" may follow the abort (the keep-guard
 * returns from the rule before the recovery branch can report). The
 * counting allocator's TearDown oracle then proves the array node with
 * its attached length subtree leaks nothing on this unwind path.
 */
TEST_F(TestReadArray, TypeSideNestingHangsDepthAndAbortsSilentlyLeakFree) {
  const size_t minimal_plain = minimal_array_depth("[3]i32");
  ASSERT_NE(minimal_plain, 0u) << "\"[3]i32\" must parse at some budget";
  const size_t minimal_nested = minimal_array_depth("[3]f(f(1))");
  ASSERT_NE(minimal_nested, 0u)
      << "\"[3]f(f(1))\" must parse at some budget";
  EXPECT_GT(minimal_nested, minimal_plain)
      << "every nested call inside the element type must add guarded "
         "read-call edges";
  parser_t *parser = make_parser("[3]f(f(1))");
  parser_set_max_depth(parser, minimal_nested - 1u);
  EXPECT_EQ(read_array(_allocator, parser), nullptr)
      << "one unit below the budget the whole chain must bubble as NULL "
         "through the type-site keep-guard";
  EXPECT_TRUE(parser_is_aborted(parser))
      << "the rejected push must have set the abort flag";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "the abort must stay silent: only the guard's own diagnostic — "
         "no \"missing type for array\" may follow the abort";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               ("expression nesting is too deep (limit is " +
                    std::to_string(minimal_nested - 1u) + ")")
                   .c_str());
  delete_parser(&parser); // Leak oracle runs in TearDown.
}

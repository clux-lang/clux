// Description: Unit tests for the initializer list rule
//              (src/parser/init_list.c): read_init_list reads
//              "." [type] "{" elements "}" — the
//              designated-initializer expression. Two forms share the
//              "." entry: the untyped ".{ ... }" (INIT_LIST_TYPE
//              stays an explicit NULL hole) and the typed
//              ". type { ... }" (the type is a prefix-level
//              read_expr_prefix node in INIT_LIST_TYPE). Elements sit
//              in INIT_LIST_FIELD0 + i slots in source order, each
//              first tried as a named field via read_init_field
//              (".name = expr"), falling back to a full read_expr for
//              positional elements; a trailing comma before "}" is
//              accepted. The span runs from "." to "}" and the "}" IS
//              consumed (cursor past it — the B1 production fix this
//              suite pins). Error recovery rewinds to just after what
//              was kept and still returns the node: a missing "{"
//              reports "missing '{'", an unreadable element reports
//              "unexpected token" keeping the gathered elements, and
//              an unclosed list reports "missing '}'". A depth abort
//              bubbles up as NULL through READ_NODE_KEEP without a
//              mid-state diagnostic, and the partially built list
//              node is released (leak oracle).
// Create: 2026-12-31
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/init_field.h"
#include "parser/init_list.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"
#include <cstdlib>
#include <string>

#include <gtest/gtest.h>

// The counting allocation hooks mirror the TestReadStructImpl
// fixture: every block is tracked so TearDown can assert every
// parser/node/err block was released (delete_node + delete_parser
// leak oracle) — including the half-built list released by
// READ_NODE_KEEP's abort path.
class TestReadInitList : public ::testing::Test {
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

  // Finds the minimal max_depth at which read_init_list parses @p
  // src into a node (non-NULL on a non-aborted parser), scanning
  // budgets upward. Every scan iteration releases its parser and
  // node, so against the counting allocator this helper doubles as a
  // leak probe for every rejected budget below the minimum.
  size_t minimal_list_depth(const char *src) {
    for (size_t depth = 1; depth <= 128u; depth++) {
      parser_t *parser = create_parser(_allocator, "test.clx", src);
      parser_set_max_depth(parser, depth);
      node_t *node = read_init_list(_allocator, parser);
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

size_t TestReadInitList::_live_blocks = 0;

/**
 * Verifies the empty untyped list AND pins the B1 fix (the "}" must
 * be consumed): on ".{ }" the rule returns a NODE_TYPE_INIT_LIST
 * node whose INIT_LIST_TYPE slot is an empty hole (explicitly set to
 * NULL, so the children vector holds exactly that one hole), with no
 * element slot at INIT_LIST_FIELD0, a span covering the whole ".{ }"
 * — the end covering the "}" — the cursor PAST the closing "}"
 * (position 4 equals the token count, not parked on the "}"), and no
 * diagnostics.
 */
TEST_F(TestReadInitList, EmptyUntypedListConsumesClosingBrace) {
  parser_t *parser = make_parser(".{ }");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 4u)
      << "\".{ }\" must lex to SYMBOL, SYMBOL, WHITESPACE, SYMBOL";
  node_t *node = read_init_list(_allocator, parser);
  ASSERT_NE(node, nullptr) << "the '.' at the cursor must match";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_INIT_LIST);
  EXPECT_EQ(node_get_child(node, INIT_LIST_TYPE), nullptr)
      << "the untyped form must leave the type slot empty";
  EXPECT_EQ(node_get_child(node, INIT_LIST_FIELD0), nullptr)
      << "an empty list must have no element slot";
  EXPECT_EQ(vec_get_size(node_get_children(node)), 1u)
      << "the list must hold exactly the empty type hole";
  EXPECT_TRUE(location_is(node_get_location(node), ".{ }"))
      << "the span must run from the '.' to the '}'";
  EXPECT_EQ(parser_get_position(parser), 4u)
      << "the '}' must be CONSUMED — the cursor moves past it, never "
         "parked on it (B1 regression nail)";
  EXPECT_EQ(parser_peek(parser, 0), nullptr)
      << "B1 pin: token 3 is the '}' and the cursor sits beyond it, "
         "at the end of the 4-token stream";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies positional elements fill the slots in source order: on
 * ".{ 1, 2 }" both elements match read_expr only (no "." prefix), so
 * the INIT_LIST_TYPE slot stays NULL, slots INIT_LIST_FIELD0 + 0/1
 * hold the numerics "1" and "2" as bare NODE_TYPE_LITERAL_NUMERIC
 * nodes (never INIT_FIELD), slot 3 stays empty, the span covers the
 * whole text, everything is consumed, and no diagnostics appear.
 */
TEST_F(TestReadInitList, PositionalElementsFillFieldSlots) {
  parser_t *parser = make_parser(".{ 1, 2 }");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 9u)
      << "\".{ 1, 2 }\" must lex to SYMBOL, SYMBOL, WHITESPACE, "
         "NUMERIC, SYMBOL, WHITESPACE, NUMERIC, WHITESPACE, SYMBOL";
  node_t *node = read_init_list(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_INIT_LIST);
  EXPECT_EQ(node_get_child(node, INIT_LIST_TYPE), nullptr)
      << "the untyped form must leave the type slot empty";
  const char *element_texts[2] = {"1", "2"};
  for (size_t idx = 0; idx < 2u; idx++) {
    const node_t *element =
        node_get_child(node, INIT_LIST_FIELD0 + idx);
    ASSERT_NE(element, nullptr) << "element " << idx << " must be kept";
    EXPECT_EQ(node_get_type(element), NODE_TYPE_LITERAL_NUMERIC)
        << "a positional element must be a bare expression, never an "
           "INIT_FIELD";
    EXPECT_TRUE(location_is(node_get_location(element),
                            element_texts[idx]))
        << "element " << idx << " must keep its source order";
  }
  EXPECT_EQ(node_get_child(node, INIT_LIST_FIELD0 + 2), nullptr);
  EXPECT_EQ(vec_get_size(node_get_children(node)), 3u)
      << "the list must hold the null type hole plus two elements";
  EXPECT_TRUE(location_is(node_get_location(node), ".{ 1, 2 }"));
  EXPECT_EQ(parser_get_position(parser), 9u)
      << "the whole list including the '}' must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies a designated element lands in the slot as a full
 * read_init_field product: on ".{ .a = 1 }" the element at
 * INIT_LIST_FIELD0 is a NODE_TYPE_INIT_FIELD node with the name "a"
 * in INIT_FIELD_NAME and the numeric "1" in INIT_FIELD_VALUE, the
 * type slot stays NULL, and the whole list is consumed with no
 * diagnostics.
 */
TEST_F(TestReadInitList, DesignatedElementBuildsInitFieldSlot) {
  parser_t *parser = make_parser(".{ .a = 1 }");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 11u)
      << "\".{ .a = 1 }\" must lex to SYMBOL, SYMBOL, WHITESPACE, "
         "SYMBOL, IDENTIFIER, WHITESPACE, SYMBOL, WHITESPACE, NUMERIC, "
         "WHITESPACE, SYMBOL";
  node_t *node = read_init_list(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_INIT_LIST);
  EXPECT_EQ(node_get_child(node, INIT_LIST_TYPE), nullptr);
  const node_t *element = node_get_child(node, INIT_LIST_FIELD0);
  ASSERT_NE(element, nullptr) << "the designated element must be kept";
  EXPECT_EQ(node_get_type(element), NODE_TYPE_INIT_FIELD)
      << "the '.name = expr' element must parse as an INIT_FIELD node";
  const node_t *name = node_get_child(element, INIT_FIELD_NAME);
  ASSERT_NE(name, nullptr);
  EXPECT_TRUE(location_is(node_get_location(name), "a"));
  const node_t *value = node_get_child(element, INIT_FIELD_VALUE);
  ASSERT_NE(value, nullptr);
  EXPECT_TRUE(location_is(node_get_location(value), "1"));
  EXPECT_EQ(node_get_child(node, INIT_LIST_FIELD0 + 1), nullptr);
  EXPECT_TRUE(location_is(node_get_location(node), ".{ .a = 1 }"));
  EXPECT_EQ(parser_get_position(parser), 11u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies designated and positional elements mix freely in source
 * order: on ".{ .a = 1, 2, .b = 3 }" the three INIT_LIST_FIELD0 + i
 * slots hold, in order, an INIT_FIELD ("a" = 1), a bare numeric "2",
 * and another INIT_FIELD ("b" = 3) — the element loop's
 * field-then-expression fallback must keep each element's kind
 * regardless of its neighbours. Everything is consumed and the list
 * spans the whole text with no diagnostics.
 */
TEST_F(TestReadInitList, MixedElementsKeepKindAndSourceOrder) {
  parser_t *parser = make_parser(".{ .a = 1, 2, .b = 3 }");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 22u);
  node_t *node = read_init_list(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_INIT_LIST);
  const node_t *first = node_get_child(node, INIT_LIST_FIELD0);
  ASSERT_NE(first, nullptr);
  EXPECT_EQ(node_get_type(first), NODE_TYPE_INIT_FIELD)
      << "element 0 is the designated '.a = 1'";
  const node_t *first_name = node_get_child(first, INIT_FIELD_NAME);
  ASSERT_NE(first_name, nullptr);
  EXPECT_TRUE(location_is(node_get_location(first_name), "a"));
  const node_t *second = node_get_child(node, INIT_LIST_FIELD0 + 1);
  ASSERT_NE(second, nullptr);
  EXPECT_EQ(node_get_type(second), NODE_TYPE_LITERAL_NUMERIC)
      << "element 1 is the bare positional '2'";
  EXPECT_TRUE(location_is(node_get_location(second), "2"));
  const node_t *third = node_get_child(node, INIT_LIST_FIELD0 + 2);
  ASSERT_NE(third, nullptr);
  EXPECT_EQ(node_get_type(third), NODE_TYPE_INIT_FIELD)
      << "element 2 is the designated '.b = 3'";
  const node_t *third_name = node_get_child(third, INIT_FIELD_NAME);
  ASSERT_NE(third_name, nullptr);
  EXPECT_TRUE(location_is(node_get_location(third_name), "b"));
  EXPECT_EQ(node_get_child(node, INIT_LIST_FIELD0 + 3), nullptr);
  EXPECT_TRUE(
      location_is(node_get_location(node), ".{ .a = 1, 2, .b = 3 }"));
  EXPECT_EQ(parser_get_position(parser), 22u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the trailing comma is legal: on ".{ 1, }" the "," is
 * consumed and the "}" right behind it closes the list normally —
 * exactly one element is kept, no second element slot exists, no
 * diagnostics are reported, and the whole list is consumed.
 */
TEST_F(TestReadInitList, TrailingCommaBeforeCloseIsAccepted) {
  parser_t *parser = make_parser(".{ 1, }");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 7u)
      << "\".{ 1, }\" must lex to SYMBOL, SYMBOL, WHITESPACE, NUMERIC, "
         "SYMBOL, WHITESPACE, SYMBOL";
  node_t *node = read_init_list(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "a trailing comma before the '}' is a legal list";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_INIT_LIST);
  const node_t *element = node_get_child(node, INIT_LIST_FIELD0);
  ASSERT_NE(element, nullptr) << "the element before the ',' must be kept";
  EXPECT_EQ(node_get_type(element), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_TRUE(location_is(node_get_location(element), "1"));
  EXPECT_EQ(node_get_child(node, INIT_LIST_FIELD0 + 1), nullptr)
      << "nothing follows the trailing comma, so no second element";
  EXPECT_TRUE(location_is(node_get_location(node), ".{ 1, }"));
  EXPECT_EQ(parser_get_position(parser), 7u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the typed form: on ". Point { 1 }" the prefix-level type
 * "Point" is read into INIT_LIST_TYPE (slot 0, a
 * NODE_TYPE_LITERAL_IDENTIFIER), the element "1" lands in
 * INIT_LIST_FIELD0, the span covers the whole ". Point { 1 }" (the
 * "." through the "}"), everything is consumed, and no diagnostics
 * are reported.
 */
TEST_F(TestReadInitList, TypedListFillsTypeSlotAndElements) {
  parser_t *parser = make_parser(". Point { 1 }");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 9u)
      << "\". Point { 1 }\" must lex to SYMBOL, WHITESPACE, "
         "IDENTIFIER, WHITESPACE, SYMBOL, WHITESPACE, NUMERIC, "
         "WHITESPACE, SYMBOL";
  node_t *node = read_init_list(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_INIT_LIST);
  const node_t *type = node_get_child(node, INIT_LIST_TYPE);
  ASSERT_NE(type, nullptr)
      << "the typed form must attach the type in slot 0";
  EXPECT_EQ(node_get_type(type), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(type), "Point"));
  const node_t *element = node_get_child(node, INIT_LIST_FIELD0);
  ASSERT_NE(element, nullptr);
  EXPECT_EQ(node_get_type(element), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_TRUE(location_is(node_get_location(element), "1"));
  EXPECT_EQ(vec_get_size(node_get_children(node)), 2u)
      << "the list must hold the type slot plus one element slot";
  EXPECT_TRUE(location_is(node_get_location(node), ". Point { 1 }"));
  EXPECT_EQ(parser_get_position(parser), 9u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies nesting through the expression chain: on
 * ".{ .a = .{ .b = 1 } }" the outer element is an INIT_FIELD whose
 * value is itself a full NODE_TYPE_INIT_LIST (the value edge is a
 * complete read_expr), and the inner list's own element is another
 * INIT_FIELD ("b" = 1). The whole text is consumed in one call with
 * no diagnostics — the designated form nests through read_expr.
 */
TEST_F(TestReadInitList, NestedListAsFieldValueParsesWholeChain) {
  parser_t *parser = make_parser(".{ .a = .{ .b = 1 } }");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 21u);
  node_t *node = read_init_list(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_INIT_LIST);
  const node_t *outer_field = node_get_child(node, INIT_LIST_FIELD0);
  ASSERT_NE(outer_field, nullptr);
  EXPECT_EQ(node_get_type(outer_field), NODE_TYPE_INIT_FIELD);
  const node_t *outer_value = node_get_child(outer_field, INIT_FIELD_VALUE);
  ASSERT_NE(outer_value, nullptr);
  EXPECT_EQ(node_get_type(outer_value), NODE_TYPE_INIT_LIST)
      << "the '.{ .b = 1 }' value must parse as a nested list";
  const node_t *inner_field =
      node_get_child(outer_value, INIT_LIST_FIELD0);
  ASSERT_NE(inner_field, nullptr);
  EXPECT_EQ(node_get_type(inner_field), NODE_TYPE_INIT_FIELD);
  const node_t *inner_name = node_get_child(inner_field, INIT_FIELD_NAME);
  ASSERT_NE(inner_name, nullptr);
  EXPECT_TRUE(location_is(node_get_location(inner_name), "b"));
  const node_t *inner_value =
      node_get_child(inner_field, INIT_FIELD_VALUE);
  ASSERT_NE(inner_value, nullptr);
  EXPECT_TRUE(location_is(node_get_location(inner_value), "1"));
  EXPECT_TRUE(
      location_is(node_get_location(node), ".{ .a = .{ .b = 1 } }"));
  EXPECT_EQ(parser_get_position(parser), 21u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the missing-"{" recovery without a type: on ". ;" neither
 * the "{" check nor the prefix-level type read claims the ";", so the
 * rule reports exactly one "missing '{'" diagnostic, rewinds the
 * cursor to just after the "." (position 1, on the whitespace),
 * spans just the ".", leaves the type slot empty, and still returns
 * the node — the consumed "." guarantees progress.
 */
TEST_F(TestReadInitList, MissingOpenBraceAfterDotReportsAndRewinds) {
  parser_t *parser = make_parser(". ;");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\". ;\" must lex to SYMBOL, WHITESPACE, SYMBOL";
  node_t *node = read_init_list(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the consumed '.' guarantees progress, so the "
         "node must be returned";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_INIT_LIST);
  EXPECT_EQ(node_get_child(node, INIT_LIST_TYPE), nullptr)
      << "no type was read, so the type slot must stay empty";
  EXPECT_EQ(node_get_child(node, INIT_LIST_FIELD0), nullptr)
      << "no body was entered, so no element slot may exist";
  EXPECT_TRUE(location_is(node_get_location(node), "."))
      << "the recovery span must cover the '.' only";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing '{'");
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the cursor must rewind to just after the '.'";
  const token_t *offending = parser_peek(parser, 1);
  ASSERT_NE(offending, nullptr);
  EXPECT_TRUE(location_is(token_get_location(offending), ";"))
      << "the ';' that failed both probes must stay visible";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the missing-"{" recovery after a type: on ". Point 123"
 * the type "Point" is read but the lookahead is the NUMERIC (not
 * "{"), so the rule reports exactly one "missing '{'" diagnostic,
 * keeps the type attached in slot 0, spans ". Point" (the "." through
 * the kept type), rewinds the cursor to just after the type
 * (position 3, on the whitespace), and still returns the node.
 */
TEST_F(TestReadInitList, MissingOpenBraceAfterTypeReportsAndRewinds) {
  parser_t *parser = make_parser(". Point 123");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 5u)
      << "\". Point 123\" must lex to SYMBOL, WHITESPACE, IDENTIFIER, "
         "WHITESPACE, NUMERIC";
  node_t *node = read_init_list(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_INIT_LIST);
  const node_t *type = node_get_child(node, INIT_LIST_TYPE);
  ASSERT_NE(type, nullptr) << "the read type must stay attached";
  EXPECT_TRUE(location_is(node_get_location(type), "Point"));
  EXPECT_EQ(node_get_child(node, INIT_LIST_FIELD0), nullptr)
      << "no body was entered, so no element slot may exist";
  EXPECT_TRUE(location_is(node_get_location(node), ". Point"))
      << "the recovery span must end on the kept type";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing '{'");
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "the cursor must rewind to just after the type";
  const token_t *offending = parser_peek(parser, 1);
  ASSERT_NE(offending, nullptr);
  EXPECT_TRUE(location_is(token_get_location(offending), "123"))
      << "the '123' that failed the '{' check must stay visible";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the element-failure recovery keeps the elements gathered
 * so far: on ".{ 1, ; }" the first element "1" parses, but after the
 * comma the ";" matches neither read_init_field nor read_expr, so the
 * rule reports exactly one "unexpected token" diagnostic, keeps the
 * "1" attached in INIT_LIST_FIELD0, spans ".{ 1," (the recovery span
 * ends on the consumed comma), and rewinds the cursor to just after the
 * comma (position 5) — the ";" stays visible to the caller.
 */
TEST_F(TestReadInitList, ElementFailureKeepsEarlierElements) {
  parser_t *parser = make_parser(".{ 1, ; }");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 9u)
      << "\".{ 1, ; }\" must lex to SYMBOL, SYMBOL, WHITESPACE, "
         "NUMERIC, SYMBOL, WHITESPACE, SYMBOL, WHITESPACE, SYMBOL";
  node_t *node = read_init_list(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the list node must be returned despite the "
         "unreadable element";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_INIT_LIST);
  const node_t *element = node_get_child(node, INIT_LIST_FIELD0);
  ASSERT_NE(element, nullptr)
      << "the element gathered before the failure must stay attached";
  EXPECT_EQ(node_get_type(element), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_TRUE(location_is(node_get_location(element), "1"));
  EXPECT_EQ(node_get_child(node, INIT_LIST_FIELD0 + 1), nullptr)
      << "the failed element must leave no slot behind";
  EXPECT_TRUE(location_is(node_get_location(node), ".{ 1,"))
      << "the recovery span must end on the consumed comma";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the unexpected-token diagnostic must be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "unexpected token");
  EXPECT_EQ(parser_get_position(parser), 5u)
      << "the cursor must rewind to just after the comma";
  const token_t *offending = parser_peek(parser, 1);
  ASSERT_NE(offending, nullptr);
  EXPECT_TRUE(location_is(token_get_location(offending), ";"))
      << "the ';' that failed both element probes must stay visible";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the unclosed-list recovery: on ".{ 1 2" the element "1" is
 * kept but the lookahead is the NUMERIC "2" (neither "," nor "}"), so
 * the rule reports exactly one "missing '}'" diagnostic, keeps the
 * "1" attached, spans ".{ 1" (the "." through the kept element), and
 * rewinds the cursor to just after the element (position 4) — the
 * "2" stays visible to the caller.
 */
TEST_F(TestReadInitList, MissingCloseBraceKeepsElements) {
  parser_t *parser = make_parser(".{ 1 2");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 6u)
      << "\".{ 1 2\" must lex to SYMBOL, SYMBOL, WHITESPACE, NUMERIC, "
         "WHITESPACE, NUMERIC";
  node_t *node = read_init_list(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the list node must be returned despite the "
         "missing '}'";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_INIT_LIST);
  const node_t *element = node_get_child(node, INIT_LIST_FIELD0);
  ASSERT_NE(element, nullptr) << "the kept element must stay attached";
  EXPECT_EQ(node_get_type(element), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_TRUE(location_is(node_get_location(element), "1"));
  EXPECT_TRUE(location_is(node_get_location(node), ".{ 1"))
      << "the recovery span must end on the kept element";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing '}'");
  EXPECT_EQ(parser_get_position(parser), 4u)
      << "the cursor must rewind to just after the kept element";
  const token_t *offending = parser_peek(parser, 1);
  ASSERT_NE(offending, nullptr);
  EXPECT_TRUE(location_is(token_get_location(offending), "2"))
      << "the '2' that failed both closer checks must stay visible";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the no-match on a non-"." lookahead: on "1" (a NUMERIC at
 * the cursor) read_init_list returns NULL with the cursor unmoved and
 * no diagnostics — the rule must not claim tokens other than its own
 * "." entry, and the expression layer stays free to route the token
 * elsewhere.
 */
TEST_F(TestReadInitList, NoMatchOnNonDotTokenKeepsCursor) {
  parser_t *parser = make_parser("1");
  EXPECT_EQ(read_init_list(_allocator, parser), nullptr)
      << "only a '.' at the cursor may open the rule";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "a no-match must not move the cursor";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a no-match is not an error and must not report";
  delete_parser(&parser);
}

/**
 * Verifies the no-match at an exhausted stream: with the cursor
 * clamped to the token count (peek(0) NULL), read_init_list returns
 * NULL without crashing and the cursor stays at the clamped position —
 * the "." check must refuse before any peek is dereferenced.
 */
TEST_F(TestReadInitList, NoMatchAtEndOfStreamKeepsCursor) {
  parser_t *parser = make_parser(".{ 1 }");
  parser_next(parser, SIZE_MAX); // Clamp the cursor to the token count.
  const size_t clamped = parser_get_position(parser);
  EXPECT_EQ(parser_peek(parser, 0), nullptr)
      << "precondition: the stream must be exhausted";
  EXPECT_EQ(read_init_list(_allocator, parser), nullptr)
      << "an exhausted stream must not match";
  EXPECT_EQ(parser_get_position(parser), clamped);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the aborted entry short-circuit: after a rejected push
 * sets the abort flag, read_init_list on ".{ 1 }" (a source that
 * would otherwise fully match) returns NULL without consuming any
 * token and without reporting "missing '{'": the entry probe must
 * bail out before the "." branch is ever reached, and the only
 * diagnostic stays the depth guard's own.
 */
TEST_F(TestReadInitList, AbortedEntryShortCircuitsWithoutDiagnostic) {
  parser_t *parser = make_parser(".{ 1 }");
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_FALSE(parser_push_stack(parser, loc)) // depth 0: 0 + 1 >= 1
      << "the first push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_init_list(_allocator, parser), nullptr)
      << "an aborted parser must short-circuit at the list entry, "
         "even though the '.' would otherwise match";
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

/**
 * Verifies the B2 pin in the list context: a deeply nested value
 * inside a designated element hangs the depth budget and the abort
 * unwinds through BOTH keep-guards silently. A call value nests real
 * read-call edges, so ".{ .a = f(f(1)) }"'s measured minimal budget
 * must exceed ".{ .a = 1 }"'s. One unit below the measured budget the
 * guard rejects the deepest push inside the value and the abort must
 * unwind completely: read_init_list returns NULL, the parser ends
 * aborted, and the ONLY diagnostic is the depth guard's own — in
 * particular no "unexpected token" (the element-failure recovery)
 * may follow the abort: the keep guard returns from the rule before
 * the recovery branch can report. The counting allocator's TearDown
 * oracle then proves the partially built list node leaks nothing.
 */
TEST_F(TestReadInitList,
       DeepElementValueNestingAbortsSilentlyWithoutRecoveryDiagnostic) {
  const size_t minimal_plain = minimal_list_depth(".{ .a = 1 }");
  ASSERT_NE(minimal_plain, 0u)
      << "\".{ .a = 1 }\" must parse at some budget";
  const size_t minimal_nested = minimal_list_depth(".{ .a = f(f(1)) }");
  ASSERT_NE(minimal_nested, 0u)
      << "\".{ .a = f(f(1)) }\" must parse at some budget";
  EXPECT_GT(minimal_nested, minimal_plain)
      << "every nested call inside the element value must add guarded "
         "read-call edges";
  parser_t *parser = make_parser(".{ .a = f(f(1)) }");
  parser_set_max_depth(parser, minimal_nested - 1u);
  EXPECT_EQ(read_init_list(_allocator, parser), nullptr)
      << "one unit below the budget the whole chain must bubble as NULL";
  EXPECT_TRUE(parser_is_aborted(parser))
      << "the rejected push must have set the abort flag";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "the abort must stay silent: only the guard's own diagnostic, "
         "no \"unexpected token\" recovery may be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               ("expression nesting is too deep (limit is " +
                    std::to_string(minimal_nested - 1u) + ")")
                   .c_str());
  delete_parser(&parser); // Leak oracle runs in TearDown.
}

// Description: Unit tests for the unified cunion rule
//              (src/parser/cunion.c): read_cunion reads the shared
//              prefix "cunion" [name] and dispatches on the delimiter
//              that follows — "{" starts an implementation body
//              ("cunion" [name] "{" fields "}", the literal C union
//              form of the C-subset alignment, labeled
//              NODE_TYPE_CUNION_IMPL), ";" marks a declaration
//              ("cunion" name ";", relabeled NODE_TYPE_CUNION_DECLAR
//              via node_set_type with the ";" deliberately left
//              unconsumed for the statement layer, the mirror of the
//              cfunc/struct declaration forms; a nameless "cunion ;"
//              reports "missing name for cunion declaration" and
//              still returns the DECLAR node). Slot layout under
//              test: CUNION_NAME = 0 (the optional name
//              identifier; empty for an anonymous cunion),
//              CUNION_FIELD0 + i = 1 + i (the i-th member field
//              in source order; an empty body leaves the list
//              empty). The span runs from the "cunion" keyword to
//              the closing "}", and the rule does NOT require any
//              terminator after "}". Error recovery: a missing "{"
//              (also at end of stream right after the keyword — the
//              former NULL-deref crash) reports "missing '{' for
//              cunion", rewinds to just after what it kept (the name
//              when one was read, the keyword otherwise), and still
//              returns the node; a member that fails to parse
//              ("expected cunion member") rewinds to just before the
//              failed member and keeps the fields gathered so far,
//              while a field that recovers internally (e.g. a
//              missing ";") is kept as a member and the body loop
//              continues to its "}" — the "cunion { x: i32 }" nail.
//              A depth abort bubbles up as NULL through READ_NODE_KEEP
//              without a mid-state diagnostic, and the partially
//              built cunion node is released (leak oracle).
// Create: 2026-12-30
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/cunion.h"
#include "parser/field.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"
#include <cstdlib>
#include <string>

#include <gtest/gtest.h>

// The counting allocation hooks mirror the TestReadExprCall fixture:
// every block is tracked so TearDown can assert every parser/node/err
// block was released (delete_node + delete_parser leak oracle).
class TestReadCunionImpl : public ::testing::Test {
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

  // Finds the minimal max_depth at which read_cunion parses @p
  // src into a node (non-NULL on a non-aborted parser), scanning
  // budgets upward. Every scan iteration releases its parser and
  // node, so against the counting allocator this helper doubles as a
  // leak probe for every rejected budget below the minimum.
  size_t minimal_cunion_depth(const char *src) {
    for (size_t depth = 1; depth <= 128u; depth++) {
      parser_t *parser = create_parser(_allocator, "test.clx", src);
      parser_set_max_depth(parser, depth);
      node_t *node = read_cunion(_allocator, parser);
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

size_t TestReadCunionImpl::_live_blocks = 0;

/**
 * Verifies the named cunion with newline formatting:
 * "cunion u {\n  x: i32;\n  y: i32;\n}" parses into a
 * NODE_TYPE_CUNION_IMPL node with CUNION_NAME (slot 0) holding
 * the identifier "u", the fields in slots CUNION_FIELD0 + i
 * (slot 1 "x", slot 2 "y", each a full NODE_TYPE_FIELD with its own
 * name/type slots), no slot 3, a span covering the whole
 * newline-bearing text, everything consumed, and nothing reported.
 */
TEST_F(TestReadCunionImpl,
       NamedCunionWithNewlinesBuildsNameAndFieldSlots) {
  parser_t *parser = make_parser("cunion u {\n  x: i32;\n  y: i32;\n}");
  node_t *node = read_cunion(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the 'cunion' keyword at the cursor must match";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_CUNION_IMPL);
  const node_t *name = node_get_child(node, CUNION_NAME);
  ASSERT_NE(name, nullptr) << "the name 'u' must be attached in slot 0";
  EXPECT_EQ(node_get_type(name), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(name), "u"));
  const char *field_names[2] = {"x", "y"};
  for (size_t idx = 0; idx < 2u; idx++) {
    const node_t *field =
        node_get_child(node, CUNION_FIELD0 + idx);
    ASSERT_NE(field, nullptr) << "field " << idx << " must be attached";
    EXPECT_EQ(node_get_type(field), NODE_TYPE_FIELD)
        << "every member must be a full read_field product";
    const node_t *field_name = node_get_child(field, FIELD_NAME);
    ASSERT_NE(field_name, nullptr);
    EXPECT_TRUE(location_is(node_get_location(field_name),
                            field_names[idx]))
        << "field " << idx << " must keep its source order";
    const node_t *field_type = node_get_child(field, FIELD_TYPE);
    ASSERT_NE(field_type, nullptr);
    EXPECT_TRUE(location_is(node_get_location(field_type), "i32"));
  }
  EXPECT_EQ(node_get_child(node, CUNION_FIELD0 + 2), nullptr)
      << "a two-field cunion must have no third field slot";
  EXPECT_EQ(vec_get_size(node_get_children(node)), 3u)
      << "the cunion must hold the name and two field slots";
  EXPECT_TRUE(
      location_is(node_get_location(node), "cunion u {\n  x: i32;\n  y: i32;\n}"))
      << "the span must run from the keyword to the closing brace";
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the whole cunion including the '}' must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the anonymous cunion leaves the name slot empty: on
 * "cunion { x: i32; }" the lookahead after the keyword is "{" (not an
 * identifier), so CUNION_NAME (slot 0) stays NULL, the single
 * field sits in slot CUNION_FIELD0 (slot 1), the vector holds
 * exactly the one field slot, the span covers the whole text, and
 * everything is consumed with no diagnostics.
 */
TEST_F(TestReadCunionImpl, AnonymousCunionLeavesNameSlotEmpty) {
  parser_t *parser = make_parser("cunion { x: i32; }");
  node_t *node = read_cunion(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_CUNION_IMPL);
  EXPECT_EQ(node_get_child(node, CUNION_NAME), nullptr)
      << "an anonymous cunion must leave the name slot empty";
  const node_t *field = node_get_child(node, CUNION_FIELD0);
  ASSERT_NE(field, nullptr) << "the single field must sit in slot 1";
  EXPECT_EQ(node_get_type(field), NODE_TYPE_FIELD);
  const node_t *field_name = node_get_child(field, FIELD_NAME);
  ASSERT_NE(field_name, nullptr);
  EXPECT_TRUE(location_is(node_get_location(field_name), "x"));
  EXPECT_EQ(node_get_child(node, CUNION_FIELD0 + 1), nullptr);
  EXPECT_EQ(vec_get_size(node_get_children(node)), 2u)
      << "the cunion must hold the empty name hole plus the single "
         "field slot";
  EXPECT_TRUE(location_is(node_get_location(node), "cunion { x: i32; }"));
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)));
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the empty named body: on "cunion u {}" the body is empty
 * ("{" immediately followed by "}"), so the node holds only the name
 * "u" in slot 0, no field slots at all, the span covers "cunion u {}"
 * (keyword through the closing brace), everything is consumed, and
 * nothing is reported.
 */
TEST_F(TestReadCunionImpl, EmptyNamedBodyYieldsNoFieldSlots) {
  parser_t *parser = make_parser("cunion u {}");
  node_t *node = read_cunion(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_CUNION_IMPL);
  const node_t *name = node_get_child(node, CUNION_NAME);
  ASSERT_NE(name, nullptr);
  EXPECT_TRUE(location_is(node_get_location(name), "u"));
  EXPECT_EQ(node_get_child(node, CUNION_FIELD0), nullptr)
      << "an empty body must leave no field slot";
  EXPECT_EQ(vec_get_size(node_get_children(node)), 1u)
      << "the cunion must hold only the name slot";
  EXPECT_TRUE(location_is(node_get_location(node), "cunion u {}"));
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)));
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the three-field list grows its slots in source order: on
 * "cunion u { x: i32; y: i32; z: i32; }" the fields "x", "y", "z" sit
 * in slots 1, 2, 3 respectively (each a NODE_TYPE_FIELD whose type is
 * "i32"), slot 4 is empty, the vector holds the four slots (name +
 * three fields), and the whole input is consumed with no diagnostics.
 */
TEST_F(TestReadCunionImpl, ThreeFieldsGrowSlotsInSourceOrder) {
  parser_t *parser = make_parser("cunion u { x: i32; y: i32; z: i32; }");
  node_t *node = read_cunion(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_CUNION_IMPL);
  const char *field_names[3] = {"x", "y", "z"};
  for (size_t idx = 0; idx < 3u; idx++) {
    const node_t *field =
        node_get_child(node, CUNION_FIELD0 + idx);
    ASSERT_NE(field, nullptr) << "field " << idx << " must be attached";
    EXPECT_EQ(node_get_type(field), NODE_TYPE_FIELD);
    const node_t *field_name = node_get_child(field, FIELD_NAME);
    ASSERT_NE(field_name, nullptr);
    EXPECT_TRUE(location_is(node_get_location(field_name),
                            field_names[idx]))
        << "field " << idx << " must keep its source order";
  }
  EXPECT_EQ(node_get_child(node, CUNION_FIELD0 + 3), nullptr);
  EXPECT_EQ(vec_get_size(node_get_children(node)), 4u);
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the whole cunion must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies a field's internal recovery still closes the body: on
 * "cunion { x: i32 }" the member field parses but its ";" check finds
 * the "}", so read_field reports "missing ';' for field declaration"
 * and still returns its node; read_cunion keeps that recovered
 * node as a member (slot CUNION_FIELD0), the body loop sees the
 * "}" and closes normally — the cunion node spans the whole
 * "cunion { x: i32 }", everything is consumed, and exactly the one
 * field diagnostic is reported (never "expected cunion member").
 */
TEST_F(TestReadCunionImpl, FieldInternalRecoveryStillClosesBody) {
  parser_t *parser = make_parser("cunion { x: i32 }");
  node_t *node = read_cunion(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the cunion must parse: the field's recovery node is a legal "
         "member and the body still closes";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_CUNION_IMPL);
  const node_t *field = node_get_child(node, CUNION_FIELD0);
  ASSERT_NE(field, nullptr)
      << "the recovered field must be kept as a member";
  EXPECT_EQ(node_get_type(field), NODE_TYPE_FIELD);
  const node_t *field_name = node_get_child(field, FIELD_NAME);
  ASSERT_NE(field_name, nullptr);
  EXPECT_TRUE(location_is(node_get_location(field_name), "x"));
  EXPECT_TRUE(location_is(node_get_location(field), "x: i32"))
      << "the recovered field's span must end on its type";
  EXPECT_TRUE(location_is(node_get_location(node), "cunion { x: i32 }"))
      << "the cunion's span must cover through the closing brace";
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the '}' must be consumed by the cunion";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the field's missing-semicolon diagnostic";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing ';' for field declaration");
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the missing-brace recovery after a name: on "cunion x y"
 * the keyword and the name "x" are consumed but the lookahead is the
 * identifier "y" (not "{"), so the rule reports exactly one
 * "missing '{' for cunion" diagnostic, keeps the name attached, spans
 * "cunion x" (keyword through name), rewinds the cursor to just after
 * the name (position 3 — the rejected "y" stays visible), and still
 * returns the node.
 */
TEST_F(TestReadCunionImpl, MissingBraceAfterNameRewindsAfterName) {
  parser_t *parser = make_parser("cunion x y");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 5u)
      << "\"cunion x y\" must lex to KEYWORD, WHITESPACE, IDENTIFIER, "
         "WHITESPACE, IDENTIFIER";
  node_t *node = read_cunion(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the consumed keyword guarantees progress, so "
         "the node must be returned";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_CUNION_IMPL);
  const node_t *name = node_get_child(node, CUNION_NAME);
  ASSERT_NE(name, nullptr) << "the read name must stay attached";
  EXPECT_TRUE(location_is(node_get_location(name), "x"));
  EXPECT_TRUE(location_is(node_get_location(node), "cunion x"))
      << "the recovery span must end on the consumed name";
  EXPECT_EQ(node_get_child(node, CUNION_FIELD0), nullptr)
      << "no field may be gathered without a body";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing '{' for cunion");
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "the cursor must rewind to just after the name";
  const token_t *offending = parser_peek(parser, 1);
  ASSERT_NE(offending, nullptr);
  EXPECT_TRUE(location_is(token_get_location(offending), "y"))
      << "the 'y' that failed the '{' check must stay visible";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the missing-brace recovery at end of stream right after
 * the keyword: on "cunion" (the keyword is the last token, peek
 * beyond it NULL) the rule must NOT crash on the NULL lookahead — it
 * reports exactly one "missing '{' for cunion" diagnostic, leaves the
 * name slot empty, spans just "cunion", rewinds the cursor to just
 * after the keyword (position 1, the end of the 1-token stream), and
 * still returns the node. Regression nail for the former EOF NULL
 * dereference.
 */
TEST_F(TestReadCunionImpl, MissingBraceAtEndOfStreamAfterKeywordNoCrash) {
  parser_t *parser = make_parser("cunion");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "\"cunion\" must lex to a single KEYWORD";
  node_t *node = read_cunion(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the keyword consumed guarantees progress — "
         "and the EOF peek must be guarded, not dereferenced";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_CUNION_IMPL);
  EXPECT_EQ(node_get_child(node, CUNION_NAME), nullptr)
      << "no token follows the keyword, so the name slot stays empty";
  EXPECT_TRUE(location_is(node_get_location(node), "cunion"))
      << "the recovery span must cover the keyword only";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing '{' for cunion");
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the cursor rewinds to just after the keyword";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the missing-brace recovery at end of stream after a name:
 * on "cunion x" the name is read but the exhausted stream yields no
 * "{", so the rule reports "missing '{' for cunion", keeps the name
 * attached, spans "cunion x", and rewinds the cursor to just after
 * the name (position 3, the end of the 3-token stream).
 */
TEST_F(TestReadCunionImpl, MissingBraceAtEndOfStreamAfterName) {
  parser_t *parser = make_parser("cunion x");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"cunion x\" must lex to KEYWORD, WHITESPACE, IDENTIFIER";
  node_t *node = read_cunion(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_CUNION_IMPL);
  const node_t *name = node_get_child(node, CUNION_NAME);
  ASSERT_NE(name, nullptr);
  EXPECT_TRUE(location_is(node_get_location(name), "x"));
  EXPECT_TRUE(location_is(node_get_location(node), "cunion x"))
      << "the recovery span must end on the consumed name";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing '{' for cunion");
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "the cursor rewinds to just after the name, the stream's end";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the missing-brace recovery when the lookahead after the
 * keyword is neither an identifier nor "{": on "cunion 123" the
 * NUMERIC is skipped by the name branch (the slot stays empty) and
 * fails the "{" check, so the rule reports "missing '{' for cunion",
 * spans just "cunion", and rewinds the cursor to just after the
 * keyword (position 1) — the NUMERIC stays visible to the caller.
 */
TEST_F(TestReadCunionImpl, MissingBraceWithoutNameRewindsAfterKeyword) {
  parser_t *parser = make_parser("cunion 123");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"cunion 123\" must lex to KEYWORD, WHITESPACE, NUMERIC";
  node_t *node = read_cunion(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_CUNION_IMPL);
  EXPECT_EQ(node_get_child(node, CUNION_NAME), nullptr)
      << "a NUMERIC lookahead must not enter the name branch";
  EXPECT_TRUE(location_is(node_get_location(node), "cunion"))
      << "the recovery span must cover the keyword only";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing '{' for cunion");
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the cursor must rewind to just after the keyword";
  const token_t *offending = parser_peek(parser, 1);
  ASSERT_NE(offending, nullptr);
  EXPECT_TRUE(location_is(token_get_location(offending), "123"))
      << "the NUMERIC that failed the '{' check must stay visible";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the empty-body member failure: on "cunion { ; }" the body
 * is entered but the first member position is a ";" (not an
 * identifier), so read_field yields nothing and the rule reports
 * exactly one "expected cunion member" diagnostic, spans "cunion {"
 * (keyword through the open brace), rewinds the cursor to just after
 * the "{" (position 3), keeps no field, and still returns the node.
 */
TEST_F(TestReadCunionImpl, GarbageMemberReportsExpectedCunionMember) {
  parser_t *parser = make_parser("cunion { ; }");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 7u)
      << "\"cunion { ; }\" must lex to KEYWORD, WHITESPACE, SYMBOL, "
         "WHITESPACE, SYMBOL, WHITESPACE, SYMBOL";
  node_t *node = read_cunion(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the cunion node must be returned despite the "
         "unreadable member";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_CUNION_IMPL);
  EXPECT_EQ(node_get_child(node, CUNION_NAME), nullptr);
  EXPECT_EQ(node_get_child(node, CUNION_FIELD0), nullptr)
      << "no field was gathered, so no field slot may exist";
  EXPECT_TRUE(location_is(node_get_location(node), "cunion {"))
      << "the recovery span must end on the consumed '{'";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the expected-member diagnostic must be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "expected cunion member");
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "the cursor must rewind to just before the failed member "
         "(just after the '{')";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the member-failure recovery keeps the fields gathered so
 * far: on "cunion { x: i32; ; }" the first field parses whole, but
 * the next member position is a ";" so read_field yields nothing; the
 * rule reports exactly one "expected cunion member" diagnostic, keeps
 * the first field attached in slot CUNION_FIELD0, spans
 * "cunion {" (the recovery span ends on the open brace), and rewinds
 * the cursor to just before the failed member (position 11, right
 * after the first field's ";").
 */
TEST_F(TestReadCunionImpl, ExpectedMemberKeepsEarlierFields) {
  parser_t *parser = make_parser("cunion { x: i32; ; }");
  node_t *node = read_cunion(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_CUNION_IMPL);
  const node_t *field = node_get_child(node, CUNION_FIELD0);
  ASSERT_NE(field, nullptr)
      << "the field gathered before the failure must stay attached";
  EXPECT_EQ(node_get_type(field), NODE_TYPE_FIELD);
  const node_t *field_name = node_get_child(field, FIELD_NAME);
  ASSERT_NE(field_name, nullptr);
  EXPECT_TRUE(location_is(node_get_location(field_name), "x"));
  EXPECT_TRUE(location_is(node_get_location(node), "cunion {"))
      << "the recovery span must end on the open brace";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "expected cunion member");
  EXPECT_EQ(parser_get_position(parser), 9u)
      << "the cursor must rewind to just after the first field's ';' "
         "(before the whitespace the rule had skipped)";
  const token_t *offending = parser_peek(parser, 1);
  ASSERT_NE(offending, nullptr);
  EXPECT_TRUE(location_is(token_get_location(offending), ";"))
      << "the ';' that failed the member probe must stay visible";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the no-match on a non-"cunion" KEYWORD: on "true" (a
 * KEYWORD whose text differs) the keyword check fails on the text
 * compare, so read_cunion returns NULL with the cursor unmoved
 * and no diagnostics — the rule must not claim keyword tokens other
 * than its own.
 */
TEST_F(TestReadCunionImpl, NoMatchOnOtherKeywordKeepsCursor) {
  parser_t *parser = make_parser("true");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_KEYWORD)
      << "precondition: \"true\" must lex as a KEYWORD token";
  EXPECT_EQ(read_cunion(_allocator, parser), nullptr)
      << "only the \"cunion\" keyword may open the rule";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "a no-match must not move the cursor";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a no-match is not an error and must not report";
  delete_parser(&parser);
}

/**
 * Verifies the no-match at an exhausted stream: with the cursor
 * clamped to the token count (peek(0) NULL), read_cunion returns
 * NULL without crashing and the cursor stays at the clamped position
 * — the keyword check must refuse before any peek is dereferenced.
 */
TEST_F(TestReadCunionImpl, NoMatchAtEndOfStreamKeepsCursor) {
  parser_t *parser = make_parser("cunion { x: i32; }");
  parser_next(parser, SIZE_MAX); // Clamp the cursor to the token count.
  const size_t clamped = parser_get_position(parser);
  EXPECT_EQ(parser_peek(parser, 0), nullptr)
      << "precondition: the stream must be exhausted";
  EXPECT_EQ(read_cunion(_allocator, parser), nullptr)
      << "an exhausted stream must not match";
  EXPECT_EQ(parser_get_position(parser), clamped);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the aborted entry short-circuit: after a rejected push
 * sets the abort flag, read_cunion on "cunion" (a source that
 * would otherwise take the missing-brace recovery) returns NULL — not
 * the error-recovery node — without consuming any token and without
 * reporting "missing '{' for cunion": the entry probe must bail out
 * before the keyword branch is ever reached.
 */
TEST_F(TestReadCunionImpl, AbortedEntryShortCircuitsWithoutDiagnostic) {
  parser_t *parser = make_parser("cunion");
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_FALSE(parser_push_stack(parser, loc)) // depth 0: 0 + 1 >= 1
      << "the first push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_cunion(_allocator, parser), nullptr)
      << "an aborted parser must short-circuit at the cunion entry, "
         "even though the keyword would otherwise take error recovery";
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
         "\"missing '{' for cunion\" was reported";
  delete_parser(&parser);
}

/**
 * Verifies the mid-descent depth abort: a call type inside a member
 * field nests real read-call edges, so
 * "cunion { x: f(f(1)); }"'s measured minimal budget must exceed
 * "cunion { x: i32; }"'s (call nesting hangs depth). One unit below
 * the measured budget the guard rejects the deepest push inside the
 * field and the abort must unwind completely: read_cunion
 * returns NULL, the parser ends aborted, and the ONLY diagnostic is
 * the depth guard's own — in particular neither "expected cunion
 * member" nor any field recovery message may follow the abort (the
 * READ_NODE_KEEP edge returns from the rule before the recovery
 * branch can report). The counting allocator's TearDown oracle then
 * proves the partially built cunion node (and every field subtree)
 * leaks nothing.
 */
/**
 * Verifies the depth guard rejects the cunion's OWN guarded edge at
 * the member site: on "cunion { x" with max_depth 1 the keyword and
 * "{" are consumed without any push, so the very first push the rule
 * performs — the READ_NODE_KEEP(read_field) at the member position —
 * is rejected (depth 0: 0 + 1 >= 1). The rule must unwind through the
 * keep-guard: NULL is returned, the abort flag is set, the partially
 * built cunion node is released (leak oracle below), the cursor keeps
 * the consumption up to the "{", and the only diagnostic is the
 * guard's own — no "expected cunion member" may follow.
 */
TEST_F(TestReadCunionImpl, PushRejectionAtMemberEdgeUnwindsLeakFree) {
  parser_t *parser = make_parser("cunion { x");
  parser_set_max_depth(parser, 1);
  EXPECT_EQ(read_cunion(_allocator, parser), nullptr)
      << "the member-site push at depth 0 must be rejected and the "
         "rule must return NULL";
  EXPECT_TRUE(parser_is_aborted(parser))
      << "the rejected push must have set the abort flag";
  EXPECT_EQ(parser_get_position(parser), 4u)
      << "the keyword, the '{' and the skipped whitespace stay "
         "consumed; the cursor never advances past the rejected edge";
  const token_t *next = parser_peek(parser, 0);
  ASSERT_NE(next, nullptr);
  EXPECT_TRUE(location_is(token_get_location(next), "x"))
      << "the member identifier must stay unconsumed";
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
 * Verifies the depth guard rejects the cunion's own guarded edge at
 * the name site: on "cunion x" with max_depth 1 the keyword is
 * consumed without any push, the "x" lookahead enters the name
 * branch, and the READ_NODE_KEEP(read_literal_identifier) push is
 * rejected at depth 0. The keep-guard must release the half-built
 * cunion and return NULL with the abort flag set and the cursor still
 * before the unconsumed "x".
 */
TEST_F(TestReadCunionImpl, PushRejectionAtNameEdgeUnwindsLeakFree) {
  parser_t *parser = make_parser("cunion x");
  parser_set_max_depth(parser, 1);
  EXPECT_EQ(read_cunion(_allocator, parser), nullptr)
      << "the name-site push at depth 0 must be rejected and the rule "
         "must return NULL";
  EXPECT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "only the keyword and the skipped whitespace are consumed; "
         "the 'x' stays unconsumed";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "only the guard's own diagnostic may be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "expression nesting is too deep (limit is 1)");
  delete_parser(&parser); // Leak oracle runs in TearDown.
}

TEST_F(TestReadCunionImpl,
       CallTypeNestingHangsDepthAndAbortsSilentlyLeakFree) {
  const size_t minimal_plain =
      minimal_cunion_depth("cunion { x: i32; }");
  ASSERT_NE(minimal_plain, 0u)
      << "\"cunion { x: i32; }\" must parse at some budget";
  const size_t minimal_nested =
      minimal_cunion_depth("cunion { x: f(f(1)); }");
  ASSERT_NE(minimal_nested, 0u)
      << "\"cunion { x: f(f(1)); }\" must parse at some budget";
  EXPECT_GT(minimal_nested, minimal_plain)
      << "every nested call inside the member type must add guarded "
         "read-call edges";
  parser_t *parser = make_parser("cunion { x: f(f(1)); }");
  parser_set_max_depth(parser, minimal_nested - 1u);
  EXPECT_EQ(read_cunion(_allocator, parser), nullptr)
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
 * Verifies the declaration form of the unified rule: on "cunion tag;"
 * the keyword and the name are read, the following ";" passes the
 * dispatch check, and the node is relabeled to NODE_TYPE_CUNION_DECLAR
 * — with the name identifier "tag" attached in CUNION_NAME (slot 0),
 * no member slot (a declaration has no body), a span covering exactly
 * "cunion tag" (keyword through name — the ";" is not part of the
 * node), the cursor parked ON the unconsumed ";" (the check is the
 * dispatch condition itself, the cfunc/struct-DECLAR invariant), and
 * no diagnostics — a well-formed declaration is not an error.
 */
TEST_F(TestReadCunionImpl, DeclarationFormRelabelsAndParksOnSemicolon) {
  parser_t *parser = make_parser("cunion tag;");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 4u)
      << "\"cunion tag;\" must lex to KEYWORD, WHITESPACE, IDENTIFIER, "
         "SYMBOL (the lexer drops the whitespace between the identifier "
         "and the ';')";
  node_t *node = read_cunion(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the 'cunion' keyword at the cursor must match";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_CUNION_DECLAR)
      << "the passing ';' check must relabel the initial IMPL node to "
         "the DECLAR form";
  const node_t *name = node_get_child(node, CUNION_NAME);
  ASSERT_NE(name, nullptr) << "the declaration's name must be attached";
  EXPECT_EQ(node_get_type(name), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(name), "tag"));
  EXPECT_EQ(node_get_child(node, CUNION_FIELD0), nullptr)
      << "a declaration has no body, so no member slot may exist";
  EXPECT_EQ(vec_get_size(node_get_children(node)), 1u)
      << "the DECLAR node must hold only the name slot";
  EXPECT_TRUE(location_is(node_get_location(node), "cunion tag"))
      << "the span must cover the keyword and name, not the ';'";
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "the cursor must be parked on the unconsumed ';'";
  const token_t *semi = parser_peek(parser, 0);
  ASSERT_NE(semi, nullptr);
  EXPECT_TRUE(location_is(token_get_location(semi), ";"))
      << "the ';' must stay visible for the statement layer to consume";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a well-formed declaration must not report";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the nameless-declaration recovery: on "cunion ;" the ";"
 * lookahead takes the declaration branch but the name slot is empty,
 * so the rule reports exactly one "missing name for cunion
 * declaration" diagnostic and STILL returns the relabeled
 * NODE_TYPE_CUNION_DECLAR node — the consumed keyword guarantees
 * progress. The node spans just "cunion" (nothing beyond the keyword
 * was kept), the name slot is NULL, and the cursor is parked on the
 * unconsumed ";" exactly like the named declaration.
 */
TEST_F(TestReadCunionImpl, NamelessDeclarationReportsButStillReturns) {
  parser_t *parser = make_parser("cunion ;");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"cunion ;\" must lex to KEYWORD, WHITESPACE, SYMBOL";
  node_t *node = read_cunion(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the shape matches, so the DECLAR node must be "
         "returned despite the missing name";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_CUNION_DECLAR);
  EXPECT_EQ(node_get_child(node, CUNION_NAME), nullptr)
      << "no identifier was read, so the name slot must stay empty";
  EXPECT_EQ(vec_get_size(node_get_children(node)), 0u);
  EXPECT_TRUE(location_is(node_get_location(node), "cunion"))
      << "the recovery span must cover the keyword only";
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the cursor must be parked on the unconsumed ';'";
  const token_t *semi = parser_peek(parser, 0);
  ASSERT_NE(semi, nullptr);
  EXPECT_TRUE(location_is(token_get_location(semi), ";"));
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the missing-name diagnostic must be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "missing name for cunion declaration");
  delete_node(&node);
  delete_parser(&parser);
}

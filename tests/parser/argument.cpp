// Description: Unit tests for the named-parameter rule
//              (src/parser/argument.c): read_argument reads
//              "name: type" with a zero-consume probe — the
//              identifier is read first, then the ":" delimiter is
//              demanded; on either miss the node is deleted, the
//              cursor is rewound to the entry position, and NULL is
//              returned (the cfunc parameter loop falls back to its
//              anonymous-type arm). Slot layout under test:
//              ARGUMENT_NAME = 0 (the identifier child),
//              ARGUMENT_TYPE = 1 (the parameter type child). A missing
//              type after the ":" recovers with the diagnostic
//              "missing type for argument" and still returns the node.
//              A depth abort bubbles up as NULL through READ_NODE /
//              READ_NODE_KEEP without a mid-state diagnostic.
// Create: 2026-12-31
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/argument.h"
#include "parser/expr_prefix.h"
#include "parser/literal_identifier.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"
#include <cstdlib>

#include <gtest/gtest.h>

// The counting allocation hooks mirror the TestReadCunionImpl fixture:
// every block is tracked so TearDown can assert every parser/node/err
// block was released (delete_node + delete_parser leak oracle) — in
// particular the probe node that the no-match arm deletes.
class TestReadArgument : public ::testing::Test {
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

size_t TestReadArgument::_live_blocks = 0;

/**
 * Verifies the legal named parameter: on "x: i32" read_argument
 * returns a NODE_TYPE_ARGUMENT node whose ARGUMENT_NAME slot (0)
 * holds the identifier "x", whose ARGUMENT_TYPE slot (1) holds the
 * type expression "i32" (parsed through read_expr_prefix), whose span
 * covers the whole "x: i32", whose children vector holds exactly the
 * two slots, everything is consumed, and no diagnostic is reported.
 */
TEST_F(TestReadArgument, NameColonTypeBuildsBothSlots) {
  parser_t *parser = make_parser("x: i32");
  node_t *node = read_argument(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "\"name: type\" is the rule's own shape and must match";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_ARGUMENT);
  const node_t *name = node_get_child(node, ARGUMENT_NAME);
  ASSERT_NE(name, nullptr) << "the identifier 'x' must sit in slot 0";
  EXPECT_EQ(node_get_type(name), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(name), "x"));
  const node_t *type = node_get_child(node, ARGUMENT_TYPE);
  ASSERT_NE(type, nullptr) << "the type 'i32' must sit in slot 1";
  EXPECT_TRUE(location_is(node_get_location(type), "i32"));
  EXPECT_EQ(vec_get_size(node_get_children(node)), 2u)
      << "the argument must hold exactly the name and type slots";
  EXPECT_TRUE(location_is(node_get_location(node), "x: i32"))
      << "the span must run from the name to the type's end";
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the whole \"name: type\" must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies whitespace tolerance around the delimiter: on "x : i32"
 * (space before the ':' and inside the type) the probe still demands
 * and finds the ":" after skipping the whitespace, and the node parses
 * exactly like the tight form — both slots filled, full span, all
 * tokens consumed, no diagnostics.
 */
TEST_F(TestReadArgument, SpacedColonStillMatches) {
  parser_t *parser = make_parser("x : i32");
  node_t *node = read_argument(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "whitespace between the name and the ':' must not break the "
         "probe";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_ARGUMENT);
  const node_t *name = node_get_child(node, ARGUMENT_NAME);
  ASSERT_NE(name, nullptr);
  EXPECT_TRUE(location_is(node_get_location(name), "x"));
  const node_t *type = node_get_child(node, ARGUMENT_TYPE);
  ASSERT_NE(type, nullptr);
  EXPECT_TRUE(location_is(node_get_location(type), "i32"));
  EXPECT_TRUE(location_is(node_get_location(node), "x : i32"));
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)));
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the zero-consume probe's no-match rewind: on "x y" the
 * identifier "x" is read but the lookahead after it is another
 * identifier (no ":"), so the rule deletes the probe node, rewinds
 * the cursor to the entry position (0), and returns NULL with no
 * diagnostic — the caller must stay free to try its anonymous-type
 * arm at the original position. The TearDown leak oracle proves the
 * deleted probe node did not leak.
 */
TEST_F(TestReadArgument, IdentifierWithoutColonReturnsNullAndRewinds) {
  parser_t *parser = make_parser("x y");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"x y\" must lex to IDENTIFIER, WHITESPACE, IDENTIFIER";
  EXPECT_EQ(read_argument(_allocator, parser), nullptr)
      << "an identifier without the ':' delimiter is a no-match";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "the cursor must rewind to the entry position so the caller "
         "can retry at the same spot";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a no-match is not an error and must not report";
  delete_parser(&parser);
}

/**
 * Verifies the no-match when nothing identifier-like is at the
 * cursor: on "123" the read_literal_identifier probe fails before any
 * node is created, so the rule returns NULL, the cursor stays at 0
 * and no diagnostic is reported.
 */
TEST_F(TestReadArgument, NonIdentifierNoMatchKeepsCursor) {
  parser_t *parser = make_parser("123");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  EXPECT_EQ(read_argument(_allocator, parser), nullptr)
      << "a NUMERIC must not open the named-parameter rule";
  EXPECT_EQ(parser_get_position(parser), 0u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the missing-type recovery: on "x: ;" the delimiter is
 * consumed but read_expr_prefix fails at the ";", so the rule rewinds
 * to just after the consumed ":" (the ";" stays visible to the
 * caller) and recovers with exactly one "missing type for argument"
 * diagnostic while still returning the NODE_TYPE_ARGUMENT node whose
 * span ends at the ":", with the name "x" attached in slot 0 and an
 * empty type slot.
 */
TEST_F(TestReadArgument, MissingTypeReportsAndReturnsNode) {
  parser_t *parser = make_parser("x: ;");
  node_t *node = read_argument(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the consumed name and ':' guarantee "
         "progress, so the node must be returned";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_ARGUMENT);
  const node_t *name = node_get_child(node, ARGUMENT_NAME);
  ASSERT_NE(name, nullptr) << "the name read before the failure stays";
  EXPECT_TRUE(location_is(node_get_location(name), "x"));
  EXPECT_EQ(node_get_child(node, ARGUMENT_TYPE), nullptr)
      << "no type parsed, so the type slot must stay empty";
  EXPECT_TRUE(location_is(node_get_location(node), "x:"))
      << "the recovery span must end at the consumed ':'";
  const token_t *offending = parser_peek(parser, 1);
  ASSERT_NE(offending, nullptr);
  EXPECT_TRUE(location_is(token_get_location(offending), ";"))
      << "the ';' that failed the type probe must stay visible";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the missing-type diagnostic must be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing type for argument");
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the aborted entry short-circuit: with max_depth 1 the very
 * first push read_argument performs (the READ_NODE around
 * read_literal_identifier at depth 0) is rejected by the depth guard,
 * the abort flag is set, and the rule returns NULL with the cursor
 * unmoved and exactly the guard's own diagnostic — no secondary
 * "missing type for argument" may follow the abort.
 */
TEST_F(TestReadArgument, AbortedEntryShortCircuitsWithoutDiagnostic) {
  parser_t *parser = make_parser("x: i32");
  parser_set_max_depth(parser, 1);
  EXPECT_EQ(read_argument(_allocator, parser), nullptr)
      << "the identifier probe's push at depth 0 must be rejected and "
         "the rule must return NULL";
  EXPECT_TRUE(parser_is_aborted(parser))
      << "the rejected push must have set the abort flag";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "the aborted short-circuit must not consume any token";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "no secondary diagnostic may join the guard's own";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "expression nesting is too deep (limit is 1)");
  delete_parser(&parser); // Leak oracle runs in TearDown.
}

/**
 * Verifies the entry probe short-circuits when the parser is ALREADY
 * aborted before read_argument is called: after a rejected manual
 * push sets the abort flag (max_depth 1), read_argument on "x: i32"
 * returns NULL from the entry guard without consuming any token, and
 * the only diagnostic stays the depth guard's own — no probe node is
 * created and no "missing type for argument" may follow the abort.
 */
TEST_F(TestReadArgument, AbortedBeforeEntryShortCircuitsAtProbe) {
  parser_t *parser = make_parser("x: i32");
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  ASSERT_FALSE(parser_push_stack(parser, token_get_location(token)))
      << "the manual push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_argument(_allocator, parser), nullptr)
      << "an already-aborted parser must short-circuit at the entry "
         "probe, before the identifier is ever read";
  EXPECT_EQ(parser_get_position(parser), 0u);
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "no secondary diagnostic may join the guard's own";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "expression nesting is too deep (limit is 1)");
  delete_parser(&parser); // Leak oracle runs in TearDown.
}

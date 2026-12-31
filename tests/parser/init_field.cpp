// Description: Unit tests for the named initializer field rule
//              (src/parser/init_field.c): read_init_field reads
//              "." name "=" expr — one designated-initializer
//              element of an initializer list. Slot layout under
//              test: INIT_FIELD_NAME = 0 (the field name
//              identifier), INIT_FIELD_VALUE = 1 (the value
//              expression, a full read_expr through the
//              READ_NODE_KEEP guard so the depth guard covers the
//              value subtree and a depth abort bubbles up as NULL
//              instead of being mistaken for a missing value — the
//              B2 production fix this suite pins). The span runs
//              from the "." to the value's end. Error recovery
//              always rewinds to just after what it kept and still
//              returns the node (the consumed "." guarantees
//              progress): a missing name reports "unexpected token",
//              a missing "=" reports "missing '='", and a missing
//              value reports "unexpected token". A depth abort is
//              silent: the only diagnostic is the depth guard's own.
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
// leak oracle) — including the half-built field node released by
// READ_NODE_KEEP's abort path.
class TestReadInitField : public ::testing::Test {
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

  // Finds the minimal max_depth at which read_init_field parses @p
  // src into a node (non-NULL on a non-aborted parser), scanning
  // budgets upward. Every scan iteration releases its parser and
  // node, so against the counting allocator this helper doubles as a
  // leak probe for every rejected budget below the minimum.
  size_t minimal_field_depth(const char *src) {
    for (size_t depth = 1; depth <= 128u; depth++) {
      parser_t *parser = create_parser(_allocator, "test.clx", src);
      parser_set_max_depth(parser, depth);
      node_t *node = read_init_field(_allocator, parser);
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

size_t TestReadInitField::_live_blocks = 0;

/**
 * Verifies the full match: on ".x = 1" read_init_field returns a
 * NODE_TYPE_INIT_FIELD node with the identifier "x" in
 * INIT_FIELD_NAME (slot 0), the numeric "1" in INIT_FIELD_VALUE
 * (slot 1), a span covering the whole ".x = 1" (the "." through the
 * value's end), everything consumed, and no diagnostics.
 */
TEST_F(TestReadInitField, FullMatchBuildsNameAndValueSlots) {
  parser_t *parser = make_parser(".x = 1");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 6u)
      << "\".x = 1\" must lex to SYMBOL, IDENTIFIER, WHITESPACE, "
         "SYMBOL, WHITESPACE, NUMERIC";
  node_t *node = read_init_field(_allocator, parser);
  ASSERT_NE(node, nullptr) << "the '.' at the cursor must match";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_INIT_FIELD);
  const node_t *name = node_get_child(node, INIT_FIELD_NAME);
  ASSERT_NE(name, nullptr) << "the name 'x' must be attached in slot 0";
  EXPECT_EQ(node_get_type(name), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(name), "x"));
  const node_t *value = node_get_child(node, INIT_FIELD_VALUE);
  ASSERT_NE(value, nullptr) << "the value '1' must be attached in slot 1";
  EXPECT_EQ(node_get_type(value), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_TRUE(location_is(node_get_location(value), "1"));
  EXPECT_EQ(vec_get_size(node_get_children(node)), 2u)
      << "the field must hold exactly the name and value slots";
  EXPECT_TRUE(location_is(node_get_location(node), ".x = 1"))
      << "the span must run from the '.' to the value's end";
  EXPECT_EQ(parser_get_position(parser), 6u)
      << "the whole field must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the value is a full read_expr, so a nested initializer
 * list parses as the value: on ".a = .{ 1 }" the value slot holds a
 * NODE_TYPE_INIT_LIST node with the positional element "1" in its
 * INIT_LIST_FIELD0 slot, the field's span covers the whole text, and
 * everything is consumed with no diagnostics — the value edge lets
 * any value-layer expression through (the designated list nests
 * through the expression chain).
 */
TEST_F(TestReadInitField, NestedListValueParsesThroughExpr) {
  parser_t *parser = make_parser(".a = .{ 1 }");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 11u)
      << "\".a = .{ 1 }\" must lex to SYMBOL, IDENTIFIER, WHITESPACE, "
         "SYMBOL, WHITESPACE, SYMBOL, SYMBOL, WHITESPACE, NUMERIC, "
         "WHITESPACE, SYMBOL";
  node_t *node = read_init_field(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_INIT_FIELD);
  const node_t *value = node_get_child(node, INIT_FIELD_VALUE);
  ASSERT_NE(value, nullptr);
  EXPECT_EQ(node_get_type(value), NODE_TYPE_INIT_LIST)
      << "the '.{ 1 }' value must parse as a nested initializer list";
  const node_t *element = node_get_child(value, INIT_LIST_FIELD0);
  ASSERT_NE(element, nullptr) << "the nested list's element must be kept";
  EXPECT_EQ(node_get_type(element), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_TRUE(location_is(node_get_location(element), "1"));
  EXPECT_TRUE(location_is(node_get_location(node), ".a = .{ 1 }"))
      << "the field's span must run through the nested list's '}'";
  EXPECT_EQ(parser_get_position(parser), 11u)
      << "the whole field including the nested list must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the missing-name recovery: on ". 123" the identifier read
 * after the "." fails on the NUMERIC, so the rule reports exactly one
 * "unexpected token" diagnostic, rewinds the cursor to just after the
 * "." (position 1, on the whitespace), spans just the ".", leaves
 * both slots empty, and still returns the node — the consumed "."
 * guarantees progress.
 */
TEST_F(TestReadInitField, MissingNameReportsUnexpectedToken) {
  parser_t *parser = make_parser(". 123");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\". 123\" must lex to SYMBOL, WHITESPACE, NUMERIC";
  node_t *node = read_init_field(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the consumed '.' guarantees progress, so the "
         "node must be returned";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_INIT_FIELD);
  EXPECT_EQ(node_get_child(node, INIT_FIELD_NAME), nullptr)
      << "no name was read, so the name slot must stay empty";
  EXPECT_EQ(node_get_child(node, INIT_FIELD_VALUE), nullptr)
      << "no '=' was reached, so the value slot must stay empty";
  EXPECT_TRUE(location_is(node_get_location(node), "."))
      << "the recovery span must cover the '.' only";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "unexpected token");
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the cursor must rewind to just after the '.'";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the missing-"=" recovery: on ".x 1" the name "x" is read
 * but the lookahead is the NUMERIC "1" (not "="), so the rule reports
 * exactly one "missing '='" diagnostic, keeps the name attached,
 * spans ".x" (the "." through the kept name), rewinds the cursor to
 * just after the name (position 2, on the whitespace), and still
 * returns the node.
 */
TEST_F(TestReadInitField, MissingEqualsReportsMissingEquals) {
  parser_t *parser = make_parser(".x 1");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 4u)
      << "\".x 1\" must lex to SYMBOL, IDENTIFIER, WHITESPACE, NUMERIC";
  node_t *node = read_init_field(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_INIT_FIELD);
  const node_t *name = node_get_child(node, INIT_FIELD_NAME);
  ASSERT_NE(name, nullptr) << "the read name must stay attached";
  EXPECT_TRUE(location_is(node_get_location(name), "x"));
  EXPECT_EQ(node_get_child(node, INIT_FIELD_VALUE), nullptr)
      << "no '=' was consumed, so the value slot must stay empty";
  EXPECT_TRUE(location_is(node_get_location(node), ".x"))
      << "the recovery span must end on the kept name";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing '='");
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the cursor must rewind to just after the name";
  const token_t *offending = parser_peek(parser, 1);
  ASSERT_NE(offending, nullptr);
  EXPECT_TRUE(location_is(token_get_location(offending), "1"))
      << "the '1' that failed the '=' check must stay visible";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the missing-value recovery at end of stream: on ".x =" the
 * "=" is consumed but the exhausted stream yields no expression, so
 * the rule reports exactly one "unexpected token" diagnostic, keeps
 * the name attached, spans ".x =" (the "." through the consumed "="),
 * rewinds the cursor to just after the "=" (position 4, the end of
 * the 4-token stream), and still returns the node.
 */
TEST_F(TestReadInitField, MissingValueAtEndOfStreamReportsUnexpectedToken) {
  parser_t *parser = make_parser(".x =");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 4u)
      << "\".x =\" must lex to SYMBOL, IDENTIFIER, WHITESPACE, SYMBOL";
  node_t *node = read_init_field(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_INIT_FIELD);
  const node_t *name = node_get_child(node, INIT_FIELD_NAME);
  ASSERT_NE(name, nullptr);
  EXPECT_TRUE(location_is(node_get_location(name), "x"));
  EXPECT_EQ(node_get_child(node, INIT_FIELD_VALUE), nullptr)
      << "no value was read, so the value slot must stay empty";
  EXPECT_TRUE(location_is(node_get_location(node), ".x ="))
      << "the recovery span must end on the consumed '='";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "unexpected token");
  EXPECT_EQ(parser_get_position(parser), 4u)
      << "the cursor must rewind to just after the '=' (the stream's "
         "end)";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the no-match on a non-"." lookahead: on "x = 1" (an
 * IDENTIFIER at the cursor) read_init_field returns NULL with the
 * cursor unmoved and no diagnostics — the rule must not claim tokens
 * other than its own "." entry.
 */
TEST_F(TestReadInitField, NoMatchOnNonDotTokenKeepsCursor) {
  parser_t *parser = make_parser("x = 1");
  EXPECT_EQ(read_init_field(_allocator, parser), nullptr)
      << "only a '.' at the cursor may open the rule";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "a no-match must not move the cursor";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a no-match is not an error and must not report";
  delete_parser(&parser);
}

/**
 * Verifies the no-match at an exhausted stream: with the cursor
 * clamped to the token count (peek(0) NULL), read_init_field returns
 * NULL without crashing and the cursor stays at the clamped position —
 * the "." check must refuse before any peek is dereferenced.
 */
TEST_F(TestReadInitField, NoMatchAtEndOfStreamKeepsCursor) {
  parser_t *parser = make_parser(".x = 1");
  parser_next(parser, SIZE_MAX); // Clamp the cursor to the token count.
  const size_t clamped = parser_get_position(parser);
  EXPECT_EQ(parser_peek(parser, 0), nullptr)
      << "precondition: the stream must be exhausted";
  EXPECT_EQ(read_init_field(_allocator, parser), nullptr)
      << "an exhausted stream must not match";
  EXPECT_EQ(parser_get_position(parser), clamped);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the aborted entry short-circuit: after a rejected push
 * sets the abort flag, read_init_field on ".x = 1" (a source that
 * would otherwise fully match) returns NULL without consuming any
 * token and without reporting "unexpected token": the entry probe
 * must bail out before the "." branch is ever reached, and the only
 * diagnostic stays the depth guard's own.
 */
TEST_F(TestReadInitField, AbortedEntryShortCircuitsWithoutDiagnostic) {
  parser_t *parser = make_parser(".x = 1");
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_FALSE(parser_push_stack(parser, loc)) // depth 0: 0 + 1 >= 1
      << "the first push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_init_field(_allocator, parser), nullptr)
      << "an aborted parser must short-circuit at the field entry, "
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
 * Verifies the B2 pin: the value is read through READ_NODE_KEEP, so
 * deep nesting in the value position hangs the depth budget and the
 * abort bubbles up SILENTLY. A call value nests real read-call edges,
 * so ".x = f(f(1))"'s measured minimal budget must exceed ".x = 1"'s.
 * One unit below the measured budget the guard rejects the deepest
 * push inside the value and the abort must unwind completely:
 * read_init_field returns NULL, the parser ends aborted, and the ONLY
 * diagnostic is the depth guard's own — in particular no "unexpected
 * token" (the missing-value recovery) may follow the abort: the keep
 * guard returns from the rule before the recovery branch can report.
 * The counting allocator's TearDown oracle then proves the partially
 * built field node leaks nothing (the keep-guards released it).
 */
TEST_F(TestReadInitField,
       DeepValueNestingAbortsSilentlyWithoutRecoveryDiagnostic) {
  const size_t minimal_plain = minimal_field_depth(".x = 1");
  ASSERT_NE(minimal_plain, 0u)
      << "\".x = 1\" must parse at some budget";
  const size_t minimal_nested = minimal_field_depth(".x = f(f(1))");
  ASSERT_NE(minimal_nested, 0u)
      << "\".x = f(f(1))\" must parse at some budget";
  EXPECT_GT(minimal_nested, minimal_plain)
      << "every nested call inside the value must add guarded "
         "read-call edges";
  parser_t *parser = make_parser(".x = f(f(1))");
  parser_set_max_depth(parser, minimal_nested - 1u);
  EXPECT_EQ(read_init_field(_allocator, parser), nullptr)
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

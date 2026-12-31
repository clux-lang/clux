// Description: Unit tests for the member-field rule
//              (src/parser/field.c): read_field reads "name ':' type ';'"
//              — an identifier name, a colon, a prefix-level type
//              expression, and a closing semicolon that IS consumed
//              (the span ends on the ";", the cursor sits after it —
//              the regression pin for the non-consuming ";"
//              closers). The type is read with read_expr_prefix, so
//              the postfix layer runs inside a type (a call type
//              "f(a)" parses whole) while binary operators never
//              drag the scan past the member ("x: i32; y: i32;"
//              yields two independent fields). The type layer also
//              reaches the pointer rule through the value arm, so
//              "x: *i32;" parses the pointer type whole and
//              "x: *;" takes the pointer rule's own missing-type
//              recovery (the field layer stays silent: the diagnosis
//              transfers to the pointer). Error recovery: a missing ":"
//              rewinds to just after the name, a missing type
//              rewinds to just after the ":", and a missing ";"
//              rewinds to just after the type (the token that
//              stopped the scan — e.g. the "}" of the enclosing
//              aggregate — stays visible to the caller); each
//              reports its exact message and still returns the node.
//              A depth abort bubbles up as NULL through READ_NODE_KEEP
//              (both the entry identifier read and the type read)
//              without any mid-state diagnostic, and the half-built
//              field node is released (leak oracle).
// Create: 2026-12-30
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/expr_call.h"
#include "parser/field.h"
#include "parser/node.h"
#include "parser/pointer.h"
#include "parser/parser.h"
#include "parser/token.h"
#include <cstdlib>
#include <string>

#include <gtest/gtest.h>

// The counting allocation hooks mirror the TestReadExprCall fixture:
// every block is tracked so TearDown can assert every parser/node/err
// block was released (delete_node + delete_parser leak oracle).
class TestReadField : public ::testing::Test {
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

  // Finds the minimal max_depth at which read_field parses @p src into
  // a node (non-NULL on a non-aborted parser), scanning budgets upward.
  // The abort-side test uses the found minimum minus one. Every scan
  // iteration releases its parser and node, so against the counting
  // allocator this helper doubles as a leak probe for every rejected
  // budget below the minimum.
  size_t minimal_field_depth(const char *src) {
    for (size_t depth = 1; depth <= 128u; depth++) {
      parser_t *parser = create_parser(_allocator, "test.clx", src);
      parser_set_max_depth(parser, depth);
      node_t *node = read_field(_allocator, parser);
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

size_t TestReadField::_live_blocks = 0;

/**
 * Verifies the happy path "x: i32;": the rule returns a
 * NODE_TYPE_FIELD node, FIELD_NAME (slot 0) holds the identifier "x",
 * FIELD_TYPE (slot 1) holds the type "i32" as a
 * NODE_TYPE_LITERAL_IDENTIFIER, the span covers exactly "x: i32;",
 * the closing ";" IS consumed (the cursor sits after it, at the token
 * count — the regression pin for the non-consuming ";" bug), and
 * nothing is reported.
 */
TEST_F(TestReadField, SimpleFieldFillsNameAndTypeSlotsAndConsumesSemicolon) {
  parser_t *parser = make_parser("x: i32;");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 5u)
      << "\"x: i32;\" must lex to IDENTIFIER, SYMBOL, WHITESPACE, "
         "KEYWORD, SYMBOL";
  node_t *node = read_field(_allocator, parser);
  ASSERT_NE(node, nullptr) << "an identifier at the cursor must match";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_FIELD);
  const node_t *name = node_get_child(node, FIELD_NAME);
  ASSERT_NE(name, nullptr) << "the name slot must be filled";
  EXPECT_EQ(node_get_type(name), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(name), "x"));
  const node_t *type = node_get_child(node, FIELD_TYPE);
  ASSERT_NE(type, nullptr) << "the type slot must be filled";
  EXPECT_EQ(node_get_type(type), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(type), "i32"));
  EXPECT_EQ(vec_get_size(node_get_children(node)), 2u)
      << "the field must hold exactly the name and type slots";
  EXPECT_TRUE(location_is(node_get_location(node), "x: i32;"))
      << "the span must end on the ';', covering the whole field";
  EXPECT_EQ(parser_get_position(parser), 5u)
      << "the ';' must be consumed: the cursor sits after it, not on it";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies two sibling fields do not drag each other: on
 * "x: i32; y: i32;" the first read_field stops its span at the first
 * ";" (the type is exactly "i32", never "i32 y" — binary operators
 * don't run at the type layer) and leaves the cursor after the ";",
 * and after skipping the inter-field whitespace the second read_field
 * parses "y: i32;" just as cleanly — together covering the whole
 * input with zero diagnostics.
 */
TEST_F(TestReadField, ConsecutiveFieldsKeepTheirScopesApart) {
  parser_t *parser = make_parser("x: i32; y: i32;");
  node_t *first = read_field(_allocator, parser);
  ASSERT_NE(first, nullptr);
  EXPECT_TRUE(location_is(node_get_location(first), "x: i32;"))
      << "the first field must span only its own text";
  const node_t *first_type = node_get_child(first, FIELD_TYPE);
  ASSERT_NE(first_type, nullptr);
  EXPECT_TRUE(location_is(node_get_location(first_type), "i32"))
      << "the first type must stop at the ';' and never drag the 'y'";
  parser_skip_whitespace(parser);
  node_t *second = read_field(_allocator, parser);
  ASSERT_NE(second, nullptr)
      << "the second field must parse cleanly after the first";
  EXPECT_EQ(node_get_type(second), NODE_TYPE_FIELD);
  const node_t *second_name = node_get_child(second, FIELD_NAME);
  ASSERT_NE(second_name, nullptr);
  EXPECT_TRUE(location_is(node_get_location(second_name), "y"));
  const node_t *second_type = node_get_child(second, FIELD_TYPE);
  ASSERT_NE(second_type, nullptr);
  EXPECT_TRUE(location_is(node_get_location(second_type), "i32"));
  EXPECT_TRUE(location_is(node_get_location(second), "y: i32;"));
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "both fields together must consume the whole input";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "two well-formed fields in a row must not report anything";
  delete_node(&first);
  delete_node(&second);
  delete_parser(&parser);
}

/**
 * Verifies the postfix layer runs inside a type: on "x: f(a);" the
 * type read goes through read_expr_prefix into the postfix layer, so
 * the type slot holds a whole NODE_TYPE_EXPR_CALL over "f(a)" (host
 * "f", argument "a"), the trailing ";" still closes the field, the
 * span covers "x: f(a);", and nothing is reported.
 */
TEST_F(TestReadField, CallTypeParsesThroughPostfixLayer) {
  parser_t *parser = make_parser("x: f(a);");
  node_t *node = read_field(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_FIELD);
  const node_t *type = node_get_child(node, FIELD_TYPE);
  ASSERT_NE(type, nullptr) << "the call type must be attached";
  EXPECT_EQ(node_get_type(type), NODE_TYPE_EXPR_CALL)
      << "\"f(a)\" must parse as a call in the type layer";
  const node_t *host = node_get_child(type, EXPR_CALL_HOST);
  ASSERT_NE(host, nullptr);
  EXPECT_TRUE(location_is(node_get_location(host), "f"));
  const node_t *arg = node_get_child(type, EXPR_CALL_ARG0);
  ASSERT_NE(arg, nullptr);
  EXPECT_TRUE(location_is(node_get_location(arg), "a"));
  EXPECT_TRUE(location_is(node_get_location(node), "x: f(a);"))
      << "the span must cover the whole call field";
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the ';' after the call must still be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the field type layer reaches the pointer rule: on
 * "x: *i32;" the type read (read_expr_prefix -> postfix -> value)
 * claims the "*" through the pointer arm, so the FIELD_TYPE slot
 * holds a whole NODE_TYPE_POINTER node (spanning "*i32", its
 * POINTER_TYPE child holding "i32"), the trailing ";" still closes
 * the field, the span covers "x: *i32;", everything is consumed, and
 * nothing is reported — a pointer-typed field is exactly the target
 * scenario of this rule.
 */
TEST_F(TestReadField, PointerFieldTypeBuildsPointerNode) {
  parser_t *parser = make_parser("x: *i32;");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 6u)
      << "\"x: *i32;\" must lex to IDENTIFIER, SYMBOL, WHITESPACE, "
         "SYMBOL, KEYWORD, SYMBOL";
  node_t *node = read_field(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_FIELD);
  const node_t *name = node_get_child(node, FIELD_NAME);
  ASSERT_NE(name, nullptr);
  EXPECT_TRUE(location_is(node_get_location(name), "x"));
  const node_t *pointer = node_get_child(node, FIELD_TYPE);
  ASSERT_NE(pointer, nullptr) << "the pointer type must be attached";
  EXPECT_EQ(node_get_type(pointer), NODE_TYPE_POINTER)
      << "the '*' in a field type must parse as a pointer, never hit "
         "the missing-type recovery";
  EXPECT_TRUE(location_is(node_get_location(pointer), "*i32"))
      << "the pointer's span must cover the whole \"*i32\"";
  const node_t *pointee = node_get_child(pointer, POINTER_TYPE);
  ASSERT_NE(pointee, nullptr) << "the pointee type must be attached";
  EXPECT_EQ(node_get_type(pointee), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(pointee), "i32"));
  EXPECT_TRUE(location_is(node_get_location(node), "x: *i32;"))
      << "the span must cover the whole pointer-typed field";
  EXPECT_EQ(parser_get_position(parser), 6u)
      << "the ';' after the pointer type must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a well-formed pointer field must not report anything";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the two-level recovery chain on "x: *;": the field's type
 * read reaches the pointer arm (prefix -> value), which consumes the
 * "*" but then fails to read the pointee (the ";" starts no prefix
 * expression) — so the pointer rule reports its own "missing type for
 * pointer" and returns its recovery node, and the field type read
 * SUCCEEDS with that node (the diagnosis transfers to the pointer
 * layer: the field itself reports nothing). Historical note: before
 * the pointer rule landed this test was
 * StarIsNotAPrefixKindAndTakesMissingTypeRecovery and asserted the
 * field-layer "missing type for field declaration" with an empty type
 * slot; that premise is now intentionally overturned. Now FIELD_TYPE
 * holds the recovery-state NODE_TYPE_POINTER node with an empty
 * POINTER_TYPE slot, the pointer's rewind leaves the ";" visible so
 * the field still consumes it and ends its span on it, and the whole
 * input is consumed with exactly one diagnostic.
 */
TEST_F(TestReadField, StarfieldDiagnosisFlowsFromPointerLayer) {
  parser_t *parser = make_parser("x: *;");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 5u)
      << "\"x: *;\" must lex to IDENTIFIER, SYMBOL, WHITESPACE, "
         "SYMBOL, SYMBOL";
  node_t *node = read_field(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the field node must be returned, carrying "
         "the pointer layer's recovery node in its type slot";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_FIELD);
  const node_t *pointer = node_get_child(node, FIELD_TYPE);
  ASSERT_NE(pointer, nullptr)
      << "the pointer recovery node must land in the field's type slot";
  EXPECT_EQ(node_get_type(pointer), NODE_TYPE_POINTER)
      << "the '*' in the type position must have been claimed by the "
         "pointer rule, which then took its own missing-type recovery";
  EXPECT_TRUE(location_is(node_get_location(pointer), "*"))
      << "the pointer recovery span must cover the consumed '*' only";
  EXPECT_EQ(node_get_child(pointer, POINTER_TYPE), nullptr)
      << "no pointee followed the '*': the pointer's type slot stays "
         "empty";
  EXPECT_TRUE(location_is(node_get_location(node), "x: *;"))
      << "the field's span must still end on the consumed ';'";
  EXPECT_EQ(parser_get_position(parser), 5u)
      << "the ';' after the pointer's rewound cursor must still be "
         "consumed by the field";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly one diagnostic: the pointer layer's own — the field "
         "layer must not add its missing-type message on top";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing type for pointer")
      << "the sole diagnostic must be the pointer rule's, proving the "
         "diagnosis transferred from the field layer";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies whitespace and newlines around every token are skipped: on
 * "x\n:\ni32\n;" (newline whitespace between all four parts) the rule
 * still assembles the full field, its span covers the whole
 * whitespace-bearing text, everything is consumed, and nothing is
 * reported.
 */
TEST_F(TestReadField, NewlinesAroundTokensAreSkipped) {
  parser_t *parser = make_parser("x\n:\ni32\n;");
  node_t *node = read_field(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_FIELD);
  const node_t *name = node_get_child(node, FIELD_NAME);
  ASSERT_NE(name, nullptr);
  EXPECT_TRUE(location_is(node_get_location(name), "x"));
  const node_t *type = node_get_child(node, FIELD_TYPE);
  ASSERT_NE(type, nullptr);
  EXPECT_TRUE(location_is(node_get_location(type), "i32"));
  EXPECT_TRUE(location_is(node_get_location(node), "x\n:\ni32\n;"))
      << "the span must cover the whole newline-bearing field";
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the newline whitespace must be crossed and everything consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the colon-missing recovery: on "a b" the name "a" is read
 * but the lookahead after the skipped whitespace is not ":", so the
 * rule reports exactly one "missing ':' for field declaration"
 * diagnostic, keeps the name attached, rewinds the cursor to just
 * after the name (position 1 — the whitespace the rule had skipped is
 * handed back to the caller), and still returns the node.
 */
TEST_F(TestReadField, MissingColonRewindsAfterName) {
  parser_t *parser = make_parser("a b");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"a b\" must lex to IDENTIFIER, WHITESPACE, IDENTIFIER";
  node_t *node = read_field(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the field node must be returned despite the "
         "missing colon";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_FIELD);
  const node_t *name = node_get_child(node, FIELD_NAME);
  ASSERT_NE(name, nullptr) << "the consumed name must stay attached";
  EXPECT_TRUE(location_is(node_get_location(name), "a"));
  EXPECT_TRUE(location_is(node_get_location(node), "a"))
      << "the recovery span must cover the consumed name only";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing ':' for field declaration");
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the cursor must rewind to just after the name";
  const token_t *whitespace = parser_peek(parser, 0);
  ASSERT_NE(whitespace, nullptr);
  EXPECT_EQ(token_get_type(whitespace), TOKEN_TYPE_WHITESPACE)
      << "the skipped whitespace must be handed back to the caller";
  const token_t *offending = parser_peek(parser, 1);
  ASSERT_NE(offending, nullptr);
  EXPECT_TRUE(location_is(token_get_location(offending), "b"))
      << "the 'b' must stay untouched for the caller";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the type-missing recovery at end of stream: on "a:" the
 * ":" is consumed but the exhausted stream yields no type, so the
 * rule reports exactly one "missing type for field declaration"
 * diagnostic, keeps the name attached, leaves the type slot empty,
 * ends the span on the ":" ("a:"), rewinds the cursor to just after
 * the ":" (position 2, the end of the 2-token stream), and still
 * returns the node.
 */
TEST_F(TestReadField, MissingTypeAtEndOfStreamRewindsAfterColon) {
  parser_t *parser = make_parser("a:");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"a:\" must lex to IDENTIFIER + SYMBOL";
  node_t *node = read_field(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the field node must be returned despite the "
         "missing type";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_FIELD);
  const node_t *name = node_get_child(node, FIELD_NAME);
  ASSERT_NE(name, nullptr);
  EXPECT_TRUE(location_is(node_get_location(name), "a"));
  EXPECT_EQ(node_get_child(node, FIELD_TYPE), nullptr)
      << "no type was read, so the type slot must stay empty";
  EXPECT_TRUE(location_is(node_get_location(node), "a:"))
      << "the recovery span must end on the consumed ':'";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing type for field declaration");
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the cursor rewinds to just after the ':', the end of the stream";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the semicolon-missing recovery: on "a: b }" the name and
 * type parse but the lookahead after the type is "}" (not ";"), so
 * the rule reports exactly one "missing ';' for field declaration"
 * diagnostic, keeps both the name and the type attached, ends the
 * span on the type ("a: b"), and rewinds the cursor to just after the
 * type — the "}" that stopped the scan stays visible for the
 * enclosing aggregate's own closer check.
 */
TEST_F(TestReadField, MissingSemicolonKeepsTypeAndLeavesCloserVisible) {
  parser_t *parser = make_parser("a: b }");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 6u)
      << "\"a: b }\" must lex to IDENTIFIER, SYMBOL, WHITESPACE, "
         "IDENTIFIER, WHITESPACE, SYMBOL";
  node_t *node = read_field(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the field node must be returned despite the "
         "missing semicolon";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_FIELD);
  const node_t *name = node_get_child(node, FIELD_NAME);
  ASSERT_NE(name, nullptr);
  EXPECT_TRUE(location_is(node_get_location(name), "a"));
  const node_t *type = node_get_child(node, FIELD_TYPE);
  ASSERT_NE(type, nullptr) << "the parsed type must stay attached";
  EXPECT_TRUE(location_is(node_get_location(type), "b"));
  EXPECT_TRUE(location_is(node_get_location(node), "a: b"))
      << "the recovery span must end on the type";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing ';' for field declaration");
  EXPECT_EQ(parser_get_position(parser), 4u)
      << "the cursor must rewind to just after the type";
  const token_t *closer = parser_peek(parser, 1);
  ASSERT_NE(closer, nullptr);
  EXPECT_TRUE(location_is(token_get_location(closer), "}"))
      << "the '}' must stay visible for the enclosing aggregate's own "
         "closer check";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the no-match on a SYMBOL: on "}" (a single SYMBOL token)
 * read_field returns NULL — the rule only starts on an identifier —
 * with the cursor unmoved and no diagnostics, so aggregate rules can
 * probe for their closer through this rule.
 */
TEST_F(TestReadField, NoMatchOnClosingBraceKeepsCursor) {
  parser_t *parser = make_parser("}");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_SYMBOL)
      << "precondition: \"}\" must lex as a SYMBOL token";
  EXPECT_EQ(read_field(_allocator, parser), nullptr)
      << "only an IDENTIFIER may open the field rule";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "a no-match must not move the cursor";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a no-match is not an error and must not report";
  delete_parser(&parser);
}

/**
 * Verifies the no-match at an exhausted stream: with the cursor
 * clamped to the token count (peek(0) NULL), read_field returns NULL
 * without crashing and the cursor stays at the clamped position — the
 * identifier read's own abort check must refuse before any peek.
 */
TEST_F(TestReadField, NoMatchAtEndOfStreamKeepsCursor) {
  parser_t *parser = make_parser("x: i32;");
  parser_next(parser, SIZE_MAX); // Clamp the cursor to the token count.
  const size_t clamped = parser_get_position(parser);
  EXPECT_EQ(parser_peek(parser, 0), nullptr)
      << "precondition: the stream must be exhausted";
  EXPECT_EQ(read_field(_allocator, parser), nullptr)
      << "an exhausted stream must not match";
  EXPECT_EQ(parser_get_position(parser), clamped);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the aborted entry short-circuit: after a rejected push sets
 * the abort flag, read_field on "x" returns NULL — not the node —
 * without consuming any token and without reporting any recovery
 * message: the entry abort probe must bail out before the identifier
 * read is ever reached.
 */
TEST_F(TestReadField, AbortedEntryShortCircuitsWithoutDiagnostic) {
  parser_t *parser = make_parser("x");
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_FALSE(parser_push_stack(parser, loc)) // depth 0: 0 + 1 >= 1
      << "the first push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_field(_allocator, parser), nullptr)
      << "an aborted parser must short-circuit at the field entry";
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
 * Verifies the mid-descent depth abort: a call type nests real
 * read-call edges, so "x: f(f(1));"'s measured minimal budget must
 * exceed "x: i32;"'s (call nesting hangs depth). One unit below the
 * measured budget the guard rejects the deepest push inside the type
 * and the abort must unwind completely: read_field returns NULL, the
 * parser ends aborted, and the ONLY diagnostic is the depth guard's
 * own — in particular no "missing ..." recovery may follow the abort.
 * The counting allocator's TearDown oracle then proves the half-built
 * field node (and every type subtree) leaks nothing.
 */
/**
 * Verifies the depth guard rejects the field's own guarded type edge:
 * on "x: i32;" with max_depth 2 the name read's push succeeds (depth
 * 0: 0 + 1 < 2), the ":" is consumed, and the
 * READ_NODE_KEEP(read_expr_prefix) push at depth 1 is rejected
 * (1 + 1 >= 2). The keep-guard must release the half-built field node
 * (name attached) and return NULL with the abort flag set, the cursor
 * still just after the ":", and the only diagnostic the guard's own —
 * no "missing type for field declaration" may follow the abort.
 */
TEST_F(TestReadField, PushRejectionAtTypeEdgeUnwindsLeakFree) {
  parser_t *parser = make_parser("x: i32;");
  parser_set_max_depth(parser, 2);
  EXPECT_EQ(read_field(_allocator, parser), nullptr)
      << "the type-edge push at depth 1 must be rejected and the rule "
         "must return NULL";
  EXPECT_TRUE(parser_is_aborted(parser))
      << "the rejected push must have set the abort flag";
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "the name, ':' and the skipped whitespace stay consumed; the "
         "cursor never advances past the rejected type edge";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "the unwind must stay silent: only the guard's own diagnostic";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "expression nesting is too deep (limit is 2)")
      << "the sole diagnostic must be the depth one, proving no "
         "\"missing type for field declaration\" followed the abort";
  delete_parser(&parser); // Leak oracle runs in TearDown.
}

TEST_F(TestReadField, CallTypeNestingHangsDepthAndAbortsSilentlyLeakFree) {
  const size_t minimal_plain = minimal_field_depth("x: i32;");
  ASSERT_NE(minimal_plain, 0u) << "\"x: i32;\" must parse at some budget";
  const size_t minimal_nested = minimal_field_depth("x: f(f(1));");
  ASSERT_NE(minimal_nested, 0u)
      << "\"x: f(f(1));\" must parse at some budget";
  EXPECT_GT(minimal_nested, minimal_plain)
      << "every nested call inside the type must add guarded read-call "
         "edges";
  parser_t *parser = make_parser("x: f(f(1));");
  parser_set_max_depth(parser, minimal_nested - 1u);
  EXPECT_EQ(read_field(_allocator, parser), nullptr)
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

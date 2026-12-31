// Description: Unit tests for the expression value skeleton
//              (src/parser/expr.c): read_expr_value first tries the
//              "undefined" rule and then delegates straight to
//              read_literal(), so every test pins that
//              forwarding contract — each literal kind must come back
//              as its own node with the cursor advanced, a reader's
//              error state must be handed up untouched (node +
//              diagnostic + preserved consumption), a no-match token
//              must leave the cursor alone, and "(" now routes into the
//              group rule (the disjunct ahead of the same literal
//              fallback), so a bare "(" surfaces the group's missing-
//              body recovery. The array, pointer, const and volatile
//              arms sit between the aggregate forms and the literal
//              fallback (in that order); the qualifier cases pin that
//              a leading "const"/"volatile" keyword is claimed by its
//              qualifier rule — never lost as NULL before the literal
//              fallback (a KEYWORD matches no literal rule) — and that
//              the two qualifiers chain in both orders, plus the const
//              recovery hand-up.
// Create: 2026-12-28
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/array.h"
#include "parser/const.h"
#include "parser/cfunc.h"
#include "parser/cunion.h"
#include "parser/expr.h"
#include "parser/init_field.h"
#include "parser/init_list.h"
#include "parser/struct.h"
#include "parser/volatile.h"
#include "parser/expr_binary.h"
#include "parser/expr_deref.h"
#include "parser/expr_group.h"
#include "parser/expr_subscript.h"
#include "parser/node.h"
#include "parser/pointer.h"
#include "parser/parser.h"
#include <cstdlib>

#include <gtest/gtest.h>

// The counting allocation hooks live inside the fixture below: every
// block is tracked so TearDown can assert every parser/node/err block
// was released (delete_node + delete_parser leak oracle). Mirrors the
// TestReadLiteral fixture so both dispatch layers share one oracle
// pattern.
class TestReadExprValue : public ::testing::Test {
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

size_t TestReadExprValue::_live_blocks = 0;

/**
 * Verifies the forwarding of a character literal: on "'a'" (a single
 * CHARACTER token) read_expr_value returns the char reader's
 * NODE_TYPE_LITERAL_CHAR node spanning exactly "'a'", consumes exactly
 * one token (position 0 to 1), and reports no diagnostics.
 */
TEST_F(TestReadExprValue, ForwardsCharLiteralReturnsCharNode) {
  parser_t *parser = make_parser("'a'");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "\"'a'\" must lex to a single CHARACTER token";
  node_t *node = read_expr_value(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "a CHARACTER at the cursor must forward to the char rule";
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
 * Verifies the forwarding of a string literal: on "\"s\"" (a single
 * STRING token) read_expr_value returns the string reader's
 * NODE_TYPE_LITERAL_STRING node spanning the quoted text, consumes
 * exactly one token (position 0 to 1), and reports no diagnostics.
 */
TEST_F(TestReadExprValue, ForwardsStringLiteralReturnsStringNode) {
  parser_t *parser = make_parser("\"s\"");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "\"\\\"s\\\"\" must lex to a single STRING token";
  node_t *node = read_expr_value(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "a STRING at the cursor must forward to the string rule";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_STRING);
  EXPECT_TRUE(location_is(node_get_location(node), "\"s\""));
  EXPECT_EQ(parser_get_position(parser), 1u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the forwarding of a boolean literal: on "true" (a single
 * KEYWORD token) read_expr_value returns the bool reader's
 * NODE_TYPE_LITERAL_BOOL node spanning the keyword, consumes exactly
 * one token (position 0 to 1), and reports no diagnostics.
 */
TEST_F(TestReadExprValue, ForwardsBoolLiteralReturnsBoolNode) {
  parser_t *parser = make_parser("true");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "\"true\" must lex to a single KEYWORD token";
  node_t *node = read_expr_value(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "a bool keyword must forward to the bool rule";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_BOOL);
  EXPECT_TRUE(location_is(node_get_location(node), "true"));
  EXPECT_EQ(parser_get_position(parser), 1u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the forwarding of a plain integer: on "1234" (a single
 * NUMERIC token) read_expr_value returns the numeric reader's
 * NODE_TYPE_LITERAL_NUMERIC node and consumes exactly one token
 * (position 0 to 1) with no diagnostics.
 */
TEST_F(TestReadExprValue, ForwardsNumericLiteralReturnsNumericNode) {
  parser_t *parser = make_parser("1234");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  node_t *node = read_expr_value(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "a NUMERIC at the cursor must forward to the numeric rule";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "a value-only numeric must consume exactly one token";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the forwarding of a plain identifier: on "abc" (a single
 * IDENTIFIER token) read_expr_value falls through the literal rules to
 * the identifier catch-all and returns a NODE_TYPE_LITERAL_IDENTIFIER
 * node spanning "abc", consuming exactly one token (position 0 to 1).
 */
TEST_F(TestReadExprValue, ForwardsIdentifierReturnsIdentifierNode) {
  parser_t *parser = make_parser("abc");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  node_t *node = read_expr_value(_allocator, parser);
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
 * Verifies the forwarding of a builtin type keyword: on "i32" (a KEYWORD
 * token naming a builtin type) read_expr_value returns the identifier
 * catch-all's NODE_TYPE_LITERAL_IDENTIFIER node spanning "i32" and
 * consumes exactly one token — the keyword nature must not leak out of
 * the value layer.
 */
TEST_F(TestReadExprValue, ForwardsBuiltinTypeKeywordToIdentifier) {
  parser_t *parser = make_parser("i32");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "\"i32\" must lex to a single KEYWORD token";
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_KEYWORD)
      << "precondition: a builtin type name lexes as a KEYWORD token";
  node_t *node = read_expr_value(_allocator, parser);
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
 * Verifies that read_expr_value forwards the numeric reader's error
 * recovery untouched: on "1.5i32" the numeric rule consumes both tokens
 * (position 0 to 2), reports "float literal with integer suffix", and
 * returns its NUMERIC node anyway — with slot 1 holding the erroneous
 * "i32" as a NODE_TYPE_LITERAL_NUMERIC_POSTFIX child. The delegation
 * must hand that node up instead of swallowing it or returning NULL.
 */
TEST_F(TestReadExprValue, ForwardsErrorRecoveryNodeAndDiagnostic) {
  parser_t *parser = make_parser("1.5i32");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"1.5i32\" must lex to NUMERIC + KEYWORD";
  node_t *node = read_expr_value(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the numeric node must be handed up despite the "
         "diagnostic";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_NUMERIC);
  const node_t *postfix = node_get_child(node, 1);
  ASSERT_NE(postfix, nullptr)
      << "slot 1 must hold the erroneous postfix child";
  EXPECT_EQ(node_get_type(postfix), NODE_TYPE_LITERAL_NUMERIC_POSTFIX);
  EXPECT_TRUE(location_is(node_get_location(postfix), "i32"))
      << "the erroneous postfix child must span the \"i32\" keyword";
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the failing numeric rule's consumption (2 tokens) must be "
         "preserved by the delegation";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the numeric rule's diagnostic must be forwarded";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "float literal with integer suffix");
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the no-match forwarding for a non-type KEYWORD: on "var" none
 * of the literal rules match, so read_expr_value returns NULL, the
 * cursor stays at slot 0, and nothing is reported.
 */
TEST_F(TestReadExprValue, NoMatchOnNonTypeKeywordKeepsCursor) {
  parser_t *parser = make_parser("var");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  EXPECT_EQ(read_expr_value(_allocator, parser), nullptr)
      << "a non-type keyword must not match any value rule";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "a full no-match must not move the cursor";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a no-match is not an error and must not report";
  delete_parser(&parser);
}

/**
 * Verifies the no-match forwarding for a SYMBOL: on "+" (a single SYMBOL
 * token) read_expr_value returns NULL with the cursor still at slot 0
 * and no diagnostics.
 */
TEST_F(TestReadExprValue, NoMatchOnSymbolKeepsCursor) {
  parser_t *parser = make_parser("+");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_SYMBOL)
      << "precondition: \"+\" must lex as a SYMBOL token";
  EXPECT_EQ(read_expr_value(_allocator, parser), nullptr)
      << "a SYMBOL must not match any value rule";
  EXPECT_EQ(parser_get_position(parser), 0u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the no-match forwarding at an exhausted stream: with the
 * cursor clamped to the token count (peek(0) NULL), read_expr_value
 * returns NULL without crashing and the cursor stays at the clamped
 * position.
 */
TEST_F(TestReadExprValue, NoMatchAtEndOfStreamKeepsCursor) {
  parser_t *parser = make_parser("abc");
  parser_next(parser, SIZE_MAX); // Clamp the cursor to the token count.
  const size_t clamped = parser_get_position(parser);
  EXPECT_EQ(parser_peek(parser, 0), nullptr)
      << "precondition: the stream must be exhausted";
  EXPECT_EQ(read_expr_value(_allocator, parser), nullptr)
      << "an exhausted stream must not match";
  EXPECT_EQ(parser_get_position(parser), clamped)
      << "an end-of-stream no-match must not move the cursor";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the value layer's routing of "(" into the group rule.
 * Historical note: before the group rule landed this test was
 * NoMatchOnOpenParenBeforeGroupRule and asserted NULL with an
 * untouched cursor ("update when the group rule lands" — that
 * precondition is now intentionally overturned). Today read_expr_value
 * tries the group disjunct ahead of the literal fallback, so on a
 * bare "(" (a single SYMBOL token, end of stream after it) the group
 * consumes the "(", finds no body, and takes its missing-body
 * recovery: exactly one "missing expression for group" diagnostic, a
 * returned NODE_TYPE_EXPR_GROUP node with an empty BODY slot, and the
 * cursor just after the consumed "(" (position 1 == token count).
 */
TEST_F(TestReadExprValue, OpenParenRoutesToGroupMissingBody) {
  parser_t *parser = make_parser("(");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "\"(\" must lex to a single SYMBOL token";
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_SYMBOL)
      << "precondition: \"(\" must lex as a SYMBOL token";
  node_t *node = read_expr_value(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the group disjunct must claim the \"(\" and return its "
         "error-recovery node";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_GROUP);
  EXPECT_EQ(node_get_child(node, EXPR_GROUP_BODY), nullptr)
      << "the missing body must leave the BODY slot empty";
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the \"(\" is consumed and the cursor rewinds to just after it";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the group's missing-body diagnostic must be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing expression for group");
  EXPECT_TRUE(location_is(err_get_location(err), "("))
      << "the diagnostic's span must cover the \"(\"";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the undefined-value reporting on the generic value path: on
 * "undefined" (a single KEYWORD token) read_expr_value accepts it via
 * the undefined rule but reports exactly one diagnostic — the literal
 * message "undefined value outside a var initializer" spanning the
 * "undefined" keyword — while still returning the NODE_TYPE_UNDEFINED
 * node and consuming exactly one token (position 0 to 1). The
 * position assertion is the regression nail for the "match must
 * consume" fix in read_undefined; the returned-node assertion pins the
 * error-recovery contract (parsing continues, the top level skips
 * semantic analysis whenever any diagnostic exists).
 */
TEST_F(TestReadExprValue, UndefinedReportedOutsideVarInitializer) {
  parser_t *parser = make_parser("undefined");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "\"undefined\" must lex to a single KEYWORD token";
  node_t *node = read_expr_value(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the undefined node must be returned despite "
         "the diagnostic";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_UNDEFINED);
  EXPECT_TRUE(location_is(node_get_location(node), "undefined"))
      << "the node's span must cover \"undefined\"";
  EXPECT_EQ(vec_get_size(node_get_children(node)), 0u);
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the undefined keyword must be consumed by the value path "
         "(regression: the match used to leave the cursor unmoved)";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the outside-initializer diagnostic must be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "undefined value outside a var initializer");
  EXPECT_TRUE(location_is(err_get_location(err), "undefined"))
      << "the diagnostic's span must cover the \"undefined\" keyword";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the reporting does not interrupt parsing: in
 * "undefined abc" (KEYWORD, WHITESPACE, IDENTIFIER) read_expr_value
 * returns the undefined node with the outside-initializer diagnostic,
 * consumes only the keyword (position 1), and leaves the trailing
 * tokens for the caller — peek(0) is the WHITESPACE the cursor sits
 * on and peek(1) the "abc" IDENTIFIER, so the parse continues from
 * the identifier.
 */
TEST_F(TestReadExprValue, UndefinedKeepsTrailingTokenAfterDiagnostic) {
  parser_t *parser = make_parser("undefined abc");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"undefined abc\" must lex to KEYWORD, WHITESPACE, IDENTIFIER";
  node_t *node = read_expr_value(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the undefined node must be returned despite the diagnostic";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_UNDEFINED);
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "only the undefined keyword may be consumed";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly one diagnostic must be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "undefined value outside a var initializer");
  const token_t *whitespace = parser_peek(parser, 0);
  ASSERT_NE(whitespace, nullptr) << "the whitespace must stay unconsumed";
  EXPECT_EQ(token_get_type(whitespace), TOKEN_TYPE_WHITESPACE);
  const token_t *identifier = parser_peek(parser, 1);
  ASSERT_NE(identifier, nullptr) << "the abc identifier must stay for the caller";
  EXPECT_EQ(token_get_type(identifier), TOKEN_TYPE_IDENTIFIER);
  EXPECT_TRUE(location_is(token_get_location(identifier), "abc"))
      << "parsing must continue from the abc identifier";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the none-value reporting on the generic value path: on
 * "#none" (a single BUILTIN token) read_expr_value accepts it via the
 * none rule but reports exactly one diagnostic — the literal message
 * "none value outside an optional assignment" spanning the "#none"
 * builtin — while still returning the NODE_TYPE_NONE node and
 * consuming exactly one token (position 0 to 1). The returned-node
 * assertion pins the error-recovery contract (parsing continues, the
 * top level skips semantic analysis whenever any diagnostic exists);
 * it mirrors the undefined reporting exactly.
 */
TEST_F(TestReadExprValue, NoneReportedOutsideOptionalAssignment) {
  parser_t *parser = make_parser("#none");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "\"#none\" must lex to a single BUILTIN token";
  node_t *node = read_expr_value(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the none node must be returned despite the "
         "diagnostic";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_NONE);
  EXPECT_TRUE(location_is(node_get_location(node), "#none"))
      << "the node's span must cover \"#none\"";
  EXPECT_EQ(vec_get_size(node_get_children(node)), 0u)
      << "a none node has no children";
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the #none builtin must be consumed by the value path";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the outside-optional-assignment diagnostic must be "
         "reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "none value outside an optional assignment");
  EXPECT_TRUE(location_is(err_get_location(err), "#none"))
      << "the diagnostic's span must cover the \"#none\" builtin";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the aborted bubble suppression for the undefined rule: with
 * the abort flag set, read_expr_value on "undefined" returns NULL, and
 * the "undefined value outside a var initializer" diagnostic (which the
 * non-aborted path reports — see the earlier reporting tests) must NOT
 * appear: the only diagnostic stays the guard's own depth message. A
 * node is never produced, so nothing leaks.
 */
TEST_F(TestReadExprValue, AbortedSuppressesUndefinedDiagnostic) {
  parser_t *parser = make_parser("undefined");
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_FALSE(parser_push_stack(parser, loc))  // depth 0: 0 + 1 >= 1
      << "the first push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_expr_value(_allocator, parser), nullptr)
      << "an aborted parser must return NULL, not an undefined error node";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "the aborted bubble must not consume any token";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "the outside-a-var-initializer diagnostic must be suppressed";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "expression nesting is too deep (limit is 1)")
      << "the sole diagnostic must be the depth one";
  delete_parser(&parser);
}

/**
 * Verifies the aborted bubble suppression for the none rule: with the
 * abort flag set, read_expr_value on "#none" returns NULL, and the
 * "none value outside an optional assignment" diagnostic must NOT
 * appear — the only diagnostic stays the guard's own depth message.
 */
TEST_F(TestReadExprValue, AbortedSuppressesNoneDiagnostic) {
  parser_t *parser = make_parser("#none");
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_FALSE(parser_push_stack(parser, loc))  // depth 0: 0 + 1 >= 1
      << "the first push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_expr_value(_allocator, parser), nullptr)
      << "an aborted parser must return NULL, not a none error node";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "the aborted bubble must not consume any token";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "the outside-an-optional-assignment diagnostic must be suppressed";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "expression nesting is too deep (limit is 1)")
      << "the sole diagnostic must be the depth one";
  delete_parser(&parser);
}

/**
 * Verifies the full bubble chain recovers after parser_reset_aborted:
 * the same parser first short-circuits read_expr_value (NULL, cursor
 * untouched), then the reset clears the flag and read_expr_value on the
 * still-unconsumed "true" parses a normal bool node — the aborted
 * episode must leave no residue in the parse chain.
 */
TEST_F(TestReadExprValue, ResetAbortedRestoresValueParsing) {
  parser_t *parser = make_parser("true");
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_FALSE(parser_push_stack(parser, loc))  // depth 0: 0 + 1 >= 1
      << "the first push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_expr_value(_allocator, parser), nullptr)
      << "while aborted the value read must short-circuit to NULL";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "the aborted read must leave the cursor untouched for recovery";
  parser_reset_aborted(parser);
  EXPECT_FALSE(parser_is_aborted(parser))
      << "reset must clear the abort flag";
  // The depth budget counts every read-call edge of the whole tree now, so
  // restore the real limit before reparsing: max_depth 1 would abort the
  // very first call edge again and the recovery could never be observed.
  parser_set_max_depth(parser, PARSER_MAX_STACK_DEPTH);
  node_t *node = read_expr_value(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "after reset the value chain must parse normally again";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_BOOL);
  EXPECT_TRUE(location_is(node_get_location(node), "true"))
      << "the recovered node must span the whole keyword";
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the recovered parse must consume exactly the true token";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 1u)
      << "recovery must not add any new diagnostic";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the reporting does not interrupt parsing: in "#none abc"
 * (BUILTIN, WHITESPACE, IDENTIFIER) read_expr_value returns the none
 * node with the outside-optional-assignment diagnostic, consumes only
 * the builtin (position 1), and leaves the trailing tokens for the
 * caller — peek(0) is the WHITESPACE the cursor sits on and peek(1)
 * the "abc" IDENTIFIER, so the parse continues from the identifier.
 */
TEST_F(TestReadExprValue, NoneKeepsTrailingTokenAfterDiagnostic) {
  parser_t *parser = make_parser("#none abc");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"#none abc\" must lex to BUILTIN, WHITESPACE, IDENTIFIER";
  node_t *node = read_expr_value(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the none node must be returned despite the diagnostic";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_NONE);
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "only the #none builtin may be consumed";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly one diagnostic must be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "none value outside an optional assignment");
  const token_t *whitespace = parser_peek(parser, 0);
  ASSERT_NE(whitespace, nullptr) << "the whitespace must stay unconsumed";
  EXPECT_EQ(token_get_type(whitespace), TOKEN_TYPE_WHITESPACE);
  const token_t *identifier = parser_peek(parser, 1);
  ASSERT_NE(identifier, nullptr) << "the abc identifier must stay for the caller";
  EXPECT_EQ(token_get_type(identifier), TOKEN_TYPE_IDENTIFIER);
  EXPECT_TRUE(location_is(token_get_location(identifier), "abc"))
      << "parsing must continue from the abc identifier";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies mid-call depth aborts bubble through the whole read-call
 * tree, not just the entry probe: with max_depth 2 on "true" the three
 * read_expr_value call edges themselves all fit (each push runs at
 * depth 0), but inside the read_literal edge the char-reader call edge
 * pushes at depth 1 (1 + 1 >= 2) and trips the guard — the abort flag
 * set deep in the dispatch loop must bubble silently: read_literal
 * returns NULL, read_expr_value returns NULL, no node is produced, the
 * cursor stays untouched, and exactly one depth diagnostic is
 * reported. Under the old recursion-only guard this mid-call branch
 * was unreachable through the public API.
 */
/**
 * Verifies the value layer routes the "cunion" keyword into the
 * cunion rule: on "cunion { a: i32; }" the group disjunct refuses
 * (no "("), the cunion disjunct claims the keyword, and read_expr_value
 * returns the cunion reader's NODE_TYPE_CUNION_IMPL node with the
 * member field attached in slot CUNION_FIELD0, the span covering
 * the whole declaration through the "}", everything consumed, and no
 * diagnostics — the keyword nature must not leak into the literal
 * fallback.
 */
TEST_F(TestReadExprValue, CunionKeywordRoutesToCunionRule) {
  parser_t *parser = make_parser("cunion { a: i32; }");
  node_t *node = read_expr_value(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the cunion keyword at the cursor must be claimed by the "
         "cunion disjunct";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_CUNION_IMPL);
  EXPECT_TRUE(location_is(node_get_location(node), "cunion { a: i32; }"))
      << "the node's span must cover the whole cunion declaration";
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the whole cunion including the '}' must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the value layer forwards the cunion rule's error recovery
 * untouched: on "cunion x y" (a name but a missing "{") the cunion
 * disjunct reports its "missing '{' for cunion" diagnostic and still
 * returns the NODE_TYPE_CUNION_IMPL recovery node with the name "x"
 * attached in CUNION_NAME — the delegation must hand that node
 * up (with its preserved consumption) instead of swallowing it,
 * falling through to the literal rules, or returning NULL.
 */
TEST_F(TestReadExprValue, ForwardsCunionRecoveryNodeAndDiagnostic) {
  parser_t *parser = make_parser("cunion x y");
  node_t *node = read_expr_value(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the cunion recovery node must be handed up "
         "despite the diagnostic";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_CUNION_IMPL);
  const node_t *name = node_get_child(node, CUNION_NAME);
  ASSERT_NE(name, nullptr) << "the cunion's name must stay attached";
  EXPECT_TRUE(location_is(node_get_location(name), "x"));
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "the cunion rule's rewound cursor (just after the name) must "
         "be preserved by the delegation";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the cunion rule's diagnostic must be forwarded";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing '{' for cunion");
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies a cunion value continues into the binary layer: on
 * "cunion { a: i32; } + 1" the full read_expr entry parses the cunion
 * as the left value and the "+" keeps the scan going, so the result
 * is a NODE_TYPE_EXPR_ADD whose EXPR_BINARY_LEFT holds the whole
 * NODE_TYPE_CUNION_IMPL node (spanning the cunion text) and whose
 * EXPR_BINARY_RIGHT holds the numeric "1" — the cunion value arm must
 * not swallow or stop the surrounding expression grammar.
 */
TEST_F(TestReadExprValue, CunionValueContinuesIntoBinaryExpr) {
  parser_t *parser = make_parser("cunion { a: i32; } + 1");
  node_t *node = read_expr(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the cunion must parse as a value and the '+' must keep the "
         "expression going";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_ADD)
      << "the binary layer must build an add over the cunion value";
  const node_t *left = node_get_child(node, EXPR_BINARY_LEFT);
  ASSERT_NE(left, nullptr) << "the cunion must land in the left slot";
  EXPECT_EQ(node_get_type(left), NODE_TYPE_CUNION_IMPL);
  EXPECT_TRUE(location_is(node_get_location(left), "cunion { a: i32; }"))
      << "the left slot must hold the whole cunion, span and all";
  const node_t *right = node_get_child(node, EXPR_BINARY_RIGHT);
  ASSERT_NE(right, nullptr);
  EXPECT_EQ(node_get_type(right), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_TRUE(location_is(node_get_location(right), "1"));
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the whole binary expression must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the value layer routes the "struct" keyword into the
 * struct rule: on "struct { a: i32; }" the group disjunct refuses
 * (no "("), the cunion disjunct refuses (wrong keyword text), the
 * struct disjunct claims the keyword, and read_expr_value returns the
 * struct reader's NODE_TYPE_STRUCT_IMPL node with the member field
 * attached in slot STRUCT_FIELD0, the span covering the whole
 * declaration through the "}", everything consumed, and no
 * diagnostics — the keyword nature must not leak into the literal
 * fallback.
 */
TEST_F(TestReadExprValue, StructKeywordRoutesToStructRule) {
  parser_t *parser = make_parser("struct { a: i32; }");
  node_t *node = read_expr_value(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the struct keyword at the cursor must be claimed by the "
         "struct disjunct";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_STRUCT_IMPL);
  const node_t *field = node_get_child(node, STRUCT_FIELD0);
  ASSERT_NE(field, nullptr) << "the member field must stay attached";
  EXPECT_TRUE(location_is(node_get_location(node), "struct { a: i32; }"))
      << "the node's span must cover the whole struct declaration";
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the whole struct including the '}' must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the value layer forwards the struct rule's error recovery
 * untouched: on "struct x y" (a name but a missing "{") the struct
 * disjunct reports its "missing '{' for struct" diagnostic and still
 * returns the NODE_TYPE_STRUCT_IMPL recovery node with the name "x"
 * attached in STRUCT_NAME — the delegation must hand that node
 * up (with its preserved consumption) instead of swallowing it,
 * falling through to the literal rules, or returning NULL.
 */
TEST_F(TestReadExprValue, ForwardsStructRecoveryNodeAndDiagnostic) {
  parser_t *parser = make_parser("struct x y");
  node_t *node = read_expr_value(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the struct recovery node must be handed up "
         "despite the diagnostic";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_STRUCT_IMPL);
  const node_t *name = node_get_child(node, STRUCT_NAME);
  ASSERT_NE(name, nullptr) << "the struct's name must stay attached";
  EXPECT_TRUE(location_is(node_get_location(name), "x"));
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "the struct rule's rewound cursor (just after the name) must "
         "be preserved by the delegation";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the struct rule's diagnostic must be forwarded";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing '{' for struct");
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies a struct value continues into the binary layer: on
 * "struct { a: i32; } + 1" the full read_expr entry parses the struct
 * as the left value and the "+" keeps the scan going, so the result
 * is a NODE_TYPE_EXPR_ADD whose EXPR_BINARY_LEFT holds the whole
 * NODE_TYPE_STRUCT_IMPL node (spanning the struct text) and whose
 * EXPR_BINARY_RIGHT holds the numeric "1" — the struct value arm must
 * not swallow or stop the surrounding expression grammar.
 */
TEST_F(TestReadExprValue, StructValueContinuesIntoBinaryExpr) {
  parser_t *parser = make_parser("struct { a: i32; } + 1");
  node_t *node = read_expr(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the struct must parse as a value and the '+' must keep the "
         "expression going";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_ADD)
      << "the binary layer must build an add over the struct value";
  const node_t *left = node_get_child(node, EXPR_BINARY_LEFT);
  ASSERT_NE(left, nullptr) << "the struct must land in the left slot";
  EXPECT_EQ(node_get_type(left), NODE_TYPE_STRUCT_IMPL);
  EXPECT_TRUE(location_is(node_get_location(left), "struct { a: i32; }"))
      << "the left slot must hold the whole struct, span and all";
  const node_t *right = node_get_child(node, EXPR_BINARY_RIGHT);
  ASSERT_NE(right, nullptr);
  EXPECT_EQ(node_get_type(right), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_TRUE(location_is(node_get_location(right), "1"));
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the whole binary expression must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the "struct" and "cunion" keywords disambiguate cleanly in
 * the value layer: an identifier-shaped source "struct x" parses to a
 * NODE_TYPE_STRUCT_IMPL node and the same-shaped "cunion x" to a
 * NODE_TYPE_CUNION_IMPL node — the struct disjunct must refuse the
 * cunion keyword (and vice versa) so each keyword yields its own node
 * type, never the sibling's.
 */
TEST_F(TestReadExprValue, StructAndCunionKeywordsProduceDistinctTypes) {
  parser_t *struct_parser = make_parser("struct x");
  node_t *struct_node = read_expr_value(_allocator, struct_parser);
  ASSERT_NE(struct_node, nullptr)
      << "the struct keyword must be claimed by the struct rule";
  EXPECT_EQ(node_get_type(struct_node), NODE_TYPE_STRUCT_IMPL)
      << "a struct declaration must never parse as its cunion sibling";
  const vec_t *struct_diags = parser_get_diags(struct_parser);
  ASSERT_EQ(vec_get_size(struct_diags), 1u)
      << "the struct recovery must report exactly one diagnostic";
  EXPECT_STREQ(
      err_get_message(
          (err_t *)vec_get(const_cast<vec_t *>(struct_diags), 0)),
      "missing '{' for struct")
      << "the struct arm must report its own (struct-worded) recovery "
         "message, not the cunion one";
  delete_node(&struct_node);
  delete_parser(&struct_parser);

  parser_t *cunion_parser = make_parser("cunion x");
  node_t *cunion_node = read_expr_value(_allocator, cunion_parser);
  ASSERT_NE(cunion_node, nullptr)
      << "the cunion keyword must stay claimed by the cunion rule";
  EXPECT_EQ(node_get_type(cunion_node), NODE_TYPE_CUNION_IMPL)
      << "a cunion declaration must never parse as its struct sibling";
  const vec_t *cunion_diags = parser_get_diags(cunion_parser);
  ASSERT_EQ(vec_get_size(cunion_diags), 1u)
      << "the cunion recovery must report exactly one diagnostic";
  EXPECT_STREQ(
      err_get_message(
          (err_t *)vec_get(const_cast<vec_t *>(cunion_diags), 0)),
      "missing '{' for cunion")
      << "the cunion arm must keep its own (cunion-worded) recovery "
         "message, not the struct one";
  delete_node(&cunion_node);
  delete_parser(&cunion_parser);
}

TEST_F(TestReadExprValue, MidCallDepthAbortBubblesFromLiteralEdge) {
  parser_t *parser = make_parser("true");
  parser_set_max_depth(parser, 2);
  EXPECT_EQ(read_expr_value(_allocator, parser), nullptr)
      << "the literal->char call edge pushing at depth 1 (1 + 1 >= 2) "
         "must abort and bubble up as NULL";
  EXPECT_TRUE(parser_is_aborted(parser))
      << "the mid-call rejected push must have set the abort flag";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "the aborted bubble must not consume any token";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "the bubble must stay silent: only the guard's own diagnostic";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "expression nesting is too deep (limit is 2)")
      << "the sole diagnostic must be the depth one";
  delete_parser(&parser);
}

/**
 * Verifies the value layer routes "[" into the array rule: on "[3]i32"
 * the earlier disjuncts (undefined, none, group, cunion, struct) all
 * refuse the bracket, the array disjunct claims it, and read_expr_value
 * returns the array reader's NODE_TYPE_ARRAY node with the length "3"
 * in ARRAY_LEN (slot 0), the type "i32" in ARRAY_TYPE (slot 1), the
 * span covering the whole "[3]i32", everything consumed, and no
 * diagnostics — the bracket must not fall through to the literal
 * fallback (a NULL would lose the array form entirely).
 */
TEST_F(TestReadExprValue, OpenBracketRoutesToArrayRule) {
  parser_t *parser = make_parser("[3]i32");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 4u)
      << "\"[3]i32\" must lex to SYMBOL, NUMERIC, SYMBOL, KEYWORD";
  node_t *node = read_expr_value(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the '[' at the cursor must be claimed by the array disjunct";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_ARRAY)
      << "pin: a value-position bracket must build an array node, never "
         "fall through to the literal fallback";
  const node_t *len = node_get_child(node, ARRAY_LEN);
  ASSERT_NE(len, nullptr) << "the length must be attached in slot 0";
  EXPECT_EQ(node_get_type(len), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_TRUE(location_is(node_get_location(len), "3"));
  const node_t *type = node_get_child(node, ARRAY_TYPE);
  ASSERT_NE(type, nullptr) << "the element type must be attached in slot 1";
  EXPECT_TRUE(location_is(node_get_location(type), "i32"));
  EXPECT_TRUE(location_is(node_get_location(node), "[3]i32"))
      << "the node's span must cover the whole array type";
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the whole array including the type must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the positional disambiguation of "[": a bracket in operand
 * position opens an array, a bracket after a parsed host opens a
 * subscript — the same source text decides by position alone. Via the
 * full read_expr entry "a[3]" parses as NODE_TYPE_EXPR_SUBSCRIPT (host
 * "a" in EXPR_SUBSCRIPT_HOST, index "3" in EXPR_SUBSCRIPT_ARG, never
 * an array), while the same entry on "[1]i32" parses as
 * NODE_TYPE_ARRAY with length "1" and type "i32" — the array arm must
 * only fire where no host was parsed first.
 */
TEST_F(TestReadExprValue, BracketPositionDecidesArrayOrSubscript) {
  parser_t *sub_parser = make_parser("a[3]");
  node_t *sub_node = read_expr(_allocator, sub_parser);
  ASSERT_NE(sub_node, nullptr)
      << "the host-attached bracket must parse as a subscript";
  EXPECT_EQ(node_get_type(sub_node), NODE_TYPE_EXPR_SUBSCRIPT)
      << "a bracket after a parsed host must never build an array node";
  const node_t *host = node_get_child(sub_node, EXPR_SUBSCRIPT_HOST);
  ASSERT_NE(host, nullptr) << "the postfix loop must attach the host";
  EXPECT_EQ(node_get_type(host), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(host), "a"));
  const node_t *index = node_get_child(sub_node, EXPR_SUBSCRIPT_ARG);
  ASSERT_NE(index, nullptr);
  EXPECT_TRUE(location_is(node_get_location(index), "3"));
  EXPECT_EQ(parser_get_position(sub_parser),
            vec_get_size(parser_get_tokens(sub_parser)))
      << "the whole subscript must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(sub_parser)), 0u);
  delete_node(&sub_node);
  delete_parser(&sub_parser);

  parser_t *arr_parser = make_parser("[1]i32");
  node_t *arr_node = read_expr(_allocator, arr_parser);
  ASSERT_NE(arr_node, nullptr)
      << "the operand-position bracket must parse as an array";
  EXPECT_EQ(node_get_type(arr_node), NODE_TYPE_ARRAY)
      << "a bracket in operand position must never build a subscript";
  const node_t *arr_len = node_get_child(arr_node, ARRAY_LEN);
  ASSERT_NE(arr_len, nullptr);
  EXPECT_TRUE(location_is(node_get_location(arr_len), "1"));
  const node_t *arr_type = node_get_child(arr_node, ARRAY_TYPE);
  ASSERT_NE(arr_type, nullptr);
  EXPECT_TRUE(location_is(node_get_location(arr_type), "i32"));
  EXPECT_EQ(vec_get_size(parser_get_diags(arr_parser)), 0u);
  delete_node(&arr_node);
  delete_parser(&arr_parser);
}

/**
 * Verifies an array value continues into the binary layer: on
 * "[3]i32 + 1" the full read_expr entry parses the array as the left
 * value and the "+" keeps the scan going, so the result is a
 * NODE_TYPE_EXPR_ADD whose EXPR_BINARY_LEFT holds the whole
 * NODE_TYPE_ARRAY node (spanning "[3]i32") and whose EXPR_BINARY_RIGHT
 * holds the numeric "1" — the array value arm must not swallow or stop
 * the surrounding expression grammar.
 */
TEST_F(TestReadExprValue, ArrayValueContinuesIntoBinaryExpr) {
  parser_t *parser = make_parser("[3]i32 + 1");
  node_t *node = read_expr(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the array must parse as a value and the '+' must keep the "
         "expression going";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_ADD)
      << "the binary layer must build an add over the array value";
  const node_t *left = node_get_child(node, EXPR_BINARY_LEFT);
  ASSERT_NE(left, nullptr) << "the array must land in the left slot";
  EXPECT_EQ(node_get_type(left), NODE_TYPE_ARRAY);
  EXPECT_TRUE(location_is(node_get_location(left), "[3]i32"))
      << "the left slot must hold the whole array, span and all";
  const node_t *array_len = node_get_child(left, ARRAY_LEN);
  ASSERT_NE(array_len, nullptr);
  EXPECT_TRUE(location_is(node_get_location(array_len), "3"));
  const node_t *right = node_get_child(node, EXPR_BINARY_RIGHT);
  ASSERT_NE(right, nullptr);
  EXPECT_EQ(node_get_type(right), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_TRUE(location_is(node_get_location(right), "1"));
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the whole binary expression must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the value layer forwards the array rule's error recovery
 * untouched: on "[3]" (end of stream right after the closer) the array
 * disjunct reports its "missing type for array" diagnostic and still
 * returns the NODE_TYPE_ARRAY recovery node with the length "3"
 * attached in ARRAY_LEN and no type slot — the delegation must hand
 * that node up (with its preserved consumption and the recovery span
 * ending exactly on the "]") instead of swallowing it, falling through
 * to the literal rules, or returning NULL. The end-of-stream peek past
 * the closer stays guarded (crash regression through the value layer).
 */
TEST_F(TestReadExprValue, ForwardsArrayRecoveryNodeAndDiagnostic) {
  parser_t *parser = make_parser("[3]");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"[3]\" must lex to SYMBOL, NUMERIC, SYMBOL";
  node_t *node = read_expr_value(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the array recovery node must be handed up "
         "despite the diagnostic — and the EOF peek past the \"]\" must "
         "stay guarded through the value layer";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_ARRAY);
  const node_t *len = node_get_child(node, ARRAY_LEN);
  ASSERT_NE(len, nullptr) << "the array's length must stay attached";
  EXPECT_TRUE(location_is(node_get_location(len), "3"));
  EXPECT_EQ(node_get_child(node, ARRAY_TYPE), nullptr)
      << "no type follows the closer, so the type slot must stay empty";
  EXPECT_TRUE(location_is(node_get_location(node), "[3]"))
      << "the recovery span must end exactly on the \"]\"";
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "the array rule's rewound cursor (just after the \"]\") must "
         "be preserved by the delegation";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the array rule's diagnostic must be forwarded";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing type for array");
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the value layer routes a leading "*" into the pointer
 * rule: on "*i32" the earlier disjuncts (undefined, none, group,
 * cunion, struct, array) all refuse the asterisk, the pointer
 * disjunct claims it, and read_expr_value returns the pointer
 * reader's NODE_TYPE_POINTER node with the pointee "i32" attached in
 * POINTER_TYPE (slot 0), the span covering the whole "*i32",
 * everything consumed, and no diagnostics — the "*" must not fall
 * through to the literal fallback (a NULL would lose the pointer form
 * entirely). This is also the rule's reachability pin through the
 * value wiring (regression: an inverted entry check in read_pointer
 * used to make the disjunct dead).
 */
TEST_F(TestReadExprValue, StarRoutesToPointerRule) {
  parser_t *parser = make_parser("*i32");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"*i32\" must lex to SYMBOL, KEYWORD";
  node_t *node = read_expr_value(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the '*' at the cursor must be claimed by the pointer "
         "disjunct";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_POINTER)
      << "pin: a value-position '*' must build a pointer node, never "
         "fall through to the literal fallback";
  const node_t *type = node_get_child(node, POINTER_TYPE);
  ASSERT_NE(type, nullptr) << "the pointee type must be attached in slot 0";
  EXPECT_EQ(node_get_type(type), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(type), "i32"));
  EXPECT_TRUE(location_is(node_get_location(node), "*i32"))
      << "the node's span must cover the whole pointer type";
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the whole pointer including the pointee must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the positional disambiguation of "*": an asterisk in
 * operand position opens a pointer type, an asterisk after a parsed
 * left operand is the binary mul — the same source character decides
 * by position alone. Via the full read_expr entry "a*b" parses as
 * NODE_TYPE_EXPR_MUL (left "a" in EXPR_BINARY_LEFT, right "b" in
 * EXPR_BINARY_RIGHT, never a pointer), while the same entry on
 * "*i32" parses as NODE_TYPE_POINTER with pointee "i32" — the pointer
 * arm must only fire where no left operand was parsed first.
 */
TEST_F(TestReadExprValue, StarPositionDecidesPointerOrMul) {
  parser_t *mul_parser = make_parser("a*b");
  node_t *mul_node = read_expr(_allocator, mul_parser);
  ASSERT_NE(mul_node, nullptr)
      << "the host-attached '*' must parse as a binary mul";
  EXPECT_EQ(node_get_type(mul_node), NODE_TYPE_EXPR_MUL)
      << "an '*' after a parsed left operand must never build a "
         "pointer node";
  const node_t *left = node_get_child(mul_node, EXPR_BINARY_LEFT);
  ASSERT_NE(left, nullptr);
  EXPECT_TRUE(location_is(node_get_location(left), "a"));
  const node_t *right = node_get_child(mul_node, EXPR_BINARY_RIGHT);
  ASSERT_NE(right, nullptr);
  EXPECT_TRUE(location_is(node_get_location(right), "b"));
  EXPECT_EQ(parser_get_position(mul_parser),
            vec_get_size(parser_get_tokens(mul_parser)))
      << "the whole mul must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(mul_parser)), 0u);
  delete_node(&mul_node);
  delete_parser(&mul_parser);

  parser_t *ptr_parser = make_parser("*i32");
  node_t *ptr_node = read_expr(_allocator, ptr_parser);
  ASSERT_NE(ptr_node, nullptr)
      << "the operand-position '*' must parse as a pointer";
  EXPECT_EQ(node_get_type(ptr_node), NODE_TYPE_POINTER)
      << "an '*' in operand position must never build a mul";
  const node_t *pointee = node_get_child(ptr_node, POINTER_TYPE);
  ASSERT_NE(pointee, nullptr);
  EXPECT_TRUE(location_is(node_get_location(pointee), "i32"));
  EXPECT_TRUE(location_is(node_get_location(ptr_node), "*i32"))
      << "the pointer's span must run from the '*' to the type's end";
  EXPECT_EQ(vec_get_size(parser_get_diags(ptr_parser)), 0u);
  delete_node(&ptr_node);
  delete_parser(&ptr_parser);
}

/**
 * Verifies the semantic split between the "*" type marker and the
 * ".*" postfix dereference marker: on "a.*b" the value layer reads
 * the host "a" and the postfix layer consumes the two-symbol ".*" as
 * one dereference marker, so the result is a NODE_TYPE_EXPR_DEREF
 * with the host "a" in EXPR_DEREF_HOST and the cursor stopping after
 * the ".*" ("b" stays for the caller) — the postfix "*" never reaches
 * the pointer rule; while on "*a" the value layer's pointer disjunct
 * claims the bare "*" and builds the NODE_TYPE_POINTER type node.
 * The two spellings must never cross: a bare "*" is a type, an ".*"
 * is a dereference.
 */
TEST_F(TestReadExprValue, StarTypeAndPostfixDerefSplitBySpelling) {
  parser_t *deref_parser = make_parser("a.*b");
  node_t *deref_node = read_expr(_allocator, deref_parser);
  ASSERT_NE(deref_node, nullptr)
      << "the \".*\" marker must parse as a postfix dereference";
  EXPECT_EQ(node_get_type(deref_node), NODE_TYPE_EXPR_DEREF)
      << "the two-symbol \".*\" marker belongs to the deref arm, never "
         "to the pointer rule";
  const node_t *host = node_get_child(deref_node, EXPR_DEREF_HOST);
  ASSERT_NE(host, nullptr) << "the postfix loop must attach the host";
  EXPECT_EQ(node_get_type(host), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(host), "a"));
  EXPECT_TRUE(location_is(node_get_location(deref_node), "a.*"))
      << "the deref's span must cover the host and both marker tokens";
  EXPECT_EQ(parser_get_position(deref_parser), 3u)
      << "only the host and the \".*\" marker are consumed; the 'b' "
         "stays for the caller";
  delete_node(&deref_node);
  delete_parser(&deref_parser);

  parser_t *ptr_parser = make_parser("*a");
  node_t *ptr_node = read_expr(_allocator, ptr_parser);
  ASSERT_NE(ptr_node, nullptr)
      << "the bare '*' must parse as a pointer type";
  EXPECT_EQ(node_get_type(ptr_node), NODE_TYPE_POINTER)
      << "a bare '*' in operand position belongs to the pointer rule, "
         "never to the deref arm";
  const node_t *pointee = node_get_child(ptr_node, POINTER_TYPE);
  ASSERT_NE(pointee, nullptr);
  EXPECT_TRUE(location_is(node_get_location(pointee), "a"));
  EXPECT_EQ(vec_get_size(parser_get_diags(ptr_parser)), 0u);
  delete_node(&ptr_node);
  delete_parser(&ptr_parser);
}

/**
 * Verifies a pointer value continues into the binary layer: on
 * "*i32 + 1" the full read_expr entry parses the pointer as the left
 * value and the "+" keeps the scan going, so the result is a
 * NODE_TYPE_EXPR_ADD whose EXPR_BINARY_LEFT holds the whole
 * NODE_TYPE_POINTER node (spanning "*i32") and whose
 * EXPR_BINARY_RIGHT holds the numeric "1" — the pointer value arm
 * must not swallow or stop the surrounding expression grammar
 * (though pointer arithmetic is not a semantic feature of this
 * subset, the syntax layer must still compose).
 */
TEST_F(TestReadExprValue, PointerValueContinuesIntoBinaryExpr) {
  parser_t *parser = make_parser("*i32 + 1");
  node_t *node = read_expr(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the pointer must parse as a value and the '+' must keep the "
         "expression going";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_ADD)
      << "the binary layer must build an add over the pointer value";
  const node_t *left = node_get_child(node, EXPR_BINARY_LEFT);
  ASSERT_NE(left, nullptr) << "the pointer must land in the left slot";
  EXPECT_EQ(node_get_type(left), NODE_TYPE_POINTER);
  EXPECT_TRUE(location_is(node_get_location(left), "*i32"))
      << "the left slot must hold the whole pointer, span and all";
  const node_t *pointee = node_get_child(left, POINTER_TYPE);
  ASSERT_NE(pointee, nullptr);
  EXPECT_TRUE(location_is(node_get_location(pointee), "i32"));
  const node_t *right = node_get_child(node, EXPR_BINARY_RIGHT);
  ASSERT_NE(right, nullptr);
  EXPECT_EQ(node_get_type(right), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_TRUE(location_is(node_get_location(right), "1"));
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the whole binary expression must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the value layer forwards the pointer rule's error recovery
 * untouched: on "*" (a single SYMBOL, end of stream right after it)
 * the pointer disjunct reports its "missing type for pointer"
 * diagnostic and still returns the NODE_TYPE_POINTER recovery node
 * with no child slot — the delegation must hand that node up (with
 * its preserved consumption and the recovery span covering the "*")
 * instead of swallowing it, falling through to the literal rules, or
 * returning NULL.
 */
TEST_F(TestReadExprValue, ForwardsPointerRecoveryNodeAndDiagnostic) {
  parser_t *parser = make_parser("*");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "\"*\" must lex to a single SYMBOL";
  node_t *node = read_expr_value(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the pointer recovery node must be handed up "
         "despite the diagnostic";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_POINTER);
  EXPECT_EQ(node_get_child(node, POINTER_TYPE), nullptr)
      << "no pointee follows the '*', so the type slot must stay empty";
  EXPECT_TRUE(location_is(node_get_location(node), "*"))
      << "the recovery span must cover the consumed asterisk";
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the pointer rule's rewound cursor (just after the '*') must "
         "be preserved by the delegation";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the pointer rule's diagnostic must be forwarded";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing type for pointer");
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the value layer routes a leading "const" keyword into the
 * const rule: on "const i32" every earlier disjunct (undefined, none,
 * group, cunion, struct, array, pointer) refuses a KEYWORD lookahead,
 * the const disjunct claims it, and read_expr_value returns the const
 * reader's NODE_TYPE_CONST node with the qualified type "i32" attached
 * in CONST_TYPE (slot 0), the span covering the whole "const i32",
 * everything consumed, and no diagnostics — the keyword must not fall
 * through to the literal fallback (a KEYWORD matches no literal rule,
 * so a dead const disjunct would lose the qualified form entirely as
 * NULL). This is the const rule's reachability pin through the value
 * wiring.
 */
TEST_F(TestReadExprValue, ConstKeywordRoutesToConstRule) {
  parser_t *parser = make_parser("const i32");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"const i32\" must lex to KEYWORD, WHITESPACE, KEYWORD";
  node_t *node = read_expr_value(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the 'const' at the cursor must be claimed by the const "
         "disjunct";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_CONST)
      << "pin: a value-position 'const' keyword must build a const "
         "node, never fall through to the literal fallback";
  const node_t *type = node_get_child(node, CONST_TYPE);
  ASSERT_NE(type, nullptr) << "the qualified type must be attached in slot 0";
  EXPECT_EQ(node_get_type(type), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(type), "i32"));
  EXPECT_TRUE(location_is(node_get_location(node), "const i32"))
      << "the node's span must cover the whole qualified type";
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "the whole qualified type must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the value layer routes a leading "volatile" keyword into
 * the volatile rule: on "volatile i32" the volatile disjunct (behind
 * const, still ahead of the literal fallback) claims the keyword and
 * read_expr_value returns the volatile reader's NODE_TYPE_VOLATILE
 * node with the qualified type "i32" attached in VOLATILE_TYPE (slot
 * 0), the span covering the whole "volatile i32", everything
 * consumed, and no diagnostics — the arm order must not leave the
 * volatile form to the literal fallback (a KEYWORD matches no literal
 * rule, so the form would be lost as NULL).
 */
TEST_F(TestReadExprValue, VolatileKeywordRoutesToVolatileRule) {
  parser_t *parser = make_parser("volatile i32");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"volatile i32\" must lex to KEYWORD, WHITESPACE, KEYWORD";
  node_t *node = read_expr_value(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the 'volatile' at the cursor must be claimed by the volatile "
         "disjunct";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_VOLATILE)
      << "pin: a value-position 'volatile' keyword must build a "
         "volatile node, never fall through to the literal fallback";
  const node_t *type = node_get_child(node, VOLATILE_TYPE);
  ASSERT_NE(type, nullptr) << "the qualified type must be attached in slot 0";
  EXPECT_EQ(node_get_type(type), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(type), "i32"));
  EXPECT_TRUE(location_is(node_get_location(node), "volatile i32"))
      << "the node's span must cover the whole qualified type";
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "the whole qualified type must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the two qualifier arms chain in BOTH source orders: on
 * "const volatile i32" the const disjunct claims the first keyword
 * and the qualified type read (prefix -> postfix -> value) reaches
 * the volatile disjunct for the second, so the tree is
 * CONST(VOLATILE(i32)); on "volatile const i32" the same mechanism
 * runs in mirror, giving VOLATILE(CONST(i32)). The outer node's type
 * must follow the FIRST keyword in each order — the value layer must
 * not flatten, reorder, or collapse the double qualifier.
 */
TEST_F(TestReadExprValue, QualifierChainCombinesConstAndVolatile) {
  parser_t *cv_parser = make_parser("const volatile i32");
  ASSERT_EQ(vec_get_size(parser_get_tokens(cv_parser)), 5u)
      << "\"const volatile i32\" must lex to KEYWORD, WHITESPACE, "
         "KEYWORD, WHITESPACE, KEYWORD";
  node_t *cv_node = read_expr_value(_allocator, cv_parser);
  ASSERT_NE(cv_node, nullptr)
      << "the leading 'const' must be claimed and the inner 'volatile' "
         "parsed as its qualified type";
  EXPECT_EQ(node_get_type(cv_node), NODE_TYPE_CONST)
      << "the outer qualifier follows the first keyword";
  const node_t *inner_volatile = node_get_child(cv_node, CONST_TYPE);
  ASSERT_NE(inner_volatile, nullptr);
  EXPECT_EQ(node_get_type(inner_volatile), NODE_TYPE_VOLATILE)
      << "the inner qualifier must parse through the value layer";
  const node_t *inner_type =
      node_get_child(inner_volatile, VOLATILE_TYPE);
  ASSERT_NE(inner_type, nullptr);
  EXPECT_EQ(node_get_type(inner_type), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(inner_type), "i32"));
  EXPECT_TRUE(location_is(node_get_location(inner_volatile), "volatile i32"));
  EXPECT_TRUE(location_is(node_get_location(cv_node), "const volatile i32"));
  EXPECT_EQ(parser_get_position(cv_parser), 5u)
      << "both qualifier keywords and the type must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(cv_parser)), 0u);
  delete_node(&cv_node);
  delete_parser(&cv_parser);

  parser_t *vc_parser = make_parser("volatile const i32");
  node_t *vc_node = read_expr_value(_allocator, vc_parser);
  ASSERT_NE(vc_node, nullptr)
      << "the leading 'volatile' must be claimed and the inner 'const' "
         "parsed as its qualified type";
  EXPECT_EQ(node_get_type(vc_node), NODE_TYPE_VOLATILE)
      << "the outer qualifier follows the first keyword";
  const node_t *inner_const = node_get_child(vc_node, VOLATILE_TYPE);
  ASSERT_NE(inner_const, nullptr);
  EXPECT_EQ(node_get_type(inner_const), NODE_TYPE_CONST)
      << "the inner qualifier must parse through the value layer";
  const node_t *inner_const_type = node_get_child(inner_const, CONST_TYPE);
  ASSERT_NE(inner_const_type, nullptr);
  EXPECT_EQ(node_get_type(inner_const_type), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(inner_const_type), "i32"));
  EXPECT_TRUE(location_is(node_get_location(inner_const), "const i32"));
  EXPECT_TRUE(location_is(node_get_location(vc_node), "volatile const i32"));
  EXPECT_EQ(parser_get_position(vc_parser), 5u);
  EXPECT_EQ(vec_get_size(parser_get_diags(vc_parser)), 0u);
  delete_node(&vc_node);
  delete_parser(&vc_parser);
}

/**
 * Verifies the value layer forwards the const rule's error recovery
 * untouched: on "const" (a single KEYWORD, end of stream right after
 * it) the const disjunct reports its "missing type for 'const'
 * declaration" diagnostic and still returns the NODE_TYPE_CONST
 * recovery node with no child slot — the delegation must hand that
 * node up (with its preserved consumption and the recovery span
 * covering the keyword) instead of swallowing it, falling through to
 * the literal rules, or returning NULL.
 */
TEST_F(TestReadExprValue, ForwardsConstRecoveryNodeAndDiagnostic) {
  parser_t *parser = make_parser("const");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "\"const\" must lex to a single KEYWORD";
  node_t *node = read_expr_value(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the const recovery node must be handed up "
         "despite the diagnostic";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_CONST);
  EXPECT_EQ(node_get_child(node, CONST_TYPE), nullptr)
      << "no type follows the keyword, so the type slot must stay empty";
  EXPECT_TRUE(location_is(node_get_location(node), "const"))
      << "the recovery span must cover the consumed keyword";
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the const rule's rewound cursor (just after the keyword) must "
         "be preserved by the delegation";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the const rule's diagnostic must be forwarded";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "missing type for 'const' declaration");
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the cfunc TYPE form is legal in expression position: on
 * "cfunc ()->s32" the value layer routes the keyword into read_cfunc,
 * which yields a NODE_TYPE_CFUNC_TYPE node (return type "s32" in the
 * CFUNC_TYPE slot) WITHOUT the expression-position diagnostic — the
 * whole text is consumed and nothing is reported.
 */
TEST_F(TestReadExprValue, CfuncTypeInExpressionIsLegal) {
  parser_t *parser = make_parser("cfunc ()->s32");
  node_t *node = read_expr_value(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the 'cfunc' keyword must be claimed by the cfunc rule";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_CFUNC_TYPE)
      << "the \"-> return type\" form dispatches to the TYPE node";
  const node_t *type = node_get_child(node, CFUNC_TYPE);
  ASSERT_NE(type, nullptr);
  EXPECT_TRUE(location_is(node_get_location(type), "s32"));
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the whole function type must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a function TYPE is a legal expression value and must not "
         "report";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the cfunc IMPL form is legal in expression position: on
 * "cfunc f (): s32 { }" the value layer hands up the
 * NODE_TYPE_CFUNC_IMPL node (body block attached in the CFUNC_BODY
 * slot) with the whole text consumed and no diagnostic — the
 * expression-position report is reserved for the DECLAR form.
 */
TEST_F(TestReadExprValue, CfuncImplInExpressionIsLegal) {
  parser_t *parser = make_parser("cfunc f (): s32 { }");
  node_t *node = read_expr_value(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_CFUNC_IMPL)
      << "the \": type { body }\" form dispatches to the IMPL node";
  const node_t *body = node_get_child(node, CFUNC_BODY);
  ASSERT_NE(body, nullptr) << "the implementation body must be attached";
  EXPECT_EQ(node_get_type(body), NODE_TYPE_STMT_BLOCK);
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)));
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "an implementation is a legal expression value and must not "
         "report";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the cfunc DECLAR form is reported in expression position
 * but still returned: on "cfunc f (x: i32): s32;" read_expr_value
 * routes into read_cfunc, which builds the NODE_TYPE_CFUNC_DECLAR
 * node (the \";\" left for the statement layer); the value layer then
 * reports exactly one "'cfunc' declaration is not allowed in an
 * expression" diagnostic located at the node and STILL returns that
 * node (error recovery: parsing keeps stepping, never NULL) with the
 * cursor stopped right before the \";\".
 */
TEST_F(TestReadExprValue, CfuncDeclarInExpressionReportedButReturned) {
  parser_t *parser = make_parser("cfunc f (x: i32): s32;");
  node_t *node = read_expr_value(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "a DECLAR in expression position must be reported, not "
         "swallowed — the node is still handed up";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_CFUNC_DECLAR);
  const node_t *name = node_get_child(node, CFUNC_NAME);
  ASSERT_NE(name, nullptr);
  EXPECT_TRUE(location_is(node_get_location(name), "f"));
  const token_t *next = parser_peek(parser, 0);
  ASSERT_NE(next, nullptr);
  EXPECT_TRUE(location_is(token_get_location(next), ";"))
      << "the ';' must stay unconsumed for the statement layer";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the expression-position diagnostic must be reported "
         "(the DECLAR form itself is well-formed)";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "'cfunc' declaration is not allowed in an expression");
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the struct DECLAR form is reported in expression position
 * but still returned: on "struct point;" read_expr_value routes into
 * read_struct, whose unified dispatch relabels the node to
 * NODE_TYPE_STRUCT_DECLAR (the ";" left for the statement layer); the
 * value layer then reports exactly one "'struct' declaration is not
 * allowed in an expression" diagnostic — the scenario check that
 * mirrors the cfunc/undefined/#none precedent — and STILL hands the
 * node up (error recovery: parsing keeps stepping, never NULL) with
 * the name attached and the cursor stopped right before the ";".
 * The IMPL form's legality in expression position is pinned by
 * StructKeywordRoutesToStructRule above.
 */
TEST_F(TestReadExprValue, StructDeclarInExpressionReportedButReturned) {
  parser_t *parser = make_parser("struct point;");
  node_t *node = read_expr_value(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "a DECLAR in expression position must be reported, not "
         "swallowed — the node is still handed up";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_STRUCT_DECLAR);
  const node_t *name = node_get_child(node, STRUCT_NAME);
  ASSERT_NE(name, nullptr);
  EXPECT_TRUE(location_is(node_get_location(name), "point"));
  const token_t *next = parser_peek(parser, 0);
  ASSERT_NE(next, nullptr);
  EXPECT_TRUE(location_is(token_get_location(next), ";"))
      << "the ';' must stay unconsumed for the statement layer";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the expression-position diagnostic must be reported "
         "(the DECLAR form itself is well-formed)";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "'struct' declaration is not allowed in an expression");
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the cunion DECLAR form is reported in expression position
 * but still returned: on "cunion tag;" read_expr_value routes into
 * read_cunion, whose unified dispatch relabels the node to
 * NODE_TYPE_CUNION_DECLAR (the ";" left for the statement layer); the
 * value layer then reports exactly one "'cunion' declaration is not
 * allowed in an expression" diagnostic and STILL hands the node up
 * (the cfunc/struct report-then-return-node precedent) with the name
 * attached and the cursor stopped right before the ";". The IMPL
 * form's legality in expression position is pinned by
 * CunionKeywordRoutesToCunionRule above.
 */
TEST_F(TestReadExprValue, CunionDeclarInExpressionReportedButReturned) {
  parser_t *parser = make_parser("cunion tag;");
  node_t *node = read_expr_value(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "a DECLAR in expression position must be reported, not "
         "swallowed — the node is still handed up";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_CUNION_DECLAR);
  const node_t *name = node_get_child(node, CUNION_NAME);
  ASSERT_NE(name, nullptr);
  EXPECT_TRUE(location_is(node_get_location(name), "tag"));
  const token_t *next = parser_peek(parser, 0);
  ASSERT_NE(next, nullptr);
  EXPECT_TRUE(location_is(token_get_location(next), ";"))
      << "the ';' must stay unconsumed for the statement layer";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the expression-position diagnostic must be reported "
         "(the DECLAR form itself is well-formed)";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "'cunion' declaration is not allowed in an expression");
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the value layer routes "." into the initializer-list rule
 * (the arm ahead of read_array): on ".{ 1 }" the '.' matches no
 * literal and only the init-list disjunct claims it, so read_expr_value
 * returns the NODE_TYPE_INIT_LIST node with the positional element
 * "1" in INIT_LIST_FIELD0, the null type hole in INIT_LIST_TYPE, a
 * span covering the whole list, everything consumed, and no
 * diagnostics — a NULL from the arm would lose the designated form
 * entirely.
 */
TEST_F(TestReadExprValue, DotOpenBraceRoutesToInitListRule) {
  parser_t *parser = make_parser(".{ 1 }");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 6u)
      << "\".{ 1 }\" must lex to SYMBOL, SYMBOL, WHITESPACE, NUMERIC, "
         "WHITESPACE, SYMBOL";
  node_t *node = read_expr_value(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the '.' at the cursor must be claimed by the init-list "
         "disjunct";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_INIT_LIST)
      << "pin: a value-position '.' must build an init-list node, never "
         "be lost as NULL before the literal fallback";
  EXPECT_EQ(node_get_child(node, INIT_LIST_TYPE), nullptr)
      << "the untyped form leaves the type slot empty";
  const node_t *element = node_get_child(node, INIT_LIST_FIELD0);
  ASSERT_NE(element, nullptr);
  EXPECT_EQ(node_get_type(element), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_TRUE(location_is(node_get_location(element), "1"));
  EXPECT_TRUE(location_is(node_get_location(node), ".{ 1 }"))
      << "the node's span must cover the whole list";
  EXPECT_EQ(parser_get_position(parser), 6u)
      << "the whole list including the '}' must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the wiring composes: on ".{ .a = .{ .b = 1 } }" the
 * full expression chain reaches the init-list rule from the value
 * layer, and the nested ".{ .b = 1 }" parses as the outer element's
 * value through the field rule's read_expr edge — the outer node is
 * an INIT_LIST whose element 0 is an INIT_FIELD ("a") whose value is
 * another INIT_LIST holding the INIT_FIELD ("b" = 1). Everything is
 * consumed in one call with no diagnostics.
 */
TEST_F(TestReadExprValue, NestedInitListParsesThroughExprChain) {
  parser_t *parser = make_parser(".{ .a = .{ .b = 1 } }");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 21u);
  node_t *node = read_expr_value(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the nested designated list must parse whole";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_INIT_LIST);
  const node_t *outer_field = node_get_child(node, INIT_LIST_FIELD0);
  ASSERT_NE(outer_field, nullptr);
  EXPECT_EQ(node_get_type(outer_field), NODE_TYPE_INIT_FIELD);
  const node_t *outer_name =
      node_get_child(outer_field, INIT_FIELD_NAME);
  ASSERT_NE(outer_name, nullptr);
  EXPECT_TRUE(location_is(node_get_location(outer_name), "a"));
  const node_t *outer_value =
      node_get_child(outer_field, INIT_FIELD_VALUE);
  ASSERT_NE(outer_value, nullptr);
  EXPECT_EQ(node_get_type(outer_value), NODE_TYPE_INIT_LIST)
      << "the inner '.{ .b = 1 }' must parse through the expr edge";
  const node_t *inner_field =
      node_get_child(outer_value, INIT_LIST_FIELD0);
  ASSERT_NE(inner_field, nullptr);
  EXPECT_EQ(node_get_type(inner_field), NODE_TYPE_INIT_FIELD);
  const node_t *inner_name =
      node_get_child(inner_field, INIT_FIELD_NAME);
  ASSERT_NE(inner_name, nullptr);
  EXPECT_TRUE(location_is(node_get_location(inner_name), "b"));
  EXPECT_EQ(parser_get_position(parser), 21u)
      << "the whole nested structure must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

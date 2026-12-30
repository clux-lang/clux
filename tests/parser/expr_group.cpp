// Description: Unit tests for the parenthesized group rule
//              (src/parser/expr_group.c): read_expr_group reads "("
//              expr ")" as the recursion point of the expression tree
//              — the body is reparsed through the full read_expr
//              entry, so precedence resets inside the parentheses
//              ("(1 + 2) * 3" groups the sum before the product), the
//              span runs from "(" to ")" (or to the body's end when
//              the ")" is missing), a non-"(" lookahead (including
//              end of stream) is a no-match, a missing body reports
//              "missing expression for group" and rewinds to just
//              after the "(", a missing ")" reports "missing ')' for
//              group" and keeps the body attached, and a depth abort
//              bubbles up as NULL without any mid-state diagnostic.
// Create: 2026-12-30
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/expr.h"
#include "parser/expr_group.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"
#include <cstdlib>
#include <string>

#include <gtest/gtest.h>

// The counting allocation hooks mirror the TestReadExprMember fixture:
// every block is tracked so TearDown can assert every parser/node/err
// block was released (delete_node + delete_parser leak oracle).
class TestReadExprGroup : public ::testing::Test {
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

  // Finds the minimal max_depth at which read_expr_group parses @p src
  // into a node (non-NULL on a non-aborted parser), scanning budgets
  // upward. Reject-side tests use the found minimum minus one, so they
  // sit exactly one unit below the real budget without hard-coding the
  // guarded edge accounting inside the body's read_expr descent. Every
  // scan iteration releases its parser and node, so against the
  // counting allocator this helper doubles as a leak probe for every
  // rejected budget below the minimum.
  size_t minimal_group_depth(const char *src) {
    for (size_t depth = 1; depth <= 128u; depth++) {
      parser_t *parser = create_parser(_allocator, "test.clx", src);
      parser_set_max_depth(parser, depth);
      node_t *node = read_expr_group(_allocator, parser);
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

size_t TestReadExprGroup::_live_blocks = 0;

/**
 * Verifies the plain match on "(1)" (SYMBOL + NUMERIC + SYMBOL, no
 * whitespace): read_expr_group returns a NODE_TYPE_EXPR_GROUP node
 * whose BODY slot (EXPR_GROUP_BODY = 0) holds the "1" as a
 * NODE_TYPE_LITERAL_NUMERIC, whose span covers exactly "(1)" (from the
 * opening to the closing parenthesis, both ends inclusive of span),
 * and consumes exactly the three tokens (position 0 to 3) with no
 * diagnostics.
 */
TEST_F(TestReadExprGroup, MatchTightParensBuildGroupNode) {
  parser_t *parser = make_parser("(1)");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"(1)\" must lex to SYMBOL + NUMERIC + SYMBOL";
  node_t *node = read_expr_group(_allocator, parser);
  ASSERT_NE(node, nullptr) << "'(' at the cursor must match the group rule";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_GROUP);
  const node_t *body = node_get_child(node, EXPR_GROUP_BODY);
  ASSERT_NE(body, nullptr) << "the BODY slot must hold the inner expression";
  EXPECT_EQ(node_get_type(body), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_TRUE(location_is(node_get_location(body), "1"))
      << "the body node's span must cover \"1\"";
  EXPECT_TRUE(location_is(node_get_location(node), "(1)"))
      << "the group's span must run from '(' to ')'";
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "a match must consume '(' + body + ')' (3 tokens)";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the match with whitespace around the body: on
 * "( 1 + 2 )" the rule skips whitespace after "(" and before ")", the
 * body parses as a complete binary tree (NODE_TYPE_EXPR_ADD with "1"
 * and "2" as operands), the group's span spans the whitespace-bearing
 * text "( 1 + 2 )", and all nine tokens are consumed.
 */
TEST_F(TestReadExprGroup, MatchWithWhitespaceBuildsBinaryBody) {
  parser_t *parser = make_parser("( 1 + 2 )");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 9u)
      << "\"( 1 + 2 )\" must lex to 9 tokens (3 symbols, 2 numerics, "
         "1 operator, 4 whitespace)";
  node_t *node = read_expr_group(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_GROUP);
  const node_t *body = node_get_child(node, EXPR_GROUP_BODY);
  ASSERT_NE(body, nullptr);
  EXPECT_EQ(node_get_type(body), NODE_TYPE_EXPR_ADD)
      << "the body must be the full binary tree between the parentheses";
  const node_t *left = node_get_child(body, EXPR_BINARY_LEFT);
  ASSERT_NE(left, nullptr);
  EXPECT_EQ(node_get_type(left), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_TRUE(location_is(node_get_location(left), "1"));
  const node_t *right = node_get_child(body, EXPR_BINARY_RIGHT);
  ASSERT_NE(right, nullptr);
  EXPECT_EQ(node_get_type(right), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_TRUE(location_is(node_get_location(right), "2"));
  EXPECT_TRUE(location_is(node_get_location(node), "( 1 + 2 )"))
      << "the group's span must cover the whole parenthesized region";
  EXPECT_EQ(parser_get_position(parser), 9u)
      << "the match must consume every token including both whitespace "
         "runs";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the precedence reset — the recursion-point contract of the
 * group rule: on "(1 + 2) * 3" the full read_expr entry (the binary
 * ladder) returns a NODE_TYPE_EXPR_MUL whose left slot holds the
 * group (NODE_TYPE_EXPR_GROUP spanning "(1 + 2)") and whose right slot
 * holds the "3"; the group's body is the complete EXPR_ADD tree. The
 * sum is grouped before the product only because the body reparses
 * through read_expr, resetting precedence inside the parentheses.
 */
TEST_F(TestReadExprGroup, PrecedenceResetsInsideGroup) {
  parser_t *parser = make_parser("(1 + 2) * 3");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 11u)
      << "\"(1 + 2) * 3\" must lex to 11 tokens (5 symbols, 2 numerics, "
         "1 operator, 4 whitespace)";
  node_t *node = read_expr(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the full expression entry must parse \"(1 + 2) * 3\"";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_MUL)
      << "without the group's precedence reset the '*' would bind "
         "before the '+' and the root would not be a product";
  const node_t *group = node_get_child(node, EXPR_BINARY_LEFT);
  ASSERT_NE(group, nullptr);
  EXPECT_EQ(node_get_type(group), NODE_TYPE_EXPR_GROUP);
  EXPECT_TRUE(location_is(node_get_location(group), "(1 + 2)"))
      << "the group span must cover exactly the parenthesized sum";
  const node_t *sum = node_get_child(group, EXPR_GROUP_BODY);
  ASSERT_NE(sum, nullptr);
  EXPECT_EQ(node_get_type(sum), NODE_TYPE_EXPR_ADD)
      << "the group body must hold the whole sum";
  const node_t *right = node_get_child(node, EXPR_BINARY_RIGHT);
  ASSERT_NE(right, nullptr);
  EXPECT_EQ(node_get_type(right), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_TRUE(location_is(node_get_location(right), "3"));
  EXPECT_EQ(parser_get_position(parser), 11u)
      << "the whole expression must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies nesting recursion: on "(( 1 ))" the outer group's BODY slot
 * holds the inner group, whose BODY slot holds the "1" literal — the
 * group rule must descend through itself via the read_expr recursion
 * point. The outer span covers the whole "(( 1 ))" and all seven
 * tokens are consumed.
 */
TEST_F(TestReadExprGroup, NestedGroupsNestNodes) {
  parser_t *parser = make_parser("(( 1 ))");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 7u)
      << "\"(( 1 ))\" must lex to 4 symbols, 1 numeric, 2 whitespace";
  node_t *outer = read_expr_group(_allocator, parser);
  ASSERT_NE(outer, nullptr)
      << "the outermost '(' must open the outer group";
  EXPECT_EQ(node_get_type(outer), NODE_TYPE_EXPR_GROUP);
  EXPECT_TRUE(location_is(node_get_location(outer), "(( 1 ))"));
  const node_t *inner = node_get_child(outer, EXPR_GROUP_BODY);
  ASSERT_NE(inner, nullptr) << "the outer BODY slot must hold the inner group";
  EXPECT_EQ(node_get_type(inner), NODE_TYPE_EXPR_GROUP);
  EXPECT_TRUE(location_is(node_get_location(inner), "( 1 )"))
      << "the inner group's span must exclude the outer parentheses";
  const node_t *literal = node_get_child(inner, EXPR_GROUP_BODY);
  ASSERT_NE(literal, nullptr);
  EXPECT_EQ(node_get_type(literal), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_TRUE(location_is(node_get_location(literal), "1"));
  EXPECT_EQ(parser_get_position(parser), 7u)
      << "both group levels together must consume every token";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&outer);
  delete_parser(&parser);
}

/**
 * Verifies the no-match on a non-"(" SYMBOL: on "]" read_expr_group
 * returns NULL, the cursor stays at slot 0, and nothing is reported —
 * the rule must not claim tokens belonging to an enclosing construct.
 */
TEST_F(TestReadExprGroup, NoMatchOnClosingBracketKeepsCursor) {
  parser_t *parser = make_parser("]");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_SYMBOL)
      << "precondition: \"]\" must lex as a SYMBOL token";
  EXPECT_EQ(read_expr_group(_allocator, parser), nullptr)
      << "only \"(\" may open the group rule";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "a no-match must not move the cursor";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a no-match is not an error and must not report";
  delete_parser(&parser);
}

/**
 * Verifies the no-match on a NUMERIC at the cursor: on "1234" the rule
 * returns NULL with the cursor unmoved and no diagnostics — a literal
 * is the group's sibling disjunct in the value layer, never a group.
 */
TEST_F(TestReadExprGroup, NoMatchOnNumericKeepsCursor) {
  parser_t *parser = make_parser("1234");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  EXPECT_EQ(read_expr_group(_allocator, parser), nullptr);
  EXPECT_EQ(parser_get_position(parser), 0u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the no-match at an exhausted stream: with the cursor
 * clamped to the token count (peek(0) NULL), read_expr_group returns
 * NULL without crashing and the cursor stays at the clamped position.
 */
TEST_F(TestReadExprGroup, NoMatchAtEndOfStreamKeepsCursor) {
  parser_t *parser = make_parser("(1)");
  parser_next(parser, SIZE_MAX); // Clamp the cursor to the token count.
  const size_t clamped = parser_get_position(parser);
  EXPECT_EQ(parser_peek(parser, 0), nullptr)
      << "precondition: the stream must be exhausted";
  EXPECT_EQ(read_expr_group(_allocator, parser), nullptr)
      << "an exhausted stream must not match";
  EXPECT_EQ(parser_get_position(parser), clamped);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the missing-body recovery on "()": the "(" is consumed, but
 * the ")" cannot start an expression, so the rule reports exactly one
 * "missing expression for group" diagnostic spanning the "(", rewinds
 * the cursor to just after the "(" (position 1, so the consumed "("
 * still guarantees progress), leaves the BODY slot empty, and still
 * returns the group node.
 */
TEST_F(TestReadExprGroup, MissingBodyOnEmptyParens) {
  parser_t *parser = make_parser("()");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"()\" must lex to SYMBOL + SYMBOL";
  node_t *node = read_expr_group(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the group node must be returned despite the "
         "missing body";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_GROUP);
  EXPECT_EQ(node_get_child(node, EXPR_GROUP_BODY), nullptr)
      << "the BODY slot must stay empty when the body is missing";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the missing-body diagnostic must be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing expression for group");
  EXPECT_TRUE(location_is(err_get_location(err), "("))
      << "the diagnostic's span must cover the \"(\"";
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the cursor must rewind to just after the \"(\"";
  const token_t *rewound = parser_peek(parser, 0);
  ASSERT_NE(rewound, nullptr);
  EXPECT_EQ(token_get_type(rewound), TOKEN_TYPE_SYMBOL)
      << "the \")\" closer must be left untouched for the caller";
  EXPECT_TRUE(location_is(token_get_location(rewound), ")"));
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the missing-body recovery on "(,": the "," SYMBOL cannot
 * start an expression, so the rule behaves exactly like the empty
 * "()": one "missing expression for group" diagnostic, an empty BODY
 * slot, a returned node, and the cursor rewound to just after the "("
 * (position 1, the "," left untouched for the caller).
 */
TEST_F(TestReadExprGroup, MissingBodyOnComma) {
  parser_t *parser = make_parser("(,");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"(,\" must lex to SYMBOL + SYMBOL";
  node_t *node = read_expr_group(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the group node must be returned despite the "
         "comma body";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_GROUP);
  EXPECT_EQ(node_get_child(node, EXPR_GROUP_BODY), nullptr);
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing expression for group");
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the cursor must rewind to just after the \"(\"";
  const token_t *rewound = parser_peek(parser, 0);
  ASSERT_NE(rewound, nullptr);
  EXPECT_TRUE(location_is(token_get_location(rewound), ","))
      << "the offending \",\" must be left untouched at slot 0";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the missing-closer recovery at the end of the stream: the
 * "(" and the body "1" are consumed, but no ")" follows, so the rule
 * reports exactly one "missing ')' for group" diagnostic, keeps the
 * body attached to the BODY slot, extends the node's span from the
 * "(" to the body's end ("(1"), rewinds the cursor to just after the
 * body (position 2 == token count), and still returns the node.
 */
TEST_F(TestReadExprGroup, MissingCloserAtEndOfStreamKeepsBody) {
  parser_t *parser = make_parser("(1");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"(1\" must lex to SYMBOL + NUMERIC";
  node_t *node = read_expr_group(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the group node must be returned despite the "
         "missing ')'";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_GROUP);
  const node_t *body = node_get_child(node, EXPR_GROUP_BODY);
  ASSERT_NE(body, nullptr) << "the parsed body must stay attached";
  EXPECT_EQ(node_get_type(body), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_TRUE(location_is(node_get_location(body), "1"));
  EXPECT_TRUE(location_is(node_get_location(node), "(1"))
      << "the span must run from '(' to the body's end";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the missing-closer diagnostic must be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing ')' for group");
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the cursor must rewind to just after the body (the end here)";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the missing-closer recovery in mid-stream: on "(1 ]" the
 * "]" SYMBOL may not close a group, so the rule reports one "missing
 * ')' for group" diagnostic, keeps the "1" body attached, and rewinds
 * the cursor to just after the body (position 2): the whitespace the
 * rule had skipped is handed back to the caller (peek(0) is the
 * WHITESPACE) and the offending "]" is left untouched at slot 1 for
 * the enclosing construct to consume.
 */
TEST_F(TestReadExprGroup, MissingCloserBeforeBracketLeavesBracket) {
  parser_t *parser = make_parser("(1 ]");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 4u)
      << "\"(1 ]\" must lex to SYMBOL, NUMERIC, WHITESPACE, SYMBOL";
  node_t *node = read_expr_group(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the group node must be returned despite the "
         "']'";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_GROUP);
  const node_t *body = node_get_child(node, EXPR_GROUP_BODY);
  ASSERT_NE(body, nullptr);
  EXPECT_EQ(node_get_type(body), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_TRUE(location_is(node_get_location(body), "1"));
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing ')' for group");
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the cursor must rewind to just after the body: the skipped "
         "whitespace is handed back to the caller";
  const token_t *rewound = parser_peek(parser, 0);
  ASSERT_NE(rewound, nullptr);
  EXPECT_EQ(token_get_type(rewound), TOKEN_TYPE_WHITESPACE)
      << "peek(0) must be the WHITESPACE the rule had skipped";
  const token_t *bracket = parser_peek(parser, 1);
  ASSERT_NE(bracket, nullptr);
  EXPECT_EQ(token_get_type(bracket), TOKEN_TYPE_SYMBOL)
      << "the \"]\" must be left untouched at slot 1";
  EXPECT_TRUE(location_is(token_get_location(bracket), "]"));
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the aborted entry short-circuit: after a rejected push sets
 * the abort flag, read_expr_group on "(" (no body after it) returns
 * NULL — not the usual error-recovery node — without consuming any
 * token beyond the entry probe and without reporting "missing
 * expression for group": the entry probe must bail out before the
 * missing-body branch is ever reached.
 */
TEST_F(TestReadExprGroup, AbortedEntryShortCircuitsWithoutDiagnostic) {
  parser_t *parser = make_parser("(");
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_FALSE(parser_push_stack(parser, loc)) // depth 0: 0 + 1 >= 1
      << "the first push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_expr_group(_allocator, parser), nullptr)
      << "an aborted parser must short-circuit at the group entry, even "
         "though the '(' would otherwise take error recovery";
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
         "\"missing expression for group\" was reported";
  delete_parser(&parser);
}

/**
 * Verifies the mid-descent depth abort on the recursion point: each
 * nesting level of groups adds guarded read-call edges to the descent
 * tree, so "(((1)))"'s measured minimal budget must exceed "(1)"'s
 * (nesting hangs real depth). One unit below the measured budget the
 * guard rejects the deepest push inside the inner groups and the
 * abort must unwind completely: read_expr_group returns NULL, the
 * parser ends aborted, and the ONLY diagnostic is the depth guard's
 * own — in particular no "missing expression for group" may follow
 * the abort (the mid-state recovery must stay silent on bubble
 * paths). The counting allocator's TearDown oracle then proves the
 * half-built inner trees leak nothing.
 */
TEST_F(TestReadExprGroup, NestingHangsDepthAndAbortsSilentlyLeakFree) {
  const size_t minimal_plain = minimal_group_depth("(1)");
  ASSERT_NE(minimal_plain, 0u) << "\"(1)\" must parse at some budget";
  const size_t minimal_nested = minimal_group_depth("(((1)))");
  ASSERT_NE(minimal_nested, 0u) << "\"(((1)))\" must parse at some budget";
  EXPECT_GT(minimal_nested, minimal_plain)
      << "every nesting level must add guarded read-call edges: nested "
         "groups must cost more depth than a single group";
  parser_t *parser = make_parser("(((1)))");
  parser_set_max_depth(parser, minimal_nested - 1u);
  EXPECT_EQ(read_expr_group(_allocator, parser), nullptr)
      << "one unit below the budget the whole chain must bubble as NULL";
  EXPECT_TRUE(parser_is_aborted(parser))
      << "the rejected push must have set the abort flag";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "the abort must stay silent: only the guard's own diagnostic, "
         "no \"missing expression for group\" may follow";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               ("expression nesting is too deep (limit is " +
                    std::to_string(minimal_nested - 1u) + ")")
                   .c_str());
  delete_parser(&parser); // Leak oracle runs in TearDown.
}

/**
 * Verifies that a recovered inner group still folds into an outer
 * group: on "( ()" the inner group takes the missing-body recovery
 * (it returns a GROUP node with an empty BODY slot and its own
 * "missing expression for group" diagnostic), and the outer group —
 * whose BODY slot must hold exactly that recovered node — closes
 * normally on the ")" without adding any further diagnostic.
 */
TEST_F(TestReadExprGroup, InnerRecoveryStillFoldsOuter) {
  parser_t *parser = make_parser("( ()");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 4u)
      << "\"( ()\" must lex to SYMBOL + WHITESPACE + SYMBOL + SYMBOL";
  node_t *outer = read_expr_group(_allocator, parser);
  ASSERT_NE(outer, nullptr)
      << "the outer group must complete around the recovered inner";
  EXPECT_EQ(node_get_type(outer), NODE_TYPE_EXPR_GROUP);
  EXPECT_TRUE(location_is(node_get_location(outer), "( ()"))
      << "the outer span must run from its '(' to the ')'";
  const node_t *inner = node_get_child(outer, EXPR_GROUP_BODY);
  ASSERT_NE(inner, nullptr)
      << "the outer BODY slot must hold the recovered inner group";
  EXPECT_EQ(node_get_type(inner), NODE_TYPE_EXPR_GROUP);
  EXPECT_EQ(node_get_child(inner, EXPR_GROUP_BODY), nullptr)
      << "the inner group must be the missing-body recovery node";
  EXPECT_EQ(parser_get_position(parser), 4u)
      << "the whole input must be consumed";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "only the inner group's diagnostic may exist";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing expression for group");
  EXPECT_TRUE(location_is(err_get_location(err), "("))
      << "the diagnostic must span the inner '(' — the second token";
  delete_node(&outer);
  delete_parser(&parser);
}

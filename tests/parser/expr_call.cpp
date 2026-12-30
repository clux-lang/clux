// Description: Unit tests for the call postfix rule
//              (src/parser/expr_call.c): read_expr_call reads only the
//              "(" args ")" part (the callee host is attached by the
//              upstream postfix loop, so slot 0 must stay NULL), skips
//              whitespace around "(", between arguments, and before
//              ")", and parses each argument through the full read_expr
//              entry, so calls nest with the whole expression grammar.
//              Slot layout under test: EXPR_CALL_HOST = 0 (callee, NULL
//              from this rule), EXPR_CALL_ARG0 + i = 1 + i (argument i
//              in source order; "()" grows only the host hole). Error
//              recovery: a missing argument ("(", "(a,") reports
//              "missing ')'", rewinds to just before the failed
//              argument, keeps the arguments gathered so far, and still
//              returns the node; a missing separator ("(a b)") reports
//              "missing ','", rewinds to just after that argument, and
//              keeps it attached. A depth abort bubbles up as NULL
//              through READ_NODE_KEEP without any mid-state diagnostic,
//              and the half-built call node is released (leak oracle).
// Create: 2026-12-30
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/expr.h"
#include "parser/expr_addrof.h"
#include "parser/expr_call.h"
#include "parser/expr_group.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"
#include <cstdlib>
#include <string>

#include <gtest/gtest.h>

// The counting allocation hooks mirror the TestReadExprGroup fixture:
// every block is tracked so TearDown can assert every parser/node/err
// block was released (delete_node + delete_parser leak oracle).
class TestReadExprCall : public ::testing::Test {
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

  // Finds the minimal max_depth at which read_expr_call parses @p src
  // into a node (non-NULL on a non-aborted parser), scanning budgets
  // upward. The abort-side test uses the found minimum minus one, so it
  // sits exactly one unit below the real budget without hard-coding the
  // guarded edge accounting inside the argument read_expr descents.
  // Every scan iteration releases its parser and node, so against the
  // counting allocator this helper doubles as a leak probe for every
  // rejected budget below the minimum.
  size_t minimal_call_depth(const char *src) {
    for (size_t depth = 1; depth <= 128u; depth++) {
      parser_t *parser = create_parser(_allocator, "test.clx", src);
      parser_set_max_depth(parser, depth);
      node_t *node = read_expr_call(_allocator, parser);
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

size_t TestReadExprCall::_live_blocks = 0;

/**
 * Verifies the empty call "()" (SYMBOL + SYMBOL, no whitespace): the
 * rule returns a NODE_TYPE_EXPR_CALL node whose only slot is the host
 * hole (EXPR_CALL_HOST = 0, NULL — the postfix loop attaches the
 * callee) with no argument slots, whose span covers exactly "()" (from
 * the opening to the closing parenthesis), which consumed both tokens
 * (position 2), and which reported nothing.
 */
TEST_F(TestReadExprCall, EmptyCallBuildsNodeWithHostHoleOnly) {
  parser_t *parser = make_parser("()");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"()\" must lex to SYMBOL + SYMBOL";
  node_t *node = read_expr_call(_allocator, parser);
  ASSERT_NE(node, nullptr) << "'(' at the cursor must match the call rule";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_CALL);
  EXPECT_EQ(node_get_child(node, EXPR_CALL_HOST), nullptr)
      << "the host slot must stay NULL: the postfix loop attaches it";
  EXPECT_EQ(node_get_child(node, EXPR_CALL_ARG0), nullptr)
      << "an empty call must have no argument slots";
  EXPECT_EQ(vec_get_size(node_get_children(node)), 1u)
      << "the empty call grows only the host hole";
  EXPECT_TRUE(location_is(node_get_location(node), "()"))
      << "the span must run from '(' to ')'";
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "a match must consume '(' + ')' (2 tokens)";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the single-argument call "(a)": the argument lands in
 * EXPR_CALL_ARG0 (slot 1 — the slot above the host hole, never slot 0)
 * as the identifier "a", the host slot stays NULL, the children vector
 * holds exactly the two slots, the span covers "(a)", and both tokens
 * are consumed.
 */
TEST_F(TestReadExprCall, SingleArgFillsArg0SlotAboveHostHole) {
  parser_t *parser = make_parser("(a)");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"(a)\" must lex to SYMBOL + IDENTIFIER + SYMBOL";
  node_t *node = read_expr_call(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_CALL);
  EXPECT_EQ(node_get_child(node, EXPR_CALL_HOST), nullptr);
  const node_t *arg0 = node_get_child(node, EXPR_CALL_ARG0);
  ASSERT_NE(arg0, nullptr) << "the first argument must be attached";
  EXPECT_EQ(node_get_type(arg0), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(arg0), "a"));
  EXPECT_EQ(node_get_child(node, EXPR_CALL_ARG0 + 1), nullptr)
      << "a single-argument call has no second argument slot";
  EXPECT_EQ(vec_get_size(node_get_children(node)), 2u)
      << "the vector must hold the host hole plus exactly one argument";
  EXPECT_TRUE(location_is(node_get_location(node), "(a)"));
  EXPECT_EQ(parser_get_position(parser), 3u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the two-argument call "(a, b)" — the anti-regression pin for
 * the EXPR_CALL_ARG0 slot layout: argument i must live in slot
 * EXPR_CALL_ARG0 + i = 1 + i, never in slot 0 (EXPR_CALL_HOST). The
 * host slot stays NULL, "a" sits in slot 1 and "b" in slot 2, in source
 * order; the vector holds exactly three slots. Were EXPR_CALL_ARG0 a
 * bare macro again (slot 0), the first argument would collide with the
 * host hole and slot 2 would be empty — these assertions fail
 * immediately on that regression.
 */
TEST_F(TestReadExprCall, TwoArgsPinArg0AtSlotOneArg1AtSlotTwo) {
  parser_t *parser = make_parser("(a, b)");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 6u)
      << "\"(a, b)\" must lex to SYMBOL, IDENTIFIER, SYMBOL, WHITESPACE, "
         "IDENTIFIER, SYMBOL";
  node_t *node = read_expr_call(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_CALL);
  EXPECT_EQ(node_get_child(node, EXPR_CALL_HOST), nullptr)
      << "the host slot must stay NULL even with arguments attached";
  const node_t *arg0 = node_get_child(node, EXPR_CALL_ARG0);
  ASSERT_NE(arg0, nullptr) << "the first argument must sit in slot 1, "
                              "not in the host slot";
  EXPECT_EQ(node_get_type(arg0), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(arg0), "a"));
  const node_t *arg1 = node_get_child(node, EXPR_CALL_ARG0 + 1);
  ASSERT_NE(arg1, nullptr) << "the second argument must sit in slot 2";
  EXPECT_EQ(node_get_type(arg1), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(arg1), "b"));
  EXPECT_EQ(vec_get_size(node_get_children(node)), 3u)
      << "the vector must hold the host hole plus two argument slots";
  EXPECT_TRUE(location_is(node_get_location(node), "(a, b)"));
  EXPECT_EQ(parser_get_position(parser), 6u)
      << "the whole list including the interior whitespace is consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the three-argument call "(a, b, c)": the argument list grows
 * on demand — slot 1 holds "a", slot 2 "b", slot 3 "c" (source order),
 * the host slot stays NULL, the vector holds exactly four slots, and
 * the span covers the whole "(a, b, c)" with every token consumed.
 */
TEST_F(TestReadExprCall, ThreeArgsGrowSlotsInSourceOrder) {
  parser_t *parser = make_parser("(a, b, c)");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 9u)
      << "\"(a, b, c)\" must lex to SYMBOL, IDENTIFIER, SYMBOL, "
         "WHITESPACE, IDENTIFIER, SYMBOL, WHITESPACE, IDENTIFIER, SYMBOL";
  node_t *node = read_expr_call(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_CALL);
  EXPECT_EQ(node_get_child(node, EXPR_CALL_HOST), nullptr);
  const char *names[3] = {"a", "b", "c"};
  for (size_t i = 0; i < 3u; i++) {
    const node_t *arg = node_get_child(node, EXPR_CALL_ARG0 + i);
    ASSERT_NE(arg, nullptr) << "argument " << i << " must be attached";
    EXPECT_EQ(node_get_type(arg), NODE_TYPE_LITERAL_IDENTIFIER);
    EXPECT_TRUE(location_is(node_get_location(arg), names[i]))
        << "argument " << i << " must keep its source order";
  }
  EXPECT_EQ(node_get_child(node, EXPR_CALL_ARG0 + 3), nullptr);
  EXPECT_EQ(vec_get_size(node_get_children(node)), 4u);
  EXPECT_TRUE(location_is(node_get_location(node), "(a, b, c)"));
  EXPECT_EQ(parser_get_position(parser), 9u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies each argument is a full expression parsed through read_expr:
 * on "(x + 1, g(y), a.&)" the first argument is a NODE_TYPE_EXPR_ADD
 * tree over "x" and "1", the second is a nested NODE_TYPE_EXPR_CALL
 * whose host is the identifier "g" and whose own argument is "y" (the
 * whole postfix machinery runs inside an argument), and the third is a
 * NODE_TYPE_EXPR_ADDROF over the host "a". No diagnostics and the whole
 * input is consumed.
 */
TEST_F(TestReadExprCall, ArgumentsAreFullExpressions) {
  parser_t *parser = make_parser("(x + 1, g(y), a.&)");
  node_t *node = read_expr_call(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_CALL);
  const node_t *sum = node_get_child(node, EXPR_CALL_ARG0);
  ASSERT_NE(sum, nullptr) << "the binary argument must be attached";
  EXPECT_EQ(node_get_type(sum), NODE_TYPE_EXPR_ADD)
      << "the first argument must parse as a full binary tree";
  EXPECT_TRUE(location_is(node_get_location(node), "(x + 1, g(y), a.&)"))
      << "the call's span must cover the whole argument list";
  const node_t *left = node_get_child(sum, EXPR_BINARY_LEFT);
  ASSERT_NE(left, nullptr);
  EXPECT_TRUE(location_is(node_get_location(left), "x"));
  const node_t *right = node_get_child(sum, EXPR_BINARY_RIGHT);
  ASSERT_NE(right, nullptr);
  EXPECT_TRUE(location_is(node_get_location(right), "1"));
  const node_t *nested = node_get_child(node, EXPR_CALL_ARG0 + 1);
  ASSERT_NE(nested, nullptr) << "the nested call argument must be attached";
  EXPECT_EQ(node_get_type(nested), NODE_TYPE_EXPR_CALL)
      << "\"g(y)\" must parse as a call inside the argument list";
  const node_t *g = node_get_child(nested, EXPR_CALL_HOST);
  ASSERT_NE(g, nullptr) << "the nested call's host must be filled by its "
                           "postfix loop";
  EXPECT_EQ(node_get_type(g), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(g), "g"));
  const node_t *y = node_get_child(nested, EXPR_CALL_ARG0);
  ASSERT_NE(y, nullptr);
  EXPECT_TRUE(location_is(node_get_location(y), "y"));
  const node_t *addrof = node_get_child(node, EXPR_CALL_ARG0 + 2);
  ASSERT_NE(addrof, nullptr) << "the addrof argument must be attached";
  EXPECT_EQ(node_get_type(addrof), NODE_TYPE_EXPR_ADDROF)
      << "\"a.&\" must parse as the addrof postfix inside the list";
  const node_t *a = node_get_child(addrof, EXPR_ADDROF_HOST);
  ASSERT_NE(a, nullptr);
  EXPECT_TRUE(location_is(node_get_location(a), "a"));
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the whole argument list must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies precedence resets inside a grouped argument: on
 * "((a + b) * c)" the single argument parses as a NODE_TYPE_EXPR_MUL
 * whose left slot holds a NODE_TYPE_EXPR_GROUP spanning "(a + b)" with
 * the EXPR_ADD tree in its body — the sum groups before the product
 * only because the group reparses through read_expr.
 */
TEST_F(TestReadExprCall, GroupArgumentResetsPrecedence) {
  parser_t *parser = make_parser("((a + b) * c)");
  node_t *node = read_expr_call(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_CALL);
  const node_t *mul = node_get_child(node, EXPR_CALL_ARG0);
  ASSERT_NE(mul, nullptr);
  EXPECT_EQ(node_get_type(mul), NODE_TYPE_EXPR_MUL)
      << "the grouped sum must bind as the product's left operand";
  const node_t *group = node_get_child(mul, EXPR_BINARY_LEFT);
  ASSERT_NE(group, nullptr);
  EXPECT_EQ(node_get_type(group), NODE_TYPE_EXPR_GROUP);
  EXPECT_TRUE(location_is(node_get_location(group), "(a + b)"));
  const node_t *body = node_get_child(group, EXPR_GROUP_BODY);
  ASSERT_NE(body, nullptr);
  EXPECT_EQ(node_get_type(body), NODE_TYPE_EXPR_ADD)
      << "the group body must hold the whole sum";
  const node_t *c = node_get_child(mul, EXPR_BINARY_RIGHT);
  ASSERT_NE(c, nullptr);
  EXPECT_TRUE(location_is(node_get_location(c), "c"));
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)));
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies whitespace tolerance around every delimiter: on
 * "( a , b )" the rule skips whitespace after "(", around ",", and
 * before ")", so the tree is identical to "(a, b)" — host slot NULL,
 * slot 1 "a", slot 2 "b" — while the span covers the whole
 * whitespace-bearing text and all nine tokens are consumed.
 */
TEST_F(TestReadExprCall, WhitespaceAroundDelimitersIsSkipped) {
  parser_t *parser = make_parser("( a , b )");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 9u)
      << "\"( a , b )\" must lex to 4 symbols, 2 identifiers, 1 comma, "
         "4 whitespace";
  node_t *node = read_expr_call(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_CALL);
  EXPECT_EQ(node_get_child(node, EXPR_CALL_HOST), nullptr);
  const node_t *arg0 = node_get_child(node, EXPR_CALL_ARG0);
  ASSERT_NE(arg0, nullptr);
  EXPECT_TRUE(location_is(node_get_location(arg0), "a"));
  const node_t *arg1 = node_get_child(node, EXPR_CALL_ARG0 + 1);
  ASSERT_NE(arg1, nullptr);
  EXPECT_TRUE(location_is(node_get_location(arg1), "b"));
  EXPECT_TRUE(location_is(node_get_location(node), "( a , b )"))
      << "the span must cover the whole whitespace-bearing list";
  EXPECT_EQ(parser_get_position(parser), 9u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies whitespace spanning newlines is skipped: on "(\na\n)" the
 * rule crosses the newline whitespace after "(" and after the argument,
 * attaches the "a" as the single argument, still returns a node whose
 * span covers the whole text, and consumes every token of the stream.
 */
TEST_F(TestReadExprCall, NewlineWhitespaceInsideArgsIsSkipped) {
  parser_t *parser = make_parser("(\na\n)");
  node_t *node = read_expr_call(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_CALL);
  const node_t *arg0 = node_get_child(node, EXPR_CALL_ARG0);
  ASSERT_NE(arg0, nullptr);
  EXPECT_EQ(node_get_type(arg0), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(arg0), "a"));
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the newline whitespace must be crossed and the whole input "
         "consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the no-match on a non-"(" SYMBOL: on "]" the rule returns
 * NULL, the cursor stays at slot 0, and nothing is reported — the rule
 * must not claim tokens belonging to an enclosing construct.
 */
TEST_F(TestReadExprCall, NoMatchOnClosingBracketKeepsCursor) {
  parser_t *parser = make_parser("]");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_SYMBOL)
      << "precondition: \"]\" must lex as a SYMBOL token";
  EXPECT_EQ(read_expr_call(_allocator, parser), nullptr)
      << "only \"(\" may open the call rule";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "a no-match must not move the cursor";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a no-match is not an error and must not report";
  delete_parser(&parser);
}

/**
 * Verifies the no-match on a NUMERIC at the cursor: on "1234" the rule
 * returns NULL with the cursor unmoved and no diagnostics — a literal
 * is a sibling disjunct in the value layer, never a call opener.
 */
TEST_F(TestReadExprCall, NoMatchOnNumericKeepsCursor) {
  parser_t *parser = make_parser("1234");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  EXPECT_EQ(read_expr_call(_allocator, parser), nullptr);
  EXPECT_EQ(parser_get_position(parser), 0u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the no-match at an exhausted stream: with the cursor clamped
 * to the token count (peek(0) NULL), the rule returns NULL without
 * crashing and the cursor stays at the clamped position.
 */
TEST_F(TestReadExprCall, NoMatchAtEndOfStreamKeepsCursor) {
  parser_t *parser = make_parser("(a)");
  parser_next(parser, SIZE_MAX); // Clamp the cursor to the token count.
  const size_t clamped = parser_get_position(parser);
  EXPECT_EQ(parser_peek(parser, 0), nullptr)
      << "precondition: the stream must be exhausted";
  EXPECT_EQ(read_expr_call(_allocator, parser), nullptr)
      << "an exhausted stream must not match";
  EXPECT_EQ(parser_get_position(parser), clamped);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies error recovery A with zero arguments gathered: on "(" the
 * "(" is consumed but the end of stream yields no argument, so the rule
 * reports exactly one "missing ')'" diagnostic spanning the "(", keeps
 * the returned node with only the host hole (children size 1, no
 * argument slots), rewinds the cursor to just after the "(" (position
 * 1 — the consumed "(" still guarantees progress), and still returns
 * the node.
 */
TEST_F(TestReadExprCall, MissingCloserOnEmptyArgsReportsMissingParen) {
  parser_t *parser = make_parser("(");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "\"(\" must lex to a single SYMBOL";
  node_t *node = read_expr_call(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the call node must be returned despite the "
         "missing argument";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_CALL);
  EXPECT_EQ(node_get_child(node, EXPR_CALL_HOST), nullptr);
  EXPECT_EQ(node_get_child(node, EXPR_CALL_ARG0), nullptr)
      << "no argument was gathered, so no argument slot may exist";
  EXPECT_EQ(vec_get_size(node_get_children(node)), 1u)
      << "the node must hold only the host hole";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the missing-argument diagnostic must be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing ')'");
  EXPECT_TRUE(location_is(err_get_location(err), "("))
      << "the diagnostic's span must cover the \"(\"";
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the cursor rewinds to just after the \"(\" so the consumed "
         "token still guarantees progress";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies error recovery A after the separator: on "(a," the "a" is
 * gathered and the "," consumed, but no argument follows, so the rule
 * reports exactly one "missing ')'" diagnostic, keeps the earlier "a"
 * attached in slot EXPR_CALL_ARG0, rewinds the cursor to just before
 * the failed argument (position 3, the end of the 3-token stream), and
 * still returns the node.
 */
TEST_F(TestReadExprCall, MissingArgAfterCommaKeepsEarlierArgs) {
  parser_t *parser = make_parser("(a,");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"(a,\" must lex to SYMBOL, IDENTIFIER, SYMBOL";
  node_t *node = read_expr_call(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the call node must be returned despite the "
         "missing trailing argument";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_CALL);
  const node_t *arg0 = node_get_child(node, EXPR_CALL_ARG0);
  ASSERT_NE(arg0, nullptr) << "the argument gathered before the failure "
                              "must stay attached";
  EXPECT_EQ(node_get_type(arg0), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(arg0), "a"));
  EXPECT_EQ(node_get_child(node, EXPR_CALL_ARG0 + 1), nullptr)
      << "the failed argument must not leave a slot behind";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the missing-argument diagnostic must be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing ')'");
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "the cursor rewinds to just before the failed argument — the "
         "end of this stream";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies error recovery B (separator missing): on "(a b)" the "a" is
 * gathered but the next lookahead is neither ")" nor ",", so the rule
 * reports exactly one "missing ','" diagnostic, keeps the "a" attached
 * in slot EXPR_CALL_ARG0, and rewinds the cursor to just after that
 * argument (position 2): the whitespace the rule had skipped is handed
 * back to the caller (peek(0) is the WHITESPACE) and the "b" is left
 * untouched at slot 1 for the enclosing construct.
 */
TEST_F(TestReadExprCall, MissingSeparatorRewindsAfterArgument) {
  parser_t *parser = make_parser("(a b)");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 5u)
      << "\"(a b)\" must lex to SYMBOL, IDENTIFIER, WHITESPACE, "
         "IDENTIFIER, SYMBOL";
  node_t *node = read_expr_call(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the call node must be returned despite the "
         "missing separator";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_CALL);
  const node_t *arg0 = node_get_child(node, EXPR_CALL_ARG0);
  ASSERT_NE(arg0, nullptr) << "the parsed argument must stay attached";
  EXPECT_EQ(node_get_type(arg0), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(arg0), "a"));
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the missing-separator diagnostic must be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing ','");
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the cursor must rewind to just after the argument: the skipped "
         "whitespace is handed back to the caller";
  const token_t *rewound = parser_peek(parser, 0);
  ASSERT_NE(rewound, nullptr);
  EXPECT_EQ(token_get_type(rewound), TOKEN_TYPE_WHITESPACE)
      << "peek(0) must be the WHITESPACE the rule had skipped";
  const token_t *offending = parser_peek(parser, 1);
  ASSERT_NE(offending, nullptr);
  EXPECT_EQ(token_get_type(offending), TOKEN_TYPE_IDENTIFIER)
      << "the \"b\" must be left untouched at slot 1";
  EXPECT_TRUE(location_is(token_get_location(offending), "b"));
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the aborted entry short-circuit: after a rejected push sets
 * the abort flag, read_expr_call on "(" (an arm that would otherwise
 * take the missing-argument recovery) returns NULL — not the
 * error-recovery node — without consuming any token and without
 * reporting "missing ')'": the entry probe must bail out before the
 * argument branch is ever reached.
 */
TEST_F(TestReadExprCall, AbortedEntryShortCircuitsWithoutDiagnostic) {
  parser_t *parser = make_parser("(");
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_FALSE(parser_push_stack(parser, loc)) // depth 0: 0 + 1 >= 1
      << "the first push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_expr_call(_allocator, parser), nullptr)
      << "an aborted parser must short-circuit at the call entry, even "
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
         "\"missing ')'\" was reported";
  delete_parser(&parser);
}

/**
 * Verifies the mid-descent depth abort: each nested call inside an
 * argument adds guarded read-call edges to the descent tree, so
 * "(f(f(1)))"'s measured minimal budget must exceed "(f(1))"'s (call
 * nesting hangs real depth). One unit below the measured budget the
 * guard rejects the deepest push inside the inner call and the abort
 * must unwind completely: read_expr_call returns NULL, the parser ends
 * aborted, and the ONLY diagnostic is the depth guard's own — in
 * particular no "missing ')'" may follow the abort (the READ_NODE_KEEP
 * edge returns from the rule before the recovery branch can report).
 * The counting allocator's TearDown oracle then proves the half-built
 * call node (and every argument subtree) leaks nothing.
 */
TEST_F(TestReadExprCall, NestingHangsDepthAndAbortsSilentlyLeakFree) {
  const size_t minimal_plain = minimal_call_depth("(f(1))");
  ASSERT_NE(minimal_plain, 0u) << "\"(f(1))\" must parse at some budget";
  const size_t minimal_nested = minimal_call_depth("(f(f(1)))");
  ASSERT_NE(minimal_nested, 0u) << "\"(f(f(1)))\" must parse at some budget";
  EXPECT_GT(minimal_nested, minimal_plain)
      << "every nested call must add guarded read-call edges: nested "
         "calls must cost more depth than a single one";
  parser_t *parser = make_parser("(f(f(1)))");
  parser_set_max_depth(parser, minimal_nested - 1u);
  EXPECT_EQ(read_expr_call(_allocator, parser), nullptr)
      << "one unit below the budget the whole chain must bubble as NULL";
  EXPECT_TRUE(parser_is_aborted(parser))
      << "the rejected push must have set the abort flag";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "the abort must stay silent: only the guard's own diagnostic, "
         "no \"missing ')'\" may follow";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               ("expression nesting is too deep (limit is " +
                    std::to_string(minimal_nested - 1u) + ")")
                   .c_str());
  delete_parser(&parser); // Leak oracle runs in TearDown.
}

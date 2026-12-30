// Description: Unit tests for the postfix expression layer
//              (src/parser/expr_postfix.c): read_expr_postfix parses an
//              operand via read_expr_value and then greedily chains
//              postfix arms (addrof ".&", deref ".*", member "." — disjoint
//              lookahead, tried in that order) with a probe-rewind loop — each round
//              remembers the pre-trial cursor, skips whitespace, and on
//              a failed trial rewinds the cursor so only the operand is
//              consumed (pinned: 'a +b' consumes exactly 'a', the space
//              and '+' stay for the caller). A successful member trial
//              extends its span back to the host's begin and attaches
//              the host into slot 0, so the chain root spans the whole
//              expression. Error states bubble up: a member node with a
//              missing field still joins the chain with its diagnostic
//              recorded.
// Create: 2026-12-28
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/expr_addrof.h"
#include "parser/expr_call.h"
#include "parser/expr_deref.h"
#include "parser/expr_group.h"
#include "parser/expr_member.h"
#include "parser/expr_postfix.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"
#include <cstdlib>

#include <gtest/gtest.h>

// The counting allocation hooks mirror the TestReadExprValue fixture:
// every block is tracked so TearDown can assert every parser/node/err
// block was released (delete_node + delete_parser leak oracle). Freeing
// the chain root proves the host attachment transfers ownership.
class TestReadExprPostfix : public ::testing::Test {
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

size_t TestReadExprPostfix::_live_blocks = 0;

/**
 * Verifies a lone operand passes through unchanged: on "abc" (a single
 * IDENTIFIER token) read_expr_postfix returns the identifier node
 * itself — no postfix matched, so the operand is the chain — and the
 * cursor has consumed exactly the abc token (position 1, the end of the
 * one-token stream).
 */
TEST_F(TestReadExprPostfix, BareValueReturnsOperandNode) {
  parser_t *parser = make_parser("abc");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  node_t *node = read_expr_postfix(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "an IDENTIFIER operand must match through read_expr_value";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_IDENTIFIER)
      << "with no postfix the operand itself is the chain root";
  EXPECT_TRUE(location_is(node_get_location(node), "abc"));
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "only the abc token may be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the single member chain on "a.b" (IDENTIFIER, SYMBOL,
 * IDENTIFIER): the root is a NODE_TYPE_EXPR_MEMBER whose slot 0 holds
 * the host identifier "a" and slot 1 the field "b"; the root's span is
 * extended back to the host's begin, so it decodes to the whole "a.b";
 * all three tokens are consumed.
 */
TEST_F(TestReadExprPostfix, MemberChainAttachesHostAndExtendsSpan) {
  parser_t *parser = make_parser("a.b");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"a.b\" must lex to IDENTIFIER, SYMBOL, IDENTIFIER";
  node_t *node = read_expr_postfix(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_MEMBER);
  const node_t *host = node_get_child(node, EXPR_MEMBER_HOST);
  ASSERT_NE(host, nullptr) << "the host must be attached into slot 0";
  EXPECT_EQ(node_get_type(host), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(host), "a"));
  const node_t *field = node_get_child(node, EXPR_MEMBER_FIELD);
  ASSERT_NE(field, nullptr);
  EXPECT_EQ(node_get_type(field), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(field), "b"));
  EXPECT_TRUE(location_is(node_get_location(node), "a.b"))
      << "the root's span must run from a.begin to b.end";
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "the whole operand + member chain must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies whitespace between the host and "." is crossed by the trial
 * loop: on "a .b" (IDENTIFIER, WHITESPACE, SYMBOL, IDENTIFIER) the
 * member trial matches, so the chain root is the member node and its
 * span runs from a.begin to b.end. The span contains the space, so the
 * endpoints are pinned by offset: begin points at 'a' and end at one
 * past 'b' (source + 4).
 */
TEST_F(TestReadExprPostfix, WhitespaceBeforeDotIsCrossedByTrial) {
  parser_t *parser = make_parser("a .b");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 4u)
      << "\"a .b\" must lex to IDENTIFIER, WHITESPACE, SYMBOL, "
         "IDENTIFIER";
  const char *source = parser_get_source(parser);
  ASSERT_NE(source, nullptr);
  node_t *node = read_expr_postfix(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_MEMBER);
  const node_t *host = node_get_child(node, EXPR_MEMBER_HOST);
  ASSERT_NE(host, nullptr);
  EXPECT_TRUE(location_is(node_get_location(host), "a"));
  const node_t *field = node_get_child(node, EXPR_MEMBER_FIELD);
  ASSERT_NE(field, nullptr);
  EXPECT_TRUE(location_is(node_get_location(field), "b"));
  const location_t *span = node_get_location(node);
  ASSERT_NE(span, nullptr);
  EXPECT_EQ(span->begin.offset, source)
      << "the span must begin at the host's 'a'";
  EXPECT_EQ(span->end.offset, source + 4)
      << "the span must end one past the field's 'b'";
  EXPECT_EQ(parser_get_position(parser), 4u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the greedy chain on "a.b.c" (5 tokens): the root is the
 * second member node (field "c"), its slot 0 holds the first member
 * node (field "b"), and that node's slot 0 holds the host identifier
 * "a" — each round attaches the previous chain as the new host. The
 * root's span covers the whole "a.b.c" and the cursor consumes all 5
 * tokens.
 */
TEST_F(TestReadExprPostfix, ChainedMembersNestHostPerRound) {
  parser_t *parser = make_parser("a.b.c");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 5u);
  node_t *node = read_expr_postfix(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_MEMBER)
      << "the root must be the last (outermost) member";
  const node_t *field_c = node_get_child(node, EXPR_MEMBER_FIELD);
  ASSERT_NE(field_c, nullptr);
  EXPECT_TRUE(location_is(node_get_location(field_c), "c"));
  const node_t *first = node_get_child(node, EXPR_MEMBER_HOST);
  ASSERT_NE(first, nullptr)
      << "the first member must nest as the second one's host";
  EXPECT_EQ(node_get_type(first), NODE_TYPE_EXPR_MEMBER);
  const node_t *field_b = node_get_child(first, EXPR_MEMBER_FIELD);
  ASSERT_NE(field_b, nullptr);
  EXPECT_TRUE(location_is(node_get_location(field_b), "b"));
  const node_t *host_a = node_get_child(first, EXPR_MEMBER_HOST);
  ASSERT_NE(host_a, nullptr);
  EXPECT_EQ(node_get_type(host_a), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(host_a), "a"));
  EXPECT_TRUE(location_is(node_get_location(node), "a.b.c"))
      << "the root's span must cover the whole chain";
  EXPECT_EQ(parser_get_position(parser), 5u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the trial-guard rewind, pinned: 'abc + d' consumes exactly
 * 'abc'. After the operand the loop probes across the whitespace, the
 * '+' fails the member trial, and the cursor is rewound to the
 * pre-trial position 1 — peek(0) is the WHITESPACE and peek(1) the '+'
 * SYMBOL, both left for the caller. The chain root is the bare operand.
 */
TEST_F(TestReadExprPostfix, FailedTrialRewindsWhitespaceToCaller) {
  parser_t *parser = make_parser("abc + d");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 5u)
      << "\"abc + d\" must lex to IDENTIFIER, WHITESPACE, SYMBOL, "
         "WHITESPACE, IDENTIFIER";
  node_t *node = read_expr_postfix(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_IDENTIFIER)
      << "the failed member trial must leave the bare operand as root";
  EXPECT_TRUE(location_is(node_get_location(node), "abc"));
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "pinned: 'abc + d' must consume exactly 'abc' — the trial "
         "whitespace is rewound";
  const token_t *whitespace = parser_peek(parser, 0);
  ASSERT_NE(whitespace, nullptr) << "the whitespace must stay unconsumed";
  EXPECT_EQ(token_get_type(whitespace), TOKEN_TYPE_WHITESPACE);
  const token_t *plus = parser_peek(parser, 1);
  ASSERT_NE(plus, nullptr) << "the '+' must stay unconsumed";
  EXPECT_EQ(token_get_type(plus), TOKEN_TYPE_SYMBOL);
  EXPECT_TRUE(location_is(token_get_location(plus), "+"));
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "an unmatched trial is not an error and must not report";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the rewind when the trial runs off the end on trailing
 * whitespace: on "abc " (IDENTIFIER, WHITESPACE) the loop skips the
 * whitespace to the end of the stream, the member trial fails on
 * peek(0) NULL, and the cursor is rewound to position 1 — the root is
 * the identifier and the trailing whitespace is not consumed.
 */
TEST_F(TestReadExprPostfix, TrailingWhitespaceTrialRewindsToOperand) {
  parser_t *parser = make_parser("abc ");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"abc \" must lex to IDENTIFIER, WHITESPACE";
  node_t *node = read_expr_postfix(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(node), "abc"));
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the trailing whitespace must be handed back to the caller";
  const token_t *whitespace = parser_peek(parser, 0);
  ASSERT_NE(whitespace, nullptr);
  EXPECT_EQ(token_get_type(whitespace), TOKEN_TYPE_WHITESPACE);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies a member arm's error state bubbles up through the chain: on
 * "a." (IDENTIFIER, SYMBOL) the member trial consumes the "." but finds
 * no field, so read_expr_postfix still returns the member node (slot 1
 * empty, slot 0 the host "a") with exactly one "missing member name"
 * diagnostic; the root's span covers "a." (extended back to a.begin, so
 * the chain keeps one span) and both tokens are consumed.
 */
TEST_F(TestReadExprPostfix, MemberErrorStateBubblesUpThroughChain) {
  parser_t *parser = make_parser("a.");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"a.\" must lex to IDENTIFIER + SYMBOL";
  node_t *node = read_expr_postfix(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the chain must still be returned";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_MEMBER);
  const node_t *host = node_get_child(node, EXPR_MEMBER_HOST);
  ASSERT_NE(host, nullptr);
  EXPECT_EQ(node_get_type(host), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(host), "a"));
  EXPECT_EQ(node_get_child(node, EXPR_MEMBER_FIELD), nullptr)
      << "the field slot must stay empty";
  EXPECT_TRUE(location_is(node_get_location(node), "a."))
      << "the root's span must cover the host and the consumed '.'";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the member rule's diagnostic must be forwarded";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing member name");
  EXPECT_EQ(parser_get_position(parser), 2u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the value layer's undefined reporting passes through the
 * postfix layer untouched: on "undefined" (a single KEYWORD token) the
 * returned node is the UNDEFINED node, no member matches, exactly one
 * "undefined value outside a var initializer" diagnostic is recorded,
 * and the cursor sits at position 1 (the keyword consumed, no probe
 * movement).
 */
TEST_F(TestReadExprPostfix, UndefinedDiagnosticPassesThroughUntouched) {
  parser_t *parser = make_parser("undefined");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "\"undefined\" must lex to a single KEYWORD token";
  node_t *node = read_expr_postfix(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the value layer's error-recovery node must pass through";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_UNDEFINED)
      << "no postfix matched: the undefined node is the chain root";
  EXPECT_TRUE(location_is(node_get_location(node), "undefined"));
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "only the keyword may be consumed";
  EXPECT_EQ(vec_get_size(node_get_children(node)), 0u);
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "undefined value outside a var initializer");
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the no-match pass-through: on "+" (a single SYMBOL token)
 * read_expr_value matches nothing, so read_expr_postfix returns NULL
 * with the cursor at slot 0 and no diagnostics.
 */
TEST_F(TestReadExprPostfix, NoMatchOnSymbolReturnsNull) {
  parser_t *parser = make_parser("+");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  EXPECT_EQ(read_expr_postfix(_allocator, parser), nullptr)
      << "a value no-match must propagate as a postfix no-match";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "a no-match must not move the cursor";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the value layer's numeric error recovery passes through: on
 * "1.5i32" (NUMERIC + KEYWORD — a float with an integer suffix) the
 * numeric rule consumes both tokens and returns its node with one
 * "float literal with integer suffix" diagnostic; the postfix layer
 * hands that NUMERIC node up unchanged — slot 1 holds the erroneous
 * "i32" NUMERIC_POSTFIX child, the span decodes to "1.5i32", and the
 * position stays at 2.
 */
TEST_F(TestReadExprPostfix, NumericErrorRecoveryPassesThrough) {
  parser_t *parser = make_parser("1.5i32");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"1.5i32\" must lex to NUMERIC + KEYWORD";
  node_t *node = read_expr_postfix(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the numeric error-recovery node must pass through";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_LITERAL_NUMERIC);
  EXPECT_TRUE(location_is(node_get_location(node), "1.5i32"))
      << "the forwarded node's span must cover both tokens";
  const node_t *postfix = node_get_child(node, 1);
  ASSERT_NE(postfix, nullptr)
      << "slot 1 must hold the erroneous numeric postfix child";
  EXPECT_EQ(node_get_type(postfix), NODE_TYPE_LITERAL_NUMERIC_POSTFIX);
  EXPECT_TRUE(location_is(node_get_location(postfix), "i32"));
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "both tokens must stay consumed after the pass-through";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "float literal with integer suffix");
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the aborted entry short-circuit of the postfix chain: after
 * a rejected push sets the abort flag, read_expr_postfix on "a." (a
 * dangling member arm that would otherwise report "missing member
 * name") returns NULL without consuming any token and without adding
 * any diagnostic — the entry probe must bail out before read_expr_value
 * or the member arm ever run, so no secondary diagnostic can bubble.
 */
TEST_F(TestReadExprPostfix, AbortedEntryShortCircuitsChainSilently) {
  parser_t *parser = make_parser("a.");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"a.\" must lex to IDENTIFIER + SYMBOL";
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_FALSE(parser_push_stack(parser, loc)) // depth 0: 0 + 1 >= 1
      << "the first push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_expr_postfix(_allocator, parser), nullptr)
      << "an aborted parser must short-circuit at the postfix entry, even "
         "though 'a.' would otherwise take the member error branch";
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
         "\"missing member name\" was reported";
  delete_parser(&parser);
}

/**
 * Verifies the addrof chain on "a.&" (IDENTIFIER, SYMBOL, SYMBOL): the
 * addrof trial matches the ".&" marker, so the chain root is a
 * NODE_TYPE_EXPR_ADDROF whose slot 0 (EXPR_ADDROF_HOST) holds the host
 * identifier "a"; the root's span is extended back to the host's begin,
 * so it decodes to the whole "a.&"; all three tokens are consumed and
 * nothing is reported.
 */
TEST_F(TestReadExprPostfix, AddrofChainAttachesHostAndExtendsSpan) {
  parser_t *parser = make_parser("a.&");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"a.&\" must lex to IDENTIFIER, SYMBOL, SYMBOL";
  node_t *node = read_expr_postfix(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_ADDROF)
      << "the addrof trial must win on the \".&\" lookahead";
  const node_t *host = node_get_child(node, EXPR_ADDROF_HOST);
  ASSERT_NE(host, nullptr) << "the host must be attached into slot 0";
  EXPECT_EQ(node_get_type(host), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(host), "a"));
  EXPECT_EQ(vec_get_size(node_get_children(node)), 1u)
      << "the addrof node has exactly the one host slot";
  EXPECT_TRUE(location_is(node_get_location(node), "a.&"))
      << "the root's span must run from a.begin to the '&' end";
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "the operand plus the two marker tokens must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the deref chain on "a.*" (IDENTIFIER, SYMBOL, SYMBOL): the
 * deref trial matches the ".*" marker, so the chain root is a
 * NODE_TYPE_EXPR_DEREF whose slot 0 (EXPR_DEREF_HOST) holds the host
 * identifier "a"; the root's span is extended back to the host's begin,
 * so it decodes to the whole "a.*"; all three tokens are consumed and
 * nothing is reported.
 */
TEST_F(TestReadExprPostfix, DerefChainAttachesHostAndExtendsSpan) {
  parser_t *parser = make_parser("a.*");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"a.*\" must lex to IDENTIFIER, SYMBOL, SYMBOL";
  node_t *node = read_expr_postfix(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_DEREF)
      << "the deref trial must win on the \".*\" lookahead";
  const node_t *host = node_get_child(node, EXPR_DEREF_HOST);
  ASSERT_NE(host, nullptr) << "the host must be attached into slot 0";
  EXPECT_EQ(node_get_type(host), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(host), "a"));
  EXPECT_TRUE(location_is(node_get_location(node), "a.*"))
      << "the root's span must run from a.begin to the '*' end";
  EXPECT_EQ(parser_get_position(parser), 3u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the mixed chain "a.b.*" (5 tokens): the member round builds
 * the member node over host "a" (field "b"), then the deref round
 * nests that whole member node as its host — the root is a
 * NODE_TYPE_EXPR_DEREF whose EXPR_DEREF_HOST is NODE_TYPE_EXPR_MEMBER
 * with field "b" and inner host "a". The root's span covers the whole
 * "a.b.*" and the cursor consumes all 5 tokens.
 */
TEST_F(TestReadExprPostfix, DerefChainsOnMemberHost) {
  parser_t *parser = make_parser("a.b.*");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 5u)
      << "\"a.b.*\" must lex to IDENTIFIER, SYMBOL, IDENTIFIER, SYMBOL, "
         "SYMBOL";
  node_t *node = read_expr_postfix(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_DEREF)
      << "the outermost arm is the deref marker";
  const node_t *member = node_get_child(node, EXPR_DEREF_HOST);
  ASSERT_NE(member, nullptr)
      << "the member node must nest as the deref host";
  EXPECT_EQ(node_get_type(member), NODE_TYPE_EXPR_MEMBER);
  const node_t *field_b = node_get_child(member, EXPR_MEMBER_FIELD);
  ASSERT_NE(field_b, nullptr);
  EXPECT_TRUE(location_is(node_get_location(field_b), "b"));
  const node_t *host_a = node_get_child(member, EXPR_MEMBER_HOST);
  ASSERT_NE(host_a, nullptr);
  EXPECT_EQ(node_get_type(host_a), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(host_a), "a"));
  EXPECT_TRUE(location_is(node_get_location(node), "a.b.*"))
      << "the root's span must cover the whole mixed chain";
  EXPECT_EQ(parser_get_position(parser), 5u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the mixed chain "a.*.b" (5 tokens): the deref round builds
 * the deref node over host "a", then the member round nests that deref
 * node as ITS host — the root is a NODE_TYPE_EXPR_MEMBER whose field is
 * "b" and whose EXPR_MEMBER_HOST is a NODE_TYPE_EXPR_DEREF holding the
 * identifier "a". The root's span covers the whole "a.*.b" and the
 * cursor consumes all 5 tokens.
 */
TEST_F(TestReadExprPostfix, MemberChainsOnDerefHost) {
  parser_t *parser = make_parser("a.*.b");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 5u);
  node_t *node = read_expr_postfix(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_MEMBER)
      << "the outermost arm is the member access";
  const node_t *field_b = node_get_child(node, EXPR_MEMBER_FIELD);
  ASSERT_NE(field_b, nullptr);
  EXPECT_TRUE(location_is(node_get_location(field_b), "b"));
  const node_t *deref = node_get_child(node, EXPR_MEMBER_HOST);
  ASSERT_NE(deref, nullptr)
      << "the deref node must nest as the member host";
  EXPECT_EQ(node_get_type(deref), NODE_TYPE_EXPR_DEREF);
  const node_t *host_a = node_get_child(deref, EXPR_DEREF_HOST);
  ASSERT_NE(host_a, nullptr);
  EXPECT_EQ(node_get_type(host_a), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(host_a), "a"));
  EXPECT_TRUE(location_is(node_get_location(node), "a.*.b"))
      << "the root's span must cover the whole mixed chain";
  EXPECT_EQ(parser_get_position(parser), 5u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the honest behavior of "a.&&" (IDENTIFIER, SYMBOL, and "&&"
 * as ONE symbol token): the addrof trial fails — peek(1) decodes to
 * "&&", not "&" — and the deref trial fails too, so the member trial
 * takes the "." and reports "missing member name" ("&&" is not a valid
 * field), still returning the member node: the chain root is the error
 * NODE_TYPE_EXPR_MEMBER with host "a", an empty field slot, exactly one
 * "missing member name" diagnostic, a span covering "a.", and the
 * cursor rewound to just after the "." (position 2 of the 3-token
 * stream; the "&&" is left untouched for the caller).
 */
TEST_F(TestReadExprPostfix, DoubleAmpersandFallsToMemberError) {
  parser_t *parser = make_parser("a.&&");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"a.&&\" must lex to IDENTIFIER, SYMBOL('.'), SYMBOL(\"&&\")";
  const token_t *amp_amp = parser_peek(parser, 2);
  ASSERT_NE(amp_amp, nullptr);
  EXPECT_TRUE(location_is(token_get_location(amp_amp), "&&"))
      << "precondition: \"&&\" must lex as ONE token, so \".&\" cannot "
         "match inside it";
  node_t *node = read_expr_postfix(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the member node must still join the chain";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_MEMBER)
      << "with both marker trials failing, the member arm wins the '.'";
  const node_t *host = node_get_child(node, EXPR_MEMBER_HOST);
  ASSERT_NE(host, nullptr);
  EXPECT_TRUE(location_is(node_get_location(host), "a"));
  EXPECT_EQ(node_get_child(node, EXPR_MEMBER_FIELD), nullptr)
      << "\"&&\" is not a valid field: the slot must stay empty";
  EXPECT_TRUE(location_is(node_get_location(node), "a."))
      << "the root's span covers the host plus the consumed '.' only";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the member rule's diagnostic must be recorded";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing member name");
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the error branch rewinds to just after the '.': the \"&&\" is "
         "left for the caller";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the honest behavior of "a . &" (IDENTIFIER, WHITESPACE,
 * SYMBOL('.'), WHITESPACE, SYMBOL('&')) — the marker tokens are NOT
 * adjacent: the trial loop's whitespace skip lands the cursor on the
 * ".", but peek(1) is the WHITESPACE, so the addrof and deref trials
 * fail (they only peek adjacent tokens), and the member trial takes
 * the "." (skipping whitespace internally), then rejects "&" as a
 * field: the chain root is the error NODE_TYPE_EXPR_MEMBER with host
 * "a", one "missing member name" diagnostic, and the cursor rewound to
 * just after the "." (position 3: the skipped whitespace is handed back
 * to the caller, the "&" stays untouched at slot 1).
 */
TEST_F(TestReadExprPostfix, WhitespaceSplitMarkerFallsToMemberError) {
  parser_t *parser = make_parser("a . &");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 5u)
      << "\"a . &\" must lex to IDENTIFIER, WHITESPACE, SYMBOL, "
         "WHITESPACE, SYMBOL";
  const char *source = parser_get_source(parser);
  ASSERT_NE(source, nullptr);
  node_t *node = read_expr_postfix(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the member node must still join the chain";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_MEMBER)
      << "the whitespace blocks the marker trials, so the member arm "
         "wins the '.'";
  const node_t *host = node_get_child(node, EXPR_MEMBER_HOST);
  ASSERT_NE(host, nullptr);
  EXPECT_TRUE(location_is(node_get_location(host), "a"));
  EXPECT_EQ(node_get_child(node, EXPR_MEMBER_FIELD), nullptr)
      << "'&' is not a valid field: the slot must stay empty";
  const location_t *span = node_get_location(node);
  ASSERT_NE(span, nullptr);
  EXPECT_EQ(span->begin.offset, source)
      << "the span must begin at the operand's 'a' (pinned by offset: "
         "the span text contains the interior whitespace)";
  EXPECT_EQ(span->end.offset, source + 3)
      << "the span must end one past the '.' — the '&' and the "
         "whitespace before it are not covered";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing member name");
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "the member error branch rewinds to just after the '.': the "
         "whitespace is handed back and the '&' stays at peek(1)";
  const token_t *rewound = parser_peek(parser, 0);
  ASSERT_NE(rewound, nullptr);
  EXPECT_EQ(token_get_type(rewound), TOKEN_TYPE_WHITESPACE);
  const token_t *amp = parser_peek(parser, 1);
  ASSERT_NE(amp, nullptr);
  EXPECT_EQ(token_get_type(amp), TOKEN_TYPE_SYMBOL);
  EXPECT_TRUE(location_is(token_get_location(amp), "&"));
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the call arm on "f(a)" (IDENTIFIER, SYMBOL, IDENTIFIER,
 * SYMBOL): the call trial matches the "(" after the operand, so the
 * chain root is a NODE_TYPE_EXPR_CALL whose EXPR_CALL_HOST (slot 0)
 * holds the identifier "f" (attached by this postfix loop, not by the
 * call rule) and whose EXPR_CALL_ARG0 (slot 1) holds the argument "a";
 * the root's span is extended back to the host's begin, so it decodes
 * to the whole "f(a)"; all four tokens are consumed with no
 * diagnostics.
 */
TEST_F(TestReadExprPostfix, CallTrialAttachesHostAndConsumesArgs) {
  parser_t *parser = make_parser("f(a)");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 4u)
      << "\"f(a)\" must lex to IDENTIFIER, SYMBOL, IDENTIFIER, SYMBOL";
  node_t *node = read_expr_postfix(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_CALL)
      << "the call trial must win on the '(' lookahead";
  const node_t *host = node_get_child(node, EXPR_CALL_HOST);
  ASSERT_NE(host, nullptr) << "the postfix loop must attach the callee";
  EXPECT_EQ(node_get_type(host), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(host), "f"));
  const node_t *arg0 = node_get_child(node, EXPR_CALL_ARG0);
  ASSERT_NE(arg0, nullptr);
  EXPECT_EQ(node_get_type(arg0), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(arg0), "a"));
  EXPECT_TRUE(location_is(node_get_location(node), "f(a)"))
      << "the root's span must run from f.begin to the ')' end";
  EXPECT_EQ(parser_get_position(parser), 4u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the mixed chain "a.b(c)" (IDENTIFIER, SYMBOL, IDENTIFIER,
 * SYMBOL, IDENTIFIER, SYMBOL): the member round builds the member node
 * over host "a" (field "b"), then the call round nests that whole
 * member node as ITS host — the root is a NODE_TYPE_EXPR_CALL whose
 * EXPR_CALL_HOST is NODE_TYPE_EXPR_MEMBER and whose argument is "c".
 * The root's span covers the whole "a.b(c)" and the cursor consumes
 * all six tokens.
 */
TEST_F(TestReadExprPostfix, CallChainsOnMemberHost) {
  parser_t *parser = make_parser("a.b(c)");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 6u)
      << "\"a.b(c)\" must lex to IDENTIFIER, SYMBOL, IDENTIFIER, "
         "SYMBOL, IDENTIFIER, SYMBOL";
  node_t *node = read_expr_postfix(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_CALL)
      << "the outermost arm is the call";
  const node_t *member = node_get_child(node, EXPR_CALL_HOST);
  ASSERT_NE(member, nullptr)
      << "the member node must nest as the call host";
  EXPECT_EQ(node_get_type(member), NODE_TYPE_EXPR_MEMBER);
  const node_t *field_b = node_get_child(member, EXPR_MEMBER_FIELD);
  ASSERT_NE(field_b, nullptr);
  EXPECT_TRUE(location_is(node_get_location(field_b), "b"));
  const node_t *host_a = node_get_child(member, EXPR_MEMBER_HOST);
  ASSERT_NE(host_a, nullptr);
  EXPECT_EQ(node_get_type(host_a), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(host_a), "a"));
  const node_t *arg0 = node_get_child(node, EXPR_CALL_ARG0);
  ASSERT_NE(arg0, nullptr);
  EXPECT_TRUE(location_is(node_get_location(arg0), "c"));
  EXPECT_TRUE(location_is(node_get_location(node), "a.b(c)"))
      << "the root's span must cover the whole mixed chain";
  EXPECT_EQ(parser_get_position(parser), 6u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies consecutive calls chain per round on "f(a)(b)" (IDENTIFIER,
 * SYMBOL, IDENTIFIER, SYMBOL, SYMBOL, IDENTIFIER, SYMBOL): the first
 * call round builds CALL(f, a), the second nests that whole node as
 * the host of CALL(..., b) — the root is a NODE_TYPE_EXPR_CALL whose
 * EXPR_CALL_HOST is another NODE_TYPE_EXPR_CALL (host "f", argument
 * "a") and whose own argument is "b". The root's span covers the whole
 * "f(a)(b)" and the cursor consumes all seven tokens.
 */
TEST_F(TestReadExprPostfix, ConsecutiveCallsNestPerRound) {
  parser_t *parser = make_parser("f(a)(b)");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 7u)
      << "\"f(a)(b)\" must lex to IDENTIFIER, SYMBOL, IDENTIFIER, "
         "SYMBOL, SYMBOL, IDENTIFIER, SYMBOL";
  node_t *node = read_expr_postfix(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_CALL);
  const node_t *inner = node_get_child(node, EXPR_CALL_HOST);
  ASSERT_NE(inner, nullptr)
      << "the first call must nest as the second one's host";
  EXPECT_EQ(node_get_type(inner), NODE_TYPE_EXPR_CALL);
  const node_t *f = node_get_child(inner, EXPR_CALL_HOST);
  ASSERT_NE(f, nullptr);
  EXPECT_EQ(node_get_type(f), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(f), "f"));
  const node_t *a = node_get_child(inner, EXPR_CALL_ARG0);
  ASSERT_NE(a, nullptr);
  EXPECT_TRUE(location_is(node_get_location(a), "a"));
  EXPECT_TRUE(location_is(node_get_location(inner), "f(a)"))
      << "the inner call's span must cover its own list";
  const node_t *b = node_get_child(node, EXPR_CALL_ARG0);
  ASSERT_NE(b, nullptr);
  EXPECT_TRUE(location_is(node_get_location(b), "b"));
  EXPECT_TRUE(location_is(node_get_location(node), "f(a)(b)"))
      << "the root's span must cover both call rounds";
  EXPECT_EQ(parser_get_position(parser), 7u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies a parenthesized group serves as the callee: on "(f)(a)"
 * (SYMBOL, IDENTIFIER, SYMBOL, SYMBOL, IDENTIFIER, SYMBOL) the value
 * layer parses "(f)" as a NODE_TYPE_EXPR_GROUP (body "f"), and the
 * call round nests that group node as the call host — the root is a
 * NODE_TYPE_EXPR_CALL whose EXPR_CALL_HOST is the group spanning
 * "(f)". The root's span covers the whole "(f)(a)" and all six tokens
 * are consumed.
 */
TEST_F(TestReadExprPostfix, GroupValueServesAsCallHost) {
  parser_t *parser = make_parser("(f)(a)");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 6u)
      << "\"(f)(a)\" must lex to SYMBOL, IDENTIFIER, SYMBOL, SYMBOL, "
         "IDENTIFIER, SYMBOL";
  node_t *node = read_expr_postfix(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_CALL);
  const node_t *group = node_get_child(node, EXPR_CALL_HOST);
  ASSERT_NE(group, nullptr) << "the group must nest as the call host";
  EXPECT_EQ(node_get_type(group), NODE_TYPE_EXPR_GROUP);
  EXPECT_TRUE(location_is(node_get_location(group), "(f)"))
      << "the callee group keeps its own span";
  const node_t *body = node_get_child(group, EXPR_GROUP_BODY);
  ASSERT_NE(body, nullptr);
  EXPECT_EQ(node_get_type(body), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(body), "f"));
  const node_t *arg0 = node_get_child(node, EXPR_CALL_ARG0);
  ASSERT_NE(arg0, nullptr);
  EXPECT_TRUE(location_is(node_get_location(arg0), "a"));
  EXPECT_TRUE(location_is(node_get_location(node), "(f)(a)"));
  EXPECT_EQ(parser_get_position(parser), 6u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the two-argument call "f(a, b)" survives the postfix host
 * backfill — the pin for the EXPR_CALL_ARG0 slot-layout fix: the call
 * rule must place argument i in slot EXPR_CALL_ARG0 + i = 1 + i, so
 * when this loop backfills the host "f" into slot 0 both arguments are
 * still intact ("a" in slot 1, "b" in slot 2). In the regressed layout
 * (EXPR_CALL_ARG0 a bare macro, arguments starting at slot 0) the
 * first argument collided with the host slot and the backfill's
 * node_set_child replace semantics deleted the whole "a" subtree,
 * leaving slot 1 empty — every assertion below fails on that
 * regression.
 */
TEST_F(TestReadExprPostfix, TwoArgCallSurvivesHostBackfill) {
  parser_t *parser = make_parser("f(a, b)");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 7u)
      << "\"f(a, b)\" must lex to IDENTIFIER, SYMBOL, IDENTIFIER, "
         "SYMBOL, WHITESPACE, IDENTIFIER, SYMBOL";
  node_t *node = read_expr_postfix(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_CALL);
  const node_t *host = node_get_child(node, EXPR_CALL_HOST);
  ASSERT_NE(host, nullptr) << "the postfix loop must backfill the host";
  EXPECT_EQ(node_get_type(host), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(host), "f"));
  const node_t *arg0 = node_get_child(node, EXPR_CALL_ARG0);
  ASSERT_NE(arg0, nullptr)
      << "the first argument must survive the host backfill into slot 0 "
         "— it lives in slot 1, above the host";
  EXPECT_EQ(node_get_type(arg0), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(arg0), "a"))
      << "the surviving first argument must be the whole \"a\" subtree";
  const node_t *arg1 = node_get_child(node, EXPR_CALL_ARG0 + 1);
  ASSERT_NE(arg1, nullptr);
  EXPECT_EQ(node_get_type(arg1), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(arg1), "b"));
  EXPECT_TRUE(location_is(node_get_location(node), "f(a, b)"))
      << "the root's span must cover the whole call";
  EXPECT_EQ(parser_get_position(parser), 7u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

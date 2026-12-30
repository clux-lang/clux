// Description: Unit tests for the dereference postfix rule
//              (src/parser/expr_deref.c): read_expr_deref reads only
//              the ".*" marker — two adjacent SYMBOL tokens consumed as
//              one atomic unit — and never the host (slot 0 stays NULL
//              for the upstream postfix loop). A non-matching lookahead
//              is a zero-consume no-match: the rule never skips
//              whitespace between the "." and the "*", the lexer emits
//              "*=" as a single token so ".*=" cannot open the rule,
//              and a lone "." at the end of the stream is the member
//              rule's business.
// Create: 2026-12-29
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/expr_deref.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"
#include <cstdlib>

#include <gtest/gtest.h>

// The counting allocation hooks mirror the TestReadExprMember fixture:
// every block is tracked so TearDown can assert every parser/node/err
// block was released (delete_node + delete_parser leak oracle).
class TestReadExprDeref : public ::testing::Test {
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

size_t TestReadExprDeref::_live_blocks = 0;

/**
 * Verifies the plain match on ".*" (SYMBOL + SYMBOL, adjacent):
 * read_expr_deref returns a NODE_TYPE_EXPR_DEREF node with slot 0
 * (host) left NULL for the upstream postfix loop; the children vector
 * holds exactly the one host hole; the node's span is pinned by offset
 * — begin at the "." start, end at the "*" end — and decodes to ".*"
 * (guards the fixed location-shadowing bug: a garbage begin offset
 * would fail these assertions); exactly the two tokens are consumed
 * (position 0 to 2) and nothing is reported.
 */
TEST_F(TestReadExprDeref, DotStarBuildsDerefNode) {
  parser_t *parser = make_parser(".*");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\".*\" must lex to SYMBOL + SYMBOL";
  const char *source = parser_get_source(parser);
  ASSERT_NE(source, nullptr);
  node_t *node = read_expr_deref(_allocator, parser);
  ASSERT_NE(node, nullptr) << "\".*\" at the cursor must match the rule";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_DEREF);
  EXPECT_EQ(node_get_child(node, EXPR_DEREF_HOST), nullptr)
      << "the host slot must stay NULL: the postfix loop attaches it";
  EXPECT_EQ(vec_get_size(node_get_children(node)), 1u)
      << "only the host hole must exist";
  const location_t *span = node_get_location(node);
  ASSERT_NE(span, nullptr);
  EXPECT_EQ(span->begin.offset, source)
      << "the span must begin at the '.' start (regression: shadowed "
         "location reads must not leak a garbage begin)";
  EXPECT_EQ(span->end.offset, source + 2)
      << "the span must end one past the '*'";
  EXPECT_TRUE(location_is(span, ".*"))
      << "the span must decode to the whole \".*\" marker";
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "a match must consume exactly '.' + '*' (2 tokens)";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the match consumes only the two marker tokens: on ".*b"
 * (SYMBOL, SYMBOL, IDENTIFIER) the rule stops after "." + "*" — the
 * cursor lands on the "b" identifier, which stays untouched for the
 * caller — and the returned node's span covers just ".*".
 */
TEST_F(TestReadExprDeref, DotStarBeforeIdentifierConsumesOnlyMarker) {
  parser_t *parser = make_parser(".*b");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\".*b\" must lex to SYMBOL, SYMBOL, IDENTIFIER";
  node_t *node = read_expr_deref(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_DEREF);
  EXPECT_TRUE(location_is(node_get_location(node), ".*"))
      << "the span must cover only the marker, not the trailing b";
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the contract pins the consumption at exactly 2 tokens";
  const token_t *next = parser_peek(parser, 0);
  ASSERT_NE(next, nullptr);
  EXPECT_EQ(token_get_type(next), TOKEN_TYPE_IDENTIFIER)
      << "peek(0) must be the untouched 'b' identifier";
  EXPECT_TRUE(location_is(token_get_location(next), "b"))
      << "the caller's lookahead must start exactly at the 'b'";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the no-match on a non-"." SYMBOL: on "+" the rule returns
 * NULL, the cursor stays at slot 0, and nothing is reported — a
 * no-match is not an error.
 */
TEST_F(TestReadExprDeref, NoMatchOnNonDotSymbolKeepsCursor) {
  parser_t *parser = make_parser("+");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_SYMBOL)
      << "precondition: \"+\" must lex as a SYMBOL token";
  EXPECT_EQ(read_expr_deref(_allocator, parser), nullptr)
      << "only \".\" may open the deref rule";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "a no-match must not move the cursor";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the no-match on an IDENTIFIER at the cursor: on "b" the rule
 * returns NULL with the cursor unmoved — the deref rule must be
 * entered through its "." prefix only.
 */
TEST_F(TestReadExprDeref, NoMatchOnIdentifierKeepsCursor) {
  parser_t *parser = make_parser("b");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  EXPECT_EQ(read_expr_deref(_allocator, parser), nullptr);
  EXPECT_EQ(parser_get_position(parser), 0u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the NEW honest lexer behavior on ".*=b" after the
 * dot-context split fix: the dispatch loop sees the previous
 * significant token is "." and the source starts with "*=", so it
 * peels only the "*" — the stream is ".", "*", "=", "b" (4 tokens) and
 * peek(1) decodes to "*" exactly. The exact marker test therefore
 * SUCCEEDS: read_expr_deref consumes the "." and the split "*"
 * (position advances to 2, the "=" stays for the caller) and returns
 * a deref node with no diagnostics. (Before the fix the "*=" lexed as
 * one compound token and this rule returned NULL; that reading is no
 * longer reachable by design — "*=" directly after a "." can only be
 * a deref marker plus assignment.)
 */
TEST_F(TestReadExprDeref, StarEqualsAfterDotSplitsAndMatchesMarker) {
  parser_t *parser = make_parser(".*=b");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 4u)
      << "\".*=b\" must lex to SYMBOL('.') + SYMBOL('*') + SYMBOL('=') + "
         "IDENTIFIER after the dot-context split";
  const token_t *star = parser_peek(parser, 1);
  ASSERT_NE(star, nullptr);
  EXPECT_EQ(token_get_type(star), TOKEN_TYPE_SYMBOL);
  EXPECT_TRUE(location_is(token_get_location(star), "*"))
      << "precondition: the split must emit \"*\" as ONE single-char "
         "token";
  node_t *node = read_expr_deref(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "peek(1) is \"*\": the exact \".*\" marker test must match";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_EXPR_DEREF);
  EXPECT_TRUE(location_is(node_get_location(node), ".*"))
      << "the rule node spans its two marker tokens";
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "only the \".*\" marker is consumed: the '=' stays for the "
         "caller";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the no-match on the addrof marker look-alike: on ".&" the
 * first token is "." but peek(1) decodes to "&" — not "*" — so
 * read_expr_deref returns NULL with the cursor unmoved. The two
 * postfix marker rules have disjoint lookahead.
 */
TEST_F(TestReadExprDeref, NoMatchOnAddrofMarkerKeepsCursor) {
  parser_t *parser = make_parser(".&");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\".&\" must lex to SYMBOL + SYMBOL";
  EXPECT_EQ(read_expr_deref(_allocator, parser), nullptr)
      << "the \".&\" marker belongs to the addrof rule, not deref";
  EXPECT_EQ(parser_get_position(parser), 0u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the no-match when whitespace splits the marker: on ". *"
 * (SYMBOL, WHITESPACE, SYMBOL) the lexer emits the WHITESPACE token, so
 * peek(1) is the whitespace, not "*" — read_expr_deref (unlike
 * read_expr_member) must not skip whitespace between the two tokens,
 * and returns NULL with zero consumption and no diagnostics.
 */
TEST_F(TestReadExprDeref, NoMatchWhenWhitespaceSplitsMarkerKeepsCursor) {
  parser_t *parser = make_parser(". *");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\". *\" must lex to SYMBOL, WHITESPACE, SYMBOL";
  const token_t *gap = parser_peek(parser, 1);
  ASSERT_NE(gap, nullptr);
  EXPECT_EQ(token_get_type(gap), TOKEN_TYPE_WHITESPACE)
      << "precondition: whitespace between the marker tokens IS a token";
  EXPECT_EQ(read_expr_deref(_allocator, parser), nullptr)
      << "the rule only ever peeks ADJACENT tokens: the whitespace "
         "blocks the match";
  EXPECT_EQ(parser_get_position(parser), 0u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the no-match at an exhausted stream: with the cursor clamped
 * to the token count (peek(0) NULL), the rule returns NULL without
 * crashing and the cursor stays at the clamped position.
 */
TEST_F(TestReadExprDeref, NoMatchAtEndOfStreamKeepsCursor) {
  parser_t *parser = make_parser("abc");
  parser_next(parser, SIZE_MAX); // Clamp the cursor to the token count.
  const size_t clamped = parser_get_position(parser);
  EXPECT_EQ(parser_peek(parser, 0), nullptr)
      << "precondition: the stream must be exhausted";
  EXPECT_EQ(read_expr_deref(_allocator, parser), nullptr)
      << "an exhausted stream must not match";
  EXPECT_EQ(parser_get_position(parser), clamped);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the no-match on "." as the very last token: peek(0) is the
 * "." SYMBOL but peek(1) is NULL, so the two-token marker cannot be
 * completed and the rule returns NULL with zero consumption — a lone "."
 * at the end of the stream is the member rule's business, not an error
 * here.
 */
TEST_F(TestReadExprDeref, NoMatchOnLoneDotAtEndKeepsCursor) {
  parser_t *parser = make_parser(".");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  EXPECT_NE(parser_peek(parser, 0), nullptr)
      << "precondition: the '.' token is still there";
  EXPECT_EQ(parser_peek(parser, 1), nullptr)
      << "precondition: no second token exists to close the marker";
  EXPECT_EQ(read_expr_deref(_allocator, parser), nullptr)
      << "EOF on peek(1) must be a plain no-match";
  EXPECT_EQ(parser_get_position(parser), 0u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the aborted entry short-circuit: after a rejected push sets
 * the abort flag, read_expr_deref on ".*" (an otherwise perfect match)
 * returns NULL without consuming any token and without any diagnostic
 * of its own — the entry probe must bail out before the marker is ever
 * examined, so nothing may join the depth guard's diagnostic.
 */
TEST_F(TestReadExprDeref, AbortedEntryShortCircuitsWithoutDiagnostic) {
  parser_t *parser = make_parser(".*");
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_FALSE(parser_push_stack(parser, loc)) // depth 0: 0 + 1 >= 1
      << "the first push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_expr_deref(_allocator, parser), nullptr)
      << "an aborted parser must short-circuit at the deref entry, "
         "even though \".*\" would otherwise match";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "the aborted short-circuit must not consume any token";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 1u)
      << "no diagnostic may join the guard's own";
  err_t *err =
      (err_t *)vec_get(const_cast<vec_t *>(parser_get_diags(parser)), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "expression nesting is too deep (limit is 1)")
      << "the sole diagnostic must be the depth one";
  delete_parser(&parser);
}

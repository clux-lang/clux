// Description: Unit tests for the volatile type qualifier rule
//              (src/parser/volatile.c): read_volatile is the mirror
//              sibling of the const rule — it reads the
//              C-subset-alignment qualified type "volatile" type: the
//              "volatile" keyword followed by the qualified type read
//              at the prefix level (like a field's type), so the
//              prefix->postfix->value chain recurses back into the
//              value arms: "volatile volatile i32" nests
//              VOLATILE(VOLATILE(i32)), "volatile *i32" is
//              VOLATILE(POINTER(i32)) and "volatile *[3]i32" (the
//              contract example) is
//              VOLATILE(POINTER(ARRAY(3, i32))). Slot layout under
//              test: VOLATILE_TYPE = 0 (the qualified type
//              expression). Error recovery: a missing type ("volatile"
//              at end of stream, "volatile ," where the comma starts
//              no prefix expression) reports "missing type for
//              'volatile' declaration", rewinds to just after the
//              keyword, and still returns the node (the consumed
//              keyword guarantees progress); the rewinding cursor
//              hands the skipped whitespace back so the offending
//              token stays visible. A depth abort bubbles up as NULL
//              through READ_NODE_KEEP without a mid-state diagnostic,
//              and the partially built volatile node is released
//              (leak oracle). The suite mirrors TestReadConst case by
//              case and asserts the volatile-specific values (keyword,
//              node type, slot and diagnostic text) so a copy-paste
//              regression that kept the const values would fail here.
// Create: 2026-12-31
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/array.h"
#include "parser/expr.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/pointer.h"
#include "parser/token.h"
#include "parser/volatile.h"
#include <cstdlib>
#include <string>

#include <gtest/gtest.h>

// The counting allocation hooks mirror the TestReadConst fixture:
// every block is tracked so TearDown can assert every parser/node/err
// block was released (delete_node + delete_parser leak oracle).
class TestReadVolatile : public ::testing::Test {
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

  // Finds the minimal max_depth at which read_volatile parses @p src
  // into a node (non-NULL on a non-aborted parser), scanning budgets
  // upward. Every scan iteration releases its parser and node, so
  // against the counting allocator this helper doubles as a leak probe
  // for every rejected budget below the minimum.
  size_t minimal_volatile_depth(const char *src) {
    for (size_t depth = 1; depth <= 128u; depth++) {
      parser_t *parser = create_parser(_allocator, "test.clx", src);
      parser_set_max_depth(parser, depth);
      node_t *node = read_volatile(_allocator, parser);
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

size_t TestReadVolatile::_live_blocks = 0;

/**
 * Verifies the canonical qualified type — and the rule's reachability
 * (the "volatile" keyword must be registered in the lexer's keyword
 * table; a rule over an unregistered keyword would never match): on
 * "volatile i32" (KEYWORD, WHITESPACE, KEYWORD) read_volatile returns
 * a NODE_TYPE_VOLATILE node whose VOLATILE_TYPE slot (0) holds the
 * identifier "i32", whose children vector holds exactly that one slot,
 * whose span covers the whole "volatile i32" (from the keyword to the
 * type's end), with every token consumed and nothing reported.
 */
TEST_F(TestReadVolatile, CanonicalVolatileBuildsTypeSlot) {
  parser_t *parser = make_parser("volatile i32");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"volatile i32\" must lex to KEYWORD, WHITESPACE, KEYWORD";
  node_t *node = read_volatile(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the 'volatile' keyword at the cursor must match the volatile "
         "rule (a missing keyword registration would make this "
         "unreachable)";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_VOLATILE);
  const node_t *type = node_get_child(node, VOLATILE_TYPE);
  ASSERT_NE(type, nullptr) << "the qualified type must be attached in slot 0";
  EXPECT_EQ(node_get_type(type), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(type), "i32"));
  EXPECT_EQ(vec_get_size(node_get_children(node)), 1u)
      << "the volatile node must hold exactly the type slot";
  EXPECT_TRUE(location_is(node_get_location(node), "volatile i32"))
      << "the span must run from the keyword to the type's end";
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "the keyword, the skipped whitespace, and the type must be "
         "consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the self-nesting qualifier chain through the value arm: on
 * "volatile volatile i32" the outer rule consumes the first keyword
 * and then the type read (read_expr_prefix -> postfix -> value)
 * reaches the volatile arm again for the second keyword, so the
 * VOLATILE_TYPE slot holds a whole NODE_TYPE_VOLATILE node whose own
 * VOLATILE_TYPE slot holds the identifier "i32" —
 * VOLATILE(VOLATILE(i32)) — and the outer span covers the whole
 * five-token input with no diagnostics.
 */
TEST_F(TestReadVolatile, NestedVolatileQualifiesVolatileThroughValueArm) {
  parser_t *parser = make_parser("volatile volatile i32");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 5u)
      << "\"volatile volatile i32\" must lex to KEYWORD, WHITESPACE, "
         "KEYWORD, WHITESPACE, KEYWORD";
  node_t *node = read_volatile(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the outer keyword must parse and the type read must claim "
         "the inner keyword via the value layer";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_VOLATILE);
  const node_t *inner = node_get_child(node, VOLATILE_TYPE);
  ASSERT_NE(inner, nullptr) << "the qualified type must be attached";
  EXPECT_EQ(node_get_type(inner), NODE_TYPE_VOLATILE)
      << "the qualified type read must reach the volatile rule again";
  EXPECT_TRUE(location_is(node_get_location(inner), "volatile i32"))
      << "the inner qualifier must span its own keyword and type";
  const node_t *inner_type = node_get_child(inner, VOLATILE_TYPE);
  ASSERT_NE(inner_type, nullptr) << "the inner type must be attached";
  EXPECT_EQ(node_get_type(inner_type), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(inner_type), "i32"));
  EXPECT_TRUE(location_is(node_get_location(node), "volatile volatile i32"))
      << "the outer span must run from the outer keyword to the inner "
         "type's end";
  EXPECT_EQ(parser_get_position(parser), 5u)
      << "the whole nested qualifier chain must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the volatile-qualified pointer (the contract example): on
 * "volatile *i32" the type read reaches the pointer arm through the
 * value layer, so the VOLATILE_TYPE slot holds a whole
 * NODE_TYPE_POINTER node spanning "*i32" with its own pointee "i32"
 * in POINTER_TYPE — VOLATILE(POINTER(i32)) — and the outer span
 * covers the whole four-token input with no diagnostics.
 */
TEST_F(TestReadVolatile, VolatileQualifiesPointerType) {
  parser_t *parser = make_parser("volatile *i32");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 4u)
      << "\"volatile *i32\" must lex to KEYWORD, WHITESPACE, SYMBOL, "
         "KEYWORD";
  node_t *node = read_volatile(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_VOLATILE);
  const node_t *pointer = node_get_child(node, VOLATILE_TYPE);
  ASSERT_NE(pointer, nullptr)
      << "the pointer type must be attached in slot 0";
  EXPECT_EQ(node_get_type(pointer), NODE_TYPE_POINTER)
      << "the starred qualified type must parse as a pointer, not a "
         "value leftover";
  const node_t *pointee = node_get_child(pointer, POINTER_TYPE);
  ASSERT_NE(pointee, nullptr);
  EXPECT_EQ(node_get_type(pointee), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(pointee), "i32"));
  EXPECT_TRUE(location_is(node_get_location(pointer), "*i32"))
      << "the inner pointer must span its own '*' and pointee";
  EXPECT_TRUE(location_is(node_get_location(node), "volatile *i32"))
      << "the span must run from the keyword to the pointer type's end";
  EXPECT_EQ(parser_get_position(parser), 4u)
      << "the whole volatile-qualified pointer must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the deepest qualifier chain of the contract: on
 * "volatile *[3]i32" the qualified type read reaches the pointer arm
 * and the pointer's own pointee read reaches the array arm, so the
 * tree is VOLATILE(POINTER(ARRAY(3, i32))): the VOLATILE_TYPE slot
 * holds a NODE_TYPE_POINTER spanning "*[3]i32" whose POINTER_TYPE
 * holds a NODE_TYPE_ARRAY with the length "3" (ARRAY_LEN) and the
 * element type "i32" (ARRAY_TYPE) — every value arm composes under
 * the qualifier — and the outer span covers the whole seven-token
 * input with no diagnostics.
 */
TEST_F(TestReadVolatile, VolatileQualifiesArrayToPointerChain) {
  parser_t *parser = make_parser("volatile *[3]i32");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 7u)
      << "\"volatile *[3]i32\" must lex to KEYWORD, WHITESPACE, "
         "SYMBOL, SYMBOL, NUMERIC, SYMBOL, KEYWORD";
  node_t *node = read_volatile(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_VOLATILE);
  const node_t *pointer = node_get_child(node, VOLATILE_TYPE);
  ASSERT_NE(pointer, nullptr);
  EXPECT_EQ(node_get_type(pointer), NODE_TYPE_POINTER)
      << "the starred pointee must parse as a pointer under the "
         "qualifier";
  const node_t *array = node_get_child(pointer, POINTER_TYPE);
  ASSERT_NE(array, nullptr);
  EXPECT_EQ(node_get_type(array), NODE_TYPE_ARRAY)
      << "the bracketed pointee must parse as an array, not a value "
         "leftover";
  const node_t *len = node_get_child(array, ARRAY_LEN);
  ASSERT_NE(len, nullptr);
  EXPECT_TRUE(location_is(node_get_location(len), "3"));
  const node_t *elem = node_get_child(array, ARRAY_TYPE);
  ASSERT_NE(elem, nullptr);
  EXPECT_EQ(node_get_type(elem), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(elem), "i32"));
  EXPECT_TRUE(location_is(node_get_location(array), "[3]i32"));
  EXPECT_TRUE(location_is(node_get_location(pointer), "*[3]i32"));
  EXPECT_TRUE(location_is(node_get_location(node), "volatile *[3]i32"))
      << "the span must run from the keyword to the array type's end";
  EXPECT_EQ(parser_get_position(parser), 7u)
      << "the whole qualifier chain must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies whitespace between the keyword and the type is skipped: on
 * "volatile\ni32" (KEYWORD, WHITESPACE, KEYWORD) the rule skips the
 * newline whitespace before the type read, the tree matches the
 * canonical "volatile i32" (type "i32" in slot 0), the span covers
 * the whole whitespace-bearing "volatile\ni32", and every token of
 * the stream is consumed with no diagnostics.
 */
TEST_F(TestReadVolatile, WhitespaceBeforeTypeIsSkipped) {
  parser_t *parser = make_parser("volatile\ni32");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"volatile\\ni32\" must lex to KEYWORD, WHITESPACE, KEYWORD";
  node_t *node = read_volatile(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_VOLATILE);
  const node_t *type = node_get_child(node, VOLATILE_TYPE);
  ASSERT_NE(type, nullptr);
  EXPECT_EQ(node_get_type(type), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(type), "i32"));
  EXPECT_TRUE(location_is(node_get_location(node), "volatile\ni32"))
      << "the span must cover the whole whitespace-bearing qualified "
         "type";
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "the keyword and the skipped newline before the type are "
         "consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the no-match on the sibling qualifier keyword: on
 * "const i32" (a "const" KEYWORD lookahead) read_volatile returns
 * NULL, the cursor stays at slot 0, and nothing is reported — the
 * entry check must discriminate by keyword and never claim its mirror
 * rule's token.
 */
TEST_F(TestReadVolatile, NoMatchOnConstKeywordKeepsCursor) {
  parser_t *parser = make_parser("const i32");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_KEYWORD);
  EXPECT_TRUE(location_is(token_get_location(token), "const"))
      << "precondition: the lookahead is the sibling keyword";
  EXPECT_EQ(read_volatile(_allocator, parser), nullptr)
      << "only the \"volatile\" keyword may open the volatile rule";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "a no-match must not move the cursor";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a no-match is not an error and must not report";
  delete_parser(&parser);
}

/**
 * Verifies the no-match at an exhausted stream: with the cursor
 * clamped to the token count (peek(0) NULL), read_volatile returns
 * NULL without crashing and the cursor stays at the clamped position
 * — the entry check must refuse before any peek is dereferenced.
 */
TEST_F(TestReadVolatile, NoMatchAtEndOfStreamKeepsCursor) {
  parser_t *parser = make_parser("volatile i32");
  parser_next(parser, SIZE_MAX); // Clamp the cursor to the token count.
  const size_t clamped = parser_get_position(parser);
  EXPECT_EQ(parser_peek(parser, 0), nullptr)
      << "precondition: the stream must be exhausted";
  EXPECT_EQ(read_volatile(_allocator, parser), nullptr)
      << "an exhausted stream must not match";
  EXPECT_EQ(parser_get_position(parser), clamped);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the error recovery at the end of stream: on "volatile" the
 * keyword is consumed but the type read yields nothing (peek sees
 * EOF), so the rule reports exactly one "missing type for 'volatile'
 * declaration" diagnostic, returns the NODE_TYPE_VOLATILE node with
 * no child slot at all (children size 0), spans just "volatile" (the
 * recovery span must end on the consumed keyword — the
 * node_set_location close-out), and rewinds the cursor to just after
 * the consumed keyword (position 1, the end of the 1-token stream) —
 * the consumed keyword still guarantees progress. The EOF peek inside
 * the type read must stay safe.
 */
TEST_F(TestReadVolatile, MissingTypeAtEofReportsAndRewinds) {
  parser_t *parser = make_parser("volatile");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "\"volatile\" must lex to a single KEYWORD";
  node_t *node = read_volatile(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the consumed keyword guarantees progress, so "
         "the node must be returned";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_VOLATILE);
  EXPECT_EQ(node_get_child(node, VOLATILE_TYPE), nullptr)
      << "no type was parsed, so no type slot may exist";
  EXPECT_EQ(vec_get_size(node_get_children(node)), 0u)
      << "the recovery node must hold no child slot at all";
  EXPECT_TRUE(location_is(node_get_location(node), "volatile"))
      << "the recovery span must cover the consumed keyword only";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the missing-type diagnostic must be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "missing type for 'volatile' declaration");
  EXPECT_TRUE(location_is(err_get_location(err), "volatile"))
      << "the diagnostic's span must cover the consumed keyword";
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the cursor rewinds to just after the \"volatile\"";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the error recovery with a following non-type token: on
 * "volatile ," (KEYWORD, WHITESPACE, SYMBOL) the type read yields
 * nothing ("," starts no prefix expression), so the rule reports
 * exactly one "missing type for 'volatile' declaration" diagnostic
 * and still returns the node with no child slot; the cursor rewinds
 * to just after the keyword — to the position saved BEFORE the
 * whitespace skip (position 1) — so the skipped whitespace is handed
 * back to the caller and the offending "," stays visible behind it at
 * peek(1).
 */
TEST_F(TestReadVolatile, MissingTypeWithNonTypeTokenRewindsBeforeWs) {
  parser_t *parser = make_parser("volatile ,");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"volatile ,\" must lex to KEYWORD, WHITESPACE, SYMBOL";
  node_t *node = read_volatile(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_VOLATILE);
  EXPECT_EQ(node_get_child(node, VOLATILE_TYPE), nullptr);
  EXPECT_EQ(vec_get_size(node_get_children(node)), 0u);
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "missing type for 'volatile' declaration");
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the cursor rewinds to just after the keyword, before the "
         "skipped whitespace";
  const token_t *whitespace = parser_peek(parser, 0);
  ASSERT_NE(whitespace, nullptr);
  EXPECT_EQ(token_get_type(whitespace), TOKEN_TYPE_WHITESPACE)
      << "the skipped whitespace must be handed back to the caller";
  const token_t *offending = parser_peek(parser, 1);
  ASSERT_NE(offending, nullptr);
  EXPECT_TRUE(location_is(token_get_location(offending), ","))
      << "the \",\" that failed the type read must stay visible";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the aborted entry short-circuit: after a rejected push sets
 * the abort flag, read_volatile on "volatile" (a source that would
 * otherwise take the missing-type recovery) returns NULL — not the
 * error-recovery node — without consuming any token and without
 * reporting "missing type for 'volatile' declaration": the entry
 * probe must bail out before the keyword check is ever reached.
 */
TEST_F(TestReadVolatile, AbortedEntryShortCircuitsWithoutDiagnostic) {
  parser_t *parser = make_parser("volatile");
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_FALSE(parser_push_stack(parser, loc)) // depth 0: 0 + 1 >= 1
      << "the first push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_volatile(_allocator, parser), nullptr)
      << "an aborted parser must short-circuit at the volatile entry, "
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
         "\"missing type for 'volatile' declaration\" was reported";
  delete_parser(&parser);
}

/**
 * Verifies the depth guard rejects the volatile rule's own guarded
 * edge at the type site: on "volatile i32" with max_depth 1 the
 * keyword is consumed and the whitespace skipped without any push, so
 * the very first push the rule performs — the
 * READ_NODE_KEEP(read_expr_prefix) at the type position — is rejected
 * (depth 0: 0 + 1 >= 1). The keep-guard must release the half-built
 * volatile node and return NULL with the abort flag set, the cursor
 * keeping the consumption up to the skipped whitespace (position 2,
 * the type still unconsumed), and the only diagnostic the guard's own
 * — no "missing type for 'volatile' declaration" may follow (the
 * keep-guard returns from the rule before the recovery branch can
 * report). The counting allocator's TearDown oracle then proves the
 * half-built volatile node leaks nothing.
 */
TEST_F(TestReadVolatile, PushRejectionAtTypeEdgeUnwindsLeakFree) {
  parser_t *parser = make_parser("volatile i32");
  parser_set_max_depth(parser, 1);
  EXPECT_EQ(read_volatile(_allocator, parser), nullptr)
      << "the type-site push at depth 0 must be rejected and the rule "
         "must return NULL";
  EXPECT_TRUE(parser_is_aborted(parser))
      << "the rejected push must have set the abort flag";
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the keyword stays consumed and the whitespace stays skipped; "
         "the cursor never advances past the rejected type edge";
  const token_t *next = parser_peek(parser, 0);
  ASSERT_NE(next, nullptr);
  EXPECT_TRUE(location_is(token_get_location(next), "i32"))
      << "the qualified type must stay unconsumed";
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
 * Verifies the mid-descent depth abort on the type side: each nested
 * call inside the qualified type hangs real read-call edges on the
 * descent tree, so "volatile f(f(1))"'s measured minimal budget must
 * exceed "volatile i32"'s (type nesting hangs depth). One unit below
 * the measured budget the guard rejects the deepest push INSIDE the
 * type read and the abort must unwind through the type-site
 * READ_NODE_KEEP: the keep-guard releases the half-built volatile
 * node, read_volatile returns NULL, the parser ends aborted, and the
 * ONLY diagnostic is the depth guard's own — in particular no
 * "missing type for 'volatile' declaration" may follow the abort (the
 * keep-guard returns from the rule before the recovery branch can
 * report). The counting allocator's TearDown oracle then proves the
 * volatile node leaks nothing on this unwind path.
 */
TEST_F(TestReadVolatile, TypeNestingHangsDepthAndAbortsSilentlyLeakFree) {
  const size_t minimal_plain = minimal_volatile_depth("volatile i32");
  ASSERT_NE(minimal_plain, 0u)
      << "\"volatile i32\" must parse at some budget";
  const size_t minimal_nested =
      minimal_volatile_depth("volatile f(f(1))");
  ASSERT_NE(minimal_nested, 0u)
      << "\"volatile f(f(1))\" must parse at some budget";
  EXPECT_GT(minimal_nested, minimal_plain)
      << "every nested call inside the qualified type must add guarded "
         "read-call edges";
  parser_t *parser = make_parser("volatile f(f(1))");
  parser_set_max_depth(parser, minimal_nested - 1u);
  EXPECT_EQ(read_volatile(_allocator, parser), nullptr)
      << "one unit below the budget the whole chain must bubble as NULL "
         "through the type-site keep-guard";
  EXPECT_TRUE(parser_is_aborted(parser))
      << "the rejected push must have set the abort flag";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "the abort must stay silent: only the guard's own diagnostic — "
         "no \"missing type for 'volatile' declaration\" may follow the "
         "abort";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               ("expression nesting is too deep (limit is " +
                    std::to_string(minimal_nested - 1u) + ")")
                   .c_str());
  delete_parser(&parser); // Leak oracle runs in TearDown.
}

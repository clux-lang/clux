// Description: Unit tests for the pointer type rule
//              (src/parser/pointer.c): read_pointer reads the
//              C-subset-alignment pointer form "*type" — a "*" symbol
//              followed by the pointee type read at the prefix level
//              (like a field's type), so the prefix->postfix->value
//              chain recurses back into this rule: "**i32" nests
//              POINTER(POINTER(i32)) and "*[3]i32" composes a pointer
//              to an array. Slot layout under test: POINTER_TYPE = 0
//              (the pointee type expression). Error recovery: a
//              missing type ("*" at end of stream, "* ," where the
//              comma starts no prefix expression) reports "missing
//              type for pointer", rewinds to just after the "*", and
//              still returns the node (the consumed "*" guarantees
//              progress); the rewinding cursor hands the skipped
//              whitespace back so the offending token stays visible.
//              A depth abort bubbles up as NULL through READ_NODE_KEEP
//              without a mid-state diagnostic, and the partially built
//              pointer node is released (leak oracle).
// Create: 2026-12-30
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
#include <cstdlib>
#include <string>

#include <gtest/gtest.h>

// The counting allocation hooks mirror the TestReadArray fixture:
// every block is tracked so TearDown can assert every parser/node/err
// block was released (delete_node + delete_parser leak oracle).
class TestReadPointer : public ::testing::Test {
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

  // Finds the minimal max_depth at which read_pointer parses @p src
  // into a node (non-NULL on a non-aborted parser), scanning budgets
  // upward. Every scan iteration releases its parser and node, so
  // against the counting allocator this helper doubles as a leak probe
  // for every rejected budget below the minimum.
  size_t minimal_pointer_depth(const char *src) {
    for (size_t depth = 1; depth <= 128u; depth++) {
      parser_t *parser = create_parser(_allocator, "test.clx", src);
      parser_set_max_depth(parser, depth);
      node_t *node = read_pointer(_allocator, parser);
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

size_t TestReadPointer::_live_blocks = 0;

/**
 * Verifies the canonical pointer form — and the rule's reachability
 * (the regression nail for the inverted entry abort check that used to
 * make the whole rule unreachable): on "*i32" (SYMBOL, KEYWORD)
 * read_pointer returns a NODE_TYPE_POINTER node whose POINTER_TYPE
 * slot (0) holds the identifier "i32", whose children vector holds
 * exactly that one slot, whose span covers the whole "*i32" (from the
 * "*" to the type's end), with both tokens consumed and nothing
 * reported.
 */
TEST_F(TestReadPointer, CanonicalPointerBuildsTypeSlot) {
  parser_t *parser = make_parser("*i32");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"*i32\" must lex to SYMBOL, KEYWORD";
  node_t *node = read_pointer(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the '*' at the cursor must match the pointer rule (regression: "
         "an inverted entry check used to make this unreachable)";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_POINTER);
  const node_t *type = node_get_child(node, POINTER_TYPE);
  ASSERT_NE(type, nullptr) << "the pointee type must be attached in slot 0";
  EXPECT_EQ(node_get_type(type), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(type), "i32"));
  EXPECT_EQ(vec_get_size(node_get_children(node)), 1u)
      << "the pointer must hold exactly the type slot";
  EXPECT_TRUE(location_is(node_get_location(node), "*i32"))
      << "the span must run from the '*' to the type's end";
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the whole pointer including the type must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the multi-level pointer nests through the value arm: on
 * "**i32" the outer rule consumes the first "*" and then the type read
 * (read_expr_prefix -> postfix -> value) reaches this rule again for
 * the second "*", so the POINTER_TYPE slot holds a whole
 * NODE_TYPE_POINTER node whose own POINTER_TYPE slot holds the
 * identifier "i32" — POINTER(POINTER(i32)) — and the outer span covers
 * the whole three-token input with no diagnostics.
 */
TEST_F(TestReadPointer, MultiLevelPointerNestsThroughValueArm) {
  parser_t *parser = make_parser("**i32");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"**i32\" must lex to SYMBOL, SYMBOL, KEYWORD";
  node_t *node = read_pointer(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the outer '*' must parse and the type read must claim the "
         "inner '*' via the value layer";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_POINTER);
  const node_t *inner = node_get_child(node, POINTER_TYPE);
  ASSERT_NE(inner, nullptr) << "the pointee type must be attached";
  EXPECT_EQ(node_get_type(inner), NODE_TYPE_POINTER)
      << "the pointee type read must reach the pointer rule again";
  EXPECT_TRUE(location_is(node_get_location(inner), "*i32"))
      << "the inner pointer must span its own '*' and type";
  const node_t *inner_type = node_get_child(inner, POINTER_TYPE);
  ASSERT_NE(inner_type, nullptr) << "the inner type must be attached";
  EXPECT_EQ(node_get_type(inner_type), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(inner_type), "i32"));
  EXPECT_TRUE(location_is(node_get_location(node), "**i32"))
      << "the outer span must run from the outer '*' to the inner "
         "type's end";
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "the whole nested pointer must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the pointer-to-array composition: on "*[3]i32" the type
 * read reaches the array arm through the value layer, so the
 * POINTER_TYPE slot holds a whole NODE_TYPE_ARRAY node spanning
 * "[3]i32" with its own length "3" (ARRAY_LEN) and element type "i32"
 * (ARRAY_TYPE) — a pointer to an array composes with the array rule —
 * and the outer span covers the whole six-token input with no
 * diagnostics.
 */
TEST_F(TestReadPointer, PointerToArrayComposesWithArrayRule) {
  parser_t *parser = make_parser("*[3]i32");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 5u)
      << "\"*[3]i32\" must lex to SYMBOL, SYMBOL, NUMERIC, SYMBOL, "
         "KEYWORD";
  node_t *node = read_pointer(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_POINTER);
  const node_t *array = node_get_child(node, POINTER_TYPE);
  ASSERT_NE(array, nullptr) << "the array type must be attached in slot 0";
  EXPECT_EQ(node_get_type(array), NODE_TYPE_ARRAY)
      << "the bracketed pointee must parse as an array, not a value "
         "leftover";
  const node_t *len = node_get_child(array, ARRAY_LEN);
  ASSERT_NE(len, nullptr);
  EXPECT_TRUE(location_is(node_get_location(len), "3"));
  const node_t *elem = node_get_child(array, ARRAY_TYPE);
  ASSERT_NE(elem, nullptr);
  EXPECT_TRUE(location_is(node_get_location(elem), "i32"));
  EXPECT_TRUE(location_is(node_get_location(node), "*[3]i32"))
      << "the span must run from the '*' to the array type's end";
  EXPECT_EQ(parser_get_position(parser), 5u)
      << "the whole pointer-to-array must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies whitespace between the "*" and the type is skipped: on
 * "*\ni32" (SYMBOL, WHITESPACE, KEYWORD) the rule skips the newline
 * whitespace before the type read, the tree matches the canonical
 * "*i32" (type "i32" in slot 0), the span covers the whole
 * whitespace-bearing "*\ni32", and every token of the stream is
 * consumed with no diagnostics.
 */
TEST_F(TestReadPointer, WhitespaceBeforeTypeIsSkipped) {
  parser_t *parser = make_parser("*\ni32");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"*\\ni32\" must lex to SYMBOL, WHITESPACE, KEYWORD";
  node_t *node = read_pointer(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_POINTER);
  const node_t *type = node_get_child(node, POINTER_TYPE);
  ASSERT_NE(type, nullptr);
  EXPECT_EQ(node_get_type(type), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(type), "i32"));
  EXPECT_TRUE(location_is(node_get_location(node), "*\ni32"))
      << "the span must cover the whole whitespace-bearing pointer";
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "the '*' and the skipped newline before the type are consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the no-match on a non-"*" SYMBOL: on "+" read_pointer
 * returns NULL, the cursor stays at slot 0, and nothing is reported —
 * the rule must not claim any symbol other than its own asterisk.
 */
TEST_F(TestReadPointer, NoMatchOnNonStarSymbolKeepsCursor) {
  parser_t *parser = make_parser("+");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_SYMBOL);
  EXPECT_EQ(read_pointer(_allocator, parser), nullptr)
      << "only \"*\" may open the pointer rule";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "a no-match must not move the cursor";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a no-match is not an error and must not report";
  delete_parser(&parser);
}

/**
 * Verifies the no-match at an exhausted stream: with the cursor
 * clamped to the token count (peek(0) NULL), read_pointer returns NULL
 * without crashing and the cursor stays at the clamped position — the
 * asterisk check must refuse before any peek is dereferenced.
 */
TEST_F(TestReadPointer, NoMatchAtEndOfStreamKeepsCursor) {
  parser_t *parser = make_parser("*i32");
  parser_next(parser, SIZE_MAX); // Clamp the cursor to the token count.
  const size_t clamped = parser_get_position(parser);
  EXPECT_EQ(parser_peek(parser, 0), nullptr)
      << "precondition: the stream must be exhausted";
  EXPECT_EQ(read_pointer(_allocator, parser), nullptr)
      << "an exhausted stream must not match";
  EXPECT_EQ(parser_get_position(parser), clamped);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the error recovery at the end of stream: on "*" the
 * asterisk is consumed but the type read yields nothing (peek sees
 * EOF), so the rule reports exactly one "missing type for pointer"
 * diagnostic, returns the NODE_TYPE_POINTER node with no child slot at
 * all (children size 0), spans just "*" (the recovery span must end on
 * the consumed asterisk — the node_set_location close-out), and
 * rewinds the cursor to just after the consumed "*" (position 1, the
 * end of the 1-token stream) — the consumed "*" still guarantees
 * progress. The EOF peek inside the type read must stay safe.
 */
TEST_F(TestReadPointer, MissingTypeAtEofReportsAndRewinds) {
  parser_t *parser = make_parser("*");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "\"*\" must lex to a single SYMBOL";
  node_t *node = read_pointer(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the consumed '*' guarantees progress, so the "
         "node must be returned";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_POINTER);
  EXPECT_EQ(node_get_child(node, POINTER_TYPE), nullptr)
      << "no type was parsed, so no type slot may exist";
  EXPECT_EQ(vec_get_size(node_get_children(node)), 0u)
      << "the recovery node must hold no child slot at all";
  EXPECT_TRUE(location_is(node_get_location(node), "*"))
      << "the recovery span must cover the consumed asterisk only";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the missing-type diagnostic must be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing type for pointer");
  EXPECT_TRUE(location_is(err_get_location(err), "*"))
      << "the diagnostic's span must cover the consumed '*'";
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the cursor rewinds to just after the \"*\"";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the error recovery with a following non-type token: on
 * "* ," (SYMBOL, WHITESPACE, SYMBOL) the type read yields nothing
 * ("," starts no prefix expression), so the rule reports exactly one
 * "missing type for pointer" diagnostic and still returns the node
 * with no child slot; the cursor rewinds to just after the "*" — to
 * the position saved BEFORE the whitespace skip (position 1) — so the
 * skipped whitespace is handed back to the caller and the offending
 * "," stays visible behind it at peek(1).
 */
TEST_F(TestReadPointer, MissingTypeWithNonTypeTokenRewindsBeforeWs) {
  parser_t *parser = make_parser("* ,");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"* ,\" must lex to SYMBOL, WHITESPACE, SYMBOL";
  node_t *node = read_pointer(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_POINTER);
  EXPECT_EQ(node_get_child(node, POINTER_TYPE), nullptr);
  EXPECT_EQ(vec_get_size(node_get_children(node)), 0u);
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing type for pointer");
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the cursor rewinds to just after the \"*\", before the "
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
 * the abort flag, read_pointer on "*" (a source that would otherwise
 * take the missing-type recovery) returns NULL — not the
 * error-recovery node — without consuming any token and without
 * reporting "missing type for pointer": the entry probe must bail out
 * before the asterisk branch is ever reached.
 */
TEST_F(TestReadPointer, AbortedEntryShortCircuitsWithoutDiagnostic) {
  parser_t *parser = make_parser("*");
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_FALSE(parser_push_stack(parser, loc)) // depth 0: 0 + 1 >= 1
      << "the first push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_pointer(_allocator, parser), nullptr)
      << "an aborted parser must short-circuit at the pointer entry, "
         "even though the '*' would otherwise take error recovery";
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
         "\"missing type for pointer\" was reported";
  delete_parser(&parser);
}

/**
 * Verifies the depth guard rejects the pointer's own guarded edge at
 * the type site: on "*i32" with max_depth 1 the "*" is consumed
 * without any push, so the very first push the rule performs — the
 * READ_NODE_KEEP(read_expr_prefix) at the type position — is rejected
 * (depth 0: 0 + 1 >= 1). The keep-guard must release the half-built
 * pointer node and return NULL with the abort flag set, the cursor
 * keeping the consumption up to the "*" (position 1), and the only
 * diagnostic the guard's own — no "missing type for pointer" may
 * follow (the keep-guard returns from the rule before the recovery
 * branch can report). The counting allocator's TearDown oracle then
 * proves the half-built pointer node leaks nothing.
 */
TEST_F(TestReadPointer, PushRejectionAtTypeEdgeUnwindsLeakFree) {
  parser_t *parser = make_parser("*i32");
  parser_set_max_depth(parser, 1);
  EXPECT_EQ(read_pointer(_allocator, parser), nullptr)
      << "the type-site push at depth 0 must be rejected and the rule "
         "must return NULL";
  EXPECT_TRUE(parser_is_aborted(parser))
      << "the rejected push must have set the abort flag";
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the '*' stays consumed; the cursor never advances past the "
         "rejected type edge";
  const token_t *next = parser_peek(parser, 0);
  ASSERT_NE(next, nullptr);
  EXPECT_TRUE(location_is(token_get_location(next), "i32"))
      << "the pointee type must stay unconsumed";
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
 * call inside the pointee type hangs real read-call edges on the
 * descent tree, so "*f(f(1))"'s measured minimal budget must exceed
 * "*i32"'s (type nesting hangs depth). One unit below the measured
 * budget the guard rejects the deepest push INSIDE the type read and
 * the abort must unwind through the type-site READ_NODE_KEEP: the
 * keep-guard releases the half-built pointer node, read_pointer
 * returns NULL, the parser ends aborted, and the ONLY diagnostic is
 * the depth guard's own — in particular no "missing type for pointer"
 * may follow the abort (the keep-guard returns from the rule before
 * the recovery branch can report). The counting allocator's TearDown
 * oracle then proves the pointer node leaks nothing on this unwind
 * path.
 */
TEST_F(TestReadPointer, TypeNestingHangsDepthAndAbortsSilentlyLeakFree) {
  const size_t minimal_plain = minimal_pointer_depth("*i32");
  ASSERT_NE(minimal_plain, 0u) << "\"*i32\" must parse at some budget";
  const size_t minimal_nested = minimal_pointer_depth("*f(f(1))");
  ASSERT_NE(minimal_nested, 0u)
      << "\"*f(f(1))\" must parse at some budget";
  EXPECT_GT(minimal_nested, minimal_plain)
      << "every nested call inside the pointee type must add guarded "
         "read-call edges";
  parser_t *parser = make_parser("*f(f(1))");
  parser_set_max_depth(parser, minimal_nested - 1u);
  EXPECT_EQ(read_pointer(_allocator, parser), nullptr)
      << "one unit below the budget the whole chain must bubble as NULL "
         "through the type-site keep-guard";
  EXPECT_TRUE(parser_is_aborted(parser))
      << "the rejected push must have set the abort flag";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "the abort must stay silent: only the guard's own diagnostic — "
         "no \"missing type for pointer\" may follow the abort";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               ("expression nesting is too deep (limit is " +
                    std::to_string(minimal_nested - 1u) + ")")
                   .c_str());
  delete_parser(&parser); // Leak oracle runs in TearDown.
}

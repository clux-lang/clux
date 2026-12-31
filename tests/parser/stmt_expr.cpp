// Description: Unit tests for the expression statement rule
//              (src/parser/stmt_expr.c): read_stmt_expr reads
//              "expr ;" — any expression the value layer parses,
//              followed by a semicolon that is consumed and closes
//              the span. Slot layout under test: STMT_EXPR_EXPR (0)
//              holds the expression. Error recovery: when the
//              trailing ";" is missing after the expression
//              ("f(x)" at end of stream, "a b;" where "b" is no
//              semicolon), the rule reports "missing ';'", rewinds
//              to just after the expression, keeps the expression
//              attached, and still returns the node — the consumed
//              expression guarantees progress, and the ";" stays
//              visible for the caller's own scan (a future block or
//              program rule). A depth abort bubbles up as NULL
//              through READ_NODE before the statement node is built,
//              so no node leaks and no mid-state diagnostic follows
//              (leak oracle). The peek(0)-then-next consumption of
//              the closing ";" is the cursor-safe pattern under test.
// Create: 2026-12-31
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/stmt_expr.h"
#include "parser/token.h"
#include <cstdlib>
#include <string>

#include <gtest/gtest.h>

// The counting allocation hooks mirror the TestReadPointer fixture:
// every block is tracked so TearDown can assert every parser/node/err
// block was released (delete_node + delete_parser leak oracle).
class TestReadStmtExpr : public ::testing::Test {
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

  // Finds the minimal max_depth at which read_stmt_expr parses @p src
  // into a node (non-NULL on a non-aborted parser), scanning budgets
  // upward. Every scan iteration releases its parser and node, so
  // against the counting allocator this helper doubles as a leak probe
  // for every rejected budget below the minimum.
  size_t minimal_expr_stmt_depth(const char *src) {
    for (size_t depth = 1; depth <= 128u; depth++) {
      parser_t *parser = create_parser(_allocator, "test.clx", src);
      parser_set_max_depth(parser, depth);
      node_t *node = read_stmt_expr(_allocator, parser);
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

size_t TestReadStmtExpr::_live_blocks = 0;

/**
 * Verifies the canonical expression statement: on "a;" read_stmt_expr
 * returns a NODE_TYPE_STMT_EXPR node whose STMT_EXPR_EXPR (0) slot
 * holds the identifier "a", the children vector holds exactly that
 * one slot, the span runs from the expression's begin to the ";"'s
 * end (covering "a;"), both tokens are consumed, and nothing is
 * reported.
 */
TEST_F(TestReadStmtExpr, CanonicalExprStmtBuildsAndFillsExprSlot) {
  parser_t *parser = make_parser("a;");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
      << "\"a;\" must lex to IDENTIFIER, SYMBOL";
  node_t *node = read_stmt_expr(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_STMT_EXPR);
  const node_t *expr = node_get_child(node, STMT_EXPR_EXPR);
  ASSERT_NE(expr, nullptr) << "the expression must be attached in slot 0";
  EXPECT_EQ(node_get_type(expr), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(expr), "a"));
  EXPECT_EQ(vec_get_size(node_get_children(node)), 1u)
      << "the statement must hold exactly the expr slot";
  EXPECT_TRUE(location_is(node_get_location(node), "a;"))
      << "the span must run from the expression's begin to the ';' end";
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the expression and the ';' must both be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies whitespace between the expression and the terminator is
 * skipped: on "a ;" (IDENTIFIER, WHITESPACE, SYMBOL) the rule skips
 * the whitespace before the ";" check, the span still covers the
 * whole "a ;" (the ";" end closes it), all three tokens are consumed,
 * and no diagnostic is reported.
 */
TEST_F(TestReadStmtExpr, WhitespaceBeforeSemicolonIsSkipped) {
  parser_t *parser = make_parser("a ;");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"a ;\" must lex to IDENTIFIER, WHITESPACE, SYMBOL";
  node_t *node = read_stmt_expr(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_STMT_EXPR);
  const node_t *expr = node_get_child(node, STMT_EXPR_EXPR);
  ASSERT_NE(expr, nullptr);
  EXPECT_TRUE(location_is(node_get_location(expr), "a"));
  EXPECT_TRUE(location_is(node_get_location(node), "a ;"))
      << "the span must cover the whitespace-bearing statement";
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "the expression, the skipped whitespace, and the ';' are all "
         "consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the whole value layer is statable: on "f(x);" the
 * STMT_EXPR_EXPR slot holds a complete NODE_TYPE_EXPR_CALL node
 * spanning "f(x)" — the expression statement composes with the call
 * rule — and the statement span covers the whole "f(x);", ends fully
 * consumed, no diagnostics.
 */
TEST_F(TestReadStmtExpr, CallExprComposesWholeExprLayer) {
  parser_t *parser = make_parser("f(x);");
  node_t *node = read_stmt_expr(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_STMT_EXPR);
  const node_t *call = node_get_child(node, STMT_EXPR_EXPR);
  ASSERT_NE(call, nullptr) << "the call expression must be attached";
  EXPECT_EQ(node_get_type(call), NODE_TYPE_EXPR_CALL)
      << "the expression read must parse the call form";
  EXPECT_TRUE(location_is(node_get_location(call), "f(x)"))
      << "the call must span its own text";
  EXPECT_TRUE(location_is(node_get_location(node), "f(x);"))
      << "the statement span must cover the call and the ';'";
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the whole statement must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the aggregate declaration is statable through the value
 * layer: on "cunion { a: i32; };" the STMT_EXPR_EXPR slot holds a
 * complete NODE_TYPE_CUNION_IMPL node (read via read_expr -> value
 * arm -> read_cunion_impl), the statement span covers the whole
 * input, all tokens are consumed, and no diagnostic is reported.
 */
TEST_F(TestReadStmtExpr, CunionDeclarStmtWrapsAggregate) {
  parser_t *parser = make_parser("cunion { a: i32; };");
  node_t *node = read_stmt_expr(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_STMT_EXPR);
  const node_t *cunion = node_get_child(node, STMT_EXPR_EXPR);
  ASSERT_NE(cunion, nullptr) << "the cunion declaration must be attached";
  EXPECT_EQ(node_get_type(cunion), NODE_TYPE_CUNION_IMPL)
      << "the expression read must reach the cunion rule";
  EXPECT_TRUE(location_is(node_get_location(node), "cunion { a: i32; };"))
      << "the statement must wrap the aggregate declaration and the ';'";
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the whole wrapped declaration must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the terminator-missing recovery with a following token: on
 * "a b;" (IDENTIFIER, WHITESPACE, IDENTIFIER, SYMBOL) read_expr
 * yields "a", the lookahead is "b" — no semicolon —, so the rule
 * reports exactly one "missing ';'" diagnostic whose span is the
 * expression "a", and still returns the node with the expression
 * attached (consumed input guarantees progress). The cursor rewinds
 * to just after the expression, so the offending "b" stays visible
 * at peek(0) after the whitespace and the ";" is left unconsumed for
 * the caller's own scan (a future block or program rule sees the
 * token it is looking for).
 */
TEST_F(TestReadStmtExpr, MissingSemicolonWithTrailingTokenRecovers) {
  parser_t *parser = make_parser("a b;");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 4u);
  node_t *node = read_stmt_expr(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the consumed expression guarantees progress, "
         "so the node must be returned";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_STMT_EXPR);
  const node_t *expr = node_get_child(node, STMT_EXPR_EXPR);
  ASSERT_NE(expr, nullptr) << "the expression must stay attached";
  EXPECT_TRUE(location_is(node_get_location(expr), "a"));
  EXPECT_TRUE(location_is(node_get_location(node), "a"))
      << "the recovery span must end at the expression's end";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the missing-semicolon diagnostic must be reported";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing ';'");
  EXPECT_TRUE(location_is(err_get_location(err), "a"))
      << "the diagnostic's span must be the expression";
  EXPECT_LT(parser_get_position(parser), 4u)
      << "the ';' must stay unconsumed";
  parser_skip_whitespace(parser);
  const token_t *offending = parser_peek(parser, 0);
  ASSERT_NE(offending, nullptr);
  EXPECT_TRUE(location_is(token_get_location(offending), "b"))
      << "the offending 'b' must stay visible to the caller";
  const token_t *semi = parser_peek(parser, 1);
  ASSERT_NE(semi, nullptr);
  EXPECT_TRUE(location_is(token_get_location(semi), ";"))
      << "the ';' must stay visible for the caller's own scan";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the terminator-missing recovery at end of stream: on
 * "f(x)" (no semicolon, EOF after the call) the rule reports exactly
 * one "missing ';'" and still returns the node with the whole call
 * attached; the consumed expression leaves the cursor at the end of
 * the stream (guaranteed progress), and the node span covers "f(x)".
 */
TEST_F(TestReadStmtExpr, MissingSemicolonAtEofRecovers) {
  parser_t *parser = make_parser("f(x)");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 4u)
      << "\"f(x)\" must lex to IDENTIFIER, SYMBOL, IDENTIFIER, SYMBOL";
  node_t *node = read_stmt_expr(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the consumed expression guarantees progress even at EOF";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_STMT_EXPR);
  const node_t *call = node_get_child(node, STMT_EXPR_EXPR);
  ASSERT_NE(call, nullptr);
  EXPECT_EQ(node_get_type(call), NODE_TYPE_EXPR_CALL);
  EXPECT_TRUE(location_is(node_get_location(node), "f(x)"));
  EXPECT_EQ(parser_get_position(parser), 4u)
      << "the expression is fully consumed; the cursor sits at EOF";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing ';'");
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the no-match on a token no expression starts with: on a
 * stray "}" read_expr yields nothing, so read_stmt_expr returns NULL,
 * the cursor stays at slot 0, and nothing is reported — the rule must
 * not consume (nor report) anything its expression read did not claim.
 */
TEST_F(TestReadStmtExpr, NoMatchOnStrayCloseBraceKeepsCursor) {
  parser_t *parser = make_parser("}");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  EXPECT_EQ(read_stmt_expr(_allocator, parser), nullptr)
      << "a '}' starts no expression, so no expression statement";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "a no-match must not move the cursor";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the no-match at an exhausted stream: on an empty source
 * (peek(0) NULL) read_stmt_expr returns NULL without crashing, the
 * cursor stays at 0, and nothing is reported — every value-layer
 * trial must refuse safely before any peek is dereferenced.
 */
TEST_F(TestReadStmtExpr, NoMatchAtEndOfStreamKeepsCursor) {
  parser_t *parser = make_parser("");
  EXPECT_EQ(parser_peek(parser, 0), nullptr)
      << "precondition: the stream must be empty";
  EXPECT_EQ(read_stmt_expr(_allocator, parser), nullptr)
      << "an exhausted stream must not match";
  EXPECT_EQ(parser_get_position(parser), 0u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the aborted entry short-circuit: after a rejected push sets
 * the abort flag, read_stmt_expr on "a;" (a source that would
 * otherwise parse) returns NULL without consuming any token (the
 * expression read never runs) and without reporting anything — the
 * sole diagnostic stays the depth guard's own. The dispatcher's own
 * entry short-circuit normally shadows this branch, so the rule is
 * exercised directly here.
 */
TEST_F(TestReadStmtExpr, AbortedEntryShortCircuitsWithoutConsuming) {
  parser_t *parser = make_parser("a;");
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_FALSE(parser_push_stack(parser, loc)) // depth 0: 0 + 1 >= 1
      << "the first push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_stmt_expr(_allocator, parser), nullptr)
      << "an aborted parser must short-circuit at the rule entry, even "
         "though the 'a' would otherwise start the expression";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "the aborted short-circuit must not consume any token";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "no secondary diagnostic may join the guard's own";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "expression nesting is too deep (limit is 1)");
  delete_parser(&parser);
}

/**
 * Verifies the depth guard rejects the rule's own guarded edge: on
 * "a;" with max_depth 1 the very first push the rule performs — the
 * READ_NODE(read_expr) at the expression site — is rejected (depth 0:
 * 0 + 1 >= 1). The macro's guard returns NULL from the rule with the
 * abort flag set, before the statement node is created (no leak —
 * TearDown's oracle proves it), the cursor never advances past slot
 * 0, and the only diagnostic is the guard's own.
 */
TEST_F(TestReadStmtExpr, PushRejectionAtExprEdgeAbortsLeakFree) {
  parser_t *parser = make_parser("a;");
  parser_set_max_depth(parser, 1);
  EXPECT_EQ(read_stmt_expr(_allocator, parser), nullptr)
      << "the expr-site push at depth 0 must be rejected and the rule "
         "must return NULL";
  EXPECT_TRUE(parser_is_aborted(parser))
      << "the rejected push must have set the abort flag";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "the cursor never advances past the rejected edge";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "the abort must stay silent: only the guard's own diagnostic";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "expression nesting is too deep (limit is 1)");
  delete_parser(&parser); // Leak oracle runs in TearDown.
}

/**
 * Verifies the mid-descent depth abort: each nested read call inside
 * the expression hangs a real guarded edge on the descent tree, so
 * "f(f(1));"'s measured minimal budget must exceed "a;"'s (call
 * nesting hangs depth). One unit below the measured budget the guard
 * rejects the deepest push INSIDE the expression read and the abort
 * unwinds through the expr-site READ_NODE: no statement node has been
 * built yet, so read_stmt_expr returns NULL with no leak (oracle)
 * and the ONLY diagnostic is the depth guard's own — in particular
 * no "missing ';'" may follow the abort.
 */
TEST_F(TestReadStmtExpr, CallNestingHangsDepthAndAbortsSilentlyLeakFree) {
  const size_t minimal_plain = minimal_expr_stmt_depth("a;");
  ASSERT_NE(minimal_plain, 0u) << "\"a;\" must parse at some budget";
  const size_t minimal_nested = minimal_expr_stmt_depth("f(f(1));");
  ASSERT_NE(minimal_nested, 0u)
      << "\"f(f(1));\" must parse at some budget";
  EXPECT_GT(minimal_nested, minimal_plain)
      << "every nested call inside the expression must add guarded "
         "read-call edges";
  parser_t *parser = make_parser("f(f(1));");
  parser_set_max_depth(parser, minimal_nested - 1u);
  EXPECT_EQ(read_stmt_expr(_allocator, parser), nullptr)
      << "one unit below the budget the whole chain must bubble as NULL";
  EXPECT_TRUE(parser_is_aborted(parser))
      << "the rejected push must have set the abort flag";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "the abort must stay silent: only the guard's own diagnostic — "
         "no \"missing ';'\" may follow the abort";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               ("expression nesting is too deep (limit is " +
                    std::to_string(minimal_nested - 1u) + ")")
                   .c_str());
  delete_parser(&parser); // Leak oracle runs in TearDown.
}

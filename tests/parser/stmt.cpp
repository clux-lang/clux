// Description: Unit tests for the statement layer dispatcher
//              (src/parser/stmt.c): read_stmt trials the statement
//              readers in order (empty first, then block, then
//              expression) and returns the first match. Statement
//              kinds are distinguished by their first token, so the
//              trial order
//              only decides which arm wins on lookahead overlap. The
//              dispatcher's own contract: a no-match from every arm
//              (end of stream, or a token no statement starts with)
//              returns NULL with the cursor untouched; a recovering
//              arm still returns its node, so recovery nodes
//              propagate as matches; each trial is a READ_NODE call
//              edge, so a depth abort unwinds through the macro's
//              guard and read_stmt returns NULL; and the entry
//              short-circuit keeps an already-aborted parser from
//              running the remaining arms without consuming anything.
//              read_stmt is a single-statement rule — consecutive
//              statements are the caller's loop, exercised here by
//              manual repeated calls. The counting allocator asserts
//              every parser/node/err block is released (leak oracle).
// Create: 2026-12-31
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/cunion.h"
#include "parser/node.h"
#include "parser/struct.h"
#include "parser/parser.h"
#include "parser/stmt.h"
#include "parser/token.h"
#include <cstdlib>
#include <string>

#include <gtest/gtest.h>

// The counting allocation hooks mirror the TestReadPointer fixture:
// every block is tracked so TearDown can assert every parser/node/err
// block was released (delete_node + delete_parser leak oracle).
class TestReadStmt : public ::testing::Test {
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

  // Finds the minimal max_depth at which read_stmt parses @p src into
  // a node (non-NULL on a non-aborted parser), scanning budgets
  // upward. Every scan iteration releases its parser and node, so
  // against the counting allocator this helper doubles as a leak probe
  // for every rejected budget below the minimum.
  size_t minimal_stmt_depth(const char *src) {
    for (size_t depth = 1; depth <= 128u; depth++) {
      parser_t *parser = create_parser(_allocator, "test.clx", src);
      parser_set_max_depth(parser, depth);
      node_t *node = read_stmt(_allocator, parser);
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

size_t TestReadStmt::_live_blocks = 0;

/**
 * Verifies the empty arm: on ";" the first trial arm
 * (READ_NODE(read_stmt_empty)) matches and read_stmt returns the
 * NODE_TYPE_STMT_EMPTY node spanning exactly ";", with the semicolon
 * consumed and nothing reported — the cheapest statement trial is
 * listed first in the dispatcher.
 */
TEST_F(TestReadStmt, EmptyArmTakesSemicolon) {
  parser_t *parser = make_parser(";");
  node_t *node = read_stmt(_allocator, parser);
  ASSERT_NE(node, nullptr) << "the ';' must be statement-shaped";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_STMT_EMPTY);
  EXPECT_TRUE(location_is(node_get_location(node), ";"));
  EXPECT_EQ(vec_get_size(node_get_children(node)), 0u);
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the ';' must be consumed by the winning arm";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the expression arm's fall-through: on "a;" the empty arm
 * refuses (the lookahead is an identifier, not ";") and the second
 * arm (READ_NODE(read_stmt_expr)) matches, so read_stmt returns the
 * NODE_TYPE_STMT_EXPR node whose slot 0 holds the identifier "a", all
 * tokens are consumed, and nothing is reported — the arm-refusal
 * stays invisible (no consumption, no diagnostic).
 */
TEST_F(TestReadStmt, ExprArmTakesExpressionStatement) {
  parser_t *parser = make_parser("a;");
  node_t *node = read_stmt(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the refused empty arm must fall through to the expr arm";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_STMT_EXPR);
  const node_t *expr = node_get_child(node, 0);
  ASSERT_NE(expr, nullptr);
  EXPECT_EQ(node_get_type(expr), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(expr), "a"));
  EXPECT_TRUE(location_is(node_get_location(node), "a;"))
      << "the dispatcher must return the winning arm's node unchanged";
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the whole statement must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "the refused first arm must not report";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the arm order on lookahead overlap — the empty statement
 * is tried before the expression arm — through a caller-side loop
 * over "; f(x);": the first read_stmt call returns the STMT_EMPTY node
 * for ";" alone (not an expr statement that swallows more), and after
 * skipping the whitespace the second call returns the STMT_EXPR node
 * for "f(x);". Both statements parse with zero diagnostics; read_stmt
 * itself is single-statement, so the loop is the caller's.
 */
TEST_F(TestReadStmt, EmptyArmWinsBeforeExprArmAndLoopComposes) {
  parser_t *parser = make_parser("; f(x);");
  node_t *first = read_stmt(_allocator, parser);
  ASSERT_NE(first, nullptr);
  EXPECT_EQ(node_get_type(first), NODE_TYPE_STMT_EMPTY)
      << "the empty arm must win the ';' lookahead";
  EXPECT_TRUE(location_is(node_get_location(first), ";"));
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the first statement must consume exactly the ';'";
  parser_skip_whitespace(parser); // The caller's loop owns whitespace.
  node_t *second = read_stmt(_allocator, parser);
  ASSERT_NE(second, nullptr);
  EXPECT_EQ(node_get_type(second), NODE_TYPE_STMT_EXPR);
  const node_t *call = node_get_child(second, 0);
  ASSERT_NE(call, nullptr);
  EXPECT_EQ(node_get_type(call), NODE_TYPE_EXPR_CALL)
      << "the second statement must parse through the value layer";
  EXPECT_TRUE(location_is(node_get_location(second), "f(x);"));
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the loop must consume everything";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&second);
  delete_node(&first);
  delete_parser(&parser);
}

/**
 * Verifies the no-match from every arm: on "}" (a token no statement
 * starts with — the empty arm refuses it and the expression read
 * yields nothing) read_stmt returns NULL, the cursor stays at slot 0,
 * and nothing is reported — a full no-match merges the arms' refusals
 * into one silent NULL with zero consumption.
 */
TEST_F(TestReadStmt, NoMatchOnUnstatementTokenReturnsNull) {
  parser_t *parser = make_parser("}");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  EXPECT_EQ(read_stmt(_allocator, parser), nullptr)
      << "a stray '}' starts no statement";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "a full no-match must leave the cursor untouched";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a no-match is not an error and must not report";
  delete_parser(&parser);
}

/**
 * Verifies the no-match at an exhausted stream: on an empty source
 * (peek(0) NULL) every arm refuses safely and read_stmt returns NULL
 * with the cursor at 0 and no diagnostic — end of stream is a normal
 * trial answer, not a crash.
 */
TEST_F(TestReadStmt, NoMatchAtEndOfStreamReturnsNull) {
  parser_t *parser = make_parser("");
  EXPECT_EQ(parser_peek(parser, 0), nullptr)
      << "precondition: the stream must be empty";
  EXPECT_EQ(read_stmt(_allocator, parser), nullptr)
      << "end of stream must not match any statement arm";
  EXPECT_EQ(parser_get_position(parser), 0u);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the recovery-node propagation through the dispatcher: on
 * "a b;" the empty arm refuses, and the expression arm recovers from
 * the missing terminator — reports one "missing ';'" and still
 * returns its node — so the dispatcher returns that recovery node as
 * a match (STMT_EXPR with "a" attached), the abort flag stays clear,
 * and the offending "b" plus the ";" stay visible to the caller.
 */
TEST_F(TestReadStmt, RecoveryNodePropagatesAsMatch) {
  parser_t *parser = make_parser("a b;");
  node_t *node = read_stmt(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "a recovering arm still returns its node, so the dispatcher "
         "propagates the recovery node as a match";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_STMT_EXPR);
  const node_t *expr = node_get_child(node, 0);
  ASSERT_NE(expr, nullptr);
  EXPECT_EQ(node_get_type(expr), NODE_TYPE_LITERAL_IDENTIFIER);
  EXPECT_TRUE(location_is(node_get_location(expr), "a"));
  EXPECT_FALSE(parser_is_aborted(parser))
      << "error recovery is a match, not an abort";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing ';'");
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
 * Verifies the aborted entry short-circuit: after a rejected push sets
 * the abort flag, read_stmt on "; f(x);" (a source whose first arm
 * would otherwise match) returns NULL — the empty arm never runs, so
 * the ";" is not consumed (the cursor does not move at all) and no
 * arm reports anything; the sole diagnostic stays the depth guard's
 * own. This nails the dispatcher's entry short-circuit: an already
 * aborted parser must not run any arm, keeping the recovery contract
 * uniform with every other read_xxx entry.
 */
TEST_F(TestReadStmt, AbortedEntryShortCircuitsBeforeArmTrials) {
  parser_t *parser = make_parser("; f(x);");
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_FALSE(parser_push_stack(parser, loc)) // depth 0: 0 + 1 >= 1
      << "the first push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_stmt(_allocator, parser), nullptr)
      << "an aborted parser must short-circuit at the dispatcher "
         "entry, even though the ';' would otherwise match";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "the short-circuit must not run (let alone consume) any arm";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "no arm diagnostic may join the guard's own";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "expression nesting is too deep (limit is 1)")
      << "the sole diagnostic must be the depth one, proving no arm ran";
  delete_parser(&parser);
}

/**
 * Verifies each dispatcher trial is one guarded READ_NODE edge: on
 * ";" with max_depth 1 the push at the empty arm's edge is rejected
 * (depth 0: 0 + 1 >= 1), so the macro's guard returns NULL from
 * read_stmt with the abort flag set, the ";" stays unconsumed at
 * slot 0, and the only diagnostic is the guard's own — the arms'
 * internal depth costs sit one level below the dispatcher.
 */
TEST_F(TestReadStmt, FirstArmPushRejectedAtDepthOneAborts) {
  parser_t *parser = make_parser(";");
  parser_set_max_depth(parser, 1);
  EXPECT_EQ(read_stmt(_allocator, parser), nullptr)
      << "the empty arm's guarded edge must be rejected at depth 1";
  EXPECT_TRUE(parser_is_aborted(parser))
      << "the rejected push must have set the abort flag";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "the ';' must stay unconsumed";
  const token_t *semi = parser_peek(parser, 0);
  ASSERT_NE(semi, nullptr);
  EXPECT_TRUE(location_is(token_get_location(semi), ";"));
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "the abort must stay silent: only the guard's own diagnostic";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "expression nesting is too deep (limit is 1)");
  delete_parser(&parser); // Leak oracle runs in TearDown.
}

/**
 * Verifies the depth budget must cover the whole descent under the
 * expression arm: on "a;" with max_depth 2 the empty arm's edge fits
 * (push/pop cleanly) and refuses, but the expression arm's chain —
 * its own READ_NODE(read_expr_expr) edge plus every guarded edge
 * inside the read_expr tree — needs more than one remaining level, so
 * the deepest push is rejected, read_stmt returns NULL with the abort
 * flag set, nothing is consumed, and the only diagnostic is the depth
 * guard's own. The counting allocator's TearDown oracle proves the
 * unwound half-built expression leaks nothing.
 */
TEST_F(TestReadStmt, ExprArmAbortsAtDepthTwoBeforeConsume) {
  parser_t *parser = make_parser("a;");
  parser_set_max_depth(parser, 2);
  EXPECT_EQ(read_stmt(_allocator, parser), nullptr)
      << "the expr arm's guarded chain must not fit in one level";
  EXPECT_TRUE(parser_is_aborted(parser))
      << "the rejected push must have set the abort flag";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "the abort must precede any consumption";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "the abort must stay silent: only the guard's own diagnostic";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "expression nesting is too deep (limit is 2)")
      << "the reported limit is the requested max_depth";
  delete_parser(&parser); // Leak oracle runs in TearDown.
}

/**
 * Verifies the dispatcher hangs exactly one guarded edge over a
 * pushless arm: ";"'s measured minimal budget through read_stmt is
 * exactly 2 — the READ_NODE(read_stmt_empty) wrapper edge over the
 * empty rule that pushes nothing of its own (the rule alone matches
 * even at max_depth 1) — while "a;"'s minimal budget is strictly
 * larger, since the expression arm hangs real guarded read edges on
 * the descent tree. This pins the dispatcher's wrapper as one
 * additional depth level.
 */
TEST_F(TestReadStmt, DispatcherAddsOneEdgeOverPushlessEmptyArm) {
  const size_t minimal_empty = minimal_stmt_depth(";");
  ASSERT_NE(minimal_empty, 0u) << "\";\" must parse at some budget";
  EXPECT_EQ(minimal_empty, 2u)
      << "the empty arm's wrapper edge over the pushless empty rule "
         "must cost exactly one level";
  const size_t minimal_expr = minimal_stmt_depth("a;");
  ASSERT_NE(minimal_expr, 0u) << "\"a;\" must parse at some budget";
  EXPECT_GT(minimal_expr, minimal_empty)
      << "the expression arm must hang real guarded edges below the "
         "dispatcher";
  // End-to-end at the measured budget: the dispatcher parses ";"
  // cleanly at depth 2 with no diagnostic (the probe already proved
  // smaller budgets abort); pin the successful parse once more here.
  parser_t *parser = make_parser(";");
  parser_set_max_depth(parser, minimal_empty);
  node_t *node = read_stmt(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_STMT_EMPTY);
  EXPECT_TRUE(location_is(node_get_location(node), ";"));
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the caller-side loop over consecutive statements: on
 * "a;;" read_stmt is single-statement, so the caller loops — the
 * first call returns the STMT_EXPR node for "a;" (consuming both
 * tokens) and the second call, with the cursor already on the second
 * statement's first token, returns the STMT_EMPTY node for ";" —
 * two statements, two nodes, everything consumed, zero diagnostics.
 */
TEST_F(TestReadStmt, SequentialStatementsParseViaCallerLoop) {
  parser_t *parser = make_parser("a;;");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"a;;\" must lex to IDENTIFIER, SYMBOL, SYMBOL";
  node_t *first = read_stmt(_allocator, parser);
  ASSERT_NE(first, nullptr);
  EXPECT_EQ(node_get_type(first), NODE_TYPE_STMT_EXPR);
  EXPECT_TRUE(location_is(node_get_location(first), "a;"));
  EXPECT_EQ(parser_get_position(parser), 2u)
      << "the first call must consume exactly its own statement";
  node_t *second = read_stmt(_allocator, parser);
  ASSERT_NE(second, nullptr)
      << "the caller's loop re-enters read_stmt on the next statement";
  EXPECT_EQ(node_get_type(second), NODE_TYPE_STMT_EMPTY);
  EXPECT_TRUE(location_is(node_get_location(second), ";"));
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "the loop must consume both statements";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&second);
  delete_node(&first);
  delete_parser(&parser);
}

/**
 * Verifies the block arm (the dispatcher's third trial,
 * READ_NODE(read_stmt_block), between the empty and expression arms):
 * on "{ }" the empty arm refuses the "{" (not a ";"), the block arm
 * matches, and read_stmt returns the NODE_TYPE_STMT_BLOCK node
 * spanning "{ }" with zero item slots, both braces consumed, and
 * nothing reported — the "{" lookahead belongs to the block arm and
 * to no other.
 */
TEST_F(TestReadStmt, BlockArmTakesBracedBlock) {
  parser_t *parser = make_parser("{ }");
  node_t *node = read_stmt(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the '{' must be statement-shaped via the block arm";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_STMT_BLOCK);
  EXPECT_TRUE(location_is(node_get_location(node), "{ }"));
  EXPECT_EQ(vec_get_size(node_get_children(node)), 0u);
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "the '{', the whitespace and the '}' must be consumed by the "
         "winning arm";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the three arms' lookaheads are orthogonal through a
 * caller-side loop over "; { }; f(x);": the first read_stmt returns
 * the STMT_EMPTY node for ";", the second (after the caller's
 * whitespace skip) returns the STMT_BLOCK node for "{ }", and the
 * third and fourth return the STMT_EMPTY and STMT_EXPR nodes for ";"
 * and "f(x);" — four statements of three kinds, everything consumed,
 * zero diagnostics. The arm order (";" then "{" then expressions)
 * never actually arbitrates: each statement kind's first token
 * belongs to exactly one arm.
 */
TEST_F(TestReadStmt, ThreeArmsOrthogonalComposeInCallerLoop) {
  parser_t *parser = make_parser("; { }; f(x);");
  node_t *first = read_stmt(_allocator, parser);
  ASSERT_NE(first, nullptr);
  EXPECT_EQ(node_get_type(first), NODE_TYPE_STMT_EMPTY);
  EXPECT_TRUE(location_is(node_get_location(first), ";"));
  parser_skip_whitespace(parser); // The caller's loop owns whitespace.
  node_t *second = read_stmt(_allocator, parser);
  ASSERT_NE(second, nullptr);
  EXPECT_EQ(node_get_type(second), NODE_TYPE_STMT_BLOCK);
  EXPECT_TRUE(location_is(node_get_location(second), "{ }"));
  EXPECT_EQ(vec_get_size(node_get_children(second)), 0u);
  node_t *third = read_stmt(_allocator, parser);
  ASSERT_NE(third, nullptr);
  EXPECT_EQ(node_get_type(third), NODE_TYPE_STMT_EMPTY);
  EXPECT_TRUE(location_is(node_get_location(third), ";"));
  node_t *fourth = read_stmt(_allocator, parser);
  ASSERT_NE(fourth, nullptr);
  EXPECT_EQ(node_get_type(fourth), NODE_TYPE_STMT_EXPR);
  const node_t *call = node_get_child(fourth, 0);
  ASSERT_NE(call, nullptr);
  EXPECT_EQ(node_get_type(call), NODE_TYPE_EXPR_CALL);
  EXPECT_TRUE(location_is(node_get_location(fourth), "f(x);"));
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the loop must consume everything";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&fourth);
  delete_node(&third);
  delete_node(&second);
  delete_node(&first);
  delete_parser(&parser);
}

/**
 * Verifies the cost model change the three declaration arms brought
 * to the dispatcher: every declaration arm (func/struct/cunion) is a
 * TWO-layer probe — the dispatcher's READ_NODE(read_stmt_*_declar)
 * wrapper edge plus the wrapper's own READ_NODE(read_cfunc /
 * read_struct / read_cunion) edge into the unified rule — so the
 * deepest no-match chain now pushes two levels before refusing. A
 * rejected parser_push_stack sets the aborted flag, and an abort is
 * unrecoverable (it poisons every later arm), so the dispatcher's
 * minimal budget for ANY input is decided by the deepest no-match
 * arm it must fully try before the winning arm runs — not by the
 * winner's own cost. Hence "{ }" now measures 3, not 2 like ";": at
 * budget 2 the func_declar arm's second-layer push (into read_cfunc)
 * is rejected and aborts before the block arm can run; budget 3 lets
 * every declar arm probe and refuse cleanly so the scan falls through
 * to the block arm. ";" still measures 2 (the empty arm wins before
 * any declar arm is tried), and "{ { } }" stays strictly above "{ }"
 * (each nested block level adds the item edge plus the inner
 * dispatcher's own two-layer probes below the outer wrapper).
 */
TEST_F(TestReadStmt, BlockArmWrapperCostAndNestingGrowDepth) {
  const size_t minimal_empty = minimal_stmt_depth(";");
  ASSERT_EQ(minimal_empty, 2u)
      << "the empty arm's wrapper cost stays one level: the empty arm "
         "wins the ';' lookahead before any declaration arm is tried, "
         "so the declar arms' two-layer probes must not tax it";
  const size_t minimal_block = minimal_stmt_depth("{ }");
  ASSERT_NE(minimal_block, 0u) << "\"{ }\" must parse at some budget";
  EXPECT_EQ(minimal_block, 3u)
      << "the deepest no-match arm (a declaration arm's two-layer "
         "probe) decides the dispatcher's minimal budget: at budget 2 "
         "the probe's second push aborts the parser before the block "
         "arm runs";
  const size_t minimal_nested = minimal_stmt_depth("{ { } }");
  ASSERT_NE(minimal_nested, 0u) << "\"{ { } }\" must parse at some budget";
  EXPECT_GT(minimal_nested, minimal_block)
      << "each nested block level must add guarded edges below the "
         "dispatcher";
  // End-to-end at the measured budget: "{ }" parses cleanly at depth
  // 3 through the dispatcher.
  parser_t *parser = make_parser("{ }");
  parser_set_max_depth(parser, minimal_block);
  node_t *node = read_stmt(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_STMT_BLOCK);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the struct declaration arm of the dispatcher: on
 * "struct point;" the empty arm refuses, the func_declar arm refuses
 * (wrong keyword), and the struct_declar arm matches — read_stmt
 * returns the NODE_TYPE_STMT_STRUCT_DECLAR node whose slot 0 holds
 * the wrapped NODE_TYPE_STRUCT_DECLAR (name "point" attached), the
 * ";" the unified rule left behind is consumed by the wrapper (the
 * whole statement is eaten), the span covers "struct point;" — the
 * wrapper's span ends on the ";" — and nothing is reported.
 */
TEST_F(TestReadStmt, StructDeclarArmTakesStructDeclaration) {
  parser_t *parser = make_parser("struct point;");
  node_t *node = read_stmt(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "'struct point;' must be statement-shaped via the struct "
         "declaration arm";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_STMT_STRUCT_DECLAR);
  const node_t *declar = node_get_child(node, 0);
  ASSERT_NE(declar, nullptr) << "the wrapped DECLAR node must be in slot 0";
  EXPECT_EQ(node_get_type(declar), NODE_TYPE_STRUCT_DECLAR);
  const node_t *name = node_get_child(declar, STRUCT_NAME);
  ASSERT_NE(name, nullptr);
  EXPECT_TRUE(location_is(node_get_location(name), "point"));
  EXPECT_EQ(vec_get_size(node_get_children(node)), 1u);
  EXPECT_TRUE(location_is(node_get_location(node), "struct point;"))
      << "the statement's span must run from 'struct' to the ';'";
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the wrapper must consume the ';' the rule left behind";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the cunion declaration arm of the dispatcher: on
 * "cunion u;" the earlier arms all refuse and the cunion_declar arm
 * matches — read_stmt returns the NODE_TYPE_STMT_CUNION_DECLAR node
 * wrapping the NODE_TYPE_CUNION_DECLAR node (name "u" attached) in
 * slot 0, the whole statement including the ";" is consumed, the
 * span covers "cunion u;", and nothing is reported — the mirror of
 * the struct arm.
 */
TEST_F(TestReadStmt, CunionDeclarArmTakesCunionDeclaration) {
  parser_t *parser = make_parser("cunion u;");
  node_t *node = read_stmt(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "'cunion u;' must be statement-shaped via the cunion "
         "declaration arm";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_STMT_CUNION_DECLAR);
  const node_t *declar = node_get_child(node, 0);
  ASSERT_NE(declar, nullptr);
  EXPECT_EQ(node_get_type(declar), NODE_TYPE_CUNION_DECLAR);
  const node_t *name = node_get_child(declar, CUNION_NAME);
  ASSERT_NE(name, nullptr);
  EXPECT_TRUE(location_is(node_get_location(name), "u"));
  EXPECT_EQ(vec_get_size(node_get_children(node)), 1u);
  EXPECT_TRUE(location_is(node_get_location(node), "cunion u;"));
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the wrapper must consume the ';' the rule left behind";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the declaration arms' fall-through leaves no cursor trace:
 * on "struct { x: i32; };" the struct_declar arm reads the full
 * STRUCT_IMPL node (a value, not a declaration), rewinds the cursor
 * to the entry position and deletes the node — and the block arm
 * then refuses the "struct", so the expr arm takes over and parses
 * the implementation as an expression statement. The result is a
 * NODE_TYPE_STMT_EXPR whose slot 0 holds the whole
 * NODE_TYPE_STRUCT_IMPL, the entire source including the ";" is
 * consumed, and nothing is reported — the refused arm's internal
 * consumption must be fully invisible (no net cursor shift, no
 * diagnostic, no leaked node; the counting allocator proves the
 * deleted IMPL subtree below).
 */
TEST_F(TestReadStmt, DeclarArmImplFallThroughReachesExprArm) {
  parser_t *parser = make_parser("struct { x: i32; };");
  node_t *node = read_stmt(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "an IMPL form must fall through the declaration arm to the "
         "expression arm and still parse as a statement";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_STMT_EXPR)
      << "the implementation is a value, so the expr arm must own it";
  const node_t *impl = node_get_child(node, 0);
  ASSERT_NE(impl, nullptr);
  EXPECT_EQ(node_get_type(impl), NODE_TYPE_STRUCT_IMPL);
  EXPECT_TRUE(location_is(node_get_location(impl), "struct { x: i32; }"))
      << "the refused struct arm's consumption must be rewound so the "
         "expr arm re-reads the same span";
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the expression statement must consume everything including "
         "the ';'";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "the refused declar arm must leave no diagnostic behind";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies all three declaration arms compose behind the dispatcher
 * through a caller-side loop over "cfunc f (x: i32): s32; struct
 * point; cunion u;": the first read_stmt returns the
 * STMT_CFUNC_DECLAR node, and after each caller-owned whitespace
 * skip the next call returns the STMT_STRUCT_DECLAR and
 * STMT_CUNION_DECLAR nodes in source order — three declaration kinds,
 * three dedicated wrapper types, everything consumed with zero
 * diagnostics, and no arm's probe disturbing the next statement's
 * first token.
 */
TEST_F(TestReadStmt, ThreeDeclarArmsComposeInCallerLoop) {
  parser_t *parser =
      make_parser("cfunc f (x: i32): s32; struct point; cunion u;");
  node_t *first = read_stmt(_allocator, parser);
  ASSERT_NE(first, nullptr);
  EXPECT_EQ(node_get_type(first), NODE_TYPE_STMT_CFUNC_DECLAR);
  parser_skip_whitespace(parser); // The caller's loop owns whitespace.
  node_t *second = read_stmt(_allocator, parser);
  ASSERT_NE(second, nullptr);
  EXPECT_EQ(node_get_type(second), NODE_TYPE_STMT_STRUCT_DECLAR);
  EXPECT_TRUE(location_is(node_get_location(second), "struct point;"));
  parser_skip_whitespace(parser);
  node_t *third = read_stmt(_allocator, parser);
  ASSERT_NE(third, nullptr);
  EXPECT_EQ(node_get_type(third), NODE_TYPE_STMT_CUNION_DECLAR);
  EXPECT_TRUE(location_is(node_get_location(third), "cunion u;"));
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the loop must consume all three declarations";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&third);
  delete_node(&second);
  delete_node(&first);
  delete_parser(&parser);
}

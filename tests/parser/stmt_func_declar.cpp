// Description: Unit tests for the function declaration statement rule
//              (src/parser/stmt_func_declar.c): read_stmt_func_declar
//              is the statement-layer claim of the unified cfunc
//              rule's declaration form — it delegates to read_cfunc,
//              filters for NODE_TYPE_CFUNC_DECLAR (the only form a
//              statement may absorb here), wraps the node in a
//              NODE_TYPE_STMT_CFUNC_DECLAR node (child slot
//              STMT_CFUNC_DECLAR_DECLAR) and consumes the ";" the
//              rule deliberately left behind. No terminator check is
//              needed: the DECLAR form is only labeled after a
//              passing ";" check, so the cursor is always parked on
//              the terminator when the wrapper gets the node. A
//              non-DECLAR form (TYPE via "->", IMPL via ": type {
//              body }") is not this statement's: the wrapper rewinds
//              the cursor to the entry position, deletes the node and
//              returns NULL so the other statement arms (the
//              expression arm owns both forms as values) can claim
//              the source. The counting allocator asserts every
//              parser/node/err block is released (delete_node +
//              delete_parser leak oracle) — in particular the deleted
//              fall-through nodes.
// Create: 2026-12-31
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/cfunc.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/stmt_func_declar.h"
#include "parser/token.h"
#include <cstdlib>
#include <string>

#include <gtest/gtest.h>

// The counting allocation hooks mirror the TestReadStmtEmpty fixture:
// every block is tracked so TearDown can assert every parser/node/err
// block was released (delete_node + delete_parser leak oracle).
class TestReadStmtFuncDeclar : public ::testing::Test {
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

  // Finds the minimal max_depth at which read_stmt_func_declar parses
  // @p src into a node (non-NULL on a non-aborted parser), scanning
  // budgets upward. Every scan iteration releases its parser and
  // node, so against the counting allocator this helper doubles as a
  // leak probe for every rejected budget below the minimum.
  size_t minimal_stmt_func_declar_depth(const char *src) {
    for (size_t depth = 1; depth <= 128u; depth++) {
      parser_t *parser = create_parser(_allocator, "test.clx", src);
      parser_set_max_depth(parser, depth);
      node_t *node = read_stmt_func_declar(_allocator, parser);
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

size_t TestReadStmtFuncDeclar::_live_blocks = 0;

/**
 * Verifies the canonical declaration statement: on
 * "cfunc f (x: i32): s32;" the unified rule produces the
 * NODE_TYPE_CFUNC_DECLAR node (cursor parked on the ";") and the
 * wrapper hands back a NODE_TYPE_STMT_CFUNC_DECLAR node holding that
 * declaration in STMT_CFUNC_DECLAR_DECLAR (slot 0), with the name
 * "f" still attached in the wrapped node's CFUNC_NAME slot, the ";"
 * consumed by the wrapper (the whole statement is eaten, no
 * terminator check needed), the statement's span running from
 * "cfunc" to the ";"'s end, and no diagnostics.
 */
TEST_F(TestReadStmtFuncDeclar, WrapsDeclarationAndConsumesSemicolon) {
  parser_t *parser = make_parser("cfunc f (x: i32): s32;");
  node_t *node = read_stmt_func_declar(_allocator, parser);
  ASSERT_NE(node, nullptr) << "the declaration statement must match";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_STMT_CFUNC_DECLAR);
  const node_t *declar = node_get_child(node, STMT_CFUNC_DECLAR_DECLAR);
  ASSERT_NE(declar, nullptr) << "the wrapped DECLAR node must be in slot 0";
  EXPECT_EQ(node_get_type(declar), NODE_TYPE_CFUNC_DECLAR);
  const node_t *name = node_get_child(declar, CFUNC_NAME);
  ASSERT_NE(name, nullptr);
  EXPECT_TRUE(location_is(node_get_location(name), "f"));
  EXPECT_EQ(vec_get_size(node_get_children(node)), 1u)
      << "the wrapper must hold exactly the declaration slot";
  EXPECT_TRUE(location_is(node_get_location(node), "cfunc f (x: i32): s32;"))
      << "the statement's span must run from 'cfunc' to the ';'";
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the wrapper must consume the ';' the unified rule left behind";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a well-formed declaration statement must not report";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the TYPE form's fall-through: on "cfunc ()->s32" the
 * unified rule returns a NODE_TYPE_CFUNC_TYPE node, which is not the
 * declaration form this statement absorbs, so the wrapper rewinds the
 * cursor to the entry position, deletes the node and returns NULL —
 * with the "cfunc" keyword visible again at slot 0 and no diagnostic
 * (the type is a legal value, just not this statement's).
 */
TEST_F(TestReadStmtFuncDeclar, TypeFormFallsThroughWithRewoundCursor) {
  parser_t *parser = make_parser("cfunc ()->s32");
  EXPECT_EQ(read_stmt_func_declar(_allocator, parser), nullptr)
      << "a function TYPE is not a declaration statement";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "the fall-through must rewind the cursor to the entry position";
  const token_t *keyword = parser_peek(parser, 0);
  ASSERT_NE(keyword, nullptr);
  EXPECT_TRUE(location_is(token_get_location(keyword), "cfunc"))
      << "the 'cfunc' keyword must be visible again for the other arms";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a refused form is not an error and must not report";
  delete_parser(&parser); // Leak oracle runs in TearDown.
}

/**
 * Verifies the IMPL form's fall-through: on "cfunc f (x: i32): s32 {
 * }" the unified rule returns a NODE_TYPE_CFUNC_IMPL node (a value
 * with a body block), so the wrapper rewinds the cursor and returns
 * NULL after deleting the node — the implementation form belongs to
 * the expression-statement arm, never to this wrapper.
 */
TEST_F(TestReadStmtFuncDeclar, ImplFormFallsThroughWithRewoundCursor) {
  parser_t *parser = make_parser("cfunc f (x: i32): s32 { }");
  EXPECT_EQ(read_stmt_func_declar(_allocator, parser), nullptr)
      << "a function implementation is not a declaration statement";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "the fall-through must rewind the cursor to the entry position";
  const token_t *keyword = parser_peek(parser, 0);
  ASSERT_NE(keyword, nullptr);
  EXPECT_TRUE(location_is(token_get_location(keyword), "cfunc"));
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "the cleanly parsed IMPL node carries no diagnostic to keep";
  delete_parser(&parser); // Leak oracle runs in TearDown.
}

/**
 * Verifies the no-match: on "struct point;" (a statement this rule
 * does not open) read_cfunc refuses the "struct" keyword, so the
 * wrapper returns NULL with the cursor untouched and nothing
 * reported — a no-match is a trial answer for the dispatcher's next
 * arm.
 */
TEST_F(TestReadStmtFuncDeclar, NoMatchOnOtherKeywordKeepsCursor) {
  parser_t *parser = make_parser("struct point;");
  EXPECT_EQ(read_stmt_func_declar(_allocator, parser), nullptr)
      << "only the \"cfunc\" keyword may open this statement rule";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "a no-match must not move the cursor";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the aborted entry short-circuit: after a rejected push
 * sets the abort flag, read_stmt_func_declar on "cfunc f (x: i32):
 * s32;" (a source that would otherwise match) returns NULL without
 * consuming any token and without reporting anything — the entry
 * probe must bail out before the delegation is ever reached, and the
 * sole diagnostic stays the depth guard's own.
 */
TEST_F(TestReadStmtFuncDeclar, AbortedEntryShortCircuitsWithoutConsuming) {
  parser_t *parser = make_parser("cfunc f (x: i32): s32;");
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_FALSE(parser_push_stack(parser, loc)) // depth 0: 0 + 1 >= 1
      << "the first push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_stmt_func_declar(_allocator, parser), nullptr)
      << "an aborted parser must short-circuit at the rule entry, even "
         "though the statement would otherwise match";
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
 * Verifies the depth budget covers the wrapper's whole two-layer
 * chain (the wrapper's own READ_NODE edge plus every guarded edge
 * inside the unified cfunc rule): the minimal budget for
 * "cfunc f (x: i32): s32;" is measured by a controlled upward scan
 * (never naively hardcoded), one unit below it the deepest push is
 * rejected and read_stmt_func_declar bubbles up as NULL with the
 * abort flag set and ONLY the depth guard's diagnostic — no cfunc
 * recovery message may follow the abort. The counting allocator's
 * TearDown oracle proves the half-built declaration (and the deleted
 * fall-through nodes from the scan below the minimum) leak nothing.
 */
TEST_F(TestReadStmtFuncDeclar, BelowMinimalDepthAbortsSilentlyLeakFree) {
  const size_t minimal =
      minimal_stmt_func_declar_depth("cfunc f (x: i32): s32;");
  ASSERT_NE(minimal, 0u)
      << "\"cfunc f (x: i32): s32;\" must parse at some budget";
  parser_t *parser = make_parser("cfunc f (x: i32): s32;");
  parser_set_max_depth(parser, minimal - 1u);
  EXPECT_EQ(read_stmt_func_declar(_allocator, parser), nullptr)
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
                    std::to_string(minimal - 1u) + ")")
                   .c_str());
  delete_parser(&parser); // Leak oracle runs in TearDown.
}

// Description: Unit tests for the struct declaration statement rule
//              (src/parser/stmt_struct_declar.c): read_stmt_struct_declar
//              is the statement-layer claim of the unified struct
//              rule's declaration form — it delegates to read_struct,
//              filters for NODE_TYPE_STRUCT_DECLAR (the only form a
//              statement may absorb here), wraps the node in a
//              NODE_TYPE_STMT_STRUCT_DECLAR node (child slot
//              STMT_STRUCT_DECLAR_DECLAR) and consumes the ";" the
//              rule deliberately left behind. No terminator check is
//              needed: the DECLAR form is only labeled after a
//              passing ";" check (the check is the dispatch
//              condition), so the cursor is always parked on the
//              terminator when the wrapper gets the node and EOF is
//              impossible there. An implementation form ("struct
//              name { ... }") is a value: the wrapper rewinds the
//              cursor, deletes the node and returns NULL so the
//              expression-statement arm can claim it. A declaration
//              node that already recovered internally (the nameless
//              "struct ;") keeps its own diagnostic and is wrapped
//              the same way. The counting allocator asserts every
//              parser/node/err block is released (delete_node +
//              delete_parser leak oracle) — in particular the deleted
//              fall-through nodes.
// Create: 2026-12-31
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/stmt_struct_declar.h"
#include "parser/struct.h"
#include "parser/token.h"
#include <cstdlib>
#include <string>

#include <gtest/gtest.h>

// The counting allocation hooks mirror the TestReadStmtEmpty fixture:
// every block is tracked so TearDown can assert every parser/node/err
// block was released (delete_node + delete_parser leak oracle).
class TestReadStmtStructDeclar : public ::testing::Test {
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

  // Finds the minimal max_depth at which read_stmt_struct_declar
  // parses @p src into a node (non-NULL on a non-aborted parser),
  // scanning budgets upward. Every scan iteration releases its parser
  // and node, so against the counting allocator this helper doubles
  // as a leak probe for every rejected budget below the minimum.
  size_t minimal_stmt_struct_declar_depth(const char *src) {
    for (size_t depth = 1; depth <= 128u; depth++) {
      parser_t *parser = create_parser(_allocator, "test.clx", src);
      parser_set_max_depth(parser, depth);
      node_t *node = read_stmt_struct_declar(_allocator, parser);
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

size_t TestReadStmtStructDeclar::_live_blocks = 0;

/**
 * Verifies the canonical declaration statement: on "struct point;"
 * the unified rule produces the NODE_TYPE_STRUCT_DECLAR node (cursor
 * parked on the ";") and the wrapper hands back a
 * NODE_TYPE_STMT_STRUCT_DECLAR node holding that declaration in
 * STMT_STRUCT_DECLAR_DECLAR (slot 0), with the name "point" still
 * attached in the wrapped node's STRUCT_NAME slot, the ";" consumed
 * by the wrapper (the whole statement is eaten, no terminator check
 * needed), the statement's span running from "struct" to the ";"'s
 * end, and no diagnostics.
 */
TEST_F(TestReadStmtStructDeclar, WrapsDeclarationAndConsumesSemicolon) {
  parser_t *parser = make_parser("struct point;");
  node_t *node = read_stmt_struct_declar(_allocator, parser);
  ASSERT_NE(node, nullptr) << "the declaration statement must match";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_STMT_STRUCT_DECLAR);
  const node_t *declar = node_get_child(node, STMT_STRUCT_DECLAR_DECLAR);
  ASSERT_NE(declar, nullptr) << "the wrapped DECLAR node must be in slot 0";
  EXPECT_EQ(node_get_type(declar), NODE_TYPE_STRUCT_DECLAR);
  const node_t *name = node_get_child(declar, STRUCT_NAME);
  ASSERT_NE(name, nullptr);
  EXPECT_TRUE(location_is(node_get_location(name), "point"));
  EXPECT_EQ(vec_get_size(node_get_children(node)), 1u)
      << "the wrapper must hold exactly the declaration slot";
  EXPECT_TRUE(location_is(node_get_location(node), "struct point;"))
      << "the statement's span must run from 'struct' to the ';'";
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the wrapper must consume the ';' the unified rule left behind";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a well-formed declaration statement must not report";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the implementation form's fall-through: on
 * "struct { x: i32; }" the unified rule returns a
 * NODE_TYPE_STRUCT_IMPL node (a value with a body), which is not the
 * declaration form this statement absorbs, so the wrapper rewinds the
 * cursor to the entry position, deletes the node and returns NULL —
 * with the "struct" keyword visible again at slot 0 and no
 * diagnostic, so the expression-statement arm can re-read the source
 * from its start.
 */
TEST_F(TestReadStmtStructDeclar, ImplFormFallsThroughWithRewoundCursor) {
  parser_t *parser = make_parser("struct { x: i32; }");
  EXPECT_EQ(read_stmt_struct_declar(_allocator, parser), nullptr)
      << "a struct implementation is a value, not a declaration "
         "statement";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "the fall-through must rewind the cursor to the entry position";
  const token_t *keyword = parser_peek(parser, 0);
  ASSERT_NE(keyword, nullptr);
  EXPECT_TRUE(location_is(token_get_location(keyword), "struct"))
      << "the 'struct' keyword must be visible again for the other arms";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "the cleanly parsed IMPL node carries no diagnostic to keep";
  delete_parser(&parser); // Leak oracle runs in TearDown.
}

/**
 * Verifies a NON-declaration recovery node also falls through (and
 * its diagnostic stays visible): on "struct s y" the unified rule
 * recovers from the missing "{" with a "missing '{' for struct"
 * diagnostic and returns a NODE_TYPE_STRUCT_IMPL node — the
 * undecidable form keeps the initial IMPL label — so the wrapper
 * rewinds and returns NULL exactly like the clean IMPL case, but the
 * already-reported diagnostic must remain in the parser (a cursor
 * rewind does not unreport). The "y" stays visible to the caller.
 */
TEST_F(TestReadStmtStructDeclar, RecoveryImplFallsThroughButKeepsDiagnostic) {
  parser_t *parser = make_parser("struct s y");
  EXPECT_EQ(read_stmt_struct_declar(_allocator, parser), nullptr)
      << "an IMPL-labeled recovery node is not a declaration either";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "the fall-through must rewind the cursor to the entry position";
  const token_t *keyword = parser_peek(parser, 0);
  ASSERT_NE(keyword, nullptr);
  EXPECT_TRUE(location_is(token_get_location(keyword), "struct"));
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "the unified rule's recovery diagnostic must survive the "
         "wrapper's rewind and node deletion";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing '{' for struct");
  delete_parser(&parser); // Leak oracle runs in TearDown.
}

/**
 * Verifies the nameless declaration is wrapped with its own
 * diagnostic preserved: on "struct ;" the unified rule reports
 * "missing name for struct declaration" and still returns the
 * NODE_TYPE_STRUCT_DECLAR node, so the wrapper treats it as any
 * other declaration — a NODE_TYPE_STMT_STRUCT_DECLAR node wrapping
 * the recovery node in slot 0, exactly one diagnostic (the rule's
 * own, never a wrapper one), the ";" consumed (position 3, the end
 * of the 3-token stream), and the statement's span covering
 * "struct ;".
 */
TEST_F(TestReadStmtStructDeclar, NamelessDeclarationIsWrappedWithDiagnostic) {
  parser_t *parser = make_parser("struct ;");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 3u)
      << "\"struct ;\" must lex to KEYWORD, WHITESPACE, SYMBOL";
  node_t *node = read_stmt_struct_declar(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the recovered declaration node must be wrapped, not refused";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_STMT_STRUCT_DECLAR);
  const node_t *declar = node_get_child(node, STMT_STRUCT_DECLAR_DECLAR);
  ASSERT_NE(declar, nullptr);
  EXPECT_EQ(node_get_type(declar), NODE_TYPE_STRUCT_DECLAR)
      << "the inner node keeps the declaration form despite the "
         "missing name";
  EXPECT_TRUE(location_is(node_get_location(node), "struct ;"))
      << "the statement's span must run from 'struct' to the ';'";
  EXPECT_EQ(parser_get_position(parser), 3u)
      << "the wrapper must consume the ';' even on the recovery node";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u)
      << "exactly the unified rule's missing-name diagnostic";
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "missing name for struct declaration");
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the no-match: on "cunion u;" (a statement this rule does
 * not open) read_struct refuses the "cunion" keyword, so the wrapper
 * returns NULL with the cursor untouched and nothing reported — a
 * no-match is a trial answer for the dispatcher's next arm.
 */
TEST_F(TestReadStmtStructDeclar, NoMatchOnOtherKeywordKeepsCursor) {
  parser_t *parser = make_parser("cunion u;");
  EXPECT_EQ(read_stmt_struct_declar(_allocator, parser), nullptr)
      << "only the \"struct\" keyword may open this statement rule";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "a no-match must not move the cursor";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the aborted entry short-circuit: after a rejected push
 * sets the abort flag, read_stmt_struct_declar on "struct point;" (a
 * source that would otherwise match) returns NULL without consuming
 * any token and without reporting anything — the entry probe must
 * bail out before the delegation is ever reached, and the sole
 * diagnostic stays the depth guard's own.
 */
TEST_F(TestReadStmtStructDeclar, AbortedEntryShortCircuitsWithoutConsuming) {
  parser_t *parser = make_parser("struct point;");
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_FALSE(parser_push_stack(parser, loc)) // depth 0: 0 + 1 >= 1
      << "the first push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_stmt_struct_declar(_allocator, parser), nullptr)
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
 * inside the unified struct rule, here the name-site identifier
 * edge): the minimal budget for "struct point;" is measured by a
 * controlled upward scan (never naively hardcoded), one unit below
 * it the deepest push is rejected and read_stmt_struct_declar
 * bubbles up as NULL with the abort flag set and ONLY the depth
 * guard's diagnostic — no struct recovery message may follow the
 * abort. The counting allocator's TearDown oracle proves the
 * half-built struct node (and the deleted fall-through nodes from
 * the scan below the minimum) leak nothing.
 */
TEST_F(TestReadStmtStructDeclar, BelowMinimalDepthAbortsSilentlyLeakFree) {
  const size_t minimal = minimal_stmt_struct_declar_depth("struct point;");
  ASSERT_NE(minimal, 0u) << "\"struct point;\" must parse at some budget";
  parser_t *parser = make_parser("struct point;");
  parser_set_max_depth(parser, minimal - 1u);
  EXPECT_EQ(read_stmt_struct_declar(_allocator, parser), nullptr)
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

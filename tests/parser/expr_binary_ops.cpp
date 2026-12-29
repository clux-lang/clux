// Description: Table-driven unit tests for the 31 per-operator binary
//              readers added around src/parser/expr_binary.c's levels[]
//              tables (src/parser/expr_add.c .. expr_xor_assign.c).
//              Every reader mirrors the read_expr_mul contract: it
//              short-circuits at the entry on an aborted parser, and
//              matches only its own SYMBOL token — on match exactly
//              that one token is consumed and a NODE_TYPE_EXPR_* node
//              with both operand slots (EXPR_BINARY_LEFT /
//              EXPR_BINARY_RIGHT) present but NULL is returned (the
//              operands belong to the precedence caller to chain in);
//              anything else (a neighbouring symbol sharing a prefix,
//              an identifier, an exhausted stream) is a no-match
//              returning NULL with the cursor untouched. The table
//              also cross-checks the lexer's new longest-match symbols
//              ("==", "!=", "<=", ">=", "&&=", "||=" lex as ONE token,
//              so e.g. read_expr_logical_and never sees "&&=" split
//              into "&&" + "=", and read_expr_logical_and_assign only
//              ever matches the fused "&&=" token).
// Create: 2026-12-29
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/expr_add.h"
#include "parser/expr_add_assign.h"
#include "parser/expr_and.h"
#include "parser/expr_and_assign.h"
#include "parser/expr_assign.h"
#include "parser/expr_binary.h"
#include "parser/expr_div.h"
#include "parser/expr_div_assign.h"
#include "parser/expr_eq.h"
#include "parser/expr_ge.h"
#include "parser/expr_gt.h"
#include "parser/expr_le.h"
#include "parser/expr_logical_and.h"
#include "parser/expr_logical_and_assign.h"
#include "parser/expr_logical_or.h"
#include "parser/expr_logical_or_assign.h"
#include "parser/expr_lt.h"
#include "parser/expr_mod.h"
#include "parser/expr_mod_assign.h"
#include "parser/expr_mul_assign.h"
#include "parser/expr_ne.h"
#include "parser/expr_not_assign.h"
#include "parser/expr_or.h"
#include "parser/expr_or_assign.h"
#include "parser/expr_shl.h"
#include "parser/expr_shl_assign.h"
#include "parser/expr_shr.h"
#include "parser/expr_shr_assign.h"
#include "parser/expr_sub.h"
#include "parser/expr_sub_assign.h"
#include "parser/expr_xor.h"
#include "parser/expr_xor_assign.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"
#include <cstdlib>
#include <string>

#include <gtest/gtest.h>

// One row per binary reader under test: the reader function, the exact
// operator text it must match, and the NODE_TYPE_EXPR_* node it must
// return on a match. read_expr_mul lives in expr_mul.cpp already and is
// deliberately not retested here.
struct binary_op_row_t {
  reader_fn_t reader;   /**< The reader under test. */
  const char *symbol;   /**< The operator text (a single lexer token). */
  node_type_t type;     /**< The node type a match must produce. */
};

// The 31 new binary readers, in op_names[] order (src/parser/expr_binary.c).
static const binary_op_row_t kBinaryOps[] = {
    {read_expr_add, "+", NODE_TYPE_EXPR_ADD},
    {read_expr_add_assign, "+=", NODE_TYPE_EXPR_ADD_ASSIGN},
    {read_expr_sub, "-", NODE_TYPE_EXPR_SUB},
    {read_expr_sub_assign, "-=", NODE_TYPE_EXPR_SUB_ASSIGN},
    {read_expr_mul_assign, "*=", NODE_TYPE_EXPR_MUL_ASSIGN},
    {read_expr_div, "/", NODE_TYPE_EXPR_DIV},
    {read_expr_div_assign, "/=", NODE_TYPE_EXPR_DIV_ASSIGN},
    {read_expr_mod, "%", NODE_TYPE_EXPR_MOD},
    {read_expr_mod_assign, "%=", NODE_TYPE_EXPR_MOD_ASSIGN},
    {read_expr_and, "&", NODE_TYPE_EXPR_AND},
    {read_expr_and_assign, "&=", NODE_TYPE_EXPR_AND_ASSIGN},
    {read_expr_xor, "^", NODE_TYPE_EXPR_XOR},
    {read_expr_xor_assign, "^=", NODE_TYPE_EXPR_XOR_ASSIGN},
    {read_expr_or, "|", NODE_TYPE_EXPR_OR},
    {read_expr_or_assign, "|=", NODE_TYPE_EXPR_OR_ASSIGN},
    {read_expr_logical_and, "&&", NODE_TYPE_EXPR_LOGICAL_AND},
    {read_expr_logical_and_assign, "&&=", NODE_TYPE_EXPR_LOGICAL_AND_ASSIGN},
    {read_expr_logical_or, "||", NODE_TYPE_EXPR_LOGICAL_OR},
    {read_expr_logical_or_assign, "||=", NODE_TYPE_EXPR_LOGICAL_OR_ASSIGN},
    {read_expr_not_assign, "~=", NODE_TYPE_EXPR_NOT_ASSIGN},
    {read_expr_shl, "<<", NODE_TYPE_EXPR_SHL},
    {read_expr_shl_assign, "<<=", NODE_TYPE_EXPR_SHL_ASSIGN},
    {read_expr_shr, ">>", NODE_TYPE_EXPR_SHR},
    {read_expr_shr_assign, ">>=", NODE_TYPE_EXPR_SHR_ASSIGN},
    {read_expr_lt, "<", NODE_TYPE_EXPR_LT},
    {read_expr_le, "<=", NODE_TYPE_EXPR_LE},
    {read_expr_gt, ">", NODE_TYPE_EXPR_GT},
    {read_expr_ge, ">=", NODE_TYPE_EXPR_GE},
    {read_expr_eq, "==", NODE_TYPE_EXPR_EQ},
    {read_expr_ne, "!=", NODE_TYPE_EXPR_NE},
    {read_expr_assign, "=", NODE_TYPE_EXPR_ASSIGN},
};

// One cross-check row: @p reader must NOT match the stream @p src
// (which begins with a neighbouring operator token sharing a prefix
// with the reader's own operator), and must leave the cursor and the
// diagnostic vector untouched.
struct adjacent_reject_row_t {
  reader_fn_t reader; /**< The reader that must reject. */
  const char *src;    /**< Source whose first token is NOT the reader's. */
};

// Neighbouring-symbol cross-checks: shorter prefixes ("<" vs "<=",
// "&&" vs "&&=", "&&=" vs "&&" ...) and sibling compound tokens must
// never satisfy a reader whose exact operator differs.
static const adjacent_reject_row_t kAdjacentRejects[] = {
    {read_expr_le, "<a"},
    {read_expr_lt, "<=a"},
    {read_expr_eq, "=a"},
    {read_expr_assign, "==a"},
    {read_expr_ge, ">a"},
    {read_expr_gt, ">=a"},
    {read_expr_ne, "=a"},
    {read_expr_add, "+=a"},
    {read_expr_add_assign, "+a"},
    {read_expr_sub, "-=a"},
    {read_expr_sub_assign, "-a"},
    {read_expr_mul_assign, "*a"},
    {read_expr_div, "/=a"},
    {read_expr_div_assign, "/a"},
    {read_expr_mod, "%=a"},
    {read_expr_mod_assign, "%a"},
    {read_expr_and, "&=a"},
    {read_expr_and, "&&a"},
    {read_expr_and, "&&=a"},
    {read_expr_and_assign, "&a"},
    {read_expr_and_assign, "&&a"},
    {read_expr_and_assign, "&&=a"},
    {read_expr_logical_and, "&a"},
    {read_expr_logical_and, "&=a"},
    {read_expr_logical_and, "&&=a"},
    {read_expr_logical_and_assign, "&a"},
    {read_expr_logical_and_assign, "&=a"},
    {read_expr_logical_and_assign, "&&a"},
    {read_expr_or, "|=a"},
    {read_expr_or, "||a"},
    {read_expr_or, "||=a"},
    {read_expr_or_assign, "|a"},
    {read_expr_logical_or, "|a"},
    {read_expr_logical_or, "|=a"},
    {read_expr_logical_or, "||=a"},
    {read_expr_logical_or_assign, "|a"},
    {read_expr_logical_or_assign, "|=a"},
    {read_expr_logical_or_assign, "||a"},
    {read_expr_xor, "^=a"},
    {read_expr_xor_assign, "^a"},
    {read_expr_shl, "<<=a"},
    {read_expr_shl, "<a"},
    {read_expr_shl_assign, "<<a"},
    {read_expr_shr, ">>=a"},
    {read_expr_shr, ">a"},
    {read_expr_shr_assign, ">>a"},
    {read_expr_not_assign, "~a"},
};

// The counting allocation hooks mirror the TestReadExprBinary fixture:
// every block is tracked so TearDown can assert every parser/node/err
// block was released (delete_node + delete_parser leak oracle).
// Freeing every matched node proves each reader's node is standalone
// (both operand slots empty, no borrowed operands).
class TestReadExprBinaryOp : public ::testing::Test {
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

size_t TestReadExprBinaryOp::_live_blocks = 0;

/**
 * Verifies, for every one of the 31 new readers, the match contract on
 * "<op>a" (2 tokens: SYMBOL + IDENTIFIER): the reader returns a
 * NODE_TYPE_EXPR_* node of its own kind spanning exactly its operator
 * text, with both operand slots present but NULL (EXPR_BINARY_LEFT and
 * EXPR_BINARY_RIGHT — the operands around the operator belong to the
 * precedence caller), exactly the operator token is consumed (position
 * 1, the 'a' stays for the caller), and nothing is reported.
 */
TEST_F(TestReadExprBinaryOp, EveryOperatorMatchesAndConsumesOnlyItsToken) {
  for (const auto &row : kBinaryOps) {
    const std::string src = std::string(row.symbol) + "a";
    parser_t *parser = make_parser(src.c_str());
    ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
        << "operator: " << row.symbol
        << " — the operator and 'a' must be exactly 2 tokens";
    ASSERT_TRUE(parser_check(parser, 0, TOKEN_TYPE_SYMBOL, row.symbol))
        << "precondition, operator: " << row.symbol
        << " — the first token must be the exact operator symbol";
    node_t *node = row.reader(_allocator, parser);
    ASSERT_NE(node, nullptr) << "own operator must match: " << row.symbol;
    EXPECT_EQ(node_get_type(node), row.type)
        << "a match must produce the reader's own node kind: "
        << row.symbol;
    EXPECT_TRUE(location_is(node_get_location(node), row.symbol))
        << "the node's span must cover exactly the operator token: "
        << row.symbol;
    EXPECT_EQ(vec_get_size(node_get_children(node)), 2u)
        << "both operand slots must exist (created as NULL holes): "
        << row.symbol;
    EXPECT_EQ(node_get_child(node, EXPR_BINARY_LEFT), nullptr)
        << "the left slot must stay empty: " << row.symbol;
    EXPECT_EQ(node_get_child(node, EXPR_BINARY_RIGHT), nullptr)
        << "the right slot must stay empty: " << row.symbol;
    EXPECT_EQ(parser_get_position(parser), 1u)
        << "a match must consume exactly the operator (1 token): "
        << row.symbol;
    EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u) << row.symbol;
    delete_node(&node);
    delete_parser(&parser);
  }
}

/**
 * Verifies, for every one of the 31 new readers, the no-match on an
 * IDENTIFIER at the cursor: on "abc" the reader returns NULL, the
 * cursor stays at slot 0, and nothing is reported — a binary reader
 * opens only on its own operator token.
 */
TEST_F(TestReadExprBinaryOp, EveryOperatorRejectsIdentifierWithZeroConsume) {
  for (const auto &row : kBinaryOps) {
    parser_t *parser = make_parser("abc");
    ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
    EXPECT_EQ(row.reader(_allocator, parser), nullptr)
        << "an identifier must not match: " << row.symbol;
    EXPECT_EQ(parser_get_position(parser), 0u)
        << "a no-match must not move the cursor: " << row.symbol;
    EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
        << "a no-match must not report: " << row.symbol;
    delete_parser(&parser);
  }
}

/**
 * Verifies the neighbouring-symbol isolation for every adjacent-reject
 * row: a reader never matches a stream whose first token is a
 * neighbouring operator sharing a prefix with its own ("<" vs "<=",
 * "&&" vs "&&=", "&&=" vs "&&", "=="/"=" ...). The lexer's
 * longest-match guarantees such prefixes lex as ONE token, so the
 * reader sees a single token whose exact text differs from its
 * operator: it returns NULL, the cursor stays at 0, and nothing is
 * reported — operators never steal each other's prefixes.
 */
TEST_F(TestReadExprBinaryOp, AdjacentSymbolsDoNotCrossMatch) {
  for (const auto &row : kAdjacentRejects) {
    parser_t *parser = make_parser(row.src);
    EXPECT_EQ(row.reader(_allocator, parser), nullptr)
        << "a neighbouring operator must not match: " << row.src;
    EXPECT_EQ(parser_get_position(parser), 0u)
        << "a no-match must not move the cursor: " << row.src;
    EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
        << "a no-match must not report: " << row.src;
    delete_parser(&parser);
  }
}

/**
 * Verifies, for every one of the 31 new readers, the no-match at an
 * exhausted stream: with the cursor clamped to the token count
 * (peek(0) NULL), the reader returns NULL without crashing and the
 * cursor stays at the clamped position.
 */
TEST_F(TestReadExprBinaryOp, EveryOperatorRejectsExhaustedStream) {
  for (const auto &row : kBinaryOps) {
    parser_t *parser = make_parser(row.symbol);
    ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
        << "operator alone must lex to 1 token: " << row.symbol;
    parser_next(parser, SIZE_MAX); // Clamp the cursor to the token count.
    const size_t clamped = parser_get_position(parser);
    EXPECT_EQ(parser_peek(parser, 0), nullptr)
        << "precondition: the stream must be exhausted: " << row.symbol;
    EXPECT_EQ(row.reader(_allocator, parser), nullptr)
        << "an exhausted stream must not match: " << row.symbol;
    EXPECT_EQ(parser_get_position(parser), clamped)
        << "the cursor must stay at the clamped position: " << row.symbol;
    EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u) << row.symbol;
    delete_parser(&parser);
  }
}

/**
 * Verifies, for every one of the 31 new readers, the aborted entry
 * short-circuit: after a rejected push sets the abort flag, the reader
 * on "<op>a" (which would otherwise match and consume its operator)
 * returns NULL without consuming any token and without adding any
 * diagnostic — the entry probe must bail out before the match branch
 * is ever reached; the sole diagnostic remains the depth guard's own.
 */
TEST_F(TestReadExprBinaryOp, EveryOperatorShortCircuitsWhenAborted) {
  for (const auto &row : kBinaryOps) {
    const std::string src = std::string(row.symbol) + "a";
    parser_t *parser = make_parser(src.c_str());
    ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 2u)
        << "operator: " << row.symbol;
    parser_set_max_depth(parser, 1);
    const token_t *token = parser_peek(parser, 0);
    ASSERT_NE(token, nullptr) << "operator: " << row.symbol;
    const location_t *loc = token_get_location(token);
    ASSERT_FALSE(parser_push_stack(parser, loc))  // depth 0: 0 + 1 >= 1
        << "the first push at max_depth 1 must trip the guard: "
        << row.symbol;
    ASSERT_TRUE(parser_is_aborted(parser)) << "operator: " << row.symbol;
    EXPECT_EQ(row.reader(_allocator, parser), nullptr)
        << "an aborted parser must short-circuit at the entry, even "
           "though the operator would otherwise match: "
        << row.symbol;
    EXPECT_EQ(parser_get_position(parser), 0u)
        << "the aborted short-circuit must not consume any token: "
        << row.symbol;
    const vec_t *diags = parser_get_diags(parser);
    ASSERT_EQ(vec_get_size(diags), 1u)
        << "no secondary diagnostic may join the guard's own: "
        << row.symbol;
    err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
    ASSERT_NE(err, nullptr);
    EXPECT_STREQ(err_get_message(err),
                 "expression nesting is too deep (limit is 1)")
        << "the sole diagnostic must be the depth one: " << row.symbol;
    delete_parser(&parser);
  }
}

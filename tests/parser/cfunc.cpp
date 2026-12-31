// Description: Unit tests for the unified function rule
//              (src/parser/cfunc.c): read_cfunc reads the shared
//              permissive prefix "cfunc [name] ( args )" and only then
//              dispatches on the trailing token — "->" yields
//              NODE_TYPE_CFUNC_TYPE, ":" type ";" yields
//              NODE_TYPE_CFUNC_DECLAR (the ";" is deliberately left
//              for the statement layer), ":" type "{...}" yields
//              NODE_TYPE_CFUNC_IMPL (the body comes from
//              read_stmt_block in the CFUNC_BODY slot). Slot layout
//              under test: CFUNC_TYPE = 0 (return/parameter type),
//              CFUNC_NAME = 1 (optional identifier), CFUNC_BODY = 2
//              (IMPL-only block), CFUNC_ARG0 + i = 3 + i (the i-th
//              parameter: a named NODE_TYPE_ARGUMENT from
//              read_argument, or an anonymous type expression from
//              read_expr_prefix). Post-hoc checks: the TYPE branch
//              forbids a name ("'name' is not allowed in 'cfunc'
//              type") and named parameters ("unexpected parameter
//              definition"); the DECLAR/IMPL branches forbid
//              non-ARGUMENT parameters. Recovery diagnostics:
//              "missing '('", "missing ')'", "missing return type for
//              function type declaration", "missing return type for
//              function declaration", "missing '{'", "missing ':'".
//              A depth abort bubbles up as NULL through READ_NODE_KEEP
//              without a mid-state diagnostic, and the partially
//              built node is released (leak oracle).
// Create: 2026-12-31
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/argument.h"
#include "parser/cfunc.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"
#include <cstdlib>
#include <string>

#include <gtest/gtest.h>

// The counting allocation hooks mirror the TestReadCunionImpl fixture:
// every block is tracked so TearDown can assert every parser/node/err
// block was released (delete_node + delete_parser leak oracle).
class TestReadCfunc : public ::testing::Test {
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

  // Finds the minimal max_depth at which read_cfunc parses @p src
  // into a node (non-NULL on a non-aborted parser), scanning budgets
  // upward. Every scan iteration releases its parser and node, so
  // against the counting allocator this helper doubles as a leak
  // probe for every rejected budget below the minimum.
  size_t minimal_cfunc_depth(const char *src) {
    for (size_t depth = 1; depth <= 128u; depth++) {
      parser_t *parser = create_parser(_allocator, "test.clx", src);
      parser_set_max_depth(parser, depth);
      node_t *node = read_cfunc(_allocator, parser);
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

size_t TestReadCfunc::_live_blocks = 0;

// ---------------------------------------------------------------------------
// TYPE branch: "cfunc ( params ) -> type"
// ---------------------------------------------------------------------------

/**
 * Verifies the minimal function type: on "cfunc ()->i32" the rule
 * yields a NODE_TYPE_CFUNC_TYPE node whose CFUNC_TYPE slot (0) holds
 * the return type "i32", whose CFUNC_NAME slot (1) stays empty, with
 * no parameter slots, the span covering the whole text, everything
 * consumed, and no diagnostics. Also pins that "->" is lexed as a
 * single SYMBOL token (the dispatch arm could not work otherwise).
 */
TEST_F(TestReadCfunc, TypeBranchEmptyParsArrowType) {
  parser_t *parser = make_parser("cfunc ()->i32");
  node_t *node = read_cfunc(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the 'cfunc' keyword at the cursor must match";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_CFUNC_TYPE);
  const node_t *type = node_get_child(node, CFUNC_TYPE);
  ASSERT_NE(type, nullptr) << "the return type 'i32' must sit in slot 0";
  EXPECT_TRUE(location_is(node_get_location(type), "i32"));
  EXPECT_EQ(node_get_child(node, CFUNC_NAME), nullptr)
      << "no name is given, so the name slot must stay empty";
  EXPECT_EQ(node_get_child(node, CFUNC_ARG0), nullptr)
      << "an empty parameter list leaves no argument slot";
  EXPECT_EQ(vec_get_size(node_get_children(node)), 2u)
      << "the node must hold the return-type slot plus the "
         "explicitly-cleared name hole";
  EXPECT_TRUE(location_is(node_get_location(node), "cfunc ()->i32"));
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the whole function type must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies anonymous type parameters on the TYPE branch: on
 * "cfunc (i32, u8)->s32" both parameter positions fail read_argument
 * (no ":" follows an identifier) and fall back to read_expr_prefix,
 * so slots CFUNC_ARG0 and CFUNC_ARG0+1 hold the anonymous type
 * expressions "i32" and "u8" (neither a NODE_TYPE_ARGUMENT), the
 * return type "s32" sits in slot 0, slots 1 and 2 stay empty, the
 * whole text is consumed and no diagnostic is reported (anonymous
 * parameters are the legal shape for a function type).
 */
TEST_F(TestReadCfunc, TypeBranchAnonymousParamsStayLegal) {
  parser_t *parser = make_parser("cfunc (i32, u8)->s32");
  node_t *node = read_cfunc(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_CFUNC_TYPE);
  const char *param_names[2] = {"i32", "u8"};
  for (size_t idx = 0; idx < 2u; idx++) {
    const node_t *param = node_get_child(node, CFUNC_ARG0 + idx);
    ASSERT_NE(param, nullptr) << "parameter " << idx << " must be kept";
    EXPECT_NE(node_get_type(param), NODE_TYPE_ARGUMENT)
        << "a parameter without \"name:\" must stay anonymous";
    EXPECT_TRUE(location_is(node_get_location(param), param_names[idx]))
        << "parameter " << idx << " must keep its source order";
  }
  EXPECT_EQ(node_get_child(node, CFUNC_ARG0 + 2), nullptr)
      << "two parameters must leave no third slot";
  const node_t *type = node_get_child(node, CFUNC_TYPE);
  ASSERT_NE(type, nullptr);
  EXPECT_TRUE(location_is(node_get_location(type), "s32"));
  EXPECT_EQ(node_get_child(node, CFUNC_NAME), nullptr);
  EXPECT_EQ(node_get_child(node, CFUNC_BODY), nullptr);
  EXPECT_EQ(vec_get_size(node_get_children(node)), 5u)
      << "the node must hold slots 0 and 3..4 (holes 1-2 included)";
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)));
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the TYPE branch's post-hoc name ban: on
 * "cfunc f (i32)->s32" the name "f" is permissively read into
 * CFUNC_NAME, but after the "->" dispatch the rule reports exactly one
 * "'name' is not allowed in 'cfunc' type" diagnostic located at the
 * name, while still returning the NODE_TYPE_CFUNC_TYPE node with the
 * return type attached in slot 0 and the name kept in slot 1 (the
 * caller decides what to do with the recovery node).
 */
TEST_F(TestReadCfunc, TypeBranchWithNameReportedAfterDispatch) {
  parser_t *parser = make_parser("cfunc f (i32)->s32");
  node_t *node = read_cfunc(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the post-hoc check reports but must not swallow the node";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_CFUNC_TYPE);
  const node_t *type = node_get_child(node, CFUNC_TYPE);
  ASSERT_NE(type, nullptr);
  EXPECT_TRUE(location_is(node_get_location(type), "s32"));
  const node_t *name = node_get_child(node, CFUNC_NAME);
  ASSERT_NE(name, nullptr);
  EXPECT_TRUE(location_is(node_get_location(name), "f"));
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "'name' is not allowed in 'cfunc' type");
  EXPECT_TRUE(location_is(err_get_location(err), "f"))
      << "the diagnostic must point at the offending name";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the TYPE branch's post-hoc named-parameter ban: on
 * "cfunc (x: i32)->s32" the parameter parses as a NODE_TYPE_ARGUMENT
 * (read_argument's "name: type" shape), but the TYPE branch demands
 * anonymous parameter types, so the rule reports exactly one
 * "unexpected parameter definition" diagnostic located at the
 * parameter while still returning the typed node.
 */
TEST_F(TestReadCfunc, TypeBranchWithNamedParamReportedAfterDispatch) {
  parser_t *parser = make_parser("cfunc (x: i32)->s32");
  node_t *node = read_cfunc(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_CFUNC_TYPE);
  const node_t *param = node_get_child(node, CFUNC_ARG0);
  ASSERT_NE(param, nullptr);
  EXPECT_EQ(node_get_type(param), NODE_TYPE_ARGUMENT)
      << "the named parameter must have been read by read_argument";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "unexpected parameter definition");
  EXPECT_TRUE(location_is(err_get_location(err), "x: i32"))
      << "the diagnostic must point at the offending parameter";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the TYPE branch's missing-return-type recovery: on
 * "cfunc ()->" the "->" is consumed but read_expr_prefix fails at the
 * end of the stream, so the rule rewinds to just after the "->" and
 * reports exactly one "missing return type for function type
 * declaration" diagnostic while still returning the node (which keeps
 * its NODE_TYPE_CFUNC_TYPE creation type and the empty return-type
 * slot).
 */
TEST_F(TestReadCfunc, TypeBranchMissingReturnTypeReports) {
  parser_t *parser = make_parser("cfunc ()->");
  node_t *node = read_cfunc(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the consumed keyword guarantees progress, so "
         "the node must be returned";
  EXPECT_EQ(node_get_type(node), NODE_TYPE_CFUNC_TYPE);
  EXPECT_EQ(node_get_child(node, CFUNC_TYPE), nullptr)
      << "no return type parsed, so slot 0 must stay empty";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(
      err_get_message(err),
      "missing return type for function type declaration");
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the cursor must rewind to just after the consumed '->' "
         "(the stream's end)";
  delete_node(&node);
  delete_parser(&parser);
}

// ---------------------------------------------------------------------------
// DECLAR branch: "cfunc [name] ( params ) : type" with ";" left over
// ---------------------------------------------------------------------------

/**
 * Verifies the DECLAR form: on "cfunc f (x: i32): s32;" the rule
 * yields a NODE_TYPE_CFUNC_DECLAR node with the name "f" in slot 1,
 * the named parameter (a NODE_TYPE_ARGUMENT with its own name/type
 * slots) in slot 3 and the return type "s32" in slot 0. The ";" is
 * deliberately NOT consumed: the cursor stops right before it and
 * parser_peek shows the ";" — the statement layer owns the
 * terminator. No diagnostic is reported and the span ends on the
 * return type.
 */
TEST_F(TestReadCfunc, DeclarBranchStopsBeforeSemicolon) {
  parser_t *parser = make_parser("cfunc f (x: i32): s32;");
  node_t *node = read_cfunc(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_CFUNC_DECLAR);
  const node_t *name = node_get_child(node, CFUNC_NAME);
  ASSERT_NE(name, nullptr);
  EXPECT_TRUE(location_is(node_get_location(name), "f"));
  const node_t *param = node_get_child(node, CFUNC_ARG0);
  ASSERT_NE(param, nullptr);
  EXPECT_EQ(node_get_type(param), NODE_TYPE_ARGUMENT);
  const node_t *param_name = node_get_child(param, ARGUMENT_NAME);
  ASSERT_NE(param_name, nullptr);
  EXPECT_TRUE(location_is(node_get_location(param_name), "x"));
  const node_t *param_type = node_get_child(param, ARGUMENT_TYPE);
  ASSERT_NE(param_type, nullptr);
  EXPECT_TRUE(location_is(node_get_location(param_type), "i32"));
  const node_t *type = node_get_child(node, CFUNC_TYPE);
  ASSERT_NE(type, nullptr);
  EXPECT_TRUE(location_is(node_get_location(type), "s32"));
  EXPECT_TRUE(location_is(node_get_location(node), "cfunc f (x: i32): s32"))
      << "the span must end on the return type — not on the ';'";
  const token_t *next = parser_peek(parser, 0);
  ASSERT_NE(next, nullptr);
  EXPECT_EQ(token_get_type(next), TOKEN_TYPE_SYMBOL);
  EXPECT_TRUE(location_is(token_get_location(next), ";"))
      << "the ';' must stay unconsumed for the statement layer";
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)) - 1u)
      << "the cursor must stop exactly on the ';' token";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a well-formed DECLAR must not report";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the DECLAR branch's non-ARGUMENT parameter ban with a
 * mixed list: on "cfunc f (x: i32, s32): s32;" the first parameter
 * reads as a NODE_TYPE_ARGUMENT but the second ("s32", no "name:" form)
 * is an anonymous type expression, so the post-dispatch check reports
 * exactly one "unexpected parameter definition" diagnostic located at
 * the offending second parameter while still returning the
 * NODE_TYPE_CFUNC_DECLAR node with the first parameter kept.
 */
TEST_F(TestReadCfunc, DeclarBranchMixedParamsReportedAfterDispatch) {
  parser_t *parser = make_parser("cfunc f (x: i32, s32): s32;");
  node_t *node = read_cfunc(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_CFUNC_DECLAR);
  const node_t *first = node_get_child(node, CFUNC_ARG0);
  ASSERT_NE(first, nullptr);
  EXPECT_EQ(node_get_type(first), NODE_TYPE_ARGUMENT)
      << "the legal named parameter must have been gathered";
  const node_t *second = node_get_child(node, CFUNC_ARG0 + 1);
  ASSERT_NE(second, nullptr);
  EXPECT_NE(node_get_type(second), NODE_TYPE_ARGUMENT)
      << "the anonymous parameter must be the offending one";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "unexpected parameter definition");
  EXPECT_TRUE(location_is(err_get_location(err), "s32"))
      << "the diagnostic must point at the anonymous parameter";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the DECLAR branch's missing-return-type recovery: on
 * "cfunc f (): ;" the ":" is consumed but read_expr_prefix fails at
 * the ";", so the rule rewinds to just after the ":" and reports
 * exactly one "missing return type for function declaration"
 * diagnostic while still returning the node.
 */
TEST_F(TestReadCfunc, DeclarBranchMissingReturnTypeReports) {
  parser_t *parser = make_parser("cfunc f (): ;");
  node_t *node = read_cfunc(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_child(node, CFUNC_TYPE), nullptr)
      << "no return type parsed, so slot 0 must stay empty";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err),
               "missing return type for function declaration");
  const token_t *offending = parser_peek(parser, 1);
  ASSERT_NE(offending, nullptr);
  EXPECT_TRUE(location_is(token_get_location(offending), ";"))
      << "the ';' that failed the type probe must stay visible";
  delete_node(&node);
  delete_parser(&parser);
}

// ---------------------------------------------------------------------------
// IMPL branch: "cfunc [name] ( params ) : type { body }"
// ---------------------------------------------------------------------------

/**
 * Verifies the IMPL form: on "cfunc f (x: i32): s32 { }" the rule
 * yields a NODE_TYPE_CFUNC_IMPL node with the return type "s32" in
 * slot 0, the name "f" in slot 1, the body — a full read_stmt_block
 * product of type NODE_TYPE_STMT_BLOCK — in the CFUNC_BODY slot (2)
 * and the named parameter in slot 3; the span covers the whole text
 * through the "}", everything is consumed, and no diagnostic is
 * reported.
 */
TEST_F(TestReadCfunc, ImplBranchAttachesStmtBlockBody) {
  parser_t *parser = make_parser("cfunc f (x: i32): s32 { }");
  node_t *node = read_cfunc(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_CFUNC_IMPL);
  const node_t *type = node_get_child(node, CFUNC_TYPE);
  ASSERT_NE(type, nullptr);
  EXPECT_TRUE(location_is(node_get_location(type), "s32"));
  const node_t *name = node_get_child(node, CFUNC_NAME);
  ASSERT_NE(name, nullptr);
  EXPECT_TRUE(location_is(node_get_location(name), "f"));
  const node_t *body = node_get_child(node, CFUNC_BODY);
  ASSERT_NE(body, nullptr) << "the body must sit in the CFUNC_BODY slot";
  EXPECT_EQ(node_get_type(body), NODE_TYPE_STMT_BLOCK)
      << "the body must be a full read_stmt_block product";
  const node_t *param = node_get_child(node, CFUNC_ARG0);
  ASSERT_NE(param, nullptr);
  EXPECT_EQ(node_get_type(param), NODE_TYPE_ARGUMENT);
  EXPECT_TRUE(location_is(node_get_location(node),
                          "cfunc f (x: i32): s32 { }"))
      << "the span must run from the keyword to the closing brace";
  EXPECT_EQ(parser_get_position(parser),
            vec_get_size(parser_get_tokens(parser)))
      << "the whole implementation including the '}' must be consumed";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the IMPL branch's non-ARGUMENT parameter ban: on
 * "cfunc f (s32): s32 { }" the anonymous parameter "s32" survives the
 * permissive prefix but fails the post-dispatch check, so exactly one
 * "unexpected parameter definition" diagnostic is reported while the
 * NODE_TYPE_CFUNC_IMPL node — body already attached and span extended
 * through the "}" — is still returned.
 */
TEST_F(TestReadCfunc, ImplBranchNonArgumentParamReportedAfterDispatch) {
  parser_t *parser = make_parser("cfunc f (s32): s32 { }");
  node_t *node = read_cfunc(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_CFUNC_IMPL);
  const node_t *body = node_get_child(node, CFUNC_BODY);
  ASSERT_NE(body, nullptr)
      << "the body read before the check must stay attached";
  EXPECT_EQ(node_get_type(body), NODE_TYPE_STMT_BLOCK);
  EXPECT_TRUE(location_is(node_get_location(node),
                          "cfunc f (s32): s32 { }"))
      << "the span must still cover through the closing brace";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "unexpected parameter definition");
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the IMPL branch's missing-brace recovery: on
 * "cfunc f (): s32 x" the return type parses but the lookahead is the
 * identifier "x" (neither ";" nor "{"), so the rule rewinds to just
 * after the return type and reports exactly one "missing '{'"
 * diagnostic while still returning the node with the return type
 * attached; the offending "x" stays visible to the caller.
 */
TEST_F(TestReadCfunc, ImplBranchMissingOpenBraceReports) {
  parser_t *parser = make_parser("cfunc f (): s32 x");
  node_t *node = read_cfunc(_allocator, parser);
  ASSERT_NE(node, nullptr);
  const node_t *type = node_get_child(node, CFUNC_TYPE);
  ASSERT_NE(type, nullptr)
      << "the return type read before the failure must stay";
  EXPECT_TRUE(location_is(node_get_location(type), "s32"));
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing '{'");
  const token_t *offending = parser_peek(parser, 1);
  ASSERT_NE(offending, nullptr);
  EXPECT_TRUE(location_is(token_get_location(offending), "x"))
      << "the 'x' that failed the '{' check must stay visible";
  delete_node(&node);
  delete_parser(&parser);
}

// ---------------------------------------------------------------------------
// Shared-prefix recovery: missing '(' / missing ')'
// ---------------------------------------------------------------------------

/**
 * Verifies the missing-'(' recovery when something else follows the
 * keyword: on "cfunc ->i32" the "->" lookahead neither opens the name
 * branch nor matches "(", so the rule reports exactly one "missing
 * '('" diagnostic, spans just "cfunc", rewinds the cursor to just
 * after the keyword (before the skipped whitespace), and still
 * returns the node.
 */
TEST_F(TestReadCfunc, MissingOpenParenAfterKeywordReports) {
  parser_t *parser = make_parser("cfunc ->i32");
  node_t *node = read_cfunc(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "error recovery: the consumed keyword guarantees progress";
  EXPECT_TRUE(location_is(node_get_location(node), "cfunc"))
      << "the recovery span must cover the keyword only";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing '('");
  EXPECT_EQ(parser_get_position(parser), 1u)
      << "the cursor must rewind to just after the keyword";
  const token_t *offending = parser_peek(parser, 1);
  ASSERT_NE(offending, nullptr);
  EXPECT_TRUE(location_is(token_get_location(offending), "->"))
      << "the '->' that failed the '(' check must stay visible";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the missing-'(' recovery at end of stream right after the
 * keyword: on "cfunc" (the keyword is the last token, peek beyond it
 * NULL) the name branch must not dereference the NULL lookahead — the
 * rule reports "missing '(' " without crashing, leaves the name slot
 * empty and still returns the node with the cursor just after the
 * keyword. Regression nail for the NULL-peek guard.
 */
TEST_F(TestReadCfunc, MissingOpenParenAtEndOfStreamNoCrash) {
  parser_t *parser = make_parser("cfunc");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u)
      << "\"cfunc\" must lex to a single KEYWORD";
  node_t *node = read_cfunc(_allocator, parser);
  ASSERT_NE(node, nullptr)
      << "the EOF peek must be guarded, not dereferenced";
  EXPECT_EQ(node_get_child(node, CFUNC_NAME), nullptr)
      << "no token follows the keyword, so the name slot stays empty";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing '('");
  EXPECT_EQ(parser_get_position(parser), 1u);
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the missing-')' recovery on the very first parameter
 * position: on "cfunc (;)" both read_argument and read_expr_prefix
 * fail at the ";", so the rule rewinds to just after the "(" and
 * reports exactly one "missing ')'" diagnostic while still returning
 * the node; the ";" stays visible to the caller.
 */
TEST_F(TestReadCfunc, MissingCloseParenOnGarbageFirstParamReports) {
  parser_t *parser = make_parser("cfunc (;)");
  node_t *node = read_cfunc(_allocator, parser);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_child(node, CFUNC_ARG0), nullptr)
      << "no parameter may be gathered when the first probe fails";
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing ')'");
  const token_t *offending = parser_peek(parser, 0);
  ASSERT_NE(offending, nullptr);
  EXPECT_TRUE(location_is(token_get_location(offending), ";"))
      << "the ';' that failed both parameter probes must stay visible";
  delete_node(&node);
  delete_parser(&parser);
}

/**
 * Verifies the missing-')' recovery when a parameter parses but the
 * separator is missing: on "cfunc (i32 i32)" the first parameter is
 * gathered but the lookahead is another identifier (neither ")" nor
 * ","), so the rule keeps the gathered parameter, rewinds to just
 * after it, and reports exactly one "missing ')'" diagnostic while
 * still returning the node.
 */
TEST_F(TestReadCfunc, MissingCloseParenAfterParamReports) {
  parser_t *parser = make_parser("cfunc (i32 i32)");
  node_t *node = read_cfunc(_allocator, parser);
  ASSERT_NE(node, nullptr);
  const node_t *param = node_get_child(node, CFUNC_ARG0);
  ASSERT_NE(param, nullptr)
      << "the parameter gathered before the failure must stay";
  EXPECT_TRUE(location_is(node_get_location(param), "i32"));
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing ')'");
  const token_t *offending = parser_peek(parser, 1);
  ASSERT_NE(offending, nullptr);
  EXPECT_TRUE(location_is(token_get_location(offending), "i32"))
      << "the second 'i32' that failed the ')' check must stay visible";
  delete_node(&node);
  delete_parser(&parser);
}

// ---------------------------------------------------------------------------
// Post-paren dispatch fallback: missing ':'
// ---------------------------------------------------------------------------

/**
 * Verifies the missing-':' recovery: on "cfunc f (i32) i32" the
 * closing ")" is consumed but the lookahead is an identifier (neither
 * "->" nor ":"), so the rule rewinds to just after the ")" and
 * reports exactly one "missing ':'" diagnostic while still returning
 * the node with the gathered name and parameter intact.
 */
TEST_F(TestReadCfunc, MissingColonAfterCloseParenReports) {
  parser_t *parser = make_parser("cfunc f (i32) i32");
  node_t *node = read_cfunc(_allocator, parser);
  ASSERT_NE(node, nullptr);
  const node_t *name = node_get_child(node, CFUNC_NAME);
  ASSERT_NE(name, nullptr);
  EXPECT_TRUE(location_is(node_get_location(name), "f"));
  const node_t *param = node_get_child(node, CFUNC_ARG0);
  ASSERT_NE(param, nullptr);
  EXPECT_TRUE(location_is(node_get_location(param), "i32"));
  const vec_t *diags = parser_get_diags(parser);
  ASSERT_NE(diags, nullptr);
  ASSERT_EQ(vec_get_size(diags), 1u);
  err_t *err = (err_t *)vec_get(const_cast<vec_t *>(diags), 0);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "missing ':'");
  const token_t *offending = parser_peek(parser, 1);
  ASSERT_NE(offending, nullptr);
  EXPECT_TRUE(location_is(token_get_location(offending), "i32"))
      << "the second 'i32' that failed the ':' check must stay visible";
  delete_node(&node);
  delete_parser(&parser);
}

// ---------------------------------------------------------------------------
// No-match and abort
// ---------------------------------------------------------------------------

/**
 * Verifies the no-match on a non-"cfunc" KEYWORD: on "true" (a
 * KEYWORD whose text differs) the keyword check fails on the text
 * compare, so read_cfunc returns NULL with the cursor unmoved and no
 * diagnostics — the rule must not claim keyword tokens other than
 * its own.
 */
TEST_F(TestReadCfunc, NoMatchOnOtherKeywordKeepsCursor) {
  parser_t *parser = make_parser("true");
  ASSERT_EQ(vec_get_size(parser_get_tokens(parser)), 1u);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  EXPECT_EQ(token_get_type(token), TOKEN_TYPE_KEYWORD)
      << "precondition: \"true\" must lex as a KEYWORD token";
  EXPECT_EQ(read_cfunc(_allocator, parser), nullptr)
      << "only the \"cfunc\" keyword may open the rule";
  EXPECT_EQ(parser_get_position(parser), 0u)
      << "a no-match must not move the cursor";
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u)
      << "a no-match is not an error and must not report";
  delete_parser(&parser);
}

/**
 * Verifies the no-match at an exhausted stream: with the cursor
 * clamped to the token count (peek(0) NULL), read_cfunc returns NULL
 * without crashing and the cursor stays at the clamped position —
 * the keyword check must refuse before any peek is dereferenced.
 */
TEST_F(TestReadCfunc, NoMatchAtEndOfStreamKeepsCursor) {
  parser_t *parser = make_parser("cfunc f (): s32 { }");
  parser_next(parser, SIZE_MAX); // Clamp the cursor to the token count.
  const size_t clamped = parser_get_position(parser);
  EXPECT_EQ(parser_peek(parser, 0), nullptr)
      << "precondition: the stream must be exhausted";
  EXPECT_EQ(read_cfunc(_allocator, parser), nullptr)
      << "an exhausted stream must not match";
  EXPECT_EQ(parser_get_position(parser), clamped);
  EXPECT_EQ(vec_get_size(parser_get_diags(parser)), 0u);
  delete_parser(&parser);
}

/**
 * Verifies the aborted entry short-circuit: after a rejected push
 * sets the abort flag, read_cfunc on "cfunc" (a source that would
 * otherwise take the missing-'(' recovery) returns NULL — not the
 * error-recovery node — without consuming any token and without
 * reporting "missing '('": the entry probe must bail out before the
 * keyword branch is ever reached.
 */
TEST_F(TestReadCfunc, AbortedEntryShortCircuitsWithoutDiagnostic) {
  parser_t *parser = make_parser("cfunc");
  parser_set_max_depth(parser, 1);
  const token_t *token = parser_peek(parser, 0);
  ASSERT_NE(token, nullptr);
  const location_t *loc = token_get_location(token);
  ASSERT_FALSE(parser_push_stack(parser, loc)) // depth 0: 0 + 1 >= 1
      << "the first push at max_depth 1 must trip the guard";
  ASSERT_TRUE(parser_is_aborted(parser));
  EXPECT_EQ(read_cfunc(_allocator, parser), nullptr)
      << "an aborted parser must short-circuit at the cfunc entry, "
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
         "\"missing '('\" was reported";
  delete_parser(&parser);
}

/**
 * Verifies the mid-descent depth abort with a nested function type: a
 * cfunc parameter parsed as a cfunc type nests real read edges, so
 * "cfunc (cfunc ()->i32)->i32"'s measured minimal budget must exceed
 * "cfunc ()->i32"'s (the nesting hangs depth). One unit below the
 * measured budget the guard rejects the deepest push inside the
 * parameter and the abort must unwind completely: read_cfunc returns
 * NULL, the parser ends aborted, and the ONLY diagnostic is the depth
 * guard's own — in particular no "missing" recovery message may
 * follow the abort (the READ_NODE_KEEP edges return from the rule
 * before any recovery branch can report). The counting allocator's
 * TearDown oracle then proves the partially built nodes (outer cfunc
 * plus the half-parsed inner one) leak nothing.
 */
TEST_F(TestReadCfunc, NestedCfuncTypeHangsDepthAndAbortsSilentlyLeakFree) {
  const size_t minimal_plain = minimal_cfunc_depth("cfunc ()->i32");
  ASSERT_NE(minimal_plain, 0u)
      << "\"cfunc ()->i32\" must parse at some budget";
  const size_t minimal_nested =
      minimal_cfunc_depth("cfunc (cfunc ()->i32)->i32");
  ASSERT_NE(minimal_nested, 0u)
      << "\"cfunc (cfunc ()->i32)->i32\" must parse at some budget";
  EXPECT_GT(minimal_nested, minimal_plain)
      << "the nested cfunc parameter type must add guarded read edges";
  parser_t *parser = make_parser("cfunc (cfunc ()->i32)->i32");
  parser_set_max_depth(parser, minimal_nested - 1u);
  EXPECT_EQ(read_cfunc(_allocator, parser), nullptr)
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
                    std::to_string(minimal_nested - 1u) + ")")
                   .c_str());
  delete_parser(&parser); // Leak oracle runs in TearDown.
}

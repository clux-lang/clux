#include "parser/literal_numeric.h"
#include "core/error.h"
#include "core/location.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"

/* Type suffixes split by the literal shape they may postfix; the two
   tables are disjoint. */
static const char *kIntegerPostfixes[] = {
    "i8", "i16", "i32", "i64", "u8", "u16", "u32", "u64", NULL,
};
static const char *kFloatPostfixes[] = {
    "f32",
    "f64",
    NULL,
};

/** True when @p loc's text equals one of the @p names strings. */
static bool location_is_any(const location_t *loc, const char **names) {
  for (size_t idx = 0; names[idx] != NULL; idx++) {
    if (location_is(loc, names[idx])) {
      return true;
    }
  }
  return false;
}

/* The lexer's numeric shape is digits ['.' digits] ['e' digits], so a
   '.' or exponent anywhere in the span means a floating literal. */
static bool is_float_value(const location_t *loc) {
  for (const char *p = loc->begin.offset; p < loc->end.offset; p++) {
    if (*p == '.' || *p == 'e' || *p == 'E') {
      return true;
    }
  }
  return false;
}

node_t *read_literal_numeric(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  const token_t *token = parser_peek(parser, 0);
  if (!token || token_get_type(token) != TOKEN_TYPE_NUMERIC) {
    return NULL;
  }
  const location_t *value_loc = token_get_location(token);
  bool value_is_float = is_float_value(value_loc);
  parser_next(parser, 1);
  /* An adjacent type keyword (no whitespace in between — the lexer
     tags "1.5f32" as NUMERIC then KEYWORD) may postfix the value.
     Adjacency is a parser-level invariant enforced on the spans —
     the keyword must begin exactly where the value ends — so the
     rule holds even if the lexer stops emitting whitespace tokens. */
  token = parser_peek(parser, 0);
  const location_t *postfix_loc = NULL;
  if (token && token_get_type(token) == TOKEN_TYPE_KEYWORD) {
    const location_t *candidate = token_get_location(token);
    if (candidate->begin.offset != value_loc->end.offset) {
      /* Not glued to the value: the caller's token, never a postfix
         (even when its text is a type suffix name). */
      candidate = NULL;
    }
    if (candidate != NULL) {
      bool integer_suffix = location_is_any(candidate, kIntegerPostfixes);
      bool float_suffix = location_is_any(candidate, kFloatPostfixes);
      if (integer_suffix || float_suffix) {
        /* The suffix tables are disjoint, so "is a float suffix" is
           unambiguous; it must match the value's lexed shape. */
        if (float_suffix == value_is_float) {
          postfix_loc = candidate;
          parser_next(parser, 1);
        } else {
          /* "1.5i32" or "1f32": a recognized type suffix that
             mismatches the value's shape. Error recovery: report and
             consume the suffix, but still return a node (with the
             bad suffix as its postfix child) so callers keep parsing
             and later errors surface too; the top level skips
             semantic analysis whenever any diagnostic exists. */
          location_t loc = {
              .filename = parser_get_filename(parser),
              .begin = value_loc->begin,
              .end = candidate->end,
          };
          err_t *err = create_err(allocator,
                                   "error",
                                   &loc,
                                   value_is_float ? "float literal with "
                                                    "integer suffix"
                                                  : "integer literal with "
                                                    "float suffix");
          parser_report(parser, err);
          parser_next(parser, 1);
          postfix_loc = candidate;
        }
      }
    }
    /* A non-type keyword (e.g. "1234 var") and a detached keyword
       both stay for the caller. */
  }
  node_t *value =
      create_node(allocator, NODE_TYPE_LITERAL_NUMERIC_VALUE, value_loc);
  node_t *postfix = NULL;
  if (postfix_loc) {
    postfix =
        create_node(allocator, NODE_TYPE_LITERAL_NUMERIC_POSTFIX, postfix_loc);
  }
  location_t loc = {
      .filename = parser_get_filename(parser),
      .begin = value_loc->begin,
      .end = postfix_loc ? postfix_loc->end : value_loc->end,
  };
  node_t *node = create_node(allocator, NODE_TYPE_LITERAL_NUMERIC, &loc);
  node_set_child(node, 0, value);
  node_set_child(node, 1, postfix);
  return node;
}

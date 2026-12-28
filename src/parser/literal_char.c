#include "parser/literal_char.h"
#include "core/error.h"
#include "core/location.h"
#include "core/position.h"
#include "parser/escape.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"

/* Checks the literal body [body, body_end): exactly one code point or
   one well-formed escape (see parser/escape.h for the accepted
   forms). Returns NULL when valid, or a static reason string. */
static const char *check_body(const char *body, const char *body_end) {
  position_t pos = {
      .offset = body,
      .line = 1,
      .column = 1,
  };
  if (body == body_end) {
    return "empty character literal";
  }
  if (*body == '\\') {
    const char *reason = escape_scan(&pos, body_end);
    if (reason != NULL) {
      return reason;
    }
  } else {
    if (position_peek(&pos) < 0) {
      /* The lexer rejects illegal UTF-8 inside a literal, so this is
         unreachable for well-formed streams; kept as a defensive
         boundary check over raw source bytes. */
      return "invalid character literal";
    }
    (void)position_next(&pos);
  }
  if (pos.offset != body_end) {
    return "too many characters in character literal";
  }
  return NULL;
}

node_t *read_literal_char(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  const token_t *token = parser_peek(parser, 0);
  if (!token || token_get_type(token) != TOKEN_TYPE_CHARACTER) {
    return NULL;
  }
  const location_t *loc = token_get_location(token);
  /* The literal body sits between the opening and closing quotes. */
  const char *body = loc->begin.offset + 1;
  const char *body_end = loc->end.offset - 1;
  const char *reason = check_body(body, body_end);
  if (reason != NULL) {
    err_t *err = create_err(allocator, "error", loc, "%s", reason);
    parser_report(parser, err);
    parser_next(parser, 1);
    /* Error recovery: report and consume, but still return the node
       so callers keep parsing and later errors surface too; the top
       level skips semantic analysis whenever any diagnostic exists. */
    return create_node(allocator, NODE_TYPE_LITERAL_CHAR, loc);
  }
  parser_next(parser, 1);
  return create_node(allocator, NODE_TYPE_LITERAL_CHAR, loc);
}

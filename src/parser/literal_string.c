#include "parser/literal_string.h"
#include "core/error.h"
#include "core/location.h"
#include "core/position.h"
#include "parser/escape.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"

/* Checks the whole body [body, body_end): a sequence of plain code
   points and well-formed escapes. The empty body is valid. Returns
   NULL when valid, or a static reason string otherwise. */
static const char *check_body(const char *body, const char *body_end) {
  position_t pos = {
      .offset = body,
      .line = 1,
      .column = 1,
  };
  while (pos.offset < body_end) {
    if (*(pos.offset) == '\\') {
      const char *reason = escape_scan(&pos, body_end);
      if (reason != NULL) {
        return reason;
      }
    } else {
      if (position_peek(&pos) < 0) {
        /* The lexer rejects illegal UTF-8 inside a literal, so this
           is unreachable for well-formed streams; kept as a
           defensive boundary check over raw source bytes. */
        return "invalid character literal";
      }
      (void)position_next(&pos);
    }
  }
  return NULL;
}

node_t *read_literal_string(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  const token_t *token = parser_peek(parser, 0);
  if (!token || token_get_type(token) != TOKEN_TYPE_STRING) {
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
    return create_node(allocator, NODE_TYPE_LITERAL_STRING, loc);
  }
  parser_next(parser, 1);
  return create_node(allocator, NODE_TYPE_LITERAL_STRING, loc);
}

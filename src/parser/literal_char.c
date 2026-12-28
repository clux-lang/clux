#include "parser/literal_char.h"
#include "core/error.h"
#include "core/location.h"
#include "core/position.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"

/* The C simple escapes accepted after a backslash, plus hex (\xhh)
   and octal (\ooo) escapes. Values above 0xFF are rejected since a
   character literal holds one byte-sized code point. */
static const char kSimpleEscapes[] = {
    '\'', '"', '?', '\\', 'a', 'b', 'f', 'n', 'r', 't', 'v',
};

/** True for [0-9a-fA-F]. */
static bool is_hex_digit(char c) {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
         (c >= 'A' && c <= 'F');
}

/* Checks the literal body [body, body_end): exactly one code point,
   a backslash plus one simple escape, a hex escape (\x + one or two
   hex digits), or an octal escape (one to three octal digits).
   Returns NULL when valid, or a static reason string otherwise. */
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
    (void)position_next(&pos);
    if (body + 1 < body_end && body[1] == 'x') {
      (void)position_next(&pos); /* 'x' */
      size_t digits = 0;
      while (pos.offset < body_end && is_hex_digit(*pos.offset)) {
        digits++;
        (void)position_next(&pos);
      }
      if (digits == 0) {
        return "missing hex digits";
      }
      if (digits > 2) {
        return "hex escape out of range";
      }
    } else {
      /* Octal: up to three digits, greedily. '\08' stops at the '8'
         (not an octal digit), and the leftover '8' then fails the
         trailing-body check below. */
      size_t digits = 0;
      uint32_t value = 0;
      while (pos.offset < body_end && digits < 3 &&
             *pos.offset >= '0' && *pos.offset <= '7') {
        value = value * 8 + (uint32_t)(*pos.offset - '0');
        digits++;
        (void)position_next(&pos);
      }
      if (digits > 0) {
        if (value > 0xFF) {
          return "octal escape out of range";
        }
      } else {
        int32_t code = position_peek(&pos);
        bool known = false;
        for (size_t idx = 0; idx < sizeof(kSimpleEscapes); idx++) {
          if (code == kSimpleEscapes[idx]) {
            known = true;
            break;
          }
        }
        if (!known) {
          return "invalid escape sequence";
        }
        (void)position_next(&pos);
      }
    }
  } else {
    int32_t code = position_peek(&pos);
    if (code < 0) {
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
    /* Error state: report through the parser's diags, consume the
       bad token as the recovery point, and return NULL — mirroring
       the lexer readers' error contract. */
    parser_next(parser, 1);
    return NULL;
  }
  parser_next(parser, 1);
  return create_node(allocator, NODE_TYPE_LITERAL_CHAR, loc);
}

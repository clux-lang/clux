#include "parser/escape.h"

/* The C simple escapes accepted after a backslash. */
static const char kSimpleEscapes[] = {
    '\'', '"', '?', '\\', 'a', 'b', 'f', 'n', 'r', 't', 'v',
};

/** True for [0-9a-fA-F]. */
static bool is_hex_digit(char c) {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
         (c >= 'A' && c <= 'F');
}

const char *escape_scan(position_t *pos, const char *end) {
  (void)position_next(pos); /* the backslash */
  /* The lexer pairs every backslash with the next code point inside
     the token, so a lone trailing backslash cannot reach here; the
     bound check stays as a defensive guard. */
  if (pos->offset >= end) {
    return "invalid escape sequence";
  }
  if (*(pos->offset) == 'x') {
    (void)position_next(pos); /* 'x' */
    size_t digits = 0;
    while (pos->offset < end && is_hex_digit(*(pos->offset))) {
      digits++;
      (void)position_next(pos);
    }
    if (digits == 0) {
      return "missing hex digits";
    }
    if (digits > 2) {
      return "hex escape out of range";
    }
    return NULL;
  }
  /* Octal: up to three digits, greedily. '\08' stops at the '8' (not
     an octal digit); the leftover byte is the caller's business. */
  size_t digits = 0;
  uint32_t value = 0;
  while (pos->offset < end && digits < 3 && *(pos->offset) >= '0' &&
         *(pos->offset) <= '7') {
    value = value * 8 + (uint32_t)(*(pos->offset) - '0');
    digits++;
    (void)position_next(pos);
  }
  if (digits > 0) {
    if (value > 0xFF) {
      return "octal escape out of range";
    }
    return NULL;
  }
  int32_t code = position_peek(pos);
  for (size_t idx = 0; idx < sizeof(kSimpleEscapes); idx++) {
    if (code == kSimpleEscapes[idx]) {
      (void)position_next(pos);
      return NULL;
    }
  }
  return "invalid escape sequence";
}

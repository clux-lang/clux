#include "core/position.h"
#include <unicode/utf8.h>

bool position_next(position_t *position) {
  if (*position->offset == '\0') {
    return false;
  }
  const uint8_t *s = (const uint8_t *)position->offset;
  int32_t i = 0;
  UChar32 c;
  /* length=-1: NUL-terminated buffer; the ICU safe macro treats the
     terminator as a hard boundary and never reads past it. */
  U8_NEXT(s, i, -1, c);
  if (c < 0) {
    /* Illegal UTF-8 sequence: recover by consuming exactly one byte
       so the cursor steps through the bad run instead of skipping
       over it (and possibly past a valid code point that follows). */
    i = 1;
  }
  if (c == (UChar32)'\n') {
    position->line++;
    position->column = 1;
  } else if (c == (UChar32)'\r') {
    if (*(position->offset + 1) == '\n') {
      /* Collapse CRLF into a single line increment: U8_NEXT consumed
         the '\r'; swallow the '\n' as well. Reading offset+1 is safe
         because the buffer is NUL-terminated. */
      i++;
    }
    position->line++;
    position->column = 1;
  } else {
    position->column++;
  }
  position->offset += i;
  return true;
}

int32_t position_peek(position_t *pos) {
  if (*pos->offset == '\0') {
    return -1;
  }
  const uint8_t *s = (const uint8_t *)pos->offset;
  int32_t i = 0;
  UChar32 c;
  U8_NEXT(s, i, -1, c);
  return c;
}

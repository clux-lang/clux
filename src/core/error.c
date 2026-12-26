#include "core/error.h"
#include "core/allocator.h"
#include "core/location.h"
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unicode/utf8.h>

#define CLUX_DIAGNOSTIC_TAB_WIDTH 4

struct _err_t {
  char *msg;
  const char *level;
  location_t loc;
  allocator_t *allocator;
};
err_t *create_err(allocator_t *allocator,
                  const char *level,
                  const location_t *loc,
                  const char *fmt,
                  ...) {
  va_list args;
  va_start(args, fmt);
  err_t *err = create_errv(allocator, level, loc, fmt, args);
  va_end(args);
  return err;
}
err_t *create_errv(allocator_t *allocator,
                   const char *level,
                   const location_t *loc,
                   const char *fmt,
                   va_list args) {
  va_list copy;
  va_copy(copy, args);
  size_t len = vsnprintf(NULL, 0, fmt, copy);
  va_end(copy);
  char *msg = allocator_alloc(allocator, len + 1);
  (void)vsnprintf(msg, len + 1, fmt, args);
  err_t *err = allocator_alloc(allocator, sizeof(struct _err_t));
  err->msg = msg;
  if (loc) {
    err->loc = *loc;
  } else {
    memset(&err->loc, 0, sizeof(err->loc));
  }
  err->level = level;
  /* The diagnostic owns a deep copy of the file name: the location
     value copy only shares the pointer, and upstream owners (e.g. a
     pass arena with a synthesized name) may outlive nothing. Freed
     by delete_err alongside msg. */
  if (err->loc.filename) {
    size_t flen = strlen(err->loc.filename) + 1;
    char *fname = allocator_alloc(allocator, flen);
    memcpy(fname, err->loc.filename, flen);
    err->loc.filename = fname;
  }
  err->allocator = allocator;
  return err;
}
const location_t *err_get_location(err_t *self) { return &self->loc; }
const char *err_get_message(err_t *self) { return self->msg; }

static size_t append_spaces(string_t *out, size_t count) {
  for (size_t i = 0; i < count; i++) {
    string_append_char(out, ' ');
  }
  return count;
}

static size_t append_size(string_t *out, size_t value) {
  char buf[32];
  int len = snprintf(buf, sizeof(buf), "%zu", value);
  if (len > 0) {
    string_append(out, buf, (size_t)len);
  }
  return (size_t)len;
}

static size_t digit_count(size_t value) {
  size_t digits = 1;
  while (value >= 10) {
    value /= 10;
    digits++;
  }
  return digits;
}

/* Display width from start to end: tabs advance to the next 4-column
   tab stop, every other UTF-8 code point counts as one column. */
static size_t display_width(const char *start, const char *end) {
  size_t width = 0;
  const char *p = start;
  while (p < end) {
    if (*p == '\t') {
      width += CLUX_DIAGNOSTIC_TAB_WIDTH - (width % CLUX_DIAGNOSTIC_TAB_WIDTH);
      p++;
      continue;
    }
    const uint8_t *u = (const uint8_t *)p;
    int32_t i = 0;
    UChar32 c;
    U8_NEXT(u, i, (int32_t)(end - p), c);
    if (c < 0 || i <= 0) {
      i = 1;
    }
    width++;
    p += i;
  }
  return width;
}

/* Append the source line, expanding tabs to spaces so the caret row
   below stays visually aligned. */
static void
append_source_line(string_t *out, const char *start, const char *end) {
  size_t width = 0;
  const char *p = start;
  while (p < end) {
    if (*p == '\t') {
      size_t spaces =
          CLUX_DIAGNOSTIC_TAB_WIDTH - (width % CLUX_DIAGNOSTIC_TAB_WIDTH);
      append_spaces(out, spaces);
      width += spaces;
      p++;
      continue;
    }
    const uint8_t *u = (const uint8_t *)p;
    int32_t i = 0;
    UChar32 c;
    U8_NEXT(u, i, (int32_t)(end - p), c);
    if (c < 0 || i <= 0) {
      i = 1;
    }
    string_append(out, p, (size_t)i);
    width++;
    p += i;
  }
}

/* Find the start and end of the line containing begin (the end
   excludes the line terminator). */
static void find_line_bounds(const char *source,
                             const char *begin,
                             const char **line_start,
                             const char **line_end) {
  const char *start = begin;
  while (start > source && start[-1] != '\n') {
    start--;
  }
  const char *end = begin;
  while (*end != '\0' && *end != '\n' && *end != '\r') {
    end++;
  }
  *line_start = start;
  *line_end = end;
}

static size_t line_number_of(const char *source, const char *line_start) {
  size_t line = 1;
  for (const char *p = source; p < line_start; p++) {
    if (*p == '\n') {
      line++;
    }
  }
  return line;
}

string_t *
err_to_string(err_t *self, allocator_t *allocator, const char *source) {
  string_t *out = create_string(allocator);
  string_append_cstr(out, self->level);
  string_append_cstr(out, ": ");
  string_append_cstr(out, self->msg);
  string_append_char(out, '\n');

  const char *filename = self->loc.filename ? self->loc.filename : "<unknown>";
  const char *begin = self->loc.begin.offset;
  const char *end = self->loc.end.offset;
  /* A zeroed location (create_err with loc=NULL) carries NULL
     offsets: only render the snippet when the source text *and* both
     offsets are available, otherwise dereferencing begin would
     crash. */
  bool render_snippet = source && begin && end;

  size_t line = 1;
  size_t column = 0;
  size_t caret_len = 1;
  const char *line_start = NULL;
  const char *line_end = NULL;

  if (render_snippet) {
    find_line_bounds(source, begin, &line_start, &line_end);
    line = line_number_of(source, line_start);
    column = display_width(line_start, begin);
    /* end is non-NULL here (render_snippet guarantees it); clamp it
       into the line so a multi-line span still renders a caret. */
    const char *caret_end = end;
    if (caret_end < begin || caret_end > line_end) {
      caret_end = line_end;
    }
    size_t end_column = display_width(line_start, caret_end);
    caret_len = end_column > column ? end_column - column : 1;
  } else {
    /* No source text: trust the 1-based position fields. Keep the
       internal 0-based display-width convention (column) so the
       shared "+1" below matches the snippet path; zeroed fields of a
       memset location fall back to line 1, column 1. */
    line = self->loc.begin.line > 0 ? (size_t)self->loc.begin.line : 1;
    column = self->loc.begin.column > 0
                  ? (size_t)self->loc.begin.column - 1
                  : 0;
  }

  string_append_cstr(out, " --> ");
  string_append_cstr(out, filename);
  string_append_char(out, ':');
  append_size(out, line);
  string_append_char(out, ':');
  append_size(out, column + 1);
  string_append_char(out, '\n');

  if (!render_snippet) {
    return out;
  }

  size_t num_width = digit_count(line);
  append_spaces(out, num_width + 1);
  string_append_cstr(out, "|\n");

  append_size(out, line);
  string_append_cstr(out, " | ");
  append_source_line(out, line_start, line_end);
  string_append_char(out, '\n');

  append_spaces(out, num_width + 1);
  string_append_cstr(out, "| ");
  append_spaces(out, column);
  for (size_t i = 0; i < caret_len; i++) {
    string_append_char(out, '^');
  }
  string_append_char(out, '\n');
  return out;
}
void delete_err(err_t **error) {
  if (!error || !*error) {
    return;
  }
  allocator_free((*error)->allocator, (void **)&(*error)->msg);
  allocator_free((*error)->allocator, (void **)&(*error)->loc.filename);
  allocator_free((*error)->allocator, (void **)error);
}

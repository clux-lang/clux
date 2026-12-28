#include "parser/parser.h"
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/position.h"
#include "core/vec.h"
#include "parser/lexer.h"
#include "parser/token.h"
struct _parser_t {
  allocator_t *allocator;
  size_t position;
  vec_t *tokens;
  vec_t *diags;
  const char *filename;
  const char *source;
  size_t depth;
  size_t max_depth;
  bool aborted;
};
parser_t *create_parser(allocator_t *allocator,
                        const char *filename,
                        const char *source) {
  parser_t *parser = allocator_alloc(allocator, sizeof(struct _parser_t));
  parser->allocator = allocator;
  parser->filename = filename;
  parser->source = source;
  parser->position = 0;
  parser->diags = create_vec(allocator);
  position_t pos = {
      .offset = source,
      .column = 1,
      .line = 1,
  };
  parser->tokens = lexer_read_tokens(allocator, &pos, filename, parser->diags);
  parser->max_depth = PARSER_MAX_STACK_DEPTH;
  parser->depth = 0;
  parser->aborted = false;
  return parser;
}
void delete_parser(parser_t **parser) {
  if (!parser || !*parser) {
    return;
  }
  parser_t *self = *parser;
  for (size_t idx = 0; idx < vec_get_size(self->tokens); idx++) {
    token_t *token = vec_get(self->tokens, idx);
    delete_token(&token);
  }
  delete_vec(&self->tokens);
  for (size_t idx = 0; idx < vec_get_size(self->diags); idx++) {
    err_t *err = vec_get(self->diags, idx);
    delete_err(&err);
  }
  delete_vec(&self->diags);
  allocator_free(self->allocator, (void **)parser);
}

bool parser_is_aborted(parser_t *self) { return self->aborted; }

void parser_reset_aborted(parser_t *self) { self->aborted = false; }

void parser_set_max_depth(parser_t *self, size_t max_depth) {
  self->max_depth = max_depth;
}

size_t parser_get_max_depth(const parser_t *self) { return self->max_depth; }

bool parser_push_stack(parser_t *self, const location_t *loc) {
  if (self->depth + 1 >= self->max_depth) {
    /* Report once per abort episode: further pushes while already
       aborted stay silent — no cascading diagnostics on the bail-out
       path (the same principle as the read_xxx entry short-circuit). */
    if (!self->aborted) {
      self->aborted = true;
      err_t *err = create_err(self->allocator,
                              "error",
                              loc,
                              "expression nesting is too deep (limit is %zu)",
                              self->max_depth);
      parser_report(self, err);
    }
    return false;
  }
  self->depth++;
  return true;
}

void parser_pop_stack(parser_t *self) {
  /* An unbalanced pop is a caller bug; clamping keeps a stray pop
     from wrapping to SIZE_MAX and permanently disabling the depth
     guard. */
  if (self->depth > 0) {
    self->depth--;
  }
}

location_t parser_point_here(const parser_t *self) {
  const token_t *token = parser_peek(self, 0);
  if (!token) {
    location_t empty = {0};
    return empty;
  }
  const location_t *loc = token_get_location(token);
  return location_point(parser_get_filename(self), &loc->begin);
}

const vec_t *parser_get_tokens(const parser_t *self) { return self->tokens; }
const char *parser_get_filename(const parser_t *self) { return self->filename; }
const char *parser_get_source(const parser_t *self) { return self->source; }
size_t parser_get_position(const parser_t *self) { return self->position; }
void parser_set_position(parser_t *self, size_t position) {
  /* Clamp instead of letting a huge value wrap or run past the end;
     position is a valid size_t, so the plain compare cannot
     overflow. */
  if (position > vec_get_size(self->tokens)) {
    position = vec_get_size(self->tokens);
  }
  self->position = position;
}
void parser_next(parser_t *self, size_t offset) {
  /* Subtraction form: self->position <= size always holds, so
     size - position cannot underflow, while offset + position could
     wrap around SIZE_MAX and skip the clamp. */
  if (offset >= vec_get_size(self->tokens) - self->position) {
    self->position = vec_get_size(self->tokens);
  } else {
    self->position += offset;
  }
}
const token_t *parser_peek(const parser_t *self, size_t offset) {
  if (offset >= vec_get_size(self->tokens) - self->position) {
    return NULL;
  }
  return vec_get(self->tokens, offset + self->position);
}
const vec_t *parser_get_diags(const parser_t *self) { return self->diags; }

void parser_report(parser_t *self, err_t *err) {
  if (!err) {
    return;
  }
  vec_push(self->diags, err);
}

bool parser_check(const parser_t *self,
                  size_t offset,
                  token_type_t type,
                  const char *str) {
  const token_t *token = parser_peek(self, offset);
  if (!token) {
    return false;
  }
  if (token_get_type(token) != type) {
    return false;
  }
  const location_t *loc = token_get_location(token);
  if (!location_is(loc, str)) {
    return false;
  }
  return true;
}

void parser_skip_whitespace(parser_t *self) {
  for (;;) {
    const token_t *token = parser_peek(self, 0);
    if (!token) {
      return;
    }
    if (token_get_type(token) != TOKEN_TYPE_WHITESPACE &&
        token_get_type(token) != TOKEN_TYPE_COMMENT &&
        token_get_type(token) != TOKEN_TYPE_MULTILINE_COMMENT) {
      return;
    }
    parser_next(self, 1);
  }
}

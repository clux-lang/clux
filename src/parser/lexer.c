#include "parser/lexer.h"
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/position.h"
#include "core/vec.h"
#include "unicode/uchar.h"
#include <string.h>
token_t *lexer_read_whitespace(allocator_t *allocator,
                               position_t *position,
                               const char *filename,
                               vec_t *diags) {
  if (*position->offset == '\0') {
    return NULL;
  }
  token_t *token = NULL;
  location_t loc = location_point(filename, position);
  position_t *current = &loc.end;
  for (;;) {
    if (*current->offset == '\0') {
      break;
    }
    int32_t c = position_peek(current);
    if (c < 0) {
      uint8_t code = *current->offset;
      position_next(current);
      err_t *err = create_err(
          allocator, "error", &loc, "invalid unicode code: 0x%x", code);
      vec_push(diags, err);
      *position = *current;
      goto onerror;
    }
    if (!u_isWhitespace(c)) {
      break;
    }
    (void)position_next(current);
  }
  if (current->offset == loc.begin.offset) {
    return NULL; /* No whitespace consumed: the first code point did not match. */
  }
  token = create_token(allocator, TOKEN_TYPE_WHITESPACE, &loc);
  *position = *current;
  return token;
onerror:
  delete_token(&token);
  return NULL;
}

token_t *lexer_read_comment(allocator_t *allocator,
                            position_t *position,
                            const char *filename,
                            vec_t *diags) {
  if (*position->offset != '/' || *(position->offset + 1) != '/') {
    return NULL;
  }
  token_t *token = NULL;
  location_t loc = location_point(filename, position);
  position_t *current = &loc.end;
  position_next(current); /* 第一个 '/' */
  position_next(current); /* 第二个 '/' */
  for (;;) {
    if (*current->offset == '\0') {
      break;
    }
    if (*current->offset == '\n' || *current->offset == '\r') {
      break;
    }
    if (position_peek(current) < 0) {
      uint8_t code = *current->offset;
      position_next(current);
      err_t *err = create_err(
          allocator, "error", &loc, "invalid unicode code: 0x%x", code);
      vec_push(diags, err);
      *position = *current;
      goto onerror;
    }
    (void)position_next(current);
  }
  token = create_token(allocator, TOKEN_TYPE_COMMENT, &loc);
  *position = *current;
  return token;
onerror:
  delete_token(&token);
  return NULL;
}

token_t *lexer_read_multiline_comment(allocator_t *allocator,
                                      position_t *position,
                                      const char *filename,
                                      vec_t *diags) {
  if (*position->offset != '/' || *(position->offset + 1) != '*') {
    return NULL;
  }
  token_t *token = NULL;
  location_t loc = location_point(filename, position);
  position_t *current = &loc.end;
  position_next(current); /* '/' */
  position_next(current); /* '*' */
  for (;;) {
    if (*current->offset == '\0') {
      err_t *err =
          create_err(allocator, "error", &loc, "unterminated /* comment");
      vec_push(diags, err);
      *position = *current;
      goto onerror;
    }
    if (*current->offset == '*' && *(current->offset + 1) == '/') {
      (void)position_next(current);
      (void)position_next(current);
      break;
    }
    if (position_peek(current) < 0) {
      uint8_t code = *current->offset;
      position_next(current);
      err_t *err = create_err(
          allocator, "error", &loc, "invalid unicode code: 0x%x", code);
      vec_push(diags, err);
      *position = *current;
      goto onerror;
    }
    (void)position_next(current);
  }
  token = create_token(allocator, TOKEN_TYPE_MULTILINE_COMMENT, &loc);
  *position = *current;
  return token;
onerror:
  delete_token(&token);
  return NULL;
}

static const char *keywords[] = {
    "bool",    "break",  "cfunc",    "comptime", "const",   "continue",
    "default", "do",     "cunion",   "else",     "export",  "extern",
    "f32",     "f64",    "false",    "for",      "foreach", "from",
    "func",    "lib",    "i8",       "i16",      "i32",     "i64",
    "if",      "import", "return",   "str",      "struct",  "switch",
    "true",    "u8",     "u16",      "u32",      "u64",     "undefined",
    "var",     "void",   "volatile", "while",    NULL,
};

token_t *lexer_read_identifier(allocator_t *allocator,
                               position_t *position,
                               const char *filename,
                               vec_t *diags) {
  if (*position->offset == '\0') {
    return NULL;
  }
  token_t *token = NULL;
  location_t loc = location_point(filename, position);
  position_t *current = &loc.end;
  bool builtin = *current->offset == '#';
  if (builtin) {
    (void)position_next(current);
    if (*current->offset == '\0') {
      err_t *err = create_err(allocator, "error", &loc, "missing builtin name");
      vec_push(diags, err);
      *position = *current;
      goto onerror;
    }
  }
  int32_t code = position_peek(current);
  if (code < 0) {
    uint8_t code = *current->offset;
    position_next(current);
    err_t *err = create_err(
        allocator, "error", &loc, "invalid unicode code: 0x%x", code);
    vec_push(diags, err);
    *position = *current;
    goto onerror;
  }
  if (!u_isIDStart(code) && code != '_' && code != '$') {
    if (builtin) {
      /* A '#' already committed us to a builtin, so a missing name is
         a lexical error rather than a plain no-match. */
      err_t *err = create_err(allocator, "error", &loc, "missing builtin name");
      vec_push(diags, err);
      *position = *current;
      goto onerror;
    }
    return NULL;
  }
  (void)position_next(current);
  for (;;) {
    if (*current->offset == '\0') {
      break;
    }
    code = position_peek(current);
    if (code < 0) {
      uint8_t code = *current->offset;
      position_next(current);
      err_t *err = create_err(
          allocator, "error", &loc, "invalid unicode code: 0x%x", code);
      vec_push(diags, err);
      *position = *current;
      goto onerror;
    }
    /* '_' needs no escape here: u_isIDPart('_') is always true
       (ID_Continue includes connector punctuation). */
    if (!u_isIDPart(code) && code != '$') {
      break;
    }
    (void)position_next(current);
  }
  token_type_t type = TOKEN_TYPE_IDENTIFIER;
  if (builtin) {
    type = TOKEN_TYPE_BUILTIN;
  } else {
    for (size_t idx = 0; keywords[idx] != NULL; idx++) {
      if (location_is(&loc, keywords[idx])) {
        type = TOKEN_TYPE_KEYWORD;
        break;
      }
    }
  }
  token = create_token(allocator, type, &loc);
  *position = *current;
  return token;
onerror:
  delete_token(&token);
  return NULL;
}

token_t *lexer_read_character(allocator_t *allocator,
                              position_t *position,
                              const char *filename,
                              vec_t *diags) {
  if (*position->offset != '\'') {
    return NULL;
  }
  token_t *token = NULL;
  location_t loc = location_point(filename, position);
  position_t *current = &loc.end;
  position_next(current);
  for (;;) {
    int32_t code = position_peek(current);
    if (code < 0 || code == '\n' || code == '\r') {
      position_next(current);
      err_t *err = create_err(
          allocator, "error", &loc, "missing terminating \' character");
      vec_push(diags, err);
      *position = *current;
      goto onerror;
    }
    if (code == '\\') {
      position_next(current);
      position_next(current);
    } else if (code == '\'') {
      position_next(current);
      break;
    } else {
      position_next(current);
    }
  }
  token = create_token(allocator, TOKEN_TYPE_CHARACTER, &loc);
  *position = *current;
  return token;
onerror:
  delete_token(&token);
  return NULL;
}

token_t *lexer_read_string(allocator_t *allocator,
                           position_t *position,
                           const char *filename,
                           vec_t *diags) {
  if (*position->offset != '\"') {
    return NULL;
  }
  token_t *token = NULL;
  location_t loc = location_point(filename, position);
  position_t *current = &loc.end;
  position_next(current);
  for (;;) {
    int32_t code = position_peek(current);
    if (code < 0 || code == '\n' || code == '\r') {
      position_next(current);
      err_t *err = create_err(
          allocator, "error", &loc, "missing terminating \" character");
      vec_push(diags, err);
      *position = *current;
      goto onerror;
    }
    if (code == '\\') {
      (void)position_next(current);
      (void)position_next(current);
    } else if (code == '\"') {
      (void)position_next(current);
      break;
    } else {
      (void)position_next(current);
    }
  }
  token = create_token(allocator, TOKEN_TYPE_STRING, &loc);
  *position = *current;
  return token;
onerror:
  delete_token(&token);
  return NULL;
}
token_t *lexer_read_numeric(allocator_t *allocator,
                            position_t *position,
                            const char *filename,
                            vec_t *diags) {
  if (*position->offset < '0' || *position->offset > '9') {
    return NULL;
  }
  token_t *token = NULL;
  location_t loc = location_point(filename, position);
  position_t *current = &loc.end;
  for (;;) {
    if (*current->offset >= '0' && *current->offset <= '9') {
      position_next(current);
    } else {
      break;
    }
  }
  if (*current->offset == '.') {
    position_next(current);
    if (*current->offset < '0' || *current->offset > '9') {
      position_next(current);
      err_t *err =
          create_err(allocator, "error", &loc, "invalid floating numeric");
      vec_push(diags, err);
      *position = *current;
      goto onerror;
    }
    for (;;) {
      if (*current->offset >= '0' && *current->offset <= '9') {
        position_next(current);
      } else {
        break;
      }
    }
  }
  if (*current->offset == 'e' || *current->offset == 'E') {
    position_next(current);
    if (*current->offset < '0' || *current->offset > '9') {
      position_next(current);
      err_t *err = create_err(allocator, "error", &loc, "invalid exp numeric");
      vec_push(diags, err);
      *position = *current;
      goto onerror;
    }
    for (;;) {
      if (*current->offset >= '0' && *current->offset <= '9') {
        position_next(current);
      } else {
        break;
      }
    }
  }
  token = create_token(allocator, TOKEN_TYPE_NUMERIC, &loc);
  *position = *current;
  return token;
onerror:
  delete_token(&token);
  return NULL;
}
static const char *symbols[] = {
    ">>=", "<<=", "&&=", "||=", ">>", "<<", "+=", "-=", "*=", "/=", "%=", "&=",
    "|=",  "^=",  "~=",  "==",  "!=", "<=", ">=", "::", "->", "&&", "||", "+",
    "-",   "*",   "/",   "%",   ":",  "=",  ";",  "(",  ")",  "[",  "]",  "{",
    "}",   ".",   ",",   "&",   "|",  "^",  "!",  "?",  "~",  ">",  "<",  NULL,
};
token_t *lexer_read_symbol(allocator_t *allocator,
                           position_t *position,
                           const char *filename,
                           vec_t *diags) {
  (void)diags;
  location_t loc = location_point(filename, position);
  position_t *current = &loc.end;
  size_t idx = 0;
  for (; symbols[idx] != NULL; idx++) {
    const char *symbol = symbols[idx];
    size_t offset = 0;
    for (; symbol[offset] != '\0'; offset++) {
      if (symbol[offset] != current->offset[offset]) {
        break;
      }
    }
    if (symbol[offset] == '\0') {
      /* Consume via position_next so end.column advances (all
         symbols are single-byte ASCII). */
      for (size_t i = 0; i < offset; i++) {
        (void)position_next(current);
      }
      break;
    }
  }
  if (symbols[idx] != NULL) {
    token_t *token = create_token(allocator, TOKEN_TYPE_SYMBOL, &loc);
    *position = *current;
    return token;
  }
  return NULL;
}
/* Returns the last token that is neither whitespace nor a comment, so
   the lexer can reason about the syntactic left neighbor when solving
   the ". *=" merge ambiguity. Returns NULL when no significant token
   has been emitted yet. */
static const token_t *last_significant(const vec_t *tokens) {
  for (size_t idx = vec_get_size(tokens); idx > 0; idx--) {
    const token_t *token = vec_get_const(tokens, idx - 1);
    token_type_t type = token_get_type(token);
    if (type == TOKEN_TYPE_WHITESPACE || type == TOKEN_TYPE_COMMENT ||
        type == TOKEN_TYPE_MULTILINE_COMMENT) {
      continue;
    }
    return token;
  }
  return NULL;
}

vec_t *lexer_read_tokens(allocator_t *allocator,
                         position_t *position,
                         const char *filename,
                         vec_t *diags) {
  vec_t *tokens = create_vec(allocator);
  for (;;) {
    if (*position->offset == '\0') {
      break;
    }
    /* Baseline so a reader's lexical error can be told apart from a
       plain no-match: an error pushes a diagnostic and still returns
       NULL, which would otherwise fall through and be re-reported. */
    size_t diags_before = vec_get_size(diags);
    token_t *token =
        lexer_read_whitespace(allocator, position, filename, diags);
    if (!token) {
      token =
          lexer_read_multiline_comment(allocator, position, filename, diags);
    }
    if (!token) {
      token = lexer_read_comment(allocator, position, filename, diags);
    }
    if (!token) {
      token = lexer_read_character(allocator, position, filename, diags);
    }
    if (!token) {
      token = lexer_read_string(allocator, position, filename, diags);
    }
    if (!token) {
      token = lexer_read_numeric(allocator, position, filename, diags);
    }
    if (!token) {
      token = lexer_read_identifier(allocator, position, filename, diags);
    }
    if (!token) {
      /* Dot-introduced postfixes (".*" deref, ".&" addrof, "."
         member) are the only grammar that may follow a "." token, so
         a "*="/">="&&=" directly after a "." can never be a real
         compound assignment: it can only be the marker tail ("*" or
         "&") followed by "=" (or "&="). Emit just the first character
         and let the next rounds lex what remains, so "a.*=b" reaches
         the parser as "." "*" "=" and the assignment ladder sees its
         "=". Bare "&&" after "." keeps its merged (unmatched) shape. */
      const token_t *last = last_significant(tokens);
      if (last != NULL && token_get_type(last) == TOKEN_TYPE_SYMBOL &&
          location_is(token_get_location(last), ".") &&
          (strncmp(position->offset, "*=", 2) == 0 ||
           strncmp(position->offset, "&=", 2) == 0 ||
           strncmp(position->offset, "&&=", 3) == 0)) {
        location_t loc = location_point(filename, position);
        (void)position_next(&loc.end); /* one ASCII symbol character */
        token_t *marker = create_token(allocator, TOKEN_TYPE_SYMBOL, &loc);
        *position = loc.end;
        vec_push(tokens, marker);
        continue;
      }
    }
    if (!token) {
      token = lexer_read_symbol(allocator, position, filename, diags);
    }
    if (!token) {
      if (vec_get_size(diags) > diags_before) {
        /* Already diagnosed by a reader; the position sits at the
           reader's recovery point, so just keep lexing. */
        continue;
      }
      /* No reader claims this code point: diagnose it and skip one
         code point, then keep scanning the rest of the buffer. */
      location_t loc = location_point(filename, position);
      (void)position_next(&loc.end);
      *position = loc.end;
      err_t *err =
          create_err(allocator, "error", &loc, "invalid or unexpected token");
      vec_push(diags, err);
      continue;
    }
    vec_push(tokens, token);
  }
  return tokens;
}

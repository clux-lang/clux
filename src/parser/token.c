#include "parser/token.h"
#include "core/allocator.h"
#include <string.h>

struct _token_t {
  allocator_t *allocator;
  token_type_t type;
  location_t loc;
};

token_t *
create_token(allocator_t *allocator, token_type_t type, const location_t *loc) {
  token_t *token = allocator_alloc(allocator, sizeof(struct _token_t));
  token->allocator = allocator;
  token->type = type;
  if (loc) {
    token->loc = *loc;
  } else {
    memset(&token->loc, 0, sizeof(token->loc));
  }
  return token;
}

void delete_token(token_t **token) {
  if (!token || !*token) {
    return;
  }
  token_t *self = *token;
  *token = NULL;
  allocator_free(self->allocator, (void **)&self);
}

token_type_t token_get_type(const token_t *self) { return self->type; }

const location_t *token_get_location(const token_t *self) { return &self->loc; }

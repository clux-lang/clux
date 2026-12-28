#include "parser/literal.h"
#include "parser/literal_bool.h"
#include "parser/literal_char.h"
#include "parser/literal_identifier.h"
#include "parser/literal_numeric.h"
#include "parser/literal_string.h"
#include "parser/node.h"
#include "parser/parser.h"

typedef node_t *(*literal_reader_t)(allocator_t *, parser_t *);

/* In dispatch order; the readers' match sets are disjoint by token
   kind, so only the permissive identifier catch-all must run last. */
static const literal_reader_t kLiteralReaders[] = {
    read_literal_char,
    read_literal_string,
    read_literal_bool,
    read_literal_numeric,
    read_literal_identifier,
    NULL,
};

node_t *read_literal(allocator_t *allocator, parser_t *parser) {
  const vec_t *diags = parser_get_diags(parser);
  for (size_t idx = 0; kLiteralReaders[idx] != NULL; idx++) {
    size_t diags_before = vec_get_size(diags);
    node_t *node = kLiteralReaders[idx](allocator, parser);
    if (node != NULL) {
      return node;
    }
    if (vec_get_size(diags) > diags_before) {
      /* The reader's error state: it reported a diagnostic, consumed
         the offending token, and returned NULL. Bubble the error up
         instead of trying later readers on the advanced cursor —
         callers (expression/statement rules) propagate it the same
         way. */
      return NULL;
    }
  }
  return NULL;
}

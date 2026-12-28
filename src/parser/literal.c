#include "parser/literal.h"
#include "parser/literal_bool.h"
#include "parser/literal_char.h"
#include "parser/literal_identifier.h"
#include "parser/literal_numeric.h"
#include "parser/literal_string.h"
#include "parser/parser.h"

typedef node_t *(*literal_reader_t)(allocator_t *, parser_t *);

/* In dispatch order; the readers' match sets are disjoint by token
   kind, so only the permissive identifier catch-all must run last.
   A reader in its error state returns the (incomplete/mismatched)
   node with the diagnostic already recorded in the parser, so the
   dispatcher treats it like any other match — no diag-delta probing
   is needed. */
static const literal_reader_t kLiteralReaders[] = {
    read_literal_char,
    read_literal_string,
    read_literal_bool,
    read_literal_numeric,
    read_literal_identifier,
    NULL,
};

node_t *read_literal(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  for (size_t idx = 0; kLiteralReaders[idx] != NULL; idx++) {
    /* Each dispatched reader is one C stack frame: push the depth
       guard around the call edge; the loop itself never accumulates
       depth (pop pairs after every reader). */
    location_t here = parser_point_here(parser);
    if (!parser_push_stack(parser, &here)) {
      return NULL;
    }
    node_t *node = kLiteralReaders[idx](allocator, parser);
    parser_pop_stack(parser);
    /* Callee abort check: bubble silently — no node, no diagnostics
       (see parser_is_aborted for the protocol). Trying the remaining
       readers after an abort would only produce garbage matches. */
    if (parser_is_aborted(parser)) {
      return NULL;
    }
    if (node != NULL) {
      return node;
    }
  }
  return NULL;
}

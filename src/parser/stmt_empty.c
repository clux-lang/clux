#include "parser/stmt_empty.h"
#include "core/location.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"

node_t *read_stmt_empty(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  if (!parser_check(parser, 0, TOKEN_TYPE_SYMBOL, ";")) {
    return NULL;
  }
  location_t loc = *token_get_location(parser_peek(parser, 0));
  parser_next(parser, 1);
  node_t *node = create_node(allocator, NODE_TYPE_STMT_EMPTY, &loc);
  return node;
}

#include "parser/literal_bool.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"

node_t *read_literal_bool(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  if (parser_check(parser, 0, TOKEN_TYPE_KEYWORD, "true") ||
      parser_check(parser, 0, TOKEN_TYPE_KEYWORD, "false")) {
    const token_t *token = parser_peek(parser, 0);
    parser_next(parser, 1);
    return create_node(
        allocator, NODE_TYPE_LITERAL_BOOL, token_get_location(token));
  }
  return NULL;
}

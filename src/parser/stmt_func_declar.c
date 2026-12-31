#include "parser/stmt_func_declar.h"
#include "core/location.h"
#include "parser/cfunc.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/token.h"

node_t *read_stmt_func_declar(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  size_t pos = parser_get_position(parser);
  node_t *declar = READ_NODE(read_cfunc);
  if (!declar) {
    return NULL;
  }
  if (node_get_type(declar) != NODE_TYPE_CFUNC_DECLAR) {
    parser_set_position(parser, pos);
    delete_node(&declar);
    return NULL;
  }
  location_t loc = *node_get_location(declar);
  node_t *node = create_node(allocator, NODE_TYPE_STMT_CFUNC_DECLAR, &loc);
  node_set_child(node, STMT_CFUNC_DECLAR_DECLAR, declar);
  pos = parser_get_position(parser);
  parser_skip_whitespace(parser);
  loc.end = token_get_location(parser_peek(parser, 0))->end;
  parser_next(parser, 1);
  node_set_location(node, &loc);
  return node;
}

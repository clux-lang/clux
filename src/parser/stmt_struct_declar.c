#include "parser/stmt_struct_declar.h"
#include "core/location.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/struct.h"
#include "parser/token.h"

node_t *read_stmt_struct_declar(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  size_t pos = parser_get_position(parser);
  node_t *declar = READ_NODE(read_struct);
  if (!declar) {
    return NULL;
  }
  if (node_get_type(declar) != NODE_TYPE_STRUCT_DECLAR) {
    parser_set_position(parser, pos);
    delete_node(&declar);
    return NULL;
  }
  location_t loc = *node_get_location(declar);
  node_t *node = create_node(allocator, NODE_TYPE_STMT_STRUCT_DECLAR, &loc);
  node_set_child(node, STMT_STRUCT_DECLAR_DECLAR, declar);
  pos = parser_get_position(parser);
  parser_skip_whitespace(parser);
  loc.end = token_get_location(parser_peek(parser, 0))->end;
  parser_next(parser, 1);
  node_set_location(node, &loc);
  return node;
}

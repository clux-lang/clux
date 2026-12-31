#include "parser/stmt_block.h"
#include "core/error.h"
#include "core/location.h"
#include "parser/node.h"
#include "parser/parser.h"
#include "parser/stmt.h"
#include "parser/token.h"

node_t *read_stmt_block(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  if (!parser_check(parser, 0, TOKEN_TYPE_SYMBOL, "{")) {
    return NULL;
  }
  location_t loc = *token_get_location(parser_peek(parser, 0));
  parser_next(parser, 1);
  node_t *node = create_node(allocator, NODE_TYPE_STMT_BLOCK, &loc);
  size_t pos = parser_get_position(parser);
  parser_skip_whitespace(parser);
  if (!parser_check(parser, 0, TOKEN_TYPE_SYMBOL, "}")) {
    size_t idx = 0;
    for (;;) {
      node_t *item = READ_NODE_KEEP(read_stmt, node);
      if (!item) {
        parser_set_position(parser, pos);
        err_t *err = create_err(allocator, "error", &loc, "missing '}'");
        parser_report(parser, err);
        node_set_location(node, &loc);
        return node;
      }
      loc.end = node_get_location(item)->end;
      node_set_child(node, STMT_BLOCK_ITEM0 + idx, item);
      idx++;
      pos = parser_get_position(parser);
      parser_skip_whitespace(parser);
      if (parser_check(parser, 0, TOKEN_TYPE_SYMBOL, "}")) {
        break;
      }
    }
  }
  loc.end = token_get_location(parser_peek(parser, 0))->end;
  parser_next(parser, 1);
  node_set_location(node, &loc);
  return node;
}

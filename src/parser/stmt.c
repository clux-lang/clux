#include "parser/stmt.h"
#include "parser/stmt_block.h"
#include "parser/stmt_empty.h"
#include "parser/stmt_expr.h"

node_t *read_stmt(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  node_t *node = READ_NODE(read_stmt_empty);
  if (!node) {
    node = READ_NODE(read_stmt_block);
  }
  if (!node) {
    node = READ_NODE(read_stmt_expr);
  }
  return node;
}
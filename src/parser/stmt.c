#include "parser/stmt.h"
#include "parser/stmt_block.h"
#include "parser/stmt_cunion_declar.h"
#include "parser/stmt_empty.h"
#include "parser/stmt_expr.h"
#include "parser/stmt_func_declar.h"
#include "parser/stmt_struct_declar.h"

node_t *read_stmt(allocator_t *allocator, parser_t *parser) {
  if (parser_is_aborted(parser)) {
    return NULL;
  }
  node_t *node = READ_NODE(read_stmt_empty);
  if (!node) {
    node = READ_NODE(read_stmt_func_declar);
  }
  if (!node) {
    node = READ_NODE(read_stmt_struct_declar);
  }
  if (!node) {
    node = READ_NODE(read_stmt_cunion_declar);
  }
  if (!node) {
    node = READ_NODE(read_stmt_block);
  }
  if (!node) {
    node = READ_NODE(read_stmt_expr);
  }
  return node;
}

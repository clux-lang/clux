#ifndef _H_PARSER_NODE_
#define _H_PARSER_NODE_
#include "core/allocator.h"
#include "core/vec.h"
typedef enum _node_type_t {
  NODE_TYPE_ERROR,
  NODE_TYPE_PROGRAM,
  NODE_TYPE_LITERAL_MULTILINE_COMMENT,
  NODE_TYPE_LITERAL_COMMENT,
  NODE_TYPE_LITERAL_NUMERIC,
  NODE_TYPE_LITERAL_IDENTIFIER,
  NODE_TYPE_LITERAL_KEYWORD,
  NODE_TYPE_LITERAL_STRING,
  NODE_TYPE_LITERAL_CHAR,
} node_type_t;
typedef struct _node_t node_t;
node_t *create_node(allocator_t *allocator, node_type_t type);
void delete_node(node_t **node);
node_type_t node_get_type(const node_t *self);
const node_t *node_get_child(const node_t *self, size_t idx);
void node_remove_child(node_t *self, size_t idx);
void node_set_child(node_t *self, size_t idx, node_t *child);
void node_append(node_t *self, node_t *child);
const vec_t *node_get_children(const node_t *self);
#endif
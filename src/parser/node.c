#include "parser/node.h"
#include "core/allocator.h"
#include "core/location.h"
#include "core/vec.h"
#include <string.h>
struct _node_t {
  allocator_t *allocator;
  node_type_t type;
  location_t location;
  vec_t *children;
};
node_t *
create_node(allocator_t *allocator, node_type_t type, const location_t *loc) {
  node_t *node = allocator_alloc(allocator, sizeof(struct _node_t));
  node->allocator = allocator;
  node->type = type;
  node->children = create_vec(allocator);
  if (loc) {
    node->location = *loc;
  } else {
    memset(&node->location, 0, sizeof(node->location));
  }
  return node;
}
void delete_node(node_t **node) {
  if (!node || !*node) {
    return;
  }
  node_t *self = *node;
  *node = NULL;
  for (size_t idx = 0; idx < vec_get_size(self->children); idx++) {
    node_t *child = vec_get(self->children, idx);
    delete_node(&child);
  }
  delete_vec(&self->children);
  allocator_free(self->allocator, (void **)&self);
}
const location_t *node_get_location(const node_t *node) {
  return &node->location;
}
node_type_t node_get_type(const node_t *self) { return self->type; }
const node_t *node_get_child(const node_t *self, size_t idx) {
  if (idx >= vec_get_size(self->children)) {
    return NULL;
  }
  return vec_get(self->children, idx);
}
void node_remove_child(node_t *self, size_t idx) {
  if (idx >= vec_get_size(self->children)) {
    return;
  }
  node_t *node = vec_set(self->children, idx, NULL);
  delete_node(&node);
}
void node_set_child(node_t *self, size_t idx, node_t *child) {
  if (idx >= vec_get_size(self->children)) {
    vec_resize(self->children, idx + 1);
  }
  node_t *old = vec_set(self->children, idx, child);
  if (old != NULL && old != child) {
    delete_node(&old);
  }
}
void node_append(node_t *self, node_t *child) {
  vec_push(self->children, child);
}
const vec_t *node_get_children(const node_t *self) { return self->children; }

void node_set_location(node_t *self, const location_t *loc) {
  if (loc) {
    self->location = *loc;
  } else {
    memset(&self->location, 0, sizeof(self->location));
  }
}

void node_set_type(node_t *self, node_type_t type) {
  self->type = type;
}

#include "parser/node_class_member.h"
#include "core/vec.h"
#include "parser/node.h"

node_t *create_class_members_node(allocator_t *allocator) {
  return create_node(allocator, CLUX_NODE_CLASS_MEMBERS);
}

void class_members_node_add_member(node_t *self, node_t *member) {
  node_add_child(self, member);
}

size_t class_members_node_get_member_count(node_t *self) {
  return vec_get_size(node_get_children(self));
}

node_t *class_members_node_get_member(node_t *self, size_t idx) {
  return node_get_child(self, idx);
}

node_t *create_class_member_node(allocator_t *allocator) {
  node_t *self = create_node(allocator, CLUX_NODE_CLASS_MEMBER);
  node_resize_children(self, CLUX_CLASS_MEMBER_CHILDREN_SIZE);
  return self;
}

void class_member_node_set_pub(node_t *self, node_t *pub) {
  node_set_child(self, CLUX_CLASS_MEMBER_PUB, pub);
}

node_t *class_member_node_get_pub(node_t *self) {
  return node_get_child(self, CLUX_CLASS_MEMBER_PUB);
}

void class_member_node_set_member(node_t *self, node_t *member) {
  node_set_child(self, CLUX_CLASS_MEMBER_MEMBER, member);
}

node_t *class_member_node_get_member(node_t *self) {
  return node_get_child(self, CLUX_CLASS_MEMBER_MEMBER);
}

void class_members_node_to_json(json_writer_t *writer, node_t *self) {
  node_json_begin(writer, self, "ClassMembers");
  json_writer_key(writer, "members");
  json_writer_begin_array(writer);
  for (size_t i = 0; i < class_members_node_get_member_count(self); i++) {
    node_t *member = class_members_node_get_member(self, i);
    if (node_get_kind(member) == CLUX_NODE_CLASS_MEMBER) {
      class_member_node_to_json(writer, member);
    } else {
      json_writer_null(writer);
    }
  }
  json_writer_end_array(writer);
  node_json_end(writer);
}

void class_member_node_to_json(json_writer_t *writer, node_t *self) {
  node_json_begin(writer, self, "ClassMember");
  node_json_field(
      writer, "pub", class_member_node_get_pub(self), symbol_node_to_json);
  node_t *member = class_member_node_get_member(self);
  json_writer_key(writer, "member");
  if (!member) {
    json_writer_null(writer);
    node_json_end(writer);
    return;
  }
  switch (node_get_kind(member)) {
  case CLUX_NODE_FIELD:
    field_node_to_json(writer, member);
    break;
  case CLUX_NODE_STMT_VAR:
    stmt_var_node_to_json(writer, member);
    break;
  case CLUX_NODE_STMT_FUNC:
    stmt_func_node_to_json(writer, member);
    break;
  case CLUX_NODE_STMT_TYPE:
    stmt_type_node_to_json(writer, member);
    break;
  case CLUX_NODE_STRUCT_EMBED:
    struct_embed_node_to_json(writer, member);
    break;
  default:
    json_writer_null(writer);
    break;
  }
  node_json_end(writer);
}

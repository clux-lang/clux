#include "parser/node_class_decl.h"
#include "parser/node_class_member.h"
#include "parser/node.h"

node_t *create_class_decl_node(allocator_t *allocator) {
  node_t *self = create_node(allocator, CLUX_NODE_EXPR_CLASS_DECL);
  node_resize_children(self, CLUX_EXPR_CLASS_DECL_CHILDREN_SIZE);
  return self;
}

void class_decl_node_set_keyword(node_t *self, node_t *keyword) {
  node_set_child(self, CLUX_EXPR_CLASS_DECL_KEYWORD, keyword);
}

node_t *class_decl_node_get_keyword(node_t *self) {
  return node_get_child(self, CLUX_EXPR_CLASS_DECL_KEYWORD);
}

void class_decl_node_set_name(node_t *self, node_t *name) {
  node_set_child(self, CLUX_EXPR_CLASS_DECL_NAME, name);
}

node_t *class_decl_node_get_name(node_t *self) {
  return node_get_child(self, CLUX_EXPR_CLASS_DECL_NAME);
}

void class_decl_node_set_generics(node_t *self, node_t *generics) {
  node_set_child(self, CLUX_EXPR_CLASS_DECL_GENERICS, generics);
}

node_t *class_decl_node_get_generics(node_t *self) {
  return node_get_child(self, CLUX_EXPR_CLASS_DECL_GENERICS);
}

void class_decl_node_set_extends(node_t *self, node_t *extends_node) {
  node_set_child(self, CLUX_EXPR_CLASS_DECL_EXTENDS, extends_node);
}

node_t *class_decl_node_get_extends(node_t *self) {
  return node_get_child(self, CLUX_EXPR_CLASS_DECL_EXTENDS);
}

void class_decl_node_set_implements(node_t *self, node_t *implements) {
  node_set_child(self, CLUX_EXPR_CLASS_DECL_IMPLEMENTS, implements);
}

node_t *class_decl_node_get_implements(node_t *self) {
  return node_get_child(self, CLUX_EXPR_CLASS_DECL_IMPLEMENTS);
}

void class_decl_node_set_body(node_t *self, node_t *body) {
  node_set_child(self, CLUX_EXPR_CLASS_DECL_BODY, body);
}

node_t *class_decl_node_get_body(node_t *self) {
  return node_get_child(self, CLUX_EXPR_CLASS_DECL_BODY);
}

void class_decl_node_to_json(json_writer_t *writer, node_t *self) {
  node_json_begin(writer, self, "ExprClassDecl");
  node_json_field(
      writer, "keyword", class_decl_node_get_keyword(self), symbol_node_to_json);
  node_json_field(writer, "name", class_decl_node_get_name(self), expr_to_json);
  node_json_field(writer,
                  "generics",
                  class_decl_node_get_generics(self),
                  generic_params_node_to_json);
  node_json_field(
      writer, "extends", class_decl_node_get_extends(self), expr_to_json);
  node_json_field(writer,
                  "implements",
                  class_decl_node_get_implements(self),
                  implements_node_to_json);
  node_json_field(writer,
                  "body",
                  class_decl_node_get_body(self),
                  class_members_node_to_json);
  node_json_end(writer);
}

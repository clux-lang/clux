#include "parser/node_func_decl.h"
#include "parser/node.h"

node_t *create_func_decl_node(allocator_t *allocator) {
  node_t *self = create_node(allocator, CLUX_NODE_EXPR_FUNC_DECL);
  node_resize_children(self, CLUX_EXPR_FUNC_DECL_CHILDREN_SIZE);
  return self;
}

void func_decl_node_set_keyword(node_t *self, node_t *keyword) {
  node_set_child(self, CLUX_EXPR_FUNC_DECL_KEYWORD, keyword);
}

node_t *func_decl_node_get_keyword(node_t *self) {
  return node_get_child(self, CLUX_EXPR_FUNC_DECL_KEYWORD);
}

void func_decl_node_set_name(node_t *self, node_t *name) {
  node_set_child(self, CLUX_EXPR_FUNC_DECL_NAME, name);
}

node_t *func_decl_node_get_name(node_t *self) {
  return node_get_child(self, CLUX_EXPR_FUNC_DECL_NAME);
}

void func_decl_node_set_generics(node_t *self, node_t *generics) {
  node_set_child(self, CLUX_EXPR_FUNC_DECL_GENERICS, generics);
}

node_t *func_decl_node_get_generics(node_t *self) {
  return node_get_child(self, CLUX_EXPR_FUNC_DECL_GENERICS);
}

void func_decl_node_set_captures(node_t *self, node_t *captures) {
  node_set_child(self, CLUX_EXPR_FUNC_DECL_CAPTURES, captures);
}

node_t *func_decl_node_get_captures(node_t *self) {
  return node_get_child(self, CLUX_EXPR_FUNC_DECL_CAPTURES);
}

void func_decl_node_set_params(node_t *self, node_t *params) {
  node_set_child(self, CLUX_EXPR_FUNC_DECL_PARAMS, params);
}

node_t *func_decl_node_get_params(node_t *self) {
  return node_get_child(self, CLUX_EXPR_FUNC_DECL_PARAMS);
}

void func_decl_node_set_return(node_t *self, node_t *ret) {
  node_set_child(self, CLUX_EXPR_FUNC_DECL_RETURN, ret);
}

node_t *func_decl_node_get_return(node_t *self) {
  return node_get_child(self, CLUX_EXPR_FUNC_DECL_RETURN);
}

void func_decl_node_set_body(node_t *self, node_t *body) {
  node_set_child(self, CLUX_EXPR_FUNC_DECL_BODY, body);
}

node_t *func_decl_node_get_body(node_t *self) {
  return node_get_child(self, CLUX_EXPR_FUNC_DECL_BODY);
}

void func_decl_node_set_annotation_keep(node_t *self, node_t *keep_marker) {
  node_set_child(self, CLUX_EXPR_FUNC_DECL_ANNOTATION_KEEP, keep_marker);
}

node_t *func_decl_node_get_annotation_keep(node_t *self) {
  return node_get_child(self, CLUX_EXPR_FUNC_DECL_ANNOTATION_KEEP);
}

void func_decl_node_set_orig_name(node_t *self, node_t *str_literal) {
  node_set_child(self, CLUX_EXPR_FUNC_DECL_ORIG_NAME, str_literal);
}

node_t *func_decl_node_get_orig_name(node_t *self) {
  return node_get_child(self, CLUX_EXPR_FUNC_DECL_ORIG_NAME);
}

void func_decl_node_set_unused(node_t *self, node_t *unused_marker) {
  node_set_child(self, CLUX_EXPR_FUNC_DECL_UNUSED, unused_marker);
}

node_t *func_decl_node_get_unused(node_t *self) {
  return node_get_child(self, CLUX_EXPR_FUNC_DECL_UNUSED);
}

void func_decl_node_to_json(json_writer_t *writer, node_t *self) {
  node_json_begin(writer, self, "ExprFuncDecl");
  node_json_field(
      writer, "keyword", func_decl_node_get_keyword(self), symbol_node_to_json);
  node_json_field(writer, "name", func_decl_node_get_name(self), expr_to_json);
  node_json_field(writer,
                  "generics",
                  func_decl_node_get_generics(self),
                  generic_params_node_to_json);
  node_json_field(writer,
                  "captures",
                  func_decl_node_get_captures(self),
                  func_captures_node_to_json);
  node_json_field(writer,
                  "params",
                  func_decl_node_get_params(self),
                  func_params_node_to_json);
  node_json_field(
      writer, "return", func_decl_node_get_return(self), expr_to_json);
  node_json_field(
      writer, "body", func_decl_node_get_body(self), stmt_block_node_to_json);
  node_json_end(writer);
}

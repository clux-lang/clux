#ifndef _H_PARSER_NODE_
#define _H_PARSER_NODE_
#include "core/allocator.h"
#include "core/location.h"
#include "core/vec.h"
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file node.h
 * @brief Generic tree node used by the parser.
 *
 * A node owns its children vector (and, through it, every child
 * subtree); deleting a node recursively deletes the whole subtree.
 */

typedef enum _node_type_t {
  NODE_TYPE_ERROR,
  NODE_TYPE_PROGRAM,
  NODE_TYPE_LITERAL_NUMERIC,
  NODE_TYPE_LITERAL_NUMERIC_VALUE,
  NODE_TYPE_LITERAL_NUMERIC_POSTFIX,
  NODE_TYPE_LITERAL_IDENTIFIER,
  NODE_TYPE_LITERAL_STRING,
  NODE_TYPE_LITERAL_CHAR,
  NODE_TYPE_LITERAL_BOOL,
  NODE_TYPE_UNDEFINED,
  NODE_TYPE_NONE,
  NODE_TYPE_INIT_FIELD,
  NODE_TYPE_INIT_LIST,
  NODE_TYPE_CFUNC_IMPL,
  NODE_TYPE_CFUNC_DECLAR,
  NODE_TYPE_CFUNC_TYPE,
  NODE_TYPE_ARGUMENT,
  NODE_TYPE_EXPR_MEMBER,
  NODE_TYPE_EXPR_SUBSCRIPT,
  NODE_TYPE_EXPR_ADDROF,
  NODE_TYPE_EXPR_DEREF,
  NODE_TYPE_EXPR_GROUP,
  NODE_TYPE_EXPR_CALL,
  NODE_TYPE_EXPR_PLUS,
  NODE_TYPE_EXPR_NEG,
  NODE_TYPE_EXPR_NOT,
  NODE_TYPE_EXPR_LOGICAL_NOT,
  NODE_TYPE_EXPR_SIZEOF,
  NODE_TYPE_EXPR_ALIGNOF,
  NODE_TYPE_EXPR_TYPEOF,
  NODE_TYPE_EXPR_DIV,
  NODE_TYPE_EXPR_MUL,
  NODE_TYPE_EXPR_ADD,
  NODE_TYPE_EXPR_SUB,
  NODE_TYPE_EXPR_MOD,
  NODE_TYPE_EXPR_AND,
  NODE_TYPE_EXPR_OR,
  NODE_TYPE_EXPR_XOR,
  NODE_TYPE_EXPR_LOGICAL_AND,
  NODE_TYPE_EXPR_LOGICAL_OR,
  NODE_TYPE_EXPR_EQ,
  NODE_TYPE_EXPR_NE,
  NODE_TYPE_EXPR_GT,
  NODE_TYPE_EXPR_GE,
  NODE_TYPE_EXPR_LT,
  NODE_TYPE_EXPR_LE,
  NODE_TYPE_EXPR_SHR,
  NODE_TYPE_EXPR_SHL,
  NODE_TYPE_EXPR_ASSIGN,
  NODE_TYPE_EXPR_DIV_ASSIGN,
  NODE_TYPE_EXPR_MUL_ASSIGN,
  NODE_TYPE_EXPR_ADD_ASSIGN,
  NODE_TYPE_EXPR_SUB_ASSIGN,
  NODE_TYPE_EXPR_MOD_ASSIGN,
  NODE_TYPE_EXPR_AND_ASSIGN,
  NODE_TYPE_EXPR_OR_ASSIGN,
  NODE_TYPE_EXPR_XOR_ASSIGN,
  NODE_TYPE_EXPR_LOGICAL_AND_ASSIGN,
  NODE_TYPE_EXPR_LOGICAL_OR_ASSIGN,
  NODE_TYPE_EXPR_NOT_ASSIGN,
  NODE_TYPE_EXPR_SHR_ASSIGN,
  NODE_TYPE_EXPR_SHL_ASSIGN,
  NODE_TYPE_FIELD,
  NODE_TYPE_STRUCT_DECLAR,
  NODE_TYPE_CUNION_DECLAR,
  NODE_TYPE_STRUCT_IMPL,
  NODE_TYPE_CUNION_IMPL,
  NODE_TYPE_ARRAY,
  NODE_TYPE_POINTER,
  NODE_TYPE_CONST,
  NODE_TYPE_VOLATILE,
  NODE_TYPE_STMT_EMPTY,
  NODE_TYPE_STMT_EXPR,
  NODE_TYPE_STMT_BLOCK,
  NODE_TYPE_STMT_CFUNC_DECLAR,
  NODE_TYPE_STMT_STRUCT_DECLAR,
  NODE_TYPE_STMT_CUNION_DECLAR,
} node_type_t;

typedef struct _node_t node_t;

/**
 * @brief Create an empty node of @p type with no children.
 *
 * @p loc may be NULL for a zero location; otherwise the node stores a
 * copy of the [begin, end) source span the node was parsed from.
 */
node_t *
create_node(allocator_t *allocator, node_type_t type, const location_t *loc);

/**
 * @brief Recursively delete the subtree rooted at @p node.
 *
 * Idempotent and NULL-safe; clears @p *node.
 */
void delete_node(node_t **node);

/** @brief The node's stored [begin, end) source location (a copy made
 *         at create_node() time; zeroed when created with loc NULL). */
const location_t *node_get_location(const node_t *node);

/** @brief The node's type tag. */
node_type_t node_get_type(const node_t *self);

/** @brief Child at @p idx, or NULL when out of range or the slot is
 *         empty (see node_remove_child/node_set_child). */
const node_t *node_get_child(const node_t *self, size_t idx);

/**
 * @brief Remove the child at @p idx: its subtree is deleted and the
 *        slot becomes an empty (NULL) slot — the vector does not
 *        shrink. Out of range is a no-op.
 */
void node_remove_child(node_t *self, size_t idx);

/**
 * @brief Replace the child at @p idx with @p child.
 *
 * Grows the vector (with empty slots) when @p idx is beyond the
 * current size. The previously stored subtree is deleted unless it is
 * the same pointer as @p child.
 */
void node_set_child(node_t *self, size_t idx, node_t *child);

/** @brief Append @p child at the end; takes ownership of it. */
void node_append(node_t *self, node_t *child);

/** @brief Read-only view of all children slots, in index order. */
const vec_t *node_get_children(const node_t *self);

/** @brief Replace the node's stored location.
 *
 * @p loc may be NULL to reset the location to zero. */
void node_set_location(node_t *self, const location_t *loc);

/** @brief Overwrite the node's type in place.
 *
 * Used by unified readers (e.g. read_cfunc) that read a shared prefix
 * permissively and only decide the concrete node type after the fact.
 * Children and location are left untouched. */
void node_set_type(node_t *self, node_type_t type);

#ifdef __cplusplus
}
#endif
#endif

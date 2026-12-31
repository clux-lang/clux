#ifndef _H_PARSER_CFUNC_
#define _H_PARSER_CFUNC_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Child-slot layout of every cfunc node (type is decided after the
   fact, but the slots are shared by all three node types):
   - CFUNC_TYPE  : return/parameter type child (slot 0)
   - CFUNC_NAME  : optional identifier child (slot 1)
   - CFUNC_BODY  : IMPL-only statement-block child (slot 2)
   - CFUNC_ARG0  : first parameter child, the rest follow (slot 3+) */
#define CFUNC_TYPE 0
#define CFUNC_NAME 1
#define CFUNC_BODY 2
#define CFUNC_ARG0 3

/**
 * @brief Unified cfunc reader producing one of three node types.
 *
 * Unlike single-purpose readers, this rule first reads the shared
 * prefix "cfunc [name] ( args )" permissively, then dispatches on the
 * token that follows the closing paren:
 * - "->" type        : NODE_TYPE_CFUNC_TYPE  (function type)
 * - ":" type ";"     : NODE_TYPE_CFUNC_DECLAR (declaration; the ";" is
 *                      deliberately left for the statement layer)
 * - ":" type "{" "}" : NODE_TYPE_CFUNC_IMPL   (implementation; body is
 *                      read via read_stmt_block)
 * An absent name on the TYPE branch or an unexpected parameter shape
 * is reported after the fact (permissive read, post-hoc check).
 * Recovery diagnostics: "missing '('", "missing ')'", "missing return
 * type for function type declaration", "missing return type for
 * function declaration", "missing '{'", "missing ':'".
 *
 * @param allocator  Allocator used for the node and diagnostics.
 * @param parser     Parser to read from.
 * @return A cfunc node whose final type is set via node_set_type, or
 *         NULL on no-match (cursor untouched) / abort.
 */
node_t *read_cfunc(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

#ifndef _H_PARSER_ARGUMENT_
#define _H_PARSER_ARGUMENT_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Child-slot layout of an argument node:
   - ARGUMENT_NAME : identifier child (slot 0)
   - ARGUMENT_TYPE : parameter type child (slot 1) */
#define ARGUMENT_NAME 0
#define ARGUMENT_TYPE 1

/**
 * @brief Read a named function parameter of the form "name: type".
 *
 * Zero-consume probe: the identifier is read without consuming the
 * trailing tokens, then the ":" delimiter is required. When either
 * part is absent the rule reports no-match — the node is deleted, the
 * cursor is rewound to the entry position, and NULL is returned (the
 * caller falls back to its anonymous-type arm). On a missing type the
 * rule recovers with the diagnostic "missing type for argument".
 *
 * @param allocator  Allocator used for the node and diagnostics.
 * @param parser     Parser to read from.
 * @return An argument node, or NULL on no-match (cursor untouched) /
 *         abort.
 */
node_t *read_argument(allocator_t *allocator, parser_t *parser);

#ifdef __cplusplus
}
#endif
#endif

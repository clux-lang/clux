#ifndef _H_PARSER_PARSER_
#define _H_PARSER_PARSER_
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "parser/lexer.h"
#include "parser/node.h"
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif

/** @brief The default recursion depth limit a parser starts with.
 *
 * Each recursive-descent level costs one C stack frame; 1024 keeps
 * the worst-case stack consumption in the range every hosted thread
 * survives, with headroom for the frames above (statement, function
 * driver, ...). */
#define PARSER_MAX_STACK_DEPTH 1024

/**
 * @file parser.h
 * @brief A cursor over a fully lexed token stream.
 *
 * Creating a parser lexes @p source once (all diagnostics land in the
 * parser's diag vector); the accessor below then walk the resulting
 * token vector. The cursor always satisfies
 * `position <= token_count`: advancing past the end clamps to the
 * end, and peeking past it yields NULL. Whitespace and comment
 * tokens stay in the stream, so callers are expected to skip them
 * explicitly (e.g. via parser_check()).
 *
 * @p filename and @p source are borrowed and must outlive the
 * parser; @p source must be non-NULL and NUL-terminated.
 */

typedef struct _parser_t parser_t;

/**
 * @brief Create a parser and lex @p source to completion.
 *
 * Lexical diagnostics are collected in the parser (see
 * parser_get_diags()); lexing errors never abort construction.
 *
 * @return Owned parser; release with delete_parser().
 */
parser_t *
create_parser(allocator_t *allocator, const char *filename, const char *source);

/**
 * @brief Release the parser and everything it owns (tokens and
 *        diagnostics). Idempotent, NULL-safe; clears @p *parser.
 */
void delete_parser(parser_t **parser);

/**
 * @brief True once a rule hit the recursion depth limit and the
 *        current subtree is being abandoned.
 *
 * After an abort, every read_xxx rule short-circuits to NULL
 * without reporting anything (no cascading diagnostics); the flag
 * bubbles up to the top level, where it fails the whole file's
 * parse (one parser per file isolates the damage — there is no
 * statement-level recovery).
 */
bool parser_is_aborted(parser_t *self);

/**
 * @brief Clear the abort flag.
 *
 * The top level's job once it has given up on the file and is
 * about to finish — never call this from expression rules.
 */
void parser_reset_aborted(parser_t *self);

/**
 * @brief Override the recursion depth limit (initially
 *        PARSER_MAX_STACK_DEPTH).
 *
 * A @p max_depth of 1 permits no nesting at all; SIZE_MAX disables
 * the guard (the caller owns the resulting stack overflow risk).
 */
void parser_set_max_depth(parser_t *self, size_t max_depth);

/** @brief The recursion depth limit in effect. */
size_t parser_get_max_depth(const parser_t *self);

/**
 * @brief Enter one recursive-descent level: the guard every
 *        recursing rule must honor.
 *
 * Call before recursing (e.g. the group rule before re-entering the
 * expression grammar); on success the depth counter grows by one.
 * At the limit this flags the parser as aborted, reports "expression
 * nesting is too deep (limit is N)" spanning @p loc (once per abort
 * episode — further pushes while already aborted stay silent), and
 * returns false — the caller must then bail out immediately and let
 * the abort bubble up to the top level (it fails the file's parse).
 * In this overflow scenario @p loc should normally be a point
 * location (begin == end, built with location_point()) at the token
 * that triggered the push, so the diagnostic flags one precise spot
 * rather than a vague span. Each successful push
 * must pair with exactly one parser_pop_stack() on every return
 * path.
 *
 * @return True to proceed, false when the depth limit aborted.
 */
bool parser_push_stack(parser_t *self, const location_t *loc);

/**
 * @brief A point location (begin == end) at the cursor's current
 *        token — the standard location to hand parser_push_stack().
 *
 * Diagnostics flag one precise spot: this is the token the parser
 * is about to consume, i.e. where the guarded rule would trip. At
 * end of input (no token under the cursor) a zeroed location is
 * returned so the push can still happen.
 *
 * @return location_point() at the current token's begin position.
 */
location_t parser_point_here(const parser_t *self);

/**
 * @brief Leave one recursive-descent level (the mandatory pair of a
 *        successful parser_push_stack()).
 *
 * A stray pop on zero depth is a caller bug; it clamps instead of
 * wrapping, so one unbalanced call cannot permanently disable the
 * depth guard.
 */
void parser_pop_stack(parser_t *self);

/** @brief The lexed token vector (whitespace/comments included).
 *  @return Borrowed vector; valid until delete_parser(). */
const vec_t *parser_get_tokens(const parser_t *self);

/** @brief The source filename passed to create_parser(); borrowed. */
const char *parser_get_filename(const parser_t *self);

/** @brief The source buffer passed to create_parser(); borrowed. */
const char *parser_get_source(const parser_t *self);

/** @brief The cursor position, always in [0, token_count]. */
size_t parser_get_position(const parser_t *self);

/**
 * @brief Set the cursor position directly (e.g. to rewind a failed
 *        trial parse back to a saved parser_get_position() value).
 *
 * A @p position beyond token_count clamps to token_count. Moving
 * both directions is safe; the cursor never leaves
 * [0, token_count].
 */
void parser_set_position(parser_t *self, size_t position);

/**
 * @brief Advance the cursor by @p offset.
 *
 * The cursor clamps to token_count (the end position): an @p offset
 * that would run past the end — including a huge one that would
 * overflow a naive addition — lands exactly on the end. An @p offset
 * of zero is a no-op.
 */
void parser_next(parser_t *self, size_t offset);

/**
 * @brief The token @p offset slots ahead of the cursor.
 *
 * @return Borrowed token, or NULL when the slot lies past the end of
 *         the stream (an overflowed @p offset counts as past it).
 */
const token_t *parser_peek(const parser_t *self, size_t offset);

/**
 * @brief The diagnostics produced by lexing; empty when the source
 *        lexed cleanly.
 *
 * @return Borrowed vector of `err_t *`; valid until delete_parser().
 */
const vec_t *parser_get_diags(const parser_t *self);

/**
 * @brief Append @p err to the parser's diagnostics.
 *
 * The parser takes ownership of @p err (it is released by
 * delete_parser()); passing NULL is a no-op. Rule readers use this
 * to report tokens that lexed fine but are semantically invalid
 * (e.g. an empty character literal).
 */
void parser_report(parser_t *self, err_t *err);

/**
 * @brief Check the token @p offset slots ahead against an expected
 *        @p type and @p str.
 *
 * @return True only when the slot holds a token whose type is
 *         @p type and whose source text equals @p str (compared via
 *         location_is); false when the slot is past the end or
 *         either side mismatches.
 */
bool parser_check(const parser_t *self,
                  size_t offset,
                  token_type_t type,
                  const char *str);

/** @brief Advance the cursor past any run of whitespace and comment
 *         tokens (TOKEN_TYPE_WHITESPACE, TOKEN_TYPE_COMMENT,
 *         TOKEN_TYPE_MULTILINE_COMMENT).
 *
 * Stops at the first token of another kind or at the end of the
 * stream (the cursor may land exactly on token_count).
 */
void parser_skip_whitespace(parser_t *self);

/** @brief Call a read_xxx rule as one guarded descent-tree edge.
 *
 * Expands to the guarded call pattern every rule must use when it
 * invokes another reader: push the depth guard (a point location at
 * the cursor via parser_point_here()), call, pop, then the abort
 * bubble check. Yields the callee's node, so it reads as an
 * expression: `node_t *n = READ_NODE(read_literal);`.
 *
 * On abort the callee's half-built tree is released here (the
 * callee owns everything it returns): the bubble carries NULL, not
 * an orphaned allocation. The macro does not — cannot — release
 * anything the *calling rule* holds in its own locals; rules that
 * own partially built nodes around a READ_NODE call must catch the
 * abort explicitly (see read_expr_prefix's guarded edges).
 *
 * Caveats, all stemming from being a macro:
 * - It **returns NULL from the calling rule** on push failure or
 *   abort — one READ_NODE line can exit the enclosing function.
 * - The call site's scope must see `parser` and `allocator` (every
 *   reader's parameter names; keep them).
 * - Declares internal variables named read_node_here / read_node —
 *   avoid those names around call sites.
 * - Uses the GNU statement-expression `({ ... })`: clang/gcc only,
 *   not portable to MSVC's cl. Prefixed with __extension__ so
 *   -Wgnu-statement-expression (and clangd) stay quiet about the
 *   deliberate extension use.
 *
 * @param reader  The reader to call, as a call expression (a
 *                function name or a compatible function pointer).
 */
#define READ_NODE(reader)                                                      \
  __extension__({                                                              \
    location_t read_node_here = parser_point_here(parser);                     \
    if (!parser_push_stack(parser, &read_node_here)) {                         \
      return NULL;                                                             \
    }                                                                          \
    node_t *read_node = reader(allocator, parser);                             \
    parser_pop_stack(parser);                                                  \
    if (parser_is_aborted(parser)) {                                           \
      delete_node(&read_node);                                                 \
      return NULL;                                                             \
    }                                                                          \
    read_node;                                                                 \
  })

/** @brief READ_NODE for rules that own a partially built node across
 *         the call.
 *
 * Same guarded edge as READ_NODE, plus abort-path ownership: when
 * the edge ends in a depth abort (or push failure), @p keep — an
 * lvalue the calling rule owns, e.g. its half-built chain root — is
 * released before returning NULL from the calling rule. Use this
 * wherever a caller-held node would otherwise be orphaned by
 * READ_NODE's early return.
 *
 * @param reader  The reader to call, as for READ_NODE.
 * @param keep    A node_t * lvalue owned by the caller; released
 *                (and nulled) only on the abort path.
 */
#define READ_NODE_KEEP(reader, keep)                                           \
  __extension__({                                                              \
    location_t read_node_here = parser_point_here(parser);                     \
    if (!parser_push_stack(parser, &read_node_here)) {                         \
      delete_node(&(keep));                                                    \
      return NULL;                                                             \
    }                                                                          \
    node_t *read_node = reader(allocator, parser);                             \
    parser_pop_stack(parser);                                                  \
    if (parser_is_aborted(parser)) {                                           \
      delete_node(&read_node);                                                 \
      delete_node(&(keep));                                                    \
      return NULL;                                                             \
    }                                                                          \
    read_node;                                                                 \
  })

typedef node_t* (*reader_fn_t)(allocator_t *allocator, parser_t *parser);
#ifdef __cplusplus
}
#endif
#endif

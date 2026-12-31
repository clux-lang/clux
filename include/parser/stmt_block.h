#ifndef _H_PARSER_STMT_BLOCK_
#define _H_PARSER_STMT_BLOCK_
#include "core/allocator.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif
/** @brief Base child slot of the block statement's item list: item
 *         @p i lives in STMT_BLOCK_ITEM0 + i. The list grows on
 *         demand; "{}" leaves it empty. */
#define STMT_BLOCK_ITEM0 0

/**
 * @file stmt_block.h
 * @brief Statement rule: the block, "{" stmts "}".
 *
 * A block is a braced, possibly empty sequence of statements — the
 * scoping unit of the statement layer. The body items are full
 * read_stmt calls, so a block nests blocks ("{ { } }"), statements
 * and every expression form, and the stmt_block -> read_stmt ->
 * stmt_block recursion rides the depth guard one C frame per level
 * through READ_NODE_KEEP.
 *
 * Slot layout of the NODE_TYPE_STMT_BLOCK node:
 * - STMT_BLOCK_ITEM0 + i: the i-th body item, in source order.
 *
 * Contract:
 * - no match: the lookahead is not the "{" symbol (including end of
 *   stream); returns NULL with the cursor untouched.
 * - match: consumes "{", each body item and "}"; whitespace is
 *   skipped around every part. The node's span starts at "{" and
 *   ends at the "}". An empty body ("{}") consumes both braces in
 *   one step with no items.
 * - error recovery (item missing): inside the body read_stmt yields
 *   nothing — either a token no statement starts with or end of
 *   stream: reports "missing '}'", rewinds to just after the last
 *   completed item (or the "{" for an empty prefix), keeps the
 *   items gathered so far, and still returns the node — the "{"
 *   already consumed guarantees progress. The offending lookahead
 *   stays visible to the caller. A body item that recovers
 *   internally (e.g. an expression statement missing its ";") is
 *   kept as an item and the loop continues.
 * - depth abort: bubbles up as NULL through READ_NODE_KEEP without a
 *   mid-state diagnostic; the partially built block and its items
 *   are released by the keep-guards along the recursion.
 */

/** @brief Read the block statement at the parser's cursor (see the
 *         @ref file contract above).
 *  @return The owned block node on match, NULL otherwise. */
node_t *read_stmt_block(allocator_t *allocator, parser_t *parser);
#ifdef __cplusplus
}
#endif
#endif

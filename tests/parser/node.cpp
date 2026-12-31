// Description: Unit tests for the parser generic tree node module
//              (src/parser/node.c plus the contract in
//              include/parser/node.h).
// Create: 2026-12-26
#include "core/allocator.h"
#include "core/vec.h"
#include "parser/cfunc.h"
#include "parser/node.h"
#include <cstdlib>
#include <gtest/gtest.h>

// Contract under test (mirrors the Doxygen block in
// include/parser/node.h):
//   - create_node: an empty node of the given type whose children
//     vector is empty.
//   - delete_node: recursively deletes the whole subtree, is
//     idempotent and NULL-safe, and clears *node.
//   - node_get_child: child at idx, or NULL when out of range or when
//     the slot is empty (after node_remove_child / hole-filling
//     node_set_child).
//   - node_remove_child: deletes the subtree at idx, the slot becomes
//     NULL (the vector does not shrink); out of range is a no-op.
//   - node_set_child: replaces the child at idx; grows the vector
//     with NULL holes when idx is beyond the size; deletes the old
//     subtree unless it is the same pointer.
//   - node_append: appends at the end, taking ownership.
//   - node_get_children: read-only index-ordered view of all slots.
//   - node_get_location: the node's stored [begin, end) span — a copy
//     made at create_node() time; zeroed when created with loc NULL.
//   - node_set_location: replaces the stored span with a copy of *loc,
//     or zeroes it when loc is NULL.
//
// The counting allocator below is the leak oracle: every block that
// create_node/create_vec allocate is counted, and TearDown asserts the
// count drops to zero, which is exactly what proves the recursive
// delete_node fix (it must free the node itself and every subtree,
// not only the children vector).

namespace {

// Allocation shape (deterministic, verified against src/core/vec.c):
//   create_allocator -> 1 block (the allocator struct itself)
//   create_node      -> 3 blocks (node struct + vec struct + the
//                      8-slot data array create_vec allocates)
constexpr size_t kAllocatorBlocks = 1;
constexpr size_t kBlocksPerNode = 3;

} // namespace

class TestNode : public ::testing::Test {
protected:
  // Counting allocation hooks: track live blocks so leak regressions
  // (e.g. delete_node forgetting to free the node itself again) fail
  // the TearDown assertion instead of passing silently.
  static size_t _live_blocks;

  static void *counting_alloc(size_t size) {
    ++_live_blocks;
    return std::malloc(size);
  }

  static void counting_free(void *ptr) {
    if (ptr != nullptr) {
      --_live_blocks;
    }
    std::free(ptr);
  }

  allocator_t *_allocator = nullptr;

  void SetUp() override {
    _live_blocks = 0;
    _allocator = create_allocator(counting_alloc, counting_free);
  }

  void TearDown() override {
    delete_allocator(&_allocator);
    EXPECT_EQ(_live_blocks, 0u)
        << "every node/vec block must have been released";
  }

  size_t live_blocks() const { return _live_blocks; }

  // Baseline after SetUp: only the allocator struct is live.
  size_t baseline() const { return kAllocatorBlocks; }

  allocator_t *allocator() const { return _allocator; }
};

size_t TestNode::_live_blocks = 0;

// ---------------------------------------------------------------------------
// create_node / node_get_type / node_get_children (empty)
// ---------------------------------------------------------------------------

/**
 * Verifies create_node round-trips every enum value through
 * node_get_type, starts with an empty children view, and that
 * delete_node clears the caller's pointer and releases the node's
 * blocks (live count returns to the baseline each iteration).
 */
TEST_F(TestNode, CreateNodeRoundTripsEveryEnumValue) {
  const node_type_t types[] = {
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
      // The initializer-list rules' nodes (src/parser/init_list.c and
      // src/parser/init_field.c): the named field ".name = expr"
      // (INIT_FIELD, slots INIT_FIELD_NAME/INIT_FIELD_VALUE) and the
      // initializer list itself "." [type] "{" elements "}"
      // (INIT_LIST, slots INIT_LIST_TYPE / INIT_LIST_FIELD0 + i).
      NODE_TYPE_INIT_FIELD,
      NODE_TYPE_INIT_LIST,
      // The unified cfunc rule's three node kinds plus the named-
      // parameter node (src/parser/cfunc.c and src/parser/argument.c):
      // read_cfunc creates the node as CFUNC_TYPE and retargets it to
      // DECLAR/IMPL after the fact via node_set_type; read_argument
      // produces the ARGUMENT node for "name: type" parameters.
      NODE_TYPE_CFUNC_IMPL,
      NODE_TYPE_CFUNC_DECLAR,
      NODE_TYPE_CFUNC_TYPE,
      NODE_TYPE_ARGUMENT,
      NODE_TYPE_EXPR_MEMBER,
      NODE_TYPE_EXPR_ADDROF,
      NODE_TYPE_EXPR_DEREF,
      NODE_TYPE_EXPR_GROUP,
      NODE_TYPE_EXPR_CALL,
      NODE_TYPE_EXPR_SUBSCRIPT,
      NODE_TYPE_EXPR_PLUS,
      NODE_TYPE_EXPR_NEG,
      NODE_TYPE_EXPR_NOT,
      NODE_TYPE_EXPR_LOGICAL_NOT,
      NODE_TYPE_EXPR_SIZEOF,
      NODE_TYPE_EXPR_ALIGNOF,
      NODE_TYPE_EXPR_TYPEOF,
      // The aggregate-form enums round out the table: FIELD is the
      // member rule's node; STRUCT_IMPL/CUNION_IMPL are the unified
      // struct/cunion rules' implementation forms and
      // STRUCT_DECLAR/CUNION_DECLAR their declaration forms
      // ("struct name;" / "cunion name;", relabeled via node_set_type
      // after the ";" dispatch check — src/parser/struct.c and
      // src/parser/cunion.c), and every enum value must round-trip
      // through create_node/node_get_type regardless.
      NODE_TYPE_FIELD,
      NODE_TYPE_STRUCT_DECLAR,
      NODE_TYPE_CUNION_DECLAR,
      NODE_TYPE_STRUCT_IMPL,
      NODE_TYPE_CUNION_IMPL,
      NODE_TYPE_ARRAY,
      // The pointer type rule's node ("*type", src/parser/pointer.c):
      // holds the pointee type expression in POINTER_TYPE (slot 0).
      NODE_TYPE_POINTER,
      // The const/volatile type qualifier rules' nodes
      // ("const type" / "volatile type", src/parser/const.c and
      // src/parser/volatile.c): each holds the qualified type
      // expression in CONST_TYPE / VOLATILE_TYPE (slot 0).
      NODE_TYPE_CONST,
      NODE_TYPE_VOLATILE,
      // The statement layer's nodes (src/parser/stmt_empty.c,
      // src/parser/stmt_expr.c and src/parser/stmt_block.c): the
      // empty statement holds no slot; the expression statement holds
      // its expression in STMT_EXPR_EXPR (slot 0); the block
      // statement holds its body items in STMT_BLOCK_ITEM0 + i.
      NODE_TYPE_STMT_EMPTY,
      NODE_TYPE_STMT_EXPR,
      NODE_TYPE_STMT_BLOCK,
      // The declaration statements (src/parser/stmt_func_declar.c,
      // src/parser/stmt_struct_declar.c and
      // src/parser/stmt_cunion_declar.c): each wraps the unified
      // rule's DECLAR node in its single STMT_*_DECLAR_DECLAR slot
      // (slot 0) and consumes the ";" the rule left behind. The
      // CFUNC wrapper predates this round; the struct/cunion pair was
      // missing from this table and joins now with the new enums.
      NODE_TYPE_STMT_CFUNC_DECLAR,
      NODE_TYPE_STMT_STRUCT_DECLAR,
      NODE_TYPE_STMT_CUNION_DECLAR,
  };
  for (node_type_t type : types) {
    node_t *node = create_node(allocator(), type, nullptr);
    ASSERT_NE(node, nullptr);
    EXPECT_EQ(node_get_type(node), type);
    const vec_t *children = node_get_children(node);
    ASSERT_NE(children, nullptr);
    EXPECT_EQ(vec_get_size(children), 0u)
        << "a fresh node must have no children";
    EXPECT_EQ(live_blocks(), baseline() + kBlocksPerNode);
    delete_node(&node);
    EXPECT_EQ(node, nullptr) << "delete_node must clear *node";
    EXPECT_EQ(live_blocks(), baseline());
  }
}

// ---------------------------------------------------------------------------
// delete_node: leak proof for single node and deep trees
// ---------------------------------------------------------------------------

/**
 * Verifies delete_node on a leaf releases exactly the node's own
 * blocks (node struct + children vec struct + vec data array) and
 * clears the out-param.
 */
TEST_F(TestNode, DeleteNodeFreesExactlyNodeBlocks) {
  node_t *node = create_node(allocator(), NODE_TYPE_LITERAL_STRING, nullptr);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(live_blocks(), baseline() + kBlocksPerNode);
  delete_node(&node);
  EXPECT_EQ(node, nullptr);
  EXPECT_EQ(live_blocks(), baseline())
      << "delete_node must free the node itself, not only its children";
}

/**
 * Verifies delete_node recursively frees a 3-level tree (root + 2
 * middles + 4 leaves = 7 nodes = 21 blocks). This is the direct leak
 * proof of the recursive-delete fix: a leak at any level would leave
 * live_blocks above the baseline and fail TearDown.
 */
TEST_F(TestNode, DeleteNodeDeepTreeFreesAllSubtreeNodes) {
  node_t *root = create_node(allocator(), NODE_TYPE_PROGRAM, nullptr);
  ASSERT_NE(root, nullptr);
  for (int mid = 0; mid < 2; mid++) {
    node_t *middle = create_node(allocator(), NODE_TYPE_LITERAL_IDENTIFIER, nullptr);
    ASSERT_NE(middle, nullptr);
    node_append(root, middle);
    for (int leaf = 0; leaf < 2; leaf++) {
      node_t *leaf_node = create_node(allocator(), NODE_TYPE_LITERAL_NUMERIC, nullptr);
      ASSERT_NE(leaf_node, nullptr);
      node_append(middle, leaf_node);
    }
  }
  EXPECT_EQ(live_blocks(), baseline() + 7 * kBlocksPerNode);
  delete_node(&root);
  EXPECT_EQ(root, nullptr);
  EXPECT_EQ(live_blocks(), baseline())
      << "all 7 subtree nodes (21 blocks) must be freed by one delete";
}

/**
 * Verifies delete_node's idempotence and NULL-safety contract: a NULL
 * double-pointer, a pointer to a NULL node, and a repeated call after
 * a successful delete (through the cleared pointer) are all harmless.
 */
TEST_F(TestNode, DeleteNodeIsIdempotentAndNullSafe) {
  delete_node(nullptr); // NULL double-pointer, twice.
  delete_node(nullptr);
  node_t *node = nullptr;
  delete_node(&node); // Pointer to NULL node, twice.
  delete_node(&node);
  EXPECT_EQ(node, nullptr);
  node = create_node(allocator(), NODE_TYPE_ERROR, nullptr);
  ASSERT_NE(node, nullptr);
  delete_node(&node);
  delete_node(&node); // Second call through the cleared pointer.
  EXPECT_EQ(node, nullptr);
  EXPECT_EQ(live_blocks(), baseline());
}

// ---------------------------------------------------------------------------
// node_get_child
// ---------------------------------------------------------------------------

/**
 * Verifies node_get_child returns NULL on an empty node, for idx equal
 * to the size, and for an idx far beyond the size; an in-range child
 * is returned by identity.
 */
TEST_F(TestNode, NodeGetChildReturnsNullOutOfRangeAndOnEmpty) {
  node_t *root = create_node(allocator(), NODE_TYPE_PROGRAM, nullptr);
  ASSERT_NE(root, nullptr);
  EXPECT_EQ(node_get_child(root, 0), nullptr) << "empty node: idx 0";
  EXPECT_EQ(node_get_child(root, 1), nullptr) << "empty node: idx 1";
  node_t *child = create_node(allocator(), NODE_TYPE_LITERAL_IDENTIFIER, nullptr);
  ASSERT_NE(child, nullptr);
  node_append(root, child);
  EXPECT_EQ(node_get_child(root, 0), child);
  EXPECT_EQ(node_get_child(root, 1), nullptr) << "idx == size";
  EXPECT_EQ(node_get_child(root, 100), nullptr) << "idx far beyond size";
  delete_node(&root);
}

// ---------------------------------------------------------------------------
// node_remove_child
// ---------------------------------------------------------------------------

/**
 * Verifies node_remove_child deletes the subtree at idx (its blocks
 * drop from the live count), leaves a NULL slot without shrinking the
 * vector, keeps the neighbouring children intact, and is a no-op for
 * an out-of-range idx.
 */
TEST_F(TestNode, NodeRemoveChildDeletesSubtreeAndLeavesNullSlot) {
  node_t *root = create_node(allocator(), NODE_TYPE_PROGRAM, nullptr);
  node_t *keep0 = create_node(allocator(), NODE_TYPE_LITERAL_NUMERIC, nullptr);
  node_t *victim = create_node(allocator(), NODE_TYPE_LITERAL_STRING, nullptr);
  node_t *victim_child = create_node(allocator(), NODE_TYPE_LITERAL_CHAR, nullptr);
  node_t *keep2 = create_node(allocator(), NODE_TYPE_LITERAL_IDENTIFIER, nullptr);
  ASSERT_NE(root, nullptr);
  ASSERT_NE(keep0, nullptr);
  ASSERT_NE(victim, nullptr);
  ASSERT_NE(victim_child, nullptr);
  ASSERT_NE(keep2, nullptr);
  node_append(root, keep0);
  node_append(root, victim);
  node_append(root, keep2);
  node_append(victim, victim_child);
  const size_t before = live_blocks();
  node_remove_child(root, 1);
  // The whole victim subtree (victim + its child = 2 nodes) is freed,
  // the vector does not shrink, and the neighbours are untouched.
  EXPECT_EQ(live_blocks(), before - 2 * kBlocksPerNode)
      << "the removed subtree must be freed";
  const vec_t *children = node_get_children(root);
  EXPECT_EQ(vec_get_size(children), 3u)
      << "remove must not shrink the children vector";
  EXPECT_EQ(node_get_child(root, 0), keep0);
  EXPECT_EQ(node_get_child(root, 1), nullptr) << "slot must become empty";
  EXPECT_EQ(node_get_child(root, 2), keep2);
  // Out-of-range removal is a no-op: nothing freed, size unchanged.
  node_remove_child(root, 3);
  EXPECT_EQ(vec_get_size(node_get_children(root)), 3u);
  EXPECT_EQ(live_blocks(), before - 2 * kBlocksPerNode);
  delete_node(&root);
}

/**
 * Verifies removing an already-removed (NULL) slot is safe: the vector
 * stays the same size and no blocks are freed or leaked (delete_node
 * handles the NULL slot the vec_set returns).
 */
TEST_F(TestNode, NodeRemoveChildOnNullSlotIsSafe) {
  node_t *root = create_node(allocator(), NODE_TYPE_PROGRAM, nullptr);
  node_t *child = create_node(allocator(), NODE_TYPE_LITERAL_STRING, nullptr);
  ASSERT_NE(root, nullptr);
  ASSERT_NE(child, nullptr);
  node_append(root, child);
  node_remove_child(root, 0);
  const size_t before = live_blocks();
  node_remove_child(root, 0); // Slot is already NULL.
  EXPECT_EQ(vec_get_size(node_get_children(root)), 1u);
  EXPECT_EQ(node_get_child(root, 0), nullptr);
  EXPECT_EQ(live_blocks(), before) << "no blocks may move on a NULL slot";
  delete_node(&root);
}

// ---------------------------------------------------------------------------
// node_set_child
// ---------------------------------------------------------------------------

/**
 * Verifies node_set_child replaces an existing child: the old subtree
 * is freed (live count drops by its blocks) and the new child is
 * visible through node_get_child.
 */
TEST_F(TestNode, NodeSetChildReplacesAndDeletesOldSubtree) {
  node_t *root = create_node(allocator(), NODE_TYPE_PROGRAM, nullptr);
  node_t *old = create_node(allocator(), NODE_TYPE_LITERAL_STRING, nullptr);
  node_t *old_child = create_node(allocator(), NODE_TYPE_LITERAL_CHAR, nullptr);
  node_t *replacement = create_node(allocator(), NODE_TYPE_LITERAL_NUMERIC, nullptr);
  ASSERT_NE(root, nullptr);
  ASSERT_NE(old, nullptr);
  ASSERT_NE(old_child, nullptr);
  ASSERT_NE(replacement, nullptr);
  node_append(root, old);
  node_append(old, old_child);
  const size_t live_with_all = live_blocks();
  node_set_child(root, 0, replacement);
  EXPECT_EQ(live_blocks(), live_with_all - 2 * kBlocksPerNode)
      << "the replaced subtree (old + its child) must be freed";
  EXPECT_EQ(node_get_child(root, 0), replacement);
  EXPECT_EQ(node_get_type(node_get_child(root, 0)), NODE_TYPE_LITERAL_NUMERIC);
  delete_node(&root);
}

/**
 * Verifies node_set_child does NOT free the old child when it is the
 * same pointer as the new one (no self-delete): no blocks move, the
 * child stays readable, and the later tree delete does not double-free
 * (TearDown's zero-live assertion would catch it).
 */
TEST_F(TestNode, NodeSetChildSamePointerDoesNotSelfDelete) {
  node_t *root = create_node(allocator(), NODE_TYPE_PROGRAM, nullptr);
  node_t *child = create_node(allocator(), NODE_TYPE_LITERAL_NUMERIC, nullptr);
  ASSERT_NE(root, nullptr);
  ASSERT_NE(child, nullptr);
  node_append(root, child);
  const size_t before = live_blocks();
  node_set_child(root, 0, child);
  EXPECT_EQ(live_blocks(), before)
      << "re-setting the same child must not free anything";
  EXPECT_EQ(node_get_child(root, 0), child);
  delete_node(&root);
}

/**
 * Verifies node_set_child beyond the current size grows the vector
 * with NULL holes: the target slot is set, the intermediate slots read
 * as NULL, the target child is visible, and the holes stay usable for
 * a later set (and for delete_node's recursion).
 */
TEST_F(TestNode, NodeSetChildBeyondSizeGrowsWithNullHoles) {
  node_t *root = create_node(allocator(), NODE_TYPE_PROGRAM, nullptr);
  node_t *far = create_node(allocator(), NODE_TYPE_LITERAL_STRING, nullptr);
  node_t *hole_filler = create_node(allocator(), NODE_TYPE_LITERAL_CHAR, nullptr);
  ASSERT_NE(root, nullptr);
  ASSERT_NE(far, nullptr);
  ASSERT_NE(hole_filler, nullptr);
  node_set_child(root, 3, far); // Empty vector: grow to size 4.
  const vec_t *children = node_get_children(root);
  EXPECT_EQ(vec_get_size(children), 4u);
  EXPECT_EQ(node_get_child(root, 0), nullptr) << "hole 0";
  EXPECT_EQ(node_get_child(root, 1), nullptr) << "hole 1";
  EXPECT_EQ(node_get_child(root, 2), nullptr) << "hole 2";
  EXPECT_EQ(node_get_child(root, 3), far);
  EXPECT_EQ(node_get_type(node_get_child(root, 3)), NODE_TYPE_LITERAL_STRING);
  // The intermediate hole is usable by a later set.
  node_set_child(root, 1, hole_filler);
  EXPECT_EQ(vec_get_size(node_get_children(root)), 4u)
      << "filling a hole must not grow the vector again";
  EXPECT_EQ(node_get_child(root, 1), hole_filler);
  EXPECT_EQ(node_get_child(root, 3), far);
  delete_node(&root);
}

// ---------------------------------------------------------------------------
// node_append / node_get_children
// ---------------------------------------------------------------------------

/**
 * Verifies node_append appends at the end in order and that
 * node_get_children exposes an index-ordered view: three appends grow
 * the size from 0 to 3 and the view returns exactly the appended
 * pointers in order, matching node_get_child for each index.
 */
TEST_F(TestNode, NodeAppendPreservesOrderInView) {
  node_t *root = create_node(allocator(), NODE_TYPE_PROGRAM, nullptr);
  node_t *first = create_node(allocator(), NODE_TYPE_LITERAL_NUMERIC, nullptr);
  node_t *second = create_node(allocator(), NODE_TYPE_LITERAL_IDENTIFIER, nullptr);
  node_t *third = create_node(allocator(), NODE_TYPE_LITERAL_STRING, nullptr);
  ASSERT_NE(root, nullptr);
  ASSERT_NE(first, nullptr);
  ASSERT_NE(second, nullptr);
  ASSERT_NE(third, nullptr);
  EXPECT_EQ(vec_get_size(node_get_children(root)), 0u);
  node_append(root, first);
  EXPECT_EQ(vec_get_size(node_get_children(root)), 1u);
  node_append(root, second);
  node_append(root, third);
  const vec_t *children = node_get_children(root);
  ASSERT_EQ(vec_get_size(children), 3u);
  EXPECT_EQ(vec_get_const(children, 0), first);
  EXPECT_EQ(vec_get_const(children, 1), second);
  EXPECT_EQ(vec_get_const(children, 2), third);
  EXPECT_EQ(node_get_child(root, 0), first);
  EXPECT_EQ(node_get_child(root, 1), second);
  EXPECT_EQ(node_get_child(root, 2), third);
  delete_node(&root);
}

// ---------------------------------------------------------------------------
// node_get_location (create_node's loc parameter)
// ---------------------------------------------------------------------------

/**
 * Verifies create_node with a NULL loc stores an all-zero location:
 * node_get_location returns a non-NULL pointer whose filename, both
 * offsets, columns, and lines are zeroed (the memset branch in
 * create_node).
 */
TEST_F(TestNode, CreateNodeWithNullLocStoresZeroLocation) {
  node_t *node = create_node(allocator(), NODE_TYPE_LITERAL_IDENTIFIER,
                             nullptr);
  ASSERT_NE(node, nullptr);
  const location_t *loc = node_get_location(node);
  ASSERT_NE(loc, nullptr);
  EXPECT_EQ(loc->filename, nullptr);
  EXPECT_EQ(loc->begin.offset, nullptr);
  EXPECT_EQ(loc->begin.column, 0u);
  EXPECT_EQ(loc->begin.line, 0u);
  EXPECT_EQ(loc->end.offset, nullptr);
  EXPECT_EQ(loc->end.column, 0u);
  EXPECT_EQ(loc->end.line, 0u);
  delete_node(&node);
}

/**
 * Verifies create_node with a non-NULL loc copies it field by field:
 * node_get_location returns the stored copy (a different address than
 * the caller's location) with identical filename pointer and
 * begin/end offsets, columns, and lines, and the copied span still
 * decodes to the original text through location_is.
 */
TEST_F(TestNode, CreateNodeWithLocCopiesLocationFieldByField) {
  static const char *src = "hello";
  location_t loc;
  loc.filename = "loc.clx";
  loc.begin.offset = src;
  loc.begin.column = 5u;
  loc.begin.line = 2u;
  loc.end.offset = src + 5;
  loc.end.column = 10u;
  loc.end.line = 2u;
  node_t *node = create_node(allocator(), NODE_TYPE_LITERAL_IDENTIFIER, &loc);
  ASSERT_NE(node, nullptr);
  const location_t *stored = node_get_location(node);
  ASSERT_NE(stored, nullptr);
  EXPECT_NE(stored, &loc) << "the node must store a copy, not the pointer";
  EXPECT_EQ(stored->filename, loc.filename);
  EXPECT_EQ(stored->begin.offset, loc.begin.offset);
  EXPECT_EQ(stored->begin.column, loc.begin.column);
  EXPECT_EQ(stored->begin.line, loc.begin.line);
  EXPECT_EQ(stored->end.offset, loc.end.offset);
  EXPECT_EQ(stored->end.column, loc.end.column);
  EXPECT_EQ(stored->end.line, loc.end.line);
  EXPECT_TRUE(location_is(stored, "hello"))
      << "the copied span must still decode to the source text";
  delete_node(&node);
}

// ---------------------------------------------------------------------------
// node_set_location
// ---------------------------------------------------------------------------

/**
 * Verifies node_set_location replaces the stored location with a copy
 * of the caller's location: node_get_location returns a different
 * address than the caller's struct, with identical filename pointer and
 * begin/end offsets, columns, and lines, and the new span still decodes
 * to the original text through location_is.
 */
TEST_F(TestNode, NodeSetLocationCopiesNewLocationFieldByField) {
  static const char *src = "world";
  location_t loc;
  loc.filename = "set.clx";
  loc.begin.offset = src;
  loc.begin.column = 3u;
  loc.begin.line = 7u;
  loc.end.offset = src + 5;
  loc.end.column = 8u;
  loc.end.line = 7u;
  node_t *node = create_node(allocator(), NODE_TYPE_LITERAL_IDENTIFIER,
                             nullptr);
  ASSERT_NE(node, nullptr);
  node_set_location(node, &loc);
  const location_t *stored = node_get_location(node);
  ASSERT_NE(stored, nullptr);
  EXPECT_NE(stored, &loc) << "the node must store a copy, not the pointer";
  EXPECT_EQ(stored->filename, loc.filename);
  EXPECT_EQ(stored->begin.offset, loc.begin.offset);
  EXPECT_EQ(stored->begin.column, loc.begin.column);
  EXPECT_EQ(stored->begin.line, loc.begin.line);
  EXPECT_EQ(stored->end.offset, loc.end.offset);
  EXPECT_EQ(stored->end.column, loc.end.column);
  EXPECT_EQ(stored->end.line, loc.end.line);
  EXPECT_TRUE(location_is(stored, "world"))
      << "the set span must still decode to the source text";
  delete_node(&node);
}

/**
 * Verifies node_set_location with a NULL loc resets the stored location
 * to all zeros, even when the node previously held a non-zero span.
 */
TEST_F(TestNode, NodeSetLocationNullResetsToZero) {
  static const char *src = "reset";
  location_t loc;
  loc.filename = "reset.clx";
  loc.begin.offset = src;
  loc.begin.column = 1u;
  loc.begin.line = 1u;
  loc.end.offset = src + 5;
  loc.end.column = 6u;
  loc.end.line = 1u;
  node_t *node = create_node(allocator(), NODE_TYPE_LITERAL_IDENTIFIER,
                             &loc);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node_get_location(node)->begin.line, 1u)
      << "precondition: the node starts with a non-zero location";
  node_set_location(node, nullptr);
  const location_t *stored = node_get_location(node);
  ASSERT_NE(stored, nullptr);
  EXPECT_EQ(stored->filename, nullptr);
  EXPECT_EQ(stored->begin.offset, nullptr);
  EXPECT_EQ(stored->begin.column, 0u);
  EXPECT_EQ(stored->begin.line, 0u);
  EXPECT_EQ(stored->end.offset, nullptr);
  EXPECT_EQ(stored->end.column, 0u);
  EXPECT_EQ(stored->end.line, 0u);
  delete_node(&node);
}

/**
 * Verifies node_set_location overwrites a previously stored location:
 * after a second set the node reports the second span (both offset
 * range and decoded text), with no trace of the first span.
 */
TEST_F(TestNode, NodeSetLocationOverwritesExistingLocation) {
  static const char *first_src = "first";
  static const char *second_src = "second!";
  location_t first;
  first.filename = "a.clx";
  first.begin.offset = first_src;
  first.begin.column = 1u;
  first.begin.line = 1u;
  first.end.offset = first_src + 5;
  first.end.column = 6u;
  first.end.line = 1u;
  location_t second;
  second.filename = "b.clx";
  second.begin.offset = second_src;
  second.begin.column = 4u;
  second.begin.line = 9u;
  second.end.offset = second_src + 7;
  second.end.column = 11u;
  second.end.line = 9u;
  node_t *node = create_node(allocator(), NODE_TYPE_LITERAL_STRING, &first);
  ASSERT_NE(node, nullptr);
  node_set_location(node, &second);
  const location_t *stored = node_get_location(node);
  ASSERT_NE(stored, nullptr);
  EXPECT_EQ(stored->filename, second.filename);
  EXPECT_EQ(stored->begin.offset, second.begin.offset);
  EXPECT_EQ(stored->begin.line, second.begin.line);
  EXPECT_EQ(stored->end.offset, second.end.offset);
  EXPECT_EQ(stored->end.column, second.end.column);
  EXPECT_FALSE(location_is(stored, "first"))
      << "the overwritten span must not decode to the old text";
  EXPECT_TRUE(location_is(stored, "second!"))
      << "the node must report the second span's text";
  delete_node(&node);
}

// ---------------------------------------------------------------------------
// node_set_type
// ---------------------------------------------------------------------------

/**
 * Verifies node_set_type retargets the node's reported type while
 * leaving everything else untouched: a node created as
 * NODE_TYPE_CFUNC_TYPE (read_cfunc's permissive creation type) with a
 * child in slot CFUNC_NAME and a stored location is retargeted to
 * NODE_TYPE_CFUNC_IMPL; afterwards node_get_type reports the new
 * value, the child is still the exact same pointer in the same slot,
 * and the location still decodes to the original span — the retarget
 * used by the unified cfunc reader must not disturb the gathered
 * children or the recorded span.
 */
TEST_F(TestNode, NodeSetTypeRetargetsKeepsChildrenAndLocation) {
  static const char *src = "cfunc f ()";
  location_t loc;
  loc.filename = "set.clx";
  loc.begin.offset = src;
  loc.begin.column = 1u;
  loc.begin.line = 1u;
  loc.end.offset = src + 10;
  loc.end.column = 11u;
  loc.end.line = 1u;
  node_t *node = create_node(allocator(), NODE_TYPE_CFUNC_TYPE, &loc);
  ASSERT_NE(node, nullptr);
  node_t *child =
      create_node(allocator(), NODE_TYPE_LITERAL_IDENTIFIER, nullptr);
  ASSERT_NE(child, nullptr);
  node_set_child(node, CFUNC_NAME, child);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_CFUNC_TYPE)
      << "precondition: the node starts as the permissive creation type";
  node_set_type(node, NODE_TYPE_CFUNC_IMPL);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_CFUNC_IMPL)
      << "node_get_type must report the retargeted value";
  EXPECT_EQ(node_get_child(node, CFUNC_NAME), child)
      << "the gathered child must be the exact same pointer, same slot";
  EXPECT_TRUE(location_is(node_get_location(node), "cfunc f ()"))
      << "the recorded span must survive the retarget untouched";
  node_set_type(node, NODE_TYPE_CFUNC_DECLAR);
  EXPECT_EQ(node_get_type(node), NODE_TYPE_CFUNC_DECLAR)
      << "a second retarget must take effect the same way";
  EXPECT_EQ(node_get_child(node, CFUNC_NAME), child);
  delete_node(&node);
}

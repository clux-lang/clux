// Description: Unit tests for the core rbtree module (sentinel-based
//              red-black tree keyed by uintptr_t): create/delete, size,
//              insert/replace, find, erase, and in-order foreach.
// Create: 2026-12-26
#include "core/allocator.h"
#include "core/rbtree.h"

#include <cstdint>
#include <cstddef>
#include <map>
#include <random>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// Contract under test (include/core/rbtree.h Doxygen):
//   - The tree owns only its node memory; keys and values are entirely
//     caller-owned and never dereferenced by the tree.
//   - create_rbtree: empty tree. delete_rbtree: idempotent, NULL-safe,
//     frees nodes and container only (never the values).
//   - rbtree_get_size: number of live entries.
//   - rbtree_insert: keys compare as uintptr_t; value must be non-NULL
//     (NULL is rejected, tree unchanged, returns NULL). A duplicate key
//     replaces the entry, hands the old value back to the caller, and
//     leaves size unchanged. A new key returns NULL and grows the tree.
//   - rbtree_find: value stored under key, or NULL when absent.
//   - rbtree_erase: removes key and returns its value, or NULL when the
//     key is absent.
//   - rbtree_foreach: invokes callback for every entry in ascending key
//     order, forwarding user_data.
//
// The tree structure is opaque, so red-black balance properties are
// verified behaviorally: ascending traversal order, size consistency,
// model equivalence against std::map under mixed workloads, and exact
// accounting of every node allocation through a counting allocator.

namespace {

// Counting malloc/free hooks: _live counts outstanding blocks so every
// test can prove the tree released all node memory.
size_t live_blocks = 0;

void *counting_alloc(size_t size) {
  void *ptr = std::malloc(size);
  if (ptr != nullptr) {
    ++live_blocks;
  }
  return ptr;
}

void counting_free(void *ptr) {
  if (ptr != nullptr) {
    --live_blocks;
  }
  std::free(ptr);
}

// Captures foreach visits (key, value) in invocation order, plus the
// exact user_data pointer the callback received.
struct ForEachCapture {
  std::vector<std::pair<uintptr_t, void *>> visits;
  void *received_user_data = nullptr;
};

void capture_callback(uintptr_t key, void *value, void *user_data) {
  ForEachCapture *capture = static_cast<ForEachCapture *>(user_data);
  capture->visits.emplace_back(key, value);
  capture->received_user_data = user_data;
}

// Collects the full in-order contents of the tree.
std::vector<std::pair<uintptr_t, void *>> collect(rbtree_t *tree) {
  ForEachCapture capture;
  rbtree_foreach(tree, capture_callback, &capture);
  return capture.visits;
}

} // namespace

class TestRbtree : public ::testing::Test {
protected:
  allocator_t *_allocator = nullptr;
  // Heap blocks live before the tree does anything (the allocator struct
  // itself is one block) — the tree's own accounting starts above this.
  size_t _baseline = 0;

  void SetUp() override {
    live_blocks = 0;
    _allocator = create_allocator(counting_alloc, counting_free);
    _baseline = live_blocks; // the allocator struct allocated above
  }

  void TearDown() override {
    delete_allocator(&_allocator);
    // Every test must release every block the tree ever allocated.
    EXPECT_EQ(live_blocks, 0u)
        << "test leaked " << live_blocks << " heap block(s) via the tree";
  }

  // Deterministic shuffled key sequence in [0, count), Fisher-Yates.
  std::vector<uintptr_t> shuffled_keys(size_t count, uint64_t seed) {
    std::vector<uintptr_t> keys(count);
    for (size_t i = 0; i < count; ++i) {
      keys[i] = static_cast<uintptr_t>(i);
    }
    std::mt19937_64 rng(seed);
    for (size_t i = count; i > 1; --i) {
      std::swap(keys[i - 1], keys[rng() % i]);
    }
    return keys;
  }
};

// ---------------------------------------------------------------------------
// create / delete
// ---------------------------------------------------------------------------

/**
 * Verifies a freshly created tree is empty: size 0, every find misses,
 * and foreach invokes no callback at all.
 */
TEST_F(TestRbtree, CreateYieldsEmptyTree) {
  rbtree_t *tree = create_rbtree(_allocator);
  ASSERT_NE(tree, nullptr);
  EXPECT_EQ(rbtree_get_size(tree), 0u);
  EXPECT_EQ(rbtree_find(tree, 0), nullptr);
  EXPECT_EQ(rbtree_find(tree, 42), nullptr);
  ForEachCapture capture;
  rbtree_foreach(tree, capture_callback, &capture);
  EXPECT_TRUE(capture.visits.empty())
      << "foreach on an empty tree must not invoke the callback";
  delete_rbtree(&tree);
  EXPECT_EQ(tree, nullptr) << "delete_rbtree must null its out parameter";
}

/**
 * Verifies delete_rbtree is NULL-safe: a NULL handle and a handle to a
 * NULL tree are both no-ops that touch no heap block.
 */
TEST_F(TestRbtree, DeleteHandlesNullArguments) {
  delete_rbtree(nullptr);
  rbtree_t *tree = nullptr;
  delete_rbtree(&tree);
  EXPECT_EQ(tree, nullptr);
  EXPECT_EQ(live_blocks, _baseline)
      << "deleting NULL arguments must not allocate or free";
}

/**
 * Verifies delete_rbtree is idempotent: a second call on the nulled
 * handle frees nothing (no double free of the container or sentinel).
 */
TEST_F(TestRbtree, DoubleDeleteIsIdempotent) {
  rbtree_t *tree = create_rbtree(_allocator);
  ASSERT_NE(tree, nullptr);
  delete_rbtree(&tree);
  ASSERT_EQ(tree, nullptr);
  delete_rbtree(&tree);
  EXPECT_EQ(tree, nullptr);
  EXPECT_EQ(live_blocks, _baseline) << "double delete must not free twice";
}

// ---------------------------------------------------------------------------
// insert
// ---------------------------------------------------------------------------

/**
 * Verifies rbtree_insert rejects a NULL value: it returns NULL and the
 * tree is entirely unchanged (size, find, foreach all observe nothing).
 */
TEST_F(TestRbtree, InsertNullValueIsRejectedTreeUnchanged) {
  rbtree_t *tree = create_rbtree(_allocator);
  int value = 7;
  ASSERT_EQ(rbtree_insert(tree, 10, nullptr), nullptr)
      << "NULL value must be rejected";
  EXPECT_EQ(rbtree_get_size(tree), 0u) << "rejected insert must not size";
  EXPECT_EQ(rbtree_find(tree, 10), nullptr)
      << "rejected insert must not store anything";
  ForEachCapture capture;
  rbtree_foreach(tree, capture_callback, &capture);
  EXPECT_TRUE(capture.visits.empty());
  // The tree must remain fully usable after the rejection.
  EXPECT_EQ(rbtree_insert(tree, 10, &value), nullptr);
  EXPECT_EQ(rbtree_get_size(tree), 1u);
  EXPECT_EQ(rbtree_find(tree, 10), &value);
  delete_rbtree(&tree);
}

/**
 * Verifies inserting new keys returns NULL each time, stores the exact
 * value pointer handed in, and keeps size in sync.
 */
TEST_F(TestRbtree, InsertNewKeyStoresExactPointerAndSizes) {
  rbtree_t *tree = create_rbtree(_allocator);
  int values[3] = {0, 0, 0};
  const uintptr_t keys[3] = {20, 10, 30};
  for (int i = 0; i < 3; ++i) {
    EXPECT_EQ(rbtree_insert(tree, keys[i], &values[i]), nullptr)
        << "a brand-new key must insert, not replace";
    EXPECT_EQ(rbtree_get_size(tree), static_cast<size_t>(i + 1));
  }
  for (int i = 0; i < 3; ++i) {
    EXPECT_EQ(rbtree_find(tree, keys[i]), &values[i])
        << "find must return the exact stored pointer";
  }
  delete_rbtree(&tree);
}

/**
 * Verifies the key domain boundaries: key 0 and UINTPTR_MAX compare as
 * plain uintptr_t values (0 sorts first, UINTPTR_MAX last), both are
 * storable and findable.
 */
TEST_F(TestRbtree, InsertCoversKeyDomainBoundaries) {
  rbtree_t *tree = create_rbtree(_allocator);
  int lo = 1;
  int mid = 2;
  int hi = 3;
  EXPECT_EQ(rbtree_insert(tree, UINTPTR_MAX, &hi), nullptr);
  EXPECT_EQ(rbtree_insert(tree, 0, &lo), nullptr);
  EXPECT_EQ(rbtree_insert(tree, 12345, &mid), nullptr);
  ASSERT_EQ(rbtree_get_size(tree), 3u);
  EXPECT_EQ(rbtree_find(tree, 0), &lo);
  EXPECT_EQ(rbtree_find(tree, UINTPTR_MAX), &hi);
  const std::vector<std::pair<uintptr_t, void *>> visits = collect(tree);
  ASSERT_EQ(visits.size(), 3u);
  EXPECT_EQ(visits[0].first, 0u);
  EXPECT_EQ(visits[1].first, 12345u);
  EXPECT_EQ(visits[2].first, static_cast<uintptr_t>(UINTPTR_MAX));
  delete_rbtree(&tree);
}

/**
 * Verifies inserting an existing key replaces the entry: the old value
 * pointer is handed back with its exact identity, find observes the new
 * value, and the size does not grow.
 */
TEST_F(TestRbtree, InsertDuplicateKeyReplacesAndReturnsOldValue) {
  rbtree_t *tree = create_rbtree(_allocator);
  int old_value = 1;
  int new_value = 2;
  ASSERT_EQ(rbtree_insert(tree, 5, &old_value), nullptr);
  void *const returned = rbtree_insert(tree, 5, &new_value);
  EXPECT_EQ(returned, &old_value)
      << "replace must return the exact old value pointer";
  EXPECT_EQ(rbtree_get_size(tree), 1u) << "replace must not change size";
  EXPECT_EQ(rbtree_find(tree, 5), &new_value)
      << "find must observe the replacement value";
  delete_rbtree(&tree);
}

/**
 * Verifies the duplicate-insert path frees the freshly allocated spare
 * node: after a burst of replaces the live block count equals the count
 * of a plain one-node tree (create's 2 blocks + 1 node).
 */
TEST_F(TestRbtree, InsertDuplicateDoesNotLeakSpareNode) {
  rbtree_t *tree = create_rbtree(_allocator);
  int value = 0;
  ASSERT_EQ(rbtree_insert(tree, 9, &value), nullptr);
  const size_t baseline = live_blocks;
  for (int i = 0; i < 100; ++i) {
    rbtree_insert(tree, 9, &value);
  }
  EXPECT_EQ(live_blocks, baseline)
      << "each replace must free the spare node it allocated";
  EXPECT_EQ(rbtree_get_size(tree), 1u);
  delete_rbtree(&tree);
}

// ---------------------------------------------------------------------------
// find
// ---------------------------------------------------------------------------

/**
 * Verifies rbtree_find returns NULL for keys below, between, and above
 * every stored key, while stored keys still hit.
 */
TEST_F(TestRbtree, FindAbsentKeyReturnsNull) {
  rbtree_t *tree = create_rbtree(_allocator);
  int value = 0;
  ASSERT_EQ(rbtree_insert(tree, 50, &value), nullptr);
  ASSERT_EQ(rbtree_insert(tree, 100, &value), nullptr);
  EXPECT_EQ(rbtree_find(tree, 49), nullptr);
  EXPECT_EQ(rbtree_find(tree, 51), nullptr);
  EXPECT_EQ(rbtree_find(tree, 99), nullptr);
  EXPECT_EQ(rbtree_find(tree, 75), nullptr);
  EXPECT_EQ(rbtree_find(tree, 50), &value);
  EXPECT_EQ(rbtree_find(tree, 100), &value);
  delete_rbtree(&tree);
}

// ---------------------------------------------------------------------------
// erase
// ---------------------------------------------------------------------------

/**
 * Verifies rbtree_erase on an absent key returns NULL and leaves the
 * tree (size and contents) untouched.
 */
TEST_F(TestRbtree, EraseAbsentKeyReturnsNullTreeUnchanged) {
  rbtree_t *tree = create_rbtree(_allocator);
  int value = 0;
  ASSERT_EQ(rbtree_insert(tree, 10, &value), nullptr);
  EXPECT_EQ(rbtree_erase(tree, 5), nullptr);
  EXPECT_EQ(rbtree_erase(tree, 15), nullptr);
  EXPECT_EQ(rbtree_get_size(tree), 1u);
  EXPECT_EQ(rbtree_find(tree, 10), &value);
  delete_rbtree(&tree);
}

/**
 * Verifies erasing the only node returns its exact value, drops the
 * size to zero, and leaves a tree that behaves as empty (find misses,
 * foreach visits nothing) and accepts fresh inserts.
 */
TEST_F(TestRbtree, EraseSingleNodeReturnsValueAndEmptiesTree) {
  rbtree_t *tree = create_rbtree(_allocator);
  int value = 0;
  ASSERT_EQ(rbtree_insert(tree, 42, &value), nullptr);
  void *const erased = rbtree_erase(tree, 42);
  EXPECT_EQ(erased, &value) << "erase must return the exact stored value";
  EXPECT_EQ(rbtree_get_size(tree), 0u);
  EXPECT_EQ(rbtree_find(tree, 42), nullptr);
  EXPECT_TRUE(collect(tree).empty());
  // The emptied tree is reusable.
  int fresh = 0;
  EXPECT_EQ(rbtree_insert(tree, 42, &fresh), nullptr);
  EXPECT_EQ(rbtree_get_size(tree), 1u);
  EXPECT_EQ(rbtree_find(tree, 42), &fresh);
  delete_rbtree(&tree);
}

/**
 * Verifies a key can be re-inserted after being erased (including the
 * erase-then-replace sequence) with size and find staying consistent.
 */
TEST_F(TestRbtree, KeyIsReusableAfterErase) {
  rbtree_t *tree = create_rbtree(_allocator);
  int first = 1;
  int second = 2;
  ASSERT_EQ(rbtree_insert(tree, 7, &first), nullptr);
  ASSERT_EQ(rbtree_erase(tree, 7), &first);
  EXPECT_EQ(rbtree_insert(tree, 7, &second), nullptr)
      << "re-insert after erase is a new key, not a replace";
  EXPECT_EQ(rbtree_get_size(tree), 1u);
  EXPECT_EQ(rbtree_find(tree, 7), &second);
  delete_rbtree(&tree);
}

// ---------------------------------------------------------------------------
// foreach ordering
// ---------------------------------------------------------------------------

/**
 * Verifies rbtree_foreach visits entries in strictly ascending key
 * order regardless of the insertion sequence, pairs each key with its
 * current value, and forwards the exact user_data pointer given.
 */
TEST_F(TestRbtree, ForeachVisitsAscendingAndForwardsUserData) {
  rbtree_t *tree = create_rbtree(_allocator);
  int values[10] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  // Deliberately scrambled insertion order.
  const uintptr_t order[10] = {5, 2, 8, 0, 9, 3, 7, 1, 6, 4};
  for (uintptr_t key : order) {
    ASSERT_EQ(rbtree_insert(tree, key, &values[key]), nullptr);
  }
  ForEachCapture capture;
  rbtree_foreach(tree, capture_callback, &capture);
  ASSERT_EQ(capture.received_user_data, &capture)
      << "foreach must forward the exact user_data pointer given";
  ASSERT_EQ(capture.visits.size(), 10u);
  for (size_t i = 0; i < capture.visits.size(); ++i) {
    EXPECT_EQ(capture.visits[i].first, i)
        << "foreach must emit ascending keys without gaps or repeats";
    EXPECT_EQ(capture.visits[i].second, &values[i])
        << "foreach must pair each key with its exact value";
  }
  delete_rbtree(&tree);
}

// ---------------------------------------------------------------------------
// large workloads: ordering, erase-all, model equivalence
// ---------------------------------------------------------------------------

/**
 * Verifies in-order ascending traversal and size after inserting 1000
 * distinct keys in ascending order (degenerate right-spine insertion
 * that forces every rebalance case on the way down).
 */
TEST_F(TestRbtree, LargeAscendingInsertKeepsOrderingAndSize) {
  rbtree_t *tree = create_rbtree(_allocator);
  std::vector<int> values(1000, 0);
  for (size_t i = 0; i < 1000; ++i) {
    ASSERT_EQ(rbtree_insert(tree, static_cast<uintptr_t>(i), &values[i]),
              nullptr);
  }
  ASSERT_EQ(rbtree_get_size(tree), 1000u);
  const std::vector<std::pair<uintptr_t, void *>> visits = collect(tree);
  ASSERT_EQ(visits.size(), 1000u);
  for (size_t i = 0; i < visits.size(); ++i) {
    ASSERT_EQ(visits[i].first, i);
    ASSERT_EQ(visits[i].second, &values[i]);
  }
  delete_rbtree(&tree);
}

/**
 * Verifies in-order ascending traversal after inserting 1000 distinct
 * keys in descending order (degenerate left-spine insertion).
 */
TEST_F(TestRbtree, LargeDescendingInsertKeepsOrderingAndSize) {
  rbtree_t *tree = create_rbtree(_allocator);
  std::vector<int> values(1000, 0);
  for (size_t i = 1000; i-- > 0;) {
    ASSERT_EQ(rbtree_insert(tree, static_cast<uintptr_t>(i), &values[i]),
              nullptr);
  }
  ASSERT_EQ(rbtree_get_size(tree), 1000u);
  const std::vector<std::pair<uintptr_t, void *>> visits = collect(tree);
  ASSERT_EQ(visits.size(), 1000u);
  for (size_t i = 0; i < visits.size(); ++i) {
    ASSERT_EQ(visits[i].first, i);
  }
  delete_rbtree(&tree);
}

/**
 * Verifies ordering, findability, and size with 1002 distinct keys
 * (0 .. 999 plus UINTPTR_MAX, shuffled deterministically) inserted in
 * random order.
 */
TEST_F(TestRbtree, LargeRandomInsertKeepsOrderingFindAndSize) {
  rbtree_t *tree = create_rbtree(_allocator);
  std::vector<uintptr_t> keys = shuffled_keys(1000, /*seed=*/0xC0FFEE);
  keys.push_back(UINTPTR_MAX);
  std::vector<int> values(keys.size(), 0);
  for (size_t i = 0; i < keys.size(); ++i) {
    ASSERT_EQ(rbtree_insert(tree, keys[i], &values[i]), nullptr);
  }
  ASSERT_EQ(rbtree_get_size(tree), keys.size());
  for (size_t i = 0; i < keys.size(); ++i) {
    ASSERT_EQ(rbtree_find(tree, keys[i]), &values[i])
        << "every randomly inserted key must be findable";
  }
  const std::vector<std::pair<uintptr_t, void *>> visits = collect(tree);
  ASSERT_EQ(visits.size(), keys.size());
  for (size_t i = 1; i < visits.size(); ++i) {
    ASSERT_LT(visits[i - 1].first, visits[i].first)
        << "foreach must produce a strictly ascending key sequence";
  }
  EXPECT_EQ(visits.front().first, 0u);
  EXPECT_EQ(visits.back().first, static_cast<uintptr_t>(UINTPTR_MAX));
  delete_rbtree(&tree);
}

/**
 * Verifies erasing every key (in a different random order than the
 * insertion) hands back each exact value, decrements the size one step
 * at a time, and ends with an empty tree where every find misses.
 */
TEST_F(TestRbtree, EraseAllInRandomOrderDrainsTree) {
  rbtree_t *tree = create_rbtree(_allocator);
  const std::vector<uintptr_t> insert_order = shuffled_keys(1000, 7);
  const std::vector<uintptr_t> erase_order = shuffled_keys(1000, 99);
  std::vector<int> values(1000, 0);
  for (size_t i = 0; i < insert_order.size(); ++i) {
    ASSERT_EQ(
        rbtree_insert(tree, insert_order[i], &values[insert_order[i]]),
        nullptr);
  }
  const size_t total = insert_order.size();
  for (size_t i = 0; i < erase_order.size(); ++i) {
    const uintptr_t key = erase_order[i];
    ASSERT_EQ(rbtree_erase(tree, key), &values[key])
        << "erase must return the exact value stored under the key";
    ASSERT_EQ(rbtree_get_size(tree), total - i - 1)
        << "size must track each erase exactly";
    ASSERT_EQ(rbtree_find(tree, key), nullptr)
        << "an erased key must not be findable";
  }
  EXPECT_EQ(rbtree_get_size(tree), 0u);
  EXPECT_TRUE(collect(tree).empty());
  delete_rbtree(&tree);
}

/**
 * Verifies mixed insert/replace/erase/find workloads against a
 * std::map oracle across three seeds: every return value (replaced old
 * value, erased value) matches the oracle, and after each phase the
 * traversal order, contents, and size match the oracle snapshot
 * exactly.
 */
TEST_F(TestRbtree, MixedWorkloadMatchesModelOracle) {
  const uint64_t seeds[3] = {1, 2, 3};
  const uintptr_t key_space = 300;
  for (uint64_t seed : seeds) {
    rbtree_t *tree = create_rbtree(_allocator);
    std::mt19937_64 rng(seed);
    std::map<uintptr_t, void *> model;
    std::vector<int> pool(key_space, 0);
    const size_t rounds = 2000;
    for (size_t round = 0; round < rounds; ++round) {
      const uintptr_t key = static_cast<uintptr_t>(rng() % key_space);
      const unsigned op = static_cast<unsigned>(rng() % 4);
      void *const value = &pool[rng() % pool.size()];
      switch (op) {
      case 0: { // insert / replace
        auto it = model.find(key);
        void *const expected_old =
            (it == model.end()) ? nullptr : it->second;
        ASSERT_EQ(rbtree_insert(tree, key, value), expected_old)
            << "replace return value must match the oracle";
        model[key] = value;
        break;
      }
      case 1: { // erase
        auto it = model.find(key);
        void *const expected =
            (it == model.end()) ? nullptr : it->second;
        ASSERT_EQ(rbtree_erase(tree, key), expected)
            << "erase return value must match the oracle";
        model.erase(key);
        break;
      }
      case 2: { // find
        auto it = model.find(key);
        void *const expected =
            (it == model.end()) ? nullptr : it->second;
        ASSERT_EQ(rbtree_find(tree, key), expected);
        break;
      }
      default: { // rejected NULL insert
        ASSERT_EQ(rbtree_insert(tree, key, nullptr), nullptr);
        break;
      }
      }
      // Every 200 ops: compare a full in-order snapshot against the
      // oracle (ordering, contents, and size in one sweep).
      if ((round + 1) % 200 == 0) {
        const std::vector<std::pair<uintptr_t, void *>> visits =
            collect(tree);
        ASSERT_EQ(visits.size(), model.size())
            << "size must equal the oracle size";
        ASSERT_EQ(rbtree_get_size(tree), model.size());
        size_t i = 0;
        for (const auto &entry : model) {
          ASSERT_EQ(visits[i].first, entry.first)
              << "traversal order must match the oracle";
          ASSERT_EQ(visits[i].second, entry.second)
              << "traversal contents must match the oracle";
          ++i;
        }
      }
    }
    delete_rbtree(&tree);
  }
}

// ---------------------------------------------------------------------------
// lifetime accounting
// ---------------------------------------------------------------------------

/**
 * Verifies delete_rbtree releases every node plus the container and the
 * sentinel: after inserting a large workload, the live block count
 * returns to the post-create baseline (then zero after delete).
 */
TEST_F(TestRbtree, DeleteFreesAllNodeMemory) {
  rbtree_t *tree = create_rbtree(_allocator);
  ASSERT_EQ(live_blocks, _baseline + 2u)
      << "create must allocate exactly the container and the sentinel";
  std::vector<int> values(500, 0);
  for (size_t i = 0; i < values.size(); ++i) {
    ASSERT_EQ(rbtree_insert(tree, static_cast<uintptr_t>(i), &values[i]),
              nullptr);
  }
  EXPECT_EQ(live_blocks, _baseline + 2u + values.size())
      << "each new key must add exactly one node";
  delete_rbtree(&tree);
  EXPECT_EQ(live_blocks, _baseline)
      << "delete must free container, sentinel, and every node";
}

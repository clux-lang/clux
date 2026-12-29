// Description: Unit tests for the core vec module (growable array of
//              borrowed pointers: create/delete, getters, reserve/resize,
//              geometric growth, get/set, insert/erase, push/pop, the
//              capacity-overflow panic guard, and the OOM panic paths).
// Create: 2026-12-26
#include "core/allocator.h"
#include "core/panic.h"
#include "core/panic_test_util.h"
#include "core/lsan_scope_guard.h"
#include "core/vec.h"

#include <cstdlib>
#include <gtest/gtest.h>

// Contract under test (include/core/vec.h Doxygen):
//   - Elements are borrowed pointers: the container never dereferences
//     or frees them (ownership stays with the caller).
//   - Invariants: size counts live slots; capacity is at least 8 and
//     only grows; size <= capacity; slots in [0, size) are meaningful.
//   - create_vec: empty vector with minimum capacity 8. delete_vec:
//     idempotent and NULL-safe, frees the container only.
//   - get_data/get_data_const: borrow the raw slot array (length: size).
//   - reserve: never shrinks; requests at or below capacity are no-ops;
//     minimum capacity 8; rejects capacities whose slot-array byte count
//     would overflow size_t via panic("vec capacity overflow").
//   - resize: newly exposed slots are zeroed (NULL); huge size requests
//     (e.g. SIZE_MAX) clamp the geometric doubling to the request and
//     fall through to the reserve overflow guard instead of wrapping.
//   - get/get_const: out-of-bounds indices return NULL.
//   - insert: idx > size returns (size_t)-1 leaving the vector
//     unchanged; idx == size appends; a middle insert shifts the tail
//     right. erase: out-of-bounds returns NULL; a middle erase shifts
//     the tail left and returns the removed element (NULL is ambiguous).
//   - set: replaces the element and returns the old value; out-of-bounds
//     returns NULL and leaves the vector unchanged.
//   - push: appends, returns the new size (geometric growth). pop: drops
//     the last element (the pointer is lost — get it first if owned)
//     and returns the new size, or (size_t)-1 on an empty vector.
namespace {

// Heap allocation hooks for the main fixture: plain std::malloc/std::free.
void *heap_alloc(size_t size) { return std::malloc(size); }
void heap_free(void *ptr) { std::free(ptr); }

} // namespace

class TestVec : public ::testing::Test {
protected:
  allocator_t *_allocator = nullptr;

  void SetUp() override { _allocator = create_allocator(heap_alloc, heap_free); }
  void TearDown() override { delete_allocator(&_allocator); }
};

// ---------------------------------------------------------------------------
// create / delete
// ---------------------------------------------------------------------------

/**
 * Verifies create_vec yields an empty vector with the minimum capacity 8,
 * honoring every container invariant.
 */
TEST_F(TestVec, CreateVecYieldsEmptyMinCapacityEight) {
  vec_t *v = create_vec(_allocator);
  ASSERT_NE(v, nullptr);
  EXPECT_EQ(vec_get_size(v), 0u);
  EXPECT_EQ(vec_get_capacity(v), 8u);
  ASSERT_NE(vec_get_data(v), nullptr);
  EXPECT_GE(vec_get_capacity(v), vec_get_size(v));
  delete_vec(&v);
}

/**
 * Verifies delete_vec frees the vector, nulls its out parameter, and a
 * second call on the nulled target is a safe no-op.
 */
TEST_F(TestVec, DeleteVecFreesAndNullsThenIdempotent) {
  vec_t *v = create_vec(_allocator);
  ASSERT_NE(v, nullptr);
  delete_vec(&v);
  EXPECT_EQ(v, nullptr) << "delete_vec must null its out parameter";
  delete_vec(&v); // Idempotent: the second free must not crash.
  EXPECT_EQ(v, nullptr);
}

/**
 * Verifies delete_vec's NULL defenses: delete_vec(nullptr) and
 * delete_vec(&null_target) both return safely. The void call leaves no
 * observable state, so this case pins the must-not-crash contract.
 */
TEST_F(TestVec, DeleteVecNullArgumentsSafe) {
  vec_t *target = nullptr;
  delete_vec(&target);
  delete_vec(nullptr);
  EXPECT_EQ(target, nullptr);
}

// ---------------------------------------------------------------------------
// getters / raw data borrow
// ---------------------------------------------------------------------------

/**
 * Verifies the getters reflect the container state after pushes: size
 * counts live slots, capacity stays at the minimum, and both data views
 * borrow the same slot array with the exact elements.
 */
TEST_F(TestVec, GettersReflectStateAfterPush) {
  int a = 1;
  int b = 2;
  vec_t *v = create_vec(_allocator);
  ASSERT_EQ(vec_push(v, &a), 1u);
  ASSERT_EQ(vec_push(v, &b), 2u);
  EXPECT_EQ(vec_get_size(v), 2u);
  EXPECT_EQ(vec_get_capacity(v), 8u);
  void **data = vec_get_data(v);
  ASSERT_NE(data, nullptr);
  EXPECT_EQ(data[0], &a);
  EXPECT_EQ(data[1], &b);
  void *const *cdata = vec_get_data_const(v);
  ASSERT_NE(cdata, nullptr);
  EXPECT_EQ(cdata[0], &a);
  EXPECT_EQ(cdata[1], &b);
  delete_vec(&v);
}

/**
 * Verifies get_data borrows the raw writable slot array: an in-place slot
 * overwrite through the borrowed array is visible through vec_get while
 * size stays unchanged.
 */
TEST_F(TestVec, GetDataBorrowsRawWritableSlotArray) {
  int a = 1;
  int x = 2;
  vec_t *v = create_vec(_allocator);
  ASSERT_EQ(vec_push(v, &a), 1u);
  void **data = vec_get_data(v);
  data[0] = &x;
  EXPECT_EQ(vec_get(v, 0), &x);
  EXPECT_EQ(vec_get_size(v), 1u);
  delete_vec(&v);
}

// ---------------------------------------------------------------------------
// reserve
// ---------------------------------------------------------------------------

/**
 * Verifies vec_reserve grows the slot array, preserves the elements,
 * updates the capacity, and returns the container itself.
 */
TEST_F(TestVec, ReserveGrowsAndPreservesContent) {
  int a = 1;
  int b = 2;
  vec_t *v = create_vec(_allocator);
  ASSERT_EQ(vec_push(v, &a), 1u);
  ASSERT_EQ(vec_push(v, &b), 2u);
  vec_t *ret = vec_reserve(v, 64);
  EXPECT_EQ(ret, v) << "reserve must return the container itself";
  EXPECT_EQ(vec_get_capacity(v), 64u);
  EXPECT_EQ(vec_get_size(v), 2u);
  EXPECT_EQ(vec_get(v, 0), &a);
  EXPECT_EQ(vec_get(v, 1), &b);
  delete_vec(&v);
}

/**
 * Verifies reserve never shrinks and clamps sub-minimum requests up to
 * the minimum capacity 8.
 */
TEST_F(TestVec, ReserveNeverShrinksAndClampsToMinimum) {
  vec_t *v = create_vec(_allocator);
  ASSERT_EQ(vec_get_capacity(v), 8u);
  vec_t *ret = vec_reserve(v, 4);
  EXPECT_EQ(ret, v);
  EXPECT_EQ(vec_get_capacity(v), 8u)
      << "a sub-capacity request must stay a no-op at the minimum";
  ret = vec_reserve(v, 64);
  EXPECT_EQ(ret, v);
  EXPECT_EQ(vec_get_capacity(v), 64u);
  ret = vec_reserve(v, 32);
  EXPECT_EQ(ret, v);
  EXPECT_EQ(vec_get_capacity(v), 64u) << "reserve must not shrink";
  delete_vec(&v);
}

// ---------------------------------------------------------------------------
// resize
// ---------------------------------------------------------------------------

/**
 * Verifies resize grows the size and fills the newly exposed slots with
 * NULL while keeping the existing elements in place.
 */
TEST_F(TestVec, ResizeGrowZeroFillsNewSlots) {
  int a = 1;
  int b = 2;
  vec_t *v = create_vec(_allocator);
  ASSERT_EQ(vec_push(v, &a), 1u);
  ASSERT_EQ(vec_push(v, &b), 2u);
  vec_t *ret = vec_resize(v, 5);
  EXPECT_EQ(ret, v);
  EXPECT_EQ(vec_get_size(v), 5u);
  EXPECT_EQ(vec_get(v, 0), &a);
  EXPECT_EQ(vec_get(v, 1), &b);
  EXPECT_EQ(vec_get(v, 2), nullptr);
  EXPECT_EQ(vec_get(v, 3), nullptr);
  EXPECT_EQ(vec_get(v, 4), nullptr);
  delete_vec(&v);
}

/**
 * Verifies resize within the current capacity keeps the capacity and a
 * grow beyond it doubles the capacity geometrically (8 -> 32 for 20).
 */
TEST_F(TestVec, ResizeWithinCapacityKeepsCapacityAndGrowsGeometrically) {
  vec_t *v = create_vec(_allocator);
  ASSERT_EQ(vec_get_capacity(v), 8u);
  ASSERT_EQ(vec_resize(v, 4), v);
  EXPECT_EQ(vec_get_capacity(v), 8u) << "a resize within capacity must not grow";
  EXPECT_EQ(vec_get_size(v), 4u);
  ASSERT_EQ(vec_resize(v, 20), v);
  EXPECT_EQ(vec_get_capacity(v), 32u) << "geometric doubling: 8 -> 16 -> 32";
  EXPECT_EQ(vec_get_size(v), 20u);
  EXPECT_EQ(vec_get(v, 19), nullptr) << "exposed slots must be NULL";
  delete_vec(&v);
}

/**
 * Verifies a shrink followed by a re-grow zero-fills the re-exposed slots
 * instead of resurrecting stale element pointers.
 */
TEST_F(TestVec, ResizeShrinkThenRegrowZeroFillsReexposedSlots) {
  int a = 1;
  int b = 2;
  vec_t *v = create_vec(_allocator);
  ASSERT_EQ(vec_push(v, &a), 1u);
  ASSERT_EQ(vec_push(v, &b), 2u);
  ASSERT_EQ(vec_resize(v, 1), v);
  EXPECT_EQ(vec_get_size(v), 1u);
  EXPECT_EQ(vec_get(v, 0), &a);
  ASSERT_EQ(vec_resize(v, 2), v);
  EXPECT_EQ(vec_get_size(v), 2u);
  EXPECT_EQ(vec_get(v, 1), nullptr)
      << "the re-exposed slot must be freshly zeroed, not stale";
  delete_vec(&v);
}

// ---------------------------------------------------------------------------
// get / get_const
// ---------------------------------------------------------------------------

/**
 * Verifies get and get_const return each in-bounds slot element.
 */
TEST_F(TestVec, GetReturnsElementInBounds) {
  int a = 1;
  int b = 2;
  vec_t *v = create_vec(_allocator);
  ASSERT_EQ(vec_push(v, &a), 1u);
  ASSERT_EQ(vec_push(v, &b), 2u);
  EXPECT_EQ(vec_get(v, 0), &a);
  EXPECT_EQ(vec_get(v, 1), &b);
  EXPECT_EQ(vec_get_const(v, 0), &a);
  EXPECT_EQ(vec_get_const(v, 1), &b);
  delete_vec(&v);
}

/**
 * Verifies get and get_const return NULL for out-of-bounds indices, both
 * the first index past the end (idx == size) and a far-away index.
 */
TEST_F(TestVec, GetReturnsNullOutOfBounds) {
  int a = 1;
  vec_t *v = create_vec(_allocator);
  ASSERT_EQ(vec_push(v, &a), 1u);
  EXPECT_EQ(vec_get(v, 1), nullptr);
  EXPECT_EQ(vec_get(v, 1000), nullptr);
  EXPECT_EQ(vec_get_const(v, 1), nullptr);
  EXPECT_EQ(vec_get_const(v, 1000), nullptr);
  // A NULL element stored inside the vector still reads back as NULL.
  ASSERT_EQ(vec_push(v, nullptr), 2u);
  EXPECT_EQ(vec_get(v, 1), nullptr);
  delete_vec(&v);
}

// ---------------------------------------------------------------------------
// insert
// ---------------------------------------------------------------------------

/**
 * Verifies insert in the middle shifts the tail right, splices the new
 * element in at the index, and returns the new size.
 */
TEST_F(TestVec, InsertMiddleShiftsTailRight) {
  int a = 1;
  int b = 2;
  int c = 3;
  int x = 4;
  vec_t *v = create_vec(_allocator);
  ASSERT_EQ(vec_push(v, &a), 1u);
  ASSERT_EQ(vec_push(v, &b), 2u);
  ASSERT_EQ(vec_push(v, &c), 3u);
  EXPECT_EQ(vec_insert(v, 1, &x), 4u);
  EXPECT_EQ(vec_get_size(v), 4u);
  EXPECT_EQ(vec_get(v, 0), &a);
  EXPECT_EQ(vec_get(v, 1), &x);
  EXPECT_EQ(vec_get(v, 2), &b);
  EXPECT_EQ(vec_get(v, 3), &c);
  delete_vec(&v);
}

/**
 * Verifies insert at index 0 prepends and at idx == size appends (both
 * equivalent to the stack ends of the shift logic).
 */
TEST_F(TestVec, InsertAtStartAndEnd) {
  int a = 1;
  int b = 2;
  int x = 3;
  vec_t *v = create_vec(_allocator);
  ASSERT_EQ(vec_push(v, &a), 1u);
  ASSERT_EQ(vec_push(v, &b), 2u);
  EXPECT_EQ(vec_insert(v, 0, &x), 3u);
  EXPECT_EQ(vec_get(v, 0), &x);
  EXPECT_EQ(vec_get(v, 1), &a);
  EXPECT_EQ(vec_get(v, 2), &b);
  EXPECT_EQ(vec_insert(v, 3, &x), 4u);
  EXPECT_EQ(vec_get(v, 3), &x);
  EXPECT_EQ(vec_get_size(v), 4u);
  delete_vec(&v);
}

/**
 * Verifies insert rejects idx > size with (size_t)-1 and leaves the
 * vector unchanged.
 */
TEST_F(TestVec, InsertIdxBeyondSizeRejectedUnchanged) {
  int a = 1;
  int x = 2;
  vec_t *v = create_vec(_allocator);
  ASSERT_EQ(vec_push(v, &a), 1u);
  EXPECT_EQ(vec_insert(v, 2, &x), (size_t)-1);
  EXPECT_EQ(vec_get_size(v), 1u);
  EXPECT_EQ(vec_get(v, 0), &a);
  EXPECT_EQ(vec_get(v, 1), nullptr) << "the rejected insert must not touch slots";
  delete_vec(&v);
}

/**
 * Verifies inserting into a full vector (size == capacity == 8) grows the
 * capacity geometrically (8 -> 16) while shifting the tail correctly.
 */
TEST_F(TestVec, InsertOnFullVectorGrowsCapacityGeometrically) {
  int elems[9] = {};
  vec_t *v = create_vec(_allocator);
  for (int i = 0; i < 8; i++) {
    ASSERT_EQ(vec_push(v, &elems[i]), (size_t)(i + 1));
  }
  ASSERT_EQ(vec_get_capacity(v), 8u);
  int x = 42;
  EXPECT_EQ(vec_insert(v, 4, &x), 9u);
  EXPECT_EQ(vec_get_capacity(v), 16u) << "doubling the full vector: 8 -> 16";
  EXPECT_EQ(vec_get(v, 4), &x);
  EXPECT_EQ(vec_get(v, 3), &elems[3]);
  EXPECT_EQ(vec_get(v, 8), &elems[7]);
  EXPECT_EQ(vec_get_size(v), 9u);
  delete_vec(&v);
}

// ---------------------------------------------------------------------------
// erase
// ---------------------------------------------------------------------------

/**
 * Verifies erase in the middle shifts the tail left and returns the
 * removed element.
 */
TEST_F(TestVec, EraseMiddleShiftsTailLeftReturnsRemoved) {
  int a = 1;
  int b = 2;
  int c = 3;
  vec_t *v = create_vec(_allocator);
  ASSERT_EQ(vec_push(v, &a), 1u);
  ASSERT_EQ(vec_push(v, &b), 2u);
  ASSERT_EQ(vec_push(v, &c), 3u);
  void *removed = vec_erase(v, 1);
  EXPECT_EQ(removed, &b);
  EXPECT_EQ(vec_get_size(v), 2u);
  EXPECT_EQ(vec_get(v, 0), &a);
  EXPECT_EQ(vec_get(v, 1), &c);
  delete_vec(&v);
}

/**
 * Verifies erase at both stack ends: erasing index 0 (first) and the last
 * index each return the correct element and keep the remaining order.
 */
TEST_F(TestVec, EraseFirstAndLastElements) {
  int a = 1;
  int b = 2;
  int c = 3;
  vec_t *v = create_vec(_allocator);
  ASSERT_EQ(vec_push(v, &a), 1u);
  ASSERT_EQ(vec_push(v, &b), 2u);
  ASSERT_EQ(vec_push(v, &c), 3u);
  EXPECT_EQ(vec_erase(v, 2), &c);
  EXPECT_EQ(vec_get_size(v), 2u);
  EXPECT_EQ(vec_erase(v, 0), &a);
  EXPECT_EQ(vec_get_size(v), 1u);
  EXPECT_EQ(vec_get(v, 0), &b);
  delete_vec(&v);
}

/**
 * Verifies erase returns NULL for out-of-bounds indices (idx == size and
 * a far-away idx) and leaves the vector unchanged.
 */
TEST_F(TestVec, EraseOutOfBoundsReturnsNullUnchanged) {
  int a = 1;
  int b = 2;
  vec_t *v = create_vec(_allocator);
  ASSERT_EQ(vec_push(v, &a), 1u);
  ASSERT_EQ(vec_push(v, &b), 2u);
  EXPECT_EQ(vec_erase(v, 2), nullptr);
  EXPECT_EQ(vec_erase(v, 1000), nullptr);
  EXPECT_EQ(vec_get_size(v), 2u);
  EXPECT_EQ(vec_get(v, 0), &a);
  EXPECT_EQ(vec_get(v, 1), &b);
  delete_vec(&v);
}

// ---------------------------------------------------------------------------
// set
// ---------------------------------------------------------------------------

/**
 * Verifies set replaces the element and returns the old value.
 */
TEST_F(TestVec, SetReplacesAndReturnsOldValue) {
  int a = 1;
  int x = 2;
  vec_t *v = create_vec(_allocator);
  ASSERT_EQ(vec_push(v, &a), 1u);
  void *old = vec_set(v, 0, &x);
  EXPECT_EQ(old, &a);
  EXPECT_EQ(vec_get(v, 0), &x);
  EXPECT_EQ(vec_get_size(v), 1u);
  delete_vec(&v);
}

/**
 * Verifies set returns NULL for out-of-bounds indices (idx == size and a
 * far-away idx) and leaves the vector unchanged.
 */
TEST_F(TestVec, SetOutOfBoundsReturnsNullUnchanged) {
  int a = 1;
  int x = 2;
  vec_t *v = create_vec(_allocator);
  ASSERT_EQ(vec_push(v, &a), 1u);
  EXPECT_EQ(vec_set(v, 1, &x), nullptr);
  EXPECT_EQ(vec_set(v, 1000, &x), nullptr);
  EXPECT_EQ(vec_get(v, 0), &a);
  EXPECT_EQ(vec_get_size(v), 1u);
  delete_vec(&v);
}

// ---------------------------------------------------------------------------
// push / pop
// ---------------------------------------------------------------------------

/**
 * Verifies push appends elements at the tail, returns the new size, and
 * grows the capacity geometrically once the minimum of 8 is exhausted.
 */
TEST_F(TestVec, PushAppendsAndGrowsCapacityGeometrically) {
  int elems[9] = {};
  vec_t *v = create_vec(_allocator);
  for (int i = 0; i < 8; i++) {
    ASSERT_EQ(vec_push(v, &elems[i]), (size_t)(i + 1));
    EXPECT_EQ(vec_get(v, i), &elems[i]);
  }
  EXPECT_EQ(vec_get_capacity(v), 8u);
  EXPECT_EQ(vec_push(v, &elems[8]), 9u);
  EXPECT_EQ(vec_get_capacity(v), 16u) << "geometric doubling: 8 -> 16";
  EXPECT_EQ(vec_get(v, 8), &elems[8]);
  EXPECT_EQ(vec_get_size(v), 9u);
  delete_vec(&v);
}

/**
 * Verifies pop drops the last element per stack semantics: the popped
 * slot becomes unreadable (get returns NULL because idx >= size), the
 * caller-owned pointer must be fetched before popping, and popping an
 * empty vector returns (size_t)-1.
 */
TEST_F(TestVec, PopDropsLastAndRejectsEmpty) {
  int a = 1;
  int b = 2;
  vec_t *v = create_vec(_allocator);
  ASSERT_EQ(vec_push(v, &a), 1u);
  ASSERT_EQ(vec_push(v, &b), 2u);
  EXPECT_EQ(vec_pop(v), 1u);
  EXPECT_EQ(vec_get_size(v), 1u);
  EXPECT_EQ(vec_get(v, 1), nullptr) << "the popped slot must be out of bounds";
  EXPECT_EQ(vec_get(v, 0), &a);
  EXPECT_EQ(vec_pop(v), 0u);
  EXPECT_EQ(vec_pop(v), (size_t)-1) << "popping an empty vector returns -1";
  EXPECT_EQ(vec_get_size(v), 0u);
  delete_vec(&v);
}

// ---------------------------------------------------------------------------
// Overflow: the capacity guard in vec_reserve rejects capacities whose
// slot-array byte count would overflow size_t (capacity >
// SIZE_MAX / sizeof(void *)) via panic("vec capacity overflow"); the
// doubling clamp in vec_resize routes a huge size request (SIZE_MAX) into
// that same guard instead of wrapping size_t. The throwing panic hook
// aborts both paths before any allocation, so the vector is still
// deletable afterwards.
// ---------------------------------------------------------------------------
using clux_test::PanicSignal;
using clux_test::panic_capture_throw;

/**
 * Verifies vec_reserve rejects an overflowing capacity with the
 * "vec capacity overflow" panic, before any allocation is attempted.
 */
TEST_F(TestVec, ReservePanicsOnCapacityOverflow) {
  vec_t *v = create_vec(_allocator);
  std::string msg;
  panic_set_hook(panic_capture_throw);
  try {
    vec_reserve(v, (size_t)-1);
  } catch (const PanicSignal &p) {
    msg = p.msg;
  }
  panic_set_hook(nullptr);
  EXPECT_EQ(msg, "vec capacity overflow")
      << "the slot-array byte-count overflow must panic";
  EXPECT_EQ(vec_get_size(v), 0u);
  EXPECT_EQ(vec_get_capacity(v), 8u);
  delete_vec(&v); // The guard fired before any mutation.
}

/**
 * Verifies a SIZE_MAX resize request clamps the geometric doubling to the
 * request and falls through to the reserve overflow guard (panic
 * "vec capacity overflow") instead of wrapping size_t into a bogus
 * capacity or looping forever.
 */
TEST_F(TestVec, ResizeSizeMaxClampsToReserveOverflowGuard) {
  int a = 1;
  vec_t *v = create_vec(_allocator);
  ASSERT_EQ(vec_push(v, &a), 1u);
  std::string msg;
  panic_set_hook(panic_capture_throw);
  try {
    vec_resize(v, (size_t)-1);
  } catch (const PanicSignal &p) {
    msg = p.msg;
  }
  panic_set_hook(nullptr);
  EXPECT_EQ(msg, "vec capacity overflow")
      << "the doubling clamp must route a SIZE_MAX resize into the guard";
  EXPECT_EQ(vec_get_size(v), 1u);
  EXPECT_EQ(vec_get(v, 0), &a);
  delete_vec(&v);
}

// ---------------------------------------------------------------------------
// OOM: the allocations inside vec.c (the vec struct and the initial slot
// array in create_vec, the grown slot array in vec_reserve) all route
// through allocator_alloc and panic("out of memory") on failure. The
// counting allocator returns NULL starting at the Nth call; the throwing
// hook intercepts the panic so the test can assert the failure point.
// Allocation call 1 is the allocator struct itself (create_allocator), so
// the vec-related calls start at 2.
// ---------------------------------------------------------------------------
class TestVecOom : public ::testing::Test {
protected:
  static size_t _alloc_calls;
  static size_t _fail_from;

  void SetUp() override {
    _alloc_calls = 0;
    _fail_from = 0;
  }
  void TearDown() override { panic_set_hook(nullptr); }

  static void *counting_alloc(size_t size) {
    ++_alloc_calls;
    if (_fail_from != 0 && _alloc_calls >= _fail_from) {
      return nullptr;
    }
    return std::malloc(size);
  }
  static void counting_free(void *ptr) { std::free(ptr); }
};
size_t TestVecOom::_alloc_calls = 0;
size_t TestVecOom::_fail_from = 0;

/**
 * Verifies the vec-struct allocation failing (call 2, after the allocator
 * struct itself) panics with "out of memory".
 */
TEST_F(TestVecOom, CreateVecPanicsWhenStructAllocFails) {
  allocator_t *allocator = create_allocator(counting_alloc, counting_free);
  _fail_from = 2;
  std::string msg;
  panic_set_hook(panic_capture_throw);
  try {
    create_vec(allocator);
  } catch (const PanicSignal &p) {
    msg = p.msg;
  }
  panic_set_hook(nullptr);
  delete_allocator(&allocator);
  EXPECT_EQ(msg, "out of memory") << "struct alloc failure must panic";
  EXPECT_EQ(_alloc_calls, 2u);
}

/**
 * Verifies the initial slot-array allocation failing (call 3) panics with
 * "out of memory".
 */
TEST_F(TestVecOom, CreateVecPanicsWhenSlotArrayAllocFails) {
  allocator_t *allocator = create_allocator(counting_alloc, counting_free);
  _fail_from = 3;
  std::string msg;
  // The panic-on-OOM path intentionally never reclaims the semi-finished
  // vec struct (create_vec never returned it to the caller), so exclude
  // only this scope's allocations from LSan tracking; everything else in
  // the process stays fully leak-checked.
  clux_test::LsanDisabledScope lsan_scope;
  panic_set_hook(panic_capture_throw);
  try {
    create_vec(allocator);
  } catch (const PanicSignal &p) {
    msg = p.msg;
  }
  panic_set_hook(nullptr);
  delete_allocator(&allocator);
  EXPECT_EQ(msg, "out of memory") << "slot-array alloc failure must panic";
  EXPECT_EQ(_alloc_calls, 3u);
}

/**
 * Verifies the grown slot-array allocation inside vec_reserve failing
 * (call 4, after create_vec's two allocations) panics with "out of
 * memory"; the panic fires before any state is mutated, so the vector is
 * still deletable afterwards.
 */
TEST_F(TestVecOom, ReservePanicsWhenGrowthAllocFails) {
  allocator_t *allocator = create_allocator(counting_alloc, counting_free);
  vec_t *v = create_vec(allocator); // calls 2, 3
  _fail_from = 4;
  std::string msg;
  panic_set_hook(panic_capture_throw);
  try {
    vec_reserve(v, 64);
  } catch (const PanicSignal &p) {
    msg = p.msg;
  }
  panic_set_hook(nullptr);
  EXPECT_EQ(msg, "out of memory") << "reserve growth alloc must panic";
  EXPECT_EQ(_alloc_calls, 4u);
  EXPECT_EQ(vec_get_capacity(v), 8u);
  delete_vec(&v); // The old slot array was never replaced, so this is safe.
  delete_allocator(&allocator);
}

/**
 * Verifies the overflow boundary is exclusive: a capacity of exactly
 * SIZE_MAX / sizeof(void *) passes the byte-count guard (no wrap), and
 * its huge allocation then fails through allocator_alloc with the "out of
 * memory" panic rather than "vec capacity overflow".
 */
TEST_F(TestVecOom, ReserveAtByteCountBoundaryPanicsOutOfMemory) {
  allocator_t *allocator = create_allocator(counting_alloc, counting_free);
  vec_t *v = create_vec(allocator);
  _fail_from = 4;
  std::string msg;
  panic_set_hook(panic_capture_throw);
  try {
    vec_reserve(v, (size_t)-1 / sizeof(void *));
  } catch (const PanicSignal &p) {
    msg = p.msg;
  }
  panic_set_hook(nullptr);
  EXPECT_EQ(msg, "out of memory")
      << "the boundary capacity must pass the overflow guard and fail in "
         "the allocator instead";
  EXPECT_EQ(vec_get_capacity(v), 8u);
  delete_vec(&v);
  delete_allocator(&allocator);
}

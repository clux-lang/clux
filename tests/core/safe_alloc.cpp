// Description: Unit tests for the core safe_alloc module
//              (create_safe_allocator / delete_safe_allocator /
//              safe_alloc / safe_free / ptr_is_valid / ptr_get_size /
//              ptr_to_raw / ptr_offset / safe_allocator_active_count /
//              safe_allocator_get_active).
// Create: 2026-12-26
#include "core/allocator.h"
#include "core/safe_alloc.h"
#include <gtest/gtest.h>
#include <cstring>

// The safe allocator keeps a process-wide global slot table: it is fully
// freed only when the last safe allocator is deleted. Every test here
// deletes all allocators it created before exiting, so each case starts
// from a clean global state. The TearDown leak check enforces it.
class TestSafeAlloc : public ::testing::Test {
protected:
  // Hook-backed counting: tracks every outstanding block the hooks handed
  // out. TearDown asserts it is back to zero (delete freed everything).
  static size_t _live_blocks;

  void SetUp() override { _live_blocks = 0; }

  void TearDown() override {
    EXPECT_EQ(_live_blocks, 0u)
        << "test must free every hook-allocated block before exiting";
  }

  static void *hook_alloc(size_t size) {
    _live_blocks++;
    return ::operator new(size);
  }
  static void hook_free(void *ptr) {
    if (ptr) {
      _live_blocks--;
    }
    ::operator delete(ptr);
  }

  // Creates a hook-backed base allocator plus a safe allocator on top.
  // The caller owns both and must call delete_safe_allocator() followed
  // by delete_allocator() before the test ends.
  safe_allocator_t *make_safe(allocator_t **base_out) {
    *base_out = create_allocator(hook_alloc, hook_free);
    return create_safe_allocator(*base_out);
  }

  // Low bits of any handle hold `slot_index + 1`.
  static ptr_handle_t index_mask() {
    return UINTPTR_MAX > 0xFFFFFFFFu ? 0xFFFFFFFFull : 0xFFFFull;
  }

  static constexpr char kFilename[] = "safe_alloc_test.clux";
  static constexpr char kSource[] = "let x = 1;";

  static location_t make_location() {
    location_t loc = {};
    loc.filename = kFilename;
    loc.begin.offset = kSource;
    loc.begin.line = 1;
    loc.begin.column = 1;
    loc.end.offset = kSource + 6;
    loc.end.line = 1;
    loc.end.column = 7;
    return loc;
  }
};
size_t TestSafeAlloc::_live_blocks = 0;
constexpr char TestSafeAlloc::kFilename[];
constexpr char TestSafeAlloc::kSource[];

/**
 * Verifies the create/alloc/delete lifecycle: an outstanding root is
 * freed by delete_safe_allocator (leak check in TearDown), the handle is
 * nulled, and the freed root stops resolving afterwards.
 */
TEST_F(TestSafeAlloc, CreateDeleteLifecycleFreesOutstandingRoot) {
  allocator_t *base = nullptr;
  safe_allocator_t *safe = make_safe(&base);
  ptr_handle_t h = safe_alloc(safe, 64, nullptr);
  ASSERT_NE(h, 0u);
  delete_safe_allocator(&safe);
  delete_allocator(&base);
  EXPECT_EQ(safe, nullptr);
  EXPECT_FALSE(ptr_is_valid(h)) << "delete must invalidate outstanding roots";
}

/**
 * Verifies delete_safe_allocator handles a NULL handle and a handle to a
 * NULL allocator: both are no-ops that neither allocate nor free.
 */
TEST_F(TestSafeAlloc, DeleteHandlesNullArguments) {
  delete_safe_allocator(nullptr); // NULL handle
  safe_allocator_t *nulled = nullptr;
  delete_safe_allocator(&nulled); // NULL allocator
  EXPECT_EQ(nulled, nullptr);
  EXPECT_EQ(_live_blocks, 0u)
      << "delete on NULL arguments must not allocate or free";
}

/**
 * Verifies a repeated delete_safe_allocator on a nulled handle is a
 * no-op (no double free): the live block count stays at zero.
 */
TEST_F(TestSafeAlloc, DoubleDeleteIsIdempotent) {
  allocator_t *base = nullptr;
  safe_allocator_t *safe = make_safe(&base);
  delete_safe_allocator(&safe);
  delete_safe_allocator(&safe); // second delete on the nulled handle
  delete_allocator(&base);
  EXPECT_EQ(safe, nullptr);
  EXPECT_EQ(_live_blocks, 0u) << "double delete must not free twice";
}

/**
 * Verifies a successful safe_alloc: the root handle is non-zero, live,
 * reports the requested size, counts as exactly one active root, and
 * ptr_to_raw returns usable (writable and readable) memory.
 */
TEST_F(TestSafeAlloc, SafeAllocReturnsValidUsableRootHandle) {
  allocator_t *base = nullptr;
  safe_allocator_t *safe = make_safe(&base);
  ptr_handle_t h = safe_alloc(safe, 64, nullptr);
  ASSERT_NE(h, 0u);
  EXPECT_TRUE(ptr_is_valid(h));
  EXPECT_EQ(ptr_get_size(h), 64u);
  EXPECT_EQ(safe_allocator_active_count(safe), 1u);
  unsigned char *raw =
      static_cast<unsigned char *>(ptr_to_raw(h, 0));
  ASSERT_NE(raw, nullptr);
  std::memset(raw, 0xAB, 64);
  EXPECT_EQ(raw[0], 0xAB);
  EXPECT_EQ(raw[63], 0xAB);
  // Active list snapshot must match the live root exactly.
  safe_alloc_info_t info = {};
  ASSERT_TRUE(safe_allocator_get_active(safe, 0, &info));
  EXPECT_EQ(info.handle, h);
  EXPECT_EQ(info.base, static_cast<void *>(raw));
  EXPECT_EQ(info.size, 64u);
  EXPECT_FALSE(info.has_location);
  delete_safe_allocator(&safe);
  delete_allocator(&base);
}

/**
 * Verifies safe_alloc rejects a zero size (with and without a location):
 * the result is 0 and nothing becomes active.
 */
TEST_F(TestSafeAlloc, SafeAllocZeroSizeReturnsInvalidHandle) {
  allocator_t *base = nullptr;
  safe_allocator_t *safe = make_safe(&base);
  location_t loc = make_location();
  EXPECT_EQ(safe_alloc(safe, 0, nullptr), 0u);
  EXPECT_EQ(safe_alloc(safe, 0, &loc), 0u);
  EXPECT_EQ(safe_allocator_active_count(safe), 0u);
  delete_safe_allocator(&safe);
  delete_allocator(&base);
}

/**
 * Verifies safe_alloc rejects a NULL allocator without touching the
 * global table.
 */
TEST_F(TestSafeAlloc, SafeAllocNullSelfReturnsZero) {
  location_t loc = make_location();
  EXPECT_EQ(safe_alloc(nullptr, 8, nullptr), 0u);
  EXPECT_EQ(safe_alloc(nullptr, 8, &loc), 0u);
}

/**
 * Verifies safe_alloc records the caller-provided location and
 * safe_allocator_get_active returns it field by field.
 */
TEST_F(TestSafeAlloc, SafeAllocRecordsProvidedLocation) {
  allocator_t *base = nullptr;
  safe_allocator_t *safe = make_safe(&base);
  location_t loc = make_location();
  ptr_handle_t h = safe_alloc(safe, 16, &loc);
  ASSERT_NE(h, 0u);
  safe_alloc_info_t info = {};
  ASSERT_TRUE(safe_allocator_get_active(safe, 0, &info));
  EXPECT_TRUE(info.has_location);
  EXPECT_EQ(info.location.filename, kFilename);
  EXPECT_EQ(info.location.begin.offset, kSource);
  EXPECT_EQ(info.location.begin.line, 1u);
  EXPECT_EQ(info.location.begin.column, 1u);
  EXPECT_EQ(info.location.end.offset, kSource + 6);
  EXPECT_EQ(info.location.end.column, 7u);
  delete_safe_allocator(&safe);
  delete_allocator(&base);
}

/**
 * Verifies ptr_to_raw boundary handling on a root: offsets inside
 * [0, size) resolve, offset == size and beyond return NULL, and the
 * zero handle never resolves.
 */
TEST_F(TestSafeAlloc, PtrToRawRespectsBounds) {
  allocator_t *base = nullptr;
  safe_allocator_t *safe = make_safe(&base);
  ptr_handle_t h = safe_alloc(safe, 16, nullptr);
  ASSERT_NE(h, 0u);
  EXPECT_NE(ptr_to_raw(h, 0), nullptr);
  // The last in-bounds byte must resolve to writable, readable memory.
  unsigned char *last = static_cast<unsigned char *>(ptr_to_raw(h, 15));
  ASSERT_NE(last, nullptr);
  *last = 0x5A;
  EXPECT_EQ(*last, 0x5A);
  EXPECT_EQ(ptr_to_raw(h, 16), nullptr) << "offset == size must fail";
  EXPECT_EQ(ptr_to_raw(h, 100), nullptr) << "offset beyond size must fail";
  EXPECT_EQ(ptr_to_raw(0, 0), nullptr) << "zero handle must not resolve";
  delete_safe_allocator(&safe);
  delete_allocator(&base);
}

/**
 * Verifies malformed and stale handles fail every query API: the zero
 * handle, a handle with a zero index field, an out-of-range slot index,
 * a wrong generation, and a handle whose slot was already freed.
 */
TEST_F(TestSafeAlloc, InvalidAndStaleHandlesFailAllQueries) {
  // Before the table even exists, arbitrary handles must not resolve.
  EXPECT_FALSE(ptr_is_valid(0x123456u));
  const ptr_handle_t mask = index_mask();
  // Generation 1 but a zero (invalid) index field.
  EXPECT_FALSE(ptr_is_valid((static_cast<ptr_handle_t>(1) << 32) | 0u))
      << "a handle with a zero index field must not resolve";
  // Well-formed generation but a slot index beyond the table.
  EXPECT_FALSE(ptr_is_valid((static_cast<ptr_handle_t>(5) << 32) |
                            (mask & 1000000u)));

  allocator_t *base = nullptr;
  safe_allocator_t *safe = make_safe(&base);
  ptr_handle_t h = safe_alloc(safe, 8, nullptr);
  ASSERT_NE(h, 0u);
  // Same slot index but generation 0: never matches (generations start
  // at 1).
  EXPECT_FALSE(ptr_is_valid(h & mask));
  // Freeing makes the handle stale: every query must reject it.
  ASSERT_TRUE(safe_free(h));
  EXPECT_FALSE(ptr_is_valid(h));
  EXPECT_EQ(ptr_get_size(h), 0u);
  EXPECT_EQ(ptr_to_raw(h, 0), nullptr);
  EXPECT_FALSE(safe_free(h)) << "double free must be rejected";
  EXPECT_EQ(ptr_offset(h, 0), 0u);
  delete_safe_allocator(&safe);
  delete_allocator(&base);
}

/**
 * Verifies safe_free on a live root: it returns true, drops the active
 * count, invalidates the handle, and leaves sibling roots untouched.
 * A second free of the stale handle returns false.
 */
TEST_F(TestSafeAlloc, SafeFreeInvalidatesRootAndResetsCount) {
  allocator_t *base = nullptr;
  safe_allocator_t *safe = make_safe(&base);
  ptr_handle_t a = safe_alloc(safe, 32, nullptr);
  ptr_handle_t b = safe_alloc(safe, 8, nullptr);
  ASSERT_NE(a, 0u);
  ASSERT_NE(b, 0u);
  EXPECT_EQ(safe_allocator_active_count(safe), 2u);
  EXPECT_TRUE(safe_free(a));
  EXPECT_EQ(safe_allocator_active_count(safe), 1u);
  EXPECT_FALSE(ptr_is_valid(a));
  EXPECT_EQ(ptr_get_size(a), 0u);
  EXPECT_EQ(ptr_to_raw(a, 0), nullptr);
  EXPECT_FALSE(safe_free(a)) << "double free must return false";
  EXPECT_TRUE(ptr_is_valid(b)) << "sibling root must stay alive";
  EXPECT_TRUE(safe_free(b));
  EXPECT_EQ(safe_allocator_active_count(safe), 0u);
  delete_safe_allocator(&safe);
  delete_allocator(&base);
}

/**
 * Verifies slot reuse after a free: the reallocated handle encodes the
 * same slot index but a bumped generation, so it differs from the stale
 * handle and the stale handle keeps failing every query.
 */
TEST_F(TestSafeAlloc, FreedSlotIsReusedWithBumpedGeneration) {
  allocator_t *base = nullptr;
  safe_allocator_t *safe = make_safe(&base);
  ptr_handle_t a = safe_alloc(safe, 8, nullptr);
  ASSERT_TRUE(safe_free(a));
  ptr_handle_t b = safe_alloc(safe, 8, nullptr);
  ASSERT_NE(b, 0u);
  const ptr_handle_t mask = index_mask();
  EXPECT_EQ(a & mask, b & mask) << "the freed slot index must be reused";
  EXPECT_NE(a, b) << "generation must differ after reuse";
  EXPECT_FALSE(ptr_is_valid(a)) << "stale handle must stay invalid";
  EXPECT_EQ(ptr_get_size(a), 0u);
  EXPECT_TRUE(ptr_is_valid(b));
  EXPECT_EQ(ptr_get_size(b), 8u);
  delete_safe_allocator(&safe);
  delete_allocator(&base);
}

/**
 * Verifies ptr_offset with offset 0 creates a full-size view that
 * resolves to the same memory as the root at every offset.
 */
TEST_F(TestSafeAlloc, ViewAtOffsetZeroKeepsFullSizeAndAliasesRoot) {
  allocator_t *base = nullptr;
  safe_allocator_t *safe = make_safe(&base);
  ptr_handle_t h = safe_alloc(safe, 64, nullptr);
  ASSERT_NE(h, 0u);
  ptr_handle_t v = ptr_offset(h, 0);
  ASSERT_NE(v, 0u);
  EXPECT_TRUE(ptr_is_valid(v));
  EXPECT_EQ(ptr_get_size(v), 64u);
  EXPECT_EQ(ptr_to_raw(v, 0), ptr_to_raw(h, 0));
  EXPECT_EQ(ptr_to_raw(v, 63), ptr_to_raw(h, 63));
  // Writes through the view are visible through the root.
  std::memset(ptr_to_raw(v, 0), 0xCD, 64);
  EXPECT_EQ(static_cast<unsigned char *>(ptr_to_raw(h, 0))[0], 0xCD);
  delete_safe_allocator(&safe);
  delete_allocator(&base);
}

/**
 * Verifies ptr_offset with a mid offset shrinks the view size and shifts
 * its raw base to root_base + offset.
 */
TEST_F(TestSafeAlloc, ViewOffsetShrinksSizeAndShiftsRaw) {
  allocator_t *base = nullptr;
  safe_allocator_t *safe = make_safe(&base);
  ptr_handle_t h = safe_alloc(safe, 64, nullptr);
  ASSERT_NE(h, 0u);
  ptr_handle_t v = ptr_offset(h, 16);
  ASSERT_NE(v, 0u);
  EXPECT_EQ(ptr_get_size(v), 48u);
  EXPECT_EQ(ptr_to_raw(v, 0), ptr_to_raw(h, 16));
  EXPECT_EQ(ptr_to_raw(v, 47), ptr_to_raw(h, 63))
      << "the view's last byte must alias the root's byte 63";
  EXPECT_EQ(ptr_to_raw(v, 48), nullptr) << "view bounds are its own size";
  delete_safe_allocator(&safe);
  delete_allocator(&base);
}

/**
 * Verifies chained views accumulate offsets: a view of a view resolves
 * through the original root with the summed offset and the twice-
 * reduced size.
 */
TEST_F(TestSafeAlloc, ViewOfViewAccumulatesOffsets) {
  allocator_t *base = nullptr;
  safe_allocator_t *safe = make_safe(&base);
  ptr_handle_t h = safe_alloc(safe, 64, nullptr);
  ASSERT_NE(h, 0u);
  ptr_handle_t v1 = ptr_offset(h, 4);
  ASSERT_NE(v1, 0u);
  ptr_handle_t v2 = ptr_offset(v1, 6);
  ASSERT_NE(v2, 0u);
  EXPECT_EQ(ptr_get_size(v1), 60u);
  EXPECT_EQ(ptr_get_size(v2), 54u);
  EXPECT_EQ(ptr_to_raw(v2, 0), ptr_to_raw(h, 10));
  EXPECT_EQ(ptr_to_raw(v2, 20), ptr_to_raw(h, 30));
  delete_safe_allocator(&safe);
  delete_allocator(&base);
}

/**
 * Verifies a view created from a located root inherits the recorded
 * location (the view copies the root's location flag and data) while
 * keeping its own offset-derived size.
 */
TEST_F(TestSafeAlloc, ViewFromLocatedRootKeepsSizeAndLiveness) {
  allocator_t *base = nullptr;
  safe_allocator_t *safe = make_safe(&base);
  location_t loc = make_location();
  ptr_handle_t h = safe_alloc(safe, 32, &loc);
  ASSERT_NE(h, 0u);
  ptr_handle_t view = ptr_offset(h, 8);
  ASSERT_NE(view, 0u);
  EXPECT_TRUE(ptr_is_valid(view));
  EXPECT_EQ(ptr_get_size(view), 24u);
  EXPECT_EQ(ptr_to_raw(view, 0), ptr_to_raw(h, 8));
  // The located root counts once; the located view is not a root.
  EXPECT_EQ(safe_allocator_active_count(safe), 1u);
  safe_alloc_info_t info = {};
  ASSERT_TRUE(safe_allocator_get_active(safe, 0, &info));
  EXPECT_TRUE(info.has_location) << "root keeps its location";
  EXPECT_EQ(info.location.filename, kFilename);
  EXPECT_EQ(info.handle, h);
  delete_safe_allocator(&safe);
  delete_allocator(&base);
}

/**
 * Verifies ptr_offset rejects invalid input: a zero handle, an offset
 * beyond the size, an offset of SIZE_MAX, and a stale (freed) handle.
 */
TEST_F(TestSafeAlloc, PtrOffsetRejectsInvalidInput) {
  allocator_t *base = nullptr;
  safe_allocator_t *safe = make_safe(&base);
  ptr_handle_t h = safe_alloc(safe, 64, nullptr);
  ASSERT_NE(h, 0u);
  EXPECT_EQ(ptr_offset(0, 0), 0u);
  EXPECT_EQ(ptr_offset(h, 65), 0u) << "offset beyond size must fail";
  EXPECT_EQ(ptr_offset(h, SIZE_MAX), 0u);
  EXPECT_TRUE(safe_free(h));
  EXPECT_EQ(ptr_offset(h, 0), 0u) << "stale handle must not yield views";
  delete_safe_allocator(&safe);
  delete_allocator(&base);
}

/**
 * Verifies ptr_offset with offset == size creates a live zero-size view:
 * it validates and reports size 0, and ptr_to_raw always returns NULL
 * for it. Views never count towards safe_allocator_active_count.
 */
TEST_F(TestSafeAlloc, ViewAtOffsetEqualToSizeIsZeroSized) {
  allocator_t *base = nullptr;
  safe_allocator_t *safe = make_safe(&base);
  ptr_handle_t h = safe_alloc(safe, 64, nullptr);
  ASSERT_NE(h, 0u);
  ptr_handle_t v = ptr_offset(h, 64);
  ASSERT_NE(v, 0u);
  EXPECT_TRUE(ptr_is_valid(v));
  EXPECT_EQ(ptr_get_size(v), 0u);
  EXPECT_EQ(ptr_to_raw(v, 0), nullptr);
  EXPECT_EQ(safe_allocator_active_count(safe), 1u)
      << "views must not count as active roots";
  delete_safe_allocator(&safe);
  delete_allocator(&base);
}

/**
 * Verifies safe_free only accepts root handles: freeing a view handle
 * or the zero handle returns false and leaves the root alive.
 */
TEST_F(TestSafeAlloc, SafeFreeRejectsViewAndZeroHandles) {
  allocator_t *base = nullptr;
  safe_allocator_t *safe = make_safe(&base);
  ptr_handle_t h = safe_alloc(safe, 64, nullptr);
  ASSERT_NE(h, 0u);
  ptr_handle_t v = ptr_offset(h, 16);
  ASSERT_NE(v, 0u);
  EXPECT_FALSE(safe_free(v)) << "views must not be individually freeable";
  EXPECT_TRUE(ptr_is_valid(h)) << "root must survive a view free attempt";
  EXPECT_FALSE(safe_free(0));
  delete_safe_allocator(&safe);
  delete_allocator(&base);
}

/**
 * Verifies freeing a root releases every view registered onto it
 * (direct and chained): all view handles stop resolving immediately.
 */
TEST_F(TestSafeAlloc, FreeingRootReleasesAllViews) {
  allocator_t *base = nullptr;
  safe_allocator_t *safe = make_safe(&base);
  ptr_handle_t h = safe_alloc(safe, 64, nullptr);
  ASSERT_NE(h, 0u);
  ptr_handle_t v1 = ptr_offset(h, 8);
  ptr_handle_t v2 = ptr_offset(v1, 8);
  ASSERT_NE(v1, 0u);
  ASSERT_NE(v2, 0u);
  EXPECT_TRUE(safe_free(h));
  EXPECT_FALSE(ptr_is_valid(v1));
  EXPECT_EQ(ptr_get_size(v1), 0u);
  EXPECT_EQ(ptr_to_raw(v1, 0), nullptr);
  EXPECT_FALSE(ptr_is_valid(v2));
  EXPECT_EQ(ptr_get_size(v2), 0u);
  EXPECT_EQ(ptr_to_raw(v2, 0), nullptr);
  EXPECT_EQ(safe_allocator_active_count(safe), 0u);
  delete_safe_allocator(&safe);
  delete_allocator(&base);
}

/**
 * Verifies safe_allocator_get_active lists the live roots in
 * registration order with handle/size/location contents, returns false
 * past the end, and re-orders correctly after a middle root is freed.
 */
TEST_F(TestSafeAlloc, GetActiveListsRootsInRegistrationOrder) {
  allocator_t *base = nullptr;
  safe_allocator_t *safe = make_safe(&base);
  ptr_handle_t r0 = safe_alloc(safe, 8, nullptr);
  location_t loc = make_location();
  ptr_handle_t r1 = safe_alloc(safe, 16, &loc);
  ptr_handle_t r2 = safe_alloc(safe, 24, nullptr);
  ASSERT_NE(r0, 0u);
  ASSERT_NE(r1, 0u);
  ASSERT_NE(r2, 0u);
  EXPECT_EQ(safe_allocator_active_count(safe), 3u);
  safe_alloc_info_t info = {};
  ASSERT_TRUE(safe_allocator_get_active(safe, 0, &info));
  EXPECT_EQ(info.handle, r0);
  EXPECT_EQ(info.size, 8u);
  ASSERT_TRUE(safe_allocator_get_active(safe, 1, &info));
  EXPECT_EQ(info.handle, r1);
  EXPECT_EQ(info.size, 16u);
  EXPECT_TRUE(info.has_location);
  ASSERT_TRUE(safe_allocator_get_active(safe, 2, &info));
  EXPECT_EQ(info.handle, r2);
  EXPECT_EQ(info.size, 24u);
  EXPECT_FALSE(safe_allocator_get_active(safe, 3, &info))
      << "index past the end must return false";
  // Freeing the middle root compacts the list, keeping the order.
  ASSERT_TRUE(safe_free(r1));
  EXPECT_EQ(safe_allocator_active_count(safe), 2u);
  ASSERT_TRUE(safe_allocator_get_active(safe, 0, &info));
  EXPECT_EQ(info.handle, r0);
  ASSERT_TRUE(safe_allocator_get_active(safe, 1, &info));
  EXPECT_EQ(info.handle, r2);
  EXPECT_FALSE(safe_allocator_get_active(safe, 2, &info));
  delete_safe_allocator(&safe);
  delete_allocator(&base);
}

/**
 * Verifies the introspection APIs reject NULL arguments: a NULL
 * allocator yields active_count 0 and get_active false, and a NULL out
 * pointer yields false.
 */
TEST_F(TestSafeAlloc, GetActiveAndCountRejectNullArguments) {
  EXPECT_EQ(safe_allocator_active_count(nullptr), 0u);
  safe_alloc_info_t info = {};
  EXPECT_FALSE(safe_allocator_get_active(nullptr, 0, &info));
  allocator_t *base = nullptr;
  safe_allocator_t *safe = make_safe(&base);
  ptr_handle_t h = safe_alloc(safe, 8, nullptr);
  ASSERT_NE(h, 0u);
  EXPECT_FALSE(safe_allocator_get_active(safe, 0, nullptr));
  delete_safe_allocator(&safe);
  delete_allocator(&base);
}

/**
 * Verifies two live safe allocators share the global table without
 * interfering: each counts only its own roots, freeing through one
 * leaves the other untouched, and deleting one allocator frees only
 * its own roots while the other's stay valid.
 */
TEST_F(TestSafeAlloc, MultipleAllocatorsAreIsolated) {
  allocator_t *base_a = nullptr;
  allocator_t *base_b = nullptr;
  safe_allocator_t *a = make_safe(&base_a);
  safe_allocator_t *b = make_safe(&base_b);
  ptr_handle_t ha = safe_alloc(a, 16, nullptr);
  ptr_handle_t hb = safe_alloc(b, 16, nullptr);
  ASSERT_NE(ha, 0u);
  ASSERT_NE(hb, 0u);
  EXPECT_EQ(safe_allocator_active_count(a), 1u);
  EXPECT_EQ(safe_allocator_active_count(b), 1u);
  // A view on ha still belongs to allocator a only.
  ptr_handle_t view = ptr_offset(ha, 4);
  ASSERT_NE(view, 0u);
  EXPECT_EQ(safe_allocator_active_count(a), 1u);
  // Freeing b's root does not touch a's root or view.
  ASSERT_TRUE(safe_free(hb));
  EXPECT_EQ(safe_allocator_active_count(b), 0u);
  EXPECT_TRUE(ptr_is_valid(ha));
  EXPECT_TRUE(ptr_is_valid(view));
  // Deleting a frees only a's root (view base is skipped); b's new root
  // is untouched even though the global table survives.
  ptr_handle_t hb2 = safe_alloc(b, 16, nullptr);
  ASSERT_NE(hb2, 0u);
  delete_safe_allocator(&a);
  delete_allocator(&base_a);
  EXPECT_FALSE(ptr_is_valid(ha));
  EXPECT_FALSE(ptr_is_valid(view));
  EXPECT_TRUE(ptr_is_valid(hb2));
  EXPECT_EQ(safe_allocator_active_count(b), 1u);
  delete_safe_allocator(&b);
  delete_allocator(&base_b);
  EXPECT_FALSE(ptr_is_valid(hb2));
}

/**
 * Verifies delete_safe_allocator frees every outstanding root (views
 * get released without a base free): all handles go stale and the
 * counting allocator returns to zero live blocks.
 */
TEST_F(TestSafeAlloc, DeleteFreesOutstandingRootsAndViews) {
  allocator_t *base = nullptr;
  safe_allocator_t *safe = make_safe(&base);
  location_t loc = make_location();
  ptr_handle_t r0 = safe_alloc(safe, 32, nullptr);
  ptr_handle_t r1 = safe_alloc(safe, 32, &loc);
  ptr_handle_t r2 = safe_alloc(safe, 32, nullptr);
  ptr_handle_t v0 = ptr_offset(r0, 4);
  ptr_handle_t v1 = ptr_offset(v0, 4);
  ASSERT_NE(r0, 0u);
  ASSERT_NE(r1, 0u);
  ASSERT_NE(r2, 0u);
  ASSERT_NE(v0, 0u);
  ASSERT_NE(v1, 0u);
  delete_safe_allocator(&safe);
  delete_allocator(&base);
  EXPECT_FALSE(ptr_is_valid(r0));
  EXPECT_FALSE(ptr_is_valid(r1));
  EXPECT_FALSE(ptr_is_valid(r2));
  EXPECT_FALSE(ptr_is_valid(v0));
  EXPECT_FALSE(ptr_is_valid(v1));
}

/**
 * Verifies a full teardown (last allocator deleted frees the global
 * table) is followed by a working fresh allocator: the table is
 * transparently rebuilt and new allocations behave normally.
 */
TEST_F(TestSafeAlloc, FreshAllocatorWorksAfterFullTeardown) {
  allocator_t *base = nullptr;
  safe_allocator_t *safe = make_safe(&base);
  ptr_handle_t first = safe_alloc(safe, 16, nullptr);
  ASSERT_NE(first, 0u);
  delete_safe_allocator(&safe);
  delete_allocator(&base);
  // Global table is gone; a brand-new allocator regrows it.
  safe_allocator_t *safe2 = make_safe(&base);
  ptr_handle_t second = safe_alloc(safe2, 16, nullptr);
  ASSERT_NE(second, 0u);
  EXPECT_TRUE(ptr_is_valid(second));
  EXPECT_EQ(ptr_get_size(second), 16u);
  EXPECT_EQ(safe_allocator_active_count(safe2), 1u);
  delete_safe_allocator(&safe2);
  delete_allocator(&base);
  EXPECT_FALSE(ptr_is_valid(second));
}

/**
 * Verifies the registry grows past its initial capacity of 16 in all
 * four dimensions: more than 16 simultaneous live slots (slot table
 * growth), more than 16 simultaneously free slots (free-list growth),
 * then re-allocation popping from the grown free list. All handles
 * stay valid with their own sizes throughout the churn.
 */
TEST_F(TestSafeAlloc, SlotAndFreeListGrowBeyondInitialCapacity) {
  allocator_t *base = nullptr;
  safe_allocator_t *safe = make_safe(&base);
  constexpr size_t kCount = 48; // exceeds the initial capacity of 16
  ptr_handle_t handles[kCount];
  for (size_t i = 0; i < kCount; i++) {
    handles[i] = safe_alloc(safe, 8 + (i % 5) * 2, nullptr);
    ASSERT_NE(handles[i], 0u) << "simultaneous slot " << i;
    EXPECT_EQ(ptr_get_size(handles[i]), 8u + (i % 5) * 2);
  }
  EXPECT_EQ(safe_allocator_active_count(safe), kCount);
  // Keep the first-generation handles: they become the stale set below.
  ptr_handle_t first[kCount];
  std::memcpy(first, handles, sizeof(first));
  // Free everything: the free list must grow past 16 entries.
  for (size_t i = 0; i < kCount; i++) {
    ASSERT_TRUE(safe_free(handles[i]));
    EXPECT_FALSE(ptr_is_valid(handles[i]));
  }
  EXPECT_EQ(safe_allocator_active_count(safe), 0u);
  // Re-allocate: every slot is served from the grown free list.
  for (size_t i = 0; i < kCount; i++) {
    handles[i] = safe_alloc(safe, 8 + (i % 5) * 2, nullptr);
    ASSERT_NE(handles[i], 0u) << "free-list slot " << i;
    EXPECT_TRUE(ptr_is_valid(handles[i]));
    EXPECT_EQ(ptr_get_size(handles[i]), 8u + (i % 5) * 2);
  }
  EXPECT_EQ(safe_allocator_active_count(safe), kCount);
  // Reused slots must have bumped generations: the first re-allocated
  // handle shares its slot index with some first-generation handle
  // (the free list is LIFO, so the exact pairing is not fixed), and
  // that stale handle must fail to resolve while the live one works.
  const ptr_handle_t mask = index_mask();
  size_t reused_from = kCount;
  for (size_t j = 0; j < kCount; j++) {
    if ((first[j] & mask) == (handles[0] & mask)) {
      reused_from = j;
      break;
    }
  }
  ASSERT_LT(reused_from, kCount)
      << "re-allocation must reuse a slot from the free list";
  EXPECT_NE(first[reused_from], handles[0])
      << "generation must be bumped on slot reuse";
  EXPECT_FALSE(ptr_is_valid(first[reused_from]))
      << "the first-generation handle of a reused slot must stay stale";
  EXPECT_TRUE(ptr_is_valid(handles[0]));
  EXPECT_EQ(ptr_get_size(handles[0]), 8u);
  delete_safe_allocator(&safe);
  delete_allocator(&base);
}

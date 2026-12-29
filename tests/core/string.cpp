// Description: Unit tests for the core string module (growable byte
//              string container: create/delete, getters, reserve/resize,
//              clear, get/set, append/assign family, insert/erase,
//              push/pop, geometric growth, buffer aliasing, and the
//              OOM panic paths).
// Create: 2026-12-26
#include "core/allocator.h"
#include "core/panic.h"
#include "core/panic_test_util.h"
#include "core/lsan_scope_guard.h"
#include "core/string.h"

#include <cstdlib>
#include <cstring>
#include <gtest/gtest.h>
#include <string>

// Contract under test (include/core/string.h Doxygen):
//   - Invariants: size excludes the NUL terminator; capacity is the
//     allocated byte count and is always >= size + 1; data[size] == '\0'
//     at all times. Payload is opaque bytes (no UTF-8 awareness, embedded
//     NULs allowed).
//   - create_string: empty string with minimum capacity 8.
//     delete_string: idempotent and NULL-safe.
//   - Borrowed data pointers are valid until the next mutation.
//   - reserve: never shrinks; requests below the current capacity are
//     no-ops; minimum capacity 8.
//   - resize: newly exposed bytes are zero-filled; (size_t)-1 is
//     rejected (returns NULL) so error sentinels cannot be forwarded.
//   - clear: resets size, keeps capacity.
//   - get: out-of-bounds reads return '\0'; set: out-of-bounds writes
//     return false and leave the string unchanged.
//   - append/append_cstr/append_char/assign: return the new size;
//     invalid arguments (NULL data with nonzero len, overflow of size)
//     return (size_t)-1 and leave the string unchanged; data may alias
//     the container's own buffer and is re-resolved after any
//     reallocation.
//   - insert/erase: idx > size is rejected with (size_t)-1; len == 0 is
//     a no-op returning the size; erase additionally rejects ranges
//     running past the end.
//   - push/pop: single-byte stack semantics; popping an empty string
//     returns (size_t)-1.
//   - Growth is geometric (capacity doubles, minimum 8).
namespace {

// Heap allocation hooks for the main fixture: plain std::malloc/std::free.
void *heap_alloc(size_t size) { return std::malloc(size); }
void heap_free(void *ptr) { std::free(ptr); }

// Deep-copies the payload so comparisons survive later mutations and
// embedded NUL bytes (string_get_data only borrows the buffer).
std::string snapshot(string_t *s) {
  return std::string(string_get_data(s), string_get_size(s));
}

} // namespace

class TestString : public ::testing::Test {
protected:
  allocator_t *_allocator = nullptr;

  void SetUp() override { _allocator = create_allocator(heap_alloc, heap_free); }
  void TearDown() override { delete_allocator(&_allocator); }
};

// ---------------------------------------------------------------------------
// create / delete
// ---------------------------------------------------------------------------

/**
 * Verifies create_string yields an empty, NUL-terminated string with the
 * minimum capacity 8, honoring every container invariant.
 */
TEST_F(TestString, CreateStringYieldsEmptyTerminatedMinCapacity) {
  string_t *s = create_string(_allocator);
  ASSERT_NE(s, nullptr);
  EXPECT_EQ(string_get_size(s), 0u);
  EXPECT_EQ(string_get_capacity(s), 8u);
  ASSERT_NE(string_get_data(s), nullptr);
  EXPECT_EQ(string_get_data(s)[0], '\0');
  EXPECT_GE(string_get_capacity(s), string_get_size(s) + 1);
  delete_string(&s);
}

/**
 * Verifies delete_string frees the string, nulls its out parameter, and a
 * second call on the nulled target is a safe no-op.
 */
TEST_F(TestString, DeleteStringFreesAndNullsThenIdempotent) {
  string_t *s = create_string(_allocator);
  ASSERT_NE(s, nullptr);
  delete_string(&s);
  EXPECT_EQ(s, nullptr) << "delete_string must null its out parameter";
  delete_string(&s); // Idempotent: the second free must not crash.
  EXPECT_EQ(s, nullptr);
}

/**
 * Verifies delete_string's NULL defenses: delete_string(nullptr) and
 * delete_string(&null_target) both return safely. The void call leaves
 * no observable state, so this case pins the must-not-crash contract.
 */
TEST_F(TestString, DeleteStringNullArgumentsSafe) {
  string_t *target = nullptr;
  delete_string(&target);
  delete_string(nullptr);
  EXPECT_EQ(target, nullptr);
}

// ---------------------------------------------------------------------------
// getters
// ---------------------------------------------------------------------------

/**
 * Verifies the getters reflect the container state after an append:
 * size counts payload bytes, capacity is the allocated byte count, and
 * get_data borrows a NUL-terminated buffer with the exact contents.
 */
TEST_F(TestString, GettersReflectStateAfterAppend) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "hello"), 5u);
  EXPECT_EQ(string_get_size(s), 5u);
  EXPECT_GE(string_get_capacity(s), 6u);
  EXPECT_STREQ(string_get_data(s), "hello");
  EXPECT_EQ(string_get_data(s)[5], '\0');
  delete_string(&s);
}

/**
 * Verifies string_get_data_mut borrows the same buffer for in-place
 * writes while size and the terminator stay intact.
 */
TEST_F(TestString, GetDataMutAllowsInPlaceOverwrite) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "abc"), 3u);
  char *buf = string_get_data_mut(s);
  ASSERT_NE(buf, nullptr);
  buf[0] = 'X';
  EXPECT_STREQ(string_get_data(s), "Xbc");
  EXPECT_EQ(string_get_size(s), 3u);
  delete_string(&s);
}

// ---------------------------------------------------------------------------
// reserve
// ---------------------------------------------------------------------------

/**
 * Verifies string_reserve grows the buffer, preserves the payload and
 * the terminator, updates the capacity, and returns the container.
 */
TEST_F(TestString, ReserveGrowsAndPreservesContent) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "hello"), 5u);
  string_t *ret = string_reserve(s, 64);
  EXPECT_EQ(ret, s) << "reserve must return the container itself";
  EXPECT_EQ(string_get_capacity(s), 64u);
  EXPECT_EQ(snapshot(s), std::string("hello"));
  EXPECT_EQ(string_get_data(s)[5], '\0');
  EXPECT_GE(string_get_capacity(s), string_get_size(s) + 1);
  delete_string(&s);
}

/**
 * Verifies reserve never shrinks: requests at or below the current
 * capacity are no-ops that keep the capacity and return the container.
 */
TEST_F(TestString, ReserveNeverShrinks) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "hello world"), 11u);
  const size_t cap_before = string_get_capacity(s);
  string_t *ret = string_reserve(s, cap_before - 1);
  EXPECT_EQ(ret, s);
  EXPECT_EQ(string_get_capacity(s), cap_before)
      << "reserve must not shrink the buffer";
  EXPECT_EQ(snapshot(s), std::string("hello world"));
  delete_string(&s);
}

/**
 * Verifies reserve clamps sub-minimum requests up to the minimum
 * capacity of 8 on a fresh string.
 */
TEST_F(TestString, ReserveClampsToMinimumCapacity) {
  string_t *s = create_string(_allocator);
  string_t *ret = string_reserve(s, 3);
  EXPECT_EQ(ret, s);
  EXPECT_EQ(string_get_capacity(s), 8u);
  delete_string(&s);
}

// ---------------------------------------------------------------------------
// resize
// ---------------------------------------------------------------------------

/**
 * Verifies resize grows the size and zero-fills the newly exposed bytes,
 * keeping the payload prefix and the terminator intact.
 */
TEST_F(TestString, ResizeGrowFillsExposedBytesWithZeros) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "abc"), 3u);
  string_t *ret = string_resize(s, 6);
  EXPECT_EQ(ret, s);
  EXPECT_EQ(string_get_size(s), 6u);
  EXPECT_EQ(snapshot(s), std::string("abc\0\0\0", 6));
  EXPECT_EQ(string_get(s, 3), '\0');
  EXPECT_EQ(string_get(s, 5), '\0');
  EXPECT_EQ(string_get_data(s)[6], '\0');
  EXPECT_GE(string_get_capacity(s), 7u);
  delete_string(&s);
}

/**
 * Verifies resize grows the capacity geometrically by doubling: a fresh
 * string (capacity 8) resized to 20 needs 21 bytes, doubling to 32.
 */
TEST_F(TestString, ResizeGrowsCapacityGeometrically) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_get_capacity(s), 8u);
  ASSERT_NE(string_resize(s, 20), nullptr);
  EXPECT_EQ(string_get_capacity(s), 32u);
  EXPECT_EQ(string_get_size(s), 20u);
  delete_string(&s);
}

/**
 * Verifies a shrink followed by a re-grow zero-fills the re-exposed
 * bytes instead of resurrecting stale payload ("abcd" -> "ab" ->
 * "ab\0\0").
 */
TEST_F(TestString, ResizeShrinkThenRegrowZeroFillsReexposedBytes) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "abcd"), 4u);
  ASSERT_NE(string_resize(s, 2), nullptr);
  EXPECT_EQ(snapshot(s), std::string("ab"));
  ASSERT_NE(string_resize(s, 4), nullptr);
  EXPECT_EQ(string_get_size(s), 4u);
  EXPECT_EQ(snapshot(s), std::string("ab\0\0", 4));
  EXPECT_EQ(string_get(s, 3), '\0');
  delete_string(&s);
}

/**
 * Verifies resize rejects the (size_t)-1 sentinel by returning NULL and
 * leaving the string unchanged (guard against error sentinels from the
 * append/insert family being blindly forwarded).
 */
TEST_F(TestString, ResizeRejectsSentinelSizeUnchanged) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "abc"), 3u);
  const std::string before = snapshot(s);
  EXPECT_EQ(string_resize(s, (size_t)-1), nullptr);
  EXPECT_EQ(string_get_size(s), 3u);
  EXPECT_EQ(snapshot(s), before);
  delete_string(&s);
}

// ---------------------------------------------------------------------------
// clear
// ---------------------------------------------------------------------------

/**
 * Verifies clear resets the size to zero and the buffer to the empty
 * string while keeping the allocated capacity unchanged.
 */
TEST_F(TestString, ClearResetsSizeKeepsCapacity) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "hello world"), 11u);
  const size_t cap_before = string_get_capacity(s);
  string_clear(s);
  EXPECT_EQ(string_get_size(s), 0u);
  EXPECT_STREQ(string_get_data(s), "");
  EXPECT_EQ(string_get_capacity(s), cap_before);
  delete_string(&s);
}

// ---------------------------------------------------------------------------
// get / set
// ---------------------------------------------------------------------------

/**
 * Verifies string_get returns each in-bounds byte of the payload.
 */
TEST_F(TestString, GetReturnsByteInBounds) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "abc"), 3u);
  EXPECT_EQ(string_get(s, 0), 'a');
  EXPECT_EQ(string_get(s, 1), 'b');
  EXPECT_EQ(string_get(s, 2), 'c');
  delete_string(&s);
}

/**
 * Verifies string_get returns '\0' for out-of-bounds indices, both the
 * first index past the end (idx == size) and a far-away index.
 */
TEST_F(TestString, GetReturnsNulOutOfBounds) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "abc"), 3u);
  EXPECT_EQ(string_get(s, 3), '\0');
  EXPECT_EQ(string_get(s, 1000), '\0');
  delete_string(&s);
}

/**
 * Verifies string_set overwrites an in-bounds byte and reports true.
 */
TEST_F(TestString, SetOverwritesByteInBounds) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "abc"), 3u);
  EXPECT_TRUE(string_set(s, 1, 'Z'));
  EXPECT_EQ(snapshot(s), std::string("aZc"));
  delete_string(&s);
}

/**
 * Verifies string_set rejects out-of-bounds indices (idx == size and a
 * far-away idx) with false and leaves the string unchanged.
 */
TEST_F(TestString, SetRejectsOutOfBoundsUnchanged) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "abc"), 3u);
  EXPECT_FALSE(string_set(s, 3, 'Z'));
  EXPECT_FALSE(string_set(s, 1000, 'Z'));
  EXPECT_EQ(snapshot(s), std::string("abc"));
  EXPECT_EQ(string_get_size(s), 3u);
  delete_string(&s);
}

// ---------------------------------------------------------------------------
// append family
// ---------------------------------------------------------------------------

/**
 * Verifies append copies the byte range to the tail and returns the new
 * size, honoring the invariants (terminator at data[size]).
 */
TEST_F(TestString, AppendCopiesBytesAndReturnsNewSize) {
  string_t *s = create_string(_allocator);
  EXPECT_EQ(string_append(s, "ab", 2), 2u);
  EXPECT_EQ(string_append(s, "cd", 2), 4u);
  EXPECT_EQ(string_get_size(s), 4u);
  EXPECT_EQ(snapshot(s), std::string("abcd"));
  EXPECT_EQ(string_get_data(s)[4], '\0');
  delete_string(&s);
}

/**
 * Verifies append with zero length is a no-op returning the current
 * size, including a NULL data pointer with len == 0.
 */
TEST_F(TestString, AppendZeroLengthIsNullDataNoOp) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "abc"), 3u);
  EXPECT_EQ(string_append(s, "", 0), 3u);
  EXPECT_EQ(string_append(s, nullptr, 0), 3u);
  EXPECT_EQ(snapshot(s), std::string("abc"));
  EXPECT_EQ(string_get_size(s), 3u);
  delete_string(&s);
}

/**
 * Verifies append rejects a NULL data pointer with nonzero length by
 * returning (size_t)-1 and leaving the string unchanged.
 */
TEST_F(TestString, AppendNullDataNonzeroLenRejectedUnchanged) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "abc"), 3u);
  const std::string before = snapshot(s);
  EXPECT_EQ(string_append(s, nullptr, 2), (size_t)-1);
  EXPECT_EQ(string_get_size(s), 3u);
  EXPECT_EQ(snapshot(s), before);
  delete_string(&s);
}

/**
 * Verifies append rejects lengths that would overflow the size: both
 * (size_t)-1 and the exact overflow boundary len == (size_t)-1 - size
 * return (size_t)-1 and leave the string unchanged.
 */
TEST_F(TestString, AppendOverflowLenRejectedUnchanged) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "abc"), 3u);
  const std::string before = snapshot(s);
  EXPECT_EQ(string_append(s, "x", (size_t)-1), (size_t)-1);
  EXPECT_EQ(string_append(s, "x", (size_t)-1 - 3), (size_t)-1);
  EXPECT_EQ(string_get_size(s), 3u);
  EXPECT_EQ(snapshot(s), before);
  delete_string(&s);
}

/**
 * Verifies geometric growth: appending 8 bytes to a fresh string (cap 8)
 * doubles to 16, and 8 more bytes double 16 to 32.
 */
TEST_F(TestString, AppendGrowsCapacityGeometrically) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append(s, "12345678", 8), 8u);
  EXPECT_EQ(string_get_capacity(s), 16u);
  ASSERT_EQ(string_append(s, "12345678", 8), 16u);
  EXPECT_EQ(string_get_capacity(s), 32u);
  EXPECT_GE(string_get_capacity(s), string_get_size(s) + 1);
  delete_string(&s);
}

/**
 * Verifies a byte range with an embedded NUL is copied verbatim: size
 * counts 3 bytes, index 1 reads as '\0', and the tail byte survives.
 */
TEST_F(TestString, AppendKeepsEmbeddedNulBytes) {
  string_t *s = create_string(_allocator);
  EXPECT_EQ(string_append(s, "a\0b", 3), 3u);
  EXPECT_EQ(string_get_size(s), 3u);
  EXPECT_EQ(string_get(s, 0), 'a');
  EXPECT_EQ(string_get(s, 1), '\0');
  EXPECT_EQ(string_get(s, 2), 'b');
  EXPECT_EQ(string_get_data(s)[3], '\0');
  delete_string(&s);
}

/**
 * Verifies appending a slice of the container's own buffer forces a
 * reallocation (needed 17 > capacity 16) and the aliased source is
 * re-resolved to the new buffer by offset: "hello world" + its own
 * "world" slice becomes "hello worldworld".
 */
TEST_F(TestString, AppendAliasedSliceCorrectAfterReallocation) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "hello world"), 11u);
  ASSERT_EQ(string_get_capacity(s), 16u); // geometric growth: 8 -> 16
  size_t grew = string_append(s, string_get_data(s) + 6, 5);
  EXPECT_EQ(grew, 16u);
  EXPECT_EQ(string_get_capacity(s), 32u); // geometric doubling: 16 -> 32
  EXPECT_EQ(snapshot(s), std::string("hello worldworld"));
  delete_string(&s);
}

/**
 * Verifies appending an aliased slice without reallocation copies from
 * the same buffer when the capacity already suffices.
 */
TEST_F(TestString, AppendAliasedSliceWithoutReallocation) {
  string_t *s = create_string(_allocator);
  ASSERT_NE(string_reserve(s, 64), nullptr);
  ASSERT_EQ(string_assign(s, "hello world", 11), 11u);
  EXPECT_EQ(string_get_capacity(s), 64u);
  size_t grew = string_append(s, string_get_data(s) + 6, 5);
  EXPECT_EQ(grew, 16u);
  EXPECT_EQ(string_get_capacity(s), 64u) << "no growth expected here";
  EXPECT_EQ(snapshot(s), std::string("hello worldworld"));
  delete_string(&s);
}

/**
 * Verifies append_cstr appends strlen(cstr) bytes and returns the new
 * size.
 */
TEST_F(TestString, AppendCstrAppendsAndReturnsNewSize) {
  string_t *s = create_string(_allocator);
  EXPECT_EQ(string_append_cstr(s, "hello"), 5u);
  EXPECT_EQ(string_append_cstr(s, " world"), 11u);
  EXPECT_EQ(snapshot(s), std::string("hello world"));
  delete_string(&s);
}

/**
 * Verifies append_cstr rejects a NULL C string with (size_t)-1 and
 * leaves the string unchanged.
 */
TEST_F(TestString, AppendCstrNullRejectedUnchanged) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "abc"), 3u);
  const std::string before = snapshot(s);
  EXPECT_EQ(string_append_cstr(s, nullptr), (size_t)-1);
  EXPECT_EQ(string_get_size(s), 3u);
  EXPECT_EQ(snapshot(s), before);
  delete_string(&s);
}

/**
 * Verifies append_char appends a single byte and returns the new size,
 * including a NUL byte as a plain payload byte.
 */
TEST_F(TestString, AppendCharAppendsSingleByte) {
  string_t *s = create_string(_allocator);
  EXPECT_EQ(string_append_char(s, 'a'), 1u);
  EXPECT_EQ(string_append_char(s, '\0'), 2u);
  EXPECT_EQ(string_append_char(s, 'c'), 3u);
  EXPECT_EQ(string_get_size(s), 3u);
  EXPECT_EQ(string_get(s, 1), '\0');
  EXPECT_EQ(string_get(s, 2), 'c');
  delete_string(&s);
}

// ---------------------------------------------------------------------------
// assign
// ---------------------------------------------------------------------------

/**
 * Verifies assign replaces the whole payload with the given range,
 * growing the capacity when needed, and returns the new size.
 */
TEST_F(TestString, AssignReplacesContentAndReturnsNewSize) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "old value"), 9u);
  size_t after = string_assign(s, "new", 3);
  EXPECT_EQ(after, 3u);
  EXPECT_EQ(string_get_size(s), 3u);
  EXPECT_EQ(snapshot(s), std::string("new"));
  EXPECT_EQ(string_get_data(s)[3], '\0');
  EXPECT_GE(string_get_capacity(s), 4u);
  delete_string(&s);
}

/**
 * Verifies assign rejects a NULL data pointer with nonzero length,
 * returning (size_t)-1 and leaving the string unchanged.
 */
TEST_F(TestString, AssignNullDataNonzeroLenRejectedUnchanged) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "abc"), 3u);
  const std::string before = snapshot(s);
  EXPECT_EQ(string_assign(s, nullptr, 2), (size_t)-1);
  EXPECT_EQ(string_get_size(s), 3u);
  EXPECT_EQ(snapshot(s), before);
  delete_string(&s);
}

/**
 * Verifies assign rejects the (size_t)-1 sentinel length (a common
 * error value from the append/insert family) with (size_t)-1 and leaves
 * the string unchanged.
 */
TEST_F(TestString, AssignSentinelLenRejectedUnchanged) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "abc"), 3u);
  const std::string before = snapshot(s);
  EXPECT_EQ(string_assign(s, "zz", (size_t)-1), (size_t)-1);
  EXPECT_EQ(string_get_size(s), 3u);
  EXPECT_EQ(snapshot(s), before);
  delete_string(&s);
}

/**
 * Verifies assign with a zero length (even a NULL pointer) resets the
 * string to empty while keeping the capacity.
 */
TEST_F(TestString, AssignZeroLenResetsToEmpty) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "hello"), 5u);
  const size_t cap_before = string_get_capacity(s);
  EXPECT_EQ(string_assign(s, nullptr, 0), 0u);
  EXPECT_EQ(string_get_size(s), 0u);
  EXPECT_STREQ(string_get_data(s), "");
  EXPECT_EQ(string_get_capacity(s), cap_before);
  delete_string(&s);
}

/**
 * Verifies assign from a front slice of the container's own buffer
 * (overlapping memmove source): "hello world" assigned its first 5
 * bytes becomes "hello".
 */
TEST_F(TestString, AssignAliasedFrontSegment) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "hello world"), 11u);
  size_t after = string_assign(s, string_get_data(s), 5);
  EXPECT_EQ(after, 5u);
  EXPECT_EQ(snapshot(s), std::string("hello"));
  delete_string(&s);
}

/**
 * Verifies assign from a rear slice of the container's own buffer
 * (overlapping memmove source): "hello world" assigned bytes 6..10
 * becomes "world".
 */
TEST_F(TestString, AssignAliasedRearSegment) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "hello world"), 11u);
  size_t after = string_assign(s, string_get_data(s) + 6, 5);
  EXPECT_EQ(after, 5u);
  EXPECT_EQ(snapshot(s), std::string("world"));
  delete_string(&s);
}

/**
 * Verifies assign still resolves the aliased source correctly after an
 * explicit reserve enlarged (and thus moved) the buffer.
 */
TEST_F(TestString, AssignAliasedAfterReserveStillCorrect) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "hello world"), 11u);
  ASSERT_NE(string_reserve(s, 64), nullptr);
  size_t after = string_assign(s, string_get_data(s) + 6, 5);
  EXPECT_EQ(after, 5u);
  EXPECT_EQ(snapshot(s), std::string("world"));
  delete_string(&s);
}

// ---------------------------------------------------------------------------
// insert
// ---------------------------------------------------------------------------

/**
 * Verifies insert in the middle shifts the tail right and splices the
 * bytes in at the index.
 */
TEST_F(TestString, InsertMiddleShiftsTail) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "hello"), 5u);
  EXPECT_EQ(string_insert(s, 2, "XY", 2), 7u);
  EXPECT_EQ(string_get_size(s), 7u);
  EXPECT_EQ(snapshot(s), std::string("heXYllo"));
  delete_string(&s);
}

/**
 * Verifies insert at index 0 prepends and at idx == size appends.
 */
TEST_F(TestString, InsertAtStartAndEnd) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "ell"), 3u);
  EXPECT_EQ(string_insert(s, 0, "h", 1), 4u);
  EXPECT_EQ(snapshot(s), std::string("hell"));
  EXPECT_EQ(string_insert(s, 4, "o", 1), 5u);
  EXPECT_EQ(snapshot(s), std::string("hello"));
  delete_string(&s);
}

/**
 * Verifies insert rejects idx > size (even with len == 0) with
 * (size_t)-1 and leaves the string unchanged.
 */
TEST_F(TestString, InsertIdxBeyondSizeRejectedUnchanged) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "abc"), 3u);
  const std::string before = snapshot(s);
  EXPECT_EQ(string_insert(s, 4, "x", 1), (size_t)-1);
  EXPECT_EQ(string_insert(s, 4, "", 0), (size_t)-1);
  EXPECT_EQ(string_get_size(s), 3u);
  EXPECT_EQ(snapshot(s), before);
  delete_string(&s);
}

/**
 * Verifies insert with len == 0 is a no-op returning the size, also for
 * a NULL data pointer with len == 0.
 */
TEST_F(TestString, InsertZeroLenIsNoOpReturningSize) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "abc"), 3u);
  EXPECT_EQ(string_insert(s, 1, "", 0), 3u);
  EXPECT_EQ(string_insert(s, 3, nullptr, 0), 3u);
  EXPECT_EQ(snapshot(s), std::string("abc"));
  delete_string(&s);
}

/**
 * Verifies insert rejects a NULL data pointer with nonzero length with
 * (size_t)-1, leaving the string unchanged.
 */
TEST_F(TestString, InsertNullDataNonzeroLenRejectedUnchanged) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "abc"), 3u);
  const std::string before = snapshot(s);
  EXPECT_EQ(string_insert(s, 1, nullptr, 2), (size_t)-1);
  EXPECT_EQ(string_get_size(s), 3u);
  EXPECT_EQ(snapshot(s), before);
  delete_string(&s);
}

/**
 * Verifies insert rejects lengths that would overflow the size, both
 * (size_t)-1 and the exact boundary len == (size_t)-1 - size, leaving
 * the string unchanged.
 */
TEST_F(TestString, InsertOverflowLenRejectedUnchanged) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "abc"), 3u);
  const std::string before = snapshot(s);
  EXPECT_EQ(string_insert(s, 1, "x", (size_t)-1), (size_t)-1);
  EXPECT_EQ(string_insert(s, 1, "x", (size_t)-1 - 3), (size_t)-1);
  EXPECT_EQ(string_get_size(s), 3u);
  EXPECT_EQ(snapshot(s), before);
  delete_string(&s);
}

/**
 * Verifies inserting a slice of the container's own buffer takes the
 * temporary-copy path and stays correct across the reallocation that
 * follows: "hello world" with its own "world" slice inserted at index 5
 * becomes "helloworld world".
 */
TEST_F(TestString, InsertAliasedSourceWithReallocation) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "hello world"), 11u);
  ASSERT_EQ(string_get_capacity(s), 16u); // geometric growth: 8 -> 16
  size_t after = string_insert(s, 5, string_get_data(s) + 6, 5);
  EXPECT_EQ(after, 16u);
  EXPECT_EQ(string_get_size(s), 16u);
  EXPECT_EQ(snapshot(s), std::string("helloworld world"));
  EXPECT_GE(string_get_capacity(s), 17u);
  delete_string(&s);
}

/**
 * Verifies inserting an aliased slice when the capacity already
 * suffices (no reallocation) still produces the correct splice through
 * the temporary-copy path.
 */
TEST_F(TestString, InsertAliasedSourceWithoutReallocation) {
  string_t *s = create_string(_allocator);
  ASSERT_NE(string_reserve(s, 64), nullptr);
  ASSERT_EQ(string_assign(s, "hello world", 11), 11u);
  const size_t cap_before = string_get_capacity(s);
  size_t after = string_insert(s, 5, string_get_data(s) + 6, 5);
  EXPECT_EQ(after, 16u);
  EXPECT_EQ(string_get_capacity(s), cap_before);
  EXPECT_EQ(snapshot(s), std::string("helloworld world"));
  delete_string(&s);
}

/**
 * Verifies insert on a fresh string reserves exactly the needed capacity
 * (size + len + 1 bytes, above the minimum of 8) and keeps the payload
 * and terminator intact.
 */
TEST_F(TestString, InsertReservesExactlyNeededCapacity) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_get_capacity(s), 8u);
  EXPECT_EQ(string_insert(s, 0, "0123456789", 10), 10u);
  EXPECT_EQ(string_get_capacity(s), 11u);
  EXPECT_EQ(snapshot(s), std::string("0123456789"));
  delete_string(&s);
}

// ---------------------------------------------------------------------------
// erase
// ---------------------------------------------------------------------------

/**
 * Verifies erase removes a middle range and shifts the tail left.
 */
TEST_F(TestString, EraseMiddleShiftsTailLeft) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "hello world"), 11u);
  EXPECT_EQ(string_erase(s, 5, 6), 5u);
  EXPECT_EQ(string_get_size(s), 5u);
  EXPECT_EQ(snapshot(s), std::string("hello"));
  delete_string(&s);
}

/**
 * Verifies erase can remove the entire payload in one call.
 */
TEST_F(TestString, EraseWholeStringYieldsEmpty) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "hello"), 5u);
  EXPECT_EQ(string_erase(s, 0, 5), 0u);
  EXPECT_EQ(string_get_size(s), 0u);
  EXPECT_STREQ(string_get_data(s), "");
  delete_string(&s);
}

/**
 * Verifies erase with len == 0 is a no-op returning the size, including
 * at idx == size (an empty range at the very end).
 */
TEST_F(TestString, EraseZeroLenIsNoOpReturningSize) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "abc"), 3u);
  EXPECT_EQ(string_erase(s, 1, 0), 3u);
  EXPECT_EQ(string_erase(s, 3, 0), 3u);
  EXPECT_EQ(snapshot(s), std::string("abc"));
  delete_string(&s);
}

/**
 * Verifies erase accepts a range ending exactly at the end of the
 * string (idx + len == size).
 */
TEST_F(TestString, EraseExactTailBoundaryAccepted) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "hello"), 5u);
  EXPECT_EQ(string_erase(s, 3, 2), 3u);
  EXPECT_EQ(snapshot(s), std::string("hel"));
  delete_string(&s);
}

/**
 * Verifies erase rejects ranges running past the end: idx == size with
 * len > 0, a range crossing the end, and idx > size all return
 * (size_t)-1 and leave the string unchanged.
 */
TEST_F(TestString, EraseRightBoundaryRejectedUnchanged) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_append_cstr(s, "hello"), 5u);
  const std::string before = snapshot(s);
  EXPECT_EQ(string_erase(s, 5, 1), (size_t)-1); // idx == size, len > 0
  EXPECT_EQ(string_erase(s, 3, 3), (size_t)-1); // crosses the end
  EXPECT_EQ(string_erase(s, 6, 0), (size_t)-1); // idx > size
  EXPECT_EQ(string_get_size(s), 5u);
  EXPECT_EQ(snapshot(s), before);
  delete_string(&s);
}

// ---------------------------------------------------------------------------
// push / pop
// ---------------------------------------------------------------------------

/**
 * Verifies push appends a single byte at the tail and returns the new
 * size.
 */
TEST_F(TestString, PushAppendsByteAndReturnsNewSize) {
  string_t *s = create_string(_allocator);
  EXPECT_EQ(string_push(s, 'a'), 1u);
  EXPECT_EQ(string_push(s, 'b'), 2u);
  EXPECT_EQ(snapshot(s), std::string("ab"));
  EXPECT_EQ(string_get_data(s)[2], '\0');
  delete_string(&s);
}

/**
 * Verifies pop removes the last byte and returns the new size, and
 * popping an empty string returns (size_t)-1.
 */
TEST_F(TestString, PopRemovesLastByteAndRejectsEmpty) {
  string_t *s = create_string(_allocator);
  ASSERT_EQ(string_push(s, 'a'), 1u);
  ASSERT_EQ(string_push(s, 'b'), 2u);
  EXPECT_EQ(string_pop(s), 1u);
  EXPECT_EQ(snapshot(s), std::string("a"));
  EXPECT_EQ(string_pop(s), 0u);
  EXPECT_EQ(string_get_size(s), 0u);
  EXPECT_STREQ(string_get_data(s), "");
  EXPECT_EQ(string_pop(s), (size_t)-1);
  delete_string(&s);
}

// ---------------------------------------------------------------------------
// OOM: the allocations inside string.c (string struct / data buffer in
// create_string, the grown buffer in reserve, and the alias temporary in
// insert) all route through allocator_alloc and panic("out of memory")
// on failure. The counting allocator returns NULL starting at the Nth
// call; the throwing hook intercepts the panic so the test can assert
// the failure point. Allocation call 1 is the allocator struct itself
// (create_allocator), so the string-related calls start at 2.
// ---------------------------------------------------------------------------
class TestStringOom : public ::testing::Test {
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
size_t TestStringOom::_alloc_calls = 0;
size_t TestStringOom::_fail_from = 0;

using clux_test::PanicSignal;
using clux_test::panic_capture_throw;

/**
 * Verifies the string-struct allocation failing (call 2, after the
 * allocator struct itself) panics with "out of memory".
 */
TEST_F(TestStringOom, CreateStringPanicsWhenStructAllocFails) {
  allocator_t *allocator = create_allocator(counting_alloc, counting_free);
  _fail_from = 2;
  std::string msg;
  panic_set_hook(panic_capture_throw);
  try {
    create_string(allocator);
  } catch (const PanicSignal &p) {
    msg = p.msg;
  }
  panic_set_hook(nullptr);
  delete_allocator(&allocator);
  EXPECT_EQ(msg, "out of memory") << "struct alloc failure must panic";
  EXPECT_EQ(_alloc_calls, 2u);
}

/**
 * Verifies the initial data-buffer allocation failing (call 3) panics
 * with "out of memory".
 */
TEST_F(TestStringOom, CreateStringPanicsWhenBufferAllocFails) {
  allocator_t *allocator = create_allocator(counting_alloc, counting_free);
  _fail_from = 3;
  std::string msg;
  // The panic-on-OOM path intentionally never reclaims the semi-finished
  // string struct (create_string never returned it to the caller), so
  // exclude only this scope's allocations from LSan tracking; everything
  // else in the process stays fully leak-checked.
  clux_test::LsanDisabledScope lsan_scope;
  panic_set_hook(panic_capture_throw);
  try {
    create_string(allocator);
  } catch (const PanicSignal &p) {
    msg = p.msg;
  }
  panic_set_hook(nullptr);
  delete_allocator(&allocator);
  EXPECT_EQ(msg, "out of memory") << "buffer alloc failure must panic";
  EXPECT_EQ(_alloc_calls, 3u);
}

/**
 * Verifies the grown-buffer allocation inside reserve failing (call 4,
 * after create_string's two allocations) panics with "out of memory";
 * the panic fires inside allocator_alloc before any state is mutated,
 * so the string is still deletable afterwards.
 */
TEST_F(TestStringOom, ReservePanicsWhenGrowthAllocFails) {
  allocator_t *allocator = create_allocator(counting_alloc, counting_free);
  string_t *s = create_string(allocator); // calls 2, 3
  _fail_from = 4;
  std::string msg;
  panic_set_hook(panic_capture_throw);
  try {
    string_reserve(s, 64);
  } catch (const PanicSignal &p) {
    msg = p.msg;
  }
  panic_set_hook(nullptr);
  EXPECT_EQ(msg, "out of memory") << "reserve growth alloc must panic";
  EXPECT_EQ(_alloc_calls, 4u);
  delete_string(&s); // The buffer was never replaced, so this is safe.
  delete_allocator(&allocator);
}

/**
 * Verifies the doubling-overflow guard in append's geometric growth: a
 * length that passes the early overflow reject but needs more than
 * SIZE_MAX/2 bytes makes the doubling loop bail out to the exact
 * `needed` capacity, and the subsequent reserve allocation (SIZE_MAX-ish)
 * fails and panics with "out of memory". Nothing was mutated before the
 * panic, so the string is still deletable afterwards.
 */
TEST_F(TestStringOom, AppendPanicsWhenGrowthWouldOverflowDoubling) {
  allocator_t *allocator = create_allocator(counting_alloc, counting_free);
  string_t *s = create_string(allocator);
  std::string msg;
  panic_set_hook(panic_capture_throw);
  try {
    // len < (size_t)-1 - size passes the early reject; needed == SIZE_MAX
    // drives the doubling loop past the SIZE_MAX/2 guard.
    string_append(s, "x", (size_t)-1 - 1);
  } catch (const PanicSignal &p) {
    msg = p.msg;
  }
  panic_set_hook(nullptr);
  EXPECT_EQ(msg, "out of memory")
      << "the doubling-overflow guard must fall through to a failing "
         "reserve that panics";
  delete_string(&s); // The append aborted before any mutation.
  delete_allocator(&allocator);
}

/**
 * Verifies the alias temporary allocation inside insert failing (call 5,
 * after create_string and the append-driven reserve growth) panics with
 * "out of memory"; nothing was mutated yet, so the string is still
 * deletable afterwards.
 */
TEST_F(TestStringOom, InsertPanicsWhenAliasTempAllocFails) {
  allocator_t *allocator = create_allocator(counting_alloc, counting_free);
  string_t *s = create_string(allocator);                            // 2, 3
  ASSERT_EQ(string_append_cstr(s, "hello world"), 11u); // 4 (growth)
  _fail_from = 5;
  std::string msg;
  panic_set_hook(panic_capture_throw);
  try {
    string_insert(s, 5, string_get_data(s) + 6, 5);
  } catch (const PanicSignal &p) {
    msg = p.msg;
  }
  panic_set_hook(nullptr);
  EXPECT_EQ(msg, "out of memory") << "alias temp alloc must panic";
  EXPECT_EQ(_alloc_calls, 5u);
  delete_string(&s); // The insert aborted before any mutation.
  delete_allocator(&allocator);
}

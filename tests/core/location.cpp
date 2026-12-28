// Description: Unit tests for the core location module
//              (location_get / location_is — extraction and byte-level
//              comparison over the half-open byte range [begin, end)).
// Create: 2026-12-26
#include "core/allocator.h"
#include "core/location.h"
#include "core/panic.h"
#include "core/panic_test_util.h"
#include <cstring>
#include <gtest/gtest.h>
#include <string>

// location is a lightweight value type borrowing a NUL-terminated
// buffer; the tests build range endpoints directly from string literals.
// The allocator gets a counting hook pair, used to verify:
//   - the exact allocation size requested by location_get (len + 1);
//   - zero live allocations at the end of every case (the TearDown
//     performs a uniform leak check).
//
// Contract under test (mirrors the Doxygen comments in
// include/core/location.h):
//   - location_get copies by bytes: no UTF-8 validation, no re-encoding,
//     illegal bytes pass through verbatim; an empty range yields "";
//     precondition begin.offset <= end.offset; OOM goes through panic.
//   - location_is compares at byte level: equivalent to
//     strcmp(location_get(...)) == 0 but with zero allocations; an
//     empty range matches only ""; no UTF-8 awareness.
using clux_test::PanicSignal;
using clux_test::panic_capture_throw;

class TestLocation : public ::testing::Test {
protected:
  static size_t _alloc_count;
  static size_t _last_alloc_size;
  static bool _fail_next_alloc;

  void SetUp() override {
    _alloc_count = 0;
    _last_alloc_size = 0;
    _fail_next_alloc = false;
  }

  void TearDown() override {
    EXPECT_EQ(_alloc_count, 0u)
        << "every case must release all allocations before finishing";
  }

public:
  static void *alloc(size_t size) {
    if (_fail_next_alloc) {
      return nullptr;
    }
    TestLocation::_alloc_count++;
    TestLocation::_last_alloc_size = size;
    return ::operator new(size);
  }
  static void free(void *ptr) {
    if (ptr) {
      TestLocation::_alloc_count--;
    }
    ::operator delete(ptr);
  }

  // Builds a half-open range [begin_idx, end_idx) borrowing src, with
  // endpoints carrying the filename and 1-based line/column.
  static location_t make_range(const char *src, size_t begin_idx,
                               size_t end_idx, const char *filename,
                               uint32_t line, uint32_t column) {
    location_t loc;
    loc.filename = filename;
    loc.begin.offset = src + begin_idx;
    loc.begin.line = line;
    loc.begin.column = column;
    loc.end.offset = src + end_idx;
    loc.end.line = line;
    loc.end.column = column;
    return loc;
  }

  static allocator_t *make_allocator() {
    return create_allocator(TestLocation::alloc, TestLocation::free);
  }
};
size_t TestLocation::_alloc_count = 0;
size_t TestLocation::_last_alloc_size = 0;
bool TestLocation::_fail_next_alloc = false;

/**
 * Verifies location_get over the sub-range "x" of the ASCII source
 * "let x = 1;": returns an "x" copy independent of the source buffer,
 * and allocator_free nulls the caller's pointer.
 */
TEST_F(TestLocation, GetAsciiRangeReturnsCopiedText) {
  const char *src = "let x = 1;";
  location_t loc = make_range(src, 4, 5, "demo.clux", 1, 5);
  allocator_t *allocator = make_allocator();
  char *text = location_get(&loc, allocator);
  ASSERT_NE(text, nullptr);
  EXPECT_STREQ(text, "x") << "range [4,5) of \"let x = 1;\" is exactly \"x\"";
  EXPECT_NE(static_cast<const void *>(text), static_cast<const void *>(src))
      << "result must be a fresh buffer, not a view into the source";
  allocator_free(allocator, reinterpret_cast<void **>(&text));
  EXPECT_EQ(text, nullptr) << "allocator_free must null the caller pointer";
  delete_allocator(&allocator);
}

/**
 * Verifies location_get over a degenerate empty range (begin == end):
 * returns "" and the allocation request is exactly 1 byte (the NUL
 * terminator only).
 */
TEST_F(TestLocation, GetEmptyRangeReturnsEmptyString) {
  const char *src = "abc";
  location_t loc = make_range(src, 1, 1, "demo.clux", 1, 2);
  allocator_t *allocator = make_allocator();
  char *text = location_get(&loc, allocator);
  ASSERT_NE(text, nullptr);
  EXPECT_STREQ(text, "") << "a degenerate empty range must yield \"\"";
  EXPECT_EQ(TestLocation::_last_alloc_size, 1u)
      << "empty range allocates exactly 1 byte for the NUL terminator";
  allocator_free(allocator, reinterpret_cast<void **>(&text));
  delete_allocator(&allocator);
}

/**
 * Verifies location_get over a range spanning "中b" in "a中b" (starting
 * at the first byte of a multi-byte char and crossing into an ASCII
 * char): all 4 bytes are copied verbatim (no UTF-8 re-encoding or
 * validation) and the result is NUL-terminated.
 */
TEST_F(TestLocation, GetMultibyteRangeCopiesBytesVerbatim) {
  const std::string src = std::string("a") + "\xE4\xB8\xAD" + "b"; // a 中 b
  location_t loc =
      make_range(src.c_str(), 1, 5, "demo.clux", 1, 2); // 中(3B) + 'b'
  allocator_t *allocator = make_allocator();
  char *text = location_get(&loc, allocator);
  ASSERT_NE(text, nullptr);
  const std::string got(text);
  EXPECT_EQ(got, std::string("\xE4\xB8\xAD") + "b")
      << "multi-byte range is copied by byte with no re-encoding";
  EXPECT_EQ(got.size(), 4u);
  EXPECT_EQ(text[4], '\0') << "result must be NUL-terminated";
  allocator_free(allocator, reinterpret_cast<void **>(&text));
  delete_allocator(&allocator);
}

/**
 * Verifies location_get over a range containing the illegal UTF-8 bytes
 * 0xFF 0xFE: the illegal bytes are copied verbatim into the result —
 * neither validated nor dropped — and the result is still correctly
 * NUL-terminated.
 */
TEST_F(TestLocation, GetIllegalUtf8RangeCopiedVerbatim) {
  const std::string src = std::string("x") + "\xFF\xFE" + "y";
  location_t loc =
      make_range(src.c_str(), 1, 3, "demo.clux", 1, 2); // 0xFF 0xFE
  allocator_t *allocator = make_allocator();
  char *text = location_get(&loc, allocator);
  ASSERT_NE(text, nullptr);
  EXPECT_EQ(text[0], '\xFF') << "illegal bytes are copied verbatim";
  EXPECT_EQ(text[1], '\xFE') << "illegal bytes are copied verbatim";
  EXPECT_EQ(text[2], '\0') << "result must be NUL-terminated after 2 bytes";
  EXPECT_EQ(std::strlen(text), 2u);
  allocator_free(allocator, reinterpret_cast<void **>(&text));
  delete_allocator(&allocator);
}

/**
 * Verifies location_get over a 5-byte ASCII range: the underlying
 * allocation request is exactly 6 (range length + 1 byte for the NUL
 * terminator).
 */
TEST_F(TestLocation, GetRequestsExactLengthPlusOne) {
  const char *src = "hello world";
  location_t loc = make_range(src, 0, 5, "demo.clux", 1, 1);
  allocator_t *allocator = make_allocator();
  char *text = location_get(&loc, allocator);
  ASSERT_NE(text, nullptr);
  EXPECT_EQ(TestLocation::_last_alloc_size, 5u + 1u)
      << "allocation must be exactly range length plus one for NUL";
  EXPECT_STREQ(text, "hello");
  allocator_free(allocator, reinterpret_cast<void **>(&text));
  delete_allocator(&allocator);
}

/**
 * Verifies location_get when the underlying alloc hook returns NULL
 * (OOM): panics with "out of memory", propagated by the allocator_alloc
 * contract.
 */
TEST_F(TestLocation, GetOutOfMemoryPanics) {
  const char *src = "abc";
  location_t loc = make_range(src, 0, 3, "demo.clux", 1, 1);
  // Build the allocator while the alloc hook still works, then enable
  // the failure switch: otherwise create_allocator's own struct
  // allocation would panic first and never reach the try block.
  allocator_t *allocator =
      create_allocator(TestLocation::alloc, TestLocation::free);
  TestLocation::_fail_next_alloc = true;
  std::string msg;
  panic_set_hook(panic_capture_throw);
  try {
    location_get(&loc, allocator);
  } catch (const PanicSignal &p) {
    msg = p.msg;
  }
  panic_set_hook(nullptr);
  TestLocation::_fail_next_alloc = false;
  EXPECT_EQ(msg, "out of memory")
      << "a failed underlying allocation must panic via the allocator";
  delete_allocator(&allocator);
}

/**
 * Verifies the location_t contract fields before and after
 * location_get: the filename pointer and both endpoint line/column
 * fields keep their original values (get only reads the borrowed range).
 */
TEST_F(TestLocation, GetLeavesLocationFieldsUnchanged) {
  const char *src = "abc";
  const char *filename = "contract.clux";
  location_t loc = make_range(src, 1, 3, filename, 7, 4);
  allocator_t *allocator = make_allocator();
  char *text = location_get(&loc, allocator);
  ASSERT_NE(text, nullptr);
  EXPECT_STREQ(text, "bc");
  EXPECT_EQ(loc.filename, filename) << "borrowed filename is carried through";
  EXPECT_EQ(loc.begin.line, 7u);
  EXPECT_EQ(loc.begin.column, 4u);
  EXPECT_EQ(loc.end.line, 7u);
  EXPECT_EQ(loc.end.column, 4u);
  allocator_free(allocator, reinterpret_cast<void **>(&text));
  delete_allocator(&allocator);
}

/**
 * Verifies location_is comparing the range "if" of the source "x if y"
 * against the string "if": returns true (exact byte-level match with
 * zero allocations).
 */
TEST_F(TestLocation, IsExactMatchReturnsTrue) {
  const char *src = "x if y";
  location_t loc = make_range(src, 2, 4, "demo.clux", 1, 3);
  EXPECT_TRUE(location_is(&loc, "if"));
  EXPECT_EQ(TestLocation::_alloc_count, 0u)
      << "location_is is the zero-allocation path";
}

/**
 * Verifies location_is comparing the range "ab" against "ax", which
 * differs on the first byte: returns false (the loop exits at the first
 * mismatch).
 */
TEST_F(TestLocation, IsMismatchInsideRangeReturnsFalse) {
  const char *src = "ab";
  location_t loc = make_range(src, 0, 2, "demo.clux", 1, 1);
  EXPECT_FALSE(location_is(&loc, "ax"));
}

/**
 * Verifies location_is comparing the range "ab" against the longer
 * string "abc": returns false (the range is exhausted while str still
 * has bytes left).
 */
TEST_F(TestLocation, IsStrLongerThanRangeReturnsFalse) {
  const char *src = "ab";
  location_t loc = make_range(src, 0, 2, "demo.clux", 1, 1);
  EXPECT_FALSE(location_is(&loc, "abc"));
}

/**
 * Verifies location_is comparing the range "abc" against the shorter
 * string "ab": returns false (the third range byte 'c' is compared
 * against the string's terminating NUL).
 */
TEST_F(TestLocation, IsStrShorterThanRangeReturnsFalse) {
  const char *src = "abc";
  location_t loc = make_range(src, 0, 3, "demo.clux", 1, 1);
  EXPECT_FALSE(location_is(&loc, "ab"));
}

/**
 * Verifies location_is for an empty range (begin == end) against "" and
 * "a": only "" matches; any non-empty string fails.
 */
TEST_F(TestLocation, IsEmptyRangeMatchesOnlyEmptyString) {
  const char *src = "abc";
  location_t loc = make_range(src, 1, 1, "demo.clux", 1, 2);
  EXPECT_TRUE(location_is(&loc, ""))
      << "an empty range matches the empty string";
  EXPECT_FALSE(location_is(&loc, "a"))
      << "an empty range matches nothing but the empty string";
}

/**
 * Verifies location_is for the 3-byte range of 「中」 (U+4E2D) against
 * an equivalent UTF-8 literal and one differing in the trailing byte:
 * byte-level equality returns true; a different trailing byte returns
 * false (no UTF-8 semantic awareness).
 */
TEST_F(TestLocation, IsMultibyteRangeMatchesUtf8Literal) {
  const std::string src = "\xE4\xB8\xAD" "b"; // 中 b
  location_t loc = make_range(src.c_str(), 0, 3, "demo.clux", 1, 1);
  EXPECT_TRUE(location_is(&loc, "\xE4\xB8\xAD"))
      << "byte-level equality must hold for multi-byte ranges";
  location_t loc_tail = make_range(src.c_str(), 0, 3, "demo.clux", 1, 1);
  EXPECT_FALSE(location_is(&loc_tail, "\xE4\xB8\xAE"))
      << "a differing trailing byte must fail the byte comparison";
}

/**
 * Verifies location_point copies the given position into both endpoints
 * field by field: begin and end carry the same offset pointer, line and
 * column as *pos, and the filename pointer is borrowed as-is.
 */
TEST_F(TestLocation, PointCopiesPositionIntoBothEndpoints) {
  const char *src = "abc";
  const char *filename = "point.clux";
  position_t pos;
  pos.offset = src + 1; // points at 'b'
  pos.column = 5;
  pos.line = 3;
  location_t loc = location_point(filename, &pos);
  EXPECT_EQ(loc.filename, filename)
      << "filename must be the very same borrowed pointer";
  EXPECT_EQ(loc.begin.offset, src + 1);
  EXPECT_EQ(loc.begin.column, 5u);
  EXPECT_EQ(loc.begin.line, 3u);
  EXPECT_EQ(loc.end.offset, src + 1)
      << "a point has end == begin";
  EXPECT_EQ(loc.end.column, 5u);
  EXPECT_EQ(loc.end.line, 3u);
}

/**
 * Verifies location_point accepts a NULL filename (synthesized input):
 * the result keeps the NULL pointer while both endpoints still copy
 * the position value.
 */
TEST_F(TestLocation, PointKeepsNullFilename) {
  const char *src = "x";
  position_t pos;
  pos.offset = src;
  pos.column = 1;
  pos.line = 1;
  location_t loc = location_point(nullptr, &pos);
  EXPECT_EQ(loc.filename, nullptr)
      << "a NULL filename must be preserved verbatim";
  EXPECT_EQ(loc.begin.offset, src);
  EXPECT_EQ(loc.end.offset, src);
}

/**
 * Verifies the "grow a span from a point" usage: advancing only end via
 * position_next leaves begin untouched, so the location degrades from a
 * point into a one-code-point span without affecting start fields.
 */
TEST_F(TestLocation, PointSpanGrowsFromEndOnly) {
  const char *src = "ab";
  position_t pos;
  pos.offset = src; // points at 'a'
  pos.column = 1;
  pos.line = 1;
  location_t loc = location_point("grow.clux", &pos);
  position_next(&loc.end); // consume 'a': end moves past it
  EXPECT_EQ(loc.end.offset, src + 1)
      << "end advanced past the first code point";
  EXPECT_EQ(loc.end.column, 2u) << "consuming 'a' bumps the column";
  EXPECT_EQ(loc.end.line, 1u);
  EXPECT_EQ(loc.begin.offset, src) << "begin must stay at the point";
  EXPECT_EQ(loc.begin.column, 1u);
  EXPECT_EQ(loc.begin.line, 1u);
}

/**
 * Verifies a point location downstream: location_get over the zero-width
 * range returns "" with a 1-byte allocation (NUL only), and location_is
 * matches the empty string but nothing non-empty.
 */
TEST_F(TestLocation, PointBehavesAsEmptyRangeDownstream) {
  const char *src = "abc";
  position_t pos;
  pos.offset = src + 1;
  pos.column = 2;
  pos.line = 1;
  location_t loc = location_point("down.clux", &pos);
  allocator_t *allocator = make_allocator();
  char *text = location_get(&loc, allocator);
  ASSERT_NE(text, nullptr);
  EXPECT_STREQ(text, "") << "a zero-width range extracts the empty string";
  EXPECT_EQ(TestLocation::_last_alloc_size, 1u)
      << "only the NUL terminator is allocated";
  allocator_free(allocator, reinterpret_cast<void **>(&text));
  delete_allocator(&allocator);
  EXPECT_TRUE(location_is(&loc, ""))
      << "a point matches the empty string";
  EXPECT_FALSE(location_is(&loc, "a"))
      << "a point matches nothing non-empty";
}

/**
 * Verifies location_point is field-by-field equivalent to the historical
 * hand-written zero-span construction {filename, *pos, *pos} the lexer
 * used before the API existed, pinning the equivalence against future
 * field evolution.
 */
TEST_F(TestLocation, PointMatchesHandWrittenZeroSpanConstruction) {
  const char *src = "zz";
  const char *filename = "equiv.clux";
  position_t pos;
  pos.offset = src;
  pos.column = 4;
  pos.line = 9;
  location_t from_api = location_point(filename, &pos);
  location_t hand_written;
  hand_written.filename = filename;
  hand_written.begin = pos;
  hand_written.end = pos;
  EXPECT_EQ(from_api.filename, hand_written.filename);
  EXPECT_EQ(from_api.begin.offset, hand_written.begin.offset);
  EXPECT_EQ(from_api.begin.column, hand_written.begin.column);
  EXPECT_EQ(from_api.begin.line, hand_written.begin.line);
  EXPECT_EQ(from_api.end.offset, hand_written.end.offset);
  EXPECT_EQ(from_api.end.column, hand_written.end.column);
  EXPECT_EQ(from_api.end.line, hand_written.end.line);
}

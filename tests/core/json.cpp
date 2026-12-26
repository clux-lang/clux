// Description: Unit tests for the core json module (streaming JSON
//              writer: create/delete/release, container begin/end with
//              automatic commas and two-space indentation, key handling,
//              string escaping, scalar values, span/text location fields,
//              and the nesting depth panic).
// Create: 2026-12-26
#include "core/allocator.h"
#include "core/json.h"
#include "core/location.h"
#include "core/panic.h"
#include "core/panic_test_util.h"
#include "core/string.h"

#include <cstdlib>
#include <cstring>
#include <gtest/gtest.h>
#include <string>

// Contract under test (include/core/json.h Doxygen):
//   - create_json_writer: empty output buffer; optional borrowed
//     `source` backs location offsets and text slices.
//   - delete_json_writer: idempotent, NULL-safe; frees the output
//     string unless json_writer_release() handed it out.
//   - json_writer_release: hands ownership of the output string_t to
//     the caller; the writer is still deleted separately.
//   - begin/end object/array: every begin matched by one end at the
//     same level; commas, newline + two-space indentation automatic;
//     empty containers render as {} / []; end at top level silently
//     ignored; nesting deeper than 256 levels panics.
//   - json_writer_key: valid only inside an object; ignored at top
//     level and inside arrays; a key must be followed by one value.
//   - json_writer_string: NULL maps to null; escapes ", \, \b, \f,
//     \n, \r, \t and \u00xx for bytes below 0x20; other bytes verbatim.
//   - json_writer_number: non-negative integer (%zu formatting).
//   - json_writer_field_span: key "span" + {file, begin, end} with
//     position offsets as byte distances into `source` (0 when source
//     absent or the offset pointer lies before the source); loc NULL
//     renders null; filename NULL renders null inside.
//   - json_writer_field_text: key "text" + raw byte-exact source slice
//     (escaped); null when no source, loc NULL, an offset NULL, or an
//     inverted range.
namespace {

// Heap allocation hooks for the fixture allocator.
void *heap_alloc(size_t size) { return std::malloc(size); }
void heap_free(void *ptr) { std::free(ptr); }

// Takes ownership of the writer output and snapshots it as std::string
// (deep copy, survives the delete_string below).
std::string take(json_writer_t *writer) {
  string_t *out = json_writer_release(writer);
  std::string result(string_get_data(out), string_get_size(out));
  delete_string(&out);
  return result;
}

// Deep-copies the payload so comparisons survive later mutations and
// embedded NUL bytes (string_get_data only borrows the buffer).
std::string snapshot(string_t *s) {
  return std::string(string_get_data(s), string_get_size(s));
}

} // namespace

class TestJson : public ::testing::Test {
protected:
  allocator_t *_allocator = nullptr;

  void SetUp() override { _allocator = create_allocator(heap_alloc, heap_free); }
  void TearDown() override { delete_allocator(&_allocator); }
};

// ---------------------------------------------------------------------------
// create / delete / release
// ---------------------------------------------------------------------------

/**
 * Verifies a freshly created writer accumulates nothing: releasing it
 * yields an empty string (size 0, empty content).
 */
TEST_F(TestJson, ReleaseOnFreshWriterYieldsEmptyString) {
  json_writer_t *writer = create_json_writer(_allocator, nullptr);
  const std::string out = take(writer);
  delete_json_writer(&writer);
  EXPECT_EQ(out, "");
}

/**
 * Verifies delete_json_writer is idempotent (double delete) and
 * NULL-safe (NULL pointer-to-pointer and pointer to NULL).
 */
TEST_F(TestJson, DeleteIsIdempotentAndNullSafe) {
  json_writer_t *writer = create_json_writer(_allocator, nullptr);
  delete_json_writer(&writer);
  EXPECT_EQ(writer, nullptr);
  // Second delete on the same (now NULL) handle must be a no-op.
  delete_json_writer(&writer);
  delete_json_writer(nullptr);
}

/**
 * Verifies the string handed out by json_writer_release stays owned by
 * the caller: it remains readable and usable after the writer itself
 * is deleted, and is released by delete_string.
 */
TEST_F(TestJson, ReleaseThenDeleteLeavesOwnedStringUsable) {
  json_writer_t *writer = create_json_writer(_allocator, nullptr);
  json_writer_number(writer, 7);
  string_t *out = json_writer_release(writer);
  delete_json_writer(&writer);
  // The buffer must survive the writer deletion and stay valid.
  EXPECT_EQ(snapshot(out), "7");
  EXPECT_EQ(string_append_cstr(out, "!"), 2u);
  EXPECT_EQ(snapshot(out), "7!");
  delete_string(&out);
}

// ---------------------------------------------------------------------------
// top-level scalars
// ---------------------------------------------------------------------------

/**
 * Verifies a top-level number renders as bare digits with no
 * separator (before_value at depth 0 emits nothing).
 */
TEST_F(TestJson, ScalarTopLevelNumberRendersDigits) {
  json_writer_t *writer = create_json_writer(_allocator, nullptr);
  json_writer_number(writer, 42);
  const std::string out = take(writer);
  delete_json_writer(&writer);
  EXPECT_EQ(out, "42");
}

/**
 * Verifies a top-level string renders quoted.
 */
TEST_F(TestJson, ScalarTopLevelStringIsQuoted) {
  json_writer_t *writer = create_json_writer(_allocator, nullptr);
  json_writer_string(writer, "hi");
  const std::string out = take(writer);
  delete_json_writer(&writer);
  EXPECT_EQ(out, "\"hi\"");
}

/**
 * Verifies a top-level json_writer_null renders the literal null.
 */
TEST_F(TestJson, ScalarTopLevelNullRendersNull) {
  json_writer_t *writer = create_json_writer(_allocator, nullptr);
  json_writer_null(writer);
  const std::string out = take(writer);
  delete_json_writer(&writer);
  EXPECT_EQ(out, "null");
}

// ---------------------------------------------------------------------------
// containers: commas, indentation, empty forms, nesting
// ---------------------------------------------------------------------------

/**
 * Verifies an object with mixed string/number fields renders the exact
 * documented layout: newline + two-space indent per level, ": "
 * separator after keys, comma between members, closing brace on its
 * own line at the parent indent.
 */
TEST_F(TestJson, ObjectWithFieldsRendersExactLayout) {
  json_writer_t *writer = create_json_writer(_allocator, nullptr);
  json_writer_begin_object(writer);
  json_writer_field_string(writer, "kind", "literal");
  json_writer_field_number(writer, "line", 3);
  json_writer_end_object(writer);
  const std::string out = take(writer);
  delete_json_writer(&writer);
  EXPECT_EQ(out, "{\n  \"kind\": \"literal\",\n  \"line\": 3\n}");
}

/**
 * Verifies an array of scalars renders the exact documented layout:
 * one element per line, comma-separated, newline + indent before each
 * element, closing bracket at the parent indent.
 */
TEST_F(TestJson, ArrayWithElementsRendersExactLayout) {
  json_writer_t *writer = create_json_writer(_allocator, nullptr);
  json_writer_begin_array(writer);
  json_writer_number(writer, 1);
  json_writer_number(writer, 2);
  json_writer_number(writer, 3);
  json_writer_end_array(writer);
  const std::string out = take(writer);
  delete_json_writer(&writer);
  EXPECT_EQ(out, "[\n  1,\n  2,\n  3\n]");
}

/**
 * Verifies an object closed while still on its first member renders as
 * "{}" — no inner newline or indentation is emitted (pop_container
 * skips the closing newline for empty containers).
 */
TEST_F(TestJson, EmptyObjectRendersAsBraces) {
  json_writer_t *writer = create_json_writer(_allocator, nullptr);
  json_writer_begin_object(writer);
  json_writer_end_object(writer);
  const std::string out = take(writer);
  delete_json_writer(&writer);
  EXPECT_EQ(out, "{}");
}

/**
 * Verifies an array closed with no elements renders as "[]" (same
 * empty-container rule as objects).
 */
TEST_F(TestJson, EmptyArrayRendersAsBrackets) {
  json_writer_t *writer = create_json_writer(_allocator, nullptr);
  json_writer_begin_array(writer);
  json_writer_end_array(writer);
  const std::string out = take(writer);
  delete_json_writer(&writer);
  EXPECT_EQ(out, "[]");
}

/**
 * Verifies nested containers and sibling members compose exactly:
 * objects inside arrays, arrays inside objects, an empty object
 * sibling, and correct comma behavior for first vs later members at
 * every level.
 */
TEST_F(TestJson, NestedAndSiblingContainersExactLayout) {
  json_writer_t *writer = create_json_writer(_allocator, nullptr);
  json_writer_begin_object(writer);
  json_writer_key(writer, "a");
  json_writer_begin_array(writer);
  json_writer_number(writer, 1);
  json_writer_begin_object(writer);
  json_writer_field_string(writer, "b", nullptr);
  json_writer_end_object(writer);
  json_writer_end_array(writer);
  json_writer_key(writer, "c");
  json_writer_begin_object(writer);
  json_writer_end_object(writer);
  json_writer_end_object(writer);
  const std::string out = take(writer);
  delete_json_writer(&writer);
  EXPECT_EQ(out,
            "{\n"
            "  \"a\": [\n"
            "    1,\n"
            "    {\n"
            "      \"b\": null\n"
            "    }\n"
            "  ],\n"
            "  \"c\": {}\n"
            "}");
}

/**
 * Verifies end_object/end_array calls with no open container are
 * silently ignored at top level and emit nothing.
 */
TEST_F(TestJson, EndWithoutBeginIsSilentlyIgnored) {
  json_writer_t *writer = create_json_writer(_allocator, nullptr);
  json_writer_end_object(writer);
  json_writer_end_array(writer);
  const std::string out = take(writer);
  delete_json_writer(&writer);
  EXPECT_EQ(out, "");
}

// ---------------------------------------------------------------------------
// key misuse
// ---------------------------------------------------------------------------

/**
 * Verifies a key written at top level is ignored entirely: the
 * following value renders bare without a "key: " prefix or comma.
 */
TEST_F(TestJson, KeyAtTopLevelIsIgnored) {
  json_writer_t *writer = create_json_writer(_allocator, nullptr);
  json_writer_key(writer, "ignored");
  json_writer_number(writer, 5);
  const std::string out = take(writer);
  delete_json_writer(&writer);
  EXPECT_EQ(out, "5");
}

/**
 * Verifies a key written inside an array is ignored: the array keeps
 * its normal element layout (newlines, commas, indentation) and the
 * key text never leaks into the output.
 */
TEST_F(TestJson, KeyInsideArrayIsIgnored) {
  json_writer_t *writer = create_json_writer(_allocator, nullptr);
  json_writer_begin_array(writer);
  json_writer_number(writer, 1);
  json_writer_key(writer, "ignored");
  json_writer_number(writer, 2);
  json_writer_end_array(writer);
  const std::string out = take(writer);
  delete_json_writer(&writer);
  EXPECT_EQ(out, "[\n  1,\n  2\n]");
}

// ---------------------------------------------------------------------------
// string escaping
// ---------------------------------------------------------------------------

/**
 * Verifies all short escapes are emitted for the corresponding control
 * bytes: quote, backslash, backspace, form feed, newline, carriage
 * return and tab.
 */
TEST_F(TestJson, StringEscapesShortSequences) {
  json_writer_t *writer = create_json_writer(_allocator, nullptr);
  json_writer_string(writer, "a\"b\\c\bd\fe\nf\rg\th");
  const std::string out = take(writer);
  delete_json_writer(&writer);
  EXPECT_EQ(out, "\"a\\\"b\\\\c\\bd\\fe\\nf\\rg\\th\"");
}

/**
 * Verifies bytes below 0x20 without a short escape render as \u00xx
 * with four lowercase hex digits.
 */
TEST_F(TestJson, StringEscapesControlCharsAsUnicode) {
  json_writer_t *writer = create_json_writer(_allocator, nullptr);
  json_writer_string(writer, "\x01\x1f");
  const std::string out = take(writer);
  delete_json_writer(&writer);
  EXPECT_EQ(out, "\"\\u0001\\u001f\"");
}

/**
 * Verifies bytes at or above 0x20 pass through verbatim: DEL (0x7f)
 * and multi-byte UTF-8 sequences are not escaped or re-encoded.
 */
TEST_F(TestJson, StringKeepsVerbatimBytesAtOrAbove0x20) {
  json_writer_t *writer = create_json_writer(_allocator, nullptr);
  json_writer_string(writer, "d\x7f"
                             "\xC3\xA9");
  const std::string out = take(writer);
  delete_json_writer(&writer);
  EXPECT_EQ(out, std::string("\"d\x7f"
                             "\xC3\xA9\""));
}

/**
 * Verifies json_writer_string(NULL) renders the JSON literal null.
 */
TEST_F(TestJson, StringNullRendersNull) {
  json_writer_t *writer = create_json_writer(_allocator, nullptr);
  json_writer_string(writer, nullptr);
  const std::string out = take(writer);
  delete_json_writer(&writer);
  EXPECT_EQ(out, "null");
}

/**
 * Verifies field_string with a NULL value renders null for that member
 * (the key is still written).
 */
TEST_F(TestJson, FieldStringWithNullValueRendersNull) {
  json_writer_t *writer = create_json_writer(_allocator, nullptr);
  json_writer_begin_object(writer);
  json_writer_field_string(writer, "missing", nullptr);
  json_writer_end_object(writer);
  const std::string out = take(writer);
  delete_json_writer(&writer);
  EXPECT_EQ(out, "{\n  \"missing\": null\n}");
}

// ---------------------------------------------------------------------------
// numbers
// ---------------------------------------------------------------------------

/**
 * Verifies field_number renders zero and the largest size_t value
 * without truncation (%zu wide formatting).
 */
TEST_F(TestJson, FieldNumberRendersZeroAndMaxValue) {
  json_writer_t *writer = create_json_writer(_allocator, nullptr);
  json_writer_begin_object(writer);
  json_writer_field_number(writer, "zero", 0);
  json_writer_field_number(writer, "max", 18446744073709551615ULL);
  json_writer_end_object(writer);
  const std::string out = take(writer);
  delete_json_writer(&writer);
  EXPECT_EQ(out,
            "{\n  \"zero\": 0,\n  \"max\": 18446744073709551615\n}");
}

// ---------------------------------------------------------------------------
// field_span
// ---------------------------------------------------------------------------

// Convenience: builds a two-position location over `src` covering the
// half-open range [begin_off, end_off) with synthetic line/columns.
location_t make_loc(const char *filename,
                    const char *src,
                    size_t begin_off,
                    size_t end_off) {
  location_t loc = {};
  loc.filename = filename;
  loc.begin.offset = src + begin_off;
  loc.begin.line = 1;
  loc.begin.column = 5;
  loc.end.offset = src + end_off;
  loc.end.line = 1;
  loc.end.column = 6;
  return loc;
}

/**
 * Verifies field_span with a source renders the exact documented
 * structure: file, begin and end positions with offsets equal to the
 * byte distance of each position pointer into the constructor source.
 */
TEST_F(TestJson, FieldSpanWithSourceRendersByteOffsets) {
  static const char kSource[] = "let x = 1;";
  json_writer_t *writer = create_json_writer(_allocator, kSource);
  const location_t loc = make_loc("demo.clux", kSource, 4, 5);
  json_writer_begin_object(writer);
  json_writer_field_span(writer, &loc);
  json_writer_end_object(writer);
  const std::string out = take(writer);
  delete_json_writer(&writer);
  EXPECT_EQ(out,
            "{\n"
            "  \"span\": {\n"
            "    \"file\": \"demo.clux\",\n"
            "    \"begin\": {\n"
            "      \"line\": 1,\n"
            "      \"column\": 5,\n"
            "      \"offset\": 4\n"
            "    },\n"
            "    \"end\": {\n"
            "      \"line\": 1,\n"
            "      \"column\": 6,\n"
            "      \"offset\": 5\n"
            "    }\n"
            "  }\n"
            "}");
}

/**
 * Verifies field_span on a writer created without a source still
 * renders the position objects but reports every offset as 0.
 */
TEST_F(TestJson, FieldSpanWithoutSourceRendersZeroOffsets) {
  static const char kBuffer[] = "any";
  json_writer_t *writer = create_json_writer(_allocator, nullptr);
  const location_t loc = make_loc(nullptr, kBuffer, 1, 2);
  json_writer_begin_object(writer);
  json_writer_field_span(writer, &loc);
  json_writer_end_object(writer);
  const std::string out = take(writer);
  delete_json_writer(&writer);
  EXPECT_EQ(out,
            "{\n"
            "  \"span\": {\n"
            "    \"file\": null,\n"
            "    \"begin\": {\n"
            "      \"line\": 1,\n"
            "      \"column\": 5,\n"
            "      \"offset\": 0\n"
            "    },\n"
            "    \"end\": {\n"
            "      \"line\": 1,\n"
            "      \"column\": 6,\n"
            "      \"offset\": 0\n"
            "    }\n"
            "  }\n"
            "}");
}

/**
 * Verifies field_span with a NULL location renders the "span" key
 * followed by the JSON literal null.
 */
TEST_F(TestJson, FieldSpanWithNullLocRendersNull) {
  json_writer_t *writer = create_json_writer(_allocator, nullptr);
  json_writer_begin_object(writer);
  json_writer_field_span(writer, nullptr);
  json_writer_end_object(writer);
  const std::string out = take(writer);
  delete_json_writer(&writer);
  EXPECT_EQ(out, "{\n  \"span\": null\n}");
}

/**
 * Verifies field_span renders a NULL filename as null inside the span
 * object, and that position pointers lying before the source buffer
 * report offset 0 instead of a huge/negative distance.
 */
TEST_F(TestJson, FieldSpanNullFilenameAndPointerBeforeSource) {
  // One buffer: the writer source starts at buf+2 ("abc"), the cursors
  // point into the "xx" prefix, i.e. strictly before the source.
  static const char kBuf[] = "xxabc";
  json_writer_t *writer = create_json_writer(_allocator, kBuf + 2);
  location_t loc = make_loc(nullptr, kBuf, 1, 2);
  loc.begin.offset = kBuf;
  loc.end.offset = kBuf + 1;
  json_writer_begin_object(writer);
  json_writer_field_span(writer, &loc);
  json_writer_end_object(writer);
  const std::string out = take(writer);
  delete_json_writer(&writer);
  EXPECT_EQ(out,
            "{\n"
            "  \"span\": {\n"
            "    \"file\": null,\n"
            "    \"begin\": {\n"
            "      \"line\": 1,\n"
            "      \"column\": 5,\n"
            "      \"offset\": 0\n"
            "    },\n"
            "    \"end\": {\n"
            "      \"line\": 1,\n"
            "      \"column\": 6,\n"
            "      \"offset\": 0\n"
            "    }\n"
            "  }\n"
            "}");
}

/**
 * Verifies field_span clamps a NULL position cursor to offset 0
 * (source_offset treats a missing offset like "outside the source").
 */
TEST_F(TestJson, FieldSpanWithNullPositionOffsetRendersZero) {
  static const char kSource[] = "abc";
  json_writer_t *writer = create_json_writer(_allocator, kSource);
  location_t loc = make_loc("f", kSource, 0, 1);
  // Begin cursor missing: its offset member must render as 0.
  loc.begin.offset = nullptr;
  json_writer_begin_object(writer);
  json_writer_field_span(writer, &loc);
  json_writer_end_object(writer);
  const std::string out = take(writer);
  delete_json_writer(&writer);
  EXPECT_EQ(out,
            "{\n"
            "  \"span\": {\n"
            "    \"file\": \"f\",\n"
            "    \"begin\": {\n"
            "      \"line\": 1,\n"
            "      \"column\": 5,\n"
            "      \"offset\": 0\n"
            "    },\n"
            "    \"end\": {\n"
            "      \"line\": 1,\n"
            "      \"column\": 6,\n"
            "      \"offset\": 1\n"
            "    }\n"
            "  }\n"
            "}");
}

// ---------------------------------------------------------------------------
// field_text
// ---------------------------------------------------------------------------

/**
 * Verifies field_text renders the raw source slice between the begin
 * and end offsets, byte-exact and JSON-escaped, under its "text" key.
 */
TEST_F(TestJson, FieldTextWithSourceRendersByteExactSlice) {
  static const char kSource[] = "let x = 1;";
  json_writer_t *writer = create_json_writer(_allocator, kSource);
  const location_t loc = make_loc("demo.clux", kSource, 4, 9);
  json_writer_begin_object(writer);
  json_writer_field_text(writer, &loc);
  json_writer_end_object(writer);
  const std::string out = take(writer);
  delete_json_writer(&writer);
  EXPECT_EQ(out, "{\n  \"text\": \"x = 1\"\n}");
}

/**
 * Verifies field_text uses the explicit begin/end offsets for the slice
 * length, not strlen: an embedded NUL inside the range is preserved
 * (rendered as \u0000) and content after it is not truncated.
 */
TEST_F(TestJson, FieldTextWithEmbeddedNulUsesExplicitLength) {
  static const char kSource[] = {'a', 'b', '\0', 'c'};
  json_writer_t *writer =
      create_json_writer(_allocator, kSource);
  const location_t loc = make_loc(nullptr, kSource, 0, sizeof(kSource));
  json_writer_begin_object(writer);
  json_writer_field_text(writer, &loc);
  json_writer_end_object(writer);
  const std::string out = take(writer);
  delete_json_writer(&writer);
  EXPECT_EQ(out, "{\n  \"text\": \"ab\\u0000c\"\n}");
}

/**
 * Verifies field_text renders the empty string for a degenerate range
 * (begin == end), not null.
 */
TEST_F(TestJson, FieldTextDegenerateRangeRendersEmptyString) {
  static const char kSource[] = "abc";
  json_writer_t *writer = create_json_writer(_allocator, kSource);
  const location_t loc = make_loc(nullptr, kSource, 2, 2);
  json_writer_begin_object(writer);
  json_writer_field_text(writer, &loc);
  json_writer_end_object(writer);
  const std::string out = take(writer);
  delete_json_writer(&writer);
  EXPECT_EQ(out, "{\n  \"text\": \"\"\n}");
}

/**
 * Verifies field_text renders null when the writer was created without
 * a source buffer (no slice to extract).
 */
TEST_F(TestJson, FieldTextWithoutSourceRendersNull) {
  static const char kBuffer[] = "abc";
  json_writer_t *writer = create_json_writer(_allocator, nullptr);
  const location_t loc = make_loc(nullptr, kBuffer, 0, 3);
  json_writer_begin_object(writer);
  json_writer_field_text(writer, &loc);
  json_writer_end_object(writer);
  const std::string out = take(writer);
  delete_json_writer(&writer);
  EXPECT_EQ(out, "{\n  \"text\": null\n}");
}

/**
 * Verifies field_text renders null when the begin cursor is NULL even
 * though the source and the end cursor are valid (a NULL begin can
 * describe no byte range).
 */
TEST_F(TestJson, FieldTextWithNullBeginOffsetRendersNull) {
  static const char kSource[] = "abc";
  json_writer_t *writer = create_json_writer(_allocator, kSource);
  location_t loc = make_loc(nullptr, kSource, 0, 2);
  loc.begin.offset = nullptr;
  json_writer_begin_object(writer);
  json_writer_field_text(writer, &loc);
  json_writer_end_object(writer);
  const std::string out = take(writer);
  delete_json_writer(&writer);
  EXPECT_EQ(out, "{\n  \"text\": null\n}");
}

/**
 * Verifies field_text renders null for a NULL location.
 */
TEST_F(TestJson, FieldTextWithNullLocRendersNull) {
  static const char kSource[] = "abc";
  json_writer_t *writer = create_json_writer(_allocator, kSource);
  json_writer_begin_object(writer);
  json_writer_field_text(writer, nullptr);
  json_writer_end_object(writer);
  const std::string out = take(writer);
  delete_json_writer(&writer);
  EXPECT_EQ(out, "{\n  \"text\": null\n}");
}

/**
 * Verifies field_text renders null when either position cursor is
 * NULL (here: begin valid, end NULL).
 */
TEST_F(TestJson, FieldTextWithNullOffsetRendersNull) {
  static const char kSource[] = "abc";
  json_writer_t *writer = create_json_writer(_allocator, kSource);
  location_t loc = make_loc(nullptr, kSource, 0, 2);
  loc.end.offset = nullptr;
  json_writer_begin_object(writer);
  json_writer_field_text(writer, &loc);
  json_writer_end_object(writer);
  const std::string out = take(writer);
  delete_json_writer(&writer);
  EXPECT_EQ(out, "{\n  \"text\": null\n}");
}

/**
 * Verifies field_text renders null for an inverted range
 * (end offset strictly before begin offset).
 */
TEST_F(TestJson, FieldTextWithInvertedRangeRendersNull) {
  static const char kSource[] = "abcdef";
  json_writer_t *writer = create_json_writer(_allocator, kSource);
  const location_t loc = make_loc(nullptr, kSource, 4, 2);
  json_writer_begin_object(writer);
  json_writer_field_text(writer, &loc);
  json_writer_end_object(writer);
  const std::string out = take(writer);
  delete_json_writer(&writer);
  EXPECT_EQ(out, "{\n  \"text\": null\n}");
}

// ---------------------------------------------------------------------------
// depth guard
// ---------------------------------------------------------------------------

/**
 * Verifies nesting up to JSON_MAX_DEPTH (256) levels is accepted and
 * the 257th begin_object panics with "json writer nesting depth
 * exceeded" instead of corrupting the container stack.
 */
TEST_F(TestJson, NestingBeyondMaxDepthPanics) {
  json_writer_t *writer = create_json_writer(_allocator, nullptr);
  std::string msg;
  int opened = 0;
  panic_set_hook(clux_test::panic_capture_throw);
  try {
    for (int i = 0; i < 257; i++) {
      json_writer_begin_object(writer);
      opened++;
    }
  } catch (const clux_test::PanicSignal &p) {
    msg = p.msg;
  }
  panic_set_hook(nullptr);
  delete_json_writer(&writer);
  // The first 256 opens fill the stack; the 257th trips the guard.
  EXPECT_EQ(opened, 256);
  EXPECT_EQ(msg, "json writer nesting depth exceeded");
}

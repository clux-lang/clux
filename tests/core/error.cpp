// Description: Unit tests for the core error module (create_err /
//              create_errv / err_get_* / err_to_string rendering /
//              delete_err).
// Create: 2026-12-26
#include "core/error.h"
#include "core/panic.h"
#include "core/panic_test_util.h"
#include "core/lsan_scope_guard.h"
#include "core/string.h"

#include <cstdlib>
#include <cstdarg>
#include <gtest/gtest.h>
#include <string>

// Contract under test (include/core/error.h Doxygen):
//   - create_err: printf-style formatting; the message is owned by the
//     diagnostic; `level` is borrowed (static string); the file name is
//     deep-copied (released by delete_err); loc=NULL yields a zeroed
//     location rendered as <unknown> at 1:1.
//   - err_to_string: Rust-style rendering. With source text and both
//     offsets non-NULL it emits 4 lines (level/msg header, --> file:line:
//     col, gutter, source line + caret row); tabs expand to the next
//     4-column stop; each UTF-8 code point counts as one column; line and
//     column are 1-based; the caret spans the display width of the range
//     (an empty range renders a single ^; a cross-line range is clamped to
//     the line end); without source text or with a zeroed location only
//     the two header lines are emitted.
//   - delete_err: idempotent and NULL-safe.
//
// Exact render shape (error.h template, N = decimal width of the line
// number):
//   "<level>: <msg>\n --> <file>:<line>:<column>\n"
//   "<N-width+1 spaces>|\n"
//   "<N> | <source line with tabs expanded>\n"
//   "<N-width+1 spaces>| <column-width spaces><^^^>\n"
using clux_test::PanicSignal;
using clux_test::panic_capture_throw;

namespace {

// Heap allocation hooks for the main fixture: plain std::malloc/std::free.
void *heap_alloc(size_t size) { return std::malloc(size); }
void heap_free(void *ptr) { std::free(ptr); }

// Builds a fully populated location: offsets point into src, and the
// 1-based line/column fields agree with the offsets (the caller keeps
// them consistent, matching what a real lexer produces).
location_t make_loc(const char *filename,
                    const char *src,
                    size_t begin_off,
                    size_t end_off,
                    uint32_t line,
                    uint32_t column) {
  location_t loc;
  loc.filename = filename;
  loc.begin.offset = src + begin_off;
  loc.begin.line = line;
  loc.begin.column = column;
  loc.end.offset = src + end_off;
  loc.end.line = line;
  loc.end.column = column;
  return loc;
}

// Renders and copies the result into a std::string (string_get_data only
// borrows the buffer, so it must be copied out before the container is
// deleted), then releases the rendered string.
std::string render_to_std(err_t *err, allocator_t *allocator, const char *source) {
  string_t *out = err_to_string(err, allocator, source);
  std::string result(string_get_data(out));
  delete_string(&out);
  return result;
}

} // namespace

class TestError : public ::testing::Test {
protected:
  allocator_t *_allocator = nullptr;

  void SetUp() override { _allocator = create_allocator(heap_alloc, heap_free); }
  void TearDown() override { delete_allocator(&_allocator); }
};

/**
 * Verifies create_err formats a message mixing %s/%d/%x with printf
 * semantics, and err_get_message returns the exact formatted text.
 */
TEST_F(TestError, CreateErrFormatsMixedPrintfArgs) {
  err_t *err = create_err(_allocator, "error", nullptr,
                          "undefined `%s` (code %d, 0x%x)", "x", 42, 255);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "undefined `x` (code 42, 0xff)");
  delete_err(&err);
}

/**
 * Verifies create_err with an empty format string yields a zero-length
 * NUL-terminated message, and the render keeps the trailing ": " of
 * the header line intact ("error: \n").
 */
TEST_F(TestError, CreateErrEmptyFormatYieldsEmptyMessage) {
  err_t *err = create_err(_allocator, "error", nullptr, "");
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "");
  EXPECT_EQ(render_to_std(err, _allocator, nullptr), std::string("error: \n"
                                                                  " --> <unknown>:1:1\n"));
  delete_err(&err);
}

/**
 * Verifies create_err with loc=NULL stores a zeroed location: all
 * pointers NULL and every line/column field 0, as observed through
 * err_get_location.
 */
TEST_F(TestError, CreateErrNullLocYieldsZeroedLocation) {
  err_t *err = create_err(_allocator, "error", nullptr, "no loc");
  ASSERT_NE(err, nullptr);
  const location_t *loc = err_get_location(err);
  ASSERT_NE(loc, nullptr);
  EXPECT_EQ(loc->filename, nullptr);
  EXPECT_EQ(loc->begin.offset, nullptr);
  EXPECT_EQ(loc->end.offset, nullptr);
  EXPECT_EQ(loc->begin.line, 0u);
  EXPECT_EQ(loc->begin.column, 0u);
  EXPECT_STREQ(err_get_message(err), "no loc");
  delete_err(&err);
}

/**
 * Verifies the diagnostic deep-copies the file name: the stored copy is a
 * distinct buffer whose contents survive mutation of the caller's buffer.
 */
TEST_F(TestError, CreateErrDeepCopiesFilenameIndependentOfOriginal) {
  char filename[] = "deep.clx";
  const char *src = "let x = 1;";
  location_t loc = make_loc(filename, src, 4, 5, 1, 5);
  err_t *err = create_err(_allocator, "error", &loc, "deep copy");
  ASSERT_NE(err, nullptr);
  filename[0] = 'X'; // Mutating the original must not affect the diagnostic.
  const location_t *got = err_get_location(err);
  EXPECT_NE(got->filename, filename) << "diagnostic must own a deep copy";
  EXPECT_STREQ(got->filename, "deep.clx");
  EXPECT_EQ(render_to_std(err, _allocator, nullptr),
            std::string("error: deep copy\n"
                        " --> deep.clx:1:5\n"));
  delete_err(&err);
}

/**
 * Verifies create_errv (the va_list variant used by channel diag
 * collectors) produces the same formatting as create_err.
 */
// Variadic forwarder: packs ... into a va_list and routes it through
// create_errv, mirroring the real diag-forwarding usage of channel
// collectors.
static err_t *forward_errv(allocator_t *allocator,
                           const char *level,
                           const location_t *loc,
                           const char *fmt,
                           ...) {
  va_list args;
  va_start(args, fmt);
  err_t *err = create_errv(allocator, level, loc, fmt, args);
  va_end(args);
  return err;
}

TEST_F(TestError, CreateErrvFormatsThroughVaList) {
  location_t loc = make_loc("v.clx", "s", 0, 1, 1, 1);
  err_t *err = forward_errv(_allocator, "note", &loc, "%s-%d", "v", 7);
  ASSERT_NE(err, nullptr);
  EXPECT_STREQ(err_get_message(err), "v-7");
  delete_err(&err);
}

/**
 * Verifies the getters round-trip a populated location and its message:
 * err_get_location restores every field, err_get_message the text.
 */
TEST_F(TestError, GettersRoundtripLocationAndMessage) {
  const char *src = "let x = 1;";
  location_t loc = make_loc("g.clx", src, 4, 5, 1, 5);
  err_t *err = create_err(_allocator, "warning", &loc, "unused variable");
  ASSERT_NE(err, nullptr);
  const location_t *got = err_get_location(err);
  EXPECT_EQ(got->begin.offset, src + 4);
  EXPECT_EQ(got->end.offset, src + 5);
  EXPECT_EQ(got->begin.line, 1u);
  EXPECT_EQ(got->begin.column, 5u);
  EXPECT_STREQ(got->filename, "g.clx");
  EXPECT_STREQ(err_get_message(err), "unused variable");
  delete_err(&err);
}

/**
 * Verifies rendering with a real location but source=NULL stays two lines
 * and takes the 1-based position from the begin fields.
 */
TEST_F(TestError, RenderWithoutSourceUsesLocationFields) {
  location_t loc = make_loc("f.clx", "dummy", 0, 0, 3, 7);
  err_t *err = create_err(_allocator, "error", &loc, "undefined name");
  ASSERT_NE(err, nullptr);
  EXPECT_EQ(render_to_std(err, _allocator, nullptr),
            std::string("error: undefined name\n"
                        " --> f.clx:3:7\n"));
  delete_err(&err);
}

/**
 * Verifies rendering with loc=NULL and source=NULL stays two lines and
 * falls back to <unknown> at position 1:1.
 */
TEST_F(TestError, RenderNullLocWithoutSourceShowsUnknownAtOneOne) {
  err_t *err = create_err(_allocator, "error", nullptr, "broken");
  ASSERT_NE(err, nullptr);
  EXPECT_EQ(render_to_std(err, _allocator, nullptr),
            std::string("error: broken\n"
                        " --> <unknown>:1:1\n"));
  delete_err(&err);
}

/**
 * Verifies rendering with loc=NULL but a non-NULL source does not attempt
 * to dereference the zeroed (NULL) offsets: no crash, still two lines,
 * <unknown>:1:1.
 */
TEST_F(TestError, RenderNullLocWithSourceStaysTwoLine) {
  err_t *err = create_err(_allocator, "error", nullptr, "no crash");
  ASSERT_NE(err, nullptr);
  EXPECT_EQ(render_to_std(err, _allocator, "let x = 1;"),
            std::string("error: no crash\n"
                        " --> <unknown>:1:1\n"))
      << "zeroed location must not attempt to render a snippet";
  delete_err(&err);
}

/**
 * Verifies rendering an all-zero location struct (non-NULL pointer, zero
 * fields) with a source falls back to line 1, column 1, two lines only.
 */
TEST_F(TestError, RenderZeroedLocationFallsBackToLineOneColOne) {
  location_t loc = {};
  err_t *err = create_err(_allocator, "error", &loc, "zeroed");
  ASSERT_NE(err, nullptr);
  EXPECT_EQ(render_to_std(err, _allocator, "let x = 1;"),
            std::string("error: zeroed\n"
                        " --> <unknown>:1:1\n"));
  delete_err(&err);
}

/**
 * Verifies the exact four-line render for a first-line target: byte-exact
 * gutter spacing, line number, source line and caret indentation.
 */
TEST_F(TestError, RenderFullFourLineSnippetOnFirstLine) {
  const char *src = "let x = 1;\nlet y = 2;";
  location_t loc = make_loc("test.clx", src, 4, 5, 1, 5);
  err_t *err = create_err(_allocator, "error", &loc, "unknown variable");
  ASSERT_NE(err, nullptr);
  EXPECT_EQ(render_to_std(err, _allocator, src),
            std::string("error: unknown variable\n"
                        " --> test.clx:1:5\n"
                        "  |\n"
                        "1 | let x = 1;\n"
                        "  |     ^\n"));
  delete_err(&err);
}

/**
 * Verifies the exact four-line render for a second-line target: line
 * bounds cross the '\n', the line number becomes 2 and the correct source
 * line is shown.
 */
TEST_F(TestError, RenderFullFourLineSnippetOnSecondLine) {
  const char *src = "let x = 1;\nlet y = 2;";
  location_t loc = make_loc("test.clx", src, 15, 16, 2, 5);
  err_t *err = create_err(_allocator, "error", &loc, "unknown variable");
  ASSERT_NE(err, nullptr);
  EXPECT_EQ(render_to_std(err, _allocator, src),
            std::string("error: unknown variable\n"
                        " --> test.clx:2:5\n"
                        "  |\n"
                        "2 | let y = 2;\n"
                        "  |     ^\n"));
  delete_err(&err);
}

/**
 * Verifies the caret length equals the display width of the range: a span
 * covering "x = 1;" (6 display columns) renders exactly 6 carets.
 */
TEST_F(TestError, RenderCaretSpansWholeRange) {
  const char *src = "let x = 1;";
  location_t loc = make_loc("test.clx", src, 4, 10, 1, 5);
  err_t *err = create_err(_allocator, "error", &loc, "bad span");
  ASSERT_NE(err, nullptr);
  EXPECT_EQ(render_to_std(err, _allocator, src),
            std::string("error: bad span\n"
                        " --> test.clx:1:5\n"
                        "  |\n"
                        "1 | let x = 1;\n"
                        "  |     ^^^^^^\n"));
  delete_err(&err);
}

/**
 * Verifies an empty range (begin == end) renders a single '^'.
 */
TEST_F(TestError, RenderEmptyRangeRendersSingleCaret) {
  const char *src = "let x = 1;";
  location_t loc = make_loc("test.clx", src, 4, 4, 1, 5);
  err_t *err = create_err(_allocator, "error", &loc, "empty span");
  ASSERT_NE(err, nullptr);
  EXPECT_EQ(render_to_std(err, _allocator, src),
            std::string("error: empty span\n"
                        " --> test.clx:1:5\n"
                        "  |\n"
                        "1 | let x = 1;\n"
                        "  |     ^\n"));
  delete_err(&err);
}

/**
 * Verifies a range whose end crosses into the next line clamps the caret
 * to the end of the first line (width 6) without swallowing the next
 * line's content.
 */
TEST_F(TestError, RenderCrossLineRangeTruncatesCaretAtLineEnd) {
  const char *src = "let x = 1;\nlet y = 2;";
  location_t loc = make_loc("test.clx", src, 4, 18, 1, 5);
  err_t *err = create_err(_allocator, "error", &loc, "multi-line span");
  ASSERT_NE(err, nullptr);
  EXPECT_EQ(render_to_std(err, _allocator, src),
            std::string("error: multi-line span\n"
                        " --> test.clx:1:5\n"
                        "  |\n"
                        "1 | let x = 1;\n"
                        "  |     ^^^^^^\n"))
      << "caret must clamp to the end of the first line";
  delete_err(&err);
}

/**
 * Verifies the defensive branch for end.offset < begin.offset
 * (out-of-contract input): the caret clamps to the line end instead of
 * crashing or wrapping around. Pins that defensive behavior.
 */
TEST_F(TestError, RenderReversedRangeClampsCaretToLineEnd) {
  const char *src = "let x = 1;";
  location_t loc = make_loc("test.clx", src, 4, 2, 1, 5);
  err_t *err = create_err(_allocator, "error", &loc, "reversed span");
  ASSERT_NE(err, nullptr);
  EXPECT_EQ(render_to_std(err, _allocator, src),
            std::string("error: reversed span\n"
                        " --> test.clx:1:5\n"
                        "  |\n"
                        "1 | let x = 1;\n"
                        "  |     ^^^^^^\n"))
      << "reversed range must defensively clamp the caret to line end";
  delete_err(&err);
}

/**
 * Verifies tab expansion to 4-column stops in a tab-indented source line:
 * the source row and the caret row stay aligned, and the target column is
 * the 1-based display column (8 here).
 */
TEST_F(TestError, RenderTabExpandsToFourColumnStops) {
  const char *src = "\tlet x = 1;";
  location_t loc = make_loc("t.clx", src, 5, 6, 1, 9);
  err_t *err = create_err(_allocator, "error", &loc, "tab indent");
  ASSERT_NE(err, nullptr);
  EXPECT_EQ(render_to_std(err, _allocator, src),
            std::string("error: tab indent\n"
                        " --> t.clx:1:9\n"
                        "  |\n"
                        "1 |     let x = 1;\n"
                        "  |         ^\n"))
      << "tab must expand to the next 4-column stop in both the source "
         "line and the caret row";
  delete_err(&err);
}

/**
 * Verifies code-point column accounting for a CJK range: 「中」 occupies
 * 3 bytes but counts as exactly one display column, and a range covering
 * it renders exactly one caret.
 */
TEST_F(TestError, RenderCountsCodePointsAsSingleColumn) {
  const char *src = "\xE4\xB8\xADx;"; // "中x;"
  location_t loc = make_loc("t.clx", src, 0, 3, 1, 1); // range = 中
  err_t *err = create_err(_allocator, "error", &loc, "cjk range");
  ASSERT_NE(err, nullptr);
  EXPECT_EQ(render_to_std(err, _allocator, src),
            std::string("error: cjk range\n"
                        " --> t.clx:1:1\n"
                        "  |\n"
                        "1 | \xE4\xB8\xADx;\n"
                        "  | ^\n"))
      << "a 3-byte code point must cost exactly one display column and "
         "one caret";
  delete_err(&err);
}

/**
 * Verifies a well-formed 2-byte sequence (é, U+00E9) counts as one
 * display column and one caret, exercising the 2-byte arm of the UTF-8
 * decoder in both the column measurement and the source-line output.
 */
TEST_F(TestError, RenderTwoByteSequenceCountsOneColumn) {
  const char *src = "\xC3\xA9;"; // "é;"
  location_t loc = make_loc("t.clx", src, 0, 2, 1, 1);
  err_t *err = create_err(_allocator, "error", &loc, "two byte");
  ASSERT_NE(err, nullptr);
  EXPECT_EQ(render_to_std(err, _allocator, src),
            std::string("error: two byte\n"
                        " --> t.clx:1:1\n"
                        "  |\n"
                        "1 | \xC3\xA9;\n"
                        "  | ^\n"));
  delete_err(&err);
}

/**
 * Verifies a well-formed 4-byte astral code point (U+1F600) counts as
 * one display column and one caret, exercising the full 4-byte arm of
 * the UTF-8 decoder (lead check, both trail validations, assembly).
 */
TEST_F(TestError, RenderFourByteSequenceCountsOneColumn) {
  const char *src = "\xF0\x9F\x98\x80;"; // U+1F600 followed by ';'
  location_t loc = make_loc("t.clx", src, 0, 4, 1, 1);
  err_t *err = create_err(_allocator, "error", &loc, "four byte");
  ASSERT_NE(err, nullptr);
  EXPECT_EQ(render_to_std(err, _allocator, src),
            std::string("error: four byte\n"
                        " --> t.clx:1:1\n"
                        "  |\n"
                        "1 | \xF0\x9F\x98\x80;\n"
                        "  | ^\n"));
  delete_err(&err);
}

/**
 * Verifies an overlong 2-byte lead byte (0xC0, below the 0xC2 minimum)
 * falls back to U+FFFD and recovers per byte: one column for the bad
 * lead, the following ';' decoded normally.
 */
TEST_F(TestError, RenderOverlongTwoByteLeadRecoversPerByte) {
  const char *src = "\xC0;"; // 0xC0 = overlong 2-byte lead
  location_t loc = make_loc("t.clx", src, 0, 1, 1, 1);
  err_t *err = create_err(_allocator, "error", &loc, "overlong lead");
  ASSERT_NE(err, nullptr);
  EXPECT_EQ(render_to_std(err, _allocator, src),
            std::string("error: overlong lead\n"
                        " --> t.clx:1:1\n"
                        "  |\n"
                        "1 | \xC0;\n"
                        "  | ^\n"));
  delete_err(&err);
}

/**
 * Verifies a 4-byte lead byte (0xF0) followed by an invalid first trail
 * byte (';') fails the trail validation during both the column
 * measurement (range spans both bytes) and the source-row expansion,
 * then recovers per byte under U+FFFD: lead and ';' each cost one
 * column.
 */
TEST_F(TestError, RenderFourByteLeadBadFirstTrailRecovers) {
  const char *src = "\xF0;"; // 4-byte lead followed by a non-trail byte
  location_t loc = make_loc("t.clx", src, 0, 2, 1, 1);
  err_t *err = create_err(_allocator, "error", &loc, "bad first trail");
  ASSERT_NE(err, nullptr);
  EXPECT_EQ(render_to_std(err, _allocator, src),
            std::string("error: bad first trail\n"
                        " --> t.clx:1:1\n"
                        "  |\n"
                        "1 | \xF0;\n"
                        "  | ^^\n"));
  delete_err(&err);
}

/**
 * Verifies a 4-byte sequence truncated after its second byte (lead
 * 0xF0 + first trail 0x9F with nothing after) recovers per byte under
 * U+FFFD without reading past the span end: each of the two bytes
 * costs one column, so the caret is two wide.
 */
TEST_F(TestError, RenderTruncatedFourByteRecoversPerByte) {
  const char *src = "\xF0\x9F"; // truncated 4-byte sequence (2 of 4 bytes)
  location_t loc = make_loc("t.clx", src, 0, 2, 1, 1);
  err_t *err = create_err(_allocator, "error", &loc, "truncated four byte");
  ASSERT_NE(err, nullptr);
  EXPECT_EQ(render_to_std(err, _allocator, src),
            std::string("error: truncated four byte\n"
                        " --> t.clx:1:1\n"
                        "  |\n"
                        "1 | \xF0\x9F\n"
                        "  | ^^\n"));
  delete_err(&err);
}

/**
 * Verifies a 4-byte sequence whose third byte is not a valid trail
 * (0xF0 0x9F 'x') recovers per byte under U+FFFD: the two consumed
 * lead/trail bytes plus 'x' each cost one column, keeping the caret
 * aligned with the displayed row.
 */
TEST_F(TestError, RenderFourByteBadThirdTrailRecovers) {
  const char *src = "\xF0\x9Fx;"; // third byte 'x' is not a trail byte
  location_t loc = make_loc("t.clx", src, 0, 3, 1, 1);
  err_t *err = create_err(_allocator, "error", &loc, "bad third trail");
  ASSERT_NE(err, nullptr);
  EXPECT_EQ(render_to_std(err, _allocator, src),
            std::string("error: bad third trail\n"
                        " --> t.clx:1:1\n"
                        "  |\n"
                        "1 | \xF0\x9Fx;\n"
                        "  | ^^^\n"));
  delete_err(&err);
}

/**
 * Verifies a 4-byte sequence truncated after its third byte (0xF0 0x9F
 * 0x98, valid so far) recovers per byte under U+FFFD instead of reading
 * a fourth byte past the span end: three bytes, three columns.
 */
TEST_F(TestError, RenderFourByteTruncatedAfterThirdByteRecovers) {
  const char *src = "\xF0\x9F\x98"; // truncated 4-byte sequence (3 of 4)
  location_t loc = make_loc("t.clx", src, 0, 3, 1, 1);
  err_t *err = create_err(_allocator, "error", &loc, "four byte cut");
  ASSERT_NE(err, nullptr);
  EXPECT_EQ(render_to_std(err, _allocator, src),
            std::string("error: four byte cut\n"
                        " --> t.clx:1:1\n"
                        "  |\n"
                        "1 | \xF0\x9F\x98\n"
                        "  | ^^^\n"));
  delete_err(&err);
}

/**
 * Verifies an isolated invalid UTF-8 byte (0xFF) counts as one byte and
 * one column and that the source row keeps the raw byte.
 */
TEST_F(TestError, RenderInvalidUtf8ByteCountsOneColumn) {
  const char *src = "\xFFx;";
  location_t loc = make_loc("t.clx", src, 1, 2, 1, 2);
  err_t *err = create_err(_allocator, "error", &loc, "bad byte");
  ASSERT_NE(err, nullptr);
  EXPECT_EQ(render_to_std(err, _allocator, src),
            std::string("error: bad byte\n"
                        " --> t.clx:1:2\n"
                        "  |\n"
                        "1 | \xFFx;\n"
                        "  |  ^\n"));
  delete_err(&err);
}

/**
 * Verifies a 3-byte lead (0xE4) followed by an invalid first trail (';')
 * fails the first-trail validation during both the column measurement
 * (range spans both bytes) and the source-row expansion, then recovers
 * per byte: lead and ';' each cost one column.
 */
TEST_F(TestError, RenderThreeByteLeadBadFirstTrailRecovers) {
  const char *src = "\xE4;"; // 3-byte lead followed by a non-trail byte
  location_t loc = make_loc("t.clx", src, 0, 2, 1, 1);
  err_t *err = create_err(_allocator, "error", &loc, "bad lead trail");
  ASSERT_NE(err, nullptr);
  EXPECT_EQ(render_to_std(err, _allocator, src),
            std::string("error: bad lead trail\n"
                        " --> t.clx:1:1\n"
                        "  |\n"
                        "1 | \xE4;\n"
                        "  | ^^\n"));
  delete_err(&err);
}

/**
 * Verifies a 3-byte sequence with a valid first trail but an invalid
 * last trail (0xE4 0xB8 ';') recovers per byte: the two consumed bytes
 * plus the ';' each cost one column, keeping the caret aligned.
 */
TEST_F(TestError, RenderThreeByteBadLastTrailRecovers) {
  const char *src = "\xE4\xB8;"; // last trail byte is not 80..BF
  location_t loc = make_loc("t.clx", src, 0, 3, 1, 1);
  err_t *err = create_err(_allocator, "error", &loc, "bad last trail");
  ASSERT_NE(err, nullptr);
  EXPECT_EQ(render_to_std(err, _allocator, src),
            std::string("error: bad last trail\n"
                        " --> t.clx:1:1\n"
                        "  |\n"
                        "1 | \xE4\xB8;\n"
                        "  | ^^^\n"));
  delete_err(&err);
}

/**
 * Verifies a multi-byte-looking byte appearing as the very last byte of
 * the source line (no trail bytes remain) falls back to U+FFFD without
 * reading past the line end, in both the column measurement and the
 * source-row expansion.
 */
TEST_F(TestError, RenderIsolatedByteAtLineEndRecovers) {
  const char *src = "ab\xFF"; // 0xFF as the final byte of the line
  location_t loc = make_loc("t.clx", src, 2, 3, 1, 3);
  err_t *err = create_err(_allocator, "error", &loc, "lone tail");
  ASSERT_NE(err, nullptr);
  EXPECT_EQ(render_to_std(err, _allocator, src),
            std::string("error: lone tail\n"
                        " --> t.clx:1:3\n"
                        "  |\n"
                        "1 | ab\xFF\n"
                        "  |   ^\n"));
  delete_err(&err);
}

/**
 * Verifies the gutter widens with the decimal width of the line number:
 * on line 10 the gutter rows become three spaces + '|', and the line
 * number is emitted verbatim.
 */
TEST_F(TestError, RenderLineNumberGutterScalesWithDigits) {
  const char *src = "l1\nl2\nl3\nl4\nl5\nl6\nl7\nl8\nl9\nx = 1;";
  location_t loc = make_loc("t.clx", src, 27, 28, 10, 1);
  err_t *err = create_err(_allocator, "error", &loc, "line ten");
  ASSERT_NE(err, nullptr);
  EXPECT_EQ(render_to_std(err, _allocator, src),
            std::string("error: line ten\n"
                        " --> t.clx:10:1\n"
                        "   |\n"
                        "10 | x = 1;\n"
                        "   | ^\n"));
  delete_err(&err);
}

/**
 * Verifies rendering on a CRLF-terminated source line: the displayed
 * source row stops before the '\r' so it neither leaks into the output
 * nor counts toward the caret width.
 */
TEST_F(TestError, RenderCrlfLineExcludesCarriageReturn) {
  const char *src = "let x = 1;\r\nlet y = 2;";
  location_t loc = make_loc("t.clx", src, 4, 10, 1, 5);
  err_t *err = create_err(_allocator, "error", &loc, "crlf");
  ASSERT_NE(err, nullptr);
  EXPECT_EQ(render_to_std(err, _allocator, src),
            std::string("error: crlf\n"
                        " --> t.clx:1:5\n"
                        "  |\n"
                        "1 | let x = 1;\n"
                        "  |     ^^^^^^\n"))
      << "line bounds must stop at '\\r' so it never leaks into the output";
  delete_err(&err);
}

/**
 * Verifies render consistency between the source and no-source paths:
 * for the same location (offset fields agreeing with the line/column
 * fields) both paths emit the identical 1-based file:line:column in the
 * --> row.
 */
TEST_F(TestError, RenderLineColumnConsistentWithAndWithoutSource) {
  const char *src = "ab\ncd;\n";
  location_t loc = make_loc("sync.clx", src, 3, 5, 2, 1);
  err_t *err = create_err(_allocator, "error", &loc, "same loc");
  ASSERT_NE(err, nullptr);
  const std::string no_src = render_to_std(err, _allocator, nullptr);
  const std::string with_src = render_to_std(err, _allocator, src);
  EXPECT_EQ(no_src,
            std::string("error: same loc\n"
                        " --> sync.clx:2:1\n"));
  EXPECT_EQ(with_src,
            std::string("error: same loc\n"
                        " --> sync.clx:2:1\n"
                        "  |\n"
                        "2 | cd;\n"
                        "  | ^^\n"))
      << "offset-based and field-based rendering must agree on the 1-based "
         "position";
  delete_err(&err);
}

/**
 * Verifies the defensive branch for a hand-built location whose
 * end.offset is NULL while begin.offset is not (out-of-contract input:
 * both endpoints should be NULL or both valid): no NULL dereference, the
 * snippet is skipped and the two-line render falls back to the begin
 * fields' position.
 */
TEST_F(TestError, RenderNullEndOffsetFallsBackToTwoLineRender) {
  const char *src = "let x = 1;";
  location_t loc = make_loc("g.clx", src, 4, 0, 2, 3); // end.offset placeholder
  loc.end.offset = nullptr;                             // break endpoint pairing
  err_t *err = create_err(_allocator, "error", &loc, "missing end");
  ASSERT_NE(err, nullptr);
  EXPECT_EQ(render_to_std(err, _allocator, src),
            std::string("error: missing end\n"
                        " --> g.clx:2:3\n"))
      << "a NULL end offset must disable the snippet instead of crashing";
  delete_err(&err);
}

/**
 * Verifies delete_err frees the diagnostic, nulls its out parameter, and
 * a second call on the nulled target is a safe no-op.
 */
TEST_F(TestError, DeleteErrorFreesAndNullsPointerThenIdempotent) {
  err_t *err = create_err(_allocator, "error", nullptr, "gone");
  ASSERT_NE(err, nullptr);
  delete_err(&err);
  EXPECT_EQ(err, nullptr) << "delete_err must null its out parameter";
  delete_err(&err); // Idempotent: a second free on the nulled target must not crash.
  EXPECT_EQ(err, nullptr);
}

/**
 * Verifies delete_err's NULL defenses: delete_err(nullptr) and
 * delete_err(&null_target) both return safely. void leaves no observable
 * state to check, so this case only pins the must-not-crash contract.
 */
TEST_F(TestError, DeleteErrorNullArgumentsSafe) {
  err_t *target = nullptr;
  delete_err(&target);
  delete_err(nullptr);
  EXPECT_EQ(target, nullptr);
}

// ---------------------------------------------------------------------------
// OOM: the three allocations inside create_errv (message buffer / err
// struct / filename deep copy) all route through allocator_alloc and
// panic("out of memory") on failure. The counting allocator returns NULL
// starting at the Nth call; the throwing hook intercepts the panic to
// stop execution of the corrupted state. The diagnostic's internal
// buffers on the panic path cannot be reclaimed (the pointer was never
// returned to the caller), so a small in-process leak is expected.
// ---------------------------------------------------------------------------
class TestErrorOom : public ::testing::Test {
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
size_t TestErrorOom::_alloc_calls = 0;
size_t TestErrorOom::_fail_from = 0;

/**
 * Verifies the message-buffer allocation failing (2nd call: 1 = allocator
 * struct itself, 2 = message buffer) panics with "out of memory".
 */
TEST_F(TestErrorOom, CreateErrPanicsWhenMessageAllocFails) {
  allocator_t *allocator = create_allocator(counting_alloc, counting_free);
  _fail_from = 2;
  std::string msg;
  panic_set_hook(panic_capture_throw);
  try {
    create_err(allocator, "error", nullptr, "oom-msg");
  } catch (const PanicSignal &p) {
    msg = p.msg;
  }
  panic_set_hook(nullptr);
  delete_allocator(&allocator);
  EXPECT_EQ(msg, "out of memory") << "message alloc failure must panic";
  EXPECT_EQ(_alloc_calls, 2u);
}

/**
 * Verifies the err-struct allocation failing (3rd call) panics with
 * "out of memory".
 */
TEST_F(TestErrorOom, CreateErrPanicsWhenStructAllocFails) {
  allocator_t *allocator = create_allocator(counting_alloc, counting_free);
  _fail_from = 3;
  std::string msg;
  // The panic-on-OOM path intentionally never reclaims the semi-finished
  // message buffer (create_err never returned it to the caller), so
  // exclude only this scope's allocations from LSan tracking; everything
  // else in the process stays fully leak-checked.
  clux_test::LsanDisabledScope lsan_scope;
  panic_set_hook(panic_capture_throw);
  try {
    create_err(allocator, "error", nullptr, "oom-struct");
  } catch (const PanicSignal &p) {
    msg = p.msg;
  }
  panic_set_hook(nullptr);
  delete_allocator(&allocator);
  EXPECT_EQ(msg, "out of memory") << "struct alloc failure must panic";
  EXPECT_EQ(_alloc_calls, 3u);
}

/**
 * Verifies the filename deep-copy allocation failing (4th call, only
 * reached when loc.filename is non-NULL) panics with "out of memory".
 */
TEST_F(TestErrorOom, CreateErrPanicsWhenFilenameAllocFails) {
  allocator_t *allocator = create_allocator(counting_alloc, counting_free);
  const char *src = "let x = 1;";
  location_t loc = make_loc("oom.clx", src, 4, 5, 1, 5);
  _fail_from = 4;
  std::string msg;
  // The panic-on-OOM path intentionally never reclaims the semi-finished
  // message buffer and err struct (create_err never returned them to the
  // caller), so exclude only this scope's allocations from LSan tracking;
  // everything else in the process stays fully leak-checked.
  clux_test::LsanDisabledScope lsan_scope;
  panic_set_hook(panic_capture_throw);
  try {
    create_err(allocator, "error", &loc, "oom-filename");
  } catch (const PanicSignal &p) {
    msg = p.msg;
  }
  panic_set_hook(nullptr);
  delete_allocator(&allocator);
  EXPECT_EQ(msg, "out of memory") << "filename deep-copy failure must panic";
  EXPECT_EQ(_alloc_calls, 4u);
}

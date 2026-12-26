// Description: Unit tests for the core position module
//              (position_next / position_peek — a UTF-8 source cursor:
//              byte offset + 1-based line/column).
// Create: 2026-12-26
#include "core/position.h"
#include <gtest/gtest.h>
#include <string>

// position is a lightweight value type borrowing a NUL-terminated
// buffer; the tests build cursors directly from string literals. No
// panic interception is needed (this module never panics).
//
// Contract under test (mirrors the Doxygen comments in
// include/core/position.h):
//   - position_next consumes one code point: '\n' or a lone '\r' does
//     line++/column=1; "\r\n" counts as a single line increment; every
//     other code point does column++ (multi-byte counts as 1).
//   - Illegal UTF-8: advances exactly 1 byte and column++ (recovery
//     never swallows following valid bytes).
//   - At the NUL terminator next returns false and leaves the cursor
//     unmoved.
//   - position_peek does not advance; -1 means both EOF and an illegal
//     sequence, and the caller must disambiguate via *offset=='\0'
//     (two cases below pin that overloaded semantics).
class TestPosition : public ::testing::Test {
protected:
  // Builds an initial cursor over a NUL-terminated source with 1-based
  // line/column.
  static position_t make_position(const char *src) {
    position_t pos;
    pos.offset = src;
    pos.column = 1;
    pos.line = 1;
    return pos;
  }
};

/**
 * Verifies position_next over the ASCII char 'A': returns true, column
 * goes 1->2, the offset advances by exactly 1 byte, the line stays.
 */
TEST_F(TestPosition, NextAsciiAdvancesColumnAndOffset) {
  const char *src = "A";
  position_t pos = make_position(src);
  ASSERT_TRUE(position_next(&pos));
  EXPECT_EQ(pos.offset, src + 1) << "ASCII char must advance by exactly 1 byte";
  EXPECT_EQ(pos.column, 2u) << "column counts code points, not bytes";
  EXPECT_EQ(pos.line, 1u);
}

/**
 * Verifies position_next over the 2-byte Latin-1 char é (U+00E9):
 * returns true and the column grows by exactly 1 (code points, not
 * bytes) while the offset advances 2 bytes.
 */
TEST_F(TestPosition, NextTwoByteCharCountsOneColumn) {
  const char *src = "\xC3\xA9"; // é
  position_t pos = make_position(src);
  ASSERT_TRUE(position_next(&pos));
  EXPECT_EQ(pos.offset, src + 2) << "2-byte char must advance by exactly 2 bytes";
  EXPECT_EQ(pos.column, 2u) << "2-byte char counts as exactly 1 column";
  EXPECT_EQ(pos.line, 1u);
}

/**
 * Verifies position_next over the 3-byte CJK char 「中」 (U+4E2D): the
 * column grows by exactly 1 and the offset advances 3 bytes.
 */
TEST_F(TestPosition, NextCjkCharCountsOneColumn) {
  const char *src = "\xE4\xB8\xAD"; // 中
  position_t pos = make_position(src);
  ASSERT_TRUE(position_next(&pos));
  EXPECT_EQ(pos.offset, src + 3) << "3-byte CJK char must advance by exactly 3 bytes";
  EXPECT_EQ(pos.column, 2u) << "CJK char counts as exactly 1 column";
  EXPECT_EQ(pos.line, 1u);
}

/**
 * Verifies position_next over the 4-byte astral code point U+1F600
 * (emoji): the column grows by exactly 1 and the offset advances 4
 * bytes.
 */
TEST_F(TestPosition, NextAstralCharCountsOneColumn) {
  const char *src = "\xF0\x9F\x98\x80"; // U+1F600
  position_t pos = make_position(src);
  ASSERT_TRUE(position_next(&pos));
  EXPECT_EQ(pos.offset, src + 4) << "4-byte astral char must advance by exactly 4 bytes";
  EXPECT_EQ(pos.column, 2u) << "astral char counts as exactly 1 column";
  EXPECT_EQ(pos.line, 1u);
}

/**
 * Verifies position_next over the newline '\n': line goes 1->2, the
 * column resets to 1, the offset advances 1 byte.
 */
TEST_F(TestPosition, NextNewlineIncrementsLineResetsColumn) {
  const char *src = "\n";
  position_t pos = make_position(src);
  ASSERT_TRUE(position_next(&pos));
  EXPECT_EQ(pos.offset, src + 1);
  EXPECT_EQ(pos.line, 2u);
  EXPECT_EQ(pos.column, 1u);
}

/**
 * Verifies position_next over the CRLF sequence "\r\n": the pair is
 * consumed as one unit — the line goes up by exactly 1, the column is 1
 * and the offset advances 2 bytes.
 */
TEST_F(TestPosition, NextCrlfConsumedAsSingleUnit) {
  const char *src = "\r\n";
  position_t pos = make_position(src);
  ASSERT_TRUE(position_next(&pos));
  EXPECT_EQ(pos.offset, src + 2) << "CRLF must be consumed as a 2-byte unit";
  EXPECT_EQ(pos.line, 2u) << "CRLF counts as exactly one line increment";
  EXPECT_EQ(pos.column, 1u);
}

/**
 * Verifies position_next over a lone '\r' at the end of input (followed
 * by NUL): line goes 1->2, the column is 1, the offset advances 1 byte.
 */
TEST_F(TestPosition, NextLoneCrIncrementsLine) {
  const char *src = "\r";
  position_t pos = make_position(src);
  ASSERT_TRUE(position_next(&pos));
  EXPECT_EQ(pos.offset, src + 1);
  EXPECT_EQ(pos.line, 2u);
  EXPECT_EQ(pos.column, 1u);
}

/**
 * Verifies position_next over a '\r' followed by a normal char 'A' (not
 * CRLF): treated as a lone '\r' — line goes 1->2 and the offset advances
 * only 1 byte (now pointing at 'A').
 */
TEST_F(TestPosition, NextCrFollowedByNonLfIsLone) {
  const char *src = "\rA";
  position_t pos = make_position(src);
  ASSERT_TRUE(position_next(&pos));
  EXPECT_EQ(pos.offset, src + 1);
  EXPECT_EQ(*pos.offset, 'A');
  EXPECT_EQ(pos.line, 2u);
  EXPECT_EQ(pos.column, 1u);
}

/**
 * Verifies position_next over the illegal UTF-8 byte 0xFF: exactly 1
 * byte is consumed and the column still increments (the cursor stays
 * inside the bad sequence during recovery).
 */
TEST_F(TestPosition, NextIllegalByteConsumesSingleByte) {
  const char *src = "\xFF\xFF\xFF" "A";
  position_t pos = make_position(src);
  ASSERT_TRUE(position_next(&pos));
  EXPECT_EQ(pos.offset, src + 1) << "illegal byte recovery must consume exactly 1 byte";
  EXPECT_EQ(pos.column, 2u) << "illegal byte still increments the column";
  EXPECT_EQ(pos.line, 1u);
}

/**
 * Verifies position_next over the truncated 2-byte sequence "\xC3\x28"
 * (0xC3 expects a trail byte but meets '('): the first, illegal next
 * recovers by exactly 1 byte; the second next consumes '(' and the
 * column accumulates to 3.
 */
TEST_F(TestPosition, NextTruncatedSequenceRecoversPerByte) {
  const char *src = "\xC3\x28"; // 0xC3 + '(' — truncated sequence
  position_t pos = make_position(src);
  ASSERT_TRUE(position_next(&pos));
  EXPECT_EQ(pos.offset, src + 1) << "truncated sequence must recover per byte";
  EXPECT_EQ(pos.column, 2u);
  ASSERT_TRUE(position_next(&pos));
  EXPECT_EQ(pos.offset, src + 2) << "the '(' after the bad lead byte must be consumed";
  EXPECT_EQ(pos.column, 3u);
  EXPECT_EQ(pos.line, 1u);
}

/**
 * Verifies position_next over an illegal byte 0xFF immediately followed
 * by the valid char 'A': the recovery must not swallow 'A' — afterwards
 * peek decodes 'A' and next advances over it normally.
 */
TEST_F(TestPosition, NextIllegalDoesNotSkipFollowingValid) {
  const char *src = "\xFF" "A";
  position_t pos = make_position(src);
  ASSERT_TRUE(position_next(&pos));
  EXPECT_EQ(pos.offset, src + 1) << "recovery must not skip past the valid 'A'";
  EXPECT_EQ(position_peek(&pos), static_cast<int32_t>('A'));
  ASSERT_TRUE(position_next(&pos));
  EXPECT_EQ(pos.offset, src + 2);
  EXPECT_EQ(pos.column, 3u);
}

/**
 * Verifies position_next with the cursor at the NUL terminator (both
 * shapes: empty input and exhausted cursor) returns false and leaves the
 * cursor fully unmoved (offset/line/column unchanged).
 */
TEST_F(TestPosition, NextAtEofReturnsFalseAndKeepsCursor) {
  const char *src = "";
  position_t pos = make_position(src);
  ASSERT_FALSE(position_next(&pos)) << "next at the NUL terminator must report EOF";
  EXPECT_EQ(pos.offset, src) << "EOF next must not move the cursor";
  EXPECT_EQ(pos.line, 1u);
  EXPECT_EQ(pos.column, 1u);
  // Repeated calls keep returning false with the cursor still unmoved.
  ASSERT_FALSE(position_next(&pos));
  EXPECT_EQ(pos.offset, src);
  EXPECT_EQ(pos.line, 1u);
  EXPECT_EQ(pos.column, 1u);
}

/**
 * Verifies that after consuming all content, position_next at the end
 * keeps the cursor unmoved: the state after the failed call equals the
 * last state before exhaustion.
 */
TEST_F(TestPosition, NextKeepsCursorWhenExhaustedAfterContent) {
  const char *src = "a";
  position_t pos = make_position(src);
  ASSERT_TRUE(position_next(&pos));
  const position_t before = pos;
  ASSERT_FALSE(position_next(&pos));
  EXPECT_EQ(pos.offset, before.offset) << "exhausted next must not move the cursor";
  EXPECT_EQ(pos.line, before.line);
  EXPECT_EQ(pos.column, before.column);
}

/**
 * Verifies position_peek decodes the code point at the cursor with no
 * side effects: offset/line/column stay unchanged and repeated peeks
 * return the same value.
 */
TEST_F(TestPosition, PeekDecodesWithoutAdvancing) {
  const char *src = "\xE4\xB8\xAD"; // 中
  position_t pos = make_position(src);
  const position_t before = pos;
  EXPECT_EQ(position_peek(&pos), 0x4E2D) << "peek must decode the code point at the cursor";
  EXPECT_EQ(position_peek(&pos), 0x4E2D) << "repeated peek must be stable";
  EXPECT_EQ(pos.offset, before.offset);
  EXPECT_EQ(pos.line, before.line);
  EXPECT_EQ(pos.column, before.column);
}

/**
 * Verifies position_peek at the NUL terminator returns -1, and that the
 * EOF origin of the -1 is distinguishable via *offset=='\0'.
 */
TEST_F(TestPosition, PeekReturnsMinusOneAtEof) {
  const char *src = "";
  position_t pos = make_position(src);
  EXPECT_EQ(position_peek(&pos), -1);
  EXPECT_EQ(*pos.offset, '\0') << "EOF source of -1 must be distinguishable";
}

/**
 * Verifies position_peek over an illegal UTF-8 byte also returns -1, but
 * here *offset!='\0', keeping the illegal-sequence -1 distinguishable
 * from the EOF -1.
 */
TEST_F(TestPosition, PeekReturnsMinusOneOnIllegalByte) {
  const char *src = "\xFF";
  position_t pos = make_position(src);
  EXPECT_EQ(position_peek(&pos), -1);
  EXPECT_NE(*pos.offset, '\0')
      << "illegal-sequence -1 must not be mistaken for EOF";
}

/**
 * Verifies continuous advancement over the mixed input "a\n\r\n中" until
 * exhaustion: 4 successful nexts ('a', '\n', CRLF as one unit, 中), the
 * final state is line=3/column=2, and the following next returns false
 * and stops at the NUL terminator.
 */
TEST_F(TestPosition, NextOverMixedInputTracksLineColumn) {
  const std::string src = "a\n\r\n\xE4\xB8\xAD"; // a \n CRLF 中
  position_t pos = make_position(src.c_str());
  ASSERT_TRUE(position_next(&pos)); // a
  ASSERT_TRUE(position_next(&pos)); // \n
  ASSERT_TRUE(position_next(&pos)); // \r\n as one unit
  ASSERT_TRUE(position_next(&pos)); // 中
  EXPECT_EQ(pos.line, 3u) << "a\\n + CRLF = 2 line increments from line 1";
  EXPECT_EQ(pos.column, 2u) << "final CJK char is the first column of its line";
  ASSERT_FALSE(position_next(&pos));
  EXPECT_EQ(*pos.offset, '\0');
}

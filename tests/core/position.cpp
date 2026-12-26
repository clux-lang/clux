// Description: core position 单元测试（position_next / position_peek，
//              UTF-8 源码游标：字节偏移 + 1 基行/列）
// Create: 2026-12-26
#include "core/position.h"
#include <gtest/gtest.h>
#include <string>

// position 是借用 NUL 终结缓冲区的轻量值类型，测试直接用字符串字面量
// 构造游标；无需 panic 拦截（本模块不 panic）。
//
// 契约要点（与 include/core/position.h 的 Doxygen 注释一一对应）：
//   - position_next 消费一个码点：\n 或孤立 \r → line++/column=1；
//     \r\n 合并为一次 line++；其余码点 column++（多字节算 1 列）。
//   - 非法 UTF-8：恰好前进 1 字节且 column++（恢复不吞后续合法字节）。
//   - 到 NUL 返回 false 且游标不动。
//   - position_peek 不推进；-1 同时表示 EOF 与非法序列，调用方须先判
//     *offset=='\0' 区分（本文件用两个用例把该重载语义钉死）。
class TestPosition : public ::testing::Test {
protected:
  // 从 NUL 终结的源码构造 1 基行列的初始游标。
  static position_t make_position(const char *src) {
    position_t pos;
    pos.offset = src;
    pos.column = 1;
    pos.line = 1;
    return pos;
  }
};

/**
 * 场景: ASCII 字符 'A' 上执行 position_next
 * 预期: 返回 true，column 1→2，offset 前进 1 字节，line 不变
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
 * 场景: 2 字节 Latin-1 字符 é (U+00E9) 上执行 position_next
 * 预期: 返回 true，column 恰好 +1（码点计数而非字节），offset 前进 2 字节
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
 * 场景: 3 字节 CJK 字符「中」(U+4E2D) 上执行 position_next
 * 预期: column 恰好 +1，offset 前进 3 字节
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
 * 场景: 4 字节 astral 码点 U+1F600（emoji）上执行 position_next
 * 预期: column 恰好 +1，offset 前进 4 字节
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
 * 场景: 换行符 '\n' 上执行 position_next
 * 预期: line 1→2，column 重置为 1，offset 前进 1 字节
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
 * 场景: CRLF 序列 "\r\n" 上执行 position_next
 * 预期: 整对被一次消费：line 只 +1，column=1，offset 前进 2 字节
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
 * 场景: 输入末尾的孤立 '\r'（后跟 NUL）上执行 position_next
 * 预期: line 1→2，column=1，offset 前进 1 字节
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
 * 场景: '\r' 后跟普通字符 'A'（非 CRLF）
 * 预期: 视为孤立 '\r'：line 1→2，offset 只前进 1 字节（指向 'A'）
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
 * 场景: 非法 UTF-8 字节 0xFF 上执行 position_next
 * 预期: 恰好消费 1 字节且 column++（恢复游标留在坏序列内部）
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
 * 场景: 截断的 2 字节序列 "\xC3\x28"（0xC3 期望续字节但遇到 '('）
 * 预期: 第一次 next 非法恢复只前进 1 字节；第二次 next 消费 '('，
 *       column 累计到 3
 */
TEST_F(TestPosition, NextTruncatedSequenceRecoversPerByte) {
  const char *src = "\xC3\x28"; // 0xC3 + '(' — 截断序列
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
 * 场景: 非法字节 0xFF 后紧跟合法字符 'A'
 * 预期: 非法恢复不会吞掉 'A'：恢复后 peek 解码出 'A'，next 正常推进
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
 * 场景: 游标位于 NUL 终结符（空输入与耗尽两种形态）执行 position_next
 * 预期: 返回 false 且游标完全不动（offset/line/column 不变）
 */
TEST_F(TestPosition, NextAtEofReturnsFalseAndKeepsCursor) {
  const char *src = "";
  position_t pos = make_position(src);
  ASSERT_FALSE(position_next(&pos)) << "next at the NUL terminator must report EOF";
  EXPECT_EQ(pos.offset, src) << "EOF next must not move the cursor";
  EXPECT_EQ(pos.line, 1u);
  EXPECT_EQ(pos.column, 1u);
  // 重复调用仍然 false，游标依旧不动。
  ASSERT_FALSE(position_next(&pos));
  EXPECT_EQ(pos.offset, src);
  EXPECT_EQ(pos.line, 1u);
  EXPECT_EQ(pos.column, 1u);
}

/**
 * 场景: 连续消费到耗尽后，position_next 在末尾保持游标不动
 * 预期: 耗尽前的最后状态与耗尽调用后的状态一致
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
 * 场景: position_peek 解码当前码点
 * 预期: 返回码点值且无副作用：offset/line/column 不变，重复 peek 同值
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
 * 场景: position_peek 在 NUL 终结符上
 * 预期: 返回 -1，且可通过 *offset=='\0' 判定这是 EOF 来源的 -1
 */
TEST_F(TestPosition, PeekReturnsMinusOneAtEof) {
  const char *src = "";
  position_t pos = make_position(src);
  EXPECT_EQ(position_peek(&pos), -1);
  EXPECT_EQ(*pos.offset, '\0') << "EOF source of -1 must be distinguishable";
}

/**
 * 场景: position_peek 在非法 UTF-8 字节上
 * 预期: 同样返回 -1，但 *offset!='\0'，与 EOF 的 -1 重载可区分
 */
TEST_F(TestPosition, PeekReturnsMinusOneOnIllegalByte) {
  const char *src = "\xFF";
  position_t pos = make_position(src);
  EXPECT_EQ(position_peek(&pos), -1);
  EXPECT_NE(*pos.offset, '\0')
      << "illegal-sequence -1 must not be mistaken for EOF";
}

/**
 * 场景: 混合输入 "a\n\r\n中" 上连续推进至耗尽
 * 预期: 共 4 次成功 next（a、\n、\r\n 合并、中），终态 line=3、column=2，
 *       随后 next 返回 false 且停在 NUL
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

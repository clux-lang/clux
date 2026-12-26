// Description: core location 单元测试（location_get / location_is，
//              半开字节区间 [begin, end) 的提取与字节级比较）
// Create: 2026-12-26
#include "core/allocator.h"
#include "core/location.h"
#include "core/panic.h"
#include "core/panic_test_util.h"
#include <cstring>
#include <gtest/gtest.h>
#include <string>

// location 是借用 NUL 终结缓冲区的轻量值类型，测试直接用字符串字面量
// 构造区间端点。allocator 用计数 hook 注入，用于验证：
//   - location_get 的分配请求尺寸（len + 1）；
//   - 每个用例结束时活跃分配归零（TearDown 统一防泄漏检查）。
//
// 契约要点（与 include/core/location.h 的 Doxygen 注释一一对应）：
//   - location_get 按字节复制：不校验/不转码 UTF-8，非法字节原样进结果；
//     空 range 得 ""；前置条件 begin.offset <= end.offset；OOM 走 panic。
//   - location_is 字节级比较：等价 strcmp(location_get)==0 但零分配；
//     空 range 仅匹配 ""；无 UTF-8 感知。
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

  // 构造借用 src 的半开区间 [begin_idx, end_idx)，端点携带 filename/行列。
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
 * 场景: ASCII 源码 "let x = 1;" 的子区间 "x" 上执行 location_get
 * 预期: 返回独立于源缓冲区的 "x" 副本，allocator_free 后指针置空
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
 * 场景: begin==end 的退化空 range 上执行 location_get
 * 预期: 返回 ""，且分配请求尺寸恰为 1（仅 NUL 终结符）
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
 * 场景: 含 3 字节 CJK 字符的源码 "a中b" 中跨 "中b" 的区间（从多字节
 *       字符首字节起、跨到 ASCII 字符）上执行 location_get
 * 预期: 4 个字节按原样复制（UTF-8 不转码不校验），结果 NUL 终结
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
 * 场景: 含非法 UTF-8 字节 0xFF 0xFE 的区间上执行 location_get
 * 预期: 非法字节原样复制进结果，不校验不丢弃，且仍正确 NUL 终结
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
 * 场景: 长度 5 的 ASCII 区间上执行 location_get
 * 预期: 底层分配请求尺寸恰为 6（区间长度 + NUL 终结符 1 字节）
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
 * 场景: 底层 alloc hook 返回 NULL（OOM）时执行 location_get
 * 预期: panic("out of memory")，由 allocator_alloc 契约传播
 */
TEST_F(TestLocation, GetOutOfMemoryPanics) {
  const char *src = "abc";
  location_t loc = make_range(src, 0, 3, "demo.clux", 1, 1);
  // 先在 alloc hook 正常时建好 allocator，再打开失败开关：否则
  // create_allocator 自身的结构体分配就会先一步 panic，走不进 try。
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
 * 场景: location_get 执行前后检查 location_t 的契约字段
 * 预期: filename 指针与两端点行列字段保持原值（get 只读不写借用区间）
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
 * 场景: 源码 "x if y" 的区间 "if" 与字符串 "if" 比较
 * 预期: location_is 返回 true（字节级精确匹配，且零分配）
 */
TEST_F(TestLocation, IsExactMatchReturnsTrue) {
  const char *src = "x if y";
  location_t loc = make_range(src, 2, 4, "demo.clux", 1, 3);
  EXPECT_TRUE(location_is(&loc, "if"));
  EXPECT_EQ(TestLocation::_alloc_count, 0u)
      << "location_is is the zero-allocation path";
}

/**
 * 场景: 区间 "ab" 与首字节就不同的字符串 "ax" 比较
 * 预期: location_is 返回 false（循环内首次不等即退出）
 */
TEST_F(TestLocation, IsMismatchInsideRangeReturnsFalse) {
  const char *src = "ab";
  location_t loc = make_range(src, 0, 2, "demo.clux", 1, 1);
  EXPECT_FALSE(location_is(&loc, "ax"));
}

/**
 * 场景: 区间 "ab" 与更长的字符串 "abc" 比较
 * 预期: location_is 返回 false（range 耗尽后 str 仍有剩余字节）
 */
TEST_F(TestLocation, IsStrLongerThanRangeReturnsFalse) {
  const char *src = "ab";
  location_t loc = make_range(src, 0, 2, "demo.clux", 1, 1);
  EXPECT_FALSE(location_is(&loc, "abc"));
}

/**
 * 场景: 区间 "abc" 与更短的字符串 "ab" 比较
 * 预期: location_is 返回 false（第三个字节 a'c' 对上 str 的终结符 NUL）
 */
TEST_F(TestLocation, IsStrShorterThanRangeReturnsFalse) {
  const char *src = "abc";
  location_t loc = make_range(src, 0, 3, "demo.clux", 1, 1);
  EXPECT_FALSE(location_is(&loc, "ab"));
}

/**
 * 场景: begin==end 的空 range 分别与 "" 和 "a" 比较
 * 预期: 仅匹配 ""；任何非空 str 都不匹配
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
 * 场景: "中"(U+4E2D) 的 3 字节区间与等价 UTF-8 字面量及尾字节差异的
 *       字面量比较
 * 预期: 字节级相等返回 true；尾字节不同返回 false（无 UTF-8 语义感知）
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

/* test_cluxrt.cpp——cluxrt 契约测试（cbe M2-5，D6）。

   cluxrt 定义产物侧唯一的 C main，不能链接进 clux_test 自身
   （与 gtest 测试进程的 main 冲突），运行期行为验证归 M2-6
   （两模块入口链接场景）与 M2-7（conformance 双通道）的端到端
   批次。本文件固化 cluxrt 的**源文本契约**：
   - C main 定义仅 cluxrt.c 一处（grep int main( 恰一）；
   - cluxrt.h 声明固定名入口跳板与 panic/assert/越界/optional 面；
   - panic 通道语义化消息 + 非零退出码（exit(70)），确定性失败。
   CMake 的 cluxrt 静态库目标保证每次构建都以项目严格警告集编译
   cluxrt.c（MSVC /W4、GCC/Clang -Wall -Wextra -Wpedantic）。 */
#include <gtest/gtest.h>

#include <fstream>
#include <sstream>
#include <string>

namespace {

std::string read_source(const std::string &rel) {
  std::ifstream in(std::string(CLUX_SOURCE_DIR) + "/" + rel);
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

size_t count_of(const std::string &text, const std::string &needle) {
  size_t count = 0;
  for (size_t pos = text.find(needle); pos != std::string::npos;
       pos = text.find(needle, pos + needle.size())) {
    count++;
  }
  return count;
}

} // namespace

/* D6：C main 定义仅 cluxrt.c 一处——整个产物链（cluxrt.c + 生成
   .c/.h）中 main 的定义权归 cluxrt；clux 侧 main 转写为模块前缀名。 */
TEST(CluxRtTest, CMainDefinedExactlyOnce) {
  std::string rt = read_source("runtime/cluxrt.c");
  EXPECT_FALSE(rt.empty());
  EXPECT_EQ(count_of(rt, "int main("), 1u);
}

/* cluxrt.h 接口契约面：固定名入口跳板 + panic/assert + 越界检查 +
   optional 判别辅助。签名漂移在此测试暴露（生成代码 M2-6 接线）。 */
TEST(CluxRtTest, HeaderDeclaresContractSurface) {
  std::string h = read_source("runtime/cluxrt.h");
  ASSERT_FALSE(h.empty());
  EXPECT_NE(h.find("int32_t cluxrt_entry(cluxrt_env_t *env);"),
            std::string::npos);
  EXPECT_NE(h.find("void cluxrt_panic(const char *msg);"), std::string::npos);
  EXPECT_NE(h.find("void cluxrt_assert(bool cond, const char *msg);"),
            std::string::npos);
  EXPECT_NE(h.find("size_t cluxrt_check_index(size_t len, size_t index);"),
            std::string::npos);
  EXPECT_NE(
      h.find(
          "size_t cluxrt_check_slice(size_t len, size_t start, size_t end);"),
      std::string::npos);
  EXPECT_NE(h.find("void cluxrt_check_opt(bool has, const char *msg);"),
            std::string::npos);
}

/* panic 通道：语义化消息前缀 + 非零退出码（70），exit 确定性终止
   （非 abort 非 UB）。 */
TEST(CluxRtTest, PanicIsSemanticAndNonZeroExit) {
  std::string rt = read_source("runtime/cluxrt.c");
  ASSERT_FALSE(rt.empty());
  EXPECT_NE(rt.find("clux panic: "), std::string::npos);
  EXPECT_NE(rt.find("#define CLUXRT_PANIC_EXIT 70"), std::string::npos);
  EXPECT_NE(rt.find("exit(CLUXRT_PANIC_EXIT)"), std::string::npos);
}

/* main 转发形态（T2.2b env ABI）：main 创建 env（argc/argv 装载）→
   固定名跳板 cluxrt_entry(env) → destroy → 返回值透传（i32 → int 退出
   码）。env 创建失败走 panic 通道。 */
TEST(CluxRtTest, MainForwardsThroughFixedEntryTrampoline) {
  std::string rt = read_source("runtime/cluxrt.c");
  ASSERT_FALSE(rt.empty());
  EXPECT_NE(rt.find("cluxrt_env_t *env =\n"
                    "      cluxrt_env_create((int32_t)argc, "
                    "(const char *const *)argv);"),
            std::string::npos);
  EXPECT_NE(rt.find("int32_t rc = cluxrt_entry(env);"), std::string::npos);
  EXPECT_NE(rt.find("cluxrt_env_destroy(env);"), std::string::npos);
  EXPECT_NE(rt.find("return (int)rc;"), std::string::npos);
}

/* cluxrt 不依赖任何生成侧/源码树路径——可移植 C11 独立编译单元。 */
TEST(CluxRtTest, RuntimeIsSelfContained) {
  std::string rt = read_source("runtime/cluxrt.c");
  ASSERT_FALSE(rt.empty());
  EXPECT_NE(rt.find("#include \"cluxrt.h\"\n"),
            std::string::npos); // 只随附 cluxrt.h
  EXPECT_EQ(rt.find("../"), std::string::npos);
  EXPECT_EQ(rt.find("src/"), std::string::npos);
}

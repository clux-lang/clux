// Description: core panic 单元测试（panic_set_hook / panic）
// Create: 2026-12-26
#include "core/panic.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <gtest/gtest.h>
#include <iterator>
#include <string>

namespace {

// 记录型 hook：捕获消息内容、入参指针身份与调用次数。
// 死亡测试子进程会重新执行本二进制，函数内 static 各进程独立初始化。
struct HookRecorder {
  std::string last_msg;
  const char *last_ptr = nullptr;
  int calls = 0;

  static HookRecorder &instance() {
    static HookRecorder recorder;
    return recorder;
  }
  static void hook(const char *msg) {
    HookRecorder &recorder = instance();
    recorder.last_msg = msg;
    recorder.last_ptr = msg;
    ++recorder.calls;
  }
};

// 静默 hook：仅用于死亡测试子进程，验证 hook 模式不写 stderr、不退出。
void silent_hook(const char *) {}

} // namespace

class TestPanic : public ::testing::Test {
protected:
  void SetUp() override {
    HookRecorder &recorder = HookRecorder::instance();
    recorder.last_msg.clear();
    recorder.last_ptr = nullptr;
    recorder.calls = 0;
    panic_set_hook(nullptr);
  }
  void TearDown() override { panic_set_hook(nullptr); }
};

/**
 * 场景: 安装 hook 后调用 panic
 * 预期: panic 正常返回（后续语句继续执行），hook 收到完整消息
 */
TEST_F(TestPanic, HookModeCapturesMessageAndReturnsNormally) {
  panic_set_hook(HookRecorder::hook);
  panic("boom-in-hook");
  // 到达此处即证明 hook 模式下 panic 未终止进程。
  const HookRecorder &recorder = HookRecorder::instance();
  EXPECT_EQ(recorder.calls, 1);
  EXPECT_EQ(recorder.last_msg, "boom-in-hook");
}

/**
 * 场景: hook 模式下消息指针按值透传
 * 预期: hook 收到的指针与调用方传入 panic 的指针恒等（消息不拷贝、不改写）
 */
TEST_F(TestPanic, HookModeReceivesCallerPointer) {
  static const char kMsg[] = "identity-probe";
  const char *const sent = kMsg;
  panic_set_hook(HookRecorder::hook);
  panic(sent);
  EXPECT_EQ(HookRecorder::instance().last_ptr, sent);
}

/**
 * 场景: hook 跨多次 panic 调用持续生效
 * 预期: 每次调用都触达 hook，消息为最新一次的内容
 */
TEST_F(TestPanic, HookStaysInstalledAcrossCalls) {
  panic_set_hook(HookRecorder::hook);
  panic("first");
  panic("second");
  panic("third");
  const HookRecorder &recorder = HookRecorder::instance();
  EXPECT_EQ(recorder.calls, 3);
  EXPECT_EQ(recorder.last_msg, "third")
      << "hook must observe the latest message";
}

/**
 * 场景: 二次 panic_set_hook 覆盖既有 hook
 * 预期: 仅最新 hook 被调用，旧 hook 不再触发
 */
TEST_F(TestPanic, HookReplacementLastHookWins) {
  panic_set_hook(HookRecorder::hook);
  panic("before-replace");
  ASSERT_EQ(HookRecorder::instance().calls, 1);
  panic_set_hook(silent_hook);
  panic("after-replace");
  EXPECT_EQ(HookRecorder::instance().calls, 1)
      << "replaced hook must no longer be invoked";
}

// ---------------------------------------------------------------------------
// 死亡测试：默认终止路径（无 hook：stderr 输出 + exit 70）只能在子进程中
// 验证，绝不可让 panic 在测试进程内触发 exit(70)。套件名含 "DeathTest"，
// gtest 会将其提前执行以规避线程/资源干扰。
// ---------------------------------------------------------------------------
class TestPanicDeath : public ::testing::Test {
protected:
  void TearDown() override { panic_set_hook(nullptr); }
};

// 读取死亡测试子进程落盘的 stderr 捕获文件全部内容。
static std::string ReadCapturedStderr(const char *path) {
  std::ifstream err_file(path);
  return std::string(std::istreambuf_iterator<char>(err_file),
                     std::istreambuf_iterator<char>());
}

/**
 * 场景: panic_set_hook(NULL) 卸载 hook 后调用 panic
 * 预期: 恢复默认终止路径，进程以退出码 70 结束，stderr 含消息
 */
TEST_F(TestPanicDeath, UninstallRestoresDefaultTermination) {
  EXPECT_EXIT({
    panic_set_hook(silent_hook);
    panic_set_hook(nullptr);
    panic("uninstalled-must-exit");
  },
              testing::ExitedWithCode(70), "uninstalled-must-exit");
}

/**
 * 场景: 无 hook 时调用 panic（默认路径）
 * 预期: 进程以退出码 70（EX_SOFTWARE）结束，消息写入 stderr
 */
TEST_F(TestPanicDeath, DefaultPathExitsWithCode70AndWritesMessageToStderr) {
  EXPECT_EXIT(panic("boom"), testing::ExitedWithCode(70), "boom");
}

/**
 * 场景: 默认路径下消息后追加换行
 * 预期: stderr 捕获文件内容恰为 "nl\n"（fputs 消息 + fputc 换行），
 *       进程退出码 70
 */
TEST_F(TestPanicDeath, DefaultPathAppendsTrailingNewline) {
  const char *const path = CLUX_TEST_TMP_DIR "/panic_default_newline.txt";
  EXPECT_EXIT({
    if (std::freopen(path, "w", stderr) == nullptr) {
      std::_Exit(2);
    }
    panic("nl");
  },
              testing::ExitedWithCode(70), "");
  const std::string content = ReadCapturedStderr(path);
  EXPECT_EQ(content, "nl\n")
      << "default path must write the message followed by exactly one newline";
}

/**
 * 场景: hook 模式下调用 panic
 * 预期: 不写任何内容到 stderr，不触发 exit(70)，panic 返回后正常走到
 *       显式 _Exit(0)
 */
TEST_F(TestPanicDeath, HookModeSilentNoStderrAndNoExit) {
  const char *const path = CLUX_TEST_TMP_DIR "/panic_hook_silence.txt";
  EXPECT_EXIT({
    if (std::freopen(path, "w", stderr) == nullptr) {
      std::_Exit(2);
    }
    panic_set_hook(silent_hook);
    panic("hook-mode-silence");
    // 到达此处证明 hook 模式下 panic 正常返回、未终止进程。
    std::fflush(stderr);
    std::_Exit(0);
  },
              testing::ExitedWithCode(0), "");
  const std::string content = ReadCapturedStderr(path);
  EXPECT_EQ(content, "") << "hook mode must not write anything to stderr";
}

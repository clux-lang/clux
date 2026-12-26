// Description: Unit tests for the core panic module
//              (panic_set_hook / panic).
// Create: 2026-12-26
#include "core/panic.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <gtest/gtest.h>
#include <iterator>
#include <string>

namespace {

// Recording hook: captures the message content, the argument pointer
// identity and the call count. Death-test subprocesses re-execute this
// binary, so the function-local statics are initialized per process.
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

// Silent hook: used only in death-test subprocesses to verify the hook
// mode writes nothing to stderr and does not exit.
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
 * Verifies that with a hook installed, panic returns normally (execution
 * continues past the call) and the hook receives the full message.
 */
TEST_F(TestPanic, HookModeCapturesMessageAndReturnsNormally) {
  panic_set_hook(HookRecorder::hook);
  panic("boom-in-hook");
  // Reaching this point proves panic did not terminate the process in
  // hook mode.
  const HookRecorder &recorder = HookRecorder::instance();
  EXPECT_EQ(recorder.calls, 1);
  EXPECT_EQ(recorder.last_msg, "boom-in-hook");
}

/**
 * Verifies the message pointer is passed through by value in hook mode:
 * the pointer the hook receives is identical to the one handed to panic
 * (no copy, no rewrite of the message).
 */
TEST_F(TestPanic, HookModeReceivesCallerPointer) {
  static const char kMsg[] = "identity-probe";
  const char *const sent = kMsg;
  panic_set_hook(HookRecorder::hook);
  panic(sent);
  EXPECT_EQ(HookRecorder::instance().last_ptr, sent);
}

/**
 * Verifies the hook stays installed across multiple panic calls: every
 * call reaches it, and the recorded message is the latest one.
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
 * Verifies a second panic_set_hook replaces the previous hook: only the
 * latest hook is invoked and the old one is never reached again.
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
// Death tests: the default termination path (no hook: stderr output +
// exit 70) can only be verified in a subprocess — panic must never be
// allowed to trigger exit(70) inside the test process. The suite name
// contains "DeathTest" so gtest runs it first, avoiding thread/resource
// interference.
// ---------------------------------------------------------------------------
class TestPanicDeath : public ::testing::Test {
protected:
  void TearDown() override { panic_set_hook(nullptr); }
};

// Reads the whole stderr capture file written by a death-test
// subprocess.
static std::string ReadCapturedStderr(const char *path) {
  std::ifstream err_file(path);
  return std::string(std::istreambuf_iterator<char>(err_file),
                     std::istreambuf_iterator<char>());
}

/**
 * Verifies that after panic_set_hook(NULL) uninstalls the hook, panic
 * restores the default termination path: the process exits with code 70
 * and stderr contains the message.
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
 * Verifies the default path (no hook installed): the process exits with
 * code 70 (EX_SOFTWARE) and the message is written to stderr.
 */
TEST_F(TestPanicDeath, DefaultPathExitsWithCode70AndWritesMessageToStderr) {
  EXPECT_EXIT(panic("boom"), testing::ExitedWithCode(70), "boom");
}

/**
 * Verifies the default path appends a newline after the message: the
 * captured stderr file contains exactly "nl\n" (fputs of the message +
 * fputc of the newline), and the process exits with code 70.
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
 * Verifies that in hook mode panic writes nothing to stderr and does not
 * trigger exit(70): panic returns normally and execution proceeds to the
 * explicit _Exit(0).
 */
TEST_F(TestPanicDeath, HookModeSilentNoStderrAndNoExit) {
  const char *const path = CLUX_TEST_TMP_DIR "/panic_hook_silence.txt";
  EXPECT_EXIT({
    if (std::freopen(path, "w", stderr) == nullptr) {
      std::_Exit(2);
    }
    panic_set_hook(silent_hook);
    panic("hook-mode-silence");
    // Reaching this point proves panic returned normally in hook mode
    // without terminating the process.
    std::fflush(stderr);
    std::_Exit(0);
  },
              testing::ExitedWithCode(0), "");
  const std::string content = ReadCapturedStderr(path);
  EXPECT_EQ(content, "") << "hook mode must not write anything to stderr";
}

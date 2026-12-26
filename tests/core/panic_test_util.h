// Description: panic 拦截共享工具（提取自 tests/core/allocator.cpp）。
//              panic() 在 hook 模式下仅回调并正常返回，本工具用 C++ 异常
//              穿越 C 帧捕获 panic 消息：Windows x64 下异常展开基于表驱动，
//              可安全跳过中间 C 帧回到测试用例。供 tests/core 各单测复用。
// Create: 2026-12-26
#pragma once

#include "core/panic.h"

#include <string>

namespace clux_test {

// hook 模式下 panic() 的可捕获信号：携带 panic 的完整消息。
struct PanicSignal {
  std::string msg;
};

// 直接用作 panic_set_hook 的 hook：捕获消息后以异常抛出，
// 阻断 panic 调用点之后通常已处于损坏状态的执行路径。
inline void panic_capture_throw(const char *msg) { throw PanicSignal{msg}; }

} // namespace clux_test

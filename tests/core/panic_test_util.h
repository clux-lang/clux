// Description: Shared panic-interception utilities (extracted from
//              tests/core/allocator.cpp). In hook mode panic() merely
//              invokes the hook and returns normally; this helper
//              captures the panic message by throwing a C++ exception
//              through the intermediate C frames: on Windows x64 the
//              table-driven unwinder can safely skip them and land back
//              in the test case. Reused by the tests under tests/core.
// Create: 2026-12-26
#pragma once

#include "core/panic.h"

#include <string>

namespace clux_test {

// Catchable signal for a panic() raised in hook mode: carries the full
// panic message.
struct PanicSignal {
  std::string msg;
};

// Used directly as a panic_set_hook hook: captures the message and
// throws, aborting the usually already-corrupted execution path that
// would follow the panic call site.
inline void panic_capture_throw(const char *msg) { throw PanicSignal{msg}; }

} // namespace clux_test

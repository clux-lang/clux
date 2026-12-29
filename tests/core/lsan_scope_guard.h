// Description: RAII scope guard that temporarily excludes allocations
//              from LeakSanitizer leak tracking.
//
// clux panic semantics are abort-like: once allocator_alloc panics with
// "out of memory", the caller never receives the partially built object
// and the semi-finished allocations are intentionally NOT reclaimed.
// LSan cannot know this is by design and reports those blocks as leaks
// at process exit. Tests that exercise the panic-on-OOM path wrap ONLY
// the allocation-triggering scope in LsanDisabledScope; every other
// allocation in the process stays fully leak-checked.
// Create: 2026-12-29
#ifndef CLUX_TEST_LSAN_SCOPE_GUARD_H
#define CLUX_TEST_LSAN_SCOPE_GUARD_H

#if defined(__has_feature)
#  if __has_feature(address_sanitizer)
// LSan is part of the ASan runtime; the interface header is available
// whenever ASan is compiled in.
#    define CLUX_TEST_LSAN_AVAILABLE 1
#    include <sanitizer/lsan_interface.h>
#  endif
#endif

namespace clux_test {

// Disables LSan tracking for allocations made while the guard is alive.
// No-op on builds without ASan (MSVC/clang-cl, unsanitized GCC/clang).
class LsanDisabledScope {
 public:
  LsanDisabledScope() {
#ifdef CLUX_TEST_LSAN_AVAILABLE
    __lsan_disable();
#endif
  }

  ~LsanDisabledScope() {
#ifdef CLUX_TEST_LSAN_AVAILABLE
    __lsan_enable();
#endif
  }

  LsanDisabledScope(const LsanDisabledScope &) = delete;
  LsanDisabledScope &operator=(const LsanDisabledScope &) = delete;
};

} // namespace clux_test

#endif // CLUX_TEST_LSAN_SCOPE_GUARD_H

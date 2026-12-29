// Description: ASan runtime defaults for the test binary.
//
// OOM-injection tests deliberately request near-SIZE_MAX allocations and
// expect the allocator to return NULL so the production code panics with
// "out of memory". stock ASan aborts the whole process on such requests
// ("allocation-size-too-big") before NULL can ever be returned, so the
// default options switch ASan to return NULL instead (mirroring the
// non-ASan behavior of malloc). LeakSanitizer stays fully enabled; leaks
// on the intentional panic paths are scoped off per-test instead (see
// core/lsan_scope_guard.h).
//
// On non-ASan builds (MSVC/clang-cl on Windows, plain GCC/clang without
// -fsanitize=address) this TU compiles to nothing.
// Create: 2026-12-29
#if defined(__has_feature)
#  if __has_feature(address_sanitizer)
// Consulted by the ASan runtime at startup; must have C linkage.
extern "C" const char *__asan_default_options(void) {
  // Return NULL for oversized allocations instead of hard-aborting, so
  // the OOM-injection tests can exercise the panic("out of memory") path
  // exactly like a non-ASan build.
  return "allocator_may_return_null=1";
}
#  endif
#endif

// Placeholder keeping this TU non-empty on non-ASan builds so no
// toolchain emits an unused/empty translation unit diagnostic.
namespace asan_options_detail {
struct AsanOptionsTuMarker {};
} // namespace asan_options_detail

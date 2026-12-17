#include "main.h"
#include "runtime/cluxrt.h"
#include "src/helper.h"
extern int32_t printf(const char *fmt, ...);
int32_t fc0ecd69_main(clux_slice_str args) {
  (void)args;
  (void)(printf("clux ffi: str=%s num=%d\n", "printf", 42));
  return 0;
}

int32_t cluxrt_entry(int32_t argc, const char *const *argv) {
  clux_slice_str args = {(const char **)argv, (size_t)argc};
  return fc0ecd69_main(args);
}

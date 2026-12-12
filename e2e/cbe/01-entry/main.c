#include "main.h"
#include "runtime/cluxrt.h"
int32_t fc0ecd69_main(clux_slice_str args) {
  (void)args;
  return 42;
}

int32_t cluxrt_entry(int32_t argc, const char *const *argv) {
  clux_slice_str args = {(const char **)argv, (size_t)argc};
  return fc0ecd69_main(args);
}

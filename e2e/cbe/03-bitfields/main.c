#include "main.h"
#include "runtime/cluxrt.h"
typedef struct {
  uint32_t a: 3;
  uint32_t b: 5;
} fc0ecd69_Flags;

int32_t fc0ecd69_main(clux_slice_str args) {
  (void)args;
  fc0ecd69_Flags f = {.a = 1, .b = 2};
  f.a = 5;
  uint32_t total = f.a + f.b;
  return (int32_t)(total);
}

int32_t cluxrt_entry(int32_t argc, const char *const *argv) {
  clux_slice_str args = {(const char **)argv, (size_t)argc};
  return fc0ecd69_main(args);
}

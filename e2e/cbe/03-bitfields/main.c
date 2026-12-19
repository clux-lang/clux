#include "src/main.h"
#include "runtime/cluxrt.h"
typedef struct {
  uint32_t a: 3;
  uint32_t b: 5;
} fc0ecd69_Flags;

/* orig: main */
int32_t fc0ecd69_main(cluxrt_env_t *clux_env, clux_slice_str args) {
  (void)clux_env;
  (void)args;
  fc0ecd69_Flags f = {.a = 1, .b = 2};
  f.a = 5;
  uint32_t total = f.a + f.b;
  return (int32_t)(total);
}

int32_t cluxrt_entry(cluxrt_env_t *env) {
  clux_slice_str args = {(const char **)cluxrt_env_argv(env), (size_t)cluxrt_env_argc(env)};
  return fc0ecd69_main(env, args);
}

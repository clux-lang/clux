#include "src/main.h"
#include "runtime/cluxrt.h"
extern int32_t printf(const char *fmt, ...);

static int32_t fc0ecd69_decorated = 42;
/* orig: main */
int32_t fc0ecd69_main(cluxrt_env_t *clux_env, clux_slice_str args) {
  (void)clux_env;
  (void)args;
  (void)(printf("decorated=%d\n", fc0ecd69_decorated));
  return 0;
}

int32_t cluxrt_entry(cluxrt_env_t *env) {
  clux_slice_str args = {(const char **)cluxrt_env_argv(env), (size_t)cluxrt_env_argc(env)};
  return fc0ecd69_main(env, args);
}

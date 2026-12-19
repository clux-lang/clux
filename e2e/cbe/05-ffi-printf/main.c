#include "src/main.h"
#include "runtime/cluxrt.h"
#include "src/helper.h"
extern int32_t printf(const char *fmt, ...);
/* orig: main */
int32_t fc0ecd69_main(cluxrt_env_t *clux_env, clux_slice_str args) {
  (void)clux_env;
  (void)args;
  (void)(printf("clux ffi: str=%s num=%d\n", "printf", 42));
  return 0;
}

int32_t cluxrt_entry(cluxrt_env_t *env) {
  clux_slice_str args = {(const char **)cluxrt_env_argv(env), (size_t)cluxrt_env_argc(env)};
  return fc0ecd69_main(env, args);
}

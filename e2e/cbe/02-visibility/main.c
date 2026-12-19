#include "src/main.h"
#include "runtime/cluxrt.h"
typedef struct fc0ecd69__closure_1 fc0ecd69__closure_1;
typedef int32_t (*clux_fn_i32_ptr_fc0ecd69__closure_1)(cluxrt_env_t *, fc0ecd69__closure_1 *);

struct fc0ecd69__closure_1 {
  clux_fn_i32_ptr_fc0ecd69__closure_1 $callee;
};


/* Forward declarations for non-export functions (synthesized on the output side, not fed back into the parser). */
static int32_t fc0ecd69_helper(cluxrt_env_t *clux_env, fc0ecd69__closure_1 *$env);
static fc0ecd69__closure_1 fc0ecd69_helper_m = {.$callee = fc0ecd69_helper};
/* orig: main */
int32_t fc0ecd69_main(cluxrt_env_t *clux_env, clux_slice_str args) {
  (void)args;
  return fc0ecd69_helper_m.$callee(clux_env, &(fc0ecd69_helper_m));
}

/* orig: helper */
static int32_t fc0ecd69_helper(cluxrt_env_t *clux_env, fc0ecd69__closure_1 *$env) {
  (void)clux_env;
  (void)$env;
  return 7;
}

int32_t cluxrt_entry(cluxrt_env_t *env) {
  clux_slice_str args = {(const char **)cluxrt_env_argv(env), (size_t)cluxrt_env_argc(env)};
  return fc0ecd69_main(env, args);
}

#include "src/main.h"
#include "runtime/cluxrt.h"
typedef struct fc0ecd69__closure_1 fc0ecd69__closure_1;
typedef struct fc0ecd69__closure_2 fc0ecd69__closure_2;
typedef uint64_t (*clux_fn_u64_ptr_fc0ecd69__closure_1_str_i32_i32)(cluxrt_env_t *, fc0ecd69__closure_1 *, const char *, int32_t, int32_t);

typedef int32_t (*clux_fn_i32_ptr_fc0ecd69__closure_2_i32_i32)(cluxrt_env_t *, fc0ecd69__closure_2 *, int32_t, int32_t);

struct fc0ecd69__closure_1 {
  clux_fn_u64_ptr_fc0ecd69__closure_1_str_i32_i32 $callee;
};

struct fc0ecd69__closure_2 {
  clux_fn_i32_ptr_fc0ecd69__closure_2_i32_i32 $callee;
};

extern int32_t printf(const char *fmt, ...);

/* Forward declarations for non-export functions (synthesized on the output side, not fed back into the parser). */
static uint64_t fc0ecd69_pack_count_i32_i32(cluxrt_env_t *clux_env, fc0ecd69__closure_1 *$env, const char *tag, int32_t args$0, int32_t args$1);
static int32_t fc0ecd69_pack_first_i32_i32(cluxrt_env_t *clux_env, fc0ecd69__closure_2 *$env, int32_t args$0, int32_t args$1);
static fc0ecd69__closure_1 fc0ecd69_pack_count_i32_i32_m = {.$callee = fc0ecd69_pack_count_i32_i32};
static fc0ecd69__closure_2 fc0ecd69_pack_first_i32_i32_m = {.$callee = fc0ecd69_pack_first_i32_i32};
/* orig: main */
int32_t fc0ecd69_main(cluxrt_env_t *clux_env, clux_slice_str args) {
  (void)args;
  uint64_t n = fc0ecd69_pack_count_i32_i32_m.$callee(clux_env, &(fc0ecd69_pack_count_i32_i32_m), "t", 1, 2);
  int32_t f = fc0ecd69_pack_first_i32_i32_m.$callee(clux_env, &(fc0ecd69_pack_first_i32_i32_m), 7, 8);
  (void)(printf("pack count=%d first=%d\n", (int32_t)(n), f));
  return 0;
}

/* orig: pack_count */
static uint64_t fc0ecd69_pack_count_i32_i32(cluxrt_env_t *clux_env, fc0ecd69__closure_1 *$env, const char *tag, int32_t args$0, int32_t args$1) {
  (void)clux_env;
  (void)$env;
  (void)tag;
  (void)args$0;
  (void)args$1;
  return 2;
}

/* orig: pack_first */
static int32_t fc0ecd69_pack_first_i32_i32(cluxrt_env_t *clux_env, fc0ecd69__closure_2 *$env, int32_t args$0, int32_t args$1) {
  (void)clux_env;
  (void)$env;
  (void)args$1;
  return args$0;
}

int32_t cluxrt_entry(cluxrt_env_t *env) {
  clux_slice_str args = {(const char **)cluxrt_env_argv(env), (size_t)cluxrt_env_argc(env)};
  return fc0ecd69_main(env, args);
}

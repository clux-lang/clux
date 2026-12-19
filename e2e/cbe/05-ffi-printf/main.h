#ifndef _MAIN_H
#define _MAIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "runtime/cluxrt.h"

#include "src/helper.h"

typedef struct clux_slice_str {
  const char **ptr;
  size_t len;
} clux_slice_str;

/* orig: main */
int32_t fc0ecd69_main(cluxrt_env_t *clux_env, clux_slice_str args);

#endif /* _MAIN_H */

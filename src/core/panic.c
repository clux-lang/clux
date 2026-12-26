#include "core/panic.h"
#include <corecrt_io.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static panic_hook_fn_t g_hook = NULL;
#define PANIC_EXIT_CODE 70
void panic_set_hook(panic_hook_fn_t hook) { g_hook = hook; }
void panic(const char *msg) {
  if (g_hook) {
    g_hook(msg);
  } else {
#ifdef _WIN32
    _write(_fileno(stderr), msg, strlen(msg));
#else
    write(stderr, msg, strlen(msg));
#endif
    exit(PANIC_EXIT_CODE);
  }
}
#include "core/panic.h"
#include <stdio.h>
#include <stdlib.h>

static panic_hook_fn_t g_hook = NULL;

/* Exit code 70 mirrors EX_SOFTWARE from sysexits.h: an internal
   software fault, as opposed to bad input (EX_USAGE) or an exhausted
   system resource (EX_OSERR). */
#define PANIC_EXIT_CODE 70

void panic_set_hook(panic_hook_fn_t hook) { g_hook = hook; }

void panic(const char *msg) {
  if (g_hook) {
    /* Hook mode: delegate and return. Control flow from here on is
       the hook's responsibility; see the contract in panic.h. */
    g_hook(msg);
    return;
  }
  /* stdout/stderr are flushed by exit(); stderr is unbuffered by
     default anyway. fputs is used instead of raw write(2)/_write so
     the same code builds on MSVC, MinGW, and POSIX alike. */
  fputs(msg, stderr);
  fputc('\n', stderr);
  exit(PANIC_EXIT_CODE);
}

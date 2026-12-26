#ifndef _H_CORE_PANIC_
#define _H_CORE_PANIC_
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef void (*panic_hook_fn_t)(const char *msg);
void panic_set_hook(panic_hook_fn_t hook);
void panic(const char *msg);
#ifdef __cplusplus
}
#endif
#endif

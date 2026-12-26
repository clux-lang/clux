#ifndef _H_CORE_PANIC_
#define _H_CORE_PANIC_
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file panic.h
 * @brief Fatal, unrecoverable error reporting.
 *
 * `panic()` is the terminal error path for invariants that are broken
 * beyond recovery (e.g. out of memory, missing mandatory hooks). It is
 * *not* a general error-handling mechanism: recoverable errors flow
 * through the `goto onerror` convention instead.
 */

/**
 * @brief Callback invoked by panic() in place of process termination.
 *
 * @param msg  NUL-terminated fatal message; owned by the caller of
 *             panic(), valid only for the duration of the call.
 */
typedef void (*panic_hook_fn_t)(const char *msg);

/**
 * @brief Install (or remove) the global panic hook.
 *
 * Registers @p hook as the destination for all subsequent panic()
 * calls. Passing `NULL` uninstalls the current hook.
 *
 * @note **Hook-mode contract:** while a hook is installed, panic()
 *       merely invokes it and **returns normally** — no stderr output,
 *       no `exit()`. The hook owns control flow from that point:
 *       a hook that returns leaves execution continuing at the
 *       panic() call site, which is usually a broken state. Test
 *       harnesses typically throw an exception (or `longjmp`) out of
 *       the hook to abort the path.
 *
 * @param hook  Hook function, or `NULL` to restore default behavior.
 */
void panic_set_hook(panic_hook_fn_t hook);

/**
 * @brief Report a fatal error and terminate.
 *
 * Behavior depends on whether a hook is installed via
 * panic_set_hook():
 *
 * - **No hook (default):** writes @p msg to `stderr` (followed by a
 *   newline) and terminates the process with exit code `70`
 *   (`EX_SOFTWARE` in `sysexits.h`: internal software error).
 * - **Hook installed:** invokes the hook with @p msg and returns;
 *   see panic_set_hook() for the control-flow contract.
 *
 * @param msg  NUL-terminated, human-readable fatal message.
 */
void panic(const char *msg);

#ifdef __cplusplus
}
#endif
#endif

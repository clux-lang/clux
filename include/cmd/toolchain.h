#ifndef _H_CMD_TOOLCHAIN_
#define _H_CMD_TOOLCHAIN_
#include "core/allocator.h"
#include "core/vec.h"
#include <stdbool.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file toolchain.h
 * @brief Toolchain layer: compiler sniffing, compile-command assembly,
 *        and subprocess execution — fully decoupled from CLI flag
 *        parsing.
 *
 * Deferred out of scope for now: library modes (cdylib/staticlib) and
 * AR sniffing.
 *
 * Ownership rules: `tc.cc_path` and the argv elements produced by
 * toolchain_build_compile_cmd() are allocator-owned; `err_msg` is a
 * caller-owned allocator block (release with allocator_free()); every
 * pointer in `build_compile_cfg_t` is borrowed.
 */

/** @brief Sniff result: `cc_path` is copied from the winning candidate
 *         or CC value (PATH resolution is left to the spawn layer).
 *         `is_windows` is injected by the implementation at compile
 *         time and drives artifact suffixing and CRT escaping. */
typedef struct {
  char *cc_path;
  bool is_windows;
} toolchain_t;

/** @brief Build mode: only single-command `bin` output (compile+link
 *         in one invocation) exists for now. */
typedef enum {
  BUILD_MODE_BIN,
} build_mode_t;

/**
 * @brief Compile-command configuration — all borrowed pointers; the
 *        toolchain layer owns nothing.
 *
 * `src_files` is the complete input set (vec of borrowed `const
 * char *`): every translation unit plus `<out>/runtime/cluxrt.c`,
 * listed explicitly rather than via wildcards.
 */
typedef struct {
  build_mode_t mode;
  bool release;           /**< true = release (-O2); false = debug (-g -O0). */
  const char *out_dir;    /**< Output directory (-I include and -o prefix). */
  const char *stem;       /**< Artifact name stem (module stem). */
  vec_t *src_files;       /**< Borrowed const char* input set. */
  const char *cflags_env; /**< CFLAGS to split into args; NULL/empty skips. */
} build_compile_cfg_t;

/**
 * @brief Sniff a C compiler.
 *
 * Priority: `CC` env var (exclusive — on failure there is NO silent
 * fallback to PATH sniffing) > `clang` > `gcc` > `cc`. A candidate is
 * usable when actually running `<candidate> --version` spawns
 * successfully and exits 0; a spawn failure means "not executable"
 * (ENOENT/EACCES/ERROR_FILE_* all count). MSVC-style names (basename
 * `cl`/`clang-cl`, or any `msvc` substring) are rejected explicitly.
 *
 * @param tc    Out: on success filled with the allocator-owned
 *              cc_path (release with toolchain_destroy()).
 * @param err_msg Out: on failure an allocator-owned English
 *              diagnostic (caller frees).
 */
bool toolchain_probe(allocator_t *allocator, toolchain_t *tc, char **err_msg);

/**
 * @brief Injected sniffing (test channel): candidate list and CC
 *        value are caller-supplied, semantics identical to
 *        toolchain_probe() — a non-empty @p cc_env is exclusive
 *        (failure errors out, no fallback), otherwise candidates are
 *        tried in order. Candidate strings are borrowed.
 */
bool toolchain_probe_candidates(allocator_t *allocator,
                                const char *cc_env,
                                const char *const *candidates,
                                size_t candidate_count,
                                toolchain_t *tc,
                                char **err_msg);

/**
 * @brief Whether @p name is MSVC-style: basename (after the last path
 *        separator, extension stripped) exactly `cl`/`clang-cl`, or
 *        any `msvc` substring — case-insensitive at both levels.
 */
bool toolchain_is_msvc_name(const char *name);

/**
 * @brief Assemble the compile command into @p argv as `char *`
 *        elements, in fixed order (pure function; no subprocess run):
 *
 * `<cc> [profile args] [CFLAGS tokens] [fatal args -std=c11 -I<out>] [-o <out>/<stem>[.exe]] [src_files...]`
 *
 * Fatal args come last so nothing can override them
 * (`CFLAGS="-std=c99"` still yields C11). CFLAGS splits on whitespace
 * (runs count as one separator); quoted embedded spaces are not
 * supported in this first version. The `-o` artifact gets an
 * explicit `.exe` suffix on Windows, none on POSIX. Every argv
 * element is allocator-owned (including static items, which are
 * copied); the vec itself belongs to the caller — free elements with
 * toolchain_argv_free().
 */
void toolchain_build_compile_cmd(allocator_t *allocator,
                                 const toolchain_t *tc,
                                 const build_compile_cfg_t *cfg,
                                 vec_t *argv);

/**
 * @brief Run @p argv as a child process, no shell in between.
 *
 * Dual implementation: POSIX `posix_spawn` + `waitpid`, Windows
 * `CreateProcessW` + `GetExitCodeProcess`. The argv array is passed
 * through unchanged (`system()` is forbidden). On Windows the
 * argv→lpCommandLine CRT quoting is centralized in
 * toolchain_join_argv_windows(). With @p silence_stdout the child's
 * stdout goes to the null device (keeps probe output quiet); stderr
 * is always inherited. Start failure and non-zero child exit are
 * reported as distinct errors (both include @p stage_desc); success
 * returns true. @p err_msg semantics match toolchain_probe().
 *
 * @param tc May be NULL: argv[0] **is** the command (the probe path
 *           reuses this function); the parameter is reserved for
 *           future use.
 */
bool toolchain_spawn(allocator_t *allocator,
                     const toolchain_t *tc,
                     vec_t *argv,
                     bool silence_stdout,
                     const char *stage_desc,
                     char **err_msg);

/**
 * @brief Join argv elements into one command line, escaping each
 *        element per the MSVC command-line parsing rules (single
 *        point of truth for `lpCommandLine` construction).
 *        Allocator-owned result; caller frees. Platform-independent
 *        pure function, white-box testable; only the Windows spawn
 *        path consumes it.
 */
char *toolchain_join_argv_windows(allocator_t *allocator, vec_t *argv);

/** @brief Free every argv element (one allocator_free each) and empty
 *         the vec; the vec itself is released by the caller with
 *         delete_vec(). */
void toolchain_argv_free(allocator_t *allocator, vec_t *argv);

/** @brief Free `tc->cc_path`, set it to NULL. The vec/string members
 *         are not owned by this layer. */
void toolchain_destroy(allocator_t *allocator, toolchain_t *tc);

#ifdef __cplusplus
}
#endif
#endif

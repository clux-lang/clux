/* Toolchain layer implementation.
   Sniffing (CC > clang > gcc > cc, probed by actually running
   --version) + command-assembly pure functions + dual spawn
   implementations (posix_spawn / CreateProcessW, system() forbidden).
   Library modes (cdylib/staticlib) and AR sniffing are deferred. */
#include "cmd/toolchain.h"

#include "core/string.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#endif

/* ---- Internal helpers: allocator-channel string copy and error
       message assembly ---- */

static char *tc_strdup(allocator_t *allocator, const char *s) {
  size_t len = strlen(s) + 1;
  char *copy = (char *)allocator_alloc(allocator, len);
  if (copy == NULL) return NULL;
  memcpy(copy, s, len);
  return copy;
}

static bool
tc_set_err(allocator_t *allocator, char **err_msg, const char *fmt, ...) {
  char buf[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  *err_msg = tc_strdup(allocator, buf);
  return false;
}

/* ---- MSVC-style detection (two levels: exact basename + msvc
       substring) ---- */

static char tc_lower(char c) {
  if (c >= 'A' && c <= 'Z') return (char)(c - 'A' + 'a');
  return c;
}

static bool tc_streq_ci(const char *a, const char *b) {
  while (*a != '\0' && *b != '\0') {
    if (tc_lower(*a) != tc_lower(*b)) return false;
    a++;
    b++;
  }
  return *a == '\0' && *b == '\0';
}

bool toolchain_is_msvc_name(const char *name) {
  if (name == NULL) return false;
  /* Any msvc substring, case-insensitive. */
  const char *p = name;
  while (*p != '\0') {
    if (tc_lower(p[0]) == 'm' && tc_lower(p[1]) == 's' &&
        tc_lower(p[2]) == 'v' && tc_lower(p[3]) == 'c')
      return true;
    p++;
  }
  /* Basename (after the last path separator), extension stripped,
     exactly cl or clang-cl. */
  const char *base = name;
  for (const char *p2 = name; *p2 != '\0'; p2++) {
    if (*p2 == '/' || *p2 == '\\') base = p2 + 1;
  }
  char base_buf[64];
  size_t n = 0;
  while (base[n] != '\0' && base[n] != '.' && n + 1 < sizeof(base_buf)) {
    base_buf[n] = base[n];
    n++;
  }
  base_buf[n] = '\0';
  return tc_streq_ci(base_buf, "cl") || tc_streq_ci(base_buf, "clang-cl");
}

/* ---- Probe: actually run <candidate> --version with stdout
       silenced; spawn success + exit code 0 means usable. A spawn
       failure means "not executable". ---- */

static bool tc_probe_candidate(allocator_t *allocator, const char *candidate) {
  vec_t *argv = create_vec(allocator);
  char *prog = tc_strdup(allocator, candidate);
  char *ver = tc_strdup(allocator, "--version");
  if (argv == NULL || prog == NULL || ver == NULL)
    return false; /* OOM: treat as unusable, let the caller report no C compiler */
  vec_push(argv, prog);
  vec_push(argv, ver);
  char *err = NULL;
  bool ok = toolchain_spawn(allocator, NULL, argv, true, "probe", &err);
  if (err != NULL) allocator_free(allocator, (void **)&err);
  toolchain_argv_free(allocator, argv);
  delete_vec(&argv);
  return ok;
}

void toolchain_destroy(allocator_t *allocator, toolchain_t *tc) {
  if (tc == NULL) return;
  allocator_free(allocator, (void **)&tc->cc_path);
}

bool toolchain_probe_candidates(allocator_t *allocator,
                                const char *cc_env,
                                const char *const *candidates,
                                size_t candidate_count,
                                toolchain_t *tc,
                                char **err_msg) {
  memset(tc, 0, sizeof(*tc));
  *err_msg = NULL;

  /* CC is set: exclusive semantics — no silent fallback to PATH
     sniffing on failure. */
  if (cc_env != NULL && cc_env[0] != '\0') {
    if (toolchain_is_msvc_name(cc_env))
      return tc_set_err(
          allocator, err_msg, "MSVC-style compilers are not supported yet");
    if (tc_probe_candidate(allocator, cc_env)) {
      tc->cc_path = tc_strdup(allocator, cc_env);
#ifdef _WIN32
      tc->is_windows = true;
#endif
      return true;
    }
    return tc_set_err(allocator,
                      err_msg,
                      "no C compiler found: tried %s "
                      "(set CC to another compiler)",
                      cc_env);
  }

  /* PATH sniffing: try candidates in order, first usable one wins. */
  for (size_t i = 0; i < candidate_count; i++) {
    if (toolchain_is_msvc_name(candidates[i]))
      return tc_set_err(
          allocator, err_msg, "MSVC-style compilers are not supported yet");
    if (tc_probe_candidate(allocator, candidates[i])) {
      tc->cc_path = tc_strdup(allocator, candidates[i]);
#ifdef _WIN32
      tc->is_windows = true;
#endif
      return true;
    }
  }

  /* All failed: list what was tried and hint at the CC override. */
  char tried[256];
  size_t off = 0;
  tried[0] = '\0';
  for (size_t i = 0; i < candidate_count; i++) {
    int n = snprintf(tried + off,
                     sizeof(tried) - off,
                     "%s%s",
                     i > 0 ? ", " : "",
                     candidates[i]);
    if (n < 0 || (size_t)n >= sizeof(tried) - off) break;
    off += (size_t)n;
  }
  return tc_set_err(allocator,
                    err_msg,
                    "no C compiler found: tried %s (set CC to override)",
                    tried);
}

bool toolchain_probe(allocator_t *allocator, toolchain_t *tc, char **err_msg) {
  static const char *const defaults[] = {"clang", "gcc", "cc"};
  const char *cc = getenv("CC");
  return toolchain_probe_candidates(allocator, cc, defaults, 3, tc, err_msg);
}

/* ---- Command-assembly pure functions (fatal args last, so later
       args win and cannot be overridden) ---- */

static void tc_push(allocator_t *allocator, vec_t *argv, const char *s) {
  char *copy = tc_strdup(allocator, s);
  if (copy != NULL) vec_push(argv, copy);
}

/* Profile args: debug = -g -O0; release = -O2. Both always append
   -Wall -Wextra; -Werror is never added. */
static void tc_push_profile(allocator_t *allocator, vec_t *argv, bool release) {
  if (release) {
    tc_push(allocator, argv, "-O2");
  } else {
    tc_push(allocator, argv, "-g");
    tc_push(allocator, argv, "-O0");
  }
  tc_push(allocator, argv, "-Wall");
  tc_push(allocator, argv, "-Wextra");
}

/* CFLAGS splitting: split on whitespace (runs count as one
   separator); quoted embedded spaces are not supported in this first
   version. Hand-written scan to avoid strtok_r/strtok_s divergence. */
static void
tc_push_cflags(allocator_t *allocator, vec_t *argv, const char *cflags_env) {
  if (cflags_env == NULL) return;
  const char *p = cflags_env;
  while (*p != '\0') {
    while (*p == ' ' || *p == '\t')
      p++;
    if (*p == '\0') break;
    const char *start = p;
    while (*p != '\0' && *p != ' ' && *p != '\t')
      p++;
    size_t len = (size_t)(p - start);
    char *tok = (char *)allocator_alloc(allocator, len + 1);
    if (tok == NULL)
      continue; /* OOM: skip this token (allocator OOM aborts upstream anyway) */
    memcpy(tok, start, len);
    tok[len] = '\0';
    vec_push(argv, tok);
  }
}

void toolchain_argv_free(allocator_t *allocator, vec_t *argv) {
  while (vec_get_size(argv) > 0) {
    char *elem = (char *)vec_erase(argv, 0);
    allocator_free(allocator, (void **)&elem);
  }
}

void toolchain_build_compile_cmd(allocator_t *allocator,
                                 const toolchain_t *tc,
                                 const build_compile_cfg_t *cfg,
                                 vec_t *argv) {
  tc_push(allocator, argv, tc->cc_path);

  /* No mode-prefixed args for bin yet (cdylib -shared -fPIC etc. are
     deferred with library modes). */
  tc_push_profile(allocator, argv, cfg->release);
  tc_push_cflags(allocator, argv, cfg->cflags_env);

  /* Fatal args last: a later arg overrides an earlier one, making
     these impossible to override via CFLAGS. */
  tc_push(allocator, argv, "-std=c11");
  char include_opt[512];
  snprintf(include_opt, sizeof(include_opt), "-I%s", cfg->out_dir);
  tc_push(allocator, argv, include_opt);

  /* -o target: explicit .exe suffix on Windows, none on POSIX. */
  char output_opt[1024];
#ifdef _WIN32
  snprintf(output_opt,
           sizeof(output_opt),
           "%s%c%s.exe",
           cfg->out_dir,
           '/',
           cfg->stem);
#else
  snprintf(
      output_opt, sizeof(output_opt), "%s%c%s", cfg->out_dir, '/', cfg->stem);
#endif
  tc_push(allocator, argv, "-o");
  tc_push(allocator, argv, output_opt);

  /* Input set: every translation unit + cluxrt.c listed explicitly
     (no wildcards). */
  size_t n = vec_get_size(cfg->src_files);
  for (size_t i = 0; i < n; i++) {
    const char *src = (const char *)vec_get(cfg->src_files, i);
    tc_push(allocator, argv, src);
  }
}

/* ---- Windows CRT-quoting join (single point implementing the MSVC
       command-line parsing rules) ---- */

char *toolchain_join_argv_windows(allocator_t *allocator, vec_t *argv) {
  string_t *line = create_string(allocator);
  if (line == NULL) return NULL;
  size_t n = vec_get_size(argv);
  for (size_t i = 0; i < n; i++) {
    const char *arg = (const char *)vec_get(argv, i);
    if (i > 0) string_append_char(line, ' ');
    /* Arguments without whitespace/quotes pass through verbatim. */
    bool need_quotes = arg[0] == '\0' || strpbrk(arg, " \t") != NULL ||
                       strchr(arg, '"') != NULL;
    if (!need_quotes) {
      string_append(line, arg, strlen(arg));
      continue;
    }
    string_append_char(line, '"');
    size_t j = 0;
    while (arg[j] != '\0') {
      size_t bs = 0;
      while (arg[j + bs] == '\\')
        bs++;
      if (arg[j + bs] == '"') {
        /* n backslashes before a quote: double them + escape the quote. */
        for (size_t k = 0; k < bs * 2 + 1; k++)
          string_append_char(line, '\\');
        string_append_char(line, '"');
        j += bs + 1;
      } else {
        for (size_t k = 0; k < bs; k++)
          string_append_char(line, '\\');
        j += bs;
        if (arg[j] != '\0') {
          string_append_char(line, arg[j]);
          j++;
        }
      }
    }
    /* Trailing backslashes double before the closing quote. A quote
       immediately before them would make tail 0, and any backslashes
       preceding that quote were already doubled by the forward scan,
       so the raw tail count is safe to use as-is. */
    size_t len = strlen(arg);
    size_t tail = 0;
    while (tail < len && arg[len - 1 - tail] == '\\')
      tail++;
    for (size_t k = 0; k < tail; k++)
      string_append_char(line, '\\');
    string_append_char(line, '"');
  }
  char *out = tc_strdup(allocator, string_get_data(line));
  delete_string(&line);
  return out;
}

/* ---- Dual spawn implementations: argv passed through, zero shell ---- */

#ifdef _WIN32

static bool tc_spawn_windows(allocator_t *allocator,
                             vec_t *argv,
                             bool silence_stdout,
                             const char *stage_desc,
                             char **err_msg) {
  char *cmdline_utf8 = toolchain_join_argv_windows(allocator, argv);
  if (cmdline_utf8 == NULL) {
    *err_msg = NULL;
    return false;
  }
  int wlen = MultiByteToWideChar(CP_UTF8, 0, cmdline_utf8, -1, NULL, 0);
  wchar_t *cmdline =
      (wchar_t *)allocator_alloc(allocator, (size_t)wlen * sizeof(wchar_t));
  if (cmdline == NULL) {
    allocator_free(allocator, (void **)&cmdline_utf8);
    *err_msg = NULL;
    return false;
  }
  MultiByteToWideChar(CP_UTF8, 0, cmdline_utf8, -1, cmdline, wlen);
  allocator_free(allocator, (void **)&cmdline_utf8);

  STARTUPINFOW si;
  PROCESS_INFORMATION pi;
  ZeroMemory(&si, sizeof(si));
  ZeroMemory(&pi, sizeof(pi));
  si.cb = sizeof(si);
  HANDLE null_out = NULL;
  if (silence_stdout) {
    /* The NUL handle must be inheritable: STARTF_USESTDHANDLES only
       works when all three std slots exist in the child's handle
       table, and a non-inheritable handle makes clang report "IO
       failure on output stream". */
    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = NULL;
    sa.bInheritHandle = TRUE;
    null_out = CreateFileW(L"NUL",
                           GENERIC_WRITE,
                           FILE_SHARE_WRITE,
                           &sa,
                           OPEN_EXISTING,
                           0,
                           NULL);
    if (null_out != INVALID_HANDLE_VALUE) {
      /* stdin/stderr keep the parent handles, force-marked
         inheritable (failure tolerated: some handles under bash
         pipes cannot be re-marked and the child falls back to an
         invalid handle). */
      HANDLE hstdin = GetStdHandle(STD_INPUT_HANDLE);
      HANDLE hstderr = GetStdHandle(STD_ERROR_HANDLE);
      SetHandleInformation(hstdin, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
      SetHandleInformation(hstderr, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
      si.dwFlags = STARTF_USESTDHANDLES;
      si.hStdInput = hstdin;
      si.hStdOutput = null_out;
      si.hStdError = hstderr; /* stderr always passes through */
    }
  }

  bool ok = false;
  DWORD exit_code = 0;
  if (!CreateProcessW(
          NULL, cmdline, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) {
    tc_set_err(allocator,
               err_msg,
               "failed to start %s: %s (error %lu)",
               stage_desc,
               (const char *)vec_get(argv, 0),
               GetLastError());
  } else {
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    if (exit_code != 0) {
      tc_set_err(allocator,
                 err_msg,
                 "%s failed with exit code %lu",
                 stage_desc,
                 exit_code);
    } else {
      ok = true;
      *err_msg = NULL;
    }
  }
  if (null_out != NULL && null_out != INVALID_HANDLE_VALUE)
    CloseHandle(null_out);
  allocator_free(allocator, (void **)&cmdline);
  return ok;
}

#else /* POSIX */

static bool tc_spawn_posix(allocator_t *allocator,
                           vec_t *argv,
                           bool silence_stdout,
                           const char *stage_desc,
                           char **err_msg) {
  size_t n = vec_get_size(argv);
  char **child_argv =
      (char **)allocator_alloc(allocator, (n + 1) * sizeof(char *));
  if (child_argv == NULL) {
    *err_msg = NULL;
    return false;
  }
  for (size_t i = 0; i < n; i++)
    child_argv[i] = (char *)vec_get(argv, i);
  child_argv[n] = NULL;

  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  int devnull = -1;
  if (silence_stdout) {
    devnull = open("/dev/null", O_WRONLY);
    if (devnull >= 0) {
      /* Probe stdout goes to the null device; the child dup2s then
         closes the original fd. */
      posix_spawn_file_actions_adddup2(&actions, devnull, STDOUT_FILENO);
      posix_spawn_file_actions_addclose(&actions, devnull);
    }
  }

  pid_t pid;
  /* posix_spawnp, not posix_spawn: bare-name candidates (cc/gcc/
     clang) must go through PATH lookup (execvp semantics);
     posix_spawn only accepts paths containing a slash and fails
     bare names with ENOENT — which the probe would swallow as
     "unusable", wiping out all three candidates under WSL. */
  int rc =
      posix_spawnp(&pid, child_argv[0], &actions, NULL, child_argv, environ);
  posix_spawn_file_actions_destroy(&actions);
  if (devnull >= 0) close(devnull);
  allocator_free(allocator, (void **)&child_argv);
  if (rc != 0) {
    /* Start failure = not executable (ENOENT/EACCES both count) —
       reported separately from run failure to keep the diagnosis
       precise. */
    tc_set_err(allocator,
               err_msg,
               "failed to start %s: %s (%s)",
               stage_desc,
               (const char *)vec_get(argv, 0),
               strerror(rc));
    return false;
  }
  int status = 0;
  waitpid(pid, &status, 0);
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    tc_set_err(
        allocator, err_msg, "%s failed with exit code %d", stage_desc, code);
    return false;
  }
  *err_msg = NULL;
  return true;
}

#endif

bool toolchain_spawn(allocator_t *allocator,
                     const toolchain_t *tc,
                     vec_t *argv,
                     bool silence_stdout,
                     const char *stage_desc,
                     char **err_msg) {
  (void)tc; /* argv[0] is the command; tc may be NULL (probe reuse path); reserved for future use */
#ifdef _WIN32
  return tc_spawn_windows(allocator, argv, silence_stdout, stage_desc, err_msg);
#else
  return tc_spawn_posix(allocator, argv, silence_stdout, stage_desc, err_msg);
#endif
}

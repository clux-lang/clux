#ifndef _H_CORE_CMDLINE_
#define _H_CORE_CMDLINE_
#include "core/allocator.h"
#include "core/string.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file cmdline.h
 * @brief Lightweight subcommand parser.
 *
 * Each subcommand declares its own option table; after a successful
 * parse the registered callback is invoked with the parsed options.
 * All strings are borrowed from `argv` / static strings — nothing is
 * copied.
 */
typedef struct _cmdline_t cmdline_t;
typedef struct _cmdline_options_t cmdline_options_t;

typedef enum _cmdline_option_type_t {
  CMDLINE_OPTION_FLAG,  /**< Boolean switch, no value. */
  CMDLINE_OPTION_STRING,/**< String value. */
  CMDLINE_OPTION_INT,   /**< Signed decimal integer (int64_t). */
  CMDLINE_OPTION_UINT,  /**< Unsigned decimal integer (uint64_t). */
} cmdline_option_type_t;

/**
 * @brief Custom validation hook for an option's value.
 *
 * Write a human-readable reason into @p error when rejecting; it is
 * folded into the parse error message (omitted when empty).
 */
typedef bool (*cmdline_option_validate_t)(const char *value, string_t *error);

/** @brief Subcommand entry point; return value becomes the exit code. */
typedef int (*cmdline_callback_t)(const cmdline_options_t *options,
                                  void *userdata);

typedef struct _cmdline_option_t {
  const char *name; /* Long name without "--". */
  char short_name;  /* Short option character; 0 for none. */
  cmdline_option_type_t type;
  bool required;
  /** Optional value: only accepted as `--name=value`; a bare `--name`
      falls back to @p default_value (or "" when absent). */
  bool optional_value;
  const char *default_value; /* Also pre-parsed into the initial state
                                for non-flag options. */
  const char *help;
  cmdline_option_validate_t validate;
} cmdline_option_t;

typedef struct _cmdline_command_spec_t {
  const char *name;
  /** Positional-args summary shown in usage, e.g. `"<file.cx>"`;
      NULL shows the bare command name. */
  const char *usage;
  const char *description;
  cmdline_callback_t callback;
  void *userdata;
  const cmdline_option_t *options; /* Copied into the command; the
                                      pointed-to strings stay owned by
                                      the caller and must outlive the
                                      cmdline_t. */
  size_t option_count;
} cmdline_command_spec_t;

/**
 * @brief Create a parser. @p program defaults to `"clux"` when NULL.
 * @return Owned parser; release with delete_cmdline().
 */
cmdline_t *create_cmdline(allocator_t *allocator,
                          const char *program,
                          const char *description);

/** @brief Release the parser and all registered commands. Idempotent,
 *         NULL-safe. */
void delete_cmdline(cmdline_t **self);

/**
 * @brief Register a subcommand.
 *
 * The @p options array is copied; string members are borrowed and must
 * outlive the cmdline_t.
 *
 * @return false on NULL/empty name, options/option_count mismatch,
 *         or duplicate name.
 */
bool cmdline_add_command(cmdline_t *self, const cmdline_command_spec_t *spec);

/**
 * @brief Parse `argv` (`argv[0]` = program, `argv[1]` = subcommand).
 *
 * Supports `--long`, `--long=value`, `--long value`, `-s`, `-svalue`,
 * `-s value`, `--` to force positional mode, and a leading `-`/`--`
 * positional is treated as positional only when it is exactly `-`.
 *
 * @return Owned options on success; NULL on failure with @p error
 *         (when non-NULL) set to a caller-owned string_t describing
 *         the reason (release with delete_string()).
 */
cmdline_options_t *
cmdline_parse(cmdline_t *self, int argc, char **argv, string_t **error);

/** @brief Release parsed options. Idempotent, NULL-safe. */
void delete_cmdline_options(cmdline_options_t **options);

/**
 * @brief Parse and dispatch to the subcommand callback.
 *
 * Errors and usage go to stderr; `-h`/`--help` prints usage to stdout
 * and returns 0.
 *
 * @return Process exit code.
 */
int cmdline_run(cmdline_t *self, int argc, char **argv);

/** @brief Top-level usage text listing all subcommands. */
string_t *cmdline_usage(cmdline_t *self, allocator_t *allocator);

/**
 * @brief Usage text for one subcommand, including its option table
 *        and an implicit `--help` line.
 */
string_t *cmdline_command_usage(cmdline_t *self,
                                const char *command,
                                allocator_t *allocator);

/**
 * @name Parsed-result queries
 * Queries take the long option name. Type mismatches return
 * `0` / `NULL` / `false`.
 */
/**@{*/
bool cmdline_options_has(const cmdline_options_t *self, const char *name);
bool cmdline_options_get_flag(const cmdline_options_t *self, const char *name);
const char *cmdline_options_get_string(const cmdline_options_t *self,
                                       const char *name);
int64_t cmdline_options_get_int(const cmdline_options_t *self,
                                const char *name);
uint64_t cmdline_options_get_uint(const cmdline_options_t *self,
                                  const char *name);

size_t cmdline_options_get_positional_count(const cmdline_options_t *self);

/** @brief Positional at @p idx; NULL when out of range. */
const char *cmdline_options_get_positional(const cmdline_options_t *self,
                                           size_t idx);
const char *cmdline_options_get_command(const cmdline_options_t *self);
const char *cmdline_options_get_program(const cmdline_options_t *self);
/**@}*/

#ifdef __cplusplus
}
#endif
#endif

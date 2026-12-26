#ifndef _H_CORE_RESULT_
#define _H_CORE_RESULT_
#include "core/error.h"
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file result.h
 * @brief Header-only value-or-error result type (GNU C).
 *
 * Uses statement-expression and designated-initializer GNU extensions
 * — C mode only, not for C++ translation units.
 *
 * ```c
 * define_result(int, parse);        // typedef parse_result_t
 * parse_result_t f(void) {
 *   // try() unwraps or early-returns an error result:
 *   int *v = try(parse_result_t, maybe_fails());
 *   return of_value(parse_result_t, v);
 * }
 * ```
 */

/** @brief Wrap @p val into a success value of @p type. */
#define of_value(type, val) ((type){.is_error = false, .u = {.value = val}})

/** @brief Wrap @p err into an error result of @p type. */
#define of_error(type, err) ((type){.is_error = true, .u = {.error = err}})

/**
 * @brief Evaluate @p expr inside an enclosing function returning
 *        @p type; on error propagate it via an early
 *        `return of_error(type, res.u.error)`, otherwise yield the
 *        unwrapped `type *` value.
 */
#define try(type, expr)                                                        \
  __extension__({                                                              \
    __typeof__(expr) res = (expr);                                             \
    if (res.is_error) {                                                        \
      return of_error(type, res.u.error);                                      \
    }                                                                          \
    res.u.value;                                                               \
  })

/**
 * @brief Define `name`_result_t — the tagged union returned by
 *        fallible functions.
 * @param type Value type; stored as `type *`.
 */
#define define_result(type, name)                                              \
  typedef struct _##name##_result_t {                                          \
    bool is_error;                                                             \
    union {                                                                    \
      err_t *error;                                                            \
      type *value;                                                             \
    } u;                                                                       \
  } name##_result_t;

#ifdef __cplusplus
}
#endif
#endif

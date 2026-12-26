// Description: C companion TU for tests/core/result.cpp. The macros in
//              include/core/result.h are GNU-C only (statement
//              expressions with an early `return`), so they cannot be
//              exercised from a C++ GoogleTest file directly. This real
//              C translation unit instantiates the macros and exports
//              plain C functions whose observable results the GoogleTest
//              side asserts.
// Create: 2026-12-26
#include "core/result.h"

#include <stddef.h>

// Two instantiations prove define_result can emit more than one distinct
// result type per translation unit.
define_result(int, ctest_int)
define_result(char, ctest_char)

// Side-effect counter: how many times the producer function ran. Used to
// prove try() evaluates its expression exactly once per use.
static int s_produce_calls = 0;
// Whether execution reached the statements following a try() call.
static int s_after_try_reached = 0;

int ctest_produce_call_count(void) { return s_produce_calls; }

void ctest_reset_counters(void) {
  s_produce_calls = 0;
  s_after_try_reached = 0;
}

int ctest_after_try_reached(void) { return s_after_try_reached; }

// Producer used inside try(): with `err` non-NULL yields an error result
// carrying it, otherwise a success result carrying `value`.
static ctest_int_result_t produce_int(int *value, err_t *err) {
  ++s_produce_calls;
  if (err != NULL) {
    return of_error(ctest_int_result_t, err);
  }
  return of_value(ctest_int_result_t, value);
}

// of_value: wrap `value` into a success ctest_int_result_t.
ctest_int_result_t ctest_of_value(int *value) {
  return of_value(ctest_int_result_t, value);
}

// of_error: wrap `err` into an error ctest_int_result_t.
ctest_int_result_t ctest_of_error(err_t *err) {
  return of_error(ctest_int_result_t, err);
}

// One try(): on success unwraps the value and reaches the following
// statement; on error early-returns an of_error result, skipping the
// rest of the function.
ctest_int_result_t ctest_try_once(int *value, err_t *err) {
  int *unwrapped = try(ctest_int_result_t, produce_int(value, err));
  s_after_try_reached = 1;
  return of_value(ctest_int_result_t, unwrapped);
}

// Two sequential try() calls. Returns the second unwrapped value so the
// caller can verify both expressions were evaluated and the result
// carries the last one. `fail_first`/`fail_second` non-NULL make the
// respective producer fail, proving the error of the FIRST failing call
// propagates and everything after it is skipped.
ctest_int_result_t ctest_try_chain(int *first, int *second, err_t *fail_first,
                                   err_t *fail_second) {
  int *a = try(ctest_int_result_t, produce_int(first, fail_first));
  int *b = try(ctest_int_result_t, produce_int(second, fail_second));
  s_after_try_reached = 1;
  (void)a;
  return of_value(ctest_int_result_t, b);
}

// The char-typed instantiation: same macros, different value type.
ctest_char_result_t ctest_char_of_value(char *value) {
  return of_value(ctest_char_result_t, value);
}

// Layout exports: the C++ test file declares a mirror of the struct
// emitted by define_result and verifies at runtime that sizeof and
// offsetof agree with the real C definition before reading its fields.
size_t ctest_int_result_sizeof(void) { return sizeof(ctest_int_result_t); }
size_t ctest_int_result_offset_is_error(void) {
  return offsetof(ctest_int_result_t, is_error);
}
size_t ctest_int_result_offset_u(void) {
  return offsetof(ctest_int_result_t, u);
}

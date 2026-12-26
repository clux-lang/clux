// Description: Unit tests for the header-only result macros in
//              include/core/result.h (define_result / of_value /
//              of_error / try).
// Create: 2026-12-26
#include "core/error.h"

#include <cstddef>
#include <cstdlib>
#include <gtest/gtest.h>

// Contract under test (include/core/result.h Doxygen):
//   - define_result(type, name): emits `name`_result_t — a tagged union
//     of an `err_t *` error and a `type *` value; instantiable more than
//     once per translation unit.
//   - of_value(type, val): success result, is_error == false, u.value
//     holds `val` unchanged (pointer identity).
//   - of_error(type, err): error result, is_error == true, u.error holds
//     `err` unchanged (pointer identity).
//   - try(type, expr): evaluates `expr` exactly once; on success yields
//     the unwrapped value and execution continues after the macro; on
//     error early-returns of_error(type, res.u.error) from the enclosing
//     function, skipping the remaining statements.
//
// The macros are GNU-C only (statement expressions + early return), so
// they are exercised through the C companion TU tests/core/result_c.c.
// The extern "C" mirror types below must match the C-side struct layout;
// DefineResultInstantiatesDistinctUsableType verifies this at runtime
// via sizeof/offsetof exports before any field access relies on it.
extern "C" {
typedef struct _ctest_int_result_t {
  bool is_error;
  union {
    err_t *error;
    int *value;
  } u;
} ctest_int_result_t;

typedef struct _ctest_char_result_t {
  bool is_error;
  union {
    err_t *error;
    char *value;
  } u;
} ctest_char_result_t;

ctest_int_result_t ctest_of_value(int *value);
ctest_int_result_t ctest_of_error(err_t *err);
ctest_int_result_t ctest_try_once(int *value, err_t *err);
ctest_int_result_t ctest_try_chain(int *first, int *second, err_t *fail_first,
                                   err_t *fail_second);
ctest_char_result_t ctest_char_of_value(char *value);
int ctest_produce_call_count(void);
void ctest_reset_counters(void);
int ctest_after_try_reached(void);
size_t ctest_int_result_sizeof(void);
size_t ctest_int_result_offset_is_error(void);
size_t ctest_int_result_offset_u(void);
} // extern "C"

namespace {

// Heap allocation hooks for the fixture: plain std::malloc/std::free.
void *heap_alloc(size_t size) { return std::malloc(size); }
void heap_free(void *ptr) { std::free(ptr); }

} // namespace

class TestResult : public ::testing::Test {
protected:
  allocator_t *_allocator = nullptr;

  void SetUp() override {
    _allocator = create_allocator(heap_alloc, heap_free);
    ctest_reset_counters();
  }

  void TearDown() override { delete_allocator(&_allocator); }
};

/**
 * Verifies of_value wraps the given pointer into a success result:
 * is_error is false and u.value preserves pointer identity.
 */
TEST_F(TestResult, OfValueWrapsPointerIdentityAndSuccessFlag) {
  int value = 42;
  ctest_int_result_t res = ctest_of_value(&value);
  EXPECT_FALSE(res.is_error);
  EXPECT_EQ(res.u.value, &value);
}

/**
 * Verifies of_error wraps the given diagnostic into an error result:
 * is_error is true and u.error preserves the err_t pointer identity.
 */
TEST_F(TestResult, OfErrorWrapsErrPointerIdentityAndErrorFlag) {
  err_t *err = create_err(_allocator, "error", nullptr, "boom %d", 7);
  ASSERT_NE(err, nullptr);
  ctest_int_result_t res = ctest_of_error(err);
  EXPECT_TRUE(res.is_error);
  EXPECT_EQ(res.u.error, err);
  delete_err(&err);
}

/**
 * Verifies the try() success path: the wrapped expression is evaluated
 * exactly once (side-effect counter == 1), the unwrapped pointer is
 * yielded unchanged, and execution reaches the statements after try().
 */
TEST_F(TestResult, TrySuccessPathUnwrapsValueAndEvaluatesExprOnce) {
  int value = 42;
  ctest_int_result_t res = ctest_try_once(&value, nullptr);
  EXPECT_FALSE(res.is_error);
  EXPECT_EQ(res.u.value, &value);
  EXPECT_EQ(ctest_produce_call_count(), 1);
  EXPECT_EQ(ctest_after_try_reached(), 1);
}

/**
 * Verifies the try() error path: the expression is evaluated exactly
 * once, the enclosing function early-returns an error result carrying
 * the very same err_t pointer, and the statements after try() are
 * skipped (after-try flag stays 0).
 */
TEST_F(TestResult, TryErrorPathPropagatesErrAndSkipsRemainingCode) {
  err_t *err = create_err(_allocator, "error", nullptr, " propagate me");
  ASSERT_NE(err, nullptr);
  ctest_int_result_t res = ctest_try_once(nullptr, err);
  EXPECT_TRUE(res.is_error);
  EXPECT_EQ(res.u.error, err);
  EXPECT_EQ(ctest_produce_call_count(), 1);
  EXPECT_EQ(ctest_after_try_reached(), 0);
  delete_err(&err);
}

/**
 * Verifies two sequential try() calls both succeed: each expression is
 * evaluated once (counter == 2), the returned result carries the second
 * unwrapped value, and execution reaches the tail of the function.
 */
TEST_F(TestResult, TryChainBothSucceedCarriesSecondValue) {
  int first = 1;
  int second = 2;
  ctest_int_result_t res = ctest_try_chain(&first, &second, nullptr, nullptr);
  EXPECT_FALSE(res.is_error);
  EXPECT_EQ(res.u.value, &second);
  EXPECT_EQ(ctest_produce_call_count(), 2);
  EXPECT_EQ(ctest_after_try_reached(), 1);
}

/**
 * Verifies a failed second try() in a chain: both expressions ran
 * (counter == 2), only the second error propagates (err pointer
 * identity), and the tail of the function is skipped.
 */
TEST_F(TestResult, TryChainSecondFailsPropagatesOnlySecondError) {
  int first = 1;
  int second = 2;
  err_t *err = create_err(_allocator, "error", nullptr, "second failed");
  ASSERT_NE(err, nullptr);
  ctest_int_result_t res = ctest_try_chain(&first, &second, nullptr, err);
  EXPECT_TRUE(res.is_error);
  EXPECT_EQ(res.u.error, err);
  EXPECT_EQ(ctest_produce_call_count(), 2);
  EXPECT_EQ(ctest_after_try_reached(), 0);
  delete_err(&err);
}

/**
 * Verifies a failed FIRST try() in a chain: only the first expression
 * ran (counter == 1, the second producer is never reached), the first
 * error propagates (err pointer identity), and the tail of the function
 * is skipped.
 */
TEST_F(TestResult, TryChainFirstFailsSkipsSecondEvaluation) {
  int first = 1;
  int second = 2;
  err_t *err = create_err(_allocator, "error", nullptr, "first failed");
  ASSERT_NE(err, nullptr);
  ctest_int_result_t res = ctest_try_chain(&first, &second, err, nullptr);
  EXPECT_TRUE(res.is_error);
  EXPECT_EQ(res.u.error, err);
  EXPECT_EQ(ctest_produce_call_count(), 1);
  EXPECT_EQ(ctest_after_try_reached(), 0);
  delete_err(&err);
}

/**
 * Verifies define_result instantiates two distinct usable result types:
 * the char-typed instantiation round-trips its value pointer, and the
 * extern "C" mirror used by this file matches the real C-side layout
 * (sizeof and offsetof of both members agree).
 */
TEST_F(TestResult, DefineResultInstantiatesDistinctUsableType) {
  // Mirror layout must match the real C struct before field reads count.
  EXPECT_EQ(sizeof(ctest_int_result_t), ctest_int_result_sizeof());
  EXPECT_EQ(offsetof(ctest_int_result_t, is_error),
            ctest_int_result_offset_is_error());
  EXPECT_EQ(offsetof(ctest_int_result_t, u), ctest_int_result_offset_u());

  // Second instantiation with a different value type works identically.
  char ch = 'x';
  ctest_char_result_t res = ctest_char_of_value(&ch);
  EXPECT_FALSE(res.is_error);
  EXPECT_EQ(res.u.value, &ch);
}

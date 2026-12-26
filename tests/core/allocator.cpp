// Description: Unit tests for the core allocator module
//              (create_allocator / delete_allocator / allocator_alloc /
//              allocator_free).
// Create: 2026-12-26
#include "core/allocator.h"
#include "core/panic.h"
#include "core/panic_test_util.h"
#include <cstring>
#include <gtest/gtest.h>
#include <string>

// Panic interception helpers live in core/panic_test_util.h (shared with
// the panic unit tests).
using clux_test::PanicSignal;
using clux_test::panic_capture_throw;

class TestAllocator : public ::testing::Test {
protected:
  static size_t _alloc_count;
  static size_t _last_alloc_size;
  static void *_last_freed_ptr;
  static bool _fail_next_alloc;

  void SetUp() override {
    _alloc_count = 0;
    _last_alloc_size = 0;
    _last_freed_ptr = nullptr;
    _fail_next_alloc = false;
  }

public:
  static void *alloc(size_t size) {
    if (_fail_next_alloc) {
      return nullptr;
    }
    TestAllocator::_alloc_count++;
    TestAllocator::_last_alloc_size = size;
    return ::operator new(size);
  }
  static void free(void *ptr) {
    TestAllocator::_last_freed_ptr = ptr;
    if (ptr) {
      TestAllocator::_alloc_count--;
    }
    ::operator delete(ptr);
  }
};
size_t TestAllocator::_alloc_count = 0;
size_t TestAllocator::_last_alloc_size = 0;
void *TestAllocator::_last_freed_ptr = nullptr;
bool TestAllocator::_fail_next_alloc = false;

/**
 * Verifies the full alloc/free/delete lifecycle under valid hooks: all
 * handles are nulled and the alloc/free hook call counts balance (the
 * live count returns to zero).
 */
TEST_F(TestAllocator, normal) {
  allocator_t *allocator =
      create_allocator(TestAllocator::alloc, TestAllocator::free);
  void *data = allocator_alloc(allocator, 4);
  allocator_free(allocator, &data);
  delete_allocator(&allocator);
  ASSERT_EQ(allocator, nullptr);
  ASSERT_EQ(data, nullptr);
  ASSERT_EQ(TestAllocator::_alloc_count, 0u);
}

/**
 * Verifies create_allocator panics with "missing alloc hook for
 * allocator" when the alloc hook is NULL, and that no allocation
 * happened before the rejection.
 */
TEST_F(TestAllocator, CreateWithoutAllocHookPanics) {
  std::string msg;
  panic_set_hook(panic_capture_throw);
  try {
    create_allocator(nullptr, TestAllocator::free);
  } catch (const PanicSignal &p) {
    msg = p.msg;
  }
  panic_set_hook(nullptr);
  ASSERT_EQ(msg, "missing alloc hook for allocator")
      << "create_allocator must reject a NULL alloc hook";
  // The hook rejected the request before any allocation happened.
  ASSERT_EQ(TestAllocator::_alloc_count, 0u)
      << "no allocation may happen for a rejected allocator";
}

/**
 * Verifies create_allocator panics with "missing free hook for
 * allocator" when the free hook is NULL, and that no allocation
 * happened before the rejection.
 */
TEST_F(TestAllocator, CreateWithoutFreeHookPanics) {
  std::string msg;
  panic_set_hook(panic_capture_throw);
  try {
    create_allocator(TestAllocator::alloc, nullptr);
  } catch (const PanicSignal &p) {
    msg = p.msg;
  }
  panic_set_hook(nullptr);
  ASSERT_EQ(msg, "missing free hook for allocator")
      << "create_allocator must reject a NULL free hook";
  ASSERT_EQ(TestAllocator::_alloc_count, 0u);
}

/**
 * Verifies create_allocator panics with "out of memory" when the
 * underlying alloc hook returns NULL while allocating the struct.
 */
TEST_F(TestAllocator, CreateOutOfMemoryPanics) {
  TestAllocator::_fail_next_alloc = true;
  std::string msg;
  panic_set_hook(panic_capture_throw);
  try {
    create_allocator(TestAllocator::alloc, TestAllocator::free);
  } catch (const PanicSignal &p) {
    msg = p.msg;
  }
  panic_set_hook(nullptr);
  ASSERT_EQ(msg, "out of memory")
      << "failed struct allocation must panic";
}

/**
 * Verifies allocator_alloc panics with "out of memory" when the
 * underlying hook returns NULL, and the allocator itself can still be
 * deleted afterwards (live count stays balanced).
 */
TEST_F(TestAllocator, AllocOutOfMemoryPanics) {
  allocator_t *allocator =
      create_allocator(TestAllocator::alloc, TestAllocator::free);
  const size_t live = TestAllocator::_alloc_count;
  TestAllocator::_fail_next_alloc = true;
  std::string msg;
  panic_set_hook(panic_capture_throw);
  try {
    allocator_alloc(allocator, 16);
  } catch (const PanicSignal &p) {
    msg = p.msg;
  }
  panic_set_hook(nullptr);
  delete_allocator(&allocator);
  ASSERT_EQ(msg, "out of memory") << "failed allocation must panic";
  // One live object remains: the allocator itself, freed by delete_allocator.
  ASSERT_EQ(TestAllocator::_alloc_count, live - 1)
      << "delete_allocator must free exactly the allocator struct";
}

/**
 * Verifies allocator_alloc delegates the requested size to the hook and
 * returns distinct, usable (writable and readable) memory blocks.
 */
TEST_F(TestAllocator, AllocDelegatesSizeAndReturnsUsableMemory) {
  allocator_t *allocator =
      create_allocator(TestAllocator::alloc, TestAllocator::free);
  void *data = allocator_alloc(allocator, 123);
  ASSERT_NE(data, nullptr);
  ASSERT_EQ(TestAllocator::_last_alloc_size, 123u)
      << "alloc hook must receive the requested size";
  // Distinct requests yield distinct, writable blocks.
  void *data2 = allocator_alloc(allocator, 8);
  ASSERT_NE(data2, nullptr);
  ASSERT_NE(data2, data) << "consecutive allocations must not alias";
  std::memset(data, 0xAB, 123);
  std::memset(data2, 0xCD, 8);
  ASSERT_EQ(static_cast<unsigned char *>(data)[0], 0xAB)
      << "allocated block must be writable";
  ASSERT_EQ(static_cast<unsigned char *>(data2)[7], 0xCD);
  allocator_free(allocator, &data);
  allocator_free(allocator, &data2);
  delete_allocator(&allocator);
}

/**
 * Verifies allocator_free on a non-NULL pointer: the hook receives the
 * exact freed pointer, the caller pointer is nulled, and a second free
 * on the nulled pointer is a no-op that never reaches the hook.
 */
TEST_F(TestAllocator, FreeForwardsPointerToHookAndNullsIt) {
  allocator_t *allocator =
      create_allocator(TestAllocator::alloc, TestAllocator::free);
  void *data = allocator_alloc(allocator, 32);
  void *const original = data;
  TestAllocator::_last_freed_ptr = nullptr;
  allocator_free(allocator, &data);
  ASSERT_EQ(data, nullptr) << "caller pointer must be nulled after free";
  EXPECT_EQ(TestAllocator::_last_freed_ptr, original)
      << "free hook must receive exactly the freed pointer";
  const size_t live = TestAllocator::_alloc_count;
  allocator_free(allocator, &data); // no-op on the nulled pointer
  ASSERT_EQ(data, nullptr);
  EXPECT_EQ(TestAllocator::_alloc_count, live)
      << "second free of a nulled pointer must not reach the hook";
  delete_allocator(&allocator);
}

/**
 * Verifies allocator_free on a pointer to NULL: a no-op that leaves the
 * free hook uninvoked and the live count unchanged.
 */
TEST_F(TestAllocator, FreeNullPointerIsNoOp) {
  allocator_t *allocator =
      create_allocator(TestAllocator::alloc, TestAllocator::free);
  void *data = nullptr;
  size_t live = TestAllocator::_alloc_count;
  allocator_free(allocator, &data);
  ASSERT_EQ(data, nullptr);
  // The free hook must not have been invoked with a NULL pointer.
  ASSERT_EQ(TestAllocator::_last_freed_ptr, nullptr)
      << "free hook must not be invoked for a NULL pointer";
  ASSERT_EQ(TestAllocator::_alloc_count, live);
  delete_allocator(&allocator);
}

/**
 * Verifies delete_allocator handles a NULL handle and a handle to a NULL
 * allocator: both are no-ops that leave the counts untouched.
 */
TEST_F(TestAllocator, DeleteHandlesNullArguments) {
  const size_t live = TestAllocator::_alloc_count;
  delete_allocator(nullptr);   // NULL handle
  allocator_t *allocator = nullptr;
  delete_allocator(&allocator); // NULL allocator
  ASSERT_EQ(allocator, nullptr);
  ASSERT_EQ(TestAllocator::_alloc_count, live)
      << "delete on NULL arguments must not allocate or free";
}

/**
 * Verifies a repeated delete_allocator on a nulled handle is a no-op:
 * counts stay zero (no double free).
 */
TEST_F(TestAllocator, DoubleDeleteIsIdempotent) {
  allocator_t *allocator =
      create_allocator(TestAllocator::alloc, TestAllocator::free);
  void *data = allocator_alloc(allocator, 16);
  allocator_free(allocator, &data);
  delete_allocator(&allocator);
  ASSERT_EQ(allocator, nullptr);
  delete_allocator(&allocator); // second delete on nulled handle
  ASSERT_EQ(allocator, nullptr);
  ASSERT_EQ(TestAllocator::_alloc_count, 0u)
      << "double delete must not free twice";
}

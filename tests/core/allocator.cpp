// Description: core allocator 单元测试（create_allocator / delete_allocator /
//              allocator_alloc / allocator_free）
// Create: 2026-12-26
#include "core/allocator.h"
#include "core/panic.h"
#include <cstring>
#include <gtest/gtest.h>
#include <string>

// panic() with a hook installed returns to the caller, so a NULL-hook
// create_allocator would keep running into a NULL function call. The hook
// throws a C++ exception instead: on Windows x64 unwinding is table-based
// and the exception safely jumps out of the C frames back into the test.
namespace {
struct PanicSignal {
  std::string msg;
};
void panic_capture_throw(const char *msg) { throw PanicSignal{msg}; }
} // namespace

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
* 场景: 合法 hook 下完整的 alloc/free/delete 生命周期
* 预期: 指针均被置空，alloc/free hook 调用次数配平（计数归零）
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
* 场景: create_allocator 的 alloc hook 为 NULL
* 预期: panic("missing alloc hook for allocator")，且未发生任何分配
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
* 场景: create_allocator 的 free hook 为 NULL
* 预期: panic("missing free hook for allocator")，且未发生任何分配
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
* 场景: create_allocator 时底层 alloc hook 返回 NULL（OOM）
* 预期: panic("out of memory")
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
* 场景: allocator_alloc 时底层 hook 返回 NULL（OOM）
* 预期: panic("out of memory")；allocator 自身仍可正常 delete（计数配平）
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
* 场景: allocator_alloc 委托 hook 分配指定大小的内存
* 预期: hook 收到请求尺寸，返回非空且互异的可用内存块（可写可读）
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
* 场景: allocator_free 释放非空指针
* 预期: free hook 收到被释放的指针本身，调用方指针被置 NULL；
*       对已置空指针再次调用为 no-op，不触达 free hook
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
* 场景: allocator_free 收到指向 NULL 的指针
* 预期: no-op，free hook 不被调用，计数不变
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
* 场景: delete_allocator 收到 NULL handle 与指向 NULL 的 handle
* 预期: no-op，计数不变，不触达 hook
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
* 场景: 对已置空的 allocator 句柄重复 delete_allocator
* 预期: 第二次 delete 为 no-op，计数归零（无双重释放）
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

#include "core/allocator.h"
#include <gtest/gtest.h>
class TestAllocator : public ::testing::Test {
protected:
  static size_t _alloc_count;

public:
  static void *alloc(size_t size) {
    TestAllocator::_alloc_count++;
    return ::operator new(size);
  }
  static void free(void *ptr) {
    TestAllocator::_alloc_count--;
    ::operator delete(ptr);
  }
};
size_t TestAllocator::_alloc_count = 0;
TEST_F(TestAllocator, normal) {
  allocator_t *allocator =
      create_allocator(TestAllocator::alloc, TestAllocator::free);
  void *data = allocator_alloc(allocator, 4);
  allocator_free(allocator, &data);
  delete_allocator(&allocator);
  ASSERT_EQ(allocator, nullptr);
  ASSERT_EQ(data, nullptr);
  ASSERT_EQ(TestAllocator::_alloc_count, 0);
}
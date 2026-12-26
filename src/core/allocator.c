#include "core/allocator.h"
#include "core/panic.h"
#include <stdio.h>
#include <stdlib.h>
struct _allocator_t {
  alloc_fn_t alloc;
  free_fn_t free;
};
allocator_t *create_allocator(alloc_fn_t alloc_fn, free_fn_t free_fn) {
  if (!alloc_fn) {
    panic("missing alloc hook for allocator");
  }
  if (!free_fn) {
    panic("missing free hook for allocator");
  }
  allocator_t *allocator = alloc_fn(sizeof(struct _allocator_t));
  if (!allocator) {
    panic("out of memory");
  }
  allocator->alloc = alloc_fn;
  allocator->free = free_fn;
  return allocator;
}
void delete_allocator(allocator_t **allocator) {
  if (!allocator || !*allocator) {
    return;
  }
  (*allocator)->free(*allocator);
  *allocator = NULL;
}
void *allocator_alloc(allocator_t *self, size_t size) {
  void *data = self->alloc(size);
  if (!data) {
    panic("out of memory");
  }
  return data;
}
void allocator_free(allocator_t *self, void **ptr) {
  if (*ptr) {
    self->free(*ptr);
    *ptr = NULL;
  }
}

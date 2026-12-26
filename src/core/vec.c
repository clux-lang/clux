#include "core/vec.h"
#include "core/allocator.h"
#include "core/panic.h"
#ifndef CLUX_VEC_MIN_CAPACITY
#define CLUX_VEC_MIN_CAPACITY 8
#endif
struct _vec_t {
  size_t size;
  size_t capacity;
  void **data;
  allocator_t *allocator;
};

vec_t *create_vec(allocator_t *allocator) {
  vec_t *self = allocator_alloc(allocator, sizeof(struct _vec_t));
  self->allocator = allocator;
  self->capacity = CLUX_VEC_MIN_CAPACITY;
  self->size = 0;
  self->data =
      allocator_alloc(allocator, sizeof(void *) * CLUX_VEC_MIN_CAPACITY);
  return self;
}
void delete_vec(vec_t **vec) {
  if (!vec || !*vec) {
    return;
  }
  allocator_t *allocator = (*vec)->allocator;
  allocator_free(allocator, (void **)&(*vec)->data);
  allocator_free(allocator, (void **)vec);
}
size_t vec_get_size(const vec_t *self) { return self->size; }
size_t vec_get_capacity(const vec_t *self) { return self->capacity; }
void **vec_get_data(vec_t *self) { return self->data; }
void *const *vec_get_data_const(const vec_t *self) { return self->data; }
vec_t *vec_resize(vec_t *self, size_t size) {
  if (size > self->capacity) {
    size_t new_cap = self->capacity;
    /* Grow geometrically, clamping to the request before the double
       would wrap size_t (an unguarded SIZE_MAX request used to
       overflow into an infinite loop / bogus capacity). */
    while (new_cap < size) {
      if (new_cap > (size_t)-1 / 2) {
        new_cap = size;
        break;
      }
      new_cap *= 2;
    }
    vec_reserve(self, new_cap);
  }
  if (size > self->size) {
    for (size_t idx = self->size; idx < size; idx++) {
      self->data[idx] = NULL;
    }
  }
  self->size = size;
  return self;
}
vec_t *vec_reserve(vec_t *self, size_t capacity) {
  if (capacity < CLUX_VEC_MIN_CAPACITY) {
    capacity = CLUX_VEC_MIN_CAPACITY;
  }
  if (capacity <= self->capacity) {
    return self;
  }
  /* Reject before the slot-array byte count would overflow size_t
     and wrap into a small allocation (which the copy loop below
     would then overrun). */
  if (capacity > (size_t)-1 / sizeof(void *)) {
    panic("vec capacity overflow");
  }
  void **data = allocator_alloc(self->allocator, sizeof(void *) * capacity);
  for (size_t idx = 0; idx < self->size; idx++) {
    data[idx] = self->data[idx];
  }
  allocator_free(self->allocator, (void **)&self->data);
  self->data = data;
  self->capacity = capacity;
  return self;
}
void *vec_get(vec_t *self, size_t idx) {
  if (idx >= self->size) {
    return NULL;
  }
  return self->data[idx];
}
const void *vec_get_const(const vec_t *self, size_t idx) {
  if (idx >= self->size) {
    return NULL;
  }
  return self->data[idx];
}
size_t vec_insert(vec_t *self, size_t idx, void *data) {
  if (idx > self->size) {
    return (size_t)-1;
  }
  vec_resize(self, self->size + 1);
  for (size_t i = self->size - 1; i > idx; i--) {
    self->data[i] = self->data[i - 1];
  }
  self->data[idx] = data;
  return self->size;
}
void *vec_erase(vec_t *self, size_t idx) {
  if (idx >= self->size) {
    return NULL;
  }
  void *item = self->data[idx];
  for (size_t i = idx; i + 1 < self->size; i++) {
    self->data[i] = self->data[i + 1];
  }
  self->size--;
  return item;
}
void *vec_set(vec_t *self, size_t idx, void *data) {
  if (idx >= self->size) {
    return NULL;
  }
  void *old = self->data[idx];
  self->data[idx] = data;
  return old;
}
size_t vec_push(vec_t *self, void *data) {
  vec_resize(self, self->size + 1);
  self->data[self->size - 1] = data;
  return self->size;
}
size_t vec_pop(vec_t *self) {
  if (self->size == 0) {
    return (size_t)-1;
  }
  self->size--;
  return self->size;
}

#ifndef _H_CORE_ERROR_
#define _H_CORE_ERROR_
#include "core/allocator.h"
#include "core/location.h"
#include "core/string.h"
#include <stdarg.h>
#ifdef __cplusplus
extern "C" {
#endif
/* 避免与 glibc <bits/types/error_t.h> 的 `typedef int error_t` 冲突 */
typedef struct _err_t err_t;
err_t *create_err(allocator_t *allocator,
                  const char *level,
                  const location_t *loc,
                  const char *fmt,
                  ...);
/* va_list 版本（diag 收集通道经它转发 printf 语义）。 */
err_t *create_errv(allocator_t *allocator,
                   const char *level,
                   const location_t *loc,
                   const char *fmt,
                   va_list args);
const location_t *err_get_location(err_t *self);
const char *err_get_message(err_t *self);
/* 渲染为 Rust 风格诊断：
     error: <message>
      --> <file>:<line>:<column>
       |
     <line> | <source line>
       |     ^^^
   源码不可用时只输出前两行。返回的 string_t 由调用方释放。 */
string_t *
err_to_string_level(err_t *self, allocator_t *allocator, const char *source);
void delete_error(err_t **error);
#ifdef __cplusplus
}
#endif
#endif

#ifndef _H_CORE_RESULT_
#define _H_CORE_RESULT_
#ifdef __cplusplus
extern "C" {
#endif
#define of_value(type, val) ((type){.is_error = false, .u = {.value = val}})
#define of_error(type, err) ((type){.is_error = true, .u = {.error = err}})
#define try(type, expr)                                                        \
  __extension__({                                                              \
    __typeof__(expr) res = (expr);                                             \
    if (res.is_error) {                                                        \
      return of_error(type, res.u.error);                                      \
    }                                                                          \
    res.u.value;                                                               \
  })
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
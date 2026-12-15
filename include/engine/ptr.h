#ifndef _H_ENGINE_PTR_
#define _H_ENGINE_PTR_
#include "engine/interface.h"
#ifdef __cplusplus
extern "C" {
#endif
/* 取指向 base 的指针类型（"*<base>"）：同 base 恒等返回同一实例，
   新类型注册为 base 的 child，随 base 递归释放。 */
clux_type_t *clux_type_get_ptr_type(clux_type_t *base);
/* 取指向 base 的 out 指针类型（"*out <base>"，US202612150001）：out
   是 must-init 契约限定符，编码为 PTR 对象的 is_out 正交字段，与共享
   base 的 "*<base>" 同桶双 interned。判等严格区分，extends 单向。 */
clux_type_t *clux_type_get_out_ptr_type(clux_type_t *base);
/* 取指针类型的 base（"*<base>" 的 <base>）：限定包裹下取 unwrap 后的
   meta，非指针返回 NULL。 */
clux_type_t *clux_type_get_ptr_base(clux_type_t *type);
clux_vtable_t *get_clux_ptr_vtable(void);
#ifdef __cplusplus
}
#endif
#endif

#ifndef _H_ENGINE_STRUCT_
#define _H_ENGINE_STRUCT_
#include "core/allocator.h"
#include "engine/interface.h"
#include <stdbool.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
/* #420 struct 三表删除（2026-12-07 切换批，delta-spec 5.16）：struct 是
   纯数据记录——只含数据字段与 `...` 嵌入 struct，鸭子互赋按字段表判等，
   平凡性由类型构造期推导。attribute/method/subtype 三表能力整体归
   class 宿主（声明体定义见 class.h）；本头文件只保留字段表、布局与
   deferred/别名占位通道。 */
/* struct 字段：按声明序顺序布局（C 布局），所有字段同时有效
   （与 tag union 的单成员激活不同）。 */
typedef struct _clux_struct_field_t {
  const char *name; /* 借用调用方的驻留字符串，类型不拷贝不释放 */
  clux_type_t *type;
} clux_struct_field_t;
clux_vtable_t *get_clux_struct_vtable(void);
/* 两阶段构造的壳入口：只装字段表，字段名由调用方保证生命周期（context
   路径经 strs 驻留）。字段表一次定局，布局即时 seal——壳可安全作指针
   base，值位置不受影响（字段完整即完整）。字段表为空非法，由 context
   路径校验拦截。 */
clux_type_t *create_clux_struct_type_shell(allocator_t *allocator,
                                           const char *name,
                                           const clux_struct_field_t *fields,
                                           size_t field_count);
/* deferred 壳三件套（5.14 前向声明）：无体声明注册的未 seal 空壳
   （size/align 为 0，只允许出现在指针位置，seal 完整性门禁拦截值位置
   使用）。定义补完经 add_field 逐字段填充（几何扩容独立块，已 seal/
   重名/空字段拒绝），seal 时按字段表计算布局并冻结。字段 name 由调用方
   保证生命周期（context 路径经 strs 驻留）。 */
clux_type_t *create_clux_struct_type_deferred(allocator_t *allocator,
                                              const char *name);
bool clux_struct_type_add_field(clux_type_t *self,
                                allocator_t *allocator,
                                const clux_struct_field_t *field);
bool clux_struct_type_seal(clux_type_t *self);
/* 别名前向声明占位标记（5.14 规则 4）：type A; 复用 deferred 壳作
   占位载体（名字注册、别名目标未定局），标记区分 struct 前向声明壳
   ——struct 定义补完与别名定义补完按标记分流，交叉组合按重复声明
   拒绝。补完时占位 type value 的 data 块原地切换为别名目标，壳本体
   保持未 seal 指针占位语义。 */
void clux_struct_type_mark_alias_placeholder(clux_type_t *self);
bool clux_struct_type_is_alias_placeholder(clux_type_t *self);
/* 字段表查询：按声明序。 */
size_t clux_struct_field_count(clux_type_t *type);
const clux_struct_field_t *clux_struct_get_field(clux_type_t *type, size_t idx);
const clux_struct_field_t *clux_struct_find_field(clux_type_t *type,
                                                  const char *name);
/* 字段在 Data 内的偏移（偏移 0 起，按声明序平铺）。 */
size_t clux_struct_field_offset(clux_type_t *type, size_t idx);
#ifdef __cplusplus
}
#endif
#endif

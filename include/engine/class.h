#ifndef _H_ENGINE_CLASS_
#define _H_ENGINE_CLASS_
#include "core/allocator.h"
#include "engine/interface.h"
#include "engine/struct.h"
#include <stdbool.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
/* class 与 struct 共用字段声明体（clux_struct_field_t 留 struct.h，鸭子
   判等与嵌入展开仍用），attribute/method/subtype 三表声明体自 struct.h
   迁入本文件并改 class 前缀（#420 struct 三表删除——三表能力 class
   独占）。两者的分野在类型身份——class 以声明身份参与判等/赋值（构造
   钩子是唯一出生与复制通道），struct 按结构判等（鸭子互赋）。 */
/* attribute（含 method）：类型命名空间成员（白皮书 §3.5 静态变量与
   §3.5.1 方法）。method 判定看声明形式——method 只是名单表里的名字，
   本体 func 值照常存 attribute 表（var fn = func(...){...} 是 attr 不是
   method）。value 借用调用方（context 路径由 scope 托管），类型不拷贝
   不释放。 */
typedef struct _clux_class_attr_t {
  const char *name; /* 借用调用方的驻留字符串 */
  clux_value_t *value;
} clux_class_attr_t;
/* subtype：类型的嵌套类型成员，本体是借用引用（不拷贝不释放）。 */
typedef struct _clux_class_subtype_t {
  const char *name; /* 借用调用方的驻留字符串 */
  clux_type_t *type;
} clux_class_subtype_t;
/* 声明体（创建时一次性传入，白皮书 §3.5）：fields 必填，attrs/methods/
   subtypes 可空（对应 count 为 0，指针可为 NULL）。method 名单里的名字
   须在 attrs 中有同名项且值为 func 类型（由 context 路径校验）。 */
typedef struct _clux_class_decl_t {
  const clux_struct_field_t *fields;
  size_t field_count;
  const clux_class_attr_t /* nullable */ *attrs;
  size_t attr_count;
  const char *const /* nullable */ *methods;
  size_t method_count;
  const clux_class_subtype_t /* nullable */ *subtypes;
  size_t subtype_count;
} clux_class_decl_t;
/* 生命周期四钩子（白皮书 §5.16.5）：无显式定义时由编译器按逐字段递归
   语义合成（#410 语义期 AST 合成），类型层只携带「显式/合成」状态，
   供 sema 检查与 exec 派发判定递归终点。 */
typedef enum _clux_class_hook_t {
  CLUX_CLASS_HOOK_INIT,
  CLUX_CLASS_HOOK_INIT_COPY,
  CLUX_CLASS_HOOK_ASSIGN,
  CLUX_CLASS_HOOK_DISPOSE,
} clux_class_hook_t;
#define CLUX_CLASS_HOOK_COUNT 4
/* 创建具名 class 类型：字段表一次定局（布局即时 seal，规则与 struct
   一致），三表整体拷入 meta（tables_block 独立单块，delete_meta 释放）。
   各名字由调用方保证生命周期（context 路径经 strs 驻留）。 */
clux_type_t *create_clux_class_type(allocator_t *allocator,
                                    const char *name,
                                    const clux_class_decl_t *decl);
clux_vtable_t *get_clux_class_vtable(void);
/* 两阶段构造的壳入口：只装字段表（布局即时 seal），三表留空待 install
   ——适配方法签名引用 class 自身（func 形参类型急切求值时壳须已可见）。 */
clux_type_t *create_clux_class_type_shell(allocator_t *allocator,
                                          const char *name,
                                          const clux_struct_field_t *fields,
                                          size_t field_count);
/* 二次安装三表（attribute/method 名单/subtype）：整体拷入独立单块，
   只允许安装一次（全空也置位），已安装返回 false。 */
bool clux_class_type_install(clux_type_t *self,
                             allocator_t *allocator,
                             const clux_class_attr_t *attrs,
                             size_t attr_count,
                             const char *const *methods,
                             size_t method_count,
                             const clux_class_subtype_t *subtypes,
                             size_t subtype_count);
/* 钩子显式标记：语义期发现显式钩子定义时置位（一一定覆盖，对应合成体
   不生成）。合成状态是显式标记的补集（未显式即合成）。非法 hook 枚举
   （越界）拒绝并返回 false。 */
bool clux_class_type_mark_hook_explicit(clux_type_t *self,
                                        clux_class_hook_t hook);
bool clux_class_type_is_hook_explicit(clux_type_t *self,
                                      clux_class_hook_t hook);
bool clux_class_type_is_hook_synthesized(clux_type_t *self,
                                         clux_class_hook_t hook);
/* 字段表查询：按声明序（与 struct 侧同构，宿主换 class）。 */
size_t clux_class_field_count(clux_type_t *type);
const clux_struct_field_t *clux_class_get_field(clux_type_t *type, size_t idx);
const clux_struct_field_t *clux_class_find_field(clux_type_t *type,
                                                 const char *name);
/* 字段在 Data 内的偏移（偏移 0 起，按声明序平铺）。 */
size_t clux_class_field_offset(clux_type_t *type, size_t idx);
/* 三表查询：按声明序，attr 与 method 本体共用此表（method 判定看名单）。 */
size_t clux_class_attr_count(clux_type_t *type);
const clux_class_attr_t *clux_class_get_attr(clux_type_t *type, size_t idx);
const clux_class_attr_t *clux_class_find_attr(clux_type_t *type,
                                              const char *name);
bool clux_class_is_method(clux_type_t *type, const char *name);
size_t clux_class_subtype_count(clux_type_t *type);
const clux_class_subtype_t *clux_class_get_subtype(clux_type_t *type,
                                                   size_t idx);
const clux_class_subtype_t *clux_class_find_subtype(clux_type_t *type,
                                                    const char *name);
/* 结构判等（find-or-dedup 辅助）：四张表按声明序与声明体对比。注意与
   类型判等（身份制）区分——本函数只做结构比对，供 context 创建路径
   去重，不做运行期类型判等。 */
bool clux_class_decls_equal(clux_type_t *self, const clux_class_decl_t *decl);
/* 成员可见性元数据（白皮书 §5.16.2 二元制：pub 前缀公有，无前缀私有）：
   可见性是编译期诊断层概念（delta-design §2.7）——类型只携带 pub 名单，
   判定与诊断归 sema check 通道；跨模块访问经同一通道按名单判定。
   二次安装 pub 名单（整体拷入独立块，只允许安装一次，空名单也置位）；
   名字由调用方保证生命周期（context 路径经 strs 驻留）。 */
bool clux_class_type_install_visibility(clux_type_t *self,
                                        allocator_t *allocator,
                                        const char *const *names,
                                        size_t count);
/* 成员可见性查询：1 = 公有（pub 名单命中）；0 = 私有（非名单成员但
   属于字段/attribute/method/subtype 四表之一）；-1 = 非本类型成员
   （访问合法性交由 not found 通道诊断）。非 class 类型返回 -1。 */
int clux_class_member_visibility(clux_type_t *self, const char *name);
bool clux_class_visibility_installed(clux_type_t *self);
#ifdef __cplusplus
}
#endif
#endif

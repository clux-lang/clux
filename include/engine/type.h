#ifndef _H_ENGINE_TYPE_
#define _H_ENGINE_TYPE_
#include "core/allocator.h"
#include "engine/interface.h"
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
/* 类型无运行期 delete：生命周期与 context 相同，delete_clux_type 仅作
   teardown 递归入口。name 由类型对象持有（create 拷贝副本）。 */
clux_type_t *create_clux_type(allocator_t *allocator,
                              clux_type_kind_t kind,
                              const char *name,
                              size_t size,
                              size_t align,
                              clux_vtable_t /* borrow */ *vtable);
void delete_clux_type(clux_type_t **self);
clux_type_kind_t clux_type_get_kind(clux_type_t *self);
size_t clux_type_get_size(clux_type_t *self);
size_t clux_type_get_align(clux_type_t *self);
const char *clux_type_get_name(clux_type_t *self);
clux_vtable_t *clux_type_get_vtable(clux_type_t *self);
allocator_t *clux_type_get_allocator(clux_type_t *self);
void *clux_type_create_meta(clux_type_t *self, size_t meta_size);
void *clux_type_get_meta(clux_type_t *self);
/* 类型判等与子类型（兼容）关系：同指针快路径命中；存在差异时交由自身
   vtable 回答（ptr 递归比较 base），vtable 未提供则退化为指针判等。 */
bool clux_type_equal(clux_type_t *self, clux_type_t *other);
/* self 是否为 base 的子类型（含相等）——如 ptr 协变：*T extends *U 当且
   仅当 T extends U。 */
bool clux_type_extends(clux_type_t *self, clux_type_t *base);
/* children：基于本类型构造的复合类型，rbtree 按 kind 分桶，桶内存放同
   kind 的多个类型（如未来不同长度的 array）；父类型拥有 child，递归销毁
   时统一释放。 */
typedef bool (*clux_type_child_pred_t)(clux_type_t *child, void *user_data);
clux_type_t *clux_type_find_child(clux_type_t *self,
                                  clux_type_kind_t kind,
                                  clux_type_child_pred_t /* nullable */ pred,
                                  void /* nullable */ *user_data);
void clux_type_add_child(clux_type_t *self,
                         clux_type_kind_t kind,
                         clux_type_t /* transfer */ *child);
/* seal 即类型完整性契约：seal 后布局定局，set_size/set_align/add_member
   一律拒绝。is_seal 是完整性判据——值创建只接受已 seal 类型；void
   永不 seal（天然不完整，从根上拒绝 void 作值类型）。即时定局的类型
   （内建、ptr/slice 等复合）构造完成即 seal；两阶段构造的 union 由
   seal 时刻定布局。 */
bool clux_type_set_size(clux_type_t *self, size_t size);
bool clux_type_set_align(clux_type_t *self, size_t align);
void clux_type_seal(clux_type_t *self);
bool clux_type_is_seal(clux_type_t *self);
/* 平凡性（delta-design §2.2）：type_t 正交字段，seal 即布局定局时
   急切递归推导固化。UNKNOWN 仅构造中间态——seal 前查询一律 panic
   （fail-fast：类型未定局，平凡性不可判）；永不 seal 的类型（void/
   interface）不可作值类型，查询同样 panic。推导规则：class ⟹ 非平凡；
   [N]T/?T/tuple/cunion/tag union/struct/qualifier 按成员聚合（struct
   含 class 字段 ⟹ 非平凡）；指针/标量/str/slice/enum/bitfield/func
   ⟹ 平凡。值形态互递归在构造点即无法完成（布局需子类型先定局），
   推导点天然无环：自引用只能经 *A，指针平凡。 */
typedef enum _clux_type_trivial_t {
  CLUX_TYPE_TRIVIAL_UNKNOWN = 0,
  CLUX_TYPE_TRIVIAL,
  CLUX_TYPE_NON_TRIVIAL,
} clux_type_trivial_t;
bool clux_type_is_trivial(clux_type_t *self);
/* out 限定符正交字段（US202612150001 M1-1）：is_out 置位仅发生在 PTR
   类型对象（*out T，由 clux_type_get_out_ptr_type 构造并 mark 置位）。
   判等严格参与比较（*out T ≠ *T），extends 单向（*out T extends *T）。
   值位 `out T` 的类型层职责为零（值语义 x 就是 T），must-init 契约由
   parser 位置白名单与 flowcheck 帧内 DFA 承载。mark 仅限引擎内构造器
   使用，外部只读。 */
bool clux_type_is_out_qualified(clux_type_t *self);
void clux_type_mark_out_qualified(clux_type_t *self);
#ifdef __cplusplus
}
#endif
#endif

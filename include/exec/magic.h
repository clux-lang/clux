#ifndef _H_EXEC_MAGIC_
#define _H_EXEC_MAGIC_
#include "engine/interface.h"
#include "parser/node.h"
#ifdef __cplusplus
extern "C" {
#endif
/* 魔法派发宿主判定（#421 前移：struct 与 class 双宿主）。 */
bool exec_magic_is_host(clux_type_t *type);
/* 宿主方法名单判定：class 走 clux_class_is_method，struct 走
   clux_struct_is_method（按 kind 分派，不依赖 meta 布局巧合）。 */
bool exec_magic_is_method(clux_type_t *type, const char *name);
/* `.` 成员访问回退（白皮书 §3.15/§3.15.5）：直接成员永远优先，接收者
   为 struct 且字段未命中时沿 __deref__/__const_deref__ 链推进视图，
   返回"拥有字段 name 的视图"（调用方再走引擎 field 通道取值）。
   返回 NULL 表示链断（无可推进钩子/非 struct/PTR 链尽头），调用方保留
   原 field 错误；返回 error 值表示链上硬错误（深度超限/const 拒绝/
   钩子调用失败），优先传播。 */
clux_value_t *exec_magic_member_view(clux_context_t *ctx,
                                     clux_value_t *receiver,
                                     const char *name,
                                     const location_t *loc);
/* 成员方法调用回退（a.m()）：与 exec_magic_member_view 同构，命中判据
   换为方法名单（clux_struct_is_method）。返回的视图兼作方法调用的
   receiver（argv[0] 通道——回退发生后 receiver 换链产物）。 */
clux_value_t *exec_magic_method_view(clux_context_t *ctx,
                                     clux_value_t *receiver,
                                     const char *name,
                                     const location_t *loc);
/* `.*` 解引用回退：指针接收者不走此处（引擎 deref 原通道）；struct
   接收者按 const 矩阵调用一次 __deref__/__const_deref__，返回值为
   指针时再补一次引擎 deref 产 base 视图。返回 NULL 表示无钩子可走。 */
clux_value_t *exec_magic_deref_once(clux_context_t *ctx,
                                    clux_value_t *operand,
                                    const location_t *loc);
/* `a[i]` 下标回退（白皮书 §3.15.4）：引擎 index 通道（数组/切片等
   内建语义）失败且 base 为 struct 时，按 const 矩阵调用一次
   __index__/__const_index__，i 作为普通实参按值传入；钩子返回指针 R
   再补一次引擎 deref 产元素视图（读写都作用于该视图），R 为带
   __deref__ 的 struct 时走 deref_once。返回 NULL 表示链断（调用方
   保留原错误），error 值为链上硬错误优先传播。 */
clux_value_t *exec_magic_index_view(clux_context_t *ctx,
                                    clux_value_t *receiver,
                                    clux_value_t *index,
                                    const location_t *loc);
/* `a[lo:hi]` 切片回退（白皮书 §3.15.4）：引擎 slice 通道失败且 base 为
   struct 时，按 const 矩阵调用一次 __slice__/__const_slice__，lo/hi 作
   为普通实参按值传入；缺省边界在此补全——lo 缺省补 0usize，hi 缺省
   调用 __len__（无 __len__ 报错，与白皮书"省略上界要求 __len__"
   一致）。结果不额外解引用（__slice__ 直接返回值，通常是 []T）。
   返回 NULL 表示链断（调用方保留原切片错误），error 值为链上硬错误
   优先传播。 */
clux_value_t *exec_magic_slice_view(clux_context_t *ctx,
                                    clux_value_t *receiver,
                                    clux_value_t *lo,
                                    clux_value_t *hi,
                                    const location_t *loc);
/* 二元运算符回退（白皮书 §3.15.2）：引擎 binary 槽位失败且前导操作数
   为 struct 时单钩子派发（算术/位运算 __add__ 等十个、比较
   __lt__/__le__/__gt__/__ge__、__eq__ 服务 == 与 !=——!= 对 bool 结果
   取反）。rhs 按指针传（值形态取址，*const R 由 safe_cast 吸收）。
   比较族强制 bool 返回。返回 NULL 表示链断（调用方保留原运算错误），
   error 值为硬错误优先传播。 */
clux_value_t *exec_magic_binary_view(clux_context_t *ctx,
                                     clux_value_t *left,
                                     clux_value_t *right,
                                     clux_binary_op_t op,
                                     const location_t *loc);
/* 前缀一元回退：-a → __neg__、~a → __bnot__、!a → __not__（强制
   bool）；一元 + 不派发。返回契约与二元回退一致。 */
clux_value_t *exec_magic_prefix_view(clux_context_t *ctx,
                                     clux_value_t *operand,
                                     clux_prefix_op_t op,
                                     const location_t *loc);
/* 纯 '=' 赋值回退（白皮书 §3.15.2）：target 为带 __assign__ 的 struct
   且非 const 时派发 T::__assign__(target.&, rhs.&)，强制 void 返回；
   成功后跳过通用 memcpy（语义由钩子定义），清 TDZ 并产 target。
   初始化（var/实参/返回值/字段）不经过此处（归 __init__）。
   返回 NULL 表示链断（调用方走原 assign 通道），error 值为硬错误
   优先传播，其余非 NULL 即成功产物 target。 */
clux_value_t *exec_magic_assign_view(clux_context_t *ctx,
                                     clux_value_t *target,
                                     clux_value_t *rhs,
                                     const location_t *loc);
/* 调用回退（白皮书 §3.15.2）：x(args) 在被调用者类型为带 __call__ 的
   struct 时派发 T::__call__(x.&, args...)——单钩子（无 const 对偶），
   const 语义由 self 形参 safe_cast 吸收通道保持；实参按值作 extra，
   各自经 safe_cast 吸收。函数值/闭包/FUNC_TEMPLATE 路径不经过此处；
   指针形态 callee（*T）不自动解引用派发（魔法方法严格适用 struct
   本体）——一律链断走原调用通道。
   *dispatched 为 false 表示链断（调用方走原调用通道）；为 true 时返回
   值即派发产物（NULL 是钩子的合法 void 产物，error 值优先传播）。 */
clux_value_t *exec_magic_call(clux_context_t *ctx,
                              clux_value_t *callee,
                              clux_value_t **argv,
                              size_t argc,
                              const location_t *loc,
                              bool *dispatched);
/* #len(a) 魔法派发（白皮书 §3.15.2）：operand 为带 __len__ 的 struct 时
   派发 T::__len__(a.&)——self 经 safe_cast 吸收 *const T。指针形态
   operand（*T）不自动解引用派发（魔法方法严格适用 struct 本体）——
   一律链断走内建错误通道。
   slice/array/str 的内建语义不经此处（内建入口内建优先）。
   *dispatched 为 false 表示链断（调用方走内建原生通道或报错），为 true
   时返回值即派发产物（error 值优先传播）。 */
clux_value_t *exec_magic_len(clux_context_t *ctx,
                             clux_value_t *operand,
                             const location_t *loc,
                             bool *dispatched);
#ifdef __cplusplus
}
#endif
#endif

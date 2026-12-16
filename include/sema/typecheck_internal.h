/* typecheck_internal.h：typecheck（typecheck 层）拆分文件的 TU 间共享
   契约（T2.4，用户裁决 2026-12-09：拆文件不拆层、单遍 shadow 演算
   语义不动）。拆分自原 typecheck.c 单 TU，static 函数跨文件共享升格为
   external linkage，声明集中于此；typecheck_run 编排入口的契约声明仍
   在 sema_internal.h（原名保持）。原 typecheck.c 头注释算法语义全述
   照旧生效：
   typecheck（delta-design 2.2 语义期值/表达式检查）：check.c 值/表达式
      半部的管线内副本——算法零改写搬运（check_expr/check_call_value/
      check_stmt/check_func_decl/check_module_register/check_decorator 家族
      原样复制，static 符号 TU 内隔离），差异仅编排入口：检查域从旧
      旧 walk 期收集表检查域换为 语义期
      交付的固化树顶层（T4 物化实例体已拼树尾，instance_bodies 恒空）。
      编排位置：T1.4 起为管线第 2 表位 typecheck 层（pass_typecheck，本
      文件尾部）——语义期 ⑥ 深克隆产固化树后对之全树演算（用户裁决
      2026-11-30：type_results 按节点指针记录，克隆后检查使 closure/lift 的
      sema_get_node_type 查询天然命中固化树节点；delta-design 2.2 的
      「typecheck → 克隆」顺序描述随 T5 回写为「克隆 → typecheck」），其后
      紧随 T7a 收尾挂载（mount 消费 type_results，同层保序）。演算
      环境为主 engine（与旧管线同环境：名字登记进 module scope、diag
      直达、type_results/dfa 栈/return_type 共用主 sema 字段）。旧
      check.c 编排入口已随 T12 切换批删除。
      以下为 check.c 原头注释（算法语义全述，照旧生效）：§8.8 P7 + P8
      类型环境 + 名字解析 + 表达式 shadow 推断——第一遍按声明序把模块级
      名字登记进 module scope；第二遍逐函数体建帧；表达式按 shadow 演算
      产出类型结果（引擎槽位对 shadow 输出 shadow，无副作用）；非法调用点
      报 diag；错误全收集不 fast-fail；值登记全部走 create_* 通道；装饰器
      检查协议与 exec_apply_decorator 对齐（标记类透传、消息逐字一致）。

*/
#ifndef CLUX_TYPECHECK_INTERNAL_H
#define CLUX_TYPECHECK_INTERNAL_H

#include "sema/sema_internal.h"
#include "sema/pipeline.h"
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "engine/bitfield.h"
#include "engine/class.h"
#include "engine/enum.h"
#include "engine/error.h"
#include "engine/module.h"
#include "engine/ptr.h"
#include "engine/qualifier.h"
#include "engine/scope.h"
#include "engine/cunion.h"
#include "engine/interface_type.h"
#include "engine/struct.h"
#include "engine/type.h"
#include "engine/union.h"
#include "engine/array.h"
#include "engine/optional.h"
#include "engine/slice.h"
#include "engine/tuple.h"
#include "engine/value.h"
#include "parser/node_assign.h"
#include "parser/node_binary.h"
#include "parser/node_bitfield_decl.h"
#include "parser/node_bitfield_field.h"
#include "parser/node_builtin.h"
#include "parser/node_call.h"
#include "parser/node_class_decl.h"
#include "parser/node_class_member.h"
#include "parser/node_construct.h"
#include "parser/node_construct_field.h"
#include "parser/node_decorator.h"
#include "parser/node_enum_decl.h"
#include "parser/node_enum_variant.h"
#include "parser/node_field.h"
#include "parser/node_func_capture.h"
#include "parser/node_func_decl.h"
#include "parser/node_func_param.h"
#include "parser/node_generic_param.h"
#include "parser/node_group.h"
#include "parser/node_interface_decl.h"
#include "parser/node_program.h"
#include "parser/node_rest.h"
#include "parser/node_slice.h"
#include "parser/node_stmt_assert.h"
#include "parser/node_stmt_bitfield.h"
#include "parser/node_stmt_block.h"
#include "parser/node_stmt_defer.h"
#include "parser/node_stmt_do_while.h"
#include "parser/node_stmt_enum.h"
#include "parser/node_stmt_expr.h"
#include "parser/node_stmt_extern_cfunc.h"
#include "parser/node_stmt_extern_var.h"
#include "parser/node_stmt_for.h"
#include "parser/node_stmt_foreach.h"
#include "parser/node_stmt_func.h"
#include "parser/node_stmt_if.h"
#include "parser/node_stmt_class.h"
#include "parser/node_stmt_interface.h"
#include "parser/node_stmt_return.h"
#include "parser/node_stmt_static_assert.h"
#include "parser/node_stmt_struct.h"
#include "parser/node_stmt_switch.h"
#include "parser/node_stmt_type.h"
#include "parser/node_stmt_union.h"
#include "parser/node_stmt_var.h"
#include "parser/node_stmt_while.h"
#include "parser/node_struct_decl.h"
#include "parser/node_struct_member.h"
#include "parser/node_subscript.h"
#include "parser/node_switch_branch.h"
#include "parser/node_ternary.h"
#include "parser/node_tuple.h"
#include "parser/node_union.h"
#include <stdlib.h>
#include <stdlib.h>
#include <string.h>

/* check_magic_walk 的钩子谓词（原 typecheck.c 单 TU 内 typedef，拆分升格）。 */
typedef int (*check_magic_accept_fn)(clux_type_t *, const char *);

char *check_name_of(allocator_t *allocator, node_t *node);
int check_is_name_form(node_t *node);
int check_is_discard_name(clux_sema_t *sema, node_t *node);
int check_numeric_u64(allocator_t *allocator, node_t *node, uint64_t *out);
int check_is_real_error(clux_value_t *value);
void check_error_diag(clux_sema_t *sema, node_t *node, clux_value_t *value);
clux_value_t *check_expr_checked(clux_sema_t *sema, node_t *node);
int check_binary_op_text(const char *text, clux_binary_op_t *out);
int check_prefix_op_text(const char *text, clux_prefix_op_t *out);
int check_is_opaque_value(clux_value_t *value);
clux_type_t *check_numeric_type(clux_sema_t *sema, node_t *node);
clux_value_t *check_literal_value(clux_sema_t *sema, node_t *node);
int check_define_gate(clux_sema_t *sema,
                      node_t *name_node,
                      int dup_diag,
                      char **name_out);
void check_define_type_name(clux_sema_t *sema,
                            node_t *name_node,
                            clux_type_t *described,
                            int dup_diag);
void check_define_value_name(clux_sema_t *sema,
                             node_t *name_node,
                             clux_type_t *value_type,
                             int dup_diag);
void check_define_template(clux_sema_t *sema,
                           node_t *name_node,
                           node_t *ast,
                           int is_func);
clux_type_t *check_type_find(clux_sema_t *sema, const char *name);
clux_type_t *check_type_eval(clux_sema_t *sema, node_t *node, int report);
/* M1-3 out 位置门禁（US202612150001 规则 3/4）：类型求值后结构判定，
   *out T 仅函数形参位合法，其余位置拒绝（别名不洗白）。 */
void check_out_position_gate(clux_sema_t *sema,
                             node_t *node,
                             clux_type_t *type);
clux_type_t *check_build_struct(clux_sema_t *sema, node_t *stmt);
clux_type_t *check_build_class(clux_sema_t *sema, node_t *stmt);
void check_class_install_methods(clux_sema_t *sema,
                                 node_t *stmt,
                                 clux_type_t *type);
void check_class_install_visibility(clux_sema_t *sema,
                                    node_t *stmt,
                                    clux_type_t *type);
clux_value_t *check_class_visibility_gate(clux_sema_t *sema,
                                          clux_type_t *type,
                                          const char *name,
                                          const location_t *loc);
clux_type_t *check_build_enum(clux_sema_t *sema, node_t *stmt);
clux_type_t *check_build_union(clux_sema_t *sema, node_t *stmt);
clux_type_t *check_build_bitfield(clux_sema_t *sema, node_t *stmt);
clux_type_t *check_func_signature(clux_sema_t *sema, node_t *decl, int report);
clux_type_t *check_build_interface_decl(clux_sema_t *sema, node_t *decl);
clux_type_t *check_build_interface(clux_sema_t *sema, node_t *stmt);
void check_module_register_list(clux_sema_t *sema, node_t *block);
void check_module_register(clux_sema_t *sema, node_t *stmt);
void check_captures(clux_sema_t *sema, node_t *captures);
sema_dfa_entry_t *check_dfa_find(clux_sema_t *sema, const char *name);
void check_dfa_define(clux_sema_t *sema, node_t *name_node, int assigned);
void check_dfa_consume(clux_sema_t *sema, node_t *node, const char *name);
int check_dfa_target_is_unassigned(clux_sema_t *sema, node_t *left);
void check_dfa_assign_target(clux_sema_t *sema, node_t *left);
int *check_dfa_snapshot(clux_sema_t *sema, size_t *out_size);
void check_dfa_restore(clux_sema_t *sema, int *flags, size_t size);
void check_dfa_mark_push(clux_sema_t *sema);
void check_dfa_mark_pop(clux_sema_t *sema);
void check_dfa_capture_consumes(clux_sema_t *sema, node_t *captures);
void check_func_decl(clux_sema_t *sema, node_t *decl);
clux_type_t *check_value_bind_type(clux_value_t *value);
clux_value_t *check_safe_cast_gap(clux_sema_t *sema,
                                  clux_value_t *value,
                                  clux_type_t *target);
int check_implicit_init_hit(clux_type_t *target,
                            clux_type_t *source,
                            node_t *source_node);
int check_construct_init_hit(clux_type_t *target);
int check_init_hook_present(clux_type_t *target);
int check_class_slot_covered(clux_sema_t *sema,
                             clux_type_t *owner,
                             node_t *elem,
                             clux_value_t *value);
void check_class_init_protocol(clux_sema_t *sema,
                               clux_type_t *type,
                               node_t *node,
                               clux_value_t **values,
                               size_t elem_count,
                               int anon_slot);
void check_cond_bool(clux_sema_t *sema,
                     clux_value_t *cond,
                     node_t *node,
                     const char *what);
void check_stmt(clux_sema_t *sema, node_t *stmt);
int check_is_generic_use(clux_sema_t *sema, node_t *node);
clux_value_t *check_lookup_value(clux_sema_t *sema, node_t *node);
/* ---- T1.7 跨模块符号解析（US202612160001） ---- */
clux_module_t *check_module_of_name(clux_sema_t *sema, node_t *node);
clux_value_t *check_module_member_value(clux_sema_t *sema,
                                        clux_module_t *module,
                                        node_t *member_node);
clux_value_t *
check_prefix_value(clux_sema_t *sema, node_t *operand, clux_prefix_op_t op);
clux_value_t *check_binary_value(clux_sema_t *sema,
                                 clux_value_t *left,
                                 clux_value_t *right,
                                 clux_binary_op_t op,
                                 node_t *node);
clux_value_t *check_logic_value(clux_sema_t *sema,
                                clux_value_t *left,
                                clux_value_t *right,
                                const char *op,
                                node_t *node);
int check_magic_is_host(clux_type_t *type);
int check_magic_is_method(clux_type_t *type, const char *name);
int check_magic_accept_field(clux_type_t *type, const char *name);
int check_magic_accept_method(clux_type_t *type, const char *name);
clux_type_t *check_magic_unwrap(clux_value_t *value);
clux_value_t *check_magic_select_hook(clux_context_t *ctx,
                                      clux_value_t *current,
                                      clux_type_t *unwrapped,
                                      const char *prefer,
                                      const char *fallback,
                                      const location_t *loc,
                                      const char **hook);
clux_value_t *check_magic_invoke_hook(clux_sema_t *sema,
                                      clux_value_t *current,
                                      const char *hook,
                                      clux_value_t **extra,
                                      size_t extra_count,
                                      const location_t *loc);
const char *check_magic_binary_hook(clux_binary_op_t op);
int check_magic_is_compare_op(clux_binary_op_t op);
const char *check_magic_prefix_hook(clux_prefix_op_t op);
clux_value_t *check_magic_require_bool(clux_context_t *ctx,
                                       clux_type_t *rtype,
                                       const char *hook,
                                       clux_type_t *unwrapped,
                                       const location_t *loc);
clux_value_t *check_magic_binary_once(clux_sema_t *sema,
                                      clux_value_t *left,
                                      clux_value_t *right,
                                      clux_binary_op_t op,
                                      node_t *node);
clux_value_t *check_magic_prefix_once(clux_sema_t *sema,
                                      clux_value_t *operand,
                                      clux_prefix_op_t op,
                                      node_t *node);
clux_value_t *check_magic_assign_once(clux_sema_t *sema,
                                      clux_value_t *target,
                                      clux_value_t *value,
                                      node_t *node);
clux_value_t *check_magic_walk(clux_sema_t *sema,
                               clux_value_t *receiver,
                               check_magic_accept_fn accept,
                               const char *name,
                               const location_t *loc);
clux_value_t *check_magic_deref_once(clux_sema_t *sema,
                                     clux_value_t *operand,
                                     const location_t *loc);
clux_value_t *check_magic_index_once(clux_sema_t *sema,
                                     clux_value_t *receiver,
                                     clux_value_t *index,
                                     const location_t *loc);
clux_value_t *check_magic_slice_once(clux_sema_t *sema,
                                     clux_value_t *receiver,
                                     clux_value_t *lo,
                                     clux_value_t *hi,
                                     const location_t *loc);
clux_value_t *
check_field_value(clux_sema_t *sema, clux_value_t *left, node_t *right);
clux_value_t *
check_member_value(clux_sema_t *sema, clux_value_t *left, node_t *right);
clux_value_t *check_cast_value(clux_sema_t *sema,
                               clux_value_t *value,
                               node_t *type_node,
                               node_t *node);
void check_out_signature_clear(clux_sema_t *sema,
                               clux_type_t *param,
                               node_t *arg);
clux_value_t *check_call_value(clux_sema_t *sema,
                               node_t *node,
                               clux_value_t *callee,
                               clux_value_t **argv,
                               size_t argc);
clux_type_t *
check_decorator(clux_sema_t *sema, node_t *decorator, clux_type_t *subject);
clux_value_t *check_member_call_value(clux_sema_t *sema, node_t *node);
clux_value_t *check_magic_call_value(clux_sema_t *sema,
                                     node_t *node,
                                     clux_value_t *callee,
                                     clux_value_t **argv,
                                     size_t argc);
clux_value_t *
check_len_value(clux_sema_t *sema, node_t *node, clux_value_t *arg);
clux_value_t *check_expr(clux_sema_t *sema, node_t *node);
int check_modvar_name_is_const(clux_sema_t *sema, const char *name);
int check_modvar_name_typed(clux_sema_t *sema, const char *name);
int check_modvar_addr_operands_ready(clux_sema_t *sema, node_t *expr);
int check_modvar_init_is_const(clux_sema_t *sema, node_t *expr);
void check_modvar_resolve(clux_sema_t *sema, node_t *stmt);
int check_constraint_refs_param(node_t *node, vec_t *param_names);
int check_constraint_satisfied(clux_sema_t *sema,
                               clux_type_t *actual,
                               clux_type_t *req,
                               const location_t *loc);
void check_generic_constraints(clux_sema_t *sema, vec_t *tops);

#endif /* CLUX_TYPECHECK_INTERNAL_H */

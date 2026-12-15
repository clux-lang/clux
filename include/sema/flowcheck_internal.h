/* flowcheck_internal.h：检查期（flowcheck 层）拆分文件的 TU 间共享
   契约（T2.5，拆文件不拆层、单遍 DFA 语义不动）。拆分自原 flowcheck.c
   单 TU，static 函数跨文件共享升格为 external linkage，声明集中于此；
   pass_flowcheck 编排入口的契约声明仍在 pipeline.h（原名保持）。
   g_pc_builtin_types 表与其唯一消费方 flowcheck_is_builtin_type 同留
   flowcheck_dfa.c（保持 static）；flowcheck_out_host_t 自函数流中间摘出
   升格至此（out/walk 两组共用）。以下为 flowcheck.c 原头注释（算法
   语义全述，照旧生效）：*/

/* flowcheck 检查期（US202611280001 T11，delta-design 2.1/2.4、delta-spec
   5.12/5.14/6.7）：归一化终态树的结构守门检查。算法沿用旧检查
   通道重编排——物化/装饰器/类型演算检查已在语义期
   语义期（typecheck）完成，本 pass 只做归一化结构检查：
   - '$' 名字检查：声明注册点的用户源码 loc 名字叶（synthetic 标记
     豁免编译器合成名：$f$N id 叶/$closure$N/$env 等协议名）；
   - break/continue 位置：loop 深度 > 0（switch 不消费 break——
     exec 边界最近循环原则同构）；
   - DFA（§8.6）：函数体局部 var "use before assignment" + 模块级
     声明/定义分离扩展（5.14 规则 2：声明后补定义前的引用点报错）；
   - undeclared：表达式/类型位置的裸名叶查不到（模块帧全序可见，
     5.14 规则 6；内建类型白名单放行）；
   - no definition（5.14 规则 3/4）：无体 func 前向声明走 fixpoint
     表匹配（定义名挂 $f$N id 叶，树上按名匹配失效）；无体类型
     声明按模块帧同名定义判定。
   同层同名不同种类放行（5.12 规则 1 是允许要求非报错项）；defer
   退化形态零特判（desugar 已脱糖）。
   两遍协议：Phase 1 模块帧全序收集（顶层声明首个同名入表、后续
   同名只更新 defined——assigned 按首个声明形态登记，补定义的置位
   由 Phase 2 源码序 walk 应用，保 TDZ 时序正确）；Phase 2 源码序
   walk 逐语句检查。诊断全树收集完再返回（一次编译产出全部诊断）；
   干净走 identity 移交（out == tree_in，树仍归上游 arena，本 pass
   arena 仅承载检查 scratch，随 return 后 runner 销毁批量释放）。 */

#ifndef CLUX_FLOWCHECK_INTERNAL_H
#define CLUX_FLOWCHECK_INTERNAL_H

#include "sema/pass_ctx.h"

#include <string.h>

#include "parser/node.h"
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
#include "parser/node_enum_decl.h"
#include "parser/node_enum_variant.h"
#include "parser/node_field.h"
#include "parser/node_func_capture.h"
#include "parser/node_func_decl.h"
#include "parser/node_func_param.h"
#include "parser/node_func_type.h"
#include "parser/node_group.h"
#include "parser/node_implements.h"
#include "parser/node_interface_decl.h"
#include "parser/node_program.h"
#include "parser/node_rest.h"
#include "parser/node_slice.h"
#include "parser/node_stmt_assert.h"
#include "parser/node_stmt_bitfield.h"
#include "parser/node_stmt_class.h"
#include "parser/node_stmt_block.h"
#include "parser/node_stmt_defer.h"
#include "parser/node_stmt_do_while.h"
#include "parser/node_stmt_enum.h"
#include "parser/node_stmt_expr.h"
#include "parser/node_stmt_extern_cfunc.h"
#include "parser/node_stmt_extern_lib.h"
#include "parser/node_stmt_extern_var.h"
#include "parser/node_stmt_foreach.h"
#include "parser/node_stmt_import.h"
#include "parser/node_stmt_for.h"
#include "parser/node_stmt_func.h"
#include "parser/node_stmt_if.h"
#include "parser/node_stmt_interface.h"
#include "parser/node_stmt_return.h"
#include "parser/node_stmt_static_assert.h"
#include "parser/node_stmt_struct.h"
#include "parser/node_stmt_switch.h"
#include "parser/node_stmt_test.h"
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
#include "sema/sema_internal.h"

/* 名字绑定条目：文本零拷贝——直接借用树上/源码 loc 文本区间
   （[begin.offset, end.offset)），memcmp 比较，无分配无释放。 */
/* 同名通道（5.12/5.14）：模块级判重按通道进行——同通道同名的后续
   命中走声明/定义协议（既有为声明形态且当前为定义形态 = 补完合法，
   其余报 "duplicate declaration"）；跨通道同名（如 var x + struct x）
   共存不报（引用按种类分派，首项保证名字可见性）。kind_tag 记首发
   语句 kind：类型通道内跨亚种（struct vs type 别名等）同名同样报
   重复——与引擎 declare_value 通道语义一致。 */
#define PC_CHAN_VALUE 0 /* var / extern 值名 */
#define PC_CHAN_FUNC 1  /* func 值名 */
#define PC_CHAN_TYPE 2  /* struct/union/enum/type/bitfield/interface */

typedef struct _pc_bind_t {
  const char *text;
  size_t len;
  int is_type;          /* 0 = 值名字；1 = 类型名字 */
  int assigned;         /* DFA：有初值且非 undefined（TDZ 时序态） */
  int ever;             /* M3-1 单调 ever-assigned 位（US202612150001
                           规则 13）：任一路径赋过即 1；snapshot/restore/
                           merge 不触碰（天然跨分支单调），与 assigned 的
                           AND-merge 时序态分野——dead-dispose 判别用：
                           离场点 !assigned && !ever ⟺ 全路径从未初始化 */
  int defined;          /* 声明/定义分离：模块级是否存在定义（序无关终态） */
  int chan;             /* 同名判重通道（PC_CHAN_*） */
  node_kind_t kind_tag; /* 首发语句 kind（通道内亚种区分） */
  int declared_only;    /* 1 = 声明形态（无体/无值/无初值） */
  int out_param;        /* *out T 形参（5.17.1 规则1/4）：assigned 承载
                           must-init 履行态（0=out_pending）；名字叶读
                           豁免（指针值本身有效可读可传，仅解引用读受限） */
  int out_const;    /* *out const T 形参（5.17.1 规则3 时序门）：首
                           履行即 const 锁定点，之后再赋值违约（场景4） */
  int out_explicit; /* 显式 out 局部 var（5.17.1 规则7，`var x: out T =
                         undefined`）：帧退出 must-init 宿主——与隐式
                         TDZ 分野（隐式离场免检），全路径未消解即报
                         （场景1 文案） */
  node_t *decl;     /* 借用：FUNC 通道条目的 EXPR_FUNC_DECL 本体
                           （调用点守卫的形参类型可达性，C-2 用例1：
                           tdz-to-plain-ptr 签名级拦截） */
} flowcheck_bind_t;

/* struct 字段名（Phase 0 收集，文本借用树上 loc——identity pass 树
   存活期覆盖本 pass；层2 字段 TDZ 的字段清单）。 */
typedef struct {
  const char *text;
  size_t len;
} flowcheck_field_name_t;

typedef struct {
  const char *text; /* struct 名（借用） */
  size_t len;
  vec_t *fields; /* flowcheck_field_name_t*（pass arena） */
} flowcheck_struct_def_t;

typedef struct _pc_env_t {
  pipe_ctx_t *ctx;
  allocator_t *facade; /* pass arena 门面（vec 分配；free no-op） */
  vec_t *module;       /* 模块帧条目（Phase 1 全序收集） */
  vec_t *entries;      /* 当前帧条目（模块 walk 期 == module） */
  vec_t *marks;        /* 水位栈（size_t*，pass_arena_alloc） */
  vec_t *struct_defs;  /* flowcheck_struct_def_t*（Phase 0 收集，层2 字段表） */
  int in_frame;        /* 1 = 函数/测试帧：模块表仅可见性，DFA 豁免 */
  int loop_depth;      /* while/do-while/for 深度（switch 不入栈） */
  int failed;          /* 本 pass 已产诊断 */
  int oom;             /* 分配失败（出口统一报 OOM） */
  vec_t *explicit_hosts; /* M2-2 显式 out var 宿主表（帧级）：`var x: out T =
                            undefined` 注册时压入条目指针（arena 条目在块
                            水位截断后仍存活）；帧退出终态校验遍历本表
                            （env->entries 届时已被 body 块 mark_pop 截断） */
  int addr_of_exempt; /* M1-4 取址豁免标志（US202612150001 规则 5 覆盖②）：
                         `.&` 操作数是名字根成员链时置 1，链根名字的
                         use-before-assignment 报错跳过（地址转交非值
                         读取）；walk 窗口内保存恢复，嵌套不泄漏。 */
} flowcheck_env_t;

/* out 通道宿主（帧级）：must-init 宿主（*out T 形参，entry 非空）与
   字段 TDZ 宿主（钩子帧 self / out *T 形参，prefix 匹配 FIELD 条目）。
   帧退出终态校验依据（规则5 全路径合流后态 / 规则10 全字段消除）。 */
typedef struct {
  flowcheck_bind_t *entry; /* must-init 宿主条目；字段宿主为 NULL */
  const location_t *loc;   /* 形参名字 loc（must-init 诊断指位） */
  const char *prefix;      /* 字段宿主前缀文本（FIELD 条目匹配键） */
  size_t prefix_len;
  const char *label; /* 字段宿主诊断 label 文本 */
  size_t label_len;
} flowcheck_out_host_t;

bool flowcheck_is_builtin_type(const char *text, size_t len);
bool flowcheck_text_eq(const flowcheck_bind_t *entry,
                       const char *text,
                       size_t len);
bool flowcheck_text_has_dollar(const char *text, size_t len);
bool flowcheck_name_text(const location_t *loc,
                         const char **out_text,
                         size_t *out_len);
bool flowcheck_is_name_leaf(node_t *node);
flowcheck_bind_t *flowcheck_find(vec_t *entries, const char *text, size_t len);
flowcheck_bind_t *flowcheck_bind_name(flowcheck_env_t *env,
                                      vec_t *entries,
                                      const char *text,
                                      size_t len,
                                      int is_type,
                                      int assigned,
                                      int chan,
                                      node_kind_t kind_tag,
                                      int declared_only);
void flowcheck_dup_or_complete(flowcheck_env_t *env,
                               flowcheck_bind_t *hit,
                               int chan,
                               node_kind_t kind_tag,
                               int cur_is_def,
                               const location_t *loc,
                               const char *text,
                               size_t len);
void flowcheck_check_decl_name(flowcheck_env_t *env, node_t *name_node);
void flowcheck_reference(flowcheck_env_t *env, node_t *node);
void flowcheck_assign_target(flowcheck_env_t *env, node_t *left);
void flowcheck_mark_push(flowcheck_env_t *env);
void flowcheck_mark_pop(flowcheck_env_t *env);
int *flowcheck_snapshot(flowcheck_env_t *env, size_t *out_size);
void flowcheck_restore(flowcheck_env_t *env, int *flags, size_t size);
void flowcheck_merge(flowcheck_env_t *env, int *then_flags, size_t then_size);
bool flowcheck_fixpoint_has_func(flowcheck_env_t *env,
                                 const char *text,
                                 size_t len);
sema_fixpoint_func_t *flowcheck_fixpoint_func_by_id(flowcheck_env_t *env,
                                                    const char *text,
                                                    size_t len);
flowcheck_struct_def_t *
flowcheck_struct_find(flowcheck_env_t *env, const char *text, size_t len);
bool flowcheck_text_is_dotted(const flowcheck_bind_t *entry,
                              const char *base,
                              size_t base_len,
                              const char *field,
                              size_t field_len);
flowcheck_bind_t *flowcheck_hook_field_find(flowcheck_env_t *env,
                                            const char *base,
                                            size_t base_len,
                                            const char *field,
                                            size_t field_len);
void flowcheck_hook_bind_fields(flowcheck_env_t *env,
                                flowcheck_struct_def_t *def,
                                const char *self_text,
                                size_t self_len);
int flowcheck_field_member_split(node_t *node,
                                 const char **out_base,
                                 size_t *out_base_len,
                                 const char **out_field,
                                 size_t *out_field_len);
void flowcheck_hook_field_read(flowcheck_env_t *env, node_t *node);
void flowcheck_hook_field_mark(flowcheck_env_t *env, node_t *left);
bool flowcheck_type_prefix_is(node_t *node, const char *op);
bool flowcheck_param_type_is_out_ptr(node_t *ptype);
bool flowcheck_param_type_is_out_const_ptr(node_t *ptype);
bool flowcheck_param_type_is_ptr_out(node_t *ptype,
                                     const char **out_base,
                                     size_t *out_base_len);
void flowcheck_out_host_push(flowcheck_env_t *env,
                             vec_t *hosts,
                             flowcheck_bind_t *entry,
                             const location_t *loc,
                             const char *prefix,
                             size_t prefix_len,
                             const char *label,
                             size_t label_len);
void flowcheck_out_deref_fulfill(flowcheck_env_t *env, node_t *left);
void flowcheck_out_deref_read(flowcheck_env_t *env, node_t *node);
flowcheck_struct_def_t *flowcheck_hook_frame_info(flowcheck_env_t *env,
                                                  node_t *decl,
                                                  const char **out_self,
                                                  size_t *out_self_len,
                                                  const char **out_method);
bool flowcheck_callee_def_name(node_t *callee, const char **text, size_t *len);
node_t *flowcheck_out_arg_target(node_t *arg, int *bare);
bool flowcheck_field_path_build(flowcheck_env_t *env,
                                node_t *node,
                                char **out_text,
                                size_t *out_len);
void flowcheck_out_ptr_target_clear(flowcheck_env_t *env, node_t *arg);
void flowcheck_field_entries_clear(flowcheck_env_t *env,
                                   const char *text,
                                   size_t len);
void flowcheck_out_call_guard(flowcheck_env_t *env, node_t *call);
void flowcheck_walk_value(flowcheck_env_t *env, node_t *node);
void flowcheck_walk_params(flowcheck_env_t *env, node_t *params);
void flowcheck_walk_capture_types(flowcheck_env_t *env, node_t *captures);
void flowcheck_register_captures(flowcheck_env_t *env, node_t *captures);
void flowcheck_walk_type(flowcheck_env_t *env, node_t *node);
void flowcheck_walk_func_decl(flowcheck_env_t *env, node_t *decl);
void flowcheck_walk_stmt(flowcheck_env_t *env, node_t *stmt);
bool flowcheck_module_type_defined(flowcheck_env_t *env,
                                   const char *text,
                                   size_t len);
void flowcheck_walk_module_stmt(flowcheck_env_t *env, node_t *stmt);
void flowcheck_declare_module(flowcheck_env_t *env, node_t *stmt);
void flowcheck_collect_struct_fields(flowcheck_env_t *env, node_t *stmt);

#endif /* CLUX_FLOWCHECK_INTERNAL_H */

#ifndef _H_CBE_INTERNAL_
#define _H_CBE_INTERNAL_
/* cbe 内部共享头（naming/transform/printer 与白盒测试共用）。
   US202612100001 delta-design D1：三文件共用 ctx 与错误通道；
   对外面仅 include/cbe/cbe.h。按项目惯例（sema_internal.h 先例）
   落 include/cbe/ 供 tests 直引。 */
#include "cbe/cbe.h"
#include "core/error.h"
#include "core/location.h"
#include "parser/node.h"
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif

/* ---- cbe.c：共享错误工具（transform/printer 复用，D1 错误通道） ---- */

/* 消解表条目：原 clux 名（键，可含 $）→ 消解后 C 符号（值）。
   批 26 机械渲染：退化函数与挂载 var 共用同一 id 叶（N2 协议本意），
   条目按 clux 名唯一，双符号独立惰性分配——c_symbol=函数符号，
   c_symbol_var=挂载 var 消歧符号（"<hash>_<name>_m"），未用侧为 NULL。
   三 string_t 所有权归条目，条目所有权归表，表归 cbe_ctx_t。 */
typedef struct {
  string_t *clux_name;
  string_t *c_symbol;
  string_t *c_symbol_var;
} cbe_name_entry_t;

/* 单次 cbe_emit_program 调用的共享上下文（栈分配，生命周期归该次调用）。
   errors 为借用（所有权归 cbe_result_t.errors），transform/printer 经
   它 push 诊断（构造名+源位置+消息）。name_table 为 $ 消解表
   （cbe_name_entry_t*，懒创建，naming.c 消解期维护）。 */
typedef struct {
  allocator_t *a; /* 输出期分配通道 */
  vec_t *errors;  /* clux_error_t* 错误通道（借用 result->errors） */
  const char
      *module_hash; /* program_t 模块 id 短 hash（D3 前缀输入），可 NULL */
  const char *module_name; /* program_t 模块名（D8 产物文件名），可 NULL */
  const char *output_dir;  /* 输出目录（D8 分层布局根），可 NULL */
  vec_t *name_table;       /* cbe_name_entry_t* 消解表（D3 规则 2），可 NULL */
  vec_t
      *exported_names; /* string_t* 导出声明原始名（M2-3 D5 可见性），可 NULL */
  node_t *entry_main; /* 入口模块顶层 STMT_FUNC main（M2-6 D6 入口协议），
                          transform 登记、printer 消费生成 cluxrt_entry
                          跳板；无 main（库模块）为 NULL */
} cbe_ctx_t;

/* kind → 构造中文名（错误通道文案）。未收录 kind 走静态缓冲区
   "kind<N> 构造"（单次错误构造内短生命周期使用）。 */
const char *cbe_kind_desc(node_t *node);

/* 走错误通道报"构造 X 尚不支持 C 后端输出"并返回 false
   （统一文案，禁止静默跳过/兜底原文输出）。 */
bool cbe_fail_unsupported(cbe_ctx_t *ctx, node_t *node, const char *desc);

/* ---- naming.c：模块前缀 + $ 消解（D3） ---- */

/* D3 规则 1+2：模块级符号 = "<module_hash>_<name>"，合成名 $→_；
   消解后与既有符号碰撞则追加原名的 FNV-1a 短 hash 后缀消歧；
   同 ctx 重复消解幂等（表命中直返副本）。hash 缺失（裸 program——
   模块未锚定）或入参非法返回 NULL，调用方走错误通道。
   返回新 string_t（所有权归调用方，delete_string 释放）。 */
string_t *cbe_naming_module_symbol(cbe_ctx_t *ctx, const char *name);

/* 挂载 var 消歧符号（批 26 机械渲染）：<module_hash>_<name>_m（尾 _m
   与同名函数符号消歧），碰撞消歧同 module_symbol；条目按 clux 名共享
   ——先注册侧建条目（另一符号 NULL），后注册侧命中补建，幂等返副本。 */
string_t *cbe_naming_var_symbol(cbe_ctx_t *ctx, const char *name);

/* 只查不注册：按原 clux 名查表，命中返条目借用（读 c_symbol），
   未命中 NULL。printer 调用点消解本模块前缀名用。 */
cbe_name_entry_t *cbe_naming_lookup(cbe_ctx_t *ctx, const char *name);

/* 消解表清理：逐条目释放（clux_name + c_symbol + c_symbol_var +
   条目本体）再删表。cbe_emit_program 两条退出路径均须调用
   （表条目走 allocator 通道）。 */
void cbe_naming_table_destroy(cbe_ctx_t *ctx);

/* 导出名登记（M2-3 D5 导出传递性）：export 槽非空的顶层声明在注册名
   后调用，登记原始 clux 名；幂等（重复登记跳过）。表懒创建，条目为
   string_t*（名正本），清理归 cbe_naming_exported_destroy。 */
bool cbe_naming_mark_exported(cbe_ctx_t *ctx, const char *name);

/* 导出名查询：printer 渲 .h 段时对引用的用户类型名判可见性——未导出
   不得进 .h（否则跨文件引用非导出符号，编译拒绝且产物自相矛盾）。
   表不存在/未命中返回 false。 */
bool cbe_naming_is_exported(cbe_ctx_t *ctx, const char *name);

/* 导出名表清理：逐名 delete_string 再删表（cbe_emit_program 两条退出
   路径均须调用）。 */
void cbe_naming_exported_destroy(cbe_ctx_t *ctx);

/* ---- validate.c：入口常驻趟（#529 架构件批） ---- */

/* cbe 入口常驻趟：PROGRAM 校验 + 顶层借用视图构建（顶层 STMT_TEST
   擦除——擦除通道首个落地场景，program_t 只读契约下不删本体）+
   冻结 kind 白名单全树校验（超范围提前报英文错；豁免通道=transform
   现行零足迹跳过分支：interface/comptime/泛型原式，整子树跳过）。
   返回视图 vec（元素为借用顶层节点指针，容器不持有元素所有权，
   cbe_emit_program 两条退出路径 delete_vec 释放）；失败 NULL。 */
vec_t *cbe_entry_trip(cbe_ctx_t *ctx, node_t *decls);

/* ---- transform.c：program_t → C AST（kind 分派，D2） ---- */

/* 两遍 walk：pass1 顶层只认 STMT_FUNC 并按声明序注册函数名进消解表
   （幂等）；pass2 逐函数体验证。仅做 kind 白名单校验（不产新树——
   复用输入 node_t），未覆盖 kind 显式报错"构造 X 尚不支持 C 后端输出"
   （禁止兜底原文输出——unparse 前车之鉴）。M1-6 实装 trivial 子集。
   #529 起收入口趟产出的顶层借用视图（PROGRAM 检查与 STMT_TEST
   跳过分支已前移入口趟删除）。 */
bool cbe_transform(cbe_ctx_t *ctx, vec_t *decls);

/* ---- printer.c：C AST → C11 文本 + 落盘（D5/D8） ---- */

/* C AST（复用 node_t）→ C11 文本：缩进布局、运算符优先级最小加括号、
   非 export 函数 static 前置声明合成（不进 parser——产物侧结构）；
   .c/.h 落盘（<output_dir>/src/<module_name>.c/.h）。M1-6 实装：
   trivial 子集；cluxrt 复制 M2-5。#529 起收入口趟产出的顶层借用
   视图（与 transform 同一 vec）。 */
bool cbe_printer(cbe_ctx_t *ctx, vec_t *decls, cbe_result_t *result);

#ifdef __cplusplus
}
#endif
#endif

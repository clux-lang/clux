/* transform_internal.h：transform（program_t → C AST 验证）拆分文件的
   TU 间共享契约（M2-1 后拆分，US202612100001 delta-design D2）。拆分自
   原 transform.c 单 TU，static 函数跨文件共享升格为 external linkage，
   声明集中于此；cbe_transform 编排入口的契约声明仍在 cbe_internal.h
   （原名保持）。原 transform.c 头注释算法语义全述照旧生效：
   C AST = CLUX AST 子集复用：仅做 kind 白名单校验，不产新树。顶层白名单
   （M2-2 起四类）：STMT_FUNC 函数、STMT_STRUCT/STMT_UNION
   类型声明，逐节点先经 naming 按声明序注册名字（幂等，printer 前置
   声明/调用点消解共用）再验证；未覆盖 kind 显式报错"构造 X 尚不
   支持 C 后端输出"（含构造名与源位置；禁止静默跳过/兜底原文输出——
   unparse 前车之鉴）。#547 起 class 在 sema classdown 趟（表位 18，US202612180001 起自 17 顺移）已
   退化为 struct，class kind 永不到达 cbe，白名单不再含 class 形态。 */
#ifndef _H_CBE_TRANSFORM_INTERNAL_
#define _H_CBE_TRANSFORM_INTERNAL_
#include "cbe/cbe_internal.h"
#ifdef __cplusplus
extern "C" {
#endif

/* ---- transform.c：源码区间文本工具（location offset 为源码指针） ---- */

/* 叶子/符号节点的源码区间文本复制（NUL 结尾，调用方 allocator_free）。
   location 无效（NULL/合成/越界）返回 NULL。 */
char *loc_text_dup(cbe_ctx_t *ctx, node_t *node);

/* symbol 区间文本首 '[' 尾 ']'（[]T 切片/[N]T 数组共用前缀形态，
   "[]" 与 "[2]" 均命中；切片/数组由左子是否缺失区分——形态对照
   先例 typecheck_type.c）。 */
bool loc_text_is_brackets(node_t *node);

/* 源码区间文本与给定字面量全等比较（node 须非 NULL）。 */
bool loc_text_is(node_t *node, const char *text);

/* ---- transform_type.c：类型表达式（M1 标量叶子 + *T；M2-1 增 []T；
   M2-2 增 ?T 与顶层类型声明验证） ---- */

bool tr_type(cbe_ctx_t *ctx, node_t *type);

/* 顶层类型声明验证（M2-2）：struct/class 字段平铺 + tag union（cunion
   显式拒绝）；名字经 naming 注册，成员仅 FIELD 放行。 */
bool tr_struct(cbe_ctx_t *ctx, node_t *stmt);
bool tr_union(cbe_ctx_t *ctx, node_t *stmt);
bool tr_enum(cbe_ctx_t *ctx, node_t *stmt);
bool tr_type_alias(cbe_ctx_t *ctx, node_t *stmt);

/* bitfield 声明验证（#520）：底层限 u8/u16/u32/u64、字段有名+数字
   宽度、至少一字段；C 表示 = C 位域 typedef（printer 渲段定夺）。 */
bool tr_bitfield(cbe_ctx_t *ctx, node_t *stmt);

/* 泛型类型声明模板原式判据（M2-7b 批 10）：struct/class/union 带
   generics 槽即模板——solidify 已物化具体实例，原式零 C 足迹；
   transform 主循环与 printer pass1 须同判据跳过（双层跳过原则）。 */
bool tr_is_generic_type_decl(node_t *stmt);

/* 函数值挂载条目判据（M2-7b）：顶层 STMT_VAR 且 value 为 EXPR_CONSTRUCT、
   构造类型叶文本以 "$closure$" 开头（闭包退化物化的函数一等值挂载）。
   C 中函数即符号，挂载条目零 C 代码足迹；transform 主循环/预扫描与
   printer vars 段须同判据跳过（双层跳过原则）。 */
bool tr_is_func_value_mount(node_t *stmt);

/* ---- transform_expr.c：表达式（M1 白名单） ---- */

bool tr_expr(cbe_ctx_t *ctx, node_t *node);

/* ---- transform_stmt.c：语句（M1 白名单） ---- */

bool tr_stmt(cbe_ctx_t *ctx, node_t *node);

#ifdef __cplusplus
}
#endif
#endif

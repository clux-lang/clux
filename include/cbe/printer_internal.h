/* printer_internal.h：printer（C AST → C11 文本）拆分文件的 TU 间共享
   契约（M2-1 后拆分，US202612100001 delta-design D5/D8）。拆分自原
   printer.c 单 TU，static 函数跨文件共享升格为 external linkage，声明
   集中于此；cbe_printer 编排入口的契约声明仍在 cbe_internal.h（原名
   保持）。原 printer.c 头注释算法语义全述照旧生效：
   职责：标量类型映射（D4）、缩进布局、运算符优先级最小加括号、
   顶层类型定义渲染（M2-2：struct/class 字段平铺、tag union 变体按
   tag 命名、?T 双表示按元素 C 表示静态选定）、
   非 export 函数 static 前置声明合成（产物侧结构，M1-1 定夺不进
   parser）、.c/.h 落盘（<out>/src/<module>.c/.h）；printer 收口
   运算符白名单（未收录运算符显式报错，禁止静默兜底原文输出）；
   调用点/定义名经 cbe_naming_lookup 换模块前缀名；export→.h 原型
   +外部链接、非 export→static 前置声明+static 定义。 */
#ifndef _H_CBE_PRINTER_INTERNAL_
#define _H_CBE_PRINTER_INTERNAL_
#include "cbe/cbe_internal.h"
#ifdef __cplusplus
extern "C" {
#endif

/* ---- 渲染共享状态（跨 .h 原型/.c 渲染两段共享，cbe_printer 栈置） ---- */

typedef struct {
  cbe_ctx_t *ctx;
  string_t *out;
  int depth;
  string_t *typedefs;   /* 值类型 typedef 文本累积（.h 段注册，批 25 分流） */
  string_t *typedefs_c; /* 值类型 typedef 文本累积（.c 段注册，fwd_c 后插） */
  vec_t *
      typedef_names; /* 已注册 typedef mangle 名（string_t*，去重，跨 h/c 共享） */
  bool in_header;    /* 正渲 .h 段（原型/导出类型定义，M2-3 门禁） */
  vec_t *locals; /* 当前函数局部名 node 集合（批 26 R4：形参+体内 STMT_VAR，
                  pr_locals_reset 每函数重建，命中渲原文不消解） */
  vec_t *void_params; /* 当前函数未引用形参名 node 集合（批 32
                         unused-parameter 治理：pr_unused_params_reset
                         每函数重建，pr_block 开括号后发射 "(void)x;"
                         并清空，嵌套块不重发射） */
  bool void_env; /* 合成 env 首参（clux_env）未被函数体引用（T2.2b：
                    pr_unused_params_reset 置位，pr_block 开括号后发射
                    "(void)clux_env;" 并复位，嵌套块不重发射） */
} pr_t;

/* ---- 优先级刻度（prec 越大结合越紧；表达式最小加括号共用） ---- */

#define PR_PREC_ATOM 100     /* 字面量/标识符/调用/括号组 */
#define PR_PREC_AS 95        /* binary-as 转型 */
#define PR_PREC_UNARY 90     /* 一元前缀 */
#define PR_PREC_SUBSCRIPT 92 /* 下标后缀 a[i]（M2-7b 批 10） */
#define PR_PREC_ASSIGN 1     /* 赋值（右结合） */
#define PR_PREC_POSTFIX (-2) /* 后缀形态：M1 无后缀运算符 */
#define PR_PREC_UNKNOWN (-1) /* 未收录运算符/构造 */

/* ---- printer.c：共享文本工具 + 落盘（所有拆分文件复用） ---- */

bool pr_out_str(pr_t *pr, const char *text);
void pr_out_indent(pr_t *pr);

/* location 无效返回 false（叶子渲染依赖源码区间文本）。 */
bool loc_valid(const location_t *loc);

bool pr_loc_is(node_t *node, const char *text);
bool pr_append_loc(pr_t *pr, node_t *node);
bool pr_append_numeric(pr_t *pr, node_t *node);

/* 批 26 机械渲染 R2/R4：标识符渲名消解。R4 局部名集合命中渲原文
   （局部 var/形参与模块级符号无前缀关系）；未命中走消解表——挂载
   var 符号（c_symbol_var）优先（值位置标识符语义），再函数符号
   （c_symbol），miss 渲原文（外模块/内建）。 */
bool pr_append_ident(pr_t *pr, node_t *ident);

/* R4 局部名集合按函数重建：清空后收集形参名 + 体内所有 STMT_VAR 名
   （node 指针平面收集，渲染期按 node 比对）。 */
void pr_locals_reset(pr_t *pr, node_t *func_stmt);

/* 批 32 unused-parameter 治理：未引用形参名集合按函数重建（体内无引用
   的形参名 node 入 void_params）。引用判定=函数体子树任意标识符与形参名
   源码区间文本相同；嵌套函数子树跳过（独立作用域，捕获发生在挂载点）。 */
void pr_unused_params_reset(pr_t *pr, node_t *func_stmt);
cbe_name_entry_t *pr_lookup_loc(cbe_ctx_t *ctx, node_t *node);
bool pr_loc_is_brackets(node_t *node);

/* T2.2b env 首参 ABI——跨模块 clux 符号形态判别：sema 输出期消解写回
   的调用点名带 "<module_hash>_" 前缀（8 hex + '_'，cbe_naming 规则 1），
   名字注册在定义方模块消解表，消费方 emit 期 lookup miss。FFI cfunc
   渲用户裸名（printf 等），以该前缀形态区分两 miss 通道：前缀命中=
   跨模块 clux 函数（注入 clux_env），否则 FFI/内建（豁免不注入）。
   消费面三处同步：EXPR_CALL 渲染、pr_body_uses_env 扫描、#len class
   通道（printer_expr.c / printer.c）。 */
bool pr_loc_is_module_prefixed(node_t *node);

/* ---- printer_type.c：类型渲染（D4 标量映射 + slice/指针/?T） ---- */

bool pr_type(pr_t *pr, node_t *type);
bool pr_type_then_name(pr_t *pr, node_t *type, node_t *name);

/* #some/#none optional 构造渲染（M2-7b 批 18）：base 为元素类型表达式
   （arg0 天生类型节点，无需 mount 回填），value NULL=none 形态，min 为
   调用方（pr_expr_min）优先级下界——零开销 some 直渲值须继承结合性
   语境。零开销（元素 C 表示尾 '*'）some 直渲值/none 渲 NULL；非零开销
   注册 clux_opt_<elem> typedef（与 pr_optional_type 同一通道），渲
   C11 复合字面量 (clux_opt_<elem>){ <value>, true } / (clux_opt_<elem>){0}。 */
bool pr_optional_construct(pr_t *pr, node_t *base, node_t *value, int min);

/* []T 元素 leaf → clux_slice_<elem> typedef 名（首遇注册，去重直出；
   M2-7b 批 15：表达式侧切片复合字面量渲染复用）。 */
bool pr_slice_type(pr_t *pr, node_t *elem);

/* 顶层类型声明渲染（M2-2）：struct/class 字段平铺、tag union 变体按 tag
   命名（struct{tag,union{...}} as 形态）；渲到 pr->out（主流程切独立串，
   与 typedefs 收集隔离——字段嵌套 ?T/[]T 注册不得撕裂类型定义文本）。 */
bool pr_type_def(pr_t *pr, node_t *stmt);

/* 聚合类型前置声明（批 22 修复 1）：typedef struct/union <前缀名>
   <前缀名>;——声明与定义分离，递归指针字段与值 typedef 前置引用用户
   类型均依赖之；enum/type 别名零足迹直通。 */
bool pr_type_forward_decl(pr_t *pr, node_t *stmt);

/* ---- printer_expr.c：表达式最小加括号渲染 ---- */

bool pr_expr_min(pr_t *pr, node_t *node, int min);

/* ---- printer_stmt.c：语句/函数签名渲染 ---- */

bool pr_block(pr_t *pr, node_t *block);

/* 签名渲染色（US202612180001 v2 D6/T3.1）：
   PROTO_H——.h export 原型：orig 注释（orig ≠ 渲染名时）；
   FWD_LOCAL——.c static 前置声明：零标注（与定义同文件紧邻，注释
   不重复）；
   DEFINITION——.c/.h 函数定义：orig 注释 + UNUSED 槽 presence 渲
   __attribute__((unused)) 前缀（下游 cc 零 -Wunused-function）。 */
typedef enum {
  PR_SIG_PROTO_H,
  PR_SIG_FWD_LOCAL,
  PR_SIG_DEFINITION,
} pr_sig_site_t;

bool pr_signature(pr_t *pr, node_t *stmt, bool is_static, pr_sig_site_t site);

/* ---- extern 声明渲染（US202612170002 T1.3）----
   原型/声明渲进声明方 .c 声明区（';' 由调用方拼）：名渲裸名原文
   （lib alias 不进 C 符号名）；形参表尾孤立 rest 渲 `...`（C11
   variadic 原型）；extern lib 零渲染（纯 clux 侧登记）。 */
bool pr_extern_cfunc_proto(pr_t *pr, node_t *stmt);
bool pr_extern_var_decl(pr_t *pr, node_t *stmt);

#ifdef __cplusplus
}
#endif
#endif

/* N5 anon_raii（US202611280001 T10a/T10b，delta-design 2.1/2.9、
   delta-spec 6.7 表行 6）：匿名具名化 + RAII dispose/lift/unwind 展开
   收口。
   - 匿名具名化：全树预扫描 TYPE 槽 NULL 的 EXPR_CONSTRUCT →
     nonamed$N（pass 独立计数，收集序编号）；克隆期 TYPE 槽回填
     名字叶；收尾按收集序合成 struct nonamed$N { ... } 追加 PROGRAM
     末尾（字段名取 CONSTRUCT_FIELD NAME，类型按 VALUE 字面量推断：
     bool / 带后缀数值以后缀定类型 / 无后缀整数默认 i32，非字面量
     置 NULL 等检查期分期——类型锚点经 N1..N4 克隆链交替已失效，
     树上类型解析只能走 TYPE 槽）；
   - disposable 识别：STMT_VAR TYPE 槽经 n5_type_eval（check-1 同款
     树上求值：scope 按名查 TYPE 值 + 前缀七操作符 + 元组）解出引擎
     类型，n5_type_needs_dispose 谓词（钩子判定走本 pass 预扫描的
     fixpoint 方法表——phase_a 不填充 sema->methods，N5 自建
     __dispose__ 钩子表：模块级方法名叶 $f$N → fixpoint key
     "S.__dispose__" 尾段反解）；
   - unwind 统一栈：defer 条目（N2 产物原位 `var $defer$N: $closure$M`
     识别）与 dispose 条目（局部 disposable var）同栈登记，登记序即
     执行逆序；块尾 / return / break / continue 按双水位（func_mark /
     loop_mark）+ 块级 base LIFO 展开——defer 先声明则析构后执行；
     N1 已插的 defer 退出点调用（$defer$N.$callee(...) 形态）摘除，
     展开点统一重发（与 dispose 调用交错）；
   - $dispose$T 合成函数：pass 内按引擎类型指针去重登记（成分递归
     登记保证被引用成分必然同批存在），收尾按登记序追加 PROGRAM
     末尾；五种展开体（struct 钩子+逆声明序字段 / ?T 载荷 / [N]T
     逆序循环 / tag union is 判定链 / 元组逆序下标）+ 类型表达式按
     kind 递归重建；mangling：类型名中 [A-Za-z0-9_$] 保留，其余字节
     转 $xHH；
   - #dispose 脱糖：裸名字实参查 binds 类型、非裸叶实参经类型重放
     器（n5_expr_type）——指针实参取基类型直传、disposable 实参自
     动 .&；谓词假 / 类型不可解析返回裸实参克隆（不留 exec 无法执行
     的 builtin）；
   - 树上类型重放器（T10b）：delta-design 2026-11-30 裁决下
     type_results 按固化树节点指针记录，N5 输入是 N4 克隆产物、指针
     全变，sema_get_node_type 查询失效——n5_expr_type 在输入树上重
     放表达式类型（CALL→顶级函数表返回类型/闭包实例 $callee 字段
     func 返回类型、CONSTRUCT→TYPE 槽 n5_type_eval、名字→binds/
     scope、.&→PTR、.*→解基类型、成员访问→struct 字段）。覆盖三用
     途：lift 临时根判定、#dispose 非裸叶实参、$ret 物化 return 值
     根类型；
   - lift 临时提升（T10b，§4.17 P3，lift.c 同构平移）：语句槽克隆
     武装（lift_active）/惰性父（&&/||/?:）整棵解除/函数定义子树解
     除/var/return VALUE 槽顶层直通（skip_top）——临时根（disposable
     的 CALL/CONSTRUCT）先克隆（子树解除武装）再捕获为 $tmp$N 替身；
     flush 在槽边界：var 提升到语句前、$dispose$T($tmp.&) 逆序追加语
     句后；
   - $ret 物化（§4.17.3）：return 捕获非空或值子树引用本 unwind 区
     间待析构绑定 → var $ret$N: T = <expr> → [$tmp 析构] → [unwind]
     → return $ret$N；类型取值根重放类型，缺失退 unwind 条目登记类
     型，皆无不物化（泄漏保守正确）；
   - 循环降维零 flag（§4.17 P3）：cond/update（for 另含 init）含临
     时根的 while/do-while/for 统一降为 for(;;) + 段内 gate 块（临时
     每轮声明每轮析构）；do-while 体内直接层 continue 前同构前插独
     立 gate；for 的 update gate 入 UPDATE 槽。
   模块级（top_level）var 不做 dispose 登记、无块尾 unwind（模块级
   disposable var 由检查期拒绝）；#dispose 模块级边缘仍可查 binds。
   模块级（top_level）var 不做 dispose 登记、无块尾 unwind（模块级
   disposable var 由检查期拒绝）；#dispose 模块级边缘仍可查 binds。
   合成文本/名字经 n5_text_node 投 sema->mount_arena（树上 loc offset
   是文本指针，pass arena 链交替中被销毁，挂载文本须跨 pass 存活至
   输出期）；瞬态 scratch（栈条目/binds/登记表）走 engine 主
   allocator，块边界截断 / 收尾时释放。幂等性：匿名构造复跑已回填
   （零收集）、$dispose$T 合成复跑经既有顶级函数名预扫描去重；
   块尾 unwind 调用复跑会重复展开（与旧管线 emit 同性质，dispose
   调用与源级 #dispose 脱糖产物树上不可区分，不做摘除重发）。 */
#include "sema/pass_ctx.h"
#include "sema/sema_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/allocator.h"
#include "core/location.h"
#include "core/vec.h"
#include "engine/array.h"
#include "engine/context.h"
#include "engine/optional.h"
#include "engine/ptr.h"
#include "engine/qualifier.h"
#include "engine/scope.h"
#include "engine/slice.h"
#include "engine/struct.h"
#include "engine/tuple.h"
#include "engine/type.h"
#include "engine/union.h"
#include "engine/value.h"
#include "parser/node.h"
#include "parser/node_assign.h"
#include "parser/node_binary.h"
#include "parser/node_builtin.h"
#include "parser/node_call.h"
#include "parser/node_construct.h"
#include "parser/node_construct_field.h"
#include "parser/node_field.h"
#include "parser/node_func_decl.h"
#include "parser/node_func_param.h"
#include "parser/node_group.h"
#include "parser/node_literal.h"
#include "parser/node_program.h"
#include "parser/node_stmt_block.h"
#include "parser/node_stmt_do_while.h"
#include "parser/node_stmt_expr.h"
#include "parser/node_stmt_for.h"
#include "parser/node_stmt_func.h"
#include "parser/node_stmt_if.h"
#include "parser/node_stmt_jump.h"
#include "parser/node_stmt_return.h"
#include "parser/node_stmt_switch.h"
#include "parser/node_stmt_var.h"
#include "parser/node_stmt_while.h"
#include "parser/node_struct_decl.h"
#include "parser/node_stmt_struct.h"
#include "parser/node_struct_member.h"
#include "parser/node_subscript.h"
#include "parser/node_switch_branch.h"
#include "parser/node_ternary.h"
#include "parser/node_tuple.h"
#include "sema/fixpoint.h"

/* ---- 数据结构 ---- */

/* 生命周期钩子（模块级方法，N4 全局化产物）：struct 名 + 方法名
   （__dispose__/__init__/__init_copy__）+ 方法 id 叶文本（$f$N，
   合成体钩子调用的 callee）+ self/第二形参形态。 */
typedef struct {
  char *struct_name; /* channel：fixpoint key 头段 */
  char *method;      /* channel：fixpoint key 尾段 */
  char *id_name;     /* channel：方法名叶 $f$N 文本 */
  int self_ptr;      /* self 形参类型为指针形态 → self 直传 */
  int src_ptr;       /* __init_copy__ 第二形参指针形态 → 源取 .& */
  int init_single; /* __init__ 有非 self 形参（param1 TYPE 槽已记录，
                        批F-3 裁决三：有钩子必须用钩子，形参个数与匹配
                        由退化产物的调用交验报错） */
  node_t *init_param_type; /* __init__ 首个非 self 形参 TYPE 槽（输入树借用，
                              plan 时惰性求值——scan 期类型面未定型，任意
                              形参个数都记录，$tmp:U 中转标注用） */
} n5_hook_t;

/* 匿名构造条目（预扫描收集，输入树借用）。 */
typedef struct {
  node_t *node; /* 输入树 TYPE 槽 NULL 的 EXPR_CONSTRUCT */
  char *name;   /* channel：nonamed$N */
  int consumed; /* #444 批次2：整槽逐字段退化消费（收尾合成跳过空壳） */
} n5_anon_t;

/* 块级名字绑定（#dispose 裸名字实参 / disposable 判定的查名面）。 */
typedef struct {
  char *name;        /* channel */
  clux_type_t *type; /* 引擎类型（借用，可 NULL=未解析） */
} n5_bind_t;

/* unwind 统一栈条目：defer（重发 $defer$N.$callee 调用）或
   dispose（$dispose$T(varname.&) 调用），登记序即执行逆序。 */
typedef struct {
  int is_defer;
  const location_t *loc; /* 借用输入树（var 语句位） */
  char *name;            /* channel：defer=$defer$N；dispose=目标变量名 */
  const char *callee;    /* dispose：$dispose$T（mount_arena 借用） */
  clux_type_t *type;     /* dispose：条目类型（$ret 物化 unwind 反查） */
} n5_ref_t;

/* 顶级函数表条目（树上类型重放器）：id 叶文本 → RETURN 槽类型表达式
   借用。N2/N3/N4 后全树函数均在顶级；闭包实例 var 名与函数 id 同名
   （$callee 协议），id 直调与闭包实例调用统一经本表重放返回类型。 */
typedef struct {
  char *id_text;    /* channel */
  node_t *ret_expr; /* 借用输入树（RETURN 槽），可 NULL=void/无 */
  node_t *params;   /* 借用输入树（PARAMS 槽），可 NULL=无（实参传递退化） */
} n5_func_t;

/* lift 临时条目（§4.17 P3 语句槽捕获，flush 在槽边界）。 */
typedef struct {
  char *name;            /* channel：$tmp$N */
  node_t *type_node;     /* 预渲染类型表达式（emit 时移入提升 var） */
  const char *callee;    /* mount_arena 借用：$dispose$T */
  const location_t *loc; /* 借用输入树 */
  node_t *value;         /* 临时根克隆体（emit 时移入提升 var） */
  clux_type_t *type;     /* 引擎类型（借用；#444 批次2提升 var 到位构造用） */
} n5_lift_temp_t;

/* $dispose$T 合成登记（类型指针去重 + 成分递归登记）。copy/assign 表
   复用同构（callee 前缀分 $copy$/$assign$）。assign 款跨型（鸭子互赋）
   条目 src_type != NULL：callee 为 $assign$<dst>$<src>，合成体参数
   self: *dst / o: *src、跳过宿主 __assign__ 钩子纯按字段转交。 */
typedef struct {
  clux_type_t *type;     /* 引擎类型（借用）= 目标侧 dst */
  clux_type_t *src_type; /* ASSIGN 跨型：源侧 src（借用，NULL=同型） */
  location_t loc;        /* 首登记使用点（拷贝，offset 借输入树文本） */
  const char *callee;    /* mount_arena：$dispose$<mangled> */
} n5_dispose_entry_t;

/* 生命周期合成函数族模式：dispose（析构）/copy（拷贝构造）/
   assign（赋值）。mangle/register/谓词按 mode 参数化，容器款
   copy/assign 延后（.#take 破坏性取载荷无借用读取面）。 */
typedef enum n5_life_mode {
  N5_LIFE_DISPOSE,
  N5_LIFE_COPY,
  N5_LIFE_ASSIGN,
} n5_life_mode_t;

typedef struct {
  pass_ctx_t *ctx;
  allocator_t *facade;  /* pass arena 门面：产物树分配通道 */
  allocator_t *channel; /* engine 主 allocator：瞬态 scratch */
  clux_sema_t *sema;
  sema_fixpoint_t *fp;
  vec_t *hooks;        /* n5_hook_t*（驱动器收尾释放） */
  vec_t *anons;        /* n5_anon_t*（收集序） */
  vec_t *stack;        /* n5_ref_t*（unwind 统一栈） */
  vec_t *binds;        /* n5_bind_t*（块级名字栈） */
  vec_t *disposes;     /* n5_dispose_entry_t*（登记序） */
  vec_t *copies;       /* n5_dispose_entry_t*：$copy$T 合成登记 */
  vec_t *assigns;      /* n5_dispose_entry_t*：$assign$T 合成登记 */
  vec_t *known;        /* char*：既有 $dispose$ 顶级函数名（幂等去重） */
  vec_t *funcs;        /* n5_func_t*（重放器顶级函数表） */
  vec_t *lift_temps;   /* n5_lift_temp_t*（语句槽捕获 pending） */
  size_t lift_counter; /* $tmp$N/$ret$N 取号（同空间） */
  size_t init_counter; /* $tmp$init$N 取号（实参传递物化，独立空间） */
  int lift_active;     /* 语句槽武装标志（guard 捕获门） */
  int lift_skip_top;   /* var/return VALUE 槽顶层直通 */
  size_t func_mark;    /* 函数边界水位（return unwind 底） */
  size_t loop_mark;    /* 循环边界水位（break/continue unwind 底） */
  node_t *cur_ret_expr; /* 当前函数体 RETURN 槽类型表达式（借用输入树，
                           块通道 return 退化判定；函数边界进出配对） */
} n5_env_t;

/* ---- 文本/节点渲染基础（N1 同款通道协议） ---- */

/* 合成文本叶子：文本投 sema mount_arena（跨 pass 存活，pass arena
   链交替中被销毁而挂载文本随固化树存活至输出期；sema 缺席兜底本
   pass arena）；loc 就近借引用区间 + synthetic 标记（豁免 $ 保留
   检查）。arena 分配失败返回 NULL。 */
static node_t *n5_text_node(n5_env_t *env,
                            node_kind_t kind,
                            const char *text,
                            const location_t *ref) {
  size_t len = strlen(text);
  pass_arena_t *text_arena = (env->sema && env->sema->mount_arena)
                                 ? env->sema->mount_arena
                                 : env->ctx->arena;
  char *owned = (char *)pass_arena_alloc(text_arena, len + 1);
  if (!owned) {
    return NULL;
  }
  memcpy(owned, text, len + 1);
  node_t *node = create_node(env->facade, kind);
  if (!node) {
    return NULL;
  }
  location_t loc = *ref;
  loc.begin.offset = owned;
  loc.end.offset = owned + len;
  location_mark_synthetic(&loc);
  node_set_location(node, &loc);
  return node;
}

static node_t *
n5_ident(n5_env_t *env, const char *name, const location_t *ref) {
  return n5_text_node(env, CLUX_NODE_LITERAL_IDENTIFIER, name, ref);
}

static node_t *
n5_symbol(n5_env_t *env, const char *text, const location_t *ref) {
  return n5_text_node(env, CLUX_NODE_SYMBOL, text, ref);
}

/* 合成 loc：拷贝引用 loc（line/col 透传）+ synthetic 标记。 */
static void n5_synth_loc(node_t *node, const location_t *ref) {
  location_t loc = *ref;
  location_mark_synthetic(&loc);
  node_set_location(node, &loc);
}

/* 名字形态：无孩子叶子且 kind ∈ {SYMBOL, LITERAL_IDENTIFIER}。 */
static int n5_is_name_form(node_t *node) {
  if (!node) {
    return 0;
  }
  node_kind_t kind = node_get_kind(node);
  if (kind != CLUX_NODE_SYMBOL && kind != CLUX_NODE_LITERAL_IDENTIFIER) {
    return 0;
  }
  return vec_get_size(node_get_children(node)) == 0;
}

/* 名字叶文本拷贝（channel，调用方 free）。 */
static char *n5_leaf_text(n5_env_t *env, node_t *leaf) {
  if (!n5_is_name_form(leaf)) {
    return NULL;
  }
  return location_get(node_get_location(leaf), env->channel);
}

/* 名字叶前缀判定（loc 区间 memcmp，免分配）。 */
static int n5_leaf_prefix(node_t *leaf, const char *prefix) {
  if (!n5_is_name_form(leaf)) {
    return 0;
  }
  size_t len = strlen(prefix);
  const char *begin = node_get_location(leaf)->begin.offset;
  const char *end = node_get_location(leaf)->end.offset;
  return (size_t)(end - begin) >= len && memcmp(begin, prefix, len) == 0;
}

/* 数值叶 → u64（负数/非数值叶返回 0）。 */
static int n5_leaf_u64(n5_env_t *env, node_t *node, uint64_t *out) {
  if (!node || node_get_kind(node) != CLUX_NODE_LITERAL_NUMERIC ||
      vec_get_size(node_get_children(node)) != 0) {
    return 0;
  }
  char *text = location_get(node_get_location(node), env->channel);
  if (!text) {
    return 0;
  }
  char *end = NULL;
  unsigned long long value = strtoull(text, &end, 0);
  int ok = end && *end == '\0' && end != text && text[0] != '-';
  allocator_free(env->channel, (void **)&text);
  if (ok) {
    *out = value;
  }
  return ok;
}

/* ---- 渲染辅助族（dispose.c 同构，mount_arena 文本通道） ---- */

static node_t *n5_numeric(n5_env_t *env, size_t value, const location_t *ref) {
  char buf[32];
  int written = snprintf(buf, sizeof(buf), "%zu", value);
  if (written <= 0 || (size_t)written >= sizeof(buf)) {
    return NULL;
  }
  return n5_text_node(env, CLUX_NODE_LITERAL_NUMERIC, buf, ref);
}

static node_t *n5_binary(n5_env_t *env,
                         const char *op,
                         node_t *left,
                         node_t *right,
                         const location_t *ref) {
  node_t *sym = n5_symbol(env, op, ref);
  if (!sym) {
    return NULL;
  }
  node_t *binary = create_binary_node(env->facade);
  if (!binary) {
    return NULL;
  }
  n5_synth_loc(binary, ref);
  binary_node_set_left(binary, left);
  binary_node_set_symbol(binary, sym);
  binary_node_set_right(binary, right);
  return binary;
}

/* 前缀一元表达式：LEFT 缺失，SYMBOL=运算符，RIGHT=操作数。 */
static node_t *n5_prefix_expr(n5_env_t *env,
                              const char *op,
                              node_t *operand,
                              const location_t *ref) {
  node_t *sym = n5_symbol(env, op, ref);
  if (!sym) {
    return NULL;
  }
  node_t *prefix = create_binary_node(env->facade);
  if (!prefix) {
    return NULL;
  }
  n5_synth_loc(prefix, ref);
  binary_node_set_symbol(prefix, sym);
  binary_node_set_right(prefix, operand);
  return prefix;
}

/* 后缀一元形态（.& / .*）：复用二元节点，SYMBOL=运算符，RIGHT 缺失。 */
static node_t *n5_wrap_postfix(n5_env_t *env, node_t *operand, const char *op) {
  node_t *sym = n5_symbol(env, op, node_get_location(operand));
  if (!sym) {
    return NULL;
  }
  node_t *wrap = create_binary_node(env->facade);
  if (!wrap) {
    return NULL;
  }
  n5_synth_loc(wrap, node_get_location(operand));
  binary_node_set_left(wrap, operand);
  binary_node_set_symbol(wrap, sym);
  return wrap;
}

/* <base>.<name> 成员访问（base 是 *T，成员访问经 ptr 委托解引用）。 */
static node_t *n5_member_access(n5_env_t *env,
                                const char *base,
                                const char *name,
                                const location_t *ref) {
  node_t *self = n5_ident(env, base, ref);
  if (!self) {
    return NULL;
  }
  node_t *member = n5_ident(env, name, ref);
  if (!member) {
    return NULL;
  }
  return n5_binary(env, ".", self, member, ref);
}

/* #name(arg) 内建调用节点（名字为去 '#' 的 SYMBOL，与 parser 同构）。 */
static node_t *n5_builtin_node(n5_env_t *env,
                               const char *name,
                               node_t *arg,
                               const location_t *ref) {
  node_t *sym = n5_symbol(env, name, ref);
  if (!sym) {
    return NULL;
  }
  node_t *builtin = create_builtin_node(env->facade);
  if (!builtin) {
    return NULL;
  }
  n5_synth_loc(builtin, ref);
  builtin_node_set_name(builtin, sym);
  builtin_node_add_arg(builtin, arg);
  return builtin;
}

/* <callee>(<target>[.& if take_addr]) 语句（STMT_EXPR 包装）。 */
static node_t *n5_call_stmt_of(n5_env_t *env,
                               node_t *callee,
                               node_t *target,
                               int take_addr,
                               const location_t *ref) {
  node_t *arg = target;
  if (take_addr && !(arg = n5_wrap_postfix(env, target, ".&"))) {
    return NULL;
  }
  node_t *call = create_call_node(env->facade);
  if (!call) {
    return NULL;
  }
  n5_synth_loc(call, ref);
  call_node_set_callee(call, callee);
  call_node_add_arg(call, arg);
  node_t *wrap = create_stmt_expr_node(env->facade);
  if (!wrap) {
    return NULL;
  }
  n5_synth_loc(wrap, ref);
  stmt_expr_node_set_expr(wrap, call);
  return wrap;
}

/* if (cond) { stmt } 语句（THEN 为单语句块）。 */
static node_t *
n5_wrap_if(n5_env_t *env, node_t *cond, node_t *stmt, const location_t *ref) {
  node_t *then = create_stmt_block_node(env->facade);
  if (!then) {
    return NULL;
  }
  n5_synth_loc(then, ref);
  node_add_child(then, stmt);
  node_t *if_stmt = create_stmt_if_node(env->facade);
  if (!if_stmt) {
    return NULL;
  }
  n5_synth_loc(if_stmt, ref);
  stmt_if_node_set_condition(if_stmt, cond);
  stmt_if_node_set_then(if_stmt, then);
  stmt_if_node_set_else(if_stmt, NULL);
  return if_stmt;
}

/* ---- 树上类型求值（check_type_eval 平移；类型锚点经 N1..N4 克隆
   链已失效，N5 只能走 TYPE 槽 → engine scope 求值） ---- */

/* 名字 → 类型（沿 scope 链查 TYPE kind 值并解引用）。 */
static clux_type_t *n5_type_find(n5_env_t *env, const char *name) {
  clux_value_t *found =
      clux_scope_get(clux_context_get_scope(env->ctx->engine), name);
  if (!found ||
      clux_type_get_kind(clux_value_get_type(found)) != CLUX_TYPE_TYPE) {
    return NULL;
  }
  return *(clux_type_t **)clux_value_get_raw(found, 0);
}

/* 类型表达式 → clux_type_t：前缀 * / [] / [N] / ? / const / volatile
   / as 为 EXPR_BINARY 单/双子，元组为 EXPR_TUPLE，GROUP 穿透；未
   覆盖形态静默 NULL（泛型实例使用点已被 T4 折叠为实例名叶，无需
   SUBSCRIPT 通道）。 */
static clux_type_t *n5_type_eval(n5_env_t *env, node_t *node) {
  if (!node) {
    return NULL;
  }
  clux_context_t *ctx = env->ctx->engine;
  switch (node_get_kind(node)) {
  case CLUX_NODE_EXPR_GROUP:
    return n5_type_eval(env, group_node_get_expr(node));
  case CLUX_NODE_SYMBOL:
  case CLUX_NODE_LITERAL_IDENTIFIER: {
    if (!n5_is_name_form(node)) {
      return NULL;
    }
    char *name = n5_leaf_text(env, node);
    clux_type_t *type = name ? n5_type_find(env, name) : NULL;
    if (name) {
      allocator_free(env->channel, (void **)&name);
    }
    return type;
  }
  case CLUX_NODE_EXPR_BINARY: {
    node_t *symbol = binary_node_get_symbol(node);
    char *op = n5_is_name_form(symbol)
                   ? location_get(node_get_location(symbol), env->channel)
                   : NULL;
    node_t *left = binary_node_get_left(node);
    node_t *right = binary_node_get_right(node);
    clux_type_t *result = NULL;
    if (op && strcmp(op, "*") == 0) {
      clux_type_t *base = n5_type_eval(env, right);
      result = base ? clux_context_get_ptr_type(ctx, base) : NULL;
    } else if (op && op[0] == '[' && op[strlen(op) - 1] == ']') {
      /* '[]' 切片与 '[N]' 数组共用二元形态：SYMBOL location 区间跨越
         方括号，按首 '[' 尾 ']' 结构判别，LEFT 是否缺失区分。 */
      clux_type_t *base = n5_type_eval(env, right);
      if (!base) {
        result = NULL;
      } else if (left) {
        uint64_t len = 0;
        result = n5_leaf_u64(env, left, &len)
                     ? clux_context_get_array_type(ctx, base, (size_t)len)
                     : NULL;
      } else {
        result = clux_context_get_slice_type(ctx, base);
      }
    } else if (op && strcmp(op, "?") == 0) {
      clux_type_t *base = n5_type_eval(env, right);
      result = base ? clux_context_get_optional_type(ctx, base) : NULL;
    } else if (op && strcmp(op, "const") == 0) {
      clux_type_t *base = n5_type_eval(env, right);
      result =
          base ? clux_type_get_qualified_type(base, CLUX_TYPE_CONST) : NULL;
    } else if (op && strcmp(op, "volatile") == 0) {
      clux_type_t *base = n5_type_eval(env, right);
      result =
          base ? clux_type_get_qualified_type(base, CLUX_TYPE_VOLATILE) : NULL;
    } else if (op && strcmp(op, "as") == 0) {
      result = n5_type_eval(env, right);
    }
    if (op) {
      allocator_free(env->channel, (void **)&op);
    }
    return result;
  }
  case CLUX_NODE_EXPR_TUPLE: {
    size_t count = tuple_node_get_elem_count(node);
    if (!count) {
      return clux_context_get_tuple_type(ctx, NULL, 0);
    }
    clux_type_t **elems =
        allocator_alloc(env->channel, count * sizeof(clux_type_t *));
    if (!elems) {
      return NULL;
    }
    int ok = 1;
    for (size_t idx = 0; idx < count; idx++) {
      elems[idx] = n5_type_eval(env, tuple_node_get_elem(node, idx));
      if (!elems[idx]) {
        ok = 0;
      }
    }
    clux_type_t *result =
        ok ? clux_context_get_tuple_type(env->ctx->engine, elems, count) : NULL;
    allocator_free(env->channel, (void **)&elems);
    return result;
  }
  default:
    return NULL;
  }
}

/* ---- disposable 谓词（钩子判定走 N5 自建 hooks 表） ---- */

static n5_hook_t *
n5_find_hook(n5_env_t *env, const char *struct_name, const char *method) {
  if (!struct_name || !method) {
    return NULL;
  }
  for (size_t idx = 0; idx < vec_get_size(env->hooks); idx++) {
    n5_hook_t *hook = (n5_hook_t *)vec_get(env->hooks, idx);
    if (hook && strcmp(hook->struct_name, struct_name) == 0 &&
        strcmp(hook->method, method) == 0) {
      return hook;
    }
  }
  return NULL;
}

/* 隐式构造匹配（§3.15.5，批F-3 裁决三统一钩子协议：有钩子必须用
   钩子）：名字形态源 x: U，T 有指针 self 的 __init__ 即命中退化；形参
   个数与类型匹配不是此处的特判，而是退化为 T::__init__(a.&, x) 调用后
   由 phase_c 调用交验报错（"function expects N arguments, got M" /
   "function argument 1 requires type ..."）。值 self 钩子维持非合法
   形态（不退化）。无 __init__ 的类型不命中 → memcpy 默认通道。 */
static n5_hook_t *n5_implicit_init_hook(n5_env_t *env,
                                        const char *struct_name,
                                        clux_type_t *src) {
  if (!struct_name || !src) {
    return NULL;
  }
  n5_hook_t *hook = n5_find_hook(env, struct_name, "__init__");
  return hook && hook->self_ptr ? hook : NULL;
}

/* 生命周期合成族三要素（mode 参数化）：合成名前缀 / 生命周期钩子名 /
   登记表。 */
static const char *n5_life_prefix(n5_life_mode_t mode) {
  switch (mode) {
  case N5_LIFE_COPY:
    return "$copy$";
  case N5_LIFE_ASSIGN:
    return "$assign$";
  default:
    return "$dispose$";
  }
}

static const char *n5_life_hook_method(n5_life_mode_t mode) {
  switch (mode) {
  case N5_LIFE_COPY:
    return "__init_copy__";
  case N5_LIFE_ASSIGN:
    return "__assign__";
  default:
    return "__dispose__";
  }
}

static vec_t **n5_life_table(n5_env_t *env, n5_life_mode_t mode) {
  switch (mode) {
  case N5_LIFE_COPY:
    return &env->copies;
  case N5_LIFE_ASSIGN:
    return &env->assigns;
  default:
    return &env->disposes;
  }
}

/* 生命周期非平凡谓词（§4.17.1，dispose.c 同构）：限定包裹走
   kind_unwrap，容器按成分递归，递归深度由类型有限大小天然封顶。
   copy/assign 款容器（?T/[N]T/union/tuple）延后——.#take 破坏性
   取载荷无借用读取面（#438 裁决）。 */
static int
n5_type_needs_life(n5_env_t *env, clux_type_t *type, n5_life_mode_t mode) {
  if (!type) {
    return 0;
  }
  clux_type_kind_t kind = clux_type_kind_unwrap(type);
  if (kind == CLUX_TYPE_CLASS) {
    /* class 一律非平凡（§5.16.5-1），但 N5 钩子表只收全局化 $f$N
       形态——批1 class 钩子未全局化（#410 合成体在 class 体内），
       不可见时保守直通（零登记零合成零破坏），全局化批次可见即
       自动开门。class 生命周期合成 = 钩子体全权（#410 合成默认
       已含 class 值字段对应钩子），不走 struct 款字段递归。 */
    const char *name = clux_type_get_name(type);
    return name && n5_find_hook(env, name, n5_life_hook_method(mode)) ? 1 : 0;
  }
  if (kind == CLUX_TYPE_STRUCT) {
    const char *name = clux_type_get_name(type);
    if (!name) {
      return 0;
    }
    if (n5_find_hook(env, name, n5_life_hook_method(mode))) {
      return 1;
    }
    size_t count = clux_struct_field_count(type);
    for (size_t idx = 0; idx < count; idx++) {
      const clux_struct_field_t *field = clux_struct_get_field(type, idx);
      if (field && n5_type_needs_life(env, field->type, mode)) {
        return 1;
      }
    }
    return 0;
  }
  if (mode != N5_LIFE_DISPOSE) {
    return 0; /* 容器款 copy/assign 延后（破坏性取载荷无借用读取面） */
  }
  if (kind == CLUX_TYPE_OPTIONAL) {
    clux_type_t *base = clux_type_get_optional_base(type);
    return base ? n5_type_needs_life(env, base, mode) : 0;
  }
  if (kind == CLUX_TYPE_ARRAY) {
    clux_type_t *base = clux_array_get_base(type);
    return base ? n5_type_needs_life(env, base, mode) : 0;
  }
  if (kind == CLUX_TYPE_UNION) {
    size_t count = clux_union_member_count(type);
    for (size_t idx = 0; idx < count; idx++) {
      const clux_union_member_t *member = clux_union_get_member(type, idx);
      if (member && n5_type_needs_life(env, member->type, mode)) {
        return 1;
      }
    }
    return 0;
  }
  if (kind == CLUX_TYPE_TUPLE) {
    size_t count = clux_tuple_elem_count(type);
    for (size_t idx = 0; idx < count; idx++) {
      if (n5_type_needs_life(env, clux_tuple_get_elem(type, idx), mode)) {
        return 1;
      }
    }
  }
  return 0;
}

/* disposable 谓词薄包装（dispose 语义，既有调用面免改）。 */
static int n5_type_needs_dispose(n5_env_t *env, clux_type_t *type) {
  return n5_type_needs_life(env, type, N5_LIFE_DISPOSE);
}

/* ---- 生命周期合成族命名与登记 ---- */

/* "<prefix>" + mangled(类型名) → mount_arena 永久文本（可 NULL：类型
   不可名）。mangling：[A-Za-z0-9_$] 保留，其余字节转 $xHH。 */
static const char *n5_mangle_type_name(n5_env_t *env, clux_type_t *type) {
  const char *type_name = type ? clux_type_get_name(type) : NULL;
  if (!type_name) {
    return NULL;
  }
  pass_arena_t *text_arena = (env->sema && env->sema->mount_arena)
                                 ? env->sema->mount_arena
                                 : env->ctx->arena;
  size_t name_len = strlen(type_name);
  char *buf = allocator_alloc(env->channel, name_len * 4 + 1);
  if (!buf) {
    return NULL;
  }
  size_t pos = 0;
  for (size_t idx = 0; idx < name_len; idx++) {
    unsigned char c = (unsigned char)type_name[idx];
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (c >= '0' && c <= '9') || c == '_' || c == '$') {
      buf[pos++] = (char)c;
    } else {
      pos += (size_t)snprintf(buf + pos, 5, "$x%02x", (unsigned)c);
    }
  }
  buf[pos] = '\0';
  char *owned = (char *)pass_arena_alloc(text_arena, pos + 1);
  if (owned) {
    memcpy(owned, buf, pos + 1);
  }
  allocator_free(env->channel, (void **)&buf);
  return owned;
}

/* a + sep + b → mount_arena 永久文本（可 NULL）。 */
static const char *
n5_text_join(n5_env_t *env, const char *a, const char *sep, const char *b) {
  if (!a || !sep || !b) {
    return NULL;
  }
  pass_arena_t *text_arena = (env->sema && env->sema->mount_arena)
                                 ? env->sema->mount_arena
                                 : env->ctx->arena;
  size_t a_len = strlen(a);
  size_t sep_len = strlen(sep);
  size_t b_len = strlen(b);
  char *buf = allocator_alloc(env->channel, a_len + sep_len + b_len + 1);
  if (!buf) {
    return NULL;
  }
  memcpy(buf, a, a_len);
  memcpy(buf + a_len, sep, sep_len);
  memcpy(buf + a_len + sep_len, b, b_len);
  buf[a_len + sep_len + b_len] = '\0';
  char *owned =
      (char *)pass_arena_alloc(text_arena, a_len + sep_len + b_len + 1);
  if (owned) {
    memcpy(owned, buf, a_len + sep_len + b_len + 1);
  }
  allocator_free(env->channel, (void **)&buf);
  return owned;
}

static const char *
n5_life_mangle(n5_env_t *env, clux_type_t *type, n5_life_mode_t mode) {
  const char *name = n5_mangle_type_name(env, type);
  return name ? n5_text_join(env, n5_life_prefix(mode), "", name) : NULL;
}

/* 跨型 assign callee：$assign$<mangled(dst)>$<mangled(src)>（鸭子互赋
   #444 批次1——(dst,src) 全序对一 callee）。 */
static const char *n5_life_mangle2(n5_env_t *env,
                                   clux_type_t *dst,
                                   clux_type_t *src,
                                   n5_life_mode_t mode) {
  const char *d = n5_mangle_type_name(env, dst);
  const char *s = d ? n5_mangle_type_name(env, src) : NULL;
  const char *head = s ? n5_text_join(env, n5_life_prefix(mode), "", d) : NULL;
  return head ? n5_text_join(env, head, "$", s) : NULL;
}

/* 合成 callee 既知判定（本批同 mode 登记 + 输入既有顶级函数名——
   幂等去重）。 */
static int
n5_life_known(n5_env_t *env, const char *callee, n5_life_mode_t mode) {
  vec_t **table = n5_life_table(env, mode);
  for (size_t idx = 0; idx < vec_get_size(*table); idx++) {
    if (((n5_dispose_entry_t *)vec_get(*table, idx))->callee == callee) {
      return 1;
    }
  }
  for (size_t idx = 0; idx < vec_get_size(env->known); idx++) {
    if (strcmp((const char *)vec_get(env->known, idx), callee) == 0) {
      return 1;
    }
  }
  return 0;
}

/* 类型 → callee（同 mode 登记序已存在则复用，否则现算 mangle；
   可 NULL）。 */
static const char *
n5_life_callee_of(n5_env_t *env, clux_type_t *type, n5_life_mode_t mode) {
  vec_t **table = n5_life_table(env, mode);
  for (size_t idx = 0; idx < vec_get_size(*table); idx++) {
    n5_dispose_entry_t *entry = (n5_dispose_entry_t *)vec_get(*table, idx);
    if (entry->type == type && !entry->src_type) {
      return entry->callee;
    }
  }
  return n5_life_mangle(env, type, mode);
}

/* dispose 款 callee_of 薄包装（n5_synth_dispose 既有调用面免改）。 */
static const char *n5_callee_of(n5_env_t *env, clux_type_t *type) {
  return n5_life_callee_of(env, type, N5_LIFE_DISPOSE);
}

/* 生命周期合成函数登记：类型指针去重 + 名字幂等去重（输入既有
   $dispose$/$copy$/$assign$ 顶级函数——复跑不重复合成）+ 递归登记
   非平凡成分（合成体内调用的 <prefix><成分> 必然同批存在）。
   登记失败返回 NULL；已存在返回既有 callee。返回 mount_arena callee
   文本。 */
static const char *n5_life_register_impl(n5_env_t *env,
                                         clux_type_t *dst,
                                         clux_type_t *src,
                                         const location_t *loc,
                                         n5_life_mode_t mode);

static const char *n5_life_register(n5_env_t *env,
                                    clux_type_t *type,
                                    const location_t *loc,
                                    n5_life_mode_t mode) {
  return n5_life_register_impl(env, type, NULL, loc, mode);
}

static const char *n5_life_register_impl(n5_env_t *env,
                                         clux_type_t *dst,
                                         clux_type_t *src,
                                         const location_t *loc,
                                         n5_life_mode_t mode) {
  if (!dst) {
    return NULL;
  }
  vec_t **table = n5_life_table(env, mode);
  for (size_t idx = 0; idx < vec_get_size(*table); idx++) {
    n5_dispose_entry_t *entry = (n5_dispose_entry_t *)vec_get(*table, idx);
    if (entry->type == dst && entry->src_type == src) {
      return entry->callee;
    }
  }
  const char *callee = src ? n5_life_mangle2(env, dst, src, mode)
                           : n5_life_mangle(env, dst, mode);
  if (!callee || n5_life_known(env, callee, mode)) {
    return callee;
  }
  n5_dispose_entry_t *entry =
      allocator_alloc(env->channel, sizeof(n5_dispose_entry_t));
  if (!entry) {
    return NULL;
  }
  entry->type = dst;
  entry->src_type = src;
  memset(&entry->loc, 0, sizeof(location_t));
  if (loc) {
    entry->loc = *loc;
  }
  entry->callee = callee;
  if (!vec_push(*table, entry)) {
    allocator_free(env->channel, (void **)&entry);
    return NULL;
  }
  /* 递归登记非平凡成分（§4.17.2 展开表，成分按 dst 侧——跨型鸭子
     字段类型相等，两侧等价）。copy/assign 款 class 字段走全局化钩子
     直调（合成体内 $f$N(self.f.&, o.f.&)），不登记包装体——否则产出
     永不被调用的 $copy$C/$assign$C 死代码。 */
  clux_type_kind_t kind = clux_type_kind_unwrap(dst);
  if (kind == CLUX_TYPE_STRUCT) {
    size_t count = clux_struct_field_count(dst);
    for (size_t idx = 0; idx < count; idx++) {
      const clux_struct_field_t *field = clux_struct_get_field(dst, idx);
      if (!field || !n5_type_needs_life(env, field->type, mode)) {
        continue;
      }
      if (mode != N5_LIFE_DISPOSE &&
          clux_type_kind_unwrap(field->type) == CLUX_TYPE_CLASS) {
        continue;
      }
      (void)n5_life_register(env, field->type, loc, mode);
    }
    return callee;
  }
  if (kind == CLUX_TYPE_OPTIONAL) {
    clux_type_t *base = clux_type_get_optional_base(dst);
    if (base && n5_type_needs_life(env, base, mode)) {
      (void)n5_life_register(env, base, loc, mode);
    }
    return callee;
  }
  if (kind == CLUX_TYPE_ARRAY) {
    clux_type_t *base = clux_array_get_base(dst);
    if (base && n5_type_needs_life(env, base, mode)) {
      (void)n5_life_register(env, base, loc, mode);
    }
    return callee;
  }
  if (kind == CLUX_TYPE_UNION) {
    size_t count = clux_union_member_count(dst);
    for (size_t idx = 0; idx < count; idx++) {
      const clux_union_member_t *member = clux_union_get_member(dst, idx);
      if (member && n5_type_needs_life(env, member->type, mode)) {
        (void)n5_life_register(env, member->type, loc, mode);
      }
    }
    return callee;
  }
  if (kind == CLUX_TYPE_TUPLE) {
    size_t count = clux_tuple_elem_count(dst);
    for (size_t idx = 0; idx < count; idx++) {
      clux_type_t *elem = clux_tuple_get_elem(dst, idx);
      if (n5_type_needs_life(env, elem, mode)) {
        (void)n5_life_register(env, elem, loc, mode);
      }
    }
  }
  return callee;
}

/* dispose 款登记薄包装（walker 既有调用面免改）。 */
static const char *
n5_dispose_register(n5_env_t *env, clux_type_t *type, const location_t *loc) {
  return n5_life_register(env, type, loc, N5_LIFE_DISPOSE);
}

/* 跨型 assign 登记（#444 批次1 鸭子互赋）：(dst,src) 二元指针去重，
   callee $assign$<dst>$<src>。合成体内字段转交是同型递归（鸭子字段
   类型相等），成分登记走同型通道。 */
static const char *n5_life_register2(n5_env_t *env,
                                     clux_type_t *dst,
                                     clux_type_t *src,
                                     const location_t *loc,
                                     n5_life_mode_t mode) {
  if (!dst) {
    return NULL;
  }
  if (!src || src == dst) {
    return n5_life_register(env, dst, loc, mode);
  }
  if (mode != N5_LIFE_ASSIGN) {
    return NULL; /* copy 款跨型延后（构造面批次2） */
  }
  return n5_life_register_impl(env, dst, src, loc, mode);
}

/* ---- binds：块级名字→类型栈 ---- */

static int n5_bind_push(n5_env_t *env, const char *name, clux_type_t *type) {
  if (!name) {
    return 1; /* 无名绑定（不可达，防御）不登记不算失败 */
  }
  n5_bind_t *bind = allocator_alloc(env->channel, sizeof(n5_bind_t));
  if (!bind) {
    return 0;
  }
  size_t len = strlen(name);
  bind->name = allocator_alloc(env->channel, len + 1);
  if (!bind->name) {
    allocator_free(env->channel, (void **)&bind);
    return 0;
  }
  memcpy(bind->name, name, len + 1);
  bind->type = type;
  if (!vec_push(env->binds, bind)) {
    allocator_free(env->channel, (void **)&bind->name);
    allocator_free(env->channel, (void **)&bind);
    return 0;
  }
  return 1;
}

/* 名字 → 类型（栈顶向下，最近遮蔽优先）。 */
static clux_type_t *n5_bind_find(n5_env_t *env, const char *name) {
  for (size_t idx = vec_get_size(env->binds); idx > 0; idx--) {
    n5_bind_t *bind = (n5_bind_t *)vec_get(env->binds, idx - 1);
    if (bind && strcmp(bind->name, name) == 0) {
      return bind->type;
    }
  }
  return NULL;
}

static void n5_binds_truncate(n5_env_t *env, size_t base) {
  while (vec_get_size(env->binds) > base) {
    n5_bind_t *bind =
        (n5_bind_t *)vec_erase(env->binds, vec_get_size(env->binds) - 1);
    if (bind) {
      allocator_free(env->channel, (void **)&bind->name);
      allocator_free(env->channel, (void **)&bind);
    }
  }
}

/* ---- 树上类型重放器（T10b） ---- */

/* 顶级函数表扫描：STMT_FUNC 名叶文本 → RETURN 槽类型表达式借用。
   失败（分配）返回 -1。 */
static int n5_scan_funcs(n5_env_t *env, node_t *program) {
  for (size_t idx = 0; idx < vec_get_size(node_get_children(program)); idx++) {
    node_t *stmt = (node_t *)vec_get(node_get_children(program), idx);
    if (!stmt || node_get_kind(stmt) != CLUX_NODE_STMT_FUNC) {
      continue;
    }
    node_t *decl = stmt_func_node_get_func_decl(stmt);
    node_t *name = decl ? func_decl_node_get_name(decl) : NULL;
    if (!n5_is_name_form(name)) {
      continue;
    }
    n5_func_t *fn = allocator_alloc(env->channel, sizeof(n5_func_t));
    if (!fn) {
      return -1;
    }
    fn->id_text = n5_leaf_text(env, name);
    if (!fn->id_text) {
      allocator_free(env->channel, (void **)&fn);
      return -1;
    }
    fn->ret_expr = func_decl_node_get_return(decl);
    fn->params = func_decl_node_get_params(decl);
    if (!vec_push(env->funcs, fn)) {
      allocator_free(env->channel, (void **)&fn->id_text);
      allocator_free(env->channel, (void **)&fn);
      return -1;
    }
  }
  return 0;
}

static n5_func_t *n5_func_find(n5_env_t *env, const char *text) {
  if (!text) {
    return NULL;
  }
  for (size_t idx = 0; idx < vec_get_size(env->funcs); idx++) {
    n5_func_t *fn = (n5_func_t *)vec_get(env->funcs, idx);
    if (fn && strcmp(fn->id_text, text) == 0) {
      return fn;
    }
  }
  return NULL;
}

/* 表达式 → 引擎类型（输入树上重放）：delta-design 2026-11-30 裁决下
   type_results 按固化树节点指针记录，N5 输入是 N4 克隆产物、指针全
   变，sema_get_node_type 查询失效——按 N1..N4 输出的结构化形态推导：
   - CALL id 叶 callee（顶级函数/N4 方法直调）与闭包实例 callee
     （binary "." + right 叶 "$callee"）→ 顶级函数表 RETURN 槽
     n5_type_eval（闭包 var 名与函数 id 同名，$defer$N 同理）；
   - CONSTRUCT → TYPE 槽 n5_type_eval（匿名已回填 nonamed$N，scope
     无该合成类型 → NULL=不捕获，保守）；
   - 名字叶 → binds（块级/形参）回退 scope 值类型（模块级 var，
     shadow 执行产物；TYPE 值跳过）；
   - .& → PTR(base)；.* → 解基；"." 成员 → 解基后 struct 字段；
     as → 右类型；下标 → 容器成分（元组走常量下标）；三元 → then；
     算术二元 → 左回退右。
   未覆盖形态返回 NULL（调用方保守：lift 不捕获 / 不物化 / #dispose
   保留实参克隆，泄漏合法）。 */
static clux_type_t *n5_expr_type(n5_env_t *env, node_t *node) {
  if (!node) {
    return NULL;
  }
  switch (node_get_kind(node)) {
  case CLUX_NODE_EXPR_GROUP:
    return n5_expr_type(env, group_node_get_expr(node));
  case CLUX_NODE_SYMBOL:
  case CLUX_NODE_LITERAL_IDENTIFIER: {
    if (!n5_is_name_form(node)) {
      return NULL;
    }
    char *text = n5_leaf_text(env, node);
    clux_type_t *type = text ? n5_bind_find(env, text) : NULL;
    if (!type && text) {
      clux_context_t *ctx = env->ctx->engine;
      clux_value_t *found = clux_scope_get(clux_context_get_scope(ctx), text);
      type = found && clux_type_get_kind(clux_value_get_type(found)) !=
                          CLUX_TYPE_TYPE
                 ? clux_value_get_type(found)
                 : NULL;
    }
    if (text) {
      allocator_free(env->channel, (void **)&text);
    }
    return type;
  }
  case CLUX_NODE_EXPR_CALL: {
    node_t *callee = call_node_get_callee(node);
    if (n5_is_name_form(callee)) {
      char *text = n5_leaf_text(env, callee);
      n5_func_t *fn = text ? n5_func_find(env, text) : NULL;
      if (text) {
        allocator_free(env->channel, (void **)&text);
      }
      return fn && fn->ret_expr ? n5_type_eval(env, fn->ret_expr) : NULL;
    }
    if (callee && node_get_kind(callee) == CLUX_NODE_EXPR_BINARY) {
      node_t *left = binary_node_get_left(callee);
      node_t *right = binary_node_get_right(callee);
      if (n5_is_name_form(left) && right && n5_is_name_form(right) &&
          location_is(node_get_location(right), "$callee")) {
        /* 闭包实例调用：$f$N.$callee($f$N.&)——var 名与函数 id 同名。 */
        char *text = n5_leaf_text(env, left);
        n5_func_t *fn = text ? n5_func_find(env, text) : NULL;
        if (text) {
          allocator_free(env->channel, (void **)&text);
        }
        return fn && fn->ret_expr ? n5_type_eval(env, fn->ret_expr) : NULL;
      }
    }
    return NULL;
  }
  case CLUX_NODE_EXPR_CONSTRUCT:
    return n5_type_eval(env, node_get_child(node, CLUX_EXPR_CONSTRUCT_TYPE));
  case CLUX_NODE_EXPR_TERNARY:
    return n5_expr_type(env, ternary_node_get_then(node));
  case CLUX_NODE_EXPR_SUBSCRIPT: {
    clux_type_t *base = n5_expr_type(env, subscript_node_get_base(node));
    if (!base) {
      return NULL;
    }
    clux_type_kind_t kind = clux_type_kind_unwrap(base);
    if (kind == CLUX_TYPE_ARRAY) {
      return clux_array_get_base(base);
    }
    if (kind == CLUX_TYPE_SLICE) {
      return clux_slice_get_base(base);
    }
    if (kind == CLUX_TYPE_TUPLE) {
      node_t *arg = subscript_node_get_arg_count(node) > 0
                        ? subscript_node_get_arg(node, 0)
                        : NULL;
      uint64_t idx = 0;
      return n5_leaf_u64(env, arg, &idx)
                 ? clux_tuple_get_elem(base, (size_t)idx)
                 : NULL;
    }
    return NULL;
  }
  case CLUX_NODE_EXPR_BINARY: {
    node_t *symbol = binary_node_get_symbol(node);
    node_t *left = binary_node_get_left(node);
    node_t *right = binary_node_get_right(node);
    if (symbol && n5_is_name_form(symbol)) {
      const location_t *sloc = node_get_location(symbol);
      /* 后缀 .& / .*（合成形态：RIGHT 缺失，LEFT=操作数）。 */
      if (location_is(sloc, ".&") && left && !right) {
        clux_type_t *base = n5_expr_type(env, left);
        return base ? clux_context_get_ptr_type(env->ctx->engine, base) : NULL;
      }
      if (location_is(sloc, ".*") && left && !right) {
        clux_type_t *base = n5_expr_type(env, left);
        return base && clux_type_kind_unwrap(base) == CLUX_TYPE_PTR
                   ? clux_type_get_ptr_base(base)
                   : NULL;
      }
      if (location_is(sloc, ".") && left && right && n5_is_name_form(right)) {
        /* 成员访问：指针接收者经 ptr 委托解引用 → struct 字段。 */
        clux_type_t *base = n5_expr_type(env, left);
        if (base && clux_type_kind_unwrap(base) == CLUX_TYPE_PTR) {
          base = clux_type_get_ptr_base(base);
        }
        if (!base || clux_type_kind_unwrap(base) != CLUX_TYPE_STRUCT) {
          return NULL;
        }
        char *text = n5_leaf_text(env, right);
        clux_type_t *field_type = NULL;
        if (text) {
          size_t count = clux_struct_field_count(base);
          for (size_t idx = 0; idx < count; idx++) {
            const clux_struct_field_t *field = clux_struct_get_field(base, idx);
            if (field && field->name && strcmp(field->name, text) == 0) {
              field_type = field->type;
              break;
            }
          }
          allocator_free(env->channel, (void **)&text);
        }
        return field_type;
      }
      if (location_is(sloc, "as") && right) {
        return n5_type_eval(env, right);
      }
    }
    /* 算术/比较等：左回退右（disposable 判定多数无关，保守）。 */
    clux_type_t *lt = left ? n5_expr_type(env, left) : NULL;
    return lt ? lt : n5_expr_type(env, right);
  }
  default:
    return NULL;
  }
}

/* ---- unwind 统一栈 ---- */

/* defer 重发：$defer$N.$callee($defer$N.&);——callee 为二元 "."，
   left=var 名叶，right=$callee；实参为后缀 .&（N2 协议形态）。 */
static node_t *n5_emit_defer_call(n5_env_t *env, const n5_ref_t *ref) {
  node_t *name = n5_ident(env, ref->name, ref->loc);
  node_t *field = n5_ident(env, "$callee", ref->loc);
  if (!name || !field) {
    return NULL;
  }
  node_t *callee = n5_binary(env, ".", name, field, ref->loc);
  if (!callee) {
    return NULL;
  }
  node_t *arg_base = n5_ident(env, ref->name, ref->loc);
  if (!arg_base) {
    return NULL;
  }
  node_t *arg = n5_wrap_postfix(env, arg_base, ".&");
  if (!arg) {
    return NULL;
  }
  node_t *call = create_call_node(env->facade);
  if (!call) {
    return NULL;
  }
  n5_synth_loc(call, ref->loc);
  call_node_set_callee(call, callee);
  call_node_add_arg(call, arg);
  node_t *wrap = create_stmt_expr_node(env->facade);
  if (!wrap) {
    return NULL;
  }
  n5_synth_loc(wrap, ref->loc);
  stmt_expr_node_set_expr(wrap, call);
  return wrap;
}

/* dispose 重发：$dispose$T(varname.&);。 */
static node_t *n5_emit_dispose_call(n5_env_t *env, const n5_ref_t *ref) {
  node_t *callee = n5_ident(env, ref->callee, ref->loc);
  node_t *target = n5_ident(env, ref->name, ref->loc);
  if (!callee || !target) {
    return NULL;
  }
  return n5_call_stmt_of(env, callee, target, 1, ref->loc);
}

/* unwind 展开：栈顶到 bottom 逆序（登记序即执行逆序；defer 与
   dispose 同栈交错，defer 先声明→析构先执行后 defer 调用）。 */
static int n5_emit_unwind(n5_env_t *env, node_t *into, size_t bottom) {
  for (size_t idx = vec_get_size(env->stack); idx > bottom; idx--) {
    n5_ref_t *ref = (n5_ref_t *)vec_get(env->stack, idx - 1);
    node_t *stmt = ref->is_defer ? n5_emit_defer_call(env, ref)
                                 : n5_emit_dispose_call(env, ref);
    if (!stmt) {
      return 0;
    }
    node_add_child(into, stmt);
  }
  return 1;
}

static void n5_stack_truncate(n5_env_t *env, size_t base) {
  while (vec_get_size(env->stack) > base) {
    n5_ref_t *ref =
        (n5_ref_t *)vec_erase(env->stack, vec_get_size(env->stack) - 1);
    if (ref) {
      allocator_free(env->channel, (void **)&ref->name);
      allocator_free(env->channel, (void **)&ref);
    }
  }
}

/* ---- 预扫描 ---- */

/* 形参 TYPE 槽文本首字符 '*' 判指针形态（无形参/无 TYPE 返回 0）。
   批D 扩展：构造钩子 self 为义务通道 out *T（前缀文本 "out *"）——
   按指针形态同列（合成调用裸传 self 指针值，转传构造义务）。 */
static int n5_param_is_ptr(n5_env_t *env, node_t *decl, size_t param_idx) {
  node_t *params = func_decl_node_get_params(decl);
  node_t *param = params && func_params_node_get_param_count(params) > param_idx
                      ? func_params_node_get_param(params, param_idx)
                      : NULL;
  node_t *type = param ? func_param_node_get_type(param) : NULL;
  if (!type) {
    return 0;
  }
  char *text = location_get(node_get_location(type), env->channel);
  int is_ptr = text && (text[0] == '*' || strncmp(text, "out *", 5) == 0);
  if (text) {
    allocator_free(env->channel, (void **)&text);
  }
  return is_ptr;
}

/* 生命周期方法名判定（fixpoint key 尾段 ∈ 四钩子）。 */
static int n5_is_lifecycle_method(const char *tail) {
  return strcmp(tail, "__dispose__") == 0 || strcmp(tail, "__init__") == 0 ||
         strcmp(tail, "__init_copy__") == 0 || strcmp(tail, "__assign__") == 0;
}

/* 生命周期钩子预扫描：PROGRAM 顶级 STMT_FUNC，名字叶为 $f$N id
   形态 → fixpoint key "S.method"（strrchr '.' 取头段 struct 名、
   尾段方法名）反解，尾段 ∈ {__dispose__, __init__, __init_copy__}；
   首参 TYPE 槽文本首字符 '*' 判 self 形态、__init_copy__ 第二参
   同法判 src 形态。未挂载方法（表无条目/键无 '.'）跳过。失败
   返回 -1。 */
static int n5_scan_hooks(n5_env_t *env, node_t *program) {
  for (size_t idx = 0; idx < vec_get_size(node_get_children(program)); idx++) {
    node_t *stmt = (node_t *)vec_get(node_get_children(program), idx);
    if (!stmt || node_get_kind(stmt) != CLUX_NODE_STMT_FUNC) {
      continue;
    }
    node_t *decl = stmt_func_node_get_func_decl(stmt);
    node_t *name = decl ? func_decl_node_get_name(decl) : NULL;
    if (!n5_is_name_form(name)) {
      continue;
    }
    char *text = n5_leaf_text(env, name);
    if (!text) {
      return -1;
    }
    if (strchr(text, '$') == NULL) {
      allocator_free(env->channel, (void **)&text);
      continue;
    }
    sema_fixpoint_func_t *entry = sema_fixpoint_find_func(env->fp, text);
    char *id_copy = NULL;
    if (entry && strrchr(entry->key, '.') &&
        n5_is_lifecycle_method(strrchr(entry->key, '.') + 1)) {
      const char *dot = strrchr(entry->key, '.');
      size_t head_len = (size_t)(dot - entry->key);
      const char *tail = dot + 1;
      n5_hook_t *hook = allocator_alloc(env->channel, sizeof(n5_hook_t));
      if (!hook) {
        allocator_free(env->channel, (void **)&text);
        return -1;
      }
      hook->struct_name = allocator_alloc(env->channel, head_len + 1);
      hook->method = allocator_alloc(env->channel, strlen(tail) + 1);
      id_copy = allocator_alloc(env->channel, strlen(text) + 1);
      if (!hook->struct_name || !id_copy || !hook->method) {
        allocator_free(env->channel, (void **)&hook->struct_name);
        allocator_free(env->channel, (void **)&hook->method);
        allocator_free(env->channel, (void **)&hook);
        allocator_free(env->channel, (void **)&text);
        return -1;
      }
      memcpy(hook->struct_name, entry->key, head_len);
      hook->struct_name[head_len] = '\0';
      strcpy(hook->method, tail);
      strcpy(id_copy, text);
      hook->id_name = id_copy;
      hook->self_ptr = n5_param_is_ptr(env, decl, 0);
      hook->src_ptr =
          strcmp(tail, "__init_copy__") == 0 || strcmp(tail, "__assign__") == 0
              ? n5_param_is_ptr(env, decl, 1)
              : 0;
      hook->init_single = 0;
      hook->init_param_type = NULL;
      if (strcmp(tail, "__init__") == 0) {
        /* 隐式构造资格（§3.15.5，批F-3 裁决三）：有非 self 形参即记录
           首个 TYPE 槽（输入树借用，plan 时惰性求值）——退化本身不再
           以形参个数/类型为前提，$tmp:U 中转标注按 param1 取。 */
        node_t *params = func_decl_node_get_params(decl);
        if (params && func_params_node_get_param_count(params) >= 2) {
          node_t *param = func_params_node_get_param(params, 1);
          node_t *ptype = param ? func_param_node_get_type(param) : NULL;
          if (ptype) {
            hook->init_single = 1;
            hook->init_param_type = ptype;
          }
        }
      }
      if (!vec_push(env->hooks, hook)) {
        allocator_free(env->channel, (void **)&hook->struct_name);
        allocator_free(env->channel, (void **)&hook->method);
        allocator_free(env->channel, (void **)&hook->id_name);
        allocator_free(env->channel, (void **)&hook);
        allocator_free(env->channel, (void **)&text);
        return -1;
      }
    }
    allocator_free(env->channel, (void **)&text);
  }
  return 0;
}

/* 既有合成系顶级函数名收集（幂等去重基线：复跑不重复合成同名函数；
   mangling 确定性保证同类型同名）。$dispose$/$copy$/$assign$ 三前缀
   并集。失败返回 -1。 */
static int n5_scan_known(n5_env_t *env, node_t *program) {
  for (size_t idx = 0; idx < vec_get_size(node_get_children(program)); idx++) {
    node_t *stmt = (node_t *)vec_get(node_get_children(program), idx);
    if (!stmt || node_get_kind(stmt) != CLUX_NODE_STMT_FUNC) {
      continue;
    }
    node_t *decl = stmt_func_node_get_func_decl(stmt);
    node_t *name = decl ? func_decl_node_get_name(decl) : NULL;
    if (!n5_leaf_prefix(name, "$dispose$") && !n5_leaf_prefix(name, "$copy$") &&
        !n5_leaf_prefix(name, "$assign$")) {
      continue;
    }
    char *text = n5_leaf_text(env, name);
    if (!text) {
      return -1;
    }
    if (!vec_push(env->known, text)) {
      allocator_free(env->channel, (void **)&text);
      return -1;
    }
  }
  return 0;
}

/* 匿名构造预扫描（先序全树）：TYPE 槽 NULL 的 EXPR_CONSTRUCT →
   nonamed$N（1 起计数，收集序）。失败返回 -1。 */
static int n5_scan_anons(n5_env_t *env, node_t *node) {
  if (!node) {
    return 0;
  }
  if (node_get_kind(node) == CLUX_NODE_EXPR_CONSTRUCT &&
      !node_get_child(node, CLUX_EXPR_CONSTRUCT_TYPE)) {
    n5_anon_t *anon = allocator_alloc(env->channel, sizeof(n5_anon_t));
    if (!anon) {
      return -1;
    }
    char buf[32];
    int written =
        snprintf(buf, sizeof(buf), "nonamed$%zu", vec_get_size(env->anons) + 1);
    if (written <= 0 || (size_t)written >= sizeof(buf)) {
      allocator_free(env->channel, (void **)&anon);
      return -1;
    }
    anon->name = allocator_alloc(env->channel, (size_t)written + 1);
    if (!anon->name) {
      allocator_free(env->channel, (void **)&anon);
      return -1;
    }
    memcpy(anon->name, buf, (size_t)written + 1);
    anon->node = node;
    anon->consumed = 0;
    if (!vec_push(env->anons, anon)) {
      allocator_free(env->channel, (void **)&anon->name);
      allocator_free(env->channel, (void **)&anon);
      return -1;
    }
  }
  vec_t *children = node_get_children(node);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    if (n5_scan_anons(env, (node_t *)vec_get(children, idx)) != 0) {
      return -1;
    }
  }
  return 0;
}

/* 输入树 anon 表反查（克隆期 TYPE 槽回填）。 */
static n5_anon_t *n5_anon_find(n5_env_t *env, node_t *src) {
  for (size_t idx = 0; idx < vec_get_size(env->anons); idx++) {
    n5_anon_t *anon = (n5_anon_t *)vec_get(env->anons, idx);
    if (anon->node == src) {
      return anon;
    }
  }
  return NULL;
}

/* ---- #dispose 脱糖 ---- */

static node_t *n5_clone(n5_env_t *env, node_t *src);
static int n5_process_stmt_children(n5_env_t *env,
                                    vec_t *src_children,
                                    node_t *out,
                                    int top_level);

static int n5_is_exit_point(node_t *node) {
  node_kind_t kind = node_get_kind(node);
  return kind == CLUX_NODE_STMT_RETURN || kind == CLUX_NODE_STMT_BREAK ||
         kind == CLUX_NODE_STMT_CONTINUE;
}

/* #dispose 判定：builtin 名 "dispose" 且实参恰 1。 */
static int n5_is_dispose_builtin(node_t *node) {
  node_t *name = builtin_node_get_name(node);
  return name && location_is(node_get_location(name), "dispose") &&
         builtin_node_get_arg_count(node) == 1;
}

/* #dispose(arg) → $dispose$T(arg) / $dispose$T(arg.&) / 裸实参：
   裸名字实参查 binds（回退 scope 值类型），非裸叶实参（T10b）经
   类型重放器——PTR 取基类型直传（谓词命中才展开）、disposable 自动
   .&；谓词假 / 类型不可解析返回裸实参克隆（不留 exec 无法执行的
   builtin）。成功返回替换表达式；失败返回 NULL。 */
static node_t *n5_desugar_dispose(n5_env_t *env, node_t *src) {
  node_t *arg = builtin_node_get_arg(src, 0);
  if (!arg) {
    return NULL;
  }
  clux_type_t *type = n5_expr_type(env, arg);
  int is_ptr = type && clux_type_kind_unwrap(type) == CLUX_TYPE_PTR;
  clux_type_t *target = is_ptr ? clux_type_get_ptr_base(type) : type;
  const location_t *loc = node_get_location(src);
  if (!target || !n5_type_needs_dispose(env, target)) {
    return n5_clone(env, arg);
  }
  const char *callee = n5_dispose_register(env, target, loc);
  if (!callee) {
    return n5_clone(env, arg);
  }
  node_t *callee_node = n5_ident(env, callee, loc);
  node_t *arg_clone = n5_clone(env, arg);
  if (!callee_node || !arg_clone) {
    return NULL;
  }
  node_t *final_arg =
      is_ptr ? arg_clone : n5_wrap_postfix(env, arg_clone, ".&");
  if (!final_arg) {
    return NULL;
  }
  node_t *call = create_call_node(env->facade);
  if (!call) {
    return NULL;
  }
  n5_synth_loc(call, loc);
  call_node_set_callee(call, callee_node);
  call_node_add_arg(call, final_arg);
  return call;
}

/* ---- lift 临时提升（T10b，§4.17 P3，lift.c 同构平移） ---- */

static node_t *n5_render_type(n5_env_t *env,
                              clux_type_t *type,
                              const location_t *loc); /* 合成收尾区定义 */

/* 临时根判定：CALL/CONSTRUCT 且重放类型 disposable。 */
static int n5_lift_is_root(n5_env_t *env, node_t *node) {
  if (!node) {
    return 0;
  }
  node_kind_t kind = node_get_kind(node);
  if (kind != CLUX_NODE_EXPR_CALL && kind != CLUX_NODE_EXPR_CONSTRUCT) {
    return 0;
  }
  return n5_type_needs_dispose(env, n5_expr_type(env, node));
}

/* 惰性父（&&/||/?:）：子表达式条件求值，提升即提前求值破坏短路——
   克隆期整棵解除武装，扫描期同构跳过。 */
static int n5_lift_is_lazy_parent(node_t *node) {
  if (!node) {
    return 0;
  }
  if (node_get_kind(node) == CLUX_NODE_EXPR_TERNARY) {
    return 1;
  }
  if (node_get_kind(node) != CLUX_NODE_EXPR_BINARY) {
    return 0;
  }
  node_t *symbol = binary_node_get_symbol(node);
  return n5_is_name_form(symbol) &&
         (location_is(node_get_location(symbol), "&&") ||
          location_is(node_get_location(symbol), "||"));
}

/* 子树根扫描（loop_applies 判定）：与捕获规则镜像——惰性上下文、
   函数定义子树、#dispose 实参（直连克隆不捕获）跳过。 */
static int n5_lift_subtree_has_root(n5_env_t *env, node_t *node) {
  if (!node) {
    return 0;
  }
  node_kind_t kind = node_get_kind(node);
  if (kind == CLUX_NODE_EXPR_FUNC_DECL || kind == CLUX_NODE_STMT_FUNC) {
    return 0;
  }
  if (n5_lift_is_lazy_parent(node)) {
    return 0;
  }
  if (kind == CLUX_NODE_EXPR_BUILTIN && n5_is_dispose_builtin(node)) {
    return 0;
  }
  if (n5_lift_is_root(env, node)) {
    return 1;
  }
  vec_t *children = node_get_children(node);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    if (n5_lift_subtree_has_root(env, (node_t *)vec_get(children, idx))) {
      return 1;
    }
  }
  return 0;
}

/* 捕获：临时根克隆体登记 $tmp$N（lift_counter 取号）+ 预渲染类型表
   达式 + $dispose$T callee——渲染即验证，失败返回 NULL（调用方原样
   保留克隆体=pre-P3 行为，泄漏保守正确）；成功返回 $tmp$N 替身叶。 */
static node_t *
n5_lift_capture(n5_env_t *env, clux_type_t *type, node_t *cloned) {
  if (!type || !cloned) {
    return NULL;
  }
  const location_t *loc = node_get_location(cloned);
  char buf[32];
  int written = snprintf(buf, sizeof(buf), "$tmp$%zu", env->lift_counter);
  if (written <= 0 || (size_t)written >= sizeof(buf)) {
    return NULL;
  }
  const char *callee = n5_dispose_register(env, type, loc);
  node_t *type_node = n5_render_type(env, type, loc);
  if (!callee || !type_node) {
    return NULL;
  }
  n5_lift_temp_t *entry = allocator_alloc(env->channel, sizeof(n5_lift_temp_t));
  if (!entry) {
    return NULL;
  }
  entry->name = allocator_alloc(env->channel, (size_t)written + 1);
  if (!entry->name) {
    allocator_free(env->channel, (void **)&entry);
    return NULL;
  }
  memcpy(entry->name, buf, (size_t)written + 1);
  entry->type_node = type_node;
  entry->callee = callee;
  entry->loc = loc;
  entry->value = cloned;
  entry->type = type;
  if (!vec_push(env->lift_temps, entry)) {
    allocator_free(env->channel, (void **)&entry->name);
    allocator_free(env->channel, (void **)&entry);
    return NULL;
  }
  env->lift_counter++;
  return n5_ident(env, entry->name, loc);
}

/* var $tmp$N: T = <init> 逐条提升（TYPE 预渲染不经回填）；成功后
   type_node/value 置 NULL 标记所有权已移入提升 var。失败返回 0。 */
static int n5_lift_emit_vars(n5_env_t *env, node_t *block, size_t base) {
  for (size_t idx = base; idx < vec_get_size(env->lift_temps); idx++) {
    n5_lift_temp_t *entry = (n5_lift_temp_t *)vec_get(env->lift_temps, idx);
    node_t *var = create_stmt_var_node(env->facade);
    node_t *kw = var ? n5_symbol(env, "var", entry->loc) : NULL;
    node_t *name = kw ? n5_ident(env, entry->name, entry->loc) : NULL;
    if (!var || !kw || !name || !entry->type_node || !entry->value) {
      return 0;
    }
    n5_synth_loc(var, entry->loc);
    stmt_var_node_set_keyword(var, kw);
    stmt_var_node_set_name(var, name);
    stmt_var_node_set_type(var, entry->type_node); /* 所有权移入 */
    stmt_var_node_set_value(var, entry->value);    /* 所有权移入 */
    stmt_var_node_set_export(var, NULL);
    stmt_var_node_set_comptime(var, NULL);
    entry->type_node = NULL;
    entry->value = NULL;
    node_add_child(block, var);
  }
  return 1;
}

/* $dispose$T($tmp.&) 逆序追加（捕获序 LIFO：后捕获的临时先析构；
   .& 与 var 出口析构同形态）。失败返回 0。 */
static int n5_lift_emit_disposes(n5_env_t *env, node_t *block, size_t base) {
  for (size_t idx = vec_get_size(env->lift_temps); idx > base; idx--) {
    n5_lift_temp_t *entry = (n5_lift_temp_t *)vec_get(env->lift_temps, idx - 1);
    node_t *callee = n5_ident(env, entry->callee, entry->loc);
    node_t *target = callee ? n5_ident(env, entry->name, entry->loc) : NULL;
    node_t *stmt =
        target ? n5_call_stmt_of(env, callee, target, 1, entry->loc) : NULL;
    if (!stmt) {
      return 0;
    }
    node_add_child(block, stmt);
  }
  return 1;
}

/* 释放 pending 条目（flush 后 / 失败残留统一清理）。 */
static void n5_lift_drain(n5_env_t *env, size_t base) {
  while (vec_get_size(env->lift_temps) > base) {
    n5_lift_temp_t *entry = (n5_lift_temp_t *)vec_erase(
        env->lift_temps, vec_get_size(env->lift_temps) - 1);
    if (entry) {
      allocator_free(env->channel, (void **)&entry->name);
      allocator_free(env->channel, (void **)&entry);
    }
  }
}

/* return 值子树引用判定（$ret 物化条件之二）：子树内任一名字叶命中
   func_mark..栈顶区间 dispose 条目名（保守文本匹配——内层同名遮蔽的
   误判只导致多余物化，copy 语义等价）。跳过嵌套函数体。 */
static int n5_unwind_value_refs(n5_env_t *env, node_t *node) {
  if (!node) {
    return 0;
  }
  node_kind_t kind = node_get_kind(node);
  if (kind == CLUX_NODE_EXPR_FUNC_DECL || kind == CLUX_NODE_STMT_FUNC) {
    return 0;
  }
  if (kind == CLUX_NODE_LITERAL_IDENTIFIER &&
      vec_get_size(env->stack) > env->func_mark) {
    for (size_t idx = vec_get_size(env->stack); idx > env->func_mark; idx--) {
      n5_ref_t *ref = (n5_ref_t *)vec_get(env->stack, idx - 1);
      if (!ref->is_defer && ref->name &&
          location_is(node_get_location(node), ref->name)) {
        return 1;
      }
    }
    return 0;
  }
  vec_t *children = node_get_children(node);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    if (n5_unwind_value_refs(env, (node_t *)vec_get(children, idx))) {
      return 1;
    }
  }
  return 0;
}

static int n5_unwind_return_captures(n5_env_t *env, node_t *ret_src) {
  if (vec_get_size(env->stack) <= env->func_mark) {
    return 0;
  }
  return n5_unwind_value_refs(env, stmt_return_node_get_value(ret_src));
}

/* unwind 条目类型反查：栈顶向下首命中名（内层遮蔽优先，与 scope
   语义对齐）——return 值根重放缺失时的物化类型回退。 */
static clux_type_t *n5_unwind_lookup_type(n5_env_t *env, node_t *value) {
  if (!value || node_get_kind(value) != CLUX_NODE_LITERAL_IDENTIFIER) {
    return NULL;
  }
  for (size_t idx = vec_get_size(env->stack); idx > env->func_mark; idx--) {
    n5_ref_t *ref = (n5_ref_t *)vec_get(env->stack, idx - 1);
    if (!ref->is_defer && ref->type && ref->name &&
        location_is(node_get_location(value), ref->name)) {
      return ref->type;
    }
  }
  return NULL;
}

/* $ret 物化（§4.17.3）：return 克隆体值摘出 → var $ret$N: T = <expr>
   （匿名值 move 具名化）→ return 槽改指 $ret$N（$ret 不析构，所有权
   流出）。类型取值根重放，缺失退 unwind 条目登记类型，皆无返回 0
   （调用方跳过析构保语义——泄漏保守正确）。 */
static int n5_lift_materialize_return(n5_env_t *env,
                                      node_t *block,
                                      node_t *src_ret,
                                      node_t *ret_clone) {
  node_t *src_value = stmt_return_node_get_value(src_ret);
  node_t *value_clone = stmt_return_node_get_value(ret_clone);
  if (!src_value || !value_clone) {
    return 0;
  }
  clux_type_t *type = n5_expr_type(env, src_value);
  if (!type) {
    type = n5_unwind_lookup_type(env, src_value);
  }
  if (!type) {
    return 0;
  }
  const location_t *loc = node_get_location(src_ret);
  char buf[32];
  int written = snprintf(buf, sizeof(buf), "$ret$%zu", env->lift_counter);
  if (written <= 0 || (size_t)written >= sizeof(buf)) {
    return 0;
  }
  node_t *type_node = n5_render_type(env, type, loc);
  node_t *var = type_node ? create_stmt_var_node(env->facade) : NULL;
  node_t *kw = var ? n5_symbol(env, "var", loc) : NULL;
  node_t *name = kw ? n5_ident(env, buf, loc) : NULL;
  if (!var || !kw || !name) {
    return 0;
  }
  n5_synth_loc(var, loc);
  stmt_var_node_set_keyword(var, kw);
  stmt_var_node_set_name(var, name);
  stmt_var_node_set_type(var, type_node);
  stmt_var_node_set_value(var, value_clone);
  stmt_var_node_set_export(var, NULL);
  stmt_var_node_set_comptime(var, NULL);
  node_add_child(block, var);
  env->lift_counter++;
  node_t *ret_ref = n5_ident(env, buf, loc);
  if (!ret_ref) {
    return 0;
  }
  node_set_child(ret_clone, CLUX_STMT_RETURN_VALUE, ret_ref);
  return 1;
}

/* 语句槽武装白名单：表达式槽可能含临时根的语句形态（return/var 已
   由专属分支接管，foreach 为 N1 降维前防御保留）。 */
static int n5_lift_slot_applies(node_t *stmt) {
  if (!stmt) {
    return 0;
  }
  switch (node_get_kind(stmt)) {
  case CLUX_NODE_STMT_EXPR:
  case CLUX_NODE_STMT_IF:
  case CLUX_NODE_STMT_SWITCH:
  case CLUX_NODE_STMT_ASSERT:
  case CLUX_NODE_STMT_RETURN:
  case CLUX_NODE_STMT_VAR:
  case CLUX_NODE_STMT_FOREACH:
    return 1;
  default:
    return 0;
  }
}

/* ---- 循环降维（§4.17 P3 零 flag 方案） ---- */

/* cond gate 块：{ [vars]; if (cond') {} else { [析构] break; } [析构]; }
   ——空 then 块；假臂先析构再 break，真臂尾析构，两分支互斥。cond
   武装克隆（捕获临时的 var 与析构全落 gate 块内，每轮随块重建作用
   域，求值次数与原语义一致）。失败返回 NULL。 */
static node_t *n5_lift_cond_gate(n5_env_t *env, node_t *cond_src) {
  const location_t *loc = node_get_location(cond_src);
  node_t *gate = create_stmt_block_node(env->facade);
  if (!gate) {
    return NULL;
  }
  n5_synth_loc(gate, loc);
  size_t base = vec_get_size(env->lift_temps);
  int saved_active = env->lift_active;
  int saved_skip = env->lift_skip_top;
  env->lift_active = 1;
  env->lift_skip_top = 0;
  node_t *cond_clone = n5_clone(env, cond_src);
  env->lift_active = saved_active;
  env->lift_skip_top = saved_skip;
  if (!cond_clone) {
    return NULL;
  }
  int captured = vec_get_size(env->lift_temps) > base;
  if (captured && !n5_lift_emit_vars(env, gate, base)) {
    return NULL;
  }
  node_t *then_block = create_stmt_block_node(env->facade);
  node_t *else_block = create_stmt_block_node(env->facade);
  if (!then_block || !else_block) {
    return NULL;
  }
  n5_synth_loc(then_block, loc);
  n5_synth_loc(else_block, loc);
  if (captured && !n5_lift_emit_disposes(env, else_block, base)) {
    return NULL;
  }
  node_t *brk = create_stmt_break_node(env->facade);
  if (!brk) {
    return NULL;
  }
  n5_synth_loc(brk, loc);
  node_add_child(else_block, brk);
  node_t *if_stmt = create_stmt_if_node(env->facade);
  if (!if_stmt) {
    return NULL;
  }
  n5_synth_loc(if_stmt, loc);
  stmt_if_node_set_condition(if_stmt, cond_clone);
  stmt_if_node_set_then(if_stmt, then_block);
  stmt_if_node_set_else(if_stmt, else_block);
  node_add_child(gate, if_stmt);
  if (captured) {
    if (!n5_lift_emit_disposes(env, gate, base)) {
      return NULL;
    }
    n5_lift_drain(env, base);
  }
  return gate;
}

/* update gate 块（for UPDATE 槽，STMT_BLOCK 形态）：{ [vars];
   <update>'; [析构]; }——无 break（退出由 body 首的 cond gate 决定），
   continue 经 for 出口协议先走 update 再走 cond，与原语义对齐。 */
static node_t *n5_lift_update_gate(n5_env_t *env, node_t *update_src) {
  const location_t *loc = node_get_location(update_src);
  node_t *gate = create_stmt_block_node(env->facade);
  if (!gate) {
    return NULL;
  }
  n5_synth_loc(gate, loc);
  size_t base = vec_get_size(env->lift_temps);
  int saved_active = env->lift_active;
  int saved_skip = env->lift_skip_top;
  env->lift_active = 1;
  env->lift_skip_top = 0;
  node_t *update_clone = n5_clone(env, update_src);
  env->lift_active = saved_active;
  env->lift_skip_top = saved_skip;
  if (!update_clone) {
    return NULL;
  }
  int captured = vec_get_size(env->lift_temps) > base;
  if (captured && !n5_lift_emit_vars(env, gate, base)) {
    return NULL;
  }
  node_t *wrap = create_stmt_expr_node(env->facade);
  if (!wrap) {
    return NULL;
  }
  n5_synth_loc(wrap, loc);
  stmt_expr_node_set_expr(wrap, update_clone);
  node_add_child(gate, wrap);
  if (captured) {
    if (!n5_lift_emit_disposes(env, gate, base)) {
      return NULL;
    }
    n5_lift_drain(env, base);
  }
  return gate;
}

/* 循环降维判定：while/do-while 查 cond，for 查 init/cond/update 三
   槽（输入树上判定）。 */
static int n5_lift_loop_applies(n5_env_t *env, node_t *stmt) {
  node_kind_t kind = node_get_kind(stmt);
  if (kind == CLUX_NODE_STMT_WHILE || kind == CLUX_NODE_STMT_DO_WHILE) {
    node_t *cond = kind == CLUX_NODE_STMT_WHILE
                       ? stmt_while_node_get_condition(stmt)
                       : stmt_do_while_node_get_condition(stmt);
    return n5_lift_subtree_has_root(env, cond);
  }
  if (kind == CLUX_NODE_STMT_FOR) {
    return n5_lift_subtree_has_root(env, stmt_for_node_get_init(stmt)) ||
           n5_lift_subtree_has_root(env, stmt_for_node_get_condition(stmt)) ||
           n5_lift_subtree_has_root(env, stmt_for_node_get_update(stmt));
  }
  return 0;
}

/* 直接层退出点收集（do-while 前插 gate 共用）：break/continue signal
   在循环边界被 exec 消费、跳过块尾语句——纯块尾追加对该形态漏求值。
   continue_only=1 时只收 CONTINUE。 */
typedef struct {
  node_t *parent;
  size_t idx;
} n5_exit_hit_t;

static void n5_collect_exit_hits(n5_env_t *env,
                                 node_t *block,
                                 vec_t *hits,
                                 int continue_only) {
  if (!block) {
    return;
  }
  vec_t *kids = node_get_children(block);
  size_t count = vec_get_size(kids);
  for (size_t idx = 0; idx < count; idx++) {
    node_t *child = (node_t *)vec_get(kids, idx);
    if (!child) {
      continue;
    }
    switch (node_get_kind(child)) {
    case CLUX_NODE_STMT_CONTINUE:
    case CLUX_NODE_STMT_BREAK: {
      if (continue_only && node_get_kind(child) != CLUX_NODE_STMT_CONTINUE) {
        break;
      }
      n5_exit_hit_t *hit = allocator_alloc(env->channel, sizeof(n5_exit_hit_t));
      if (hit) {
        hit->parent = block;
        hit->idx = idx;
        (void)vec_push(hits, hit);
      }
      break;
    }
    case CLUX_NODE_STMT_BLOCK:
      n5_collect_exit_hits(env, child, hits, continue_only);
      break;
    case CLUX_NODE_STMT_IF:
      n5_collect_exit_hits(
          env, stmt_if_node_get_then(child), hits, continue_only);
      n5_collect_exit_hits(
          env, stmt_if_node_get_else(child), hits, continue_only);
      break;
    case CLUX_NODE_STMT_SWITCH: {
      node_t *branches = stmt_switch_node_get_body(child);
      vec_t *brs = branches ? node_get_children(branches) : NULL;
      for (size_t b = 0; brs && b < vec_get_size(brs); b++) {
        n5_collect_exit_hits(
            env,
            switch_branch_node_get_body((node_t *)vec_get(brs, b)),
            hits,
            continue_only);
      }
      break;
    }
    default:
      break;
    }
  }
}

/* while (C) B → for(;;) { gate(C); B'; }（B' 保持源块嵌套，break/
   continue 仍绑最近循环=for）。降维体是手工构造不经循环节点通道，
   body 克隆前手动设 loop_mark 水位（体内退出点 unwind 底）。 */
static int n5_lift_lower_while(n5_env_t *env, node_t *src, node_t *block_out) {
  const location_t *loc = node_get_location(src);
  node_t *gate = n5_lift_cond_gate(env, stmt_while_node_get_condition(src));
  if (!gate) {
    return 0;
  }
  size_t saved_loop_mark = env->loop_mark;
  env->loop_mark = vec_get_size(env->stack);
  node_t *body_clone = n5_clone(env, stmt_while_node_get_body(src));
  env->loop_mark = saved_loop_mark;
  if (!body_clone) {
    return 0;
  }
  node_t *for_body = create_stmt_block_node(env->facade);
  if (!for_body) {
    return 0;
  }
  n5_synth_loc(for_body, loc);
  node_add_child(for_body, gate);
  node_add_child(for_body, body_clone);
  node_t *loop = create_stmt_for_node(env->facade);
  if (!loop) {
    return 0;
  }
  n5_synth_loc(loop, loc);
  stmt_for_node_set_init(loop, NULL);
  stmt_for_node_set_condition(loop, NULL); /* NULL=恒真（gate 接管 cond） */
  stmt_for_node_set_update(loop, NULL);
  stmt_for_node_set_body(loop, for_body);
  node_add_child(block_out, loop);
  return 1;
}

/* do B while (C) → for(;;) { B'; gate(C); }——gate 放 body 尾；体内
   直接层 continue 前同构前插独立 gate（原语义 continue 会再求值一次
   cond：假→gate 内析构后 break 正确终止，真→回块顶正确继续；每次
   gate 独立克隆、独立 $tmp 编号、独立块作用域）。break 无需前插
   （跳出循环不再求值 cond）。gate 不能放 UPDATE 槽（exec for-update
   不消费 break 信号会被吞掉导致死循环）。 */
static int
n5_lift_lower_do_while(n5_env_t *env, node_t *src, node_t *block_out) {
  const location_t *loc = node_get_location(src);
  node_t *cond_src = stmt_do_while_node_get_condition(src);
  size_t saved_loop_mark = env->loop_mark;
  env->loop_mark = vec_get_size(env->stack);
  node_t *body_clone = n5_clone(env, stmt_do_while_node_get_body(src));
  env->loop_mark = saved_loop_mark;
  if (!body_clone) {
    return 0;
  }
  vec_t *hits = create_vec(env->channel);
  int ok = hits != NULL;
  if (ok) {
    n5_collect_exit_hits(env, body_clone, hits, 1);
  }
  /* 逆序前插：后端 hit 先处理，vec_insert 才不改变未处理 hit 的下标。 */
  for (size_t h = vec_get_size(hits); ok && h > 0; h--) {
    n5_exit_hit_t *hit = (n5_exit_hit_t *)vec_get(hits, h - 1);
    node_t *cont_gate = hit ? n5_lift_cond_gate(env, cond_src) : NULL;
    if (!cont_gate) {
      ok = 0;
      break;
    }
    node_set_parent(cont_gate, hit->parent);
    vec_insert(node_get_children(hit->parent), hit->idx, cont_gate);
    /* hit 仍留在 hits 中，由下方清尾循环统一 erase+free（此处先
       free 会对同一指针双重释放）。 */
  }
  while (vec_get_size(hits) > 0) {
    n5_exit_hit_t *hit =
        (n5_exit_hit_t *)vec_erase(hits, vec_get_size(hits) - 1);
    if (hit) {
      allocator_free(env->channel, (void **)&hit);
    }
  }
  delete_vec(&hits);
  node_t *gate = ok ? n5_lift_cond_gate(env, cond_src) : NULL;
  if (!gate) {
    return 0;
  }
  node_t *for_body = create_stmt_block_node(env->facade);
  if (!for_body) {
    return 0;
  }
  n5_synth_loc(for_body, loc);
  node_add_child(for_body, body_clone);
  node_add_child(for_body, gate);
  node_t *loop = create_stmt_for_node(env->facade);
  if (!loop) {
    return 0;
  }
  n5_synth_loc(loop, loc);
  stmt_for_node_set_init(loop, NULL);
  stmt_for_node_set_condition(loop, NULL);
  stmt_for_node_set_update(loop, NULL);
  stmt_for_node_set_body(loop, for_body);
  node_add_child(block_out, loop);
  return 1;
}

/* for (I; C; U) B 降低策略（分段处置）：
   - I 含根：临时物化到循环外（var 提到 for 前、析构接 for 后——
     $tmp 引用只在 init 槽，延后释放安全；var 形态 skip_top 直通）；
   - C 含根：gate 入 body 首，COND 槽置空（NULL=恒真）；
   - U 含根：gate 块入 UPDATE 槽；
   - 无根段位保持原槽原样克隆。 */
static int n5_lift_lower_for(n5_env_t *env, node_t *src, node_t *block_out) {
  const location_t *loc = node_get_location(src);
  /* init：var 形态顶层直通（bind 免 __init_copy__ 二次拷贝），表达式
     形态照常捕获。 */
  node_t *init_src = stmt_for_node_get_init(src);
  size_t init_base = vec_get_size(env->lift_temps);
  node_t *init_clone = NULL;
  if (init_src) {
    int saved_active = env->lift_active;
    int saved_skip = env->lift_skip_top;
    env->lift_active = 1;
    env->lift_skip_top = node_get_kind(init_src) == CLUX_NODE_STMT_VAR ? 1 : 0;
    init_clone = n5_clone(env, init_src);
    env->lift_active = saved_active;
    env->lift_skip_top = saved_skip;
    if (!init_clone) {
      return 0;
    }
  }
  node_t *cond_src = stmt_for_node_get_condition(src);
  node_t *cond_gate = NULL;
  node_t *cond_clone = NULL;
  if (cond_src && n5_lift_subtree_has_root(env, cond_src)) {
    cond_gate = n5_lift_cond_gate(env, cond_src);
    if (!cond_gate) {
      return 0;
    }
  } else if (cond_src) {
    cond_clone = n5_clone(env, cond_src);
    if (!cond_clone) {
      return 0;
    }
  }
  node_t *update_src = stmt_for_node_get_update(src);
  node_t *update_gate = NULL;
  node_t *update_clone = NULL;
  if (update_src && n5_lift_subtree_has_root(env, update_src)) {
    update_gate = n5_lift_update_gate(env, update_src);
    if (!update_gate) {
      return 0;
    }
  } else if (update_src) {
    update_clone = n5_clone(env, update_src);
    if (!update_clone) {
      return 0;
    }
  }
  size_t saved_loop_mark = env->loop_mark;
  env->loop_mark = vec_get_size(env->stack);
  node_t *body_clone = n5_clone(env, stmt_for_node_get_body(src));
  env->loop_mark = saved_loop_mark;
  if (!body_clone) {
    return 0;
  }
  node_t *for_body = create_stmt_block_node(env->facade);
  if (!for_body) {
    return 0;
  }
  n5_synth_loc(for_body, loc);
  if (cond_gate) {
    node_add_child(for_body, cond_gate);
  }
  node_add_child(for_body, body_clone);
  node_t *loop = create_stmt_for_node(env->facade);
  if (!loop) {
    return 0;
  }
  n5_synth_loc(loop, loc);
  stmt_for_node_set_init(loop, init_clone);
  stmt_for_node_set_condition(loop, cond_clone);
  stmt_for_node_set_update(loop, update_gate ? update_gate : update_clone);
  stmt_for_node_set_body(loop, for_body);
  int init_captured = vec_get_size(env->lift_temps) > init_base;
  if (init_captured && !n5_lift_emit_vars(env, block_out, init_base)) {
    return 0;
  }
  node_add_child(block_out, loop);
  if (init_captured) {
    if (!n5_lift_emit_disposes(env, block_out, init_base)) {
      return 0;
    }
    n5_lift_drain(env, init_base);
  }
  return 1;
}

static int n5_lift_lower_loop(n5_env_t *env, node_t *src, node_t *block_out) {
  node_kind_t kind = node_get_kind(src);
  if (kind == CLUX_NODE_STMT_WHILE) {
    return n5_lift_lower_while(env, src, block_out);
  }
  if (kind == CLUX_NODE_STMT_DO_WHILE) {
    return n5_lift_lower_do_while(env, src, block_out);
  }
  if (kind == CLUX_NODE_STMT_FOR) {
    return n5_lift_lower_for(env, src, block_out);
  }
  return 0;
}

/* §4.17 P3 临时值捕获 guard：武装上下文（lift_active）命中 disposable
   临时根 → 先克隆（子树解除武装：嵌套临时不捕获，防 $tmpN 初始化引
   用后捕获的 $tmpM 的 use-before-declare）再捕获为 $tmp$N 替身；捕获
   失败（类型不可渲染/分配失败）原样保留克隆体（pre-P3 行为）。非武
   装上下文与命中失败退化为通用克隆。 */
static node_t *n5_lift_guard(n5_env_t *env, node_t *src) {
  if (!env->lift_active || !n5_lift_is_root(env, src)) {
    return n5_clone(env, src);
  }
  clux_type_t *type = n5_expr_type(env, src);
  int saved_active = env->lift_active;
  env->lift_active = 0;
  node_t *cloned = n5_clone(env, src);
  env->lift_active = saved_active;
  if (!cloned) {
    return NULL;
  }
  node_t *subst = type ? n5_lift_capture(env, type, cloned) : NULL;
  return subst ? subst : cloned;
}

/* ---- 克隆主体 ---- */

static node_t *n5_clone(n5_env_t *env, node_t *src) {
  if (!src) {
    return NULL;
  }
  node_kind_t kind = node_get_kind(src);
  /* #dispose 脱糖（表达式槽整体替换；非 dispose builtin 走通用克隆）。 */
  if (kind == CLUX_NODE_EXPR_BUILTIN && n5_is_dispose_builtin(src)) {
    return n5_desugar_dispose(env, src);
  }
  size_t saved_loop_mark = env->loop_mark;
  size_t saved_func_mark = env->func_mark;
  node_t *saved_ret_expr = env->cur_ret_expr;
  size_t binds_base = vec_get_size(env->binds);
  if (kind == CLUX_NODE_STMT_FOR || kind == CLUX_NODE_STMT_WHILE ||
      kind == CLUX_NODE_STMT_DO_WHILE) {
    env->loop_mark = vec_get_size(env->stack);
  } else if (kind == CLUX_NODE_STMT_FUNC ||
             (kind == CLUX_NODE_EXPR_FUNC_DECL &&
              (!node_get_parent(src) ||
               node_get_kind(node_get_parent(src)) != CLUX_NODE_STMT_FUNC))) {
    /* 函数边界水位：体内 return/break/continue unwind 不越出；形参
       名字→类型入 binds（#dispose 形参实参查名面；形参不自动析构，
       与旧管线一致）。STMT_FUNC 包装层统一处理（EXPR_FUNC_DECL 与
       函数表达式共用 kind，父级 STMT_FUNC 时跳过防双登记）。 */
    env->func_mark = vec_get_size(env->stack);
    env->loop_mark = env->func_mark;
    node_t *decl =
        kind == CLUX_NODE_STMT_FUNC ? stmt_func_node_get_func_decl(src) : src;
    env->cur_ret_expr = decl ? func_decl_node_get_return(decl) : NULL;
    node_t *params = decl ? func_decl_node_get_params(decl) : NULL;
    size_t count = params ? func_params_node_get_param_count(params) : 0;
    for (size_t idx = 0; idx < count; idx++) {
      node_t *param = func_params_node_get_param(params, idx);
      node_t *name = param ? func_param_node_get_name(param) : NULL;
      if (!n5_is_name_form(name)) {
        continue;
      }
      char *text = n5_leaf_text(env, name);
      clux_type_t *type = n5_type_eval(env, func_param_node_get_type(param));
      int ok = text ? n5_bind_push(env, text, type) : 1;
      if (text) {
        allocator_free(env->channel, (void **)&text);
      }
      if (!ok) {
        env->loop_mark = saved_loop_mark;
        env->func_mark = saved_func_mark;
        env->cur_ret_expr = saved_ret_expr;
        return NULL;
      }
    }
  }
  node_t *out = create_node(env->facade, kind);
  if (!out) {
    env->loop_mark = saved_loop_mark;
    env->func_mark = saved_func_mark;
    env->cur_ret_expr = saved_ret_expr;
    return NULL;
  }
  node_set_location(out, node_get_location(src));
  int ok = 1;
  if (kind == CLUX_NODE_PROGRAM) {
    ok = n5_process_stmt_children(env, node_get_children(src), out, 1);
  } else if (kind == CLUX_NODE_STMT_BLOCK) {
    ok = n5_process_stmt_children(env, node_get_children(src), out, 0);
  } else if (kind == CLUX_NODE_EXPR_CONSTRUCT) {
    /* 匿名构造 TYPE 槽回填：预扫描表反查 → nonamed$N 名字叶。 */
    vec_t *children = node_get_children(src);
    for (size_t idx = 0; ok && idx < vec_get_size(children); idx++) {
      node_t *child = (node_t *)vec_get(children, idx);
      if (idx == (size_t)CLUX_EXPR_CONSTRUCT_TYPE && !child) {
        n5_anon_t *anon = n5_anon_find(env, src);
        node_t *back =
            anon ? n5_ident(env, anon->name, node_get_location(src)) : NULL;
        if (!back && anon) {
          ok = 0;
          continue;
        }
        node_add_child(out, back);
        continue;
      }
      if (!child) {
        node_add_child(out, NULL); /* NULL 槽保留下标（同 N1 协议） */
        continue;
      }
      node_t *clone = n5_lift_guard(env, child);
      if (!clone) {
        ok = 0;
        continue;
      }
      node_add_child(out, clone);
    }
  } else {
    /* §4.17 P3 槽位克隆通道（children 级 guard dispatch，clone.c 同构）：
       武装上下文下——惰性父（&&/||/?:）整棵解除（提升即提前求值破坏
       短路）；skip_top 命中 VAR/RETURN 帧 VALUE 槽时顶层直通（bypass
       guard 后立即复位，嵌套子树照常捕获）；函数定义子树（形参/捕获
       默认值在调用点求值，非本槽求值位）解除；其余子节点经 lift guard
       （临时根捕获为 $tmp$N 替身）。 */
    vec_t *children = node_get_children(src);
    int saved_lift_active = env->lift_active;
    if (env->lift_active && n5_lift_is_lazy_parent(src)) {
      env->lift_active = 0;
    }
    for (size_t idx = 0; ok && idx < vec_get_size(children); idx++) {
      node_t *child = (node_t *)vec_get(children, idx);
      if (!child) {
        node_add_child(out, NULL); /* NULL 槽保留下标（同 N1 协议） */
        continue;
      }
      if (env->lift_active && env->lift_skip_top &&
          ((kind == CLUX_NODE_STMT_VAR && idx == (size_t)CLUX_STMT_VAR_VALUE) ||
           (kind == CLUX_NODE_STMT_RETURN &&
            idx == (size_t)CLUX_STMT_RETURN_VALUE))) {
        env->lift_skip_top = 0;
        node_t *clone = n5_clone(env, child);
        if (!clone) {
          ok = 0;
          continue;
        }
        node_add_child(out, clone);
        continue;
      }
      if (env->lift_active &&
          (node_get_kind(child) == CLUX_NODE_EXPR_FUNC_DECL ||
           node_get_kind(child) == CLUX_NODE_STMT_FUNC)) {
        int fn_saved_active = env->lift_active;
        env->lift_active = 0;
        node_t *clone = n5_clone(env, child);
        env->lift_active = fn_saved_active;
        if (!clone) {
          ok = 0;
          continue;
        }
        node_add_child(out, clone);
        continue;
      }
      node_t *clone = n5_lift_guard(env, child);
      if (!clone) {
        ok = 0;
        continue;
      }
      node_add_child(out, clone);
    }
    env->lift_active = saved_lift_active;
  }
  n5_binds_truncate(env, binds_base);
  env->loop_mark = saved_loop_mark;
  env->func_mark = saved_func_mark;
  env->cur_ret_expr = saved_ret_expr;
  return ok ? out : NULL;
}

/* ---- 生命周期退化（§3.15.5：初始化 = 目标位构造，var 定义槽） ----
   白皮书钩子选择矩阵的退化实现（批A：同型两路径）：
   - VALUE 为 .T{...} 同型构造且 T 有指针 self 的 __init__ →
     var a: T = undefined; T::__init__(a.&, <字段值...>);
   - VALUE 为已有值 x:T（名字叶，类型可重放）且 T 有指针 self 的
     __init_copy__ → var a: T = undefined; T::__init_copy__(a.&, x[.&]);
   单遍封口：退化后 VALUE 槽是 undefined 字面量（非构造/名字叶，
   可退化形态消失），复跑天然幂等；无钩子/钩子非指针 self/类型
   不可解析 → 不退化（保守直通，行为不变）。 */

typedef enum {
  N5_LC_NONE = 0,
  N5_LC_INIT,        /* 同型构造 + __init__ → 到位构造 */
  N5_LC_COPY,        /* 同型已有值 + __init_copy__ → 复制构造 */
  N5_LC_INIT_SINGLE, /* 异型已有值 + __init__ → 隐式构造 */
  N5_LC_ANON_COPY,   /* 匿名构造源（TYPE 槽 NULL）+ 指针 self
                        __init_copy__ → 三连（#413 §5.16.5-6：临时
                        物化 → 复制到目标位 → 临时析构——匿名对象
                        的代价，删批F-3 铺平路径） */
  N5_LC_SYNTH_COPY,  /* 同型已有值 + 无 __init_copy__ 钩子 + 非平凡
                        struct（含 class 字段等）→ 合成 $copy$T 调用
                        （#438 裁决①：与 $dispose$T 同构的模块级合成
                        体，class 字段经其全局化钩子） */
  N5_LC_ANON_FIELDS, /* #444 批次2：匿名位置构造源 + struct 宿主 →
                        逐字段构造退化（用户裁决：非平凡只在具体字段
                        上——平凡字段直赋、class 字段经 __init_copy__
                        转交、非平凡 struct 字段经 $copy$F 合成体），
                        VALUE → undefined */
} n5_lc_kind_t;

typedef struct {
  n5_lc_kind_t kind;
  n5_hook_t *hook;         /* __init__ / __init_copy__（指针 self）；
                              SYNTH_COPY 未用（合成体无钩子） */
  clux_type_t *param_type; /* ANON_COPY：三连目标类型（var 声明类型，
                              引擎类型借用）；SYNTH_COPY：同型源类型
                              （$copy$ 登记用）；ANON_FIELDS：逐字段
                              目标类型（同 var 声明类型） */
  n5_anon_t *anon;         /* ANON_FIELDS：整槽消费的匿名条目（收尾
                              synth 跳过空壳 nonamed$N）；NULL = 反查
                              未命中（防御，仍退化不跳合成） */
} n5_lc_plan_t;

/* 构造源退化形态判定（#402 三槽共用，§3.15.5 裁决二——构造源与名字源
   同退化）：value 是构造表达式且目标 type 是 struct/class →
   - form 3：同型具名构造（TYPE 槽 == type）+ 指针 self __init__ →
     到位 unpack（与 var 槽 N5_LC_INIT 同款，显式类型化 .T{...} 仅
     __init__ 一次）；
   - form 4：匿名构造（TYPE 槽 NULL）+ 指针 self __init_copy__ →
     三连（与 var 槽 N5_LC_ANON_COPY 同款，§5.16.5-6）。
   异型具名构造（base != type）不命中——上行转换属批F-4。 */
static int
n5_lc_construct_form(n5_env_t *env, node_t *value, clux_type_t *type) {
  if (!value || node_get_kind(value) != CLUX_NODE_EXPR_CONSTRUCT || !type ||
      (clux_type_kind_unwrap(type) != CLUX_TYPE_STRUCT &&
       clux_type_kind_unwrap(type) != CLUX_TYPE_CLASS)) {
    return 0;
  }
  const char *struct_name = clux_type_get_name(type);
  if (!struct_name) {
    return 0;
  }
  node_t *type_slot = node_get_child(value, CLUX_EXPR_CONSTRUCT_TYPE);
  if (!type_slot) {
    /* 匿名构造源只需 __init_copy__（三连复制步）——不前置 __init__
       门禁：到位构造（form 3）才要求指针 self __init__（#413）。 */
    n5_hook_t *copy_hook = n5_find_hook(env, struct_name, "__init_copy__");
    return copy_hook && copy_hook->self_ptr ? 4 : 0;
  }
  n5_hook_t *hook = n5_find_hook(env, struct_name, "__init__");
  if (!hook || !hook->self_ptr) {
    return 0;
  }
  clux_type_t *base = n5_type_eval(env, type_slot);
  return base == type ? 3 : 0;
}

/* #444 批次2：非平凡字段源形态判定——名字叶（用户名 / 克隆期提升后
   的 $tmp 叶）或可提升临时根（CALL/具名 CONSTRUCT 且 disposable，克隆
   期由 lift 换成 $tmp 名字叶），类型严格等于字段类型（非平凡只在
   具体字段上——严格相等，鸭子构造不进字段转交面）。 */
static int n5_lc_field_src_ok(n5_env_t *env, node_t *elem, clux_type_t *ftype) {
  if (!elem || !ftype) {
    return 0;
  }
  if (n5_is_name_form(elem)) {
    return n5_expr_type(env, elem) == ftype;
  }
  return n5_lift_is_root(env, elem) && n5_expr_type(env, elem) == ftype;
}

/* #444 批次2：ANON_FIELDS 资格谓词（调用点已保证 TYPE 槽 NULL + 宿主
   struct）：元素数 == 字段数且全位置（拒 CONSTRUCT_FIELD 具名与
   REST 展开）；class 字段须指针 self __init_copy__ 且源形态合格、
   非平凡 struct 字段须源形态合格（$copy$F 两参取址）；平凡字段排除
   匿名构造源（TYPE 槽 NULL 的 CONSTRUCT——整槽消费后 nonamed 空壳
   不可执行）。零元素不命中（保守直通既有行为）。 */
static int
n5_lc_anon_fields_ok(n5_env_t *env, node_t *value, clux_type_t *type) {
  size_t count = construct_node_get_elem_count(value);
  if (count == 0 || count != clux_struct_field_count(type)) {
    return 0;
  }
  for (size_t idx = 0; idx < count; idx++) {
    node_t *elem = construct_node_get_elem(value, idx);
    const clux_struct_field_t *field = clux_struct_get_field(type, idx);
    if (!elem || !field || node_get_kind(elem) == CLUX_NODE_EXPR_REST ||
        node_get_kind(elem) == CLUX_NODE_EXPR_CONSTRUCT_FIELD) {
      return 0;
    }
    if (clux_type_kind_unwrap(field->type) == CLUX_TYPE_CLASS) {
      n5_hook_t *hook =
          n5_find_hook(env, clux_type_get_name(field->type), "__init_copy__");
      if (!hook || !hook->self_ptr ||
          !n5_lc_field_src_ok(env, elem, field->type)) {
        return 0;
      }
      continue;
    }
    if (n5_type_needs_life(env, field->type, N5_LIFE_COPY) &&
        !n5_lc_field_src_ok(env, elem, field->type)) {
      return 0;
    }
    if (node_get_kind(elem) == CLUX_NODE_EXPR_CONSTRUCT &&
        !node_get_child(elem, CLUX_EXPR_CONSTRUCT_TYPE)) {
      return 0; /* 平凡字段不吃匿名构造源 */
    }
  }
  return 1;
}

/* #444 批次2：ANON_FIELDS 逐字段 post 语句发射（push 进 posts，驱动器
   append clone 后统一追加）。class 字段 = 全局化钩子直调
   $f$N(x.f[.&], elem[.&])（self_ptr/src_ptr 按钩子声明，synth_copy_assign
   同构）；非平凡 struct 字段 = $copy$F(x.f.&, elem.&)；平凡字段 =
   assign x.f = elem 包 STMT_EXPR 语句槽协议。失败返回 0（elem 移入由
   arena 所有权统一回收）。 */
static int n5_lc_emit_field_stmt(n5_env_t *env,
                                 vec_t *posts,
                                 const char *self_name,
                                 const clux_struct_field_t *field,
                                 node_t *elem,
                                 const location_t *loc) {
  clux_type_kind_t fkind = clux_type_kind_unwrap(field->type);
  n5_hook_t *hook =
      fkind == CLUX_TYPE_CLASS
          ? n5_find_hook(env, clux_type_get_name(field->type), "__init_copy__")
          : NULL;
  node_t *wrap;
  if (hook) {
    node_t *callee = n5_ident(env, hook->id_name, loc);
    node_t *l =
        callee ? n5_member_access(env, self_name, field->name, loc) : NULL;
    node_t *call = l ? create_call_node(env->facade) : NULL;
    if (!call) {
      return 0;
    }
    n5_synth_loc(call, loc);
    call_node_set_callee(call, callee);
    if (hook->self_ptr) {
      l = n5_wrap_postfix(env, l, ".&");
    }
    if (l && hook->src_ptr) {
      elem = n5_wrap_postfix(env, elem, ".&");
    }
    if (!l || !elem) {
      return 0;
    }
    call_node_add_arg(call, l);
    call_node_add_arg(call, elem);
    wrap = create_stmt_expr_node(env->facade);
    if (!wrap) {
      return 0;
    }
    n5_synth_loc(wrap, loc);
    stmt_expr_node_set_expr(wrap, call);
  } else if (fkind == CLUX_TYPE_STRUCT &&
             n5_type_needs_life(env, field->type, N5_LIFE_COPY)) {
    const char *fcallee = n5_life_register(env, field->type, loc, N5_LIFE_COPY);
    node_t *callee_node = fcallee ? n5_ident(env, fcallee, loc) : NULL;
    node_t *l =
        callee_node ? n5_member_access(env, self_name, field->name, loc) : NULL;
    node_t *l_addr = l ? n5_wrap_postfix(env, l, ".&") : NULL;
    node_t *r_addr = l_addr ? n5_wrap_postfix(env, elem, ".&") : NULL;
    node_t *call = r_addr ? create_call_node(env->facade) : NULL;
    if (!call) {
      return 0;
    }
    n5_synth_loc(call, loc);
    call_node_set_callee(call, callee_node);
    call_node_add_arg(call, l_addr);
    call_node_add_arg(call, r_addr);
    wrap = create_stmt_expr_node(env->facade);
    if (!wrap) {
      return 0;
    }
    n5_synth_loc(wrap, loc);
    stmt_expr_node_set_expr(wrap, call);
  } else {
    /* 平凡字段直赋（n5_synth_copy_assign 同构）。 */
    node_t *l = n5_member_access(env, self_name, field->name, loc);
    node_t *sym = l ? n5_symbol(env, "=", loc) : NULL;
    node_t *assign = sym ? create_assign_node(env->facade) : NULL;
    if (!assign) {
      return 0;
    }
    n5_synth_loc(assign, loc);
    assign_node_set_left(assign, l);
    assign_node_set_symbol(assign, sym);
    assign_node_set_value(assign, elem);
    wrap = create_stmt_expr_node(env->facade);
    if (!wrap) {
      return 0;
    }
    n5_synth_loc(wrap, loc);
    stmt_expr_node_set_expr(wrap, assign);
  }
  return vec_push(posts, wrap) ? 1 : 0;
}

/* 退化规划：STMT_VAR 定义槽形态 → 退化方案（N5_LC_NONE = 不退化）。 */
static void n5_lc_plan(n5_env_t *env, node_t *stmt, n5_lc_plan_t *plan) {
  plan->kind = N5_LC_NONE;
  plan->hook = NULL;
  plan->param_type = NULL;
  plan->anon = NULL;
  node_t *value = stmt_var_node_get_value(stmt);
  if (!value) {
    return;
  }
  /* 合成名豁免（单遍封口幂等，批F-3）：$tmp$init$N 等中转变量复跑
     不再退化——退化产物以用户名为实参的形态已消失，此处豁免保证
     重复扫描稳定。 */
  char *stmt_text = n5_leaf_text(env, stmt_var_node_get_name(stmt));
  int synth_named = stmt_text && stmt_text[0] == '$';
  if (stmt_text) {
    allocator_free(env->channel, (void **)&stmt_text);
  }
  if (synth_named) {
    return;
  }
  clux_type_t *type = n5_type_eval(env, stmt_var_node_get_type(stmt));
  if (!type || (clux_type_kind_unwrap(type) != CLUX_TYPE_STRUCT &&
                clux_type_kind_unwrap(type) != CLUX_TYPE_CLASS)) {
    return;
  }
  const char *struct_name = clux_type_get_name(type);
  if (!struct_name) {
    return;
  }
  if (node_get_kind(value) == CLUX_NODE_EXPR_CONSTRUCT) {
    node_t *type_slot = node_get_child(value, CLUX_EXPR_CONSTRUCT_TYPE);
    if (type_slot) {
      /* 同型构造：构造 base 类型 == 目标类型（引擎类型指针相等）。 */
      clux_type_t *base = n5_type_eval(env, type_slot);
      if (base != type) {
        return;
      }
      n5_hook_t *hook = n5_find_hook(env, struct_name, "__init__");
      if (hook && hook->self_ptr) {
        plan->kind = N5_LC_INIT;
        plan->hook = hook;
      }
      return;
    }
    /* 匿名构造源（TYPE 槽 NULL，克隆期回填 nonamed$N）+ 指针 self
       __init_copy__ → 三连退化（#413 §5.16.5-6：临时物化 → 复制到
       目标位 → 临时析构；param_type = 三连目标类型）。无
       __init_copy__ 不退化——检查通道报错。异型构造源（有 TYPE 槽
       且 base != type）已在上面 return，不进三连（批F-4 上行裁决）。 */
    n5_hook_t *hook = n5_find_hook(env, struct_name, "__init_copy__");
    if (hook && hook->self_ptr) {
      plan->kind = N5_LC_ANON_COPY;
      plan->hook = hook;
      plan->param_type = type;
      return;
    }
    /* #444 批次2：struct 宿主 + 匿名位置构造源 + 无 __init_copy__ 钩子
       → 逐字段构造退化（用户裁决：非平凡只在具体字段上——平凡字段
       直赋、class 字段经 __init_copy__ 转交、非平凡 struct 字段经
       $copy$F 合成体），VALUE → undefined + 逐字段 post 语句。class
       宿主不进本分支（匿名源到 class 维持 #413 语义：无钩子不退化
       交由检查通道报错）。 */
    if (clux_type_kind_unwrap(type) == CLUX_TYPE_STRUCT &&
        n5_lc_anon_fields_ok(env, value, type)) {
      plan->kind = N5_LC_ANON_FIELDS;
      plan->param_type = type;
      plan->anon = n5_anon_find(env, value);
    }
    return;
  }
  if (n5_is_name_form(value)) {
    /* 源值类型可重放（binds/scope 查无名 → 保守不退化）。 */
    clux_type_t *src = n5_expr_type(env, value);
    if (src == type) {
      n5_hook_t *hook = n5_find_hook(env, struct_name, "__init_copy__");
      if (hook && hook->self_ptr) {
        plan->kind = N5_LC_COPY;
        plan->hook = hook;
      } else if (clux_type_kind_unwrap(type) == CLUX_TYPE_STRUCT &&
                 n5_type_needs_life(env, type, N5_LIFE_COPY)) {
        /* 无 __init_copy__ 钩子的非平凡 struct → $copy$T 合成体
           （#438 裁决①）：class 一律有钩子（#410 默认合成），struct
           含非平凡成分时合成调用；平凡 struct 不退化（memcpy 即
           语义）。 */
        plan->kind = N5_LC_SYNTH_COPY;
        plan->param_type = type;
      }
      return;
    }
    /* 隐式构造（§3.15.5 矩阵：已有值 x: U）→ 到位构造，源直传。 */
    n5_hook_t *hook = n5_implicit_init_hook(env, struct_name, src);
    if (hook) {
      plan->kind = N5_LC_INIT_SINGLE;
      plan->hook = hook;
    }
  }
}

/* 退化发射：VALUE 克隆体拆作钩子实参、VALUE 槽换 undefined，钩子
   调用语句追加 var 之后。lifted 临时（构造字段内嵌套临时根）已由
   武装克隆捕获、经调用方提升到 var 前，其析构由调用方追加调用后。
   失败返回 0。 */
/* 现成节点的合成文本 loc：文本投 mount_arena、区间指向副本（与
   n5_text_node 同协议，供不走 n5_text_node 构造的节点用——undefined
   是 keyword 形态节点，直接借引用区间会让 unparse 吐出引用处原文）。
   失败返回 0。 */
static int n5_set_text_loc(n5_env_t *env,
                           node_t *node,
                           const char *text,
                           const location_t *ref) {
  size_t len = strlen(text);
  pass_arena_t *text_arena = (env->sema && env->sema->mount_arena)
                                 ? env->sema->mount_arena
                                 : env->ctx->arena;
  char *owned = (char *)pass_arena_alloc(text_arena, len + 1);
  if (!owned) {
    return 0;
  }
  memcpy(owned, text, len + 1);
  location_t loc = *ref;
  loc.begin.offset = owned;
  loc.end.offset = owned + len;
  location_mark_synthetic(&loc);
  node_set_location(node, &loc);
  return 1;
}

/* var <name>: <type> = <value|undefined>; 发射（目标位/中转 var 样板，
   #402 form 3/4 三槽共用）。value NULL 时合成 undefined 字面量。失败
   返回 0。 */
static int n5_lc_emit_var(n5_env_t *env,
                          node_t *out,
                          const char *name,
                          clux_type_t *type,
                          node_t *value,
                          const location_t *loc) {
  node_t *var = create_stmt_var_node(env->facade);
  node_t *kw = var ? n5_symbol(env, "var", loc) : NULL;
  node_t *nm = kw ? n5_ident(env, name, loc) : NULL;
  node_t *tn = nm ? n5_render_type(env, type, loc) : NULL;
  node_t *val = tn ? value : NULL;
  if (!val) {
    val = tn ? create_literal_undefined_node(env->facade) : NULL;
    if (val && !n5_set_text_loc(env, val, "undefined", loc)) {
      val = NULL;
    }
  }
  if (!var || !kw || !nm || !tn || !val) {
    return 0;
  }
  n5_synth_loc(var, loc);
  stmt_var_node_set_keyword(var, kw);
  stmt_var_node_set_name(var, nm);
  stmt_var_node_set_type(var, tn);
  stmt_var_node_set_value(var, val);
  stmt_var_node_set_export(var, NULL);
  stmt_var_node_set_comptime(var, NULL);
  node_add_child(out, var);
  return 1;
}

/* 钩子调用语句样板：T::<hook>(<self_name>.&, ...)。unpack 非空按 form 3
   到位形态追加实参（CONSTRUCT_FIELD unwrap 元素移入）；否则追加 src 单
   实参（src_ptr 时 .& 包裹，form 4 中转名直传）。失败返回 NULL。 */
static node_t *n5_lc_hook_call_stmt(n5_env_t *env,
                                    n5_hook_t *hook,
                                    const char *self_name,
                                    const location_t *loc,
                                    node_t *src,
                                    node_t *unpack) {
  node_t *callee = n5_ident(env, hook->id_name, loc);
  node_t *self_base = callee ? n5_ident(env, self_name, loc) : NULL;
  node_t *self_arg = self_base ? n5_wrap_postfix(env, self_base, ".&") : NULL;
  node_t *call = self_arg ? create_call_node(env->facade) : NULL;
  if (!call) {
    return NULL;
  }
  n5_synth_loc(call, loc);
  call_node_set_callee(call, callee);
  call_node_add_arg(call, self_arg);
  if (unpack) {
    size_t count = construct_node_get_elem_count(unpack);
    for (size_t idx = 0; idx < count; idx++) {
      node_t *elem = construct_node_get_elem(unpack, idx);
      node_t *arg =
          elem && node_get_kind(elem) == CLUX_NODE_EXPR_CONSTRUCT_FIELD
              ? construct_field_node_get_value(elem)
              : elem;
      if (!arg) {
        return NULL;
      }
      call_node_add_arg(call, arg);
    }
  } else {
    if (!src) {
      return NULL;
    }
    node_t *src_arg = hook->src_ptr ? n5_wrap_postfix(env, src, ".&") : src;
    if (!src_arg) {
      return NULL;
    }
    call_node_add_arg(call, src_arg);
  }
  node_t *wrap = create_stmt_expr_node(env->facade);
  if (!wrap) {
    return NULL;
  }
  n5_synth_loc(wrap, loc);
  stmt_expr_node_set_expr(wrap, call);
  return wrap;
}

/* #444 批次2：ANON_FIELDS 道提升 var 发射——class 构造根不走 VALUE
   形态（var t: C = .C{...} 绕过构造钩子，违批F-3 统一钩子协议），改
   var t: C = undefined; $f$N(t.&, <构造元素...>)（unpack 到位，元素经
   钩子实参移入）；其余条目（CALL 源 / struct 构造根）走原 value 形态
   （n5_lift_emit_vars 同款）。失败返回 0。 */
static int n5_lift_emit_vars_lc(n5_env_t *env, node_t *block, size_t base) {
  for (size_t idx = base; idx < vec_get_size(env->lift_temps); idx++) {
    n5_lift_temp_t *entry = (n5_lift_temp_t *)vec_get(env->lift_temps, idx);
    n5_hook_t *ihook =
        entry->type && entry->value &&
                clux_type_kind_unwrap(entry->type) == CLUX_TYPE_CLASS
            ? n5_find_hook(env, clux_type_get_name(entry->type), "__init__")
            : NULL;
    if (ihook && ihook->self_ptr &&
        node_get_kind(entry->value) == CLUX_NODE_EXPR_CONSTRUCT) {
      node_t *var = create_stmt_var_node(env->facade);
      node_t *kw = var ? n5_symbol(env, "var", entry->loc) : NULL;
      node_t *name = kw ? n5_ident(env, entry->name, entry->loc) : NULL;
      node_t *tn = name ? n5_render_type(env, entry->type, entry->loc) : NULL;
      node_t *undef = tn ? create_literal_undefined_node(env->facade) : NULL;
      if (!var || !kw || !name || !tn || !undef ||
          !n5_set_text_loc(env, undef, "undefined", entry->loc)) {
        return 0;
      }
      n5_synth_loc(var, entry->loc);
      stmt_var_node_set_keyword(var, kw);
      stmt_var_node_set_name(var, name);
      stmt_var_node_set_type(var, tn);
      stmt_var_node_set_value(var, undef);
      stmt_var_node_set_export(var, NULL);
      stmt_var_node_set_comptime(var, NULL);
      node_add_child(block, var);
      node_t *call_stmt = n5_lc_hook_call_stmt(
          env, ihook, entry->name, entry->loc, NULL, entry->value);
      if (!call_stmt) {
        return 0;
      }
      node_add_child(block, call_stmt);
      entry->type_node = NULL; /* 渲染已移入提升 var */
      entry->value = NULL;     /* 构造已移入钩子实参 */
      continue;
    }
    node_t *var = create_stmt_var_node(env->facade);
    node_t *kw = var ? n5_symbol(env, "var", entry->loc) : NULL;
    node_t *name = kw ? n5_ident(env, entry->name, entry->loc) : NULL;
    if (!var || !kw || !name || !entry->type_node || !entry->value) {
      return 0;
    }
    n5_synth_loc(var, entry->loc);
    stmt_var_node_set_keyword(var, kw);
    stmt_var_node_set_name(var, name);
    stmt_var_node_set_type(var, entry->type_node);
    stmt_var_node_set_value(var, entry->value);
    stmt_var_node_set_export(var, NULL);
    stmt_var_node_set_comptime(var, NULL);
    entry->type_node = NULL;
    entry->value = NULL;
    node_add_child(block, var);
  }
  return 1;
}

/* 合成 var 的 binds 登记 + disposable unwind ref 入栈（活到块尾，#402
   form 3/4 三槽共用；登记序决定逆序析构次序）。失败返回 0（ref 留由
   调用方 goto done 统一截断释放）。 */
static int n5_lc_bind_unwind(n5_env_t *env,
                             const char *name,
                             clux_type_t *type,
                             const location_t *loc) {
  if (!n5_bind_push(env, name, type)) {
    return 0;
  }
  if (!n5_type_needs_dispose(env, type)) {
    return 1;
  }
  n5_ref_t *ref = allocator_alloc(env->channel, sizeof(n5_ref_t));
  char *ref_name = ref ? allocator_alloc(env->channel, strlen(name) + 1) : NULL;
  if (!ref || !ref_name) {
    allocator_free(env->channel, (void **)&ref_name);
    allocator_free(env->channel, (void **)&ref);
    return 0;
  }
  strcpy(ref_name, name);
  ref->is_defer = 0;
  ref->type = type;
  ref->loc = loc;
  ref->name = ref_name;
  ref->callee = n5_dispose_register(env, type, loc);
  if (!ref->callee || !vec_push(env->stack, ref)) {
    allocator_free(env->channel, (void **)&ref->name);
    allocator_free(env->channel, (void **)&ref);
    return 0;
  }
  return 1;
}

static int n5_lc_emit(n5_env_t *env,
                      node_t *out,
                      node_t *clone,
                      const n5_lc_plan_t *plan,
                      vec_t *posts) {
  const location_t *loc = node_get_location(clone);
  node_t *cval = stmt_var_node_get_value(clone);
  char *var_text = n5_leaf_text(env, stmt_var_node_get_name(clone));
  node_t *undef = create_literal_undefined_node(env->facade);
  if (!var_text || !undef || !n5_set_text_loc(env, undef, "undefined", loc)) {
    if (undef) {
      /* 产物树不逐节点销毁（arena 所有权）：仅回退槽位防悬空。 */
      stmt_var_node_set_value(clone, undef);
    }
    allocator_free(env->channel, (void **)&var_text);
    return 0;
  }
  /* #444 批次2：ANON_FIELDS 逐字段发射——VALUE 槽置 undefined 后按
     字段声明序遍历克隆元素（资格期与发射期字段序天然对齐），post
     语句（平凡直赋 / class 钩子直调 / $copy$F）push 进 posts，由驱动
     器 append clone 后统一追加。元素已部分移入时失败（arena 统一
     回收），仅回退 var 槽防悬空。 */
  if (plan->kind == N5_LC_ANON_FIELDS) {
    size_t count = construct_node_get_elem_count(cval);
    int ok = count == clux_struct_field_count(plan->param_type);
    for (size_t idx = 0; ok && idx < count; idx++) {
      node_t *elem = construct_node_get_elem(cval, idx);
      const clux_struct_field_t *field =
          clux_struct_get_field(plan->param_type, idx);
      ok = field &&
           n5_lc_emit_field_stmt(env, posts, var_text, field, elem, loc);
    }
    stmt_var_node_set_value(clone, undef);
    allocator_free(env->channel, (void **)&var_text);
    return ok ? 1 : 0;
  }
  node_t *self_base = n5_ident(env, var_text, loc);
  node_t *self_arg = self_base ? n5_wrap_postfix(env, self_base, ".&") : NULL;
  /* SYNTH_COPY callee 现算（$copy$ 登记在克隆后首次命中点，与合成
     循环共享幂等去重）；其余 kind 走钩子 $f$N id。 */
  const char *callee_name =
      plan->kind == N5_LC_SYNTH_COPY
          ? n5_life_register(env, plan->param_type, loc, N5_LIFE_COPY)
          : plan->hook->id_name;
  node_t *callee = callee_name ? n5_ident(env, callee_name, loc) : NULL;
  allocator_free(env->channel, (void **)&var_text);
  if (!self_arg || !callee) {
    return 0;
  }
  node_t *call = create_call_node(env->facade);
  if (!call) {
    return 0;
  }
  n5_synth_loc(call, loc);
  call_node_set_callee(call, callee);
  call_node_add_arg(call, self_arg);
  if (plan->kind == N5_LC_ANON_COPY) {
    /* 匿名构造源 → $src 三连（#413 §5.16.5-6，删批F-3 铺平路径）：
         var $src$init$N: T = <构造>;      ← 临时物化（构造自克隆 var 移入）
         var a: T = undefined;             ← 公共尾部统一置位
         T::__init_copy__(a.&, $src$init$N[.&]); ← 复制到目标位
         <块尾 T::__dispose__($src$init$N.&)>;   ← 临时析构（unwind）
       $src 按源形态 .& 包裹（__init_copy__ src_ptr）；中转变量挂构造源
       （非目标位形态），不占 $tmp$init$ 名字域——verify 邻接契约
       （undefined + 钩子调用紧随）只覆盖目标位 var；$src 活到块尾：
       binds 登记 + disposable 时 unwind 入栈（与实参槽中转同款）。 */
    char buf[32];
    int written =
        snprintf(buf, sizeof(buf), "$src$init$%zu", env->init_counter);
    if (written <= 0 || (size_t)written >= sizeof(buf)) {
      return 0;
    }
    env->init_counter++;
    node_t *tvar = create_stmt_var_node(env->facade);
    node_t *tkw = tvar ? n5_symbol(env, "var", loc) : NULL;
    node_t *tname = tkw ? n5_ident(env, buf, loc) : NULL;
    node_t *ttype = tname ? n5_render_type(env, plan->param_type, loc) : NULL;
    if (!tvar || !tkw || !tname || !ttype) {
      return 0;
    }
    n5_synth_loc(tvar, loc);
    stmt_var_node_set_keyword(tvar, tkw);
    stmt_var_node_set_name(tvar, tname);
    stmt_var_node_set_type(tvar, ttype);
    stmt_var_node_set_value(tvar, cval); /* 构造移动（arena 所有权） */
    stmt_var_node_set_export(tvar, NULL);
    stmt_var_node_set_comptime(tvar, NULL);
    node_add_child(out, tvar);
    node_t *src_ref = n5_ident(env, buf, loc);
    node_t *src_arg = src_ref && plan->hook->src_ptr
                          ? n5_wrap_postfix(env, src_ref, ".&")
                          : src_ref;
    if (!src_arg) {
      return 0;
    }
    call_node_add_arg(call, src_arg);
    if (!n5_bind_push(env, buf, plan->param_type)) {
      return 0;
    }
    if (n5_type_needs_dispose(env, plan->param_type)) {
      n5_ref_t *ref = allocator_alloc(env->channel, sizeof(n5_ref_t));
      char *ref_name =
          ref ? allocator_alloc(env->channel, (size_t)written + 1) : NULL;
      if (!ref || !ref_name) {
        allocator_free(env->channel, (void **)&ref_name);
        allocator_free(env->channel, (void **)&ref);
        return 0;
      }
      memcpy(ref_name, buf, (size_t)written + 1);
      ref->is_defer = 0;
      ref->type = plan->param_type;
      ref->loc = loc;
      ref->name = ref_name;
      ref->callee = n5_dispose_register(env, plan->param_type, loc);
      if (!ref->callee || !vec_push(env->stack, ref)) {
        allocator_free(env->channel, (void **)&ref->name);
        allocator_free(env->channel, (void **)&ref);
        return 0;
      }
    }
  } else if (plan->kind == N5_LC_INIT) {
    size_t count = construct_node_get_elem_count(cval);
    for (size_t idx = 0; idx < count; idx++) {
      node_t *elem = construct_node_get_elem(cval, idx);
      node_t *arg =
          elem && node_get_kind(elem) == CLUX_NODE_EXPR_CONSTRUCT_FIELD
              ? construct_field_node_get_value(elem)
              : elem;
      if (!arg) {
        return 0;
      }
      call_node_add_arg(call, arg);
    }
  } else {
    /* 复制构造（__init_copy__）源按 src 形态 .& 包裹；隐式构造
       （单参 __init__）源直传（形参指针形态时源本就是指针类型）；
       SYNTH_COPY 合成体签名两参指针（self: *T, o: *T），源恒 .&。 */
    if (!cval) {
      return 0;
    }
    int src_ptr = plan->kind == N5_LC_SYNTH_COPY || plan->hook->src_ptr;
    node_t *src_arg = src_ptr ? n5_wrap_postfix(env, cval, ".&") : cval;
    if (!src_arg) {
      return 0;
    }
    call_node_add_arg(call, src_arg);
  }
  node_t *wrap = create_stmt_expr_node(env->facade);
  if (!wrap) {
    return 0;
  }
  n5_synth_loc(wrap, loc);
  stmt_expr_node_set_expr(wrap, call);
  stmt_var_node_set_value(clone, undef);
  return vec_push(posts, wrap) ? 1 : 0;
}

/* ---- 生命周期退化（§3.15.5：实参传递 = 形参目标位构造） ----
   foo(a)（a: T 同型、T 有指针 self 的 __init_copy__）退化为：
     var $tmp$init$N: T = undefined;
     T::__init_copy__($tmp$init$N.&, a[.&]);
     foo($tmp$init$N);
   $tmp$init$N 活到块尾（unwind 登记，不走 lift_temps 语句后析构）。
   callee 两形态：名字叶直调（实参 0 起）/ 闭包实例
   $f$N.$callee（实参 1 起跳过 env）。单遍封口：退化后实参是
   '$' 前缀合成名（plan 豁免）、钩子调用实参是 .& 包裹（非名字叶）
   且形参类型非 struct（指针），复跑天然幂等。 */

#define N5_LC_NEST_MAX 8 /* 嵌套调用递归深度上限（#403 防御） */

typedef struct {
  size_t arg_idx;              /* CALL 实参下标（含闭包 env 偏移） */
  size_t path[N5_LC_NEST_MAX]; /* 嵌套路径（#403 外部铺平）：外→内逐层
                                 实参下标；depth = 0 时未用 */
  size_t depth;                /* 嵌套深度（0 = 直接实参） */
  clux_type_t *type;           /* 形参类型（引擎类型借用） */
  n5_hook_t *hook; /* 命中钩子：__init_copy__（form 1）/ __init__
                        （form 2/3/4，hooks 表借用，指针 self） */
  int form;        /* 0 占位不用；1/2 = 名字源；3/4 = 构造源
                        （#402，n5_lc_construct_form） */
  int emitted;     /* 前段完整发射标记（Case I / 嵌套经提升，
                              post 跳过；#403） */
  clux_type_t *param_type;    /* form 4：三连目标类型（hit->type 同源） */
  n5_lift_temp_t *lift_entry; /* Case II 消费标记（NULL = 未消费）：
                                 构造被提升为 $tmpM 叶时指向提升条目 */
  node_t *lift_src; /* Case II：提升条目消费前的构造克隆体（init 实参） */
} n5_lc_arg_hit_t;

typedef struct {
  n5_lc_arg_hit_t *hits; /* channel（可 NULL=count 0） */
  size_t count;
} n5_lc_args_plan_t;

static void n5_lc_args_plan_free(n5_env_t *env, n5_lc_args_plan_t *plan) {
  if (plan->hits) {
    allocator_free(env->channel, (void **)&plan->hits);
  }
  plan->hits = NULL;
  plan->count = 0;
}

/* 实参命中判定（纯查询）：实参为用户名字叶或构造表达式 + 对应形参
   类型为 struct T。返回命中形态：0 = 不命中；1 = 复制构造（T 有指针
   self 的 __init_copy__ + 实参树上类型重放同型）；2 = 隐式构造（异型
   源与 T 的单参 __init__ 形参判等，§3.15.5）；3/4 = 构造源（#402
   裁决二，n5_lc_construct_form——匿名构造源不可提升（TYPE 槽 NULL
   → n5_expr_type NULL → 非临时根），form 3 具名构造可被提升为
   $tmpM 叶）。实参与形参下标天然对齐：闭包形态声明含 $env（param 0）
   与 call 实参 0（env 借用）一一对应，直调形态无 env 亦对齐——不做
   偏移扣减。 */
static int n5_lc_arg_hit_check(n5_env_t *env,
                               node_t *call,
                               n5_func_t *fn,
                               size_t arg_idx) {
  node_t *arg = call_node_get_arg(call, arg_idx);
  if (!arg) {
    return 0;
  }
  node_t *param = func_params_node_get_param(fn->params, arg_idx);
  node_t *ptype = param ? func_param_node_get_type(param) : NULL;
  clux_type_t *type = ptype ? n5_type_eval(env, ptype) : NULL;
  if (!type || (clux_type_kind_unwrap(type) != CLUX_TYPE_STRUCT &&
                clux_type_kind_unwrap(type) != CLUX_TYPE_CLASS)) {
    return 0;
  }
  if (!n5_is_name_form(arg)) {
    /* 构造源（#402 form 3/4，裁决二：实参槽同退化）。 */
    return n5_lc_construct_form(env, arg, type);
  }
  char *text = n5_leaf_text(env, arg);
  int user_named = text && text[0] != '$';
  if (text) {
    allocator_free(env->channel, (void **)&text);
  }
  if (!user_named) {
    return 0; /* 合成名豁免（含退化产物复跑幂等） */
  }
  const char *struct_name = clux_type_get_name(type);
  clux_type_t *src = n5_expr_type(env, arg);
  if (src == type) {
    n5_hook_t *hook =
        struct_name ? n5_find_hook(env, struct_name, "__init_copy__") : NULL;
    return hook && hook->self_ptr ? 1 : 0;
  }
  return n5_implicit_init_hook(env, struct_name, src) ? 2 : 0;
}

/* 嵌套调用递归扫描（#403 外部铺平）：h(g(.Res{ n })) 中 h 与 g 的实参
   地位相当——对 EXPR_CALL 实参递归下钻，命中携带外→内实参下标路径
   path[0..depth)。count_only = 1 只计数（plan->count 兼作计数器）；
   否则按同一遍历序写入 hits[plan->count] 一次性填充。返回 0 = 命中
   条目填充失败（防御：判定与填充应一致 / param1 求值失败）。 */
static int n5_lc_args_scan_call(n5_env_t *env,
                                node_t *call,
                                n5_lc_args_plan_t *plan,
                                const size_t *path,
                                size_t depth,
                                int count_only) {
  node_t *callee = call_node_get_callee(call);
  char *text = NULL;
  size_t arg_base = 0;
  if (n5_is_name_form(callee)) {
    text = n5_leaf_text(env, callee);
  } else if (callee && node_get_kind(callee) == CLUX_NODE_EXPR_BINARY) {
    node_t *left = binary_node_get_left(callee);
    node_t *right = binary_node_get_right(callee);
    if (n5_is_name_form(left) && right && n5_is_name_form(right) &&
        location_is(node_get_location(right), "$callee")) {
      text = n5_leaf_text(env, left);
      arg_base =
          1; /* 闭包实例调用：实参 0 为 env 借用（形参 0 同为 $env，下标对齐） */
    }
  }
  if (text && strncmp(text, "$defer$", 7) == 0) {
    /* N1 defer 退出点协议调用（本 pass 整体摘除对象）：不退化。 */
    allocator_free(env->channel, (void **)&text);
    return 1;
  }
  n5_func_t *fn = text ? n5_func_find(env, text) : NULL;
  if (text) {
    allocator_free(env->channel, (void **)&text);
  }
  if (!fn || !fn->params) {
    return 1;
  }
  size_t param_count = func_params_node_get_param_count(fn->params);
  size_t arg_count = call_node_get_arg_count(call);
  if (arg_count <= arg_base || param_count == 0) {
    return 1;
  }
  size_t limit =
      arg_count < arg_base + param_count ? arg_count : arg_base + param_count;
  size_t sub_path[N5_LC_NEST_MAX];
  for (size_t d = 0; d < depth; d++) {
    sub_path[d] = path[d];
  }
  for (size_t idx = arg_base; idx < limit; idx++) {
    int form = n5_lc_arg_hit_check(env, call, fn, idx);
    if (form != 0) {
      /* 命中条目填充（#403 一次性完成，消除旧两轮复查）。按命中形态
         填对应钩子：1/4 = __init_copy__（同型 copy / 匿名构造源三连）
         ，2/3 = __init__（异型隐式构造 / 具名构造到位，源直传）。
         form 4 三连目标类型 = 形参类型自身（#413 §5.16.5-6）。 */
      node_t *param = func_params_node_get_param(fn->params, idx);
      node_t *ptype = param ? func_param_node_get_type(param) : NULL;
      clux_type_t *type = ptype ? n5_type_eval(env, ptype) : NULL;
      n5_hook_t *hook =
          type && clux_type_get_name(type)
              ? n5_find_hook(env,
                             clux_type_get_name(type),
                             (form == 1 || form == 4) ? "__init_copy__"
                                                      : "__init__")
              : NULL;
      clux_type_t *param_type = NULL;
      if (form == 4) {
        param_type = type;
        if (!param_type) {
          return 0;
        }
      }
      if (!count_only) {
        if (!type || !hook) {
          return 0; /* 判定与填充应一致，防御 */
        }
        n5_lc_arg_hit_t *hit = &plan->hits[plan->count];
        hit->arg_idx = idx;
        for (size_t d = 0; d < depth; d++) {
          hit->path[d] = sub_path[d];
        }
        hit->depth = depth;
        hit->type = type;
        hit->hook = hook;
        hit->form = form;
        hit->emitted = 0;
        hit->param_type = param_type;
        hit->lift_entry = NULL;
        hit->lift_src = NULL;
      }
      plan->count++;
    }
    /* 递归下钻：内层调用的实参与外层地位相当（#403 裁决），在 plan
       期（克隆前原位树）直接下探；深度上限 N5_LC_NEST_MAX 防御。 */
    node_t *arg = call_node_get_arg(call, idx);
    if (arg && node_get_kind(arg) == CLUX_NODE_EXPR_CALL &&
        depth < N5_LC_NEST_MAX) {
      sub_path[depth] = idx;
      if (!n5_lc_args_scan_call(
              env, arg, plan, sub_path, depth + 1, count_only)) {
        return 0;
      }
    }
  }
  return 1;
}

/* 退化规划（调用根泛化，#404）：EXPR_CALL → 命中实参集合（含嵌套
   调用递归，#403 外部铺平；count 0 = 不退化，分配失败按不退化保守
   直通）。var/ret 槽复用同一主体（#404）。 */
static void
n5_lc_args_plan_call(n5_env_t *env, node_t *call, n5_lc_args_plan_t *plan) {
  plan->hits = NULL;
  plan->count = 0;
  if (!call || node_get_kind(call) != CLUX_NODE_EXPR_CALL) {
    return;
  }
  if (!n5_lc_args_scan_call(env, call, plan, NULL, 0, 1)) {
    plan->count = 0; /* 计数轮失败：保守不退化 */
    return;
  }
  if (plan->count == 0) {
    return;
  }
  plan->hits =
      allocator_alloc(env->channel, plan->count * sizeof(n5_lc_arg_hit_t));
  if (!plan->hits) {
    plan->count = 0;
    return;
  }
  size_t total = plan->count;
  plan->count = 0;
  if (!n5_lc_args_scan_call(env, call, plan, NULL, 0, 0) ||
      plan->count != total) {
    n5_lc_args_plan_free(env, plan); /* 判定与填充应一致，防御 */
  }
}

/* 退化规划（args 槽包装，#404 拆分）：STMT_EXPR(EXPR_CALL) → 调用根
   规划。 */
static void
n5_lc_args_plan(n5_env_t *env, node_t *stmt, n5_lc_args_plan_t *plan) {
  if (!stmt || node_get_kind(stmt) != CLUX_NODE_STMT_EXPR) {
    plan->hits = NULL;
    plan->count = 0;
    return;
  }
  n5_lc_args_plan_call(env, stmt_expr_node_get_expr(stmt), plan);
}

/* 构造源命中（#402 form 3/4）完整发射（pre Case I / post 原位共用）：
   form 3 → var $t1: T = undefined + T::__init__($t1.&, <构造元素移入>) +
   实参换 $t1（显式类型化到位构造，仅 __init__ 一次）；
   form 4 → var $t1: T = <构造移入>（临时物化）+ var $t2: T = undefined
   （目标位）+ T::__init_copy__($t2.&, $t1[.&]) + 实参换 $t2——匿名源
   三连（#413 §5.16.5-6：物化 → 复制 → 临时 unwind 析构）。
   $t 系 binds + disposable unwind 活到块尾（与 form 1/2 同款）。
   失败返回 0（已入栈 ref 留由调用方 goto done 统一截断释放）。 */
static int n5_lc_args_emit_construct_hit(n5_env_t *env,
                                         node_t *out,
                                         node_t *call,
                                         n5_lc_arg_hit_t *hit) {
  node_t *arg = call_node_get_arg(call, hit->arg_idx);
  if (!arg || node_get_kind(arg) != CLUX_NODE_EXPR_CONSTRUCT) {
    return 0; /* post 原位：克隆实参须仍是构造（消费/提升态已分流） */
  }
  const location_t *loc = node_get_location(call);
  if (hit->form == 4) {
    /* 中转变量挂构造源，不占 $tmp$init$ 目标位名字域（#402 命名
       定夺：verify 邻接契约只覆盖目标位 var）。 */
    char t1[32];
    int w1 = snprintf(t1, sizeof(t1), "$src$init$%zu", env->init_counter);
    if (w1 <= 0 || (size_t)w1 >= sizeof(t1)) {
      return 0;
    }
    env->init_counter++;
    char t2[32];
    int w2 = snprintf(t2, sizeof(t2), "$tmp$init$%zu", env->init_counter);
    if (w2 <= 0 || (size_t)w2 >= sizeof(t2)) {
      return 0;
    }
    env->init_counter++;
    /* var $t1: U = <构造移入>（中转） */
    if (!n5_lc_emit_var(env, out, t1, hit->param_type, arg, loc)) {
      return 0;
    }
    /* var $t2: T = undefined;（形参目标位） */
    if (!n5_lc_emit_var(env, out, t2, hit->type, NULL, loc)) {
      return 0;
    }
    node_t *t1_ref = n5_ident(env, t1, loc);
    node_t *init_stmt =
        t1_ref ? n5_lc_hook_call_stmt(env, hit->hook, t2, loc, t1_ref, NULL)
               : NULL;
    if (!init_stmt) {
      return 0;
    }
    node_add_child(out, init_stmt);
    node_t *tmp_ref = n5_ident(env, t2, loc);
    if (!tmp_ref) {
      return 0;
    }
    node_set_child(call, CLUX_EXPR_CALL_FIRST_ARG + hit->arg_idx, tmp_ref);
    return n5_lc_bind_unwind(env, t1, hit->param_type, loc) &&
           n5_lc_bind_unwind(env, t2, hit->type, loc);
  }
  char t1[32];
  int w1 = snprintf(t1, sizeof(t1), "$tmp$init$%zu", env->init_counter);
  if (w1 <= 0 || (size_t)w1 >= sizeof(t1)) {
    return 0;
  }
  env->init_counter++;
  /* form 3：var $t1: T = undefined; + T::__init__($t1.&, <构造元素>) */
  if (!n5_lc_emit_var(env, out, t1, hit->type, NULL, loc)) {
    return 0;
  }
  node_t *init_stmt = n5_lc_hook_call_stmt(env, hit->hook, t1, loc, NULL, arg);
  if (!init_stmt) {
    return 0;
  }
  node_add_child(out, init_stmt);
  node_t *tmp_ref = n5_ident(env, t1, loc);
  if (!tmp_ref) {
    return 0;
  }
  node_set_child(call, CLUX_EXPR_CALL_FIRST_ARG + hit->arg_idx, tmp_ref);
  return n5_lc_bind_unwind(env, t1, hit->type, loc);
}

/* 嵌套命中定位（#403 发射期）：plan 在克隆前的原始语句上运行，发射须
   在克隆树上重放外→内实参下标路径 path[0..depth)。每跳实参为原位
   EXPR_CALL 直下；为名字叶则经 lift 条目（value 为调用克隆体）间接
   抵达并置 *via_lift = 1。找不到返回 NULL（防御失败）。 */
static node_t *n5_lc_args_locate_call(n5_env_t *env,
                                      node_t *call,
                                      n5_lc_arg_hit_t *hit,
                                      size_t lift_base,
                                      int *via_lift) {
  node_t *cur = call;
  for (size_t d = 0; d < hit->depth; d++) {
    node_t *arg = call_node_get_arg(cur, hit->path[d]);
    if (arg && node_get_kind(arg) == CLUX_NODE_EXPR_CALL) {
      cur = arg;
      continue;
    }
    if (!arg || !n5_is_name_form(arg)) {
      return NULL;
    }
    node_t *found = NULL;
    char *text = n5_leaf_text(env, arg);
    if (text) {
      for (size_t l = vec_get_size(env->lift_temps); l > lift_base; l--) {
        n5_lift_temp_t *entry =
            (n5_lift_temp_t *)vec_get(env->lift_temps, l - 1);
        if (entry && strcmp(entry->name, text) == 0 && entry->value &&
            node_get_kind(entry->value) == CLUX_NODE_EXPR_CALL) {
          found = entry->value;
          break;
        }
      }
      allocator_free(env->channel, (void **)&text);
    }
    if (!found) {
      return NULL; /* $ 合成名必能反查——防御失败 */
    }
    cur = found;
    if (via_lift) {
      *via_lift = 1;
    }
  }
  return cur;
}

/* 调用克隆体定位（args 槽，#404 自 emit_pre 拆出）：常规在 STMT_EXPR
   的 EXPR 槽原位；调用根 disposable 被捕获时 EXPR 槽是 $tmp$N 替身叶，
   克隆体在 lift_temps 新段（此时 vars 尚未发射移交，value 仍在条目）。
   返回 NULL = 未定位（防御失败）。var/ret 槽不经此（skip_top=1 调用根
   恒在 VALUE 槽原位，由调用方直接取）。 */
static node_t *n5_lc_args_locate_stmt_expr(n5_env_t *env,
                                           node_t *clone,
                                           size_t lift_base,
                                           int *lifted_call) {
  node_t *expr = stmt_expr_node_get_expr(clone);
  *lifted_call = 0;
  if (expr && node_get_kind(expr) == CLUX_NODE_EXPR_CALL) {
    return expr;
  }
  if (!expr || !n5_is_name_form(expr)) {
    return NULL;
  }
  char *text = n5_leaf_text(env, expr);
  node_t *call = NULL;
  if (text) {
    for (size_t idx = vec_get_size(env->lift_temps); idx > lift_base; idx--) {
      n5_lift_temp_t *entry =
          (n5_lift_temp_t *)vec_get(env->lift_temps, idx - 1);
      if (entry && strcmp(entry->name, text) == 0 && entry->value &&
          node_get_kind(entry->value) == CLUX_NODE_EXPR_CALL) {
        call = entry->value;
        *lifted_call = 1;
        break;
      }
    }
    allocator_free(env->channel, (void **)&text);
  }
  return call;
}

/* 退化发射（前段，#402 拆两段——lift vars 移交之前）：form 1/2 命中
   原样逐条发射（$tmp var + 钩子调用 + 实参替换——调用克隆体在 lift
   条目时替换须先于 value 移交）；构造源命中分流——调用克隆体在 lift
   条目（Case I）时 $tmp 声明必须先于提升 var，完整发射前置到此；
   实参构造被提升为 $tmpM 叶（Case II）时消费提升条目（value ←
   undefined 目标位 var）、构造克隆体 stash 给后段发 init；原位构造
   留给后段（元素可引用提升叶）。调用克隆体由调用方定位传入（args
   槽可经 lift 条目，var/ret 槽在 VALUE 槽原位，#404）。失败返回 0。 */
static int n5_lc_args_emit_pre(n5_env_t *env,
                               node_t *out,
                               node_t *stmt_clone,
                               node_t *call,
                               int root_lifted,
                               n5_lc_args_plan_t *plan,
                               size_t lift_base) {
  if (!call || call_node_get_arg_count(call) <= 0) {
    return 0;
  }
  int lifted_call = root_lifted;
  const location_t *loc = node_get_location(stmt_clone);
  for (size_t idx = 0; idx < plan->count; idx++) {
    n5_lc_arg_hit_t *hit = &plan->hits[idx];
    /* 嵌套命中（#403）：按路径在克隆树上重定位内层调用克隆体；任一跳
       经提升条目（或外层根被提升）时 $tmp 声明须先于提升 var——前段
       完整发射（emit_post 按 emitted 跳过）。 */
    node_t *hcall = call;
    int via_lift = lifted_call;
    if (hit->depth > 0) {
      hcall = n5_lc_args_locate_call(env, call, hit, lift_base, &via_lift);
      if (!hcall) {
        return 0;
      }
    }
    if (hit->form >= 3) {
      /* 构造源（#402/#403）：Case I（含嵌套经提升）完整发射前置（$tmp
         先于提升 var 声明，实参替换在移交前完成）；Case II 消费提升
         条目；原位留后段。 */
      node_t *arg = call_node_get_arg(hcall, hit->arg_idx);
      if (arg && node_get_kind(arg) == CLUX_NODE_EXPR_CONSTRUCT) {
        if (!via_lift) {
          continue; /* 原位构造：后段发射（元素可引用提升叶） */
        }
        if (!n5_lc_args_emit_construct_hit(env, out, hcall, hit)) {
          return 0;
        }
        hit->emitted = 1;
        continue;
      }
      if (!arg || !n5_is_name_form(arg) || hit->form != 3) {
        return 0; /* form 4 匿名构造不可提升——防御失败 */
      }
      char *text = n5_leaf_text(env, arg);
      n5_lift_temp_t *entry = NULL;
      if (text) {
        for (size_t l = vec_get_size(env->lift_temps); l > lift_base; l--) {
          n5_lift_temp_t *cand =
              (n5_lift_temp_t *)vec_get(env->lift_temps, l - 1);
          if (cand && strcmp(cand->name, text) == 0 && cand->value &&
              node_get_kind(cand->value) == CLUX_NODE_EXPR_CONSTRUCT) {
            entry = cand;
            break;
          }
        }
        allocator_free(env->channel, (void **)&text);
      }
      if (!entry) {
        return 0; /* $ 合成名必能反查——防御失败 */
      }
      /* 消费：提升 var 变 undefined 目标位，构造克隆体 stash 后段。 */
      node_t *undef = create_literal_undefined_node(env->facade);
      if (!undef || !n5_set_text_loc(env, undef, "undefined", loc)) {
        return 0;
      }
      hit->lift_entry = entry;
      hit->lift_src = entry->value;
      entry->value = undef;
      continue;
    }
    char buf[32];
    int written =
        snprintf(buf, sizeof(buf), "$tmp$init$%zu", env->init_counter);
    if (written <= 0 || (size_t)written >= sizeof(buf)) {
      return 0;
    }
    env->init_counter++;
    /* var $tmp$init$N: T = undefined;（形参目标位） */
    node_t *var = create_stmt_var_node(env->facade);
    node_t *kw = var ? n5_symbol(env, "var", loc) : NULL;
    node_t *name = kw ? n5_ident(env, buf, loc) : NULL;
    node_t *type_node = name ? n5_render_type(env, hit->type, loc) : NULL;
    node_t *undef =
        type_node ? create_literal_undefined_node(env->facade) : NULL;
    if (!var || !kw || !name || !type_node || !undef ||
        !n5_set_text_loc(env, undef, "undefined", loc)) {
      return 0;
    }
    n5_synth_loc(var, loc);
    stmt_var_node_set_keyword(var, kw);
    stmt_var_node_set_name(var, name);
    stmt_var_node_set_type(var, type_node);
    stmt_var_node_set_value(var, undef);
    stmt_var_node_set_export(var, NULL);
    stmt_var_node_set_comptime(var, NULL);
    node_add_child(out, var);
    /* T::<生命周期钩子>($tmp.&, <原实参>[.&])（原实参自克隆树移入）：
       __init_copy__ 时 src 按 .& 包裹；单参 __init__（隐式构造）直传。 */
    node_t *callee = n5_ident(env, hit->hook->id_name, loc);
    node_t *self_base = callee ? n5_ident(env, buf, loc) : NULL;
    node_t *self_arg = self_base ? n5_wrap_postfix(env, self_base, ".&") : NULL;
    node_t *src = self_arg ? call_node_get_arg(hcall, hit->arg_idx) : NULL;
    node_t *src_arg =
        src ? (hit->hook->src_ptr ? n5_wrap_postfix(env, src, ".&") : src)
            : NULL;
    node_t *hook_call = src_arg ? create_call_node(env->facade) : NULL;
    if (!hook_call) {
      return 0;
    }
    n5_synth_loc(hook_call, loc);
    call_node_set_callee(hook_call, callee);
    call_node_add_arg(hook_call, self_arg);
    call_node_add_arg(hook_call, src_arg);
    node_t *wrap = create_stmt_expr_node(env->facade);
    if (!wrap) {
      return 0;
    }
    n5_synth_loc(wrap, loc);
    stmt_expr_node_set_expr(wrap, hook_call);
    node_add_child(out, wrap);
    /* 调用实参替换为 $tmp 名字叶（原实参已移入钩子调用；嵌套命中在内
       层调用克隆体上替换，#403） */
    node_t *tmp_ref = n5_ident(env, buf, loc);
    if (!tmp_ref) {
      return 0;
    }
    node_set_child(hcall, CLUX_EXPR_CALL_FIRST_ARG + hit->arg_idx, tmp_ref);
    /* $tmp 活到块尾：binds 登记 + disposable 时 unwind ref 入栈（登记
       序在源 var 之后 → 逆序先析构）。 */
    if (!n5_bind_push(env, buf, hit->type)) {
      return 0;
    }
    if (n5_type_needs_dispose(env, hit->type)) {
      n5_ref_t *ref = allocator_alloc(env->channel, sizeof(n5_ref_t));
      char *ref_name =
          ref ? allocator_alloc(env->channel, (size_t)written + 1) : NULL;
      if (!ref || !ref_name) {
        allocator_free(env->channel, (void **)&ref_name);
        allocator_free(env->channel, (void **)&ref);
        return 0;
      }
      memcpy(ref_name, buf, (size_t)written + 1);
      ref->is_defer = 0;
      ref->type = hit->type;
      ref->loc = loc;
      ref->name = ref_name;
      ref->callee = n5_dispose_register(env, hit->type, loc);
      if (!ref->callee || !vec_push(env->stack, ref)) {
        allocator_free(env->channel, (void **)&ref->name);
        allocator_free(env->channel, (void **)&ref);
        return 0;
      }
    }
  }
  return 1;
}

/* 退化发射（后段，#402/#403——lift vars 之后、调用语句之前）：Case II
   消费的命中发 init 调用（引用提升 var $tmpM，析构归 lift 通道——无
   binds/unwind/替换，实参已是 $tmpM）；原位构造命中完整发射（元素引
   用的提升叶已由 lift vars 声明）。form 1/2 与前段完整发射（Case I 含
   嵌套经提升，#403 emitted 标记）的命中均已在前段完成，跳过。失败返
   回 0。 */
static int n5_lc_args_emit_post(n5_env_t *env,
                                node_t *out,
                                n5_lc_args_plan_t *plan,
                                node_t *call,
                                size_t lift_base) {
  if (!call) {
    return 1;
  }
  for (size_t idx = 0; idx < plan->count; idx++) {
    n5_lc_arg_hit_t *hit = &plan->hits[idx];
    if (hit->form < 3 || hit->emitted) {
      continue; /* form 1/2 与前段完整发射的命中已在前段完成 */
    }
    if (hit->lift_entry) {
      node_t *init_stmt = n5_lc_hook_call_stmt(env,
                                               hit->hook,
                                               hit->lift_entry->name,
                                               hit->lift_entry->loc,
                                               NULL,
                                               hit->lift_src);
      if (!init_stmt) {
        return 0;
      }
      node_add_child(out, init_stmt);
      continue;
    }
    /* 原位构造（含嵌套，#403）：按路径重定位内层调用克隆体后完整发射。 */
    node_t *hcall =
        hit->depth ? n5_lc_args_locate_call(env, call, hit, lift_base, NULL)
                   : call;
    if (!hcall || !n5_lc_args_emit_construct_hit(env, out, hcall, hit)) {
      return 0;
    }
  }
  return 1;
}

/* ---- 生命周期退化（§3.15.5：return 槽 = 调用方隐藏目标位构造） ----
   白皮书：实参传递与返回值同构——return x;（x: T 同型、T 有指针
   self 的 __init_copy__）退化为：
     var $tmp$init$N: T = undefined;
     T::__init_copy__($tmp$init$N.&, x[.&]);
     <unwind 原样展开>;
     return $tmp$init$N;
   $tmp 不 binds_push、不登记 unwind（所有权随 return 流出，与 $ret
   物化同语义）；退化即物化（钩子调用在 unwind 前完成拷贝），$ret
   物化分支跳过。单遍封口：退化后 VALUE 槽是 '$' 前缀合成名（plan
   豁免），复跑天然幂等。 */

typedef struct {
  clux_type_t *type; /* 返回类型（引擎类型借用） */
  n5_hook_t *hook; /* 命中钩子：__init_copy__（同型）/ __init__（隐式/
                        构造源） */
  int form;        /* 0 = 名字源（COPY/INIT_SINGLE）；3/4 = 构造源
                        （#402，n5_lc_construct_form） */
  clux_type_t *param_type; /* form 4：三连目标类型（plan->type 同源） */
} n5_lc_ret_plan_t;

/* 退化规划（纯查询）：STMT_RETURN 值为用户名字叶或构造表达式 + 当前
   函数 RETURN 槽类型为 struct T。命中形态与实参槽同款（§3.15.5）：
   名字源同型 → T 的 __init_copy__；异型 → 单参 __init__ 隐式构造；
   构造源（#402 form 3/4）→ 到位 unpack / $tmp:U 中转。cur_ret_expr 由
   n5_clone 函数边界配对维护。 */
static void
n5_lc_ret_plan(n5_env_t *env, node_t *stmt, n5_lc_ret_plan_t *plan) {
  plan->type = NULL;
  plan->hook = NULL;
  plan->form = 0;
  plan->param_type = NULL;
  if (!stmt || node_get_kind(stmt) != CLUX_NODE_STMT_RETURN) {
    return;
  }
  node_t *value = stmt_return_node_get_value(stmt);
  if (!value) {
    return;
  }
  if (!n5_is_name_form(value)) {
    /* 构造源（#402 form 3/4，裁决二：三槽同退化）。 */
    clux_type_t *ctype =
        env->cur_ret_expr ? n5_type_eval(env, env->cur_ret_expr) : NULL;
    int form = n5_lc_construct_form(env, value, ctype);
    if (form == 0) {
      return;
    }
    const char *struct_name = clux_type_get_name(ctype);
    n5_hook_t *hook =
        struct_name ? n5_find_hook(env,
                                   struct_name,
                                   form == 4 ? "__init_copy__" : "__init__")
                    : NULL;
    if (!hook) {
      return;
    }
    if (form == 4) {
      /* 匿名构造源三连（#413 §5.16.5-6）：目标是返回类型自身。 */
      plan->param_type = ctype;
    }
    plan->type = ctype;
    plan->hook = hook;
    plan->form = form;
    return;
  }
  char *text = n5_leaf_text(env, value);
  int user_named = text && text[0] != '$';
  if (text) {
    allocator_free(env->channel, (void **)&text);
  }
  if (!user_named) {
    return; /* 合成名豁免（含退化产物复跑幂等） */
  }
  clux_type_t *type =
      env->cur_ret_expr ? n5_type_eval(env, env->cur_ret_expr) : NULL;
  if (!type || (clux_type_kind_unwrap(type) != CLUX_TYPE_STRUCT &&
                clux_type_kind_unwrap(type) != CLUX_TYPE_CLASS)) {
    return;
  }
  const char *struct_name = clux_type_get_name(type);
  clux_type_t *src = n5_expr_type(env, value);
  if (src == type) {
    n5_hook_t *hook =
        struct_name ? n5_find_hook(env, struct_name, "__init_copy__") : NULL;
    if (hook && hook->self_ptr) {
      plan->type = type;
      plan->hook = hook;
    }
    return;
  }
  n5_hook_t *init = n5_implicit_init_hook(env, struct_name, src);
  if (init) {
    plan->type = type;
    plan->hook = init;
  }
}

/* 退化发射：$tmp$init$N var + __init_copy__ 调用进 out（先于 unwind
   展开），return 克隆体 VALUE 自树移入钩子实参、VALUE 槽换 $tmp
   名字叶。失败返回 0。 */
static int n5_lc_ret_emit(n5_env_t *env,
                          node_t *out,
                          node_t *ret_clone,
                          const n5_lc_ret_plan_t *plan) {
  node_t *src = stmt_return_node_get_value(ret_clone);
  if (!src) {
    return 0;
  }
  const location_t *loc = node_get_location(ret_clone);
  if (plan->form >= 3) {
    /* 构造源（#402 form 3/4，裁决二：return 槽 = 调用方隐藏目标位）。
       form 3：构造元素自 VALUE 移入 __init__ 实参（到位 unpack，仅
       __init__ 一次）；form 4：匿名构造整体移入 $t1: T 临时物化，再
       $t2: T 目标位 + __init_copy__($t2.&, $t1[.&])（三连，#413
       §5.16.5-6）。
       产物均不 binds/unwind（所有权随 return 流出，同名字源形态）；
       form 4 的 $t1 例外——临时不再被引用，unwind 登记（ref 在
       return 展开的 unwind 发射前入栈，随退出点析构，白皮书 L605）。 */
    node_t *value_ref = NULL;
    if (plan->form == 4) {
      /* 中转变量挂构造源，不占 $tmp$init$ 目标位名字域（#402 命名
          定夺：verify 邻接契约只覆盖目标位 var）。 */
      char t1[32];
      int w1 = snprintf(t1, sizeof(t1), "$src$init$%zu", env->init_counter);
      if (w1 <= 0 || (size_t)w1 >= sizeof(t1)) {
        return 0;
      }
      env->init_counter++;
      char t2[32];
      int w2 = snprintf(t2, sizeof(t2), "$tmp$init$%zu", env->init_counter);
      if (w2 <= 0 || (size_t)w2 >= sizeof(t2)) {
        return 0;
      }
      env->init_counter++;
      /* var $t1: U = <构造移入>（中转，disposable 时 unwind 析构） */
      if (!n5_lc_emit_var(env, out, t1, plan->param_type, src, loc) ||
          !n5_lc_bind_unwind(env, t1, plan->param_type, loc)) {
        return 0;
      }
      /* var $t2: T = undefined;（返回值目标位，不登记） */
      if (!n5_lc_emit_var(env, out, t2, plan->type, NULL, loc)) {
        return 0;
      }
      node_t *t1_ref = n5_ident(env, t1, loc);
      node_t *init_stmt =
          t1_ref ? n5_lc_hook_call_stmt(env, plan->hook, t2, loc, t1_ref, NULL)
                 : NULL;
      if (!init_stmt) {
        return 0;
      }
      node_add_child(out, init_stmt);
      value_ref = n5_ident(env, t2, loc);
    } else {
      char t1[32];
      int w1 = snprintf(t1, sizeof(t1), "$tmp$init$%zu", env->init_counter);
      if (w1 <= 0 || (size_t)w1 >= sizeof(t1)) {
        return 0;
      }
      env->init_counter++;
      /* form 3：var $t1: T = undefined; + T::__init__($t1.&, <元素>) */
      if (!n5_lc_emit_var(env, out, t1, plan->type, NULL, loc)) {
        return 0;
      }
      node_t *init_stmt =
          n5_lc_hook_call_stmt(env, plan->hook, t1, loc, NULL, src);
      if (!init_stmt) {
        return 0;
      }
      node_add_child(out, init_stmt);
      value_ref = n5_ident(env, t1, loc);
    }
    /* return 槽换 $tmp 名字叶（原构造已移入 var/钩子调用） */
    if (!value_ref) {
      return 0;
    }
    node_set_child(ret_clone, CLUX_STMT_RETURN_VALUE, value_ref);
    return 1;
  }
  char buf[32];
  int written = snprintf(buf, sizeof(buf), "$tmp$init$%zu", env->init_counter);
  if (written <= 0 || (size_t)written >= sizeof(buf)) {
    return 0;
  }
  env->init_counter++;
  /* var $tmp$init$N: T = undefined;（返回值目标位） */
  node_t *var = create_stmt_var_node(env->facade);
  node_t *kw = var ? n5_symbol(env, "var", loc) : NULL;
  node_t *name = kw ? n5_ident(env, buf, loc) : NULL;
  node_t *type_node = name ? n5_render_type(env, plan->type, loc) : NULL;
  node_t *undef = type_node ? create_literal_undefined_node(env->facade) : NULL;
  if (!var || !kw || !name || !type_node || !undef ||
      !n5_set_text_loc(env, undef, "undefined", loc)) {
    return 0;
  }
  n5_synth_loc(var, loc);
  stmt_var_node_set_keyword(var, kw);
  stmt_var_node_set_name(var, name);
  stmt_var_node_set_type(var, type_node);
  stmt_var_node_set_value(var, undef);
  stmt_var_node_set_export(var, NULL);
  stmt_var_node_set_comptime(var, NULL);
  node_add_child(out, var);
  /* T::__init_copy__($tmp.&, <源值>[.&])（源值自 return 克隆树移入） */
  node_t *callee = n5_ident(env, plan->hook->id_name, loc);
  node_t *self_base = callee ? n5_ident(env, buf, loc) : NULL;
  node_t *self_arg = self_base ? n5_wrap_postfix(env, self_base, ".&") : NULL;
  node_t *src_arg =
      self_arg ? (plan->hook->src_ptr ? n5_wrap_postfix(env, src, ".&") : src)
               : NULL;
  node_t *hook_call = src_arg ? create_call_node(env->facade) : NULL;
  if (!hook_call) {
    return 0;
  }
  n5_synth_loc(hook_call, loc);
  call_node_set_callee(hook_call, callee);
  call_node_add_arg(hook_call, self_arg);
  call_node_add_arg(hook_call, src_arg);
  node_t *wrap = create_stmt_expr_node(env->facade);
  if (!wrap) {
    return 0;
  }
  n5_synth_loc(wrap, loc);
  stmt_expr_node_set_expr(wrap, hook_call);
  node_add_child(out, wrap);
  /* return 槽换 $tmp 名字叶（原值已移入钩子调用） */
  node_t *tmp_ref = n5_ident(env, buf, loc);
  if (!tmp_ref) {
    return 0;
  }
  node_set_child(ret_clone, CLUX_STMT_RETURN_VALUE, tmp_ref);
  return 1;
}

/* ---- 生命周期退化（§3.15.5：字段构造槽 = 字段目标位构造） ----
   var o: Outer = .Outer{ .f = x }（Outer 整体不退化、字段 f: U、
   U 有指针 self 的 __init_copy__、x 用户名字叶类型 == U）退化为：
     var $tmp$init$N: U = undefined;
     U::__init_copy__($tmp$init$N.&, x[.&]);
     var o: Outer = .Outer{ .f = $tmp$init$N };
   仅 var VALUE 槽位置构造（任意表达式位置的构造需 lift 机制，出批
   范围）；整体退化（N5_LC_INIT/COPY）命中时不再检查字段。$tmp 活
   到块尾（binds_push + disposable 时 unwind 登记）。单遍封口：退化
   后字段值是 '$' 前缀合成名（plan 豁免），复跑天然幂等。 */

typedef struct {
  size_t elem_idx;         /* CONSTRUCT 构造元素下标 */
  clux_type_t *type;       /* 字段类型（引擎类型借用） */
  n5_hook_t *hook;         /* 命中钩子：__init_copy__（form 1/4，匿名
                        构造源三连 #413）/ __init__（form 2/3） */
  int form;                /* 0 占位不用；1/2 = 名字源；3/4 = 构造源
                        （#402，n5_lc_construct_form） */
  clux_type_t *param_type; /* form 4：三连目标类型（hit->type 同源） */
  n5_lift_temp_t *lift_entry; /* Case II 消费标记（NULL = 未消费）：
                                 字段值构造被提升为 $tmpM 叶时指向条目 */
  node_t *lift_src; /* Case II：提升条目消费前的构造克隆体（init 实参） */
} n5_lc_field_hit_t;

typedef struct {
  n5_lc_field_hit_t *hits; /* channel（可 NULL=count 0） */
  size_t count;
} n5_lc_fields_plan_t;

static void n5_lc_fields_plan_free(n5_env_t *env, n5_lc_fields_plan_t *plan) {
  if (plan->hits) {
    allocator_free(env->channel, (void **)&plan->hits);
  }
  plan->hits = NULL;
  plan->count = 0;
}

/* 字段命中判定（纯查询）：构造元素为 CONSTRUCT_FIELD + 字段名经
   base 类型字段表查得类型 U（struct）+ 值为用户名字叶。返回命中形态
   （与实参槽同款，§3.15.5）：0 = 不命中；1 = 复制构造（U 有指针 self
   的 __init_copy__ + 值树上类型重放同型）；2 = 隐式构造（异型源与 U
   的单参 __init__ 形参判等）。 */
static int
n5_lc_field_hit_check(n5_env_t *env, clux_type_t *base, node_t *elem) {
  if (!elem || node_get_kind(elem) != CLUX_NODE_EXPR_CONSTRUCT_FIELD) {
    return 0;
  }
  node_t *value = construct_field_node_get_value(elem);
  if (!value) {
    return 0;
  }
  node_t *fname = construct_field_node_get_name(elem);
  char *fname_text = fname ? n5_leaf_text(env, fname) : NULL;
  clux_type_t *field_type = NULL;
  if (fname_text) {
    size_t count = clux_struct_field_count(base);
    for (size_t idx = 0; idx < count; idx++) {
      const clux_struct_field_t *field = clux_struct_get_field(base, idx);
      if (field && field->name && strcmp(field->name, fname_text) == 0) {
        field_type = field->type;
        break;
      }
    }
    allocator_free(env->channel, (void **)&fname_text);
  }
  if (!field_type || (clux_type_kind_unwrap(field_type) != CLUX_TYPE_STRUCT &&
                      clux_type_kind_unwrap(field_type) != CLUX_TYPE_CLASS)) {
    return 0;
  }
  if (!n5_is_name_form(value)) {
    /* 构造源（#402 form 3/4，裁决二：字段槽同退化）。 */
    return n5_lc_construct_form(env, value, field_type);
  }
  char *text = n5_leaf_text(env, value);
  int user_named = text && text[0] != '$';
  if (text) {
    allocator_free(env->channel, (void **)&text);
  }
  if (!user_named) {
    return 0; /* 合成名豁免（含退化产物复跑幂等） */
  }
  const char *struct_name = clux_type_get_name(field_type);
  clux_type_t *src = n5_expr_type(env, value);
  if (src == field_type) {
    n5_hook_t *hook =
        struct_name ? n5_find_hook(env, struct_name, "__init_copy__") : NULL;
    return hook && hook->self_ptr ? 1 : 0;
  }
  return n5_implicit_init_hook(env, struct_name, src) ? 2 : 0;
}

/* 退化规划：STMT_VAR VALUE 为带 TYPE 槽的同型构造（base == var
   类型）→ 逐构造元素命中集合（count 0 = 不退化；分配失败按不退化
   保守直通）。 */
static void
n5_lc_fields_plan(n5_env_t *env, node_t *stmt, n5_lc_fields_plan_t *plan) {
  plan->hits = NULL;
  plan->count = 0;
  node_t *value = stmt ? stmt_var_node_get_value(stmt) : NULL;
  if (!value || node_get_kind(value) != CLUX_NODE_EXPR_CONSTRUCT ||
      !node_get_child(value, CLUX_EXPR_CONSTRUCT_TYPE)) {
    return;
  }
  clux_type_t *var_type = n5_type_eval(env, stmt_var_node_get_type(stmt));
  clux_type_t *base =
      n5_type_eval(env, node_get_child(value, CLUX_EXPR_CONSTRUCT_TYPE));
  if (!var_type || base != var_type ||
      (clux_type_kind_unwrap(base) != CLUX_TYPE_STRUCT &&
       clux_type_kind_unwrap(base) != CLUX_TYPE_CLASS)) {
    return;
  }
  size_t elem_count = construct_node_get_elem_count(value);
  size_t hits = 0;
  for (size_t idx = 0; idx < elem_count; idx++) {
    if (n5_lc_field_hit_check(env, base, construct_node_get_elem(value, idx))) {
      hits++;
    }
  }
  if (hits == 0) {
    return;
  }
  plan->hits = allocator_alloc(env->channel, hits * sizeof(n5_lc_field_hit_t));
  if (!plan->hits) {
    return;
  }
  for (size_t idx = 0; idx < elem_count; idx++) {
    node_t *elem = construct_node_get_elem(value, idx);
    int form = n5_lc_field_hit_check(env, base, elem);
    if (form == 0) {
      continue;
    }
    /* 命中条目的 type/hook 复查填充（判定纯查询，两轮一致）。 */
    node_t *fname = construct_field_node_get_name(elem);
    char *fname_text = fname ? n5_leaf_text(env, fname) : NULL;
    plan->hits[plan->count].elem_idx = idx;
    plan->hits[plan->count].type = NULL;
    plan->hits[plan->count].hook = NULL;
    plan->hits[plan->count].form = form;
    plan->hits[plan->count].param_type = NULL;
    plan->hits[plan->count].lift_entry = NULL;
    plan->hits[plan->count].lift_src = NULL;
    if (fname_text) {
      size_t count = clux_struct_field_count(base);
      for (size_t f = 0; f < count; f++) {
        const clux_struct_field_t *field = clux_struct_get_field(base, f);
        if (field && field->name && strcmp(field->name, fname_text) == 0) {
          plan->hits[plan->count].type = field->type;
          break;
        }
      }
      allocator_free(env->channel, (void **)&fname_text);
    }
    plan->hits[plan->count].hook =
        plan->hits[plan->count].type
            ? n5_find_hook(env,
                           clux_type_get_name(plan->hits[plan->count].type),
                           (form == 1 || form == 4) ? "__init_copy__"
                                                    : "__init__")
            : NULL;
    if (!plan->hits[plan->count].type || !plan->hits[plan->count].hook) {
      n5_lc_fields_plan_free(env, plan); /* 判定与填充应一致，防御 */
      return;
    }
    if (form == 4) {
      /* 匿名构造源三连（#413 §5.16.5-6）：目标 = 字段类型自身。 */
      plan->hits[plan->count].param_type = plan->hits[plan->count].type;
    }
    plan->count++;
  }
}

/* 构造源消费预处理（#402 Case II，lift vars 移交前逐命中扫描）：字段
   值构造被提升为 $tmpM 叶（skip_top 只直通外层构造根，字段值构造仍
   可捕获）时，把提升条目 value 换成 undefined 字面量（提升 var 变
   目标位 var）、构造克隆体 stash 到 hit——fields_emit 在 lift vars
   之后发 init 调用（引用提升 var，析构归 lift 通道）。原位构造不在
   此处理。失败返回 0。 */
static int n5_lc_fields_consume(n5_env_t *env,
                                node_t *clone,
                                n5_lc_fields_plan_t *plan,
                                size_t lift_base) {
  if (vec_get_size(env->lift_temps) <= lift_base) {
    return 1; /* 无提升条目——无 Case II */
  }
  node_t *cval = stmt_var_node_get_value(clone);
  if (!cval || node_get_kind(cval) != CLUX_NODE_EXPR_CONSTRUCT) {
    return 0;
  }
  const location_t *loc = node_get_location(clone);
  for (size_t idx = 0; idx < plan->count; idx++) {
    n5_lc_field_hit_t *hit = &plan->hits[idx];
    if (hit->form < 3 || hit->lift_entry) {
      continue;
    }
    node_t *elem = construct_node_get_elem(cval, hit->elem_idx);
    node_t *value = elem ? construct_field_node_get_value(elem) : NULL;
    if (!value || !n5_is_name_form(value) || hit->form != 3) {
      continue; /* 原位构造留给 fields_emit；form 4 匿名不可提升 */
    }
    char *text = n5_leaf_text(env, value);
    n5_lift_temp_t *entry = NULL;
    if (text) {
      for (size_t l = vec_get_size(env->lift_temps); l > lift_base; l--) {
        n5_lift_temp_t *cand =
            (n5_lift_temp_t *)vec_get(env->lift_temps, l - 1);
        if (cand && strcmp(cand->name, text) == 0 && cand->value &&
            node_get_kind(cand->value) == CLUX_NODE_EXPR_CONSTRUCT) {
          entry = cand;
          break;
        }
      }
      allocator_free(env->channel, (void **)&text);
    }
    if (!entry) {
      continue; /* 反查失败（理论上不达）——留给 emit 防御 */
    }
    node_t *undef = create_literal_undefined_node(env->facade);
    if (!undef || !n5_set_text_loc(env, undef, "undefined", loc)) {
      return 0;
    }
    hit->lift_entry = entry;
    hit->lift_src = entry->value;
    entry->value = undef;
  }
  return 1;
}

/* 退化发射：逐命中字段——var 克隆体前插 $tmp$init$N var +
   __init_copy__ 调用（字段值自构造克隆树移入）、构造字段值替换为
   $tmp 名字叶；$tmp 析构 unwind 登记到块尾。失败返回 0（已入栈
   ref 留由调用方 goto done 统一截断释放）。 */
static int n5_lc_fields_emit(n5_env_t *env,
                             node_t *out,
                             node_t *clone,
                             n5_lc_fields_plan_t *plan) {
  node_t *cval = stmt_var_node_get_value(clone);
  if (!cval) {
    return 0;
  }
  const location_t *loc = node_get_location(clone);
  for (size_t idx = 0; idx < plan->count; idx++) {
    n5_lc_field_hit_t *hit = &plan->hits[idx];
    node_t *elem = construct_node_get_elem(cval, hit->elem_idx);
    node_t *src = elem ? construct_field_node_get_value(elem) : NULL;
    if (!src) {
      return 0;
    }
    if (hit->lift_entry) {
      /* Case II（#402）：init 调用引用提升 var（lift vars 已在 emit 前
          发射），析构归 lift 通道——无 binds/unwind/替换，字段值已是
          $tmpM 名字叶。 */
      node_t *init_stmt = n5_lc_hook_call_stmt(env,
                                               hit->hook,
                                               hit->lift_entry->name,
                                               hit->lift_entry->loc,
                                               NULL,
                                               hit->lift_src);
      if (!init_stmt) {
        return 0;
      }
      node_add_child(out, init_stmt);
      continue;
    }
    if (hit->form >= 3) {
      /* 原位构造源（#402 form 3/4，裁决二）：字段目标位到位构造（元素
          引用的提升叶已由 lift vars 声明）。 */
      if (node_get_kind(src) != CLUX_NODE_EXPR_CONSTRUCT) {
        return 0;
      }
      if (hit->form == 4) {
        /* 匿名构造源三连（#413 §5.16.5-6）：$t1 临时物化（构造移入，
           不占 $tmp$init$ 目标位名字域——#402 命名定夺）→ $t2 目标位
           __init_copy__ 复制 → $t1 unwind 临时析构 → 字段值换 $t2。 */
        char t1[32];
        int w1 = snprintf(t1, sizeof(t1), "$src$init$%zu", env->init_counter);
        if (w1 <= 0 || (size_t)w1 >= sizeof(t1)) {
          return 0;
        }
        env->init_counter++;
        char t2[32];
        int w2 = snprintf(t2, sizeof(t2), "$tmp$init$%zu", env->init_counter);
        if (w2 <= 0 || (size_t)w2 >= sizeof(t2)) {
          return 0;
        }
        env->init_counter++;
        if (!n5_lc_emit_var(env, out, t1, hit->param_type, src, loc) ||
            !n5_lc_bind_unwind(env, t1, hit->param_type, loc)) {
          return 0;
        }
        if (!n5_lc_emit_var(env, out, t2, hit->type, NULL, loc)) {
          return 0;
        }
        node_t *t1_ref = n5_ident(env, t1, loc);
        node_t *init_stmt =
            t1_ref ? n5_lc_hook_call_stmt(env, hit->hook, t2, loc, t1_ref, NULL)
                   : NULL;
        if (!init_stmt) {
          return 0;
        }
        node_add_child(out, init_stmt);
        node_t *t2_ref = n5_ident(env, t2, loc);
        if (!t2_ref) {
          return 0;
        }
        construct_field_node_set_value(elem, t2_ref);
        if (!n5_lc_bind_unwind(env, t2, hit->type, loc)) {
          return 0;
        }
        continue;
      }
      /* 具名同型构造源：到位 unpack（构造整体作为 __init__ 实参）。 */
      char t1[32];
      int w1 = snprintf(t1, sizeof(t1), "$tmp$init$%zu", env->init_counter);
      if (w1 <= 0 || (size_t)w1 >= sizeof(t1)) {
        return 0;
      }
      env->init_counter++;
      if (!n5_lc_emit_var(env, out, t1, hit->type, NULL, loc) ||
          !n5_lc_bind_unwind(env, t1, hit->type, loc)) {
        return 0;
      }
      node_t *init_stmt =
          n5_lc_hook_call_stmt(env, hit->hook, t1, loc, NULL, src);
      if (!init_stmt) {
        return 0;
      }
      node_add_child(out, init_stmt);
      node_t *t1_ref = n5_ident(env, t1, loc);
      if (!t1_ref) {
        return 0;
      }
      construct_field_node_set_value(elem, t1_ref);
      continue;
    }
    char buf[32];
    int written =
        snprintf(buf, sizeof(buf), "$tmp$init$%zu", env->init_counter);
    if (written <= 0 || (size_t)written >= sizeof(buf)) {
      return 0;
    }
    env->init_counter++;
    /* var $tmp$init$N: U = undefined;（字段目标位） */
    node_t *var = create_stmt_var_node(env->facade);
    node_t *kw = var ? n5_symbol(env, "var", loc) : NULL;
    node_t *name = kw ? n5_ident(env, buf, loc) : NULL;
    node_t *type_node = name ? n5_render_type(env, hit->type, loc) : NULL;
    node_t *undef =
        type_node ? create_literal_undefined_node(env->facade) : NULL;
    if (!var || !kw || !name || !type_node || !undef ||
        !n5_set_text_loc(env, undef, "undefined", loc)) {
      return 0;
    }
    n5_synth_loc(var, loc);
    stmt_var_node_set_keyword(var, kw);
    stmt_var_node_set_name(var, name);
    stmt_var_node_set_type(var, type_node);
    stmt_var_node_set_value(var, undef);
    stmt_var_node_set_export(var, NULL);
    stmt_var_node_set_comptime(var, NULL);
    node_add_child(out, var);
    /* U::__init_copy__($tmp.&, <字段值>[.&])（字段值自构造克隆树移入） */
    node_t *callee = n5_ident(env, hit->hook->id_name, loc);
    node_t *self_base = callee ? n5_ident(env, buf, loc) : NULL;
    node_t *self_arg = self_base ? n5_wrap_postfix(env, self_base, ".&") : NULL;
    node_t *src_arg =
        self_arg ? (hit->hook->src_ptr ? n5_wrap_postfix(env, src, ".&") : src)
                 : NULL;
    node_t *hook_call = src_arg ? create_call_node(env->facade) : NULL;
    if (!hook_call) {
      return 0;
    }
    n5_synth_loc(hook_call, loc);
    call_node_set_callee(hook_call, callee);
    call_node_add_arg(hook_call, self_arg);
    call_node_add_arg(hook_call, src_arg);
    node_t *wrap = create_stmt_expr_node(env->facade);
    if (!wrap) {
      return 0;
    }
    n5_synth_loc(wrap, loc);
    stmt_expr_node_set_expr(wrap, hook_call);
    node_add_child(out, wrap);
    /* 字段值替换为 $tmp 名字叶（原值已移入钩子调用） */
    node_t *tmp_ref = n5_ident(env, buf, loc);
    if (!tmp_ref) {
      return 0;
    }
    construct_field_node_set_value(elem, tmp_ref);
    /* $tmp 活到块尾：binds 登记 + disposable 时 unwind ref 入栈（登记
       序在源 var 之前 → 逆序后析构）。 */
    if (!n5_bind_push(env, buf, hit->type)) {
      return 0;
    }
    if (n5_type_needs_dispose(env, hit->type)) {
      n5_ref_t *ref = allocator_alloc(env->channel, sizeof(n5_ref_t));
      char *ref_name =
          ref ? allocator_alloc(env->channel, (size_t)written + 1) : NULL;
      if (!ref || !ref_name) {
        allocator_free(env->channel, (void **)&ref_name);
        allocator_free(env->channel, (void **)&ref);
        return 0;
      }
      memcpy(ref_name, buf, (size_t)written + 1);
      ref->is_defer = 0;
      ref->type = hit->type;
      ref->loc = loc;
      ref->name = ref_name;
      ref->callee = n5_dispose_register(env, hit->type, loc);
      if (!ref->callee || !vec_push(env->stack, ref)) {
        allocator_free(env->channel, (void **)&ref->name);
        allocator_free(env->channel, (void **)&ref);
        return 0;
      }
    }
  }
  return 1;
}

/* ---- 块通道：defer/dipose 登记 / 调用摘除 / 退出点展开 / 块尾 ---- */

/* N1 已插 defer 退出点调用识别：STMT_EXPR(EXPR_CALL(callee=binary
   "."，left 叶 $defer$ 前缀，right 叶 "$callee"))——识别即整体摘除，
   展开点由 unwind 统一重发（与 dispose 交错 LIFO）。用户闭包调用
   left 非 $defer$ 前缀不受影响。 */
static int n5_is_defer_exit_call(node_t *stmt) {
  if (!stmt || node_get_kind(stmt) != CLUX_NODE_STMT_EXPR) {
    return 0;
  }
  node_t *call = stmt_expr_node_get_expr(stmt);
  if (!call || node_get_kind(call) != CLUX_NODE_EXPR_CALL) {
    return 0;
  }
  node_t *callee = call_node_get_callee(call);
  if (!callee || node_get_kind(callee) != CLUX_NODE_EXPR_BINARY) {
    return 0;
  }
  node_t *left = binary_node_get_left(callee);
  node_t *right = binary_node_get_right(callee);
  return n5_leaf_prefix(left, "$defer$") && right && n5_is_name_form(right) &&
         location_is(node_get_location(right), "$callee");
}

/* 鸭子判等（engine safe_cast 谓词的 N5 同构，#444 批次1）：两侧
   unwrap 后均 STRUCT、字段数相等、声明序逐字段名与类型 equal。互赋
   改写的跨型放行门槛——非平凡只要求具体字段严格相等，宿主类型名
   可不同。 */
static int n5_types_duck_equal(clux_type_t *dst, clux_type_t *src) {
  clux_type_t *d = clux_type_unwrap(dst);
  clux_type_t *s = clux_type_unwrap(src);
  if (clux_type_kind_unwrap(d) != CLUX_TYPE_STRUCT ||
      clux_type_kind_unwrap(s) != CLUX_TYPE_STRUCT) {
    return 0;
  }
  size_t count = clux_struct_field_count(d);
  if (count != clux_struct_field_count(s)) {
    return 0;
  }
  for (size_t idx = 0; idx < count; idx++) {
    const clux_struct_field_t *df = clux_struct_get_field(d, idx);
    const clux_struct_field_t *sf = clux_struct_get_field(s, idx);
    if (!df || !sf || strcmp(df->name, sf->name) != 0 ||
        !clux_type_equal(df->type, sf->type)) {
      return 0;
    }
  }
  return 1;
}

/* 赋值槽改写（#438 裁决② + #444 批次1鸭子互赋）：STMT_EXPR(EXPR_ASSIGN)
   纯 '='、两侧均 name-form、左类型为 STRUCT 且按 assign 谓词非平凡 →
   整句改写为 $assign$T(left.&, right.&) 模块级合成函数调用（与
   $dispose$T 同构：class 字段经其 __assign__ 全局化钩子、非平凡
   嵌套 struct 递归 $assign$、平凡字段直赋）。右类型异名时经鸭子
   判等放行，改写为跨型 $assign$<dst>$<src>（合成体跳过宿主钩子纯
   按字段转交——#444 裁决：非平凡只在具体字段上要求严格相等）。
   原赋值的 DFA 置位语义由 phase_c 的 pc_out_call_guard 按 callee 签名
   类型驱动承接（US202612080001 批E-1：$assign$ 按名豁免特判已删除）。
   kind 换 EXPR_CALL 单遍封口（复跑不再命中）；不命中保守直通
   （返回 0）。返回 1 = 已改写，-1 = 分配失败。 */
static int n5_assign_rewrite(n5_env_t *env, node_t *out, node_t *stmt) {
  node_t *expr = stmt_expr_node_get_expr(stmt);
  if (!expr || node_get_kind(expr) != CLUX_NODE_EXPR_ASSIGN) {
    return 0;
  }
  node_t *symbol = assign_node_get_symbol(expr);
  if (!symbol || !location_is(node_get_location(symbol), "=")) {
    return 0; /* 复合赋值（+= 等隐含读取）不改写 */
  }
  node_t *left = assign_node_get_left(expr);
  node_t *right = assign_node_get_value(expr);
  if (!n5_is_name_form(left) || !n5_is_name_form(right)) {
    return 0;
  }
  clux_type_t *type = n5_expr_type(env, left);
  clux_type_t *src_type = n5_expr_type(env, right);
  if (!type || clux_type_kind_unwrap(type) != CLUX_TYPE_STRUCT ||
      !n5_type_needs_life(env, type, N5_LIFE_ASSIGN)) {
    return 0;
  }
  clux_type_t *cross_src = NULL;
  if (type != src_type) {
    /* 异名：右侧须 STRUCT 且鸭子判等（字段名/类型严格一致），否则
       保守直通交 exec 层 memcpy 鸭子通道既有行为。 */
    if (!src_type || clux_type_kind_unwrap(src_type) != CLUX_TYPE_STRUCT ||
        !n5_types_duck_equal(type, src_type)) {
      return 0;
    }
    cross_src = src_type;
  }
  const location_t *loc = node_get_location(stmt);
  char *left_text = n5_leaf_text(env, left);
  char *right_text = left_text ? n5_leaf_text(env, right) : NULL;
  const char *callee =
      right_text ? n5_life_register2(env, type, cross_src, loc, N5_LIFE_ASSIGN)
                 : NULL;
  node_t *callee_node = callee ? n5_ident(env, callee, loc) : NULL;
  node_t *left_base = callee_node ? n5_ident(env, left_text, loc) : NULL;
  node_t *left_arg = left_base ? n5_wrap_postfix(env, left_base, ".&") : NULL;
  node_t *right_base = left_arg ? n5_ident(env, right_text, loc) : NULL;
  node_t *right_arg =
      right_base ? n5_wrap_postfix(env, right_base, ".&") : NULL;
  node_t *call = right_arg ? create_call_node(env->facade) : NULL;
  node_t *wrap = call ? create_stmt_expr_node(env->facade) : NULL;
  if (left_text) {
    allocator_free(env->channel, (void **)&left_text);
  }
  if (right_text) {
    allocator_free(env->channel, (void **)&right_text);
  }
  if (!wrap) {
    return -1;
  }
  n5_synth_loc(call, loc);
  call_node_set_callee(call, callee_node);
  call_node_add_arg(call, left_arg);
  call_node_add_arg(call, right_arg);
  n5_synth_loc(wrap, loc);
  stmt_expr_node_set_expr(wrap, call);
  node_add_child(out, wrap);
  return 1;
}

/* 块通道（STMT_BLOCK / PROGRAM 共用）：base/binds_base = 入口水位。
   - 块是槽武装的唯一权威（clone.c 同构）：进入即解除继承的武装
     （臂块/闭包体等表达式上下文内嵌块不自外层继承捕获权——armed
     上下文里臂未走分支语句的临时若气泡到外层槽，会在分支条件求值
     前构造，破坏条件求值语义），逐子语句由槽驱动重臂，退出恢复；
   - defer 调用摘除：识别 N1 已插调用，语句整体跳过（unwind 重发）；
   - STMT_VAR：defer 条目（名字叶 $defer$ 前缀）→ push defer ref；
     否则 TYPE 槽求值入 binds，模块级外 disposable → push dispose
     ref + 合成函数登记；非 defer 非模块级 var 值槽武装克隆
     （skip_top 直通顶层单一临时根，嵌套临时提升到语句前、析构
     追加语句后）；
   - RETURN/BREAK/CONTINUE → 武装克隆（return skip_top 直通）→
     [vars] → $ret 物化（return 且捕获非空或值引用 unwind 区间
     绑定）→ [$tmp 析构] → unwind（return 到函数边界、break/
     continue 到循环边界）→ 退出点克隆入块；
   - 循环降维（零 flag）：cond/update（for 另含 init）含临时根的
     循环降为 for(;;) + 段内 gate；
   - 语句槽驱动（EXPR/IF/SWITCH/ASSERT/FOREACH）：armed 克隆，
     捕获非空时 vars 提升/析构包裹语句；
   - 块尾（模块级外）末段可达则逆序展开 base 以上登记项；
   - 截断两栈回水位并释放条目。
   成功返回 1；分配失败返回 0。top_level：模块级 var 不登记
   dispose、不武装 lift、无块尾 unwind（模块级 disposable var 由
   检查期拒绝）。 */
static int n5_process_stmt_children(n5_env_t *env,
                                    vec_t *src_children,
                                    node_t *out,
                                    int top_level) {
  size_t base = vec_get_size(env->stack);
  size_t binds_base = vec_get_size(env->binds);
  size_t count = vec_get_size(src_children);
  int ends_in_exit = 0;
  int saved_lift_active = env->lift_active;
  int result = 1;
  env->lift_active = 0;
  for (size_t idx = 0; idx < count; idx++) {
    node_t *child = (node_t *)vec_get(src_children, idx);
    if (!child) {
      node_add_child(out, NULL); /* NULL 槽保留下标（同 N1 协议） */
      continue;
    }
    if (n5_is_defer_exit_call(child)) {
      continue; /* 摘除：展开点统一重发 */
    }
    node_kind_t kind = node_get_kind(child);
    if (kind == CLUX_NODE_STMT_VAR) {
      node_t *name = stmt_var_node_get_name(child);
      int is_defer = n5_leaf_prefix(name, "$defer$");
      n5_ref_t *ref = NULL;
      if (is_defer) {
        /* defer 条目：N2 产物原位 var $defer$N: $closure$M。 */
        ref = allocator_alloc(env->channel, sizeof(n5_ref_t));
        if (ref) {
          ref->is_defer = 1;
          ref->type = NULL;
          ref->loc = node_get_location(child);
          ref->callee = NULL;
          ref->name = n5_leaf_text(env, name);
        }
        if (!ref || !ref->name) {
          if (ref) {
            allocator_free(env->channel, (void **)&ref);
          }
          result = 0;
          goto done;
        }
      } else if (!top_level) {
        /* disposable 局部 var：TYPE 槽树上求值（克隆链后类型锚点已
           失效，只能走 TYPE 槽 → engine scope）。 */
        char *text = n5_leaf_text(env, name);
        clux_type_t *type = n5_type_eval(env, stmt_var_node_get_type(child));
        int ok = text ? n5_bind_push(env, text, type) : 1;
        if (ok && text && type && n5_type_needs_dispose(env, type)) {
          ref = allocator_alloc(env->channel, sizeof(n5_ref_t));
          if (ref) {
            ref->is_defer = 0;
            ref->type = type;
            ref->loc = node_get_location(child);
            ref->name = allocator_alloc(env->channel, strlen(text) + 1);
            if (ref->name) {
              memcpy(ref->name, text, strlen(text) + 1);
            }
            ref->callee =
                ref->name ? n5_dispose_register(env, type, ref->loc) : NULL;
            if (!ref->name || !ref->callee) {
              allocator_free(env->channel, (void **)&ref->name);
              allocator_free(env->channel, (void **)&ref);
              ref = NULL;
            }
          }
          if (!ref) {
            ok = 0;
          }
        }
        if (text) {
          allocator_free(env->channel, (void **)&text);
        }
        if (!ok) {
          result = 0;
          goto done;
        }
      } else {
        /* 模块级 var：binds 登记（#dispose 模块级边缘），不登记
           dispose、不 unwind。 */
        char *text = n5_leaf_text(env, name);
        clux_type_t *type = n5_type_eval(env, stmt_var_node_get_type(child));
        int ok = text ? n5_bind_push(env, text, type) : 1;
        if (text) {
          allocator_free(env->channel, (void **)&text);
        }
        if (!ok) {
          result = 0;
          goto done;
        }
      }
      if (ref && !vec_push(env->stack, ref)) {
        allocator_free(env->channel, (void **)&ref->name);
        allocator_free(env->channel, (void **)&ref);
        result = 0;
        goto done;
      }
      /* 生命周期退化（非 defer 非模块级，§3.15.5 var 定义槽）：到
         位构造/复制构造两路径改写（VALUE → undefined + 钩子调用）；
         lifted 临时（构造字段内嵌套临时根）提升 var 前、析构追加
         钩子调用后（临时值已被钩子实参消费）。 */
      n5_lc_plan_t lc;
      if (!top_level && !is_defer) {
        n5_lc_plan(env, child, &lc);
      } else {
        lc.kind = N5_LC_NONE;
      }
      if (lc.kind != N5_LC_NONE) {
        size_t lift_base = vec_get_size(env->lift_temps);
        int saved_active = env->lift_active;
        int saved_skip = env->lift_skip_top;
        env->lift_active = 1;
        env->lift_skip_top = 1; /* VALUE 顶层直通：构造根不捕获 */
        node_t *clone = n5_clone(env, child);
        env->lift_active = saved_active;
        env->lift_skip_top = saved_skip;
        if (!clone) {
          result = 0; /* ref 已归栈，驱动器收尾统一兜底 */
          goto done;
        }
        /* #444 批次2：ANON_FIELDS 道的 class 构造临时须经 __init__ 到位
           物化（不走 VALUE 形态绕过钩子）。 */
        if (vec_get_size(env->lift_temps) > lift_base &&
            !(lc.kind == N5_LC_ANON_FIELDS
                  ? n5_lift_emit_vars_lc(env, out, lift_base)
                  : n5_lift_emit_vars(env, out, lift_base))) {
          result = 0;
          goto done;
        }
        vec_t *lc_posts = create_vec(env->channel);
        if (!lc_posts || !n5_lc_emit(env, out, clone, &lc, lc_posts)) {
          delete_vec(&lc_posts);
          result = 0;
          goto done;
        }
        if (lc.anon) {
          /* 整槽逐字段退化消费（#444 批次2）：收尾跳过空壳 nonamed$N
             合成。反查未命中（防御）不标记——仍退化但不跳合成。 */
          lc.anon->consumed = 1;
        }
        node_add_child(out, clone);
        for (size_t pidx = 0; pidx < vec_get_size(lc_posts); pidx++) {
          node_add_child(out, (node_t *)vec_get(lc_posts, pidx));
        }
        delete_vec(&lc_posts);
        if (vec_get_size(env->lift_temps) > lift_base) {
          if (!n5_lift_emit_disposes(env, out, lift_base)) {
            result = 0;
            goto done;
          }
          n5_lift_drain(env, lift_base);
        }
        continue;
      }
      /* 字段构造槽退化（§3.15.5）：整体退化未命中时，同型构造内可
         退化字段值 → $tmp$init$N 复制构造（var 语句前）+ 字段值替换
         为 $tmp 名字叶；$tmp 析构经 unwind 登记活到块尾。规划零命中
         （含分配失败）保守直通下落。 */
      n5_lc_fields_plan_t fplan;
      if (lc.kind == N5_LC_NONE && !top_level && !is_defer) {
        n5_lc_fields_plan(env, child, &fplan);
      } else {
        fplan.hits = NULL;
        fplan.count = 0;
      }
      if (fplan.count > 0) {
        size_t lift_base = vec_get_size(env->lift_temps);
        int saved_active = env->lift_active;
        int saved_skip = env->lift_skip_top;
        env->lift_active = 1;
        env->lift_skip_top = 1; /* VALUE 顶层直通：构造根不捕获 */
        node_t *clone = n5_clone(env, child);
        env->lift_active = saved_active;
        env->lift_skip_top = saved_skip;
        int ok = clone != NULL;
        /* 构造源消费预处理（#402 Case II）：须在 lift vars 移交前把
           提升条目 value 换成目标位 var。 */
        if (ok && !n5_lc_fields_consume(env, clone, &fplan, lift_base)) {
          ok = 0;
        }
        if (ok && vec_get_size(env->lift_temps) > lift_base &&
            !n5_lift_emit_vars(env, out, lift_base)) {
          ok = 0;
        }
        if (ok && !n5_lc_fields_emit(env, out, clone, &fplan)) {
          ok = 0;
        }
        if (ok) {
          node_add_child(out, clone);
        }
        if (ok && vec_get_size(env->lift_temps) > lift_base) {
          if (!n5_lift_emit_disposes(env, out, lift_base)) {
            ok = 0;
          }
          n5_lift_drain(env, lift_base);
        }
        n5_lc_fields_plan_free(env, &fplan);
        if (!ok) {
          result = 0; /* $tmp ref 已归栈，goto done 统一截断释放 */
          goto done;
        }
        continue;
      }
      n5_lc_fields_plan_free(env, &fplan);
      /* var 初值槽嵌套调用退化（#404，#403 协议扩展）：VALUE 根是
         CALL 时不套钩子——目标位由调用返回值直接填充（NRVO），只退化
         实参深处的命中源（form 1/2 名字源 + form 3/4 构造源 + 嵌套
         递归）。产物序：pre（$tmp 声明先于提升 var，Case II 消费在
         移交前）→ lift vars → post → var 语句本体 → lift disposes。 */
      if (!top_level && !is_defer) {
        node_t *init_call = stmt_var_node_get_value(child);
        if (init_call && node_get_kind(init_call) == CLUX_NODE_EXPR_CALL) {
          n5_lc_args_plan_t aplan;
          n5_lc_args_plan_call(env, init_call, &aplan);
          if (aplan.count > 0) {
            size_t lift_base = vec_get_size(env->lift_temps);
            int saved_active = env->lift_active;
            int saved_skip = env->lift_skip_top;
            env->lift_active = 1;
            env->lift_skip_top = 1; /* VALUE 顶层调用根直通不提升 */
            node_t *clone = n5_clone(env, child);
            env->lift_active = saved_active;
            env->lift_skip_top = saved_skip;
            int ok = clone != NULL;
            node_t *call_clone = NULL;
            if (ok) {
              call_clone = stmt_var_node_get_value(clone);
              if (!call_clone ||
                  node_get_kind(call_clone) != CLUX_NODE_EXPR_CALL) {
                ok = 0; /* skip_top=1 保证根原位——防御失败 */
              }
            }
            if (ok && !n5_lc_args_emit_pre(
                          env, out, clone, call_clone, 0, &aplan, lift_base)) {
              ok = 0;
            }
            if (ok && vec_get_size(env->lift_temps) > lift_base &&
                !n5_lift_emit_vars(env, out, lift_base)) {
              ok = 0;
            }
            if (ok && !n5_lc_args_emit_post(
                          env, out, &aplan, call_clone, lift_base)) {
              ok = 0;
            }
            if (ok) {
              node_add_child(out, clone);
            }
            if (ok && vec_get_size(env->lift_temps) > lift_base) {
              if (!n5_lift_emit_disposes(env, out, lift_base)) {
                ok = 0;
              }
              n5_lift_drain(env, lift_base);
            }
            n5_lc_args_plan_free(env, &aplan);
            if (!ok) {
              result = 0; /* $tmp ref 已归栈，goto done 统一截断释放 */
              goto done;
            }
            continue;
          }
          n5_lc_args_plan_free(env, &aplan);
        }
      }
      /* 值槽武装克隆（非 defer 非模块级）：skip_top 直通顶层单一
         临时根（var 直接 bind 免二次拷贝）；嵌套临时 $tmp 提升
         到本语句前、析构追加到本语句后。 */
      if (!top_level && !is_defer) {
        size_t lift_base = vec_get_size(env->lift_temps);
        int saved_active = env->lift_active;
        int saved_skip = env->lift_skip_top;
        env->lift_active = 1;
        env->lift_skip_top = 1;
        node_t *clone = n5_clone(env, child);
        env->lift_active = saved_active;
        env->lift_skip_top = saved_skip;
        if (!clone) {
          result = 0; /* ref 已归栈，驱动器收尾 n5_lift_drain 兜底 */
          goto done;
        }
        if (vec_get_size(env->lift_temps) > lift_base) {
          if (!n5_lift_emit_vars(env, out, lift_base)) {
            result = 0;
            goto done;
          }
          node_add_child(out, clone);
          if (!n5_lift_emit_disposes(env, out, lift_base)) {
            result = 0;
            goto done;
          }
          n5_lift_drain(env, lift_base);
        } else {
          node_add_child(out, clone);
        }
        continue;
      }
      node_t *clone = n5_clone(env, child);
      if (!clone) {
        result = 0; /* ref 已归栈，驱动器收尾 n5_stack_truncate 统一释放 */
        goto done;
      }
      node_add_child(out, clone);
      continue;
    }
    /* 实参传递退化（§3.15.5）：STMT_EXPR(EXPR_CALL) 命中可退化实参
       → 武装克隆（表达式语句无顶层直通），语句前插 $tmp$init$N var +
       __init_copy__ 调用、克隆实参替换为 $tmp 名字叶；$tmp 析构经
       unwind 登记活到块尾。规划零命中（含分配失败）保守直通下落。 */
    if (!top_level && kind == CLUX_NODE_STMT_EXPR) {
      n5_lc_args_plan_t plan;
      n5_lc_args_plan(env, child, &plan);
      if (plan.count > 0) {
        size_t lift_base = vec_get_size(env->lift_temps);
        int saved_active = env->lift_active;
        int saved_skip = env->lift_skip_top;
        env->lift_active = 1;
        env->lift_skip_top = 0;
        node_t *clone = n5_clone(env, child);
        env->lift_active = saved_active;
        env->lift_skip_top = saved_skip;
        int ok = clone != NULL;
        /* 双段发射（#402）：pre 段完成名字源退化（form 1/2）与调用根
           被提升时（Case I）的构造源完整退化（$tmp 须先于提升 var 声
           明，替换在移交前完成）；构造源后段（post）的提升目标位 var /
           元素引用的提升叶须在 lift vars 之后、调用语句之前发射。 */
        node_t *call_clone = NULL;
        int from_lift = 0;
        if (ok) {
          call_clone =
              n5_lc_args_locate_stmt_expr(env, clone, lift_base, &from_lift);
          if (!call_clone) {
            ok = 0;
          }
        }
        if (ok &&
            !n5_lc_args_emit_pre(
                env, out, clone, call_clone, from_lift, &plan, lift_base)) {
          ok = 0;
        }
        if (ok && vec_get_size(env->lift_temps) > lift_base &&
            !n5_lift_emit_vars(env, out, lift_base)) {
          ok = 0;
        }
        /* 构造源后段发射（#402/#403）：Case II 提升消费的 init 调用与
           原位构造退化引用 lift vars 声明的叶，须在调用语句之前；嵌套
           命中按路径在本语句 lift 段内重定位。 */
        if (ok &&
            !n5_lc_args_emit_post(env, out, &plan, call_clone, lift_base)) {
          ok = 0;
        }
        if (ok) {
          node_add_child(out, clone);
        }
        if (ok && vec_get_size(env->lift_temps) > lift_base) {
          if (!n5_lift_emit_disposes(env, out, lift_base)) {
            ok = 0;
          }
          n5_lift_drain(env, lift_base);
        }
        n5_lc_args_plan_free(env, &plan);
        if (!ok) {
          result = 0; /* $tmp ref 已归栈，goto done 统一截断释放 */
          goto done;
        }
        continue;
      }
      n5_lc_args_plan_free(env, &plan);
    }
    /* 赋值槽改写（#438 裁决②）：实参退化未接手的 STMT_EXPR 顶层
       纯 '='（命中即改写，不命中保守直通下落）。 */
    if (!top_level && kind == CLUX_NODE_STMT_EXPR) {
      int rewritten = n5_assign_rewrite(env, out, child);
      if (rewritten < 0) {
        result = 0;
        goto done;
      }
      if (rewritten > 0) {
        continue;
      }
    }
    if (n5_is_exit_point(child)) {
      ends_in_exit = 1;
      int is_return = node_get_kind(child) == CLUX_NODE_STMT_RETURN;
      size_t bottom = is_return ? env->func_mark : env->loop_mark;
      size_t lift_base = vec_get_size(env->lift_temps);
      /* return 值槽嵌套调用退化规划（#404，#403 协议扩展）：克隆前在
         原始返回值调用根上扫描——调用结果直接经 return 流出（不套
         钩子），仅退化实参深处命中源；命中时 return 值引用 $tmp 待
         析构绑定，必须强制 $ret 物化（unwind 在 return 语句之前发射，
         不物化则 use-after-dispose）。 */
      n5_lc_args_plan_t aplan;
      int has_aplan = 0;
      if (is_return) {
        node_t *ret_call = stmt_return_node_get_value(child);
        if (ret_call && node_get_kind(ret_call) == CLUX_NODE_EXPR_CALL) {
          n5_lc_args_plan_call(env, ret_call, &aplan);
          has_aplan = aplan.count > 0;
        }
      }
      if (!has_aplan) {
        aplan.hits = NULL;
        aplan.count = 0;
      }
      int saved_active = env->lift_active;
      int saved_skip = env->lift_skip_top;
      env->lift_active = 1;
      env->lift_skip_top = is_return ? 1 : 0;
      node_t *exit_clone = n5_clone(env, child);
      env->lift_active = saved_active;
      env->lift_skip_top = saved_skip;
      if (!exit_clone) {
        n5_lc_args_plan_free(env, &aplan);
        result = 0;
        goto done;
      }
      /* #404 pre 段：$tmp 声明先于提升 var；Case II 消费在移交前。
         skip_top=1 保证调用根在 return 克隆体 VALUE 槽原位。 */
      node_t *ret_call_clone = NULL;
      if (has_aplan) {
        ret_call_clone = stmt_return_node_get_value(exit_clone);
        if (!ret_call_clone ||
            node_get_kind(ret_call_clone) != CLUX_NODE_EXPR_CALL) {
          n5_lc_args_plan_free(env, &aplan);
          result = 0; /* skip_top=1 保证根原位——防御失败 */
          goto done;
        }
        if (!n5_lc_args_emit_pre(
                env, out, exit_clone, ret_call_clone, 0, &aplan, lift_base)) {
          n5_lc_args_plan_free(env, &aplan);
          result = 0; /* $tmp ref 已归栈，goto done 统一截断释放 */
          goto done;
        }
      }
      int lifted = vec_get_size(env->lift_temps) > lift_base;
      if (lifted && !n5_lift_emit_vars(env, out, lift_base)) {
        n5_lc_args_plan_free(env, &aplan);
        result = 0;
        goto done;
      }
      /* #404 post 段：Case II 提升消费的 init 调用与原位构造退化
         （先于 $ret 物化对调用值的求值）。 */
      if (has_aplan &&
          !n5_lc_args_emit_post(env, out, &aplan, ret_call_clone, lift_base)) {
        n5_lc_args_plan_free(env, &aplan);
        result = 0;
        goto done;
      }
      /* return 槽退化（§3.15.5：返回值 = 调用方隐藏目标位）：退化
         优先于 $ret 物化——钩子调用在 unwind 前完成拷贝（即物化），
         $tmp 所有权随 return 流出不登记 unwind。 */
      n5_lc_ret_plan_t rplan;
      if (is_return) {
        n5_lc_ret_plan(env, child, &rplan);
      } else {
        rplan.type = NULL;
        rplan.hook = NULL;
        rplan.form = 0;
        rplan.param_type = NULL;
      }
      int ret_degenerate = 0;
      if (rplan.hook) {
        if (!n5_lc_ret_emit(env, out, exit_clone, &rplan)) {
          result = 0;
          goto done;
        }
        ret_degenerate = 1;
      }
      /* $ret 物化：捕获非空（lifted），或 return 值子树引用本 return
         将展开的 unwind 区间内待析构绑定（纯 identifier 引用如
         return g;——析构前插先于表达式求值，须先物化拷贝再析构再
         return）。保守文本扫描：内层同名遮蔽的误判只导致多余物化
         （copy 语义等价）。物化失败（类型不可得）跳过 $tmp 析构
         ——泄漏保守正确（pre-P3 行为）。 */
      int materialized = 0;
      if (is_return && !ret_degenerate &&
          (has_aplan || lifted || n5_unwind_return_captures(env, child))) {
        materialized = n5_lift_materialize_return(env, out, child, exit_clone);
        if (has_aplan && !materialized) {
          n5_lc_args_plan_free(env, &aplan);
          result = 0; /* 不物化则 unwind 先析构 $tmp → use-after-dispose */
          goto done;
        }
      }
      if (lifted && materialized &&
          !n5_lift_emit_disposes(env, out, lift_base)) {
        n5_lc_args_plan_free(env, &aplan);
        result = 0;
        goto done;
      }
      if (!n5_emit_unwind(env, out, bottom)) {
        n5_lc_args_plan_free(env, &aplan);
        result = 0;
        goto done;
      }
      node_add_child(out, exit_clone);
      if (lifted) {
        n5_lift_drain(env, lift_base);
      }
      n5_lc_args_plan_free(env, &aplan);
      continue;
    }
    /* 循环降维（零 flag 方案）：cond/update（for 另含 init）含临时根
       的循环统一降为 for(;;) + 段内 gate 块，降维体自持武装（gate 内
       临时每轮声明每轮析构）。 */
    if (!top_level && n5_lift_loop_applies(env, child)) {
      if (!n5_lift_lower_loop(env, child, out)) {
        result = 0;
        goto done;
      }
      continue;
    }
    /* 语句槽驱动：armed 克隆——捕获的临时 var 提升到语句前、
       $dispose 逆序追加语句后。foreach 槽 skip_top 置位（iterable
       由 N1 脱糖直连 $iter）；var/return 槽已由上方专属分支接管。 */
    if (!top_level && n5_lift_slot_applies(child)) {
      size_t lift_base = vec_get_size(env->lift_temps);
      int saved_active = env->lift_active;
      int saved_skip = env->lift_skip_top;
      env->lift_active = 1;
      env->lift_skip_top =
          node_get_kind(child) == CLUX_NODE_STMT_FOREACH ? 1 : 0;
      node_t *slot_clone = n5_clone(env, child);
      env->lift_active = saved_active;
      env->lift_skip_top = saved_skip;
      if (!slot_clone) {
        result = 0;
        goto done;
      }
      if (vec_get_size(env->lift_temps) > lift_base) {
        if (!n5_lift_emit_vars(env, out, lift_base)) {
          result = 0;
          goto done;
        }
        node_add_child(out, slot_clone);
        if (!n5_lift_emit_disposes(env, out, lift_base)) {
          result = 0;
          goto done;
        }
        n5_lift_drain(env, lift_base);
      } else {
        node_add_child(out, slot_clone);
      }
      continue;
    }
    node_t *clone = n5_clone(env, child);
    if (!clone) {
      result = 0;
      goto done;
    }
    node_add_child(out, clone);
  }
  if (!top_level && !ends_in_exit && !n5_emit_unwind(env, out, base)) {
    result = 0;
  }
done:
  n5_stack_truncate(env, base);
  n5_binds_truncate(env, binds_base);
  env->lift_active = saved_lift_active;
  return result;
}

/* ---- 合成收尾 ---- */

/* struct nonamed$N { ... } 合成：字段取 CONSTRUCT_FIELD（NAME 渲染
   identifier，TYPE 按 VALUE 字面量推断：bool / 带后缀数值以后缀定
   类型 / 无后缀整数默认 i32，非字面量置 NULL 等检查期分期）；位置
   元素与 rest 不进 struct 形态。失败返回 NULL。 */
static node_t *n5_synth_anon(n5_env_t *env, const n5_anon_t *anon) {
  const location_t *loc = node_get_location(anon->node);
  node_t *members = create_struct_members_node(env->facade);
  if (!members) {
    return NULL;
  }
  vec_t *elems = node_get_children(anon->node);
  for (size_t e = (size_t)CLUX_EXPR_CONSTRUCT_FIRST_ELEM;
       e < vec_get_size(elems);
       e++) {
    node_t *elem = (node_t *)vec_get(elems, e);
    if (!elem || node_get_kind(elem) != CLUX_NODE_EXPR_CONSTRUCT_FIELD) {
      continue;
    }
    node_t *name_src = construct_field_node_get_name(elem);
    node_t *value = construct_field_node_get_value(elem);
    node_t *field = create_field_node(env->facade);
    if (!field) {
      return NULL;
    }
    node_set_location(field, node_get_location(elem));
    if (n5_is_name_form(name_src)) {
      char *text = n5_leaf_text(env, name_src);
      node_t *name =
          text ? n5_ident(env, text, node_get_location(name_src)) : NULL;
      if (text) {
        allocator_free(env->channel, (void **)&text);
      }
      if (!name) {
        return NULL;
      }
      field_node_set_name(field, name);
    } else {
      field_node_set_name(field, NULL);
    }
    const char *type_name = NULL;
    char *suffix_src = NULL;
    if (value && node_get_kind(value) == CLUX_NODE_LITERAL_BOOLEAN) {
      type_name = "bool";
    } else if (value && node_get_kind(value) == CLUX_NODE_LITERAL_NUMERIC) {
      char *text = location_get(node_get_location(value), env->channel);
      if (!text) {
        return NULL;
      }
      size_t num_len = 0;
      const char *suffix =
          sema_render_strip_suffix(text, strlen(text), &num_len);
      suffix_src =
          suffix ? allocator_alloc(env->channel, strlen(suffix) + 1) : NULL;
      if (suffix && suffix_src) {
        strcpy(suffix_src, suffix);
      }
      type_name = suffix_src ? suffix_src : "i32";
      allocator_free(env->channel, (void **)&text);
      if (suffix && !suffix_src) {
        return NULL;
      }
    }
    if (type_name) {
      node_t *type =
          n5_ident(env, type_name, value ? node_get_location(value) : loc);
      if (!type) {
        allocator_free(env->channel, (void **)&suffix_src);
        return NULL;
      }
      field_node_set_type(field, type);
    } else {
      field_node_set_type(field, NULL);
    }
    allocator_free(env->channel, (void **)&suffix_src);
    struct_members_node_add_member(members, field);
  }
  node_t *decl = create_struct_decl_node(env->facade);
  if (!decl) {
    return NULL;
  }
  n5_synth_loc(decl, loc);
  node_t *keyword = n5_symbol(env, "struct", loc);
  if (!keyword) {
    return NULL;
  }
  struct_decl_node_set_keyword(decl, keyword);
  node_t *name = n5_ident(env, anon->name, loc);
  if (!name) {
    return NULL;
  }
  struct_decl_node_set_name(decl, name);
  struct_decl_node_set_generics(decl, NULL);
  struct_decl_node_set_implements(decl, NULL);
  struct_decl_node_set_body(decl, members);
  node_t *stmt = create_stmt_struct_node(env->facade);
  if (!stmt) {
    return NULL;
  }
  n5_synth_loc(stmt, loc);
  stmt_struct_node_set_struct_decl(stmt, decl);
  stmt_struct_node_set_export(stmt, NULL);
  return stmt;
}

/* 类型表达式重建（合成参数类型 *T 的 T 部分）：按 kind 递归（具名
   叶子/指针/optional/切片/限定前缀/[N]T 数组二元形态/元组节点）。
   失败（无名叶子、零元元组）返回 NULL。 */
static node_t *
n5_render_type(n5_env_t *env, clux_type_t *type, const location_t *loc) {
  if (!type) {
    return NULL;
  }
  switch (clux_type_get_kind(type)) {
  case CLUX_TYPE_PTR:
    return n5_prefix_expr(
        env, "*", n5_render_type(env, clux_type_get_ptr_base(type), loc), loc);
  case CLUX_TYPE_CONST:
    return n5_prefix_expr(
        env, "const", n5_render_type(env, clux_type_unwrap(type), loc), loc);
  case CLUX_TYPE_VOLATILE:
    return n5_prefix_expr(
        env, "volatile", n5_render_type(env, clux_type_unwrap(type), loc), loc);
  case CLUX_TYPE_OPTIONAL:
    return n5_prefix_expr(
        env,
        "?",
        n5_render_type(env, clux_type_get_optional_base(type), loc),
        loc);
  case CLUX_TYPE_SLICE:
    return n5_prefix_expr(
        env, "[]", n5_render_type(env, clux_slice_get_base(type), loc), loc);
  case CLUX_TYPE_ARRAY: {
    size_t len = clux_array_get_length(type);
    node_t *elem = n5_render_type(env, clux_array_get_base(type), loc);
    node_t *length = n5_numeric(env, len, loc);
    if (!elem || !length) {
      return NULL;
    }
    char buf[32];
    int written = snprintf(buf, sizeof(buf), "[%zu]", len);
    if (written <= 0 || (size_t)written >= sizeof(buf)) {
      return NULL;
    }
    return n5_binary(env, buf, length, elem, loc);
  }
  case CLUX_TYPE_TUPLE: {
    size_t count = clux_tuple_elem_count(type);
    if (!count) {
      return NULL;
    }
    node_t *tuple = create_tuple_node(env->facade);
    if (!tuple) {
      return NULL;
    }
    n5_synth_loc(tuple, loc);
    for (size_t idx = 0; idx < count; idx++) {
      node_t *elem = n5_render_type(env, clux_tuple_get_elem(type, idx), loc);
      if (!elem) {
        return NULL;
      }
      tuple_node_add_elem(tuple, elem);
    }
    return tuple;
  }
  default: {
    const char *name = clux_type_get_name(type);
    return name ? n5_ident(env, name, loc) : NULL;
  }
  }
}

/* $dispose$<target_type>(<target>[.&]) 语句（callee 按类型现查登记表）。 */
static node_t *n5_dispose_call_of(n5_env_t *env,
                                  clux_type_t *target_type,
                                  node_t *target,
                                  const location_t *loc) {
  const char *callee = n5_callee_of(env, target_type);
  if (!callee || !target) {
    return NULL;
  }
  node_t *callee_node = n5_ident(env, callee, loc);
  if (!callee_node) {
    return NULL;
  }
  return n5_call_stmt_of(env, callee_node, target, 1, loc);
}

/* func $dispose$T(self: *T): void { ... } 合成（§4.17.2 展开表）：
   struct=钩子（N4 全局化 id 叶 callee）+逆声明序字段调用；?T=if
   (!#is_none(self.*)) $dispose$B(#take(self.*).&)；[N]T=逆序固定
   for；tag union=逐 disposable variant is 判定链；元组=逆序逐成员
   下标。失败返回 NULL。 */
static node_t *n5_synth_dispose(n5_env_t *env,
                                const n5_dispose_entry_t *entry) {
  clux_type_t *type = entry->type;
  const location_t *loc = &entry->loc;
  node_t *block = create_stmt_block_node(env->facade);
  if (!block) {
    return NULL;
  }
  node_set_location(block, loc);
  clux_type_kind_t kind = clux_type_kind_unwrap(type);
  node_t *self = NULL;
  if (kind == CLUX_TYPE_CLASS) {
    /* class 析构 = __dispose__ 钩子体全权（#410 合成默认已含 class 值
       字段 #dispose），N5 不做 struct 款字段递归展开。批1 class 钩子
       未全局化时 needs_dispose 门禁不放行，本分支不达；全局化批次
       自动激活。 */
    n5_hook_t *hook =
        n5_find_hook(env, clux_type_get_name(type), "__dispose__");
    if (hook) {
      node_t *callee = n5_ident(env, hook->id_name, loc);
      self = n5_ident(env, "self", loc);
      if (!callee || !self) {
        return NULL;
      }
      node_t *call = create_call_node(env->facade);
      if (!call) {
        return NULL;
      }
      n5_synth_loc(call, loc);
      call_node_set_callee(call, callee);
      if (!hook->self_ptr) {
        self = n5_wrap_postfix(env, self, ".*");
        if (!self) {
          return NULL;
        }
      }
      call_node_add_arg(call, self);
      node_t *wrap = create_stmt_expr_node(env->facade);
      if (!wrap) {
        return NULL;
      }
      n5_synth_loc(wrap, loc);
      stmt_expr_node_set_expr(wrap, call);
      node_add_child(block, wrap);
    }
  } else if (kind == CLUX_TYPE_STRUCT) {
    /* 钩子（若有）先执行：id 叶直调，按值 self 传 self.*。 */
    n5_hook_t *hook =
        n5_find_hook(env, clux_type_get_name(type), "__dispose__");
    if (hook) {
      node_t *callee = n5_ident(env, hook->id_name, loc);
      self = n5_ident(env, "self", loc);
      if (!callee || !self) {
        return NULL;
      }
      node_t *call = create_call_node(env->facade);
      if (!call) {
        return NULL;
      }
      n5_synth_loc(call, loc);
      call_node_set_callee(call, callee);
      if (!hook->self_ptr) {
        self = n5_wrap_postfix(env, self, ".*");
        if (!self) {
          return NULL;
        }
      }
      call_node_add_arg(call, self);
      node_t *wrap = create_stmt_expr_node(env->facade);
      if (!wrap) {
        return NULL;
      }
      n5_synth_loc(wrap, loc);
      stmt_expr_node_set_expr(wrap, call);
      node_add_child(block, wrap);
    }
    /* 逆声明序递归析构 disposable 字段。 */
    size_t count = clux_struct_field_count(type);
    for (size_t f = count; f > 0; f--) {
      const clux_struct_field_t *field = clux_struct_get_field(type, f - 1);
      if (!field || !n5_type_needs_dispose(env, field->type)) {
        continue;
      }
      node_t *member = n5_member_access(env, "self", field->name, loc);
      if (!member) {
        return NULL;
      }
      node_t *call = n5_dispose_call_of(env, field->type, member, loc);
      if (!call) {
        return NULL;
      }
      node_add_child(block, call);
    }
  } else if (kind == CLUX_TYPE_OPTIONAL) {
    /* if (!#is_none(self.*)) { $dispose$B(#take(self.*).&) }。 */
    clux_type_t *base = clux_type_get_optional_base(type);
    self = n5_ident(env, "self", loc);
    node_t *deref = self ? n5_wrap_postfix(env, self, ".*") : NULL;
    node_t *taken_bare = deref ? n5_ident(env, "self", loc) : NULL;
    node_t *taken = taken_bare ? n5_wrap_postfix(env, taken_bare, ".*") : NULL;
    node_t *payload = taken ? n5_builtin_node(env, "take", taken, loc) : NULL;
    node_t *call = payload ? n5_dispose_call_of(env, base, payload, loc) : NULL;
    node_t *is_none_bare = call ? n5_ident(env, "self", loc) : NULL;
    node_t *is_none_deref =
        is_none_bare ? n5_wrap_postfix(env, is_none_bare, ".*") : NULL;
    node_t *test_base =
        is_none_deref ? n5_builtin_node(env, "is_none", is_none_deref, loc)
                      : NULL;
    node_t *cond = test_base ? n5_prefix_expr(env, "!", test_base, loc) : NULL;
    node_t *if_stmt = cond ? n5_wrap_if(env, cond, call, loc) : NULL;
    if (!if_stmt) {
      return NULL;
    }
    node_add_child(block, if_stmt);
  } else if (kind == CLUX_TYPE_ARRAY) {
    /* for (var i = N; i > 0; i = i - 1) { $dispose$E(self.*[i-1].&) }。 */
    size_t len = clux_array_get_length(type);
    clux_type_t *base = clux_array_get_base(type);
    if (!len || !base) {
      return NULL;
    }
    node_t *idx = n5_ident(env, "i", loc);
    node_t *one = n5_numeric(env, 1, loc);
    node_t *index = one ? n5_binary(env, "-", idx, one, loc) : NULL;
    node_t *sub = index ? create_subscript_node(env->facade) : NULL;
    if (sub) {
      n5_synth_loc(sub, loc);
    }
    node_t *self_bare = sub ? n5_ident(env, "self", loc) : NULL;
    node_t *self_deref =
        self_bare ? n5_wrap_postfix(env, self_bare, ".*") : NULL;
    node_t *body_stmt = NULL;
    if (self_deref) {
      subscript_node_set_base(sub, self_deref);
      subscript_node_add_arg(sub, index);
      body_stmt = n5_dispose_call_of(env, base, sub, loc);
    }
    node_t *body = body_stmt ? create_stmt_block_node(env->facade) : NULL;
    if (body) {
      n5_synth_loc(body, loc);
      node_add_child(body, body_stmt);
    }
    /* var i = N; i > 0; i = i - 1。 */
    node_t *init_kw = body ? n5_symbol(env, "var", loc) : NULL;
    node_t *init_name = init_kw ? n5_ident(env, "i", loc) : NULL;
    node_t *init_value = init_name ? n5_numeric(env, len, loc) : NULL;
    node_t *init = init_value ? create_stmt_var_node(env->facade) : NULL;
    if (init) {
      n5_synth_loc(init, loc);
    }
    node_t *cond_left = init ? n5_ident(env, "i", loc) : NULL;
    node_t *cond_right = cond_left ? n5_numeric(env, 0, loc) : NULL;
    node_t *cond =
        cond_right ? n5_binary(env, ">", cond_left, cond_right, loc) : NULL;
    node_t *up_left = cond ? n5_ident(env, "i", loc) : NULL;
    node_t *up_sym = up_left ? n5_symbol(env, "=", loc) : NULL;
    node_t *up_plus_left = up_sym ? n5_ident(env, "i", loc) : NULL;
    node_t *up_plus_right = up_plus_left ? n5_numeric(env, 1, loc) : NULL;
    node_t *up_value =
        up_plus_right ? n5_binary(env, "-", up_plus_left, up_plus_right, loc)
                      : NULL;
    node_t *update = up_value ? create_assign_node(env->facade) : NULL;
    node_t *loop = update ? create_stmt_for_node(env->facade) : NULL;
    if (!loop) {
      return NULL;
    }
    n5_synth_loc(loop, loc);
    {
      n5_synth_loc(init, loc);
      stmt_var_node_set_keyword(init, init_kw);
      stmt_var_node_set_name(init, init_name);
      stmt_var_node_set_type(init, NULL);
      stmt_var_node_set_value(init, init_value);
      stmt_var_node_set_export(init, NULL);
      stmt_var_node_set_comptime(init, NULL);
      n5_synth_loc(update, loc);
      assign_node_set_left(update, up_left);
      assign_node_set_symbol(update, up_sym);
      assign_node_set_value(update, up_value);
      stmt_for_node_set_init(loop, init);
      stmt_for_node_set_condition(loop, cond);
      stmt_for_node_set_update(loop, update);
      stmt_for_node_set_body(loop, body);
    }
    node_add_child(block, loop);
  } else if (kind == CLUX_TYPE_UNION) {
    /* 逐 disposable variant：if (self.* is v) { $dispose$M(self.v.&) }。 */
    size_t count = clux_union_member_count(type);
    for (size_t idx = 0; idx < count; idx++) {
      const clux_union_member_t *member = clux_union_get_member(type, idx);
      if (!member || !n5_type_needs_dispose(env, member->type)) {
        continue;
      }
      node_t *call_target = n5_member_access(env, "self", member->name, loc);
      node_t *call =
          call_target ? n5_dispose_call_of(env, member->type, call_target, loc)
                      : NULL;
      node_t *bare = call ? n5_ident(env, "self", loc) : NULL;
      node_t *deref = bare ? n5_wrap_postfix(env, bare, ".*") : NULL;
      node_t *variant = deref ? n5_ident(env, member->name, loc) : NULL;
      node_t *test = variant ? n5_binary(env, "is", deref, variant, loc) : NULL;
      node_t *if_stmt = test ? n5_wrap_if(env, test, call, loc) : NULL;
      if (!if_stmt) {
        return NULL;
      }
      node_add_child(block, if_stmt);
    }
  } else if (kind == CLUX_TYPE_TUPLE) {
    /* 逆序逐 disposable 成员下标转交。 */
    size_t count = clux_tuple_elem_count(type);
    for (size_t e = count; e > 0; e--) {
      clux_type_t *elem = clux_tuple_get_elem(type, e - 1);
      if (!elem || !n5_type_needs_dispose(env, elem)) {
        continue;
      }
      node_t *sub = create_subscript_node(env->facade);
      if (!sub) {
        return NULL;
      }
      n5_synth_loc(sub, loc);
      node_t *bare = n5_ident(env, "self", loc);
      node_t *deref = bare ? n5_wrap_postfix(env, bare, ".*") : NULL;
      node_t *idx = n5_numeric(env, e - 1, loc);
      if (!deref || !idx) {
        return NULL;
      }
      subscript_node_set_base(sub, deref);
      subscript_node_add_arg(sub, idx);
      node_t *call = n5_dispose_call_of(env, elem, sub, loc);
      if (!call) {
        return NULL;
      }
      node_add_child(block, call);
    }
  } else {
    return NULL; /* 谓词保证不可达（cunion/基础/指针等不登记） */
  }
  /* func $dispose$T(self: *T): void { ... } 声明本体。 */
  node_t *fn = create_func_decl_node(env->facade);
  if (!fn) {
    return NULL;
  }
  n5_synth_loc(fn, loc);
  node_t *keyword = n5_symbol(env, "func", loc);
  node_t *name = n5_ident(env, entry->callee, loc);
  if (!keyword || !name) {
    return NULL;
  }
  func_decl_node_set_keyword(fn, keyword);
  func_decl_node_set_name(fn, name);
  func_decl_node_set_generics(fn, NULL);
  func_decl_node_set_captures(fn, NULL);
  node_t *params = create_func_params_node(env->facade);
  node_t *param = create_func_param_node(env->facade);
  if (!params || !param) {
    return NULL;
  }
  n5_synth_loc(param, loc);
  node_t *param_name = n5_ident(env, "self", loc);
  /* 参数类型 *T：前缀一元形态（SYMBOL="*"，RIGHT=类型表达式）。 */
  node_t *base = n5_render_type(env, type, loc);
  node_t *ptr = base ? n5_prefix_expr(env, "*", base, loc) : NULL;
  if (!param_name || !ptr) {
    return NULL;
  }
  func_param_node_set_name(param, param_name);
  func_param_node_set_type(param, ptr);
  func_param_node_set_default(param, NULL);
  func_params_node_add_param(params, param);
  func_decl_node_set_params(fn, params);
  node_t *ret = n5_ident(env, "void", loc);
  if (!ret) {
    return NULL;
  }
  func_decl_node_set_return(fn, ret);
  func_decl_node_set_body(fn, block);
  node_t *stmt = create_stmt_func_node(env->facade);
  if (!stmt) {
    return NULL;
  }
  n5_synth_loc(stmt, loc);
  stmt_func_node_set_func_decl(stmt, fn);
  stmt_func_node_set_export(stmt, NULL);
  stmt_func_node_set_comptime(stmt, NULL);
  return stmt;
}

/* func $copy$T(self: *T, o: *T): void / func $assign$T(...) 合成（#438：
   非平凡 struct 鸭子互赋半边收口，mangle/register/谓词与 $dispose$T
   同构）。CLASS=生命周期钩子体全权（id 叶直调，self_ptr/src_ptr 决定
   按值形参包 .*）；STRUCT=钩子（若有）先执行 + 声明序逐字段：class
   字段=其钩子直调（批3 全局化后可见，不可见保守直通）、非平凡嵌套
   struct 字段=递归同 mode 合成体调用 <prefix>$F(self.f.&, o.f.&)、
   平凡字段=直赋 self.f = o.f。容器字段延后（谓词判 0 不达）。
   两参合成体失败返回 NULL。 */
static node_t *n5_synth_copy_assign(n5_env_t *env,
                                    const n5_dispose_entry_t *entry,
                                    n5_life_mode_t mode) {
  clux_type_t *type = entry->type;
  const location_t *loc = &entry->loc;
  const char *method = n5_life_hook_method(mode);
  clux_type_kind_t kind = clux_type_kind_unwrap(type);
  if (kind != CLUX_TYPE_CLASS && kind != CLUX_TYPE_STRUCT) {
    return NULL; /* 谓词保证不可达（容器款 copy/assign 延后判 0） */
  }
  node_t *block = create_stmt_block_node(env->facade);
  if (!block) {
    return NULL;
  }
  node_set_location(block, loc);
  /* 宿主钩子（若有）先执行：<hook_id>(self[.*], o[.*])。CLASS 宿主
     谓词保证钩子在（缺失=防御失败）。跨型鸭子条目（#444 批次1）跳过
     宿主 __assign__——签名 (self: *A, o: *A) 不接受 o: *B，纯按字段
     转交（非平凡只在具体字段上，钩子转交互补语义）。 */
  n5_hook_t *hook = entry->src_type
                        ? NULL
                        : n5_find_hook(env, clux_type_get_name(type), method);
  if (hook) {
    node_t *callee = n5_ident(env, hook->id_name, loc);
    node_t *self_arg = n5_ident(env, "self", loc);
    node_t *src_arg = n5_ident(env, "o", loc);
    node_t *call =
        callee && self_arg && src_arg ? create_call_node(env->facade) : NULL;
    if (!call) {
      return NULL;
    }
    n5_synth_loc(call, loc);
    call_node_set_callee(call, callee);
    if (!hook->self_ptr) {
      self_arg = n5_wrap_postfix(env, self_arg, ".*");
    }
    if (self_arg && !hook->src_ptr) {
      src_arg = n5_wrap_postfix(env, src_arg, ".*");
    }
    if (!self_arg || !src_arg) {
      return NULL;
    }
    call_node_add_arg(call, self_arg);
    call_node_add_arg(call, src_arg);
    node_t *wrap = create_stmt_expr_node(env->facade);
    if (!wrap) {
      return NULL;
    }
    n5_synth_loc(wrap, loc);
    stmt_expr_node_set_expr(wrap, call);
    node_add_child(block, wrap);
  } else if (kind == CLUX_TYPE_CLASS) {
    return NULL; /* 谓词保证不可达——防御 */
  }
  /* struct 声明序逐字段转交（构造序，dispose 的逆序析构之对偶）。 */
  if (kind == CLUX_TYPE_STRUCT) {
    size_t count = clux_struct_field_count(type);
    for (size_t f = 0; f < count; f++) {
      const clux_struct_field_t *field = clux_struct_get_field(type, f);
      if (!field) {
        continue;
      }
      clux_type_kind_t fkind = clux_type_kind_unwrap(field->type);
      n5_hook_t *field_hook =
          fkind == CLUX_TYPE_CLASS
              ? n5_find_hook(env, clux_type_get_name(field->type), method)
              : NULL;
      if (field_hook) {
        /* class 字段=其全局化钩子直调（形参形态按钩子声明）。钩子
           不可见（未全局化）视同平凡：保守直通不破坏。 */
        node_t *callee = n5_ident(env, field_hook->id_name, loc);
        node_t *l = n5_member_access(env, "self", field->name, loc);
        node_t *r = n5_member_access(env, "o", field->name, loc);
        node_t *call = callee && l && r ? create_call_node(env->facade) : NULL;
        if (!call) {
          return NULL;
        }
        n5_synth_loc(call, loc);
        call_node_set_callee(call, callee);
        /* 实参形态：字段访问已是值形态——指针形参包 .&，值形参原样。 */
        if (field_hook->self_ptr) {
          l = n5_wrap_postfix(env, l, ".&");
        }
        if (l && field_hook->src_ptr) {
          r = n5_wrap_postfix(env, r, ".&");
        }
        if (!l || !r) {
          return NULL;
        }
        call_node_add_arg(call, l);
        call_node_add_arg(call, r);
        node_t *wrap = create_stmt_expr_node(env->facade);
        if (!wrap) {
          return NULL;
        }
        n5_synth_loc(wrap, loc);
        stmt_expr_node_set_expr(wrap, call);
        node_add_child(block, wrap);
      } else if (n5_type_needs_life(env, field->type, mode)) {
        /* 非平凡嵌套 struct 字段=递归同 mode 合成体：两参合成本
           (self: *T, o: *T)，字段取址传入 $<mode>$F(self.f.&, o.f.&)。
           register 成分递归保证被调方同批登记合成。 */
        const char *fcallee = n5_life_callee_of(env, field->type, mode);
        node_t *callee_node = fcallee ? n5_ident(env, fcallee, loc) : NULL;
        node_t *l = callee_node
                        ? n5_member_access(env, "self", field->name, loc)
                        : NULL;
        node_t *l_addr = l ? n5_wrap_postfix(env, l, ".&") : NULL;
        node_t *r =
            l_addr ? n5_member_access(env, "o", field->name, loc) : NULL;
        node_t *r_addr = r ? n5_wrap_postfix(env, r, ".&") : NULL;
        node_t *call = r_addr ? create_call_node(env->facade) : NULL;
        if (!call) {
          return NULL;
        }
        n5_synth_loc(call, loc);
        call_node_set_callee(call, callee_node);
        call_node_add_arg(call, l_addr);
        call_node_add_arg(call, r_addr);
        node_t *wrap = create_stmt_expr_node(env->facade);
        if (!wrap) {
          return NULL;
        }
        n5_synth_loc(wrap, loc);
        stmt_expr_node_set_expr(wrap, call);
        node_add_child(block, wrap);
      } else {
        /* 平凡字段直赋：self.f = o.f。 */
        node_t *l = n5_member_access(env, "self", field->name, loc);
        node_t *r = n5_member_access(env, "o", field->name, loc);
        node_t *sym = l && r ? n5_symbol(env, "=", loc) : NULL;
        node_t *assign = sym ? create_assign_node(env->facade) : NULL;
        if (!assign) {
          return NULL;
        }
        n5_synth_loc(assign, loc);
        assign_node_set_left(assign, l);
        assign_node_set_symbol(assign, sym);
        assign_node_set_value(assign, r);
        /* 语句槽协议：表达式须包 STMT_EXPR（裸 assign 子节点 unparse 走
           loc-text 回退，输出残句）。 */
        node_t *wrap = create_stmt_expr_node(env->facade);
        if (!wrap) {
          return NULL;
        }
        n5_synth_loc(wrap, loc);
        stmt_expr_node_set_expr(wrap, assign);
        node_add_child(block, wrap);
      }
    }
  }
  /* func <callee>(self: *T, o: *T): void { ... } 声明本体（两参，
     dispose 单参封装的双参扩展）。 */
  node_t *fn = create_func_decl_node(env->facade);
  if (!fn) {
    return NULL;
  }
  n5_synth_loc(fn, loc);
  node_t *keyword = n5_symbol(env, "func", loc);
  node_t *name = n5_ident(env, entry->callee, loc);
  if (!keyword || !name) {
    return NULL;
  }
  func_decl_node_set_keyword(fn, keyword);
  func_decl_node_set_name(fn, name);
  func_decl_node_set_generics(fn, NULL);
  func_decl_node_set_captures(fn, NULL);
  node_t *params = create_func_params_node(env->facade);
  if (!params) {
    return NULL;
  }
  /* 参数类型 *T：前缀一元形态（SYMBOL="*"，RIGHT=类型表达式）。跨型
     条目 self: *dst / o: *src（字段类型鸭子相等，字段转交面同型）。
     批D 裁决（2026-12-09）：COPY 模式首参改义务通道 out *T——copy
     构造目标未初始化，字段级 TDZ 由帧机制按签名承载；ASSIGN 保持
     *T（读改写语义）。外层 out 前缀链与 parser 产 out *T 同构。 */
  node_t *base = n5_render_type(env, type, loc);
  node_t *star = base ? n5_prefix_expr(env, "*", base, loc) : NULL;
  node_t *ptr = star;
  if (star && mode == N5_LIFE_COPY) {
    ptr = n5_prefix_expr(env, "out", star, loc);
  }
  node_t *src_ptr = star;
  if (star && entry->src_type) {
    node_t *src_base = n5_render_type(env, entry->src_type, loc);
    src_ptr = src_base ? n5_prefix_expr(env, "*", src_base, loc) : NULL;
  }
  const char *param_names[2] = {"self", "o"};
  for (size_t p = 0; p < 2; p++) {
    node_t *param = create_func_param_node(env->facade);
    node_t *param_name = param ? n5_ident(env, param_names[p], loc) : NULL;
    node_t *param_ptr = p == 0 ? ptr : src_ptr;
    if (!param || !param_name || !param_ptr) {
      return NULL;
    }
    n5_synth_loc(param, loc);
    func_param_node_set_name(param, param_name);
    func_param_node_set_type(param, param_ptr);
    func_param_node_set_default(param, NULL);
    func_params_node_add_param(params, param);
  }
  func_decl_node_set_params(fn, params);
  node_t *ret = n5_ident(env, "void", loc);
  if (!ret) {
    return NULL;
  }
  func_decl_node_set_return(fn, ret);
  func_decl_node_set_body(fn, block);
  node_t *stmt = create_stmt_func_node(env->facade);
  if (!stmt) {
    return NULL;
  }
  n5_synth_loc(stmt, loc);
  stmt_func_node_set_func_decl(stmt, fn);
  stmt_func_node_set_export(stmt, NULL);
  stmt_func_node_set_comptime(stmt, NULL);
  return stmt;
}

/* ---- 驱动器 ---- */

node_t *pass_n5_anon_raii(pass_ctx_t *ctx, node_t *tree_in) {
  if (!ctx || !ctx->arena || !ctx->engine || !ctx->sema || !tree_in) {
    return NULL;
  }
  n5_env_t env;
  env.ctx = ctx;
  env.facade = pass_arena_facade(ctx->arena);
  env.channel = clux_context_get_allocator(ctx->engine);
  env.sema = ctx->sema;
  env.fp = &ctx->sema->fixpoint;
  env.func_mark = 0;
  env.loop_mark = 0;
  env.cur_ret_expr = NULL;
  if (!env.facade || !env.channel) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return NULL;
  }
  env.hooks = create_vec(env.channel);
  env.anons = create_vec(env.channel);
  env.stack = create_vec(env.channel);
  env.binds = create_vec(env.channel);
  env.disposes = create_vec(env.channel);
  env.copies = create_vec(env.channel);
  env.assigns = create_vec(env.channel);
  env.known = create_vec(env.channel);
  env.funcs = create_vec(env.channel);
  env.lift_temps = create_vec(env.channel);
  env.lift_counter = 0;
  env.init_counter = 0;
  env.lift_active = 0;
  env.lift_skip_top = 0;
  if (!env.hooks || !env.anons || !env.stack || !env.binds || !env.disposes ||
      !env.copies || !env.assigns || !env.known || !env.funcs ||
      !env.lift_temps) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return NULL;
  }
  node_t *out = NULL;
  if (n5_scan_hooks(&env, tree_in) != 0 || n5_scan_known(&env, tree_in) != 0 ||
      n5_scan_funcs(&env, tree_in) != 0 || n5_scan_anons(&env, tree_in) != 0) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    out = NULL;
  } else {
    out = n5_clone(&env, tree_in);
  }
  if (out) {
    /* 合成收尾：先全部 anon struct（收集序），后全部 dispose 函数
       （登记序），追加输出 PROGRAM 末尾。 */
    for (size_t idx = 0; idx < vec_get_size(env.anons); idx++) {
      n5_anon_t *anon = (n5_anon_t *)vec_get(env.anons, idx);
      if (anon->consumed) {
        /* #444 批次2：整槽被 ANON_FIELDS 逐字段退化消费——跳过空壳
           nonamed$N 合成（元素已移入字段 post 语句）。 */
        continue;
      }
      node_t *synth = n5_synth_anon(&env, anon);
      if (!synth) {
        out = NULL;
        break;
      }
      program_node_add_stmt(out, synth);
    }
  }
  if (out) {
    for (size_t idx = 0; idx < vec_get_size(env.disposes); idx++) {
      n5_dispose_entry_t *entry =
          (n5_dispose_entry_t *)vec_get(env.disposes, idx);
      node_t *synth = n5_synth_dispose(&env, entry);
      if (!synth) {
        out = NULL;
        break;
      }
      program_node_add_stmt(out, synth);
    }
  }
  if (out) {
    /* copy/assign 合成循环（登记序，dispose 之后）。 */
    for (size_t pass = 0; pass < 2; pass++) {
      vec_t *table = pass == 0 ? env.copies : env.assigns;
      n5_life_mode_t mode = pass == 0 ? N5_LIFE_COPY : N5_LIFE_ASSIGN;
      for (size_t idx = 0; idx < vec_get_size(table); idx++) {
        n5_dispose_entry_t *entry = (n5_dispose_entry_t *)vec_get(table, idx);
        node_t *synth = n5_synth_copy_assign(&env, entry, mode);
        if (!synth) {
          out = NULL;
          break;
        }
        program_node_add_stmt(out, synth);
      }
      if (!out) {
        break;
      }
    }
  }
  /* scratch 清理（结构体/文本均归 channel；mount_arena 文本不释放——
     树上 loc 引用随 sema 销毁批量释放）。 */
  n5_stack_truncate(&env, 0);
  n5_binds_truncate(&env, 0);
  n5_lift_drain(&env, 0);
  while (vec_get_size(env.funcs) > 0) {
    n5_func_t *fn =
        (n5_func_t *)vec_erase(env.funcs, vec_get_size(env.funcs) - 1);
    if (fn) {
      allocator_free(env.channel, (void **)&fn->id_text);
      allocator_free(env.channel, (void **)&fn);
    }
  }
  while (vec_get_size(env.hooks) > 0) {
    n5_hook_t *hook =
        (n5_hook_t *)vec_erase(env.hooks, vec_get_size(env.hooks) - 1);
    if (hook) {
      allocator_free(env.channel, (void **)&hook->struct_name);
      allocator_free(env.channel, (void **)&hook->method);
      allocator_free(env.channel, (void **)&hook->id_name);
      allocator_free(env.channel, (void **)&hook);
    }
  }
  while (vec_get_size(env.anons) > 0) {
    n5_anon_t *anon =
        (n5_anon_t *)vec_erase(env.anons, vec_get_size(env.anons) - 1);
    if (anon) {
      allocator_free(env.channel, (void **)&anon->name);
      allocator_free(env.channel, (void **)&anon);
    }
  }
  while (vec_get_size(env.disposes) > 0) {
    /* callee 是 mount_arena 借用，不释放；条目本体归 channel。 */
    n5_dispose_entry_t *entry = (n5_dispose_entry_t *)vec_erase(
        env.disposes, vec_get_size(env.disposes) - 1);
    if (entry) {
      allocator_free(env.channel, (void **)&entry);
    }
  }
  while (vec_get_size(env.copies) > 0) {
    n5_dispose_entry_t *entry = (n5_dispose_entry_t *)vec_erase(
        env.copies, vec_get_size(env.copies) - 1);
    if (entry) {
      allocator_free(env.channel, (void **)&entry);
    }
  }
  while (vec_get_size(env.assigns) > 0) {
    n5_dispose_entry_t *entry = (n5_dispose_entry_t *)vec_erase(
        env.assigns, vec_get_size(env.assigns) - 1);
    if (entry) {
      allocator_free(env.channel, (void **)&entry);
    }
  }
  while (vec_get_size(env.known) > 0) {
    char *text = (char *)vec_erase(env.known, vec_get_size(env.known) - 1);
    allocator_free(env.channel, (void **)&text);
  }
  delete_vec(&env.hooks);
  delete_vec(&env.anons);
  delete_vec(&env.stack);
  delete_vec(&env.binds);
  delete_vec(&env.disposes);
  delete_vec(&env.copies);
  delete_vec(&env.assigns);
  delete_vec(&env.known);
  delete_vec(&env.funcs);
  delete_vec(&env.lift_temps);
  if (!out) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return NULL;
  }
  return out;
}

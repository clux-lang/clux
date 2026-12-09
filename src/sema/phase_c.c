/* phase_c 检查期（US202611280001 T11，delta-design 2.1/2.4、delta-spec
   5.12/5.14/6.7）：归一化终态树的结构守门检查。算法沿用旧检查
   通道重编排——物化/装饰器/类型演算检查已在语义期
   phase_a（check-1）完成，本 pass 只做归一化结构检查：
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
   退化形态零特判（N1 已脱糖）。
   两遍协议：Phase 1 模块帧全序收集（顶层声明首个同名入表、后续
   同名只更新 defined——assigned 按首个声明形态登记，补定义的置位
   由 Phase 2 源码序 walk 应用，保 TDZ 时序正确）；Phase 2 源码序
   walk 逐语句检查。诊断全树收集完再返回（一次编译产出全部诊断）；
   干净走 identity 移交（out == tree_in，树仍归上游 arena，本 pass
   arena 仅承载检查 scratch，随 return 后 runner 销毁批量释放）。 */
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
  int defined;          /* 声明/定义分离：模块级是否存在定义（序无关终态） */
  int chan;             /* 同名判重通道（PC_CHAN_*） */
  node_kind_t kind_tag; /* 首发语句 kind（通道内亚种区分） */
  int declared_only;    /* 1 = 声明形态（无体/无值/无初值） */
  int out_param;        /* *out T 形参（5.17.1 规则1/4）：assigned 承载
                           must-init 履行态（0=out_pending）；名字叶读
                           豁免（指针值本身有效可读可传，仅解引用读受限） */
  int out_const; /* *out const T 形参（5.17.1 规则3 时序门）：首
                           履行即 const 锁定点，之后再赋值违约（场景4） */
  node_t *decl;  /* 借用：FUNC 通道条目的 EXPR_FUNC_DECL 本体
                           （调用点守卫的形参类型可达性，C-2 用例1：
                           tdz-to-plain-ptr 签名级拦截） */
} pc_bind_t;

/* struct 字段名（Phase 0 收集，文本借用树上 loc——identity pass 树
   存活期覆盖本 pass；层2 字段 TDZ 的字段清单）。 */
typedef struct {
  const char *text;
  size_t len;
} pc_field_name_t;

typedef struct {
  const char *text; /* struct 名（借用） */
  size_t len;
  vec_t *fields; /* pc_field_name_t*（pass arena） */
} pc_struct_def_t;

typedef struct _pc_env_t {
  pass_ctx_t *ctx;
  allocator_t *facade; /* pass arena 门面（vec 分配；free no-op） */
  vec_t *module;       /* 模块帧条目（Phase 1 全序收集） */
  vec_t *entries;      /* 当前帧条目（模块 walk 期 == module） */
  vec_t *marks;        /* 水位栈（size_t*，pass_arena_alloc） */
  vec_t *struct_defs;  /* pc_struct_def_t*（Phase 0 收集，层2 字段表） */
  int in_frame;        /* 1 = 函数/测试帧：模块表仅可见性，DFA 豁免 */
  int loop_depth;      /* while/do-while/for 深度（switch 不入栈） */
  int locate_exempt; /* #out(x) 名字叶操作数 DFA 豁免（5.17.1 规则12）：
                         1 = walk 中的 #out 名字叶实参不算读消费；实参
                         walk 环置位、走完即清零（与 check-1 同构） */
  int failed;        /* 本 pass 已产诊断 */
  int oom;           /* 分配失败（出口统一报 OOM） */
} pc_env_t;

/* 内建类型白名单（context.c named_kinds 15 个 + error）。 */
static const char *g_pc_builtin_types[] = {"i8",
                                           "i16",
                                           "i32",
                                           "i64",
                                           "u8",
                                           "u16",
                                           "u32",
                                           "u64",
                                           "isize",
                                           "usize",
                                           "f32",
                                           "f64",
                                           "bool",
                                           "str",
                                           "void",
                                           "error"};

static bool pc_is_builtin_type(const char *text, size_t len) {
  for (size_t idx = 0;
       idx < sizeof(g_pc_builtin_types) / sizeof(g_pc_builtin_types[0]);
       idx++) {
    if (strlen(g_pc_builtin_types[idx]) == len &&
        memcmp(g_pc_builtin_types[idx], text, len) == 0) {
      return true;
    }
  }
  return false;
}

static bool pc_text_eq(const pc_bind_t *entry, const char *text, size_t len) {
  return entry->len == len && memcmp(entry->text, text, len) == 0;
}

static bool pc_text_has_dollar(const char *text, size_t len) {
  for (size_t idx = 0; idx < len; idx++) {
    if (text[idx] == '$') {
      return true;
    }
  }
  return false;
}

/* loc 文本区间（零拷贝借用）。 */
static bool
pc_name_text(const location_t *loc, const char **out_text, size_t *out_len) {
  if (!loc || !loc->begin.offset || loc->begin.offset >= loc->end.offset) {
    return false;
  }
  *out_text = loc->begin.offset;
  *out_len = (size_t)(loc->end.offset - loc->begin.offset);
  return true;
}

/* 名字叶：无孩子的 SYMBOL/LITERAL_IDENTIFIER（与 check_is_name_form
   同构）。 */
static bool pc_is_name_leaf(node_t *node) {
  if (!node) {
    return false;
  }
  node_kind_t kind = node_get_kind(node);
  return (kind == CLUX_NODE_SYMBOL || kind == CLUX_NODE_LITERAL_IDENTIFIER) &&
         vec_get_size(node_get_children(node)) == 0;
}

static pc_bind_t *pc_find(vec_t *entries, const char *text, size_t len) {
  for (size_t idx = vec_get_size(entries); idx > 0; idx--) {
    pc_bind_t *entry = (pc_bind_t *)vec_get(entries, idx - 1);
    if (pc_text_eq(entry, text, len)) {
      return entry;
    }
  }
  return NULL;
}

/* 注册（帧栈顶 push）。分配失败置 oom 由出口统一报告，返回 NULL；
   成功返回条目指针（out 形参等注册方按需回填正交位）。 */
static pc_bind_t *pc_bind_name(pc_env_t *env,
                               vec_t *entries,
                               const char *text,
                               size_t len,
                               int is_type,
                               int assigned,
                               int chan,
                               node_kind_t kind_tag,
                               int declared_only) {
  pc_bind_t *entry = pass_arena_alloc(env->ctx->arena, sizeof(*entry));
  if (!entry) {
    env->oom = 1;
    return NULL;
  }
  entry->text = text;
  entry->len = len;
  entry->is_type = is_type;
  entry->assigned = assigned;
  entry->defined = assigned;
  entry->chan = chan;
  entry->kind_tag = kind_tag;
  entry->declared_only = declared_only;
  entry->out_param = 0;
  entry->out_const = 0;
  entry->decl = NULL; /* FUNC 条目由注册方（pc_declare_module）回填 */
  vec_push(entries, entry);
  return entry;
}

/* 模块级同通道同名判定（5.14 规则 2/3/4）：既有条目为声明形态
   （declared_only）且当前语句为定义形态且同亚种（kind_tag）= 首
   定义补完（合法，置位 defined，不报）；同通道其余同名命中 →
   "duplicate declaration"（与引擎 declare_value 文案一致）。
   跨通道同名（5.12）共存不报。诊断带名字叶用户源码 loc。
   注意：不置 assigned——TDZ 时序由 Phase 2 源码序 walk 置位。 */
static void pc_dup_or_complete(pc_env_t *env,
                               pc_bind_t *hit,
                               int chan,
                               node_kind_t kind_tag,
                               int cur_is_def,
                               const location_t *loc,
                               const char *text,
                               size_t len) {
  if (!hit || hit->chan != chan) {
    return;
  }
  if (hit->declared_only && cur_is_def && hit->kind_tag == kind_tag) {
    hit->declared_only = 0;
    hit->defined = 1;
    return;
  }
  clux_context_diag(env->ctx->engine,
                    CLUX_DIAG_ERROR,
                    loc,
                    "duplicate declaration '%.*s'",
                    (int)len,
                    text);
  env->failed = 1;
}

/* '$' 名字检查（声明注册点）：synthetic loc 豁免（编译器合成名：
   $f$N id 叶/$closure$N/$env/$dispose$* 等）。 */
static void pc_check_decl_name(pc_env_t *env, node_t *name_node) {
  if (!name_node) {
    return;
  }
  const location_t *loc = node_get_location(name_node);
  if (location_is_synthetic(loc)) {
    return;
  }
  const char *text = NULL;
  size_t len = 0;
  if (!pc_name_text(loc, &text, &len) || !pc_text_has_dollar(text, len)) {
    return;
  }
  clux_context_diag(env->ctx->engine,
                    CLUX_DIAG_ERROR,
                    loc,
                    "declaration name '%.*s' contains '$', which is "
                    "reserved for compiler-generated symbols; rename "
                    "without '$'",
                    (int)len,
                    text);
  env->failed = 1;
}

/* 名字引用（值/类型位置通用）：帧栈自顶向下（内层遮蔽）→ 未命中且
   在帧内查模块表（5.14 规则 6 全序可见）。undeclared 与 DFA 消费
   一体：命中当前帧值条目未赋 → "use before assignment"；命中模块
   表（帧内引用）豁免消费（模块 var/func 在调用点已定型）。 */
static void pc_reference(pc_env_t *env, node_t *node) {
  const location_t *loc = node_get_location(node);
  if (location_is_synthetic(loc)) {
    return;
  }
  const char *text = NULL;
  size_t len = 0;
  if (!pc_name_text(loc, &text, &len)) {
    return;
  }
  if (pc_text_has_dollar(text, len)) {
    return; /* 编译器协议名（$closure$N 等），非用户可写 */
  }
  if (len == 1 && text[0] == '_') {
    return; /* '_' 丢弃绑定：check-1 已拒绝读取/声明/复合赋值，干净树中
               仅以纯 '=' 目标形态存活（无绑定、无消费） */
  }
  pc_bind_t *hit = pc_find(env->entries, text, len);
  int from_module = 0;
  if (!hit && env->in_frame) {
    hit = pc_find(env->module, text, len);
    from_module = 1;
  }
  if (!hit && !pc_is_builtin_type(text, len)) {
    clux_context_diag(env->ctx->engine,
                      CLUX_DIAG_ERROR,
                      loc,
                      "undefined name '%.*s'",
                      (int)len,
                      text);
    env->failed = 1;
    return;
  }
  /* *out 形参豁免（5.17.1 规则7）：名字叶读的是指针值本身——有效
     可读可传（转传/取址），仅解引用读走 pc_out_deref_read 限量通道。
     locate_exempt：#out(x) 名字叶操作数是地址转交非读消费（规则12），
     TDZ 变量可直接委托。 */
  if (hit && !hit->is_type && !from_module && !hit->assigned &&
      !hit->out_param && !env->locate_exempt) {
    clux_context_diag(env->ctx->engine,
                      CLUX_DIAG_ERROR,
                      loc,
                      "use before assignment '%.*s'",
                      (int)len,
                      text);
    env->failed = 1;
  }
}

/* 赋值目标标记：EXPR_ASSIGN 左操作数 name-form 先置位（赋值目标不是
   消费点；先置位再求值左侧，查表天然不再误报）。非 name-form 目标
   （member/subscript）不标记。帧内对模块表条目的赋值不改状态——
   函数体执行不在模块初始化时序内。 */
static void pc_assign_target(pc_env_t *env, node_t *left) {
  if (!pc_is_name_leaf(left)) {
    return;
  }
  const location_t *loc = node_get_location(left);
  if (location_is_synthetic(loc)) {
    return;
  }
  const char *text = NULL;
  size_t len = 0;
  if (!pc_name_text(loc, &text, &len) || pc_text_has_dollar(text, len)) {
    return;
  }
  pc_bind_t *hit = pc_find(env->entries, text, len);
  /* *out 形参重绑定（p = q）不在履行封闭集（5.17.1 规则4）：保持
     未履行态，return 汇合点 must-init 拦截——履行仅 p.* = v 与转传。 */
  if (hit && !hit->out_param) {
    hit->assigned = 1;
  }
}

/* 水位标记：与块/for push/pop 配对，pop 截断帧栈（条目归 arena，
   无逐条释放）。 */
static void pc_mark_push(pc_env_t *env) {
  size_t *mark = pass_arena_alloc(env->ctx->arena, sizeof(*mark));
  if (!mark) {
    env->oom = 1;
    return;
  }
  *mark = vec_get_size(env->entries);
  vec_push(env->marks, mark);
}

static void pc_mark_pop(pc_env_t *env) {
  size_t size = vec_get_size(env->marks);
  if (!size) {
    return;
  }
  size_t *mark = (size_t *)vec_get(env->marks, size - 1);
  size_t target = *mark;
  vec_pop(env->marks);
  while (vec_get_size(env->entries) > target) {
    vec_pop(env->entries);
  }
}

/* assigned 快照/恢复/合流（if 两臂并集语义：两臂都赋才算赋）。数组
   归 pass arena（free no-op，无需显式释放）。 */
static int *pc_snapshot(pc_env_t *env, size_t *out_size) {
  size_t size = vec_get_size(env->entries);
  *out_size = size;
  if (!size) {
    return NULL;
  }
  int *flags = pass_arena_alloc(env->ctx->arena, size * sizeof(int));
  if (!flags) {
    env->oom = 1;
    *out_size = 0;
    return NULL;
  }
  for (size_t idx = 0; idx < size; idx++) {
    flags[idx] = ((pc_bind_t *)vec_get(env->entries, idx))->assigned;
  }
  return flags;
}

static void pc_restore(pc_env_t *env, int *flags, size_t size) {
  if (!flags) {
    return;
  }
  for (size_t idx = 0; idx < size && idx < vec_get_size(env->entries); idx++) {
    ((pc_bind_t *)vec_get(env->entries, idx))->assigned = flags[idx];
  }
}

static void pc_merge(pc_env_t *env, int *then_flags, size_t then_size) {
  if (!then_flags) {
    return;
  }
  for (size_t idx = 0; idx < then_size && idx < vec_get_size(env->entries);
       idx++) {
    pc_bind_t *entry = (pc_bind_t *)vec_get(env->entries, idx);
    entry->assigned = entry->assigned && then_flags[idx];
  }
}

/* fixpoint 表函数匹配（display 优先、结构化键回退）：无体 func 前向
   声明的完备性验证通道——模块级 func 定义名挂 $f$N id 叶（synthetic），
   树上按名匹配失效，display/key 保留了用户名。 */
static bool pc_fixpoint_has_func(pc_env_t *env, const char *text, size_t len) {
  sema_fixpoint_t *fp = &env->ctx->sema->fixpoint;
  if (!fp->funcs) {
    return false;
  }
  for (size_t idx = 0; idx < vec_get_size(fp->funcs); idx++) {
    sema_fixpoint_func_t *func =
        (sema_fixpoint_func_t *)vec_get(fp->funcs, idx);
    if ((func->display && strlen(func->display) == len &&
         memcmp(func->display, text, len) == 0) ||
        (func->key && strlen(func->key) == len &&
         memcmp(func->key, text, len) == 0)) {
      return true;
    }
  }
  return false;
}

/* ---- 生命周期 TDZ 三层规则（白皮书 §3.15.5a） ----
   层1 调用点豁免：N5 退化形 var a: T = undefined; T::__init__(a.&, ...)
   的钩子调用第一实参是 TDZ 绑定取址——钩子完成到位构造，先置位再走
   实参。常规代码的 TDZ 取址在 check-1 用户源码面已报（T12-修②），
   豁免实际只服务退化产物与手写退化同形钩子调用。
   层2 钩子体字段 TDZ：__init__/__init_copy__（指针 self）帧内 self
   全字段 TDZ——复合条目 "self.<field>"（kind_tag=FIELD 标记）登记
   进帧表；读未赋字段经 binary '.' 读检查报错、纯 '=' 写置位（复合
   赋值隐含读取不置位，走读检查）；self 整体取址/传参只消费 self 名
   （assigned 形参条目），天然不受限。__assign__/__dispose__ 无字段
   TDZ（尾段判定天然排除）。帧内既有 if/else 交集合流、循环快照
   恢复机制按帧 vec 下标运作，字段条目自动获得同粒度路径敏感。
   层3 退出检查：钩子帧退出时全部字段条目须离开 TDZ（终态=全控制
   流合流后态；提前 return 路径与既有 var DFA 同粒度，后续批收紧）。 */

/* fixpoint 表函数 id（树上 $f$N 名字叶 → 条目；借用，sema 生命周期
   内有效）。 */
static sema_fixpoint_func_t *
pc_fixpoint_func_by_id(pc_env_t *env, const char *text, size_t len) {
  sema_fixpoint_t *fp = &env->ctx->sema->fixpoint;
  if (!fp->funcs) {
    return NULL;
  }
  for (size_t idx = 0; idx < vec_get_size(fp->funcs); idx++) {
    sema_fixpoint_func_t *func =
        (sema_fixpoint_func_t *)vec_get(fp->funcs, idx);
    if (func->id && strlen(func->id) == len &&
        memcmp(func->id, text, len) == 0) {
      return func;
    }
  }
  return NULL;
}

static pc_struct_def_t *
pc_struct_find(pc_env_t *env, const char *text, size_t len) {
  for (size_t idx = 0; idx < vec_get_size(env->struct_defs); idx++) {
    pc_struct_def_t *def = (pc_struct_def_t *)vec_get(env->struct_defs, idx);
    if (def->len == len && memcmp(def->text, text, len) == 0) {
      return def;
    }
  }
  return NULL;
}

/* 复合条目文本匹配（base '.' field 全等）。 */
static bool pc_text_is_dotted(const pc_bind_t *entry,
                              const char *base,
                              size_t base_len,
                              const char *field,
                              size_t field_len) {
  return entry->len == base_len + 1 + field_len &&
         memcmp(entry->text, base, base_len) == 0 &&
         entry->text[base_len] == '.' &&
         memcmp(entry->text + base_len + 1, field, field_len) == 0;
}

static pc_bind_t *pc_hook_field_find(pc_env_t *env,
                                     const char *base,
                                     size_t base_len,
                                     const char *field,
                                     size_t field_len) {
  for (size_t idx = vec_get_size(env->entries); idx > 0; idx--) {
    pc_bind_t *entry = (pc_bind_t *)vec_get(env->entries, idx - 1);
    if (entry->kind_tag == CLUX_NODE_FIELD &&
        pc_text_is_dotted(entry, base, base_len, field, field_len)) {
      return entry;
    }
  }
  return NULL;
}

/* 钩子帧字段条目登记：self.<field> 复合名投 pass arena（查询键），
   kind_tag=FIELD 标记供读检查/退出检查识别。 */
static void pc_hook_bind_fields(pc_env_t *env,
                                pc_struct_def_t *def,
                                const char *self_text,
                                size_t self_len) {
  for (size_t idx = 0; idx < vec_get_size(def->fields); idx++) {
    pc_field_name_t *field = (pc_field_name_t *)vec_get(def->fields, idx);
    size_t len = self_len + 1 + field->len;
    char *owned = pass_arena_alloc(env->ctx->arena, len);
    if (!owned) {
      env->oom = 1;
      return;
    }
    memcpy(owned, self_text, self_len);
    owned[self_len] = '.';
    memcpy(owned + self_len + 1, field->text, field->len);
    pc_bind_name(
        env, env->entries, owned, len, 0, 0, PC_CHAN_VALUE, CLUX_NODE_FIELD, 0);
  }
}

/* binary '.' 节点的字段访问形态拆解：base 名叶 + right 名叶（字段名）。
   5.17 泛化：不再限定钩子帧 self——FIELD 条目（self.<field> 钩子帧 /
   out *T 形参 p.<field> 义务通道）统一经 pc_hook_field_find 精确匹配，
   帧内无 FIELD 条目时天然无操作。命中回传两段文本，返回 1。 */
static int pc_field_member_split(node_t *node,
                                 const char **out_base,
                                 size_t *out_base_len,
                                 const char **out_field,
                                 size_t *out_field_len) {
  if (node_get_kind(node) != CLUX_NODE_EXPR_BINARY) {
    return 0;
  }
  node_t *symbol = binary_node_get_symbol(node);
  if (!symbol || !location_is(node_get_location(symbol), ".")) {
    return 0;
  }
  node_t *base = binary_node_get_left(node);
  node_t *field = binary_node_get_right(node);
  if (!pc_is_name_leaf(base) || !pc_is_name_leaf(field)) {
    return 0;
  }
  /* 不拒绝合成名叶：合成钩子体（②d pa_hook_synth_method）与 ②e 平铺
     进用户 __init__ 前部的合成字段赋值同为合法检查目标，且 base/字段
     名均有精确 memcmp 判据，synthetic 标记本身无判据价值。 */
  const location_t *bloc = node_get_location(base);
  const char *btext = NULL;
  size_t blen = 0;
  if (!pc_name_text(bloc, &btext, &blen)) {
    return 0;
  }
  const location_t *floc = node_get_location(field);
  const char *ftext = NULL;
  size_t flen = 0;
  if (!pc_name_text(floc, &ftext, &flen)) {
    return 0;
  }
  *out_base = btext;
  *out_base_len = blen;
  *out_field = ftext;
  *out_field_len = flen;
  return 1;
}

/* 层2 读检查：帧内 <base>.<field> 读取命中未赋 FIELD 条目即报
   （字段名叶 loc 精确指位；5.17.1 规则10 义务通道同款）。 */
static void pc_hook_field_read(pc_env_t *env, node_t *node) {
  const char *btext = NULL;
  size_t blen = 0;
  const char *ftext = NULL;
  size_t flen = 0;
  if (!pc_field_member_split(node, &btext, &blen, &ftext, &flen)) {
    return;
  }
  pc_bind_t *hit = pc_hook_field_find(env, btext, blen, ftext, flen);
  if (hit && !hit->assigned) {
    node_t *field = binary_node_get_right(node);
    clux_context_diag(env->ctx->engine,
                      CLUX_DIAG_ERROR,
                      node_get_location(field),
                      "use before assignment '%.*s.%.*s'",
                      (int)blen,
                      btext,
                      (int)flen,
                      ftext);
    env->failed = 1;
  }
}

/* 层2 写置位：纯 '=' 目标 self.<field> 先置位（与 name-form 协议
   同构：先置位再求值左侧，复合赋值 += 等隐含读取由调用方判符号
   不走此通道——walk 左侧时读检查生效）。 */
static void pc_hook_field_mark(pc_env_t *env, node_t *left) {
  const char *btext = NULL;
  size_t blen = 0;
  const char *ftext = NULL;
  size_t flen = 0;
  if (!pc_field_member_split(left, &btext, &blen, &ftext, &flen)) {
    return;
  }
  pc_bind_t *hit = pc_hook_field_find(env, btext, blen, ftext, flen);
  if (hit) {
    hit->assigned = 1;
  }
}

/* ---- out 指针与 TDZ 类型化（5.17，US202612080001 批C-1）----
   帧状态机：*out T 形参 assigned=0 入帧（out_pending），out_param 位
   标记通道；履行（p.* = v）置位，转传置位由批C-3 签名清除落点承担。
   all-paths 履行复用既有确定性赋值框架（snapshot/restore/merge 按
   帧表下标运作，out 条目自动获得路径敏感）。义务通道 out *T：字段级
   TDZ 复用钩子帧 FIELD 条目机制，宿主表记录帧退出终态校验依据。 */

/* 类型表达式前缀修饰符叶判定（*T/out T/const T 等）：左无操作数形态，
   symbol 叶 loc 全等匹配。 */
static bool pc_type_prefix_is(node_t *node, const char *op) {
  if (!node || node_get_kind(node) != CLUX_NODE_EXPR_BINARY ||
      binary_node_get_left(node)) {
    return false;
  }
  node_t *symbol = binary_node_get_symbol(node);
  return symbol && location_is(node_get_location(symbol), op);
}

/* *out T（out 在内）：整体通道——指向整体未初始化 T，必写且写前禁读
   （must-init 履行态由帧表 assigned 承载）。 */
static bool pc_param_type_is_out_ptr(node_t *ptype) {
  return pc_type_prefix_is(ptype, "*") &&
         pc_type_prefix_is(binary_node_get_right(ptype), "out");
}

/* *out const T：整体通道 + const 时序门（5.17.1 规则3）——前缀链
   *→out→const，首履行即 const 锁定点。 */
static bool pc_param_type_is_out_const_ptr(node_t *ptype) {
  if (!pc_param_type_is_out_ptr(ptype)) {
    return false;
  }
  node_t *inner = binary_node_get_right(ptype);
  return pc_type_prefix_is(binary_node_get_right(inner), "const");
}

/* out *T（out 在外）：义务通道——指向字段级 TDZ 对象；T 为 base 名叶
   （struct/class 名，字段表查询键），命中回传文本，返回真。 */
static bool pc_param_type_is_ptr_out(node_t *ptype,
                                     const char **out_base,
                                     size_t *out_base_len) {
  if (!pc_type_prefix_is(ptype, "out")) {
    return false;
  }
  node_t *inner = binary_node_get_right(ptype);
  if (!pc_type_prefix_is(inner, "*")) {
    return false;
  }
  node_t *base = binary_node_get_right(inner);
  if (!pc_is_name_leaf(base)) {
    return false;
  }
  return pc_name_text(node_get_location(base), out_base, out_base_len);
}

/* out 通道宿主（帧级）：must-init 宿主（*out T 形参，entry 非空）与
   字段 TDZ 宿主（钩子帧 self / out *T 形参，prefix 匹配 FIELD 条目）。
   帧退出终态校验依据（规则5 全路径合流后态 / 规则10 全字段消除）。 */
typedef struct {
  pc_bind_t *entry;      /* must-init 宿主条目；字段宿主为 NULL */
  const location_t *loc; /* 形参名字 loc（must-init 诊断指位） */
  const char *prefix;    /* 字段宿主前缀文本（FIELD 条目匹配键） */
  size_t prefix_len;
  const char *label; /* 字段宿主诊断 label 文本 */
  size_t label_len;
} pc_out_host_t;

static void pc_out_host_push(pc_env_t *env,
                             vec_t *hosts,
                             pc_bind_t *entry,
                             const location_t *loc,
                             const char *prefix,
                             size_t prefix_len,
                             const char *label,
                             size_t label_len) {
  pc_out_host_t *host = pass_arena_alloc(env->ctx->arena, sizeof(*host));
  if (!host) {
    env->oom = 1;
    return;
  }
  host->entry = entry;
  host->loc = loc;
  host->prefix = prefix;
  host->prefix_len = prefix_len;
  host->label = label;
  host->label_len = label_len;
  vec_push(hosts, host);
}

/* *out 履行（规则4 封闭集）：纯 '=' 且目标为 p.*（后缀一元 deref，
   base 名叶）→ 置位。先置位再求值左侧，目标求值不再误报读检查；
   复合赋值不置位——隐含读取走 pc_out_deref_read 报错。
   C-4 扩展①（规则3 时序门）：*out const T 的首履行即 const 锁定点，
   已履行再赋值违约（5.17.3 场景4）。
   C-4 扩展②（规则11，用例7）：p.* 整体赋值 = 构造语义——目标无旧值
   可析构，全字段一并出生，p.<field> 前缀 FIELD 条目（钩子帧 self /
   out *T 义务通道）全量置位消除字段级 TDZ。普通局部（无 FIELD 条目）
   前缀扫描天然 no-op，无误消除。 */
static void pc_out_deref_fulfill(pc_env_t *env, node_t *left) {
  if (node_get_kind(left) != CLUX_NODE_EXPR_BINARY ||
      binary_node_get_right(left)) {
    return;
  }
  node_t *symbol = binary_node_get_symbol(left);
  if (!symbol || !location_is(node_get_location(symbol), ".*")) {
    return;
  }
  node_t *base = binary_node_get_left(left);
  if (!pc_is_name_leaf(base)) {
    return;
  }
  const location_t *loc = node_get_location(base);
  const char *text = NULL;
  size_t len = 0;
  if (!pc_name_text(loc, &text, &len)) {
    return;
  }
  pc_bind_t *hit = pc_find(env->entries, text, len);
  if (hit && hit->out_param) {
    if (hit->assigned && hit->out_const) {
      clux_context_diag(env->ctx->engine,
                        CLUX_DIAG_ERROR,
                        node_get_location(left),
                        "cannot assign to const target after "
                        "initialization");
      env->failed = 1;
      return;
    }
    hit->assigned = 1;
  }
  /* 整体赋值消除全部字段 TDZ：复合键 <base>.<field> 前缀匹配（FIELD
     条目一层复合键，宿主精确命中——entry[len]=='.' 排除同前缀名）。 */
  for (size_t idx = 0; idx < vec_get_size(env->entries); idx++) {
    pc_bind_t *entry = (pc_bind_t *)vec_get(env->entries, idx);
    if (entry->kind_tag == CLUX_NODE_FIELD && entry->len > len + 1 &&
        memcmp(entry->text, text, len) == 0 && entry->text[len] == '.') {
      entry->assigned = 1;
    }
  }
}

/* *out 解引用读检查（规则4 写前禁读）：p.* 读时宿主条目未履行即报
   （5.17.3 异常场景2 文案）。履行后视作 *T 可读（规则7 帧内降级，
   类型不变，仅帧内 DFA 状态迁移）。 */
static void pc_out_deref_read(pc_env_t *env, node_t *node) {
  node_t *base = binary_node_get_left(node);
  if (!pc_is_name_leaf(base)) {
    return;
  }
  const location_t *loc = node_get_location(base);
  const char *text = NULL;
  size_t len = 0;
  if (!pc_name_text(loc, &text, &len)) {
    return;
  }
  pc_bind_t *hit = pc_find(env->entries, text, len);
  if (hit && hit->out_param && !hit->assigned) {
    clux_context_diag(env->ctx->engine,
                      CLUX_DIAG_ERROR,
                      node_get_location(node),
                      "cannot read *out target before initialization");
    env->failed = 1;
  }
}

/* 层2 钩子帧判定：声明名 $f$N id 经 fixpoint key 尾段 ∈
   {__init__, __init_copy__}（排除 __dispose__）+ struct 字段表命中 +
   首参 TYPE 槽首字符 '*' 或 "out *" 前缀（指针 self 到位构造形态，
   与 N5 退化通道同界；批D 后构造钩子源级 self 为 out *T）。
   命中回传 self 名与 key 尾段（方法名，借用），返回字段表。 */
static pc_struct_def_t *pc_hook_frame_info(pc_env_t *env,
                                           node_t *decl,
                                           const char **out_self,
                                           size_t *out_self_len,
                                           const char **out_method) {
  *out_self = NULL;
  *out_self_len = 0;
  *out_method = NULL;
  node_t *name_node = func_decl_node_get_name(decl);
  if (!pc_is_name_leaf(name_node)) {
    return NULL;
  }
  const location_t *loc = node_get_location(name_node);
  const char *text = NULL;
  size_t len = 0;
  if (!pc_name_text(loc, &text, &len) || !pc_text_has_dollar(text, len)) {
    return NULL;
  }
  sema_fixpoint_func_t *fn = pc_fixpoint_func_by_id(env, text, len);
  if (!fn || !fn->key) {
    return NULL;
  }
  const char *dot = strrchr(fn->key, '.');
  if (!dot) {
    return NULL;
  }
  const char *tail = dot + 1;
  if (strcmp(tail, "__init__") != 0 && strcmp(tail, "__init_copy__") != 0) {
    return NULL;
  }
  pc_struct_def_t *def = pc_struct_find(env, fn->key, (size_t)(dot - fn->key));
  if (!def) {
    return NULL;
  }
  node_t *params = func_decl_node_get_params(decl);
  node_t *param = params ? func_params_node_get_param(params, 0) : NULL;
  node_t *ptype = param ? func_param_node_get_type(param) : NULL;
  node_t *pname = param ? func_param_node_get_name(param) : NULL;
  const location_t *tloc = ptype ? node_get_location(ptype) : NULL;
  const char *ttext = NULL;
  size_t tlen = 0;
  if (!pname || !pc_is_name_leaf(pname) || !tloc ||
      !pc_name_text(tloc, &ttext, &tlen) || tlen == 0 ||
      (ttext[0] != '*' && !(tlen >= 5 && memcmp(ttext, "out *", 5) == 0))) {
    return NULL;
  }
  const location_t *sloc = node_get_location(pname);
  const char *stext = NULL;
  size_t slen = 0;
  if (!pc_name_text(sloc, &stext, &slen)) {
    return NULL;
  }
  *out_self = stext;
  *out_self_len = slen;
  *out_method = tail;
  return def;
}

/* 层1 调用点豁免：钩子调用（callee $f$N id → fixpoint key 尾段 ∈
   {__init__, __init_copy__}）首实参 .& 包裹名字叶 → 目标绑定经钩子
   完成到位构造，先置位（其自身消费与后续读取均按已赋）。仅帧表
   条目（模块级调用 entries==module，同样覆盖）。
   #438 扩展：$copy$T/$assign$T 合成体直名形态（模块级合成函数，
   无 $f$N id 间接层）同款首实参置位——copy 构造目标 /
   assign 改写后的原赋值目标。 */
static void pc_hook_call_mark_self(pc_env_t *env, node_t *call) {
  node_t *callee = call_node_get_callee(call);
  if (!pc_is_name_leaf(callee)) {
    return;
  }
  const location_t *loc = node_get_location(callee);
  const char *text = NULL;
  size_t len = 0;
  if (!pc_name_text(loc, &text, &len) || !pc_text_has_dollar(text, len)) {
    return;
  }
  if (!(len >= 6 && memcmp(text, "$copy$", 6) == 0) &&
      !(len >= 8 && memcmp(text, "$assign$", 8) == 0)) {
    sema_fixpoint_func_t *fn = pc_fixpoint_func_by_id(env, text, len);
    if (!fn || !fn->key) {
      return;
    }
    const char *dot = strrchr(fn->key, '.');
    const char *tail = dot ? dot + 1 : NULL;
    if (!tail ||
        (strcmp(tail, "__init__") != 0 && strcmp(tail, "__init_copy__") != 0)) {
      return;
    }
  }
  node_t *arg0 = call_node_get_arg(call, 0);
  if (!arg0 || node_get_kind(arg0) != CLUX_NODE_EXPR_BINARY ||
      binary_node_get_right(arg0)) {
    return;
  }
  node_t *symbol = binary_node_get_symbol(arg0);
  if (!symbol || !location_is(node_get_location(symbol), ".&")) {
    return;
  }
  node_t *base = binary_node_get_left(arg0);
  if (!pc_is_name_leaf(base)) {
    return;
  }
  const location_t *bloc = node_get_location(base);
  const char *btext = NULL;
  size_t blen = 0;
  if (!pc_name_text(bloc, &btext, &blen) || pc_text_has_dollar(btext, blen)) {
    return; /* $ 前缀合成名（$tmp$init$N）本就豁免 */
  }
  pc_bind_t *hit = pc_find(env->entries, btext, blen);
  if (hit && !hit->is_type) {
    hit->assigned = 1;
  }
}

/* C-2 tdz-to-plain-ptr（5.17.3 场景3）：#out(tdz) 传 plain *T 形参拦截。
   check-1 兼容四向表按类型驱动放行 *T→*T（#out 重写门加冕后判等匹配），
   "目标已初始化"这一状态约束由本层承载：#out 操作数名字仍 TDZ（未
   assigned 且非 *out 形参——后者是义务通道）时，其地址进 plain 通道后
   callee 侧无义务回写，TDZ 约束被绕过，签名级拒绝。 */
/* 调用点 callee 定义名提取（C-2）：两形态——直接名字叶（帧内局部
   函数等未退化路径）；闭包协议调用形态 `$f$N.$callee`（N2 退化后
   模块级函数调用，定义名挂 fixpoint id 叶，left 即定义 id）。 */
static bool pc_callee_def_name(node_t *callee, const char **text, size_t *len) {
  if (pc_is_name_leaf(callee)) {
    return pc_name_text(node_get_location(callee), text, len);
  }
  if (callee && node_get_kind(callee) == CLUX_NODE_EXPR_BINARY) {
    node_t *left = binary_node_get_left(callee);
    node_t *symbol = binary_node_get_symbol(callee);
    node_t *right = binary_node_get_right(callee);
    if (pc_is_name_leaf(left) && pc_is_name_leaf(symbol) &&
        pc_is_name_leaf(right) && location_is(node_get_location(symbol), ".") &&
        location_is(node_get_location(right), "$callee")) {
      return pc_name_text(node_get_location(left), text, len);
    }
  }
  return false;
}

/* *out 形参实参目标叶提取（C-3 签名清除/转传履行，5.17.1 规则4/9）：
   三形态——x.&（取址轨，postfix binary）；#out(x)（委托轨，内建）；
   裸名字叶（转传轨，实参即指针值本身）。命中回传目标叶，bare 回传
   是否裸名形态（签名清除只认取址/委托两轨——裸名仅转传履行合法，
   普通值裸传是类型层错误，不在此置位）。 */
static node_t *pc_out_arg_target(node_t *arg, int *bare) {
  *bare = 0;
  if (!arg) {
    return NULL;
  }
  if (pc_is_name_leaf(arg)) {
    *bare = 1;
    return arg;
  }
  if (node_get_kind(arg) == CLUX_NODE_EXPR_BINARY &&
      !binary_node_get_right(arg)) {
    node_t *symbol = binary_node_get_symbol(arg);
    node_t *base = binary_node_get_left(arg);
    if (symbol && location_is(node_get_location(symbol), ".&") &&
        pc_is_name_leaf(base)) {
      return base;
    }
    return NULL;
  }
  if (node_get_kind(arg) == CLUX_NODE_EXPR_BUILTIN &&
      builtin_node_get_arg_count(arg) == 1) {
    node_t *bname = builtin_node_get_name(arg);
    node_t *operand = builtin_node_get_arg(arg, 0);
    if (bname && location_is(node_get_location(bname), "out") &&
        pc_is_name_leaf(operand)) {
      return operand;
    }
  }
  return NULL;
}

/* 复合字段路径文本重建（批D）：沿名字叶 + '.' 二元链自底向上拼接
   "a.b.c"——N5 合成 $copy$ 体内的 self.f.& 等复合目标 loc 为引用拷贝
   不可靠，必须沿 AST 结构链重建。文本经 pass_arena 分配，回传指针。 */
static bool pc_field_path_build(pc_env_t *env,
                                node_t *node,
                                char **out_text,
                                size_t *out_len) {
  const char *text = NULL;
  size_t len = 0;
  *out_text = NULL;
  *out_len = 0;
  if (pc_is_name_leaf(node)) {
    if (!pc_name_text(node_get_location(node), &text, &len)) {
      return false;
    }
    char *buf = pass_arena_alloc(env->ctx->arena, len + 1);
    if (!buf) {
      env->oom = 1;
      return false;
    }
    memcpy(buf, text, len);
    buf[len] = 0;
    *out_text = buf;
    *out_len = len;
    return true;
  }
  if (node && node_get_kind(node) == CLUX_NODE_EXPR_BINARY) {
    node_t *left = binary_node_get_left(node);
    node_t *symbol = binary_node_get_symbol(node);
    node_t *right = binary_node_get_right(node);
    char *ltext = NULL;
    size_t llen = 0;
    if (!left || !right || !symbol ||
        !location_is(node_get_location(symbol), ".") || !pc_is_name_leaf(right)) {
      return false;
    }
    if (!pc_field_path_build(env, left, &ltext, &llen)) {
      return false;
    }
    if (!pc_name_text(node_get_location(right), &text, &len)) {
      return false;
    }
    char *buf = pass_arena_alloc(env->ctx->arena, llen + 1 + len + 1);
    if (!buf) {
      env->oom = 1;
      return false;
    }
    memcpy(buf, ltext, llen);
    buf[llen] = '.';
    memcpy(buf + llen + 1, text, len);
    buf[llen + 1 + len] = 0;
    *out_text = buf;
    *out_len = llen + 1 + len;
    return true;
  }
  return false;
}

/* out *T 实参目标 FIELD 条目消除（批D，C-3 勘误③）：构造义务转交
   callee，调用点消除目标前缀 p.<field> FIELD 条目——帧退出终态校验
   不误报。四轨目标：x.&（整体取址）/ #out(x)（委托）/ 裸名（转传，
   只清 FIELD 条目——义务通道整对象入帧即 assigned）；复合字段目标
   x.f.&（N5 $copy$ 体内递归直调）按重建文本精确/前缀消除。 */
static void pc_out_ptr_target_clear(pc_env_t *env, node_t *arg) {
  int bare = 0;
  node_t *leaf = pc_out_arg_target(arg, &bare);
  const char *text = NULL;
  size_t len = 0;
  if (leaf) {
    if (!pc_name_text(node_get_location(leaf), &text, &len) ||
        pc_text_has_dollar(text, len)) {
      return;
    }
  } else {
    /* 复合字段取址轨：x.f.&（.& 的 base 为名字叶+'.' 二元链）。 */
    char *built = NULL;
    node_t *symbol = NULL;
    if (!arg || node_get_kind(arg) != CLUX_NODE_EXPR_BINARY ||
        binary_node_get_right(arg)) {
      return;
    }
    symbol = binary_node_get_symbol(arg);
    if (!symbol || !location_is(node_get_location(symbol), ".&") ||
        !pc_field_path_build(env, binary_node_get_left(arg), &built, &len) ||
        pc_text_has_dollar(built, len)) {
      return;
    }
    text = built;
  }
  for (size_t eidx = 0; eidx < vec_get_size(env->entries); eidx++) {
    pc_bind_t *entry = (pc_bind_t *)vec_get(env->entries, eidx);
    if (entry->kind_tag != CLUX_NODE_FIELD || entry->assigned) {
      continue;
    }
    if ((entry->len == len && memcmp(entry->text, text, len) == 0) ||
        (entry->len > len + 1 && memcmp(entry->text, text, len) == 0 &&
         entry->text[len] == '.')) {
      entry->assigned = 1;
    }
  }
  if (!bare) {
    /* 取址/委托轨：callee 签名承诺到位构造，整对象同 *out 签名
       清除置位（义务通道条目本就 assigned=1，此处置位覆盖普通
       TDZ 局部目标）。 */
    pc_bind_t *target = pc_find(env->entries, text, len);
    if (target && !target->is_type) {
      target->assigned = 1;
    }
  }
}

static void pc_out_call_guard(pc_env_t *env, node_t *call) {
  node_t *callee = call_node_get_callee(call);
  const char *text = NULL;
  size_t len = 0;
  if (!pc_callee_def_name(callee, &text, &len)) {
    return;
  }
  /* 两形态皆可达成：STMT_FUNC（chan=FUNC，decl=func_decl 本体）与 N2
     退化后的 STMT_VAR（chan=VALUE，decl=初始化器闭包 EXPR_FUNC_DECL）。
     判定统一收敛到 decl kind，帧内条目缺 decl 时回落模块表。 */
  pc_bind_t *fn = pc_find(env->entries, text, len);
  if (!fn || !fn->decl || node_get_kind(fn->decl) != CLUX_NODE_EXPR_FUNC_DECL) {
    pc_bind_t *mod_fn = pc_find(env->module, text, len);
    if (mod_fn && mod_fn->decl &&
        node_get_kind(mod_fn->decl) == CLUX_NODE_EXPR_FUNC_DECL) {
      fn = mod_fn;
    }
  }
  if (!fn || !fn->decl || node_get_kind(fn->decl) != CLUX_NODE_EXPR_FUNC_DECL) {
    return;
  }
  node_t *params = func_decl_node_get_params(fn->decl);
  if (!params || node_get_kind(params) != CLUX_NODE_FUNC_PARAMS) {
    return;
  }
  size_t pcount = func_params_node_get_param_count(params);
  if (pcount != call_node_get_arg_count(call)) {
    return; /* 签名不守恒（默认值等）非本层职责 */
  }
  for (size_t idx = 0; idx < pcount; idx++) {
    node_t *param = func_params_node_get_param(params, idx);
    if (!param || node_get_kind(param) != CLUX_NODE_FUNC_PARAM) {
      continue;
    }
    node_t *ptype = func_param_node_get_type(param);
    node_t *arg = call_node_get_arg(call, idx);
    /* C-3 签名清除 + 转传履行（5.17.1 规则4/9，用例2）：形参 *out T 时
       调用点无条件置位目标（实参 walk 前执行——x.& 的 left 叶消费检查
       到时已见 assigned=1，天然无报错，无需豁免机制）。三轨分派：
       取址/委托（x.& 与 #out(x)）对帧内普通 TDZ 条目置位（签名清除，
       只看签名零函数体回溯）；裸名仅当 target 自身是 *out 形参（out_param）
       时置位（转传履行）——普通值裸传 *out 是类型层错误，不在此置位。
       模块表条目不动（帧内执行不改模块时序，同 pc_assign_target 原则）。 */
    /* 批D（C-3 勘误③）：out *T 义务通道形参——实参目标的构造义务转交
       callee，调用点消除其 FIELD 条目（帧退出终态校验不误报），支撑
       $copy$T(self: out *T) 钩子帧体内转传与 self.f.& 复合字段递归
       直调。 */
    {
      const char *po_base = NULL;
      size_t po_base_len = 0;
      if (pc_param_type_is_ptr_out(ptype, &po_base, &po_base_len)) {
        pc_out_ptr_target_clear(env, arg);
        continue;
      }
    }
    if (pc_param_type_is_out_ptr(ptype)) {
      int bare = 0;
      node_t *leaf = pc_out_arg_target(arg, &bare);
      if (leaf && pc_name_text(node_get_location(leaf), &text, &len) &&
          !pc_text_has_dollar(text, len)) {
        pc_bind_t *target = pc_find(env->entries, text, len);
        if (target && !target->is_type && (target->out_param || !bare)) {
          target->assigned = 1;
        }
      }
      continue;
    }
    /* plain 指针形参：*T 且非 *out T（义务通道放行）。 */
    if (!pc_type_prefix_is(ptype, "*")) {
      continue;
    }
    if (!arg || node_get_kind(arg) != CLUX_NODE_EXPR_BUILTIN ||
        builtin_node_get_arg_count(arg) != 1) {
      continue;
    }
    node_t *bname = builtin_node_get_name(arg);
    if (!bname || !location_is(node_get_location(bname), "out")) {
      continue;
    }
    node_t *operand = builtin_node_get_arg(arg, 0);
    if (!pc_is_name_leaf(operand) ||
        !pc_name_text(node_get_location(operand), &text, &len) ||
        pc_text_has_dollar(text, len)) {
      continue;
    }
    pc_bind_t *target = pc_find(env->entries, text, len);
    int from_module = 0;
    if (!target && env->in_frame) {
      target = pc_find(env->module, text, len);
      from_module = 1;
    }
    if (target && !target->is_type && !from_module && !target->assigned &&
        !target->out_param) {
      clux_context_diag(env->ctx->engine,
                        CLUX_DIAG_ERROR,
                        node_get_location(operand),
                        "cannot pass address of uninitialized value '%.*s' "
                        "to *T parameter (expected *out T)",
                        (int)len,
                        text);
      env->failed = 1;
    }
  }
}

static void pc_walk_value(pc_env_t *env, node_t *node);
static void pc_walk_type(pc_env_t *env, node_t *node);
static void pc_walk_stmt(pc_env_t *env, node_t *stmt);
static void pc_walk_func_decl(pc_env_t *env, node_t *decl);

/* 值位置表达式 walk：名字叶做引用检查；短路 (`&&`/`||`) 右侧与三元
   两臂赋值不提升（快照-求值-恢复，与旧 check 表达式级策略同构）。 */
static void pc_walk_value(pc_env_t *env, node_t *node) {
  if (!node) {
    return;
  }
  switch (node_get_kind(node)) {
  case CLUX_NODE_SYMBOL:
  case CLUX_NODE_LITERAL_IDENTIFIER:
    if (pc_is_name_leaf(node)) {
      pc_reference(env, node);
    }
    return;
  case CLUX_NODE_LITERAL_UNDEFINED:
  case CLUX_NODE_LITERAL_STRING:
  case CLUX_NODE_LITERAL_CHARACTER:
  case CLUX_NODE_LITERAL_NUMERIC:
  case CLUX_NODE_LITERAL_BOOLEAN:
  case CLUX_NODE_SOURCE_TEXT:
    return;
  case CLUX_NODE_EXPR_ASSIGN: {
    node_t *left = assign_node_get_left(node);
    node_t *symbol = assign_node_get_symbol(node);
    if (symbol && location_is(node_get_location(symbol), "=")) {
      /* 层2 写置位 + *out 履行：纯 '=' 的目标先置位；复合赋值
         （+= 等隐含读取）不置位——走下方 walk 左侧读检查报错。 */
      pc_hook_field_mark(env, left);
      pc_out_deref_fulfill(env, left);
    }
    pc_assign_target(env, left);
    pc_walk_value(env, left);
    pc_walk_value(env, assign_node_get_value(node));
    return;
  }
  case CLUX_NODE_EXPR_BINARY: {
    node_t *symbol = binary_node_get_symbol(node);
    if (symbol && (location_is(node_get_location(symbol), "&&") ||
                   location_is(node_get_location(symbol), "||"))) {
      pc_walk_value(env, binary_node_get_left(node));
      size_t rhs_size = 0;
      int *rhs_flags = pc_snapshot(env, &rhs_size);
      pc_walk_value(env, binary_node_get_right(node));
      pc_restore(env, rhs_flags, rhs_size);
      return;
    }
    /* `.`/`::`/`is` 右侧恒为成员名/判别名叶子，不按名字解析（旧
       check_field_value/check_member_value/is 通道语义）；left 正常
       消费。`as` 右侧走类型名（模块表/内建白名单可解析），`.&` 等
       后缀一元 right==NULL 天然无影响。层2：钩子帧 self.<field> 的
       未赋读取在 `.` 分支报错（`::`/`is` 不是字段访问）。 */
    if (symbol && location_is(node_get_location(symbol), ".")) {
      pc_hook_field_read(env, node);
      pc_walk_value(env, binary_node_get_left(node));
      return;
    }
    /* p.* 解引用读（后缀一元 right==NULL）：*out 目标写前禁读；履行
       后视作 *T（规则7 帧内状态机），`.&` 等其余后缀一元天然不进。 */
    if (symbol && location_is(node_get_location(symbol), ".*") &&
        !binary_node_get_right(node)) {
      pc_out_deref_read(env, node);
      pc_walk_value(env, binary_node_get_left(node));
      return;
    }
    if (symbol && (location_is(node_get_location(symbol), "::") ||
                   location_is(node_get_location(symbol), "is"))) {
      pc_walk_value(env, binary_node_get_left(node));
      return;
    }
    pc_walk_value(env, binary_node_get_left(node));
    pc_walk_value(env, binary_node_get_right(node));
    return;
  }
  case CLUX_NODE_EXPR_TERNARY: {
    pc_walk_value(env, ternary_node_get_condition(node));
    size_t then_size = 0;
    int *then_flags = pc_snapshot(env, &then_size);
    pc_walk_value(env, ternary_node_get_then(node));
    pc_restore(env, then_flags, then_size);
    size_t else_size = 0;
    int *else_flags = pc_snapshot(env, &else_size);
    pc_walk_value(env, ternary_node_get_else(node));
    pc_restore(env, else_flags, else_size);
    return;
  }
  case CLUX_NODE_EXPR_CALL: {
    pc_walk_value(env, call_node_get_callee(node));
    /* 层1 调用点豁免须在实参 walk 前置位：退化形首实参 x.& 的
       left 名字叶 walk 会先经 pc_reference 报 use before
       assignment，先置位豁免才生效。 */
    pc_hook_call_mark_self(env, node);
    /* C-2：#out(tdz) 传 plain *T 形参的 tdz-to-plain-ptr 签名级拦截
       （5.17.3 场景3），须在实参 walk 前报（豁免位使其不触发
       use-before-assignment，本守卫是唯一诊断来源）。 */
    pc_out_call_guard(env, node);
    size_t count = call_node_get_arg_count(node);
    for (size_t idx = 0; idx < count; idx++) {
      pc_walk_value(env, call_node_get_arg(node, idx));
    }
    return;
  }
  case CLUX_NODE_EXPR_SUBSCRIPT: {
    pc_walk_value(env, subscript_node_get_base(node));
    size_t count = subscript_node_get_arg_count(node);
    for (size_t idx = 0; idx < count; idx++) {
      pc_walk_value(env, subscript_node_get_arg(node, idx));
    }
    return;
  }
  case CLUX_NODE_EXPR_SLICE:
    pc_walk_value(env, slice_node_get_base(node));
    pc_walk_value(env, slice_node_get_lo(node));
    pc_walk_value(env, slice_node_get_hi(node));
    return;
  case CLUX_NODE_EXPR_GROUP:
    pc_walk_value(env, group_node_get_expr(node));
    return;
  case CLUX_NODE_EXPR_REST:
    pc_walk_value(env, rest_node_get_expr(node));
    return;
  case CLUX_NODE_EXPR_TUPLE: {
    size_t count = tuple_node_get_elem_count(node);
    for (size_t idx = 0; idx < count; idx++) {
      pc_walk_value(env, tuple_node_get_elem(node, idx));
    }
    return;
  }
  case CLUX_NODE_EXPR_CONSTRUCT: {
    pc_walk_type(env, construct_node_get_type(node));
    size_t count = construct_node_get_elem_count(node);
    for (size_t idx = 0; idx < count; idx++) {
      node_t *elem = construct_node_get_elem(node, idx);
      /* CONSTRUCT_FIELD NAME 是字段名（非引用），只走 VALUE。 */
      if (elem && node_get_kind(elem) == CLUX_NODE_EXPR_CONSTRUCT_FIELD) {
        pc_walk_value(env, construct_field_node_get_value(elem));
      } else {
        pc_walk_value(env, elem);
      }
    }
    return;
  }
  case CLUX_NODE_EXPR_BUILTIN: {
    /* NAME 是内建指令名（#typeof 等），非引用。#out(x)（5.17.1
       规则12）名字叶操作数是地址转交非读消费——豁免位置位使其经
       pc_reference 不报 use-before-assignment（TDZ 变量可直接
       委托；成员访问形态 base 是正常消费，不豁免）。 */
    node_t *bname = builtin_node_get_name(node);
    int is_out = bname && location_is(node_get_location(bname), "out") &&
                 builtin_node_get_arg_count(node) == 1 &&
                 pc_is_name_leaf(builtin_node_get_arg(node, 0));
    size_t count = builtin_node_get_arg_count(node);
    for (size_t idx = 0; idx < count; idx++) {
      node_t *arg = builtin_node_get_arg(node, idx);
      if (is_out) {
        env->locate_exempt = 1;
      }
      pc_walk_value(env, arg);
      if (is_out) {
        env->locate_exempt = 0;
      }
    }
    return;
  }
  case CLUX_NODE_EXPR_FUNC_DECL:
    /* 防御：N2 后函数体值位置不应再有匿名函数（退化已搬模块级）；
       剩余形态按匿名函数帧处理。 */
    pc_walk_func_decl(env, node);
    return;
  default:
    return; /* 声明表达式等异常形态：检查期不进（语义期已报） */
  }
}

/* 形参列表类型槽 walk（VALUE 走值通道、跳过 NAME）。 */
static void pc_walk_params(pc_env_t *env, node_t *params) {
  if (!params || node_get_kind(params) != CLUX_NODE_FUNC_PARAMS) {
    return;
  }
  size_t count = func_params_node_get_param_count(params);
  for (size_t idx = 0; idx < count; idx++) {
    node_t *param = func_params_node_get_param(params, idx);
    if (!param || node_get_kind(param) != CLUX_NODE_FUNC_PARAM) {
      continue;
    }
    pc_walk_type(env, func_param_node_get_type(param));
    pc_walk_value(env, func_param_node_get_default(param));
  }
}

/* 捕获表类型槽 walk（FUNC_PARAMS 容错形态与旧通道一致展开）。 */
static void pc_walk_capture_types(pc_env_t *env, node_t *captures) {
  if (!captures) {
    return;
  }
  vec_t *children = node_get_children(captures);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    node_t *child = vec_get(children, idx);
    if (!child) {
      continue;
    }
    if (node_get_kind(child) == CLUX_NODE_FUNC_CAPTURE) {
      pc_walk_type(env, func_capture_node_get_type(child));
    } else if (node_get_kind(child) == CLUX_NODE_FUNC_PARAMS) {
      pc_walk_params(env, child);
    }
  }
}

/* 捕获名注册（帧内可见）+ 消费点检查（捕获即拷贝——按定义点外层
   条目引用检查，复用 pc_reference 的 undeclared/DFA 一体通道）。 */
static void pc_register_captures(pc_env_t *env, node_t *captures) {
  if (!captures) {
    return;
  }
  vec_t *children = node_get_children(captures);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    node_t *child = vec_get(children, idx);
    if (!child) {
      continue;
    }
    if (node_get_kind(child) == CLUX_NODE_FUNC_CAPTURE) {
      node_t *name_node = func_capture_node_get_name(child);
      pc_check_decl_name(env, name_node);
      pc_reference(env, name_node); /* 换帧前按外层表消费点检查 */
      const location_t *loc = node_get_location(name_node);
      const char *text = NULL;
      size_t len = 0;
      if (name_node && pc_name_text(loc, &text, &len) && !env->in_frame) {
        pc_bind_name(env,
                     env->entries,
                     text,
                     len,
                     0,
                     1,
                     PC_CHAN_VALUE,
                     CLUX_NODE_FUNC_CAPTURE,
                     0);
      } else if (name_node && pc_name_text(loc, &text, &len)) {
        pc_bind_name(env,
                     env->entries,
                     text,
                     len,
                     0,
                     1,
                     PC_CHAN_VALUE,
                     CLUX_NODE_FUNC_CAPTURE,
                     0);
      }
    } else if (node_get_kind(child) == CLUX_NODE_FUNC_PARAMS) {
      size_t count = func_params_node_get_param_count(child);
      for (size_t pidx = 0; pidx < count; pidx++) {
        node_t *param = func_params_node_get_param(child, pidx);
        node_t *name_node = func_param_node_get_name(param);
        pc_check_decl_name(env, name_node);
        const location_t *loc = node_get_location(name_node);
        const char *text = NULL;
        size_t len = 0;
        if (name_node && pc_name_text(loc, &text, &len)) {
          pc_bind_name(env,
                       env->entries,
                       text,
                       len,
                       0,
                       1,
                       PC_CHAN_VALUE,
                       CLUX_NODE_FUNC_PARAM,
                       0);
        }
      }
    }
  }
}

/* 类型位置表达式 walk：名字叶引用检查（类型条目不参与 DFA）。 */
static void pc_walk_type(pc_env_t *env, node_t *node) {
  if (!node) {
    return;
  }
  switch (node_get_kind(node)) {
  case CLUX_NODE_SYMBOL:
  case CLUX_NODE_LITERAL_IDENTIFIER:
    if (pc_is_name_leaf(node)) {
      pc_reference(env, node);
    }
    return;
  case CLUX_NODE_EXPR_BINARY:
    /* 复合类型（*T/[]T/const T 等）与限定名：SYMBOL 槽跳过（运算符
       也是 SYMBOL 叶）；'.' 右侧是成员名、'::' 两侧是模块路径——
       均非本模块引用检查面。 */
    pc_walk_type(env, binary_node_get_left(node));
    pc_walk_type(env, binary_node_get_right(node));
    return;
  case CLUX_NODE_EXPR_SUBSCRIPT:
    /* 泛型实例化 T[N]/数组 [N]T 形态。 */
    pc_walk_type(env, subscript_node_get_base(node));
    {
      size_t count = subscript_node_get_arg_count(node);
      for (size_t idx = 0; idx < count; idx++) {
        pc_walk_type(env, subscript_node_get_arg(node, idx));
      }
    }
    return;
  case CLUX_NODE_EXPR_TUPLE: {
    size_t count = tuple_node_get_elem_count(node);
    for (size_t idx = 0; idx < count; idx++) {
      pc_walk_type(env, tuple_node_get_elem(node, idx));
    }
    return;
  }
  case CLUX_NODE_EXPR_GROUP:
    pc_walk_type(env, group_node_get_expr(node));
    return;
  case CLUX_NODE_EXPR_FUNC_TYPE:
    pc_walk_capture_types(env, func_type_node_get_captures(node));
    pc_walk_params(env, func_type_node_get_params(node));
    pc_walk_type(env, func_type_node_get_return(node));
    return;
  default:
    return;
  }
}

/* 函数体帧（STMT_FUNC 定义 / 匿名 EXPR_FUNC_DECL 防御共用）：
   换空白帧（嵌套帧不查外层自由名的 DFA，首版保守）→ 捕获（消费点
   检查 + 帧内登记）→ 形参（先全部登记再查默认值）→ 签名类型槽 →
   逐语句。泛型定义体整跳（模板；实例体已由 phase_a 物化单独进树，
   与旧 check_func_decl 同构）。 */
static void pc_walk_func_decl(pc_env_t *env, node_t *decl) {
  if (!decl || node_get_kind(decl) != CLUX_NODE_EXPR_FUNC_DECL ||
      func_decl_node_get_generics(decl)) {
    return;
  }
  vec_t *saved_entries = env->entries;
  int saved_in_frame = env->in_frame;
  int saved_loop_depth = env->loop_depth;
  env->entries = create_vec(env->facade);
  vec_t *out_hosts = create_vec(env->facade);
  if (!env->entries || !out_hosts) {
    env->oom = 1;
    env->entries = saved_entries;
    return;
  }
  env->in_frame = saved_in_frame; /* 捕获消费点按定义点外层表检查 */
  pc_register_captures(env, func_decl_node_get_captures(decl));
  env->in_frame = 1;
  env->loop_depth = 0;
  node_t *params = func_decl_node_get_params(decl);
  size_t count = params ? func_params_node_get_param_count(params) : 0;
  /* 层2 钩子帧检测提升至形参登记之前（批D）：out *T 构造钩子 self 会
     同时命中义务通道形参路径与钩子帧路径——先检出，形参循环跳过
     self 匹配项，防 FIELD 条目/宿主双登记（帧退出终态双报）。 */
  const char *hook_self = NULL;
  size_t hook_self_len = 0;
  const char *hook_method = NULL;
  pc_struct_def_t *hook_def =
      pc_hook_frame_info(env, decl, &hook_self, &hook_self_len, &hook_method);
  for (size_t idx = 0; idx < count; idx++) {
    node_t *param = func_params_node_get_param(params, idx);
    if (!param) {
      continue;
    }
    node_t *name_node = func_param_node_get_name(param);
    pc_check_decl_name(env, name_node);
    const location_t *loc = node_get_location(name_node);
    const char *text = NULL;
    size_t len = 0;
    if (!name_node || !pc_name_text(loc, &text, &len)) {
      continue;
    }
    node_t *ptype = func_param_node_get_type(param);
    /* *out T 整体通道（5.17.1 规则1/4）：assigned=0 入帧（out_pending），
       履行经 pc_out_deref_fulfill 置位（转传置位批C-3 承担），all-paths
       汇合由既有确定性赋值框架免费获得。out_param 位豁免名字叶读。 */
    int is_out_ptr = pc_param_type_is_out_ptr(ptype);
    pc_bind_t *pentry = pc_bind_name(env,
                                     env->entries,
                                     text,
                                     len,
                                     0,
                                     is_out_ptr ? 0 : 1,
                                     PC_CHAN_VALUE,
                                     CLUX_NODE_FUNC_PARAM,
                                     0);
    if (pentry && is_out_ptr) {
      pentry->out_param = 1;
      /* *out const T（规则3）：const 锁定标记入帧，二次履行由
         pc_out_deref_fulfill 时序门拒绝（场景4 文案）。 */
      if (pc_param_type_is_out_const_ptr(ptype)) {
        pentry->out_const = 1;
      }
      pc_out_host_push(env, out_hosts, pentry, loc, NULL, 0, NULL, 0);
    }
    /* out *T 义务通道（规则10）：指向字段级 TDZ 对象——struct/class
       字段表命中即登记 p.<field> FIELD 条目（与钩子帧同款字段级
       TDZ）；字段表未命中（内建类型点目标等）无字段约束。 */
    const char *base_text = NULL;
    size_t base_len = 0;
    if (pentry && !is_out_ptr &&
        !(hook_def && len == hook_self_len &&
          memcmp(text, hook_self, len) == 0) &&
        pc_param_type_is_ptr_out(ptype, &base_text, &base_len)) {
      pc_struct_def_t *odef = pc_struct_find(env, base_text, base_len);
      if (odef) {
        pc_hook_bind_fields(env, odef, text, len);
        pc_out_host_push(env, out_hosts, NULL, loc, text, len, text, len);
      }
    }
  }
  pc_walk_params(env, params);
  /* 层2：__init__/__init_copy__（指针 self）帧登记 self.<field>
   * 复合条目进帧表（帧内 DFA 机制按 vec 下标运作，字段条目自动
   * 获得路径敏感）。5.17 泛化：宿主表统一记录钩子帧/out 通道帧，
   * 层3 终态检查按宿主前缀扫描 FIELD 条目（binary '.' 读/写检查
   * 已无条件激活——FIELD 条目精确匹配即限界）。检测已提升至形参
   * 循环之前（批D：防 out *T self 双登记），此处仅登记。 */
  if (hook_def && !env->oom) {
    pc_hook_bind_fields(env, hook_def, hook_self, hook_self_len);
    pc_out_host_push(env,
                     out_hosts,
                     NULL,
                     NULL,
                     hook_self,
                     hook_self_len,
                     hook_method,
                     strlen(hook_method));
  }
  pc_walk_type(env, func_decl_node_get_return(decl));
  pc_walk_stmt(env, func_decl_node_get_body(decl));
  /* 帧退出终态校验（全控制流合流后态；提前 return 路径不覆盖，与
     既有 var DFA 同粒度）：must-init 宿主（规则4/5——*out 形参全路径
     未履行即报）与字段 TDZ 宿主（规则10——FIELD 条目未全消除即报）。 */
  if (!env->oom) {
    for (size_t hidx = 0; hidx < vec_get_size(out_hosts); hidx++) {
      pc_out_host_t *host = (pc_out_host_t *)vec_get(out_hosts, hidx);
      if (host->entry) {
        if (!host->entry->assigned) {
          clux_context_diag(env->ctx->engine,
                            CLUX_DIAG_ERROR,
                            host->loc,
                            "out parameter '%.*s' must be initialized "
                            "before return (assign %.*s.* or pass to "
                            "another *out parameter)",
                            (int)host->entry->len,
                            host->entry->text,
                            (int)host->entry->len,
                            host->entry->text);
          env->failed = 1;
        }
        continue;
      }
      for (size_t idx = 0; idx < vec_get_size(env->entries); idx++) {
        pc_bind_t *entry = (pc_bind_t *)vec_get(env->entries, idx);
        if (entry->kind_tag != CLUX_NODE_FIELD || entry->assigned) {
          continue;
        }
        /* 宿主前缀精确匹配（prefix + '.'）：复合名条目文本非 NUL
           ——必须 %.*s（entry->len）。 */
        if (entry->len <= host->prefix_len + 1 ||
            memcmp(entry->text, host->prefix, host->prefix_len) != 0 ||
            entry->text[host->prefix_len] != '.') {
          continue;
        }
        clux_context_diag(env->ctx->engine,
                          CLUX_DIAG_ERROR,
                          node_get_location(func_decl_node_get_body(decl)),
                          "field '%.*s' is not initialized at end of '%.*s'",
                          (int)entry->len,
                          entry->text,
                          (int)host->label_len,
                          host->label);
        env->failed = 1;
      }
    }
  }
  env->entries = saved_entries;
  env->in_frame = saved_in_frame;
  env->loop_depth = saved_loop_depth;
}

/* 语句 walk（函数帧内）：DFA 语句级策略与旧 check_stmt 同构——
   if 两臂快照合流（两臂都赋才算赋）、while/for 快照恢复（体内赋值
   不提升）、do-while 不恢复（至少执行一次）、switch 逐分支无快照。 */
static void pc_walk_stmt(pc_env_t *env, node_t *stmt) {
  if (!stmt) {
    return;
  }
  switch (node_get_kind(stmt)) {
  case CLUX_NODE_STMT_BLOCK: {
    pc_mark_push(env);
    size_t count = stmt_block_node_get_stmt_count(stmt);
    for (size_t idx = 0; idx < count; idx++) {
      pc_walk_stmt(env, stmt_block_node_get_stmt(stmt, idx));
    }
    pc_mark_pop(env);
    return;
  }
  case CLUX_NODE_STMT_VAR: {
    node_t *name_node = stmt_var_node_get_name(stmt);
    pc_check_decl_name(env, name_node);
    pc_walk_type(env, stmt_var_node_get_type(stmt));
    node_t *value_node = stmt_var_node_get_value(stmt);
    pc_walk_value(env, value_node);
    const location_t *loc = node_get_location(name_node);
    const char *text = NULL;
    size_t len = 0;
    int assigned =
        value_node && node_get_kind(value_node) != CLUX_NODE_LITERAL_UNDEFINED;
    if (name_node && pc_name_text(loc, &text, &len)) {
      pc_bind_name(env,
                   env->entries,
                   text,
                   len,
                   0,
                   assigned,
                   PC_CHAN_VALUE,
                   CLUX_NODE_STMT_VAR,
                   0);
    }
    return;
  }
  case CLUX_NODE_STMT_IF: {
    pc_walk_value(env, stmt_if_node_get_condition(stmt));
    size_t base_size = 0;
    int *base_flags = pc_snapshot(env, &base_size);
    pc_walk_stmt(env, stmt_if_node_get_then(stmt));
    size_t then_size = 0;
    int *then_flags = pc_snapshot(env, &then_size);
    pc_restore(env, base_flags, base_size);
    pc_walk_stmt(env, stmt_if_node_get_else(stmt));
    pc_merge(env, then_flags, then_size);
    return;
  }
  case CLUX_NODE_STMT_WHILE: {
    size_t snap_size = 0;
    int *snap_flags = pc_snapshot(env, &snap_size);
    pc_walk_value(env, stmt_while_node_get_condition(stmt));
    env->loop_depth++;
    pc_walk_stmt(env, stmt_while_node_get_body(stmt));
    env->loop_depth--;
    pc_restore(env, snap_flags, snap_size);
    return;
  }
  case CLUX_NODE_STMT_DO_WHILE:
    env->loop_depth++;
    pc_walk_stmt(env, stmt_do_while_node_get_body(stmt));
    env->loop_depth--;
    pc_walk_value(env, stmt_do_while_node_get_condition(stmt));
    return;
  case CLUX_NODE_STMT_FOR: {
    pc_mark_push(env);
    node_t *init = stmt_for_node_get_init(stmt);
    if (init) {
      if (node_get_kind(init) == CLUX_NODE_STMT_VAR) {
        pc_walk_stmt(env, init);
      } else {
        pc_walk_value(env, init);
      }
    }
    size_t snap_size = 0;
    int *snap_flags = pc_snapshot(env, &snap_size);
    pc_walk_value(env, stmt_for_node_get_condition(stmt));
    pc_walk_value(env, stmt_for_node_get_update(stmt));
    env->loop_depth++;
    pc_walk_stmt(env, stmt_for_node_get_body(stmt));
    env->loop_depth--;
    pc_restore(env, snap_flags, snap_size);
    pc_mark_pop(env);
    return;
  }
  case CLUX_NODE_STMT_SWITCH: {
    pc_walk_value(env, stmt_switch_node_get_value(stmt));
    node_t *branches = stmt_switch_node_get_body(stmt);
    size_t count =
        branches ? switch_branches_node_get_branch_count(branches) : 0;
    for (size_t idx = 0; idx < count; idx++) {
      node_t *branch = switch_branches_node_get_branch(branches, idx);
      if (!branch) {
        continue;
      }
      node_t *patterns = switch_branch_node_get_patterns(branch);
      size_t pcount =
          patterns ? switch_patterns_node_get_pattern_count(patterns) : 0;
      for (size_t pidx = 0; pidx < pcount; pidx++) {
        pc_walk_value(env, switch_patterns_node_get_pattern(patterns, pidx));
      }
      pc_walk_stmt(env, switch_branch_node_get_body(branch));
    }
    return;
  }
  case CLUX_NODE_STMT_BREAK:
    if (env->loop_depth <= 0) {
      clux_context_diag(env->ctx->engine,
                        CLUX_DIAG_ERROR,
                        node_get_location(stmt),
                        "break outside of a loop");
      env->failed = 1;
    }
    return;
  case CLUX_NODE_STMT_CONTINUE:
    if (env->loop_depth <= 0) {
      clux_context_diag(env->ctx->engine,
                        CLUX_DIAG_ERROR,
                        node_get_location(stmt),
                        "continue outside of a loop");
      env->failed = 1;
    }
    return;
  case CLUX_NODE_STMT_RETURN:
    pc_walk_value(env, stmt_return_node_get_value(stmt));
    return;
  case CLUX_NODE_STMT_EXPR:
    pc_walk_value(env, stmt_expr_node_get_expr(stmt));
    return;
  case CLUX_NODE_STMT_ASSERT:
    pc_walk_value(env, stmt_assert_node_get_condition(stmt));
    return;
  case CLUX_NODE_STMT_STATIC_ASSERT:
    pc_walk_value(env, stmt_static_assert_node_get_condition(stmt));
    return;
  case CLUX_NODE_STMT_EMPTY:
    return;
  case CLUX_NODE_STMT_TYPE: {
    node_t *name_node = stmt_type_node_get_name(stmt);
    pc_check_decl_name(env, name_node);
    const location_t *loc = node_get_location(name_node);
    const char *text = NULL;
    size_t len = 0;
    if (name_node && pc_name_text(loc, &text, &len)) {
      pc_bind_name(env,
                   env->entries,
                   text,
                   len,
                   1,
                   1,
                   PC_CHAN_TYPE,
                   CLUX_NODE_STMT_TYPE,
                   0);
    }
    if (!stmt_type_node_get_generics(stmt)) {
      pc_walk_type(env, stmt_type_node_get_value(stmt));
    }
    return;
  }
  case CLUX_NODE_STMT_FUNC: {
    /* 防御：N3 后函数体内不应再有嵌套函数（已提升模块级）。剩余
       形态按定义点登记 + 帧检查（源码序，与语义期定型一致）。 */
    node_t *decl = stmt_func_node_get_func_decl(stmt);
    node_t *name_node = decl ? func_decl_node_get_name(decl) : NULL;
    pc_check_decl_name(env, name_node);
    const location_t *loc = node_get_location(name_node);
    const char *text = NULL;
    size_t len = 0;
    if (name_node && pc_name_text(loc, &text, &len)) {
      pc_bind_name(env,
                   env->entries,
                   text,
                   len,
                   0,
                   1,
                   PC_CHAN_FUNC,
                   CLUX_NODE_STMT_FUNC,
                   0);
    }
    pc_walk_func_decl(env, decl);
    return;
  }
  case CLUX_NODE_STMT_DEFER:
    /* 防御：N1 后 defer 已脱糖（func 对象 + scope 栈展开），树上
       不应再有。剩余形态按帧隔离块处理（体内登记不外泄）。 */
    pc_mark_push(env);
    pc_register_captures(env, stmt_defer_node_get_captures(stmt));
    pc_walk_stmt(env, stmt_defer_node_get_body(stmt));
    pc_mark_pop(env);
    return;
  case CLUX_NODE_STMT_COMPTIME_IF:
    /* 防御：phase_a 已剪枝，树上不应再有。按 if 同构处理。 */
    pc_walk_value(env, stmt_if_node_get_condition(stmt));
    pc_walk_stmt(env, stmt_if_node_get_then(stmt));
    pc_walk_stmt(env, stmt_if_node_get_else(stmt));
    return;
  case CLUX_NODE_STMT_FOREACH:
  case CLUX_NODE_STMT_COMPTIME_FOREACH: {
    /* 防御：N1 已脱糖为索引 for，树上不应再有。var 形态迭代变量
       按轮作用域登记；裸名形态给既有绑定置位。 */
    pc_mark_push(env);
    pc_walk_value(env, stmt_foreach_node_get_iterable(stmt));
    node_t *name_node = stmt_foreach_node_get_name(stmt);
    pc_check_decl_name(env, name_node);
    const location_t *loc = node_get_location(name_node);
    const char *text = NULL;
    size_t len = 0;
    if (name_node && pc_name_text(loc, &text, &len)) {
      if (stmt_foreach_node_get_keyword(stmt)) {
        pc_bind_name(env,
                     env->entries,
                     text,
                     len,
                     0,
                     1,
                     PC_CHAN_VALUE,
                     CLUX_NODE_STMT_FOREACH,
                     0);
      } else {
        pc_bind_t *hit = pc_find(env->entries, text, len);
        if (hit) {
          hit->assigned = 1;
        }
      }
    }
    pc_walk_type(env, stmt_foreach_node_get_type(stmt));
    env->loop_depth++;
    pc_walk_stmt(env, stmt_foreach_node_get_body(stmt));
    env->loop_depth--;
    pc_mark_pop(env);
    return;
  }
  default:
    return; /* 其余语句形态（import 等）不进函数帧 */
  }
}

/* 模块帧同名定义判定（类型前向声明完备性）：Phase 1 全序收集后，
   同名类型条目存在定义（defined=1）即完备。 */
static bool
pc_module_type_defined(pc_env_t *env, const char *text, size_t len) {
  for (size_t idx = 0; idx < vec_get_size(env->module); idx++) {
    pc_bind_t *entry = (pc_bind_t *)vec_get(env->module, idx);
    if (entry->is_type && entry->defined && pc_text_eq(entry, text, len)) {
      return true;
    }
  }
  return false;
}

/* Phase 2：模块级语句 walk（源码序）。DFA 在模块域同样活跃（模块级
   var TDZ：声明后补定义前的引用点报错，5.14 规则 2 验收面）。 */
static void pc_walk_module_stmt(pc_env_t *env, node_t *stmt) {
  if (!stmt) {
    return;
  }
  switch (node_get_kind(stmt)) {
  case CLUX_NODE_STMT_VAR: {
    node_t *name_node = stmt_var_node_get_name(stmt);
    pc_check_decl_name(env, name_node);
    pc_walk_type(env, stmt_var_node_get_type(stmt));
    node_t *value_node = stmt_var_node_get_value(stmt);
    pc_walk_value(env, value_node);
    /* 声明/定义分离：本语句是定义（有初值且非 undefined）时置位
       既有同名条目（Phase 1 首个同名登记；TDZ 时序靠源码序置位）。 */
    if (value_node &&
        node_get_kind(value_node) != CLUX_NODE_LITERAL_UNDEFINED) {
      const location_t *loc = node_get_location(name_node);
      const char *text = NULL;
      size_t len = 0;
      if (name_node && pc_name_text(loc, &text, &len)) {
        pc_bind_t *hit = pc_find(env->module, text, len);
        if (hit) {
          hit->assigned = 1;
          hit->defined = 1;
        }
      }
    }
    return;
  }
  case CLUX_NODE_STMT_FUNC: {
    node_t *decl = stmt_func_node_get_func_decl(stmt);
    node_t *name_node = decl ? func_decl_node_get_name(decl) : NULL;
    pc_check_decl_name(env, name_node);
    if (decl && !func_decl_node_get_generics(decl) &&
        !func_decl_node_get_body(decl)) {
      /* 无体 = 前向声明：完备性走 fixpoint 表（定义名挂 $f$N id 叶，
         树上按名匹配失效；display 优先、key 回退）。 */
      const location_t *loc = node_get_location(name_node);
      const char *text = NULL;
      size_t len = 0;
      if (name_node && !location_is_synthetic(loc) &&
          pc_name_text(loc, &text, &len) &&
          !pc_fixpoint_has_func(env, text, len)) {
        clux_context_diag(env->ctx->engine,
                          CLUX_DIAG_ERROR,
                          loc,
                          "func '%.*s' is declared but has no definition",
                          (int)len,
                          text);
        env->failed = 1;
      }
    }
    pc_walk_func_decl(env, decl);
    return;
  }
  case CLUX_NODE_STMT_TYPE: {
    node_t *name_node = stmt_type_node_get_name(stmt);
    pc_check_decl_name(env, name_node);
    if (!stmt_type_node_get_value(stmt)) {
      /* 无体 = 类型前向声明（5.14 规则 4）：同名定义须存在于模块帧
       （类型定义树上 id==原名零改写，按名匹配成立）。 */
      const location_t *loc = node_get_location(name_node);
      const char *text = NULL;
      size_t len = 0;
      if (name_node && !location_is_synthetic(loc) &&
          pc_name_text(loc, &text, &len) &&
          !pc_module_type_defined(env, text, len)) {
        clux_context_diag(env->ctx->engine,
                          CLUX_DIAG_ERROR,
                          loc,
                          "type '%.*s' is declared but has no definition",
                          (int)len,
                          text);
        env->failed = 1;
      }
      return;
    }
    if (!stmt_type_node_get_generics(stmt)) {
      pc_walk_type(env, stmt_type_node_get_value(stmt));
    }
    return;
  }
  case CLUX_NODE_STMT_ENUM: {
    node_t *decl = stmt_enum_node_get_enum_decl(stmt);
    pc_check_decl_name(env, decl ? enum_decl_node_get_name(decl) : NULL);
    if (!decl) {
      return;
    }
    pc_walk_type(env, enum_decl_node_get_underlying(decl));
    node_t *variants = enum_decl_node_get_body(decl);
    size_t count =
        variants ? enum_variants_node_get_variant_count(variants) : 0;
    for (size_t idx = 0; idx < count; idx++) {
      node_t *variant = enum_variants_node_get_variant(variants, idx);
      if (variant) {
        pc_walk_value(env, enum_variant_node_get_value(variant));
      }
    }
    return;
  }
  case CLUX_NODE_STMT_UNION: {
    node_t *decl = stmt_union_node_get_union_decl(stmt);
    pc_check_decl_name(env, decl ? union_node_get_name(decl) : NULL);
    if (decl) {
      pc_walk_type(env, union_node_get_body(decl));
    }
    return;
  }
  case CLUX_NODE_STMT_STRUCT: {
    node_t *decl = stmt_struct_node_get_struct_decl(stmt);
    pc_check_decl_name(env, decl ? struct_decl_node_get_name(decl) : NULL);
    if (!decl || struct_decl_node_get_generics(decl)) {
      return;
    }
    node_t *implements = struct_decl_node_get_implements(decl);
    size_t icount = implements ? implements_node_get_type_count(implements) : 0;
    for (size_t idx = 0; idx < icount; idx++) {
      pc_walk_type(env, implements_node_get_type(implements, idx));
    }
    node_t *members = struct_decl_node_get_body(decl);
    size_t count = members ? struct_members_node_get_member_count(members) : 0;
    for (size_t idx = 0; idx < count; idx++) {
      node_t *member = struct_members_node_get_member(members, idx);
      if (!member) {
        continue;
      }
      switch (node_get_kind(member)) {
      case CLUX_NODE_FIELD:
        pc_walk_type(env, field_node_get_type(member));
        break;
      case CLUX_NODE_STMT_VAR:
        pc_walk_type(env, stmt_var_node_get_type(member));
        break;
      case CLUX_NODE_STRUCT_EMBED:
        pc_walk_type(env, struct_embed_node_get_type(member));
        break;
      default:
        break; /* STMT_FUNC 方法体已由 N4 全局化，防御跳过 */
      }
    }
    return;
  }
  case CLUX_NODE_STMT_CLASS: {
    node_t *decl = stmt_class_node_get_class_decl(stmt);
    pc_check_decl_name(env, decl ? class_decl_node_get_name(decl) : NULL);
    if (!decl || class_decl_node_get_generics(decl)) {
      return;
    }
    node_t *members = class_decl_node_get_body(decl);
    size_t count = members ? class_members_node_get_member_count(members) : 0;
    for (size_t idx = 0; idx < count; idx++) {
      node_t *member = class_members_node_get_member(members, idx);
      if (!member) {
        continue;
      }
      switch (node_get_kind(member)) {
      case CLUX_NODE_FIELD:
        pc_walk_type(env, field_node_get_type(member));
        break;
      case CLUX_NODE_STMT_VAR:
        pc_walk_type(env, stmt_var_node_get_type(member));
        break;
      default:
        break; /* 方法/钩子体已由 N4 全局化（批 3 起 class 同守此律），
                  到达此处的 STMT_FUNC 仅剩防御意义：其检查走模块级
                  顶层的 dup/name 通道 */
      }
    }
    return;
  }
  case CLUX_NODE_STMT_BITFIELD: {
    node_t *decl = stmt_bitfield_node_get_bitfield_decl(stmt);
    pc_check_decl_name(env, decl ? bitfield_decl_node_get_name(decl) : NULL);
    if (!decl) {
      return;
    }
    pc_walk_type(env, bitfield_decl_node_get_underlying(decl));
    node_t *fields = bitfield_decl_node_get_body(decl);
    size_t count = fields ? bitfield_fields_node_get_field_count(fields) : 0;
    for (size_t idx = 0; idx < count; idx++) {
      node_t *field = bitfield_fields_node_get_field(fields, idx);
      if (field) {
        pc_walk_value(env, bitfield_field_node_get_width(field));
      }
    }
    return;
  }
  case CLUX_NODE_STMT_INTERFACE: {
    node_t *decl = stmt_interface_node_get_interface_decl(stmt);
    pc_check_decl_name(env, decl ? interface_decl_node_get_name(decl) : NULL);
    if (!decl || interface_decl_node_get_generics(decl)) {
      return;
    }
    node_t *members = interface_decl_node_get_body(decl);
    size_t count =
        members ? interface_members_node_get_member_count(members) : 0;
    for (size_t idx = 0; idx < count; idx++) {
      node_t *member = interface_members_node_get_member(members, idx);
      if (member && node_get_kind(member) == CLUX_NODE_EXPR_FUNC_DECL) {
        pc_walk_params(env, func_decl_node_get_params(member));
        pc_walk_type(env, func_decl_node_get_return(member));
      }
    }
    return;
  }
  case CLUX_NODE_STMT_TEST: {
    /* 测试块体按函数帧处理（执行期独立调用单元）。 */
    vec_t *saved_entries = env->entries;
    int saved_in_frame = env->in_frame;
    int saved_loop_depth = env->loop_depth;
    env->entries = create_vec(env->facade);
    if (!env->entries) {
      env->oom = 1;
      return;
    }
    env->in_frame = 1;
    env->loop_depth = 0;
    pc_walk_stmt(env, stmt_test_node_get_body(stmt));
    env->entries = saved_entries;
    env->in_frame = saved_in_frame;
    env->loop_depth = saved_loop_depth;
    return;
  }
  default:
    return; /* import/reexport/extern 系在 Phase 1 登记后整跳 */
  }
}

/* Phase 1：模块帧全序收集（名字可见性 + 声明/定义分离终态）。
   首个同名入表；后续同通道同名走 pc_dup_or_complete（5.14 补完/
   判重协议），跨通道同名（5.12）共存不报。assigned 保持首个声明
   形态，TDZ 时序置位由 Phase 2 源码序 walk 应用。 */
static void pc_declare_module(pc_env_t *env, node_t *stmt) {
  if (!stmt) {
    return;
  }
  switch (node_get_kind(stmt)) {
  case CLUX_NODE_STMT_VAR: {
    node_t *name_node = stmt_var_node_get_name(stmt);
    const location_t *loc = node_get_location(name_node);
    const char *text = NULL;
    size_t len = 0;
    if (!name_node || !pc_name_text(loc, &text, &len)) {
      return;
    }
    node_t *value_node = stmt_var_node_get_value(stmt);
    int has_def =
        value_node && node_get_kind(value_node) != CLUX_NODE_LITERAL_UNDEFINED;
    pc_bind_t *hit = pc_find(env->module, text, len);
    if (hit) {
      pc_dup_or_complete(
          env, hit, PC_CHAN_VALUE, CLUX_NODE_STMT_VAR, has_def, loc, text, len);
      if (!hit->decl && value_node &&
          node_get_kind(value_node) == CLUX_NODE_EXPR_FUNC_DECL) {
        hit->decl = value_node; /* C-2：退化闭包形参签名可达 */
      }
      return;
    }
    pc_bind_name(env,
                 env->module,
                 text,
                 len,
                 0,
                 has_def ? 1 : 0,
                 PC_CHAN_VALUE,
                 CLUX_NODE_STMT_VAR,
                 has_def ? 0 : 1);
    /* C-2：N2 退化后模块级函数是 `var $f$N = <闭包>` 形态，形参签名
       挂初始化器 EXPR_FUNC_DECL——回填 decl 供调用点 pc_out_call_guard
       读取形参类型（FUNC_DECL 与函数表达式共用 kind）。 */
    pc_bind_t *fresh = pc_find(env->module, text, len);
    if (fresh && !fresh->decl && value_node &&
        node_get_kind(value_node) == CLUX_NODE_EXPR_FUNC_DECL) {
      fresh->decl = value_node;
    }
    return;
  }
  case CLUX_NODE_STMT_FUNC: {
    node_t *decl = stmt_func_node_get_func_decl(stmt);
    node_t *name_node = decl ? func_decl_node_get_name(decl) : NULL;
    const location_t *loc = node_get_location(name_node);
    const char *text = NULL;
    size_t len = 0;
    if (name_node && pc_name_text(loc, &text, &len)) {
      int has_body = decl && func_decl_node_get_body(decl) ? 1 : 0;
      pc_bind_t *hit = pc_find(env->module, text, len);
      if (hit) {
        pc_dup_or_complete(env,
                           hit,
                           PC_CHAN_FUNC,
                           CLUX_NODE_STMT_FUNC,
                           has_body,
                           loc,
                           text,
                           len);
        if (!hit->decl) {
          hit->decl = decl; /* C-2：调用点 pc_out_call_guard 形参类型可达 */
        }
        return;
      }
      /* func 不参与 DFA/never-defined：assigned 恒 1（Phase 3 清扫
         豁免），无体前向声明由 declared_only 记录、Phase 2 fixpoint
         表消费。 */
      pc_bind_t *entry = pc_bind_name(env,
                                      env->module,
                                      text,
                                      len,
                                      0,
                                      1,
                                      PC_CHAN_FUNC,
                                      CLUX_NODE_STMT_FUNC,
                                      has_body ? 0 : 1);
      if (entry) {
        entry->decl = decl; /* C-2：调用点 pc_out_call_guard 形参类型可达 */
      }
    }
    return;
  }
  case CLUX_NODE_STMT_TYPE: {
    node_t *name_node = stmt_type_node_get_name(stmt);
    const location_t *loc = node_get_location(name_node);
    const char *text = NULL;
    size_t len = 0;
    if (!name_node || !pc_name_text(loc, &text, &len)) {
      return;
    }
    int has_def = stmt_type_node_get_value(stmt) ? 1 : 0;
    pc_bind_t *hit = pc_find(env->module, text, len);
    if (hit) {
      pc_dup_or_complete(
          env, hit, PC_CHAN_TYPE, CLUX_NODE_STMT_TYPE, has_def, loc, text, len);
      return;
    }
    pc_bind_name(env,
                 env->module,
                 text,
                 len,
                 1,
                 1,
                 PC_CHAN_TYPE,
                 CLUX_NODE_STMT_TYPE,
                 has_def ? 0 : 1);
    pc_bind_t *fresh = pc_find(env->module, text, len);
    if (fresh) {
      fresh->defined = has_def;
    }
    return;
  }
  case CLUX_NODE_STMT_ENUM: {
    node_t *decl = stmt_enum_node_get_enum_decl(stmt);
    node_t *name_node = decl ? enum_decl_node_get_name(decl) : NULL;
    const location_t *loc = node_get_location(name_node);
    const char *text = NULL;
    size_t len = 0;
    if (name_node && pc_name_text(loc, &text, &len)) {
      int has_def = decl && enum_decl_node_get_body(decl) ? 1 : 0;
      pc_bind_t *hit = pc_find(env->module, text, len);
      if (hit) {
        pc_dup_or_complete(env,
                           hit,
                           PC_CHAN_TYPE,
                           CLUX_NODE_STMT_ENUM,
                           has_def,
                           loc,
                           text,
                           len);
        return;
      }
      pc_bind_name(env,
                   env->module,
                   text,
                   len,
                   1,
                   1,
                   PC_CHAN_TYPE,
                   CLUX_NODE_STMT_ENUM,
                   has_def ? 0 : 1);
    }
    return;
  }
  case CLUX_NODE_STMT_UNION: {
    node_t *decl = stmt_union_node_get_union_decl(stmt);
    node_t *name_node = decl ? union_node_get_name(decl) : NULL;
    const location_t *loc = node_get_location(name_node);
    const char *text = NULL;
    size_t len = 0;
    if (name_node && pc_name_text(loc, &text, &len)) {
      int has_def = decl && union_node_get_body(decl) ? 1 : 0;
      pc_bind_t *hit = pc_find(env->module, text, len);
      if (hit) {
        pc_dup_or_complete(env,
                           hit,
                           PC_CHAN_TYPE,
                           CLUX_NODE_STMT_UNION,
                           has_def,
                           loc,
                           text,
                           len);
        return;
      }
      pc_bind_name(env,
                   env->module,
                   text,
                   len,
                   1,
                   1,
                   PC_CHAN_TYPE,
                   CLUX_NODE_STMT_UNION,
                   has_def ? 0 : 1);
    }
    return;
  }
  case CLUX_NODE_STMT_STRUCT: {
    node_t *decl = stmt_struct_node_get_struct_decl(stmt);
    node_t *name_node = decl ? struct_decl_node_get_name(decl) : NULL;
    const location_t *loc = node_get_location(name_node);
    const char *text = NULL;
    size_t len = 0;
    if (name_node && pc_name_text(loc, &text, &len)) {
      int has_def = decl && struct_decl_node_get_body(decl) ? 1 : 0;
      pc_bind_t *hit = pc_find(env->module, text, len);
      if (hit) {
        pc_dup_or_complete(env,
                           hit,
                           PC_CHAN_TYPE,
                           CLUX_NODE_STMT_STRUCT,
                           has_def,
                           loc,
                           text,
                           len);
        return;
      }
      pc_bind_name(env,
                   env->module,
                   text,
                   len,
                   1,
                   1,
                   PC_CHAN_TYPE,
                   CLUX_NODE_STMT_STRUCT,
                   has_def ? 0 : 1);
    }
    return;
  }
  case CLUX_NODE_STMT_CLASS: {
    node_t *decl = stmt_class_node_get_class_decl(stmt);
    node_t *name_node = decl ? class_decl_node_get_name(decl) : NULL;
    const location_t *loc = node_get_location(name_node);
    const char *text = NULL;
    size_t len = 0;
    if (name_node && pc_name_text(loc, &text, &len)) {
      int has_def = decl && class_decl_node_get_body(decl) ? 1 : 0;
      pc_bind_t *hit = pc_find(env->module, text, len);
      if (hit) {
        pc_dup_or_complete(env,
                           hit,
                           PC_CHAN_TYPE,
                           CLUX_NODE_STMT_CLASS,
                           has_def,
                           loc,
                           text,
                           len);
        return;
      }
      pc_bind_name(env,
                   env->module,
                   text,
                   len,
                   1,
                   1,
                   PC_CHAN_TYPE,
                   CLUX_NODE_STMT_CLASS,
                   has_def ? 0 : 1);
    }
    return;
  }
  case CLUX_NODE_STMT_BITFIELD: {
    node_t *decl = stmt_bitfield_node_get_bitfield_decl(stmt);
    node_t *name_node = decl ? bitfield_decl_node_get_name(decl) : NULL;
    const location_t *loc = node_get_location(name_node);
    const char *text = NULL;
    size_t len = 0;
    if (name_node && pc_name_text(loc, &text, &len)) {
      int has_def = decl && bitfield_decl_node_get_body(decl) ? 1 : 0;
      pc_bind_t *hit = pc_find(env->module, text, len);
      if (hit) {
        pc_dup_or_complete(env,
                           hit,
                           PC_CHAN_TYPE,
                           CLUX_NODE_STMT_BITFIELD,
                           has_def,
                           loc,
                           text,
                           len);
        return;
      }
      pc_bind_name(env,
                   env->module,
                   text,
                   len,
                   1,
                   1,
                   PC_CHAN_TYPE,
                   CLUX_NODE_STMT_BITFIELD,
                   has_def ? 0 : 1);
    }
    return;
  }
  case CLUX_NODE_STMT_INTERFACE: {
    node_t *decl = stmt_interface_node_get_interface_decl(stmt);
    node_t *name_node = decl ? interface_decl_node_get_name(decl) : NULL;
    const location_t *loc = node_get_location(name_node);
    const char *text = NULL;
    size_t len = 0;
    if (name_node && pc_name_text(loc, &text, &len)) {
      int has_def = decl && interface_decl_node_get_body(decl) ? 1 : 0;
      pc_bind_t *hit = pc_find(env->module, text, len);
      if (hit) {
        pc_dup_or_complete(env,
                           hit,
                           PC_CHAN_TYPE,
                           CLUX_NODE_STMT_INTERFACE,
                           has_def,
                           loc,
                           text,
                           len);
        return;
      }
      pc_bind_name(env,
                   env->module,
                   text,
                   len,
                   1,
                   1,
                   PC_CHAN_TYPE,
                   CLUX_NODE_STMT_INTERFACE,
                   has_def ? 0 : 1);
    }
    return;
  }
  case CLUX_NODE_STMT_EXTERN_CFUNC:
  case CLUX_NODE_STMT_EXTERN_VAR:
  case CLUX_NODE_STMT_EXTERN_LIB:
  case CLUX_NODE_STMT_IMPORT: {
    /* 外部符号/别名：可见性登记（引用面 :: 路径整跳，登记仅为
       裸名引用兜底）。外部符号不参与判重：跨翻译单元聚合以链接
       期为主，检查期静默共存。 */
    node_t *name_node = NULL;
    if (node_get_kind(stmt) == CLUX_NODE_STMT_EXTERN_CFUNC) {
      name_node = stmt_extern_cfunc_node_get_name(stmt);
    } else if (node_get_kind(stmt) == CLUX_NODE_STMT_EXTERN_VAR) {
      name_node = stmt_extern_var_node_get_name(stmt);
    } else if (node_get_kind(stmt) == CLUX_NODE_STMT_EXTERN_LIB) {
      name_node = stmt_extern_lib_node_get_alias(stmt);
    } else {
      name_node = stmt_import_node_get_alias(stmt);
    }
    const location_t *loc = node_get_location(name_node);
    const char *text = NULL;
    size_t len = 0;
    if (name_node && pc_name_text(loc, &text, &len) &&
        !pc_find(env->module, text, len)) {
      pc_bind_name(env,
                   env->module,
                   text,
                   len,
                   0,
                   1,
                   PC_CHAN_VALUE,
                   node_get_kind(stmt),
                   0);
    }
    return;
  }
  default:
    return;
  }
}

/* Phase 0：非泛型 struct/class 字段名收集（层2 钩子帧字段表）。批 3：
   class 钩子全局化后 fixpoint key 与 struct 同构（"S.m"），钩子帧
   判定对 class 同样成立，字段表须双宿主——class 成员经 CLASS_MEMBER
   包装解包，字段仅 FIELD（属性已由 ②e 平铺为模块级，类体内无
   STMT_VAR）。名字文本借用 loc（树生命周期覆盖本 pass）；零字段/
   无有效字段名的类型不登记；STRUCT_EMBED/嵌入域展开字段不入简单
   字段表（后续批）。 */
static void pc_collect_struct_fields(pc_env_t *env, node_t *stmt) {
  node_t *decl = NULL;
  int wraps = 0;
  if (!stmt) {
    return;
  }
  if (node_get_kind(stmt) == CLUX_NODE_STMT_STRUCT) {
    decl = stmt_struct_node_get_struct_decl(stmt);
  } else if (node_get_kind(stmt) == CLUX_NODE_STMT_CLASS) {
    decl = stmt_class_node_get_class_decl(stmt);
    wraps = 1;
  } else {
    return;
  }
  if (!decl || (wraps ? class_decl_node_get_generics(decl)
                      : struct_decl_node_get_generics(decl))) {
    return;
  }
  node_t *name_node =
      wraps ? class_decl_node_get_name(decl) : struct_decl_node_get_name(decl);
  if (!pc_is_name_leaf(name_node)) {
    return;
  }
  const location_t *nloc = node_get_location(name_node);
  const char *ntext = NULL;
  size_t nlen = 0;
  if (location_is_synthetic(nloc) || !pc_name_text(nloc, &ntext, &nlen) ||
      pc_text_has_dollar(ntext, nlen)) {
    return;
  }
  node_t *members =
      wraps ? class_decl_node_get_body(decl) : struct_decl_node_get_body(decl);
  size_t count = members
                     ? (wraps ? class_members_node_get_member_count(members)
                              : struct_members_node_get_member_count(members))
                     : 0;
  if (!count) {
    return;
  }
  pc_struct_def_t *def = pass_arena_alloc(env->ctx->arena, sizeof(*def));
  if (!def) {
    env->oom = 1;
    return;
  }
  def->fields = create_vec(env->facade);
  if (!def->fields) {
    env->oom = 1;
    return;
  }
  def->text = ntext;
  def->len = nlen;
  for (size_t idx = 0; idx < count; idx++) {
    node_t *member = wraps ? class_members_node_get_member(members, idx)
                           : struct_members_node_get_member(members, idx);
    if (wraps) {
      member = member && node_get_kind(member) == CLUX_NODE_CLASS_MEMBER
                   ? class_member_node_get_member(member)
                   : NULL;
    }
    if (!member) {
      continue;
    }
    node_t *fname = NULL;
    if (node_get_kind(member) == CLUX_NODE_FIELD) {
      fname = field_node_get_name(member);
    } else if (node_get_kind(member) == CLUX_NODE_STMT_VAR) {
      fname = stmt_var_node_get_name(member);
    } else {
      continue;
    }
    if (!pc_is_name_leaf(fname)) {
      continue;
    }
    const location_t *floc = node_get_location(fname);
    const char *ftext = NULL;
    size_t flen = 0;
    if (location_is_synthetic(floc) || !pc_name_text(floc, &ftext, &flen) ||
        pc_text_has_dollar(ftext, flen)) {
      continue;
    }
    pc_field_name_t *field = pass_arena_alloc(env->ctx->arena, sizeof(*field));
    if (!field) {
      env->oom = 1;
      return;
    }
    field->text = ftext;
    field->len = flen;
    vec_push(def->fields, field);
  }
  vec_push(env->struct_defs, def);
}

node_t *pass_phase_c(pass_ctx_t *ctx, node_t *tree_in) {
  if (!ctx || !ctx->arena || !ctx->engine || !ctx->sema || !tree_in) {
    return NULL;
  }
  /* 上游已有诊断 → 免检放行：检查期不做级联二次报错（归一树上
     语义期错误残留会放大为大面积 undeclared 噪声）；输出门
     sema_has_error 拦截产物。 */
  if (clux_context_diag_has_error(ctx->engine)) {
    return tree_in;
  }
  if (node_get_kind(tree_in) != CLUX_NODE_PROGRAM) {
    clux_context_diag(ctx->engine,
                      CLUX_DIAG_ERROR,
                      node_get_location(tree_in),
                      "phase_c requires a program node");
    return NULL;
  }
  pc_env_t env;
  memset(&env, 0, sizeof(env));
  env.ctx = ctx;
  env.facade = pass_arena_facade(ctx->arena);
  if (!env.facade) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return NULL;
  }
  env.module = create_vec(env.facade);
  env.marks = create_vec(env.facade);
  env.struct_defs = create_vec(env.facade);
  if (!env.module || !env.marks || !env.struct_defs) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return NULL;
  }
  env.entries = env.module;
  /* Phase 0：struct 字段表收集（层2 钩子帧 self.<field> 登记依据）。 */
  vec_t *tops = node_get_children(tree_in);
  for (size_t idx = 0; idx < vec_get_size(tops); idx++) {
    pc_collect_struct_fields(&env, (node_t *)vec_get(tops, idx));
  }
  /* Phase 1：模块帧全序收集。 */
  for (size_t idx = 0; idx < vec_get_size(tops); idx++) {
    pc_declare_module(&env, (node_t *)vec_get(tops, idx));
  }
  /* comptime 常量补收（T12 修③）：comptime var 定义已由 phase_a 摘除，
     模块帧对其名不可见——补登记为值通道已赋条目（assigned=1 即
     defined），防初始化器中 K.& 的名字叶被 undeclared / never-defined
     误报。名字文本借用 const_defs（sema 生命周期覆盖本 pass）；
     普通折叠使用点已折成字面量不残留名字，唯 .& 操作数经豁免留存。 */
  for (size_t idx = 0; idx < vec_get_size(ctx->sema->const_defs); idx++) {
    sema_const_def_t *def =
        (sema_const_def_t *)vec_get(ctx->sema->const_defs, idx);
    if (!def->name || pc_find(env.module, def->name, strlen(def->name))) {
      continue; /* 普通同名 var 已入帧（遮蔽合法）：不重复登记 */
    }
    pc_bind_name(&env,
                 env.module,
                 def->name,
                 strlen(def->name),
                 0,
                 1,
                 PC_CHAN_VALUE,
                 CLUX_NODE_STMT_VAR,
                 0);
  }
  /* Phase 2：源码序 walk + 检查。 */
  for (size_t idx = 0; idx < vec_get_size(tops); idx++) {
    pc_walk_module_stmt(&env, (node_t *)vec_get(tops, idx));
  }
  /* Phase 3：模块级 never-defined 清扫（仅 var——func 走 fixpoint、
     type 走 Phase 2 声明点检查，均不重复报）。 */
  for (size_t idx = 0; idx < vec_get_size(env.module); idx++) {
    pc_bind_t *entry = (pc_bind_t *)vec_get(env.module, idx);
    if (!entry->is_type && !entry->defined) {
      clux_context_diag(ctx->engine,
                        CLUX_DIAG_ERROR,
                        NULL,
                        "variable '%.*s' is declared but never defined",
                        (int)entry->len,
                        entry->text);
      env.failed = 1;
    }
  }
  if (env.oom) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return NULL;
  }
  if (env.failed) {
    /* 诊断已产（全树收集完）：返回 NULL 中止管线，runner 见
       has_error 不级联补报。 */
    return NULL;
  }
  return tree_in;
}

/* 语义期收尾挂载器（US202611280001 T7a，delta-design 2.11）：
   typecheck 成功后对固化树一次性先序遍历——
   - STMT_VAR TYPE 槽缺失回填（§2.8 显式化）： VALUE 字面量形态
     （布尔=bool；带后缀数值以后缀定类型；无后缀整数默认 i32 且 VALUE
     文本补 i32 后缀；构造值取构造点名）优先，兜底查 typecheck 类型
     结果表（sema_get_node_type），具名类型原名即 id 顺带登记进
     不动点表；func 类型不强填（签名无名字形态可渲染，§2.8 边界）；
   - 函数定义名挂 $f$N：具名 + 有体 + 非合成名（$ 前缀/中缀属
     T4 实例名与内部合成名，跳过）；键为结构化路径键（帧前缀+名，
     块帧带单调序号消歧——同源码 → 同键 → 同 id）；无体前向声明壳
     未 seal 不挂载（引用点保持原名，与输出期展示名天然一致）；
   - 值位置函数名引用固化（T12 修①，镜像 flowcheck 值/类型双通道分
     派）：CALL callee 及全部值位置裸名叶按作用域栈解析命中函数绑定
     → 换 id 叶；命中变量/形参/捕获遮蔽绑定/未命中/synthetic 名 →
     不动（未命中的合法场景 = 前向声明引用，原名与输出期展示名一
     致）；类型位置零改写（5.12 规则 1 同层同名不同种类合法）；成
     员访问 "."/"::" 右侧为成员名不改写；switch patterns/泛型参数
     /未收编装饰器保守不动（漏改由 flowcheck 显式报错暴露，误改静默
     破坏 closure/lift 前置，宁漏勿误）；
   - struct 帧（T9，method 调用点固化路线 A）：STMT_STRUCT push 帧
     prefix=struct 名 → 方法键带类型限定 "S.m"（跨类型同名方法不
     撞 id）；成员调用 s.m(args) 在此固化——typecheck 类型表对原树
     有效（克隆链断绝后 method 内无法判定，故前移），receiver 类型
     unwrap（指针取 base）为 STRUCT 且名字在 method 名单（typecheck
     已 install 三表）时改写为普通调用：callee 换方法 id 叶（同
     "S.m" 键幂等取号）、receiver 前置首参（值接收者包 .& 后缀
     binary，指针原样——exec_member_call 同判据）；func 值字段
     调用/非 struct 接收者/"::" 命名空间形态不走本糖，保持原样。
   id 叶形态沿 sema_ident_leaf：文本进 sema mount_arena（树上 loc
   offset 指向该文本，pass arena 在链交替中被销毁，须跨 pass 存活
   至输出期）、synthetic loc、unparse 按区间原文输出、check '$'
   豁免。被换下的旧叶成孤儿，内存归本 pass arena（门面 free no-op），
   随 arena destroy 批量释放。 */
#include "sema/sema_internal.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "engine/class.h"
#include "engine/error.h"
#include "engine/func.h"
#include "engine/optional.h"
#include "engine/ptr.h"
#include "engine/qualifier.h"
#include "engine/slice.h"
#include "engine/struct.h"
#include "engine/type.h"
#include "engine/value.h"
#include "parser/node_assign.h"
#include "parser/node_binary.h"
#include "parser/node_builtin.h"
#include "parser/node_call.h"
#include "parser/node_class_decl.h"
#include "parser/node_class_member.h"
#include "parser/node_construct.h"
#include "parser/node_construct_field.h"
#include "parser/node_func_capture.h"
#include "parser/node_func_decl.h"
#include "parser/node_func_param.h"
#include "parser/node_func_type.h"
#include "parser/node_literal.h"
#include "parser/node_group.h"
#include "parser/node_program.h"
#include "parser/node_rest.h"
#include "parser/node_slice.h"
#include "parser/node_stmt_assert.h"
#include "parser/node_stmt_class.h"
#include "parser/node_stmt_block.h"
#include "parser/node_stmt_defer.h"
#include "parser/node_stmt_do_while.h"
#include "parser/node_stmt_expr.h"
#include "parser/node_stmt_for.h"
#include "parser/node_stmt_foreach.h"
#include "parser/node_stmt_func.h"
#include "parser/node_stmt_if.h"
#include "parser/node_stmt_return.h"
#include "parser/node_stmt_static_assert.h"
#include "parser/node_stmt_struct.h"
#include "parser/node_stmt_switch.h"
#include "parser/node_stmt_type.h"
#include "parser/node_stmt_var.h"
#include "parser/node_stmt_while.h"
#include "parser/node_struct_decl.h"
#include "parser/node_subscript.h"
#include "parser/node_symbol.h"
#include "parser/node_switch_branch.h"
#include "parser/node_ternary.h"
#include "parser/node_tuple.h"

/* 帧绑定：name 为作用域内可见名（pass arena 持有）；func_id 非空
   = 函数定义绑定（callee 解析命中即换 id 叶），NULL = 变量/形参
   遮蔽绑定（同名函数被内层变量遮蔽时 callee 不改写）。 */
typedef struct {
  char *name;
  const char *func_id;
} mnt_binding_t;

/* 作用域帧：prefix 为本帧内函数的结构化路径键前缀；bindings 为
   mnt_binding_t*（vec 外壳经 arena 门面，条目文本进 pass arena，
   随 arena destroy 批量释放，不逐条销毁）。 */
typedef struct {
  char *prefix;
  vec_t *bindings;
} mnt_frame_t;

/* $eq 合成登记（#546 批 3）：name 借用类型表（clux_type_get_name 持有），
   id 借用不动点表；stmt 占位期 NULL（递归合成中/已回滚的条目不在表内，
   占位 NULL 即值字段环——合成中再入，判 unsupported）。 */
typedef struct {
  const char *name;
  const char *id;
  node_t *stmt;
} mnt_eq_entry_t;

typedef struct {
  pipe_ctx_t *ctx;
  clux_sema_t *sema;
  sema_fixpoint_t *fp;
  allocator_t *channel; /* 本 pass arena 门面：节点/vec 分配 */
  allocator_t *scratch; /* engine allocator：location_get 临时文本 */
  vec_t *frames;        /* mnt_frame_t* */
  vec_t *eq_synthed;    /* mnt_eq_entry_t*：$eq 按需合成登记 */
  size_t scope_seq;     /* 块帧序号：键路径消歧（同级兄弟块同名函数） */
  /* 构造钩子帧跟踪（US202612150001 M2-3，spec 规则 11）：__init__/
     __init_copy__ 帧内 self 整体处于 TDZ，p.* = 整体赋值派发
     __init_copy__（构造出生），整体固化成功后离开 TDZ。self 名经
     location_get 借用，挂 channel arena 副本（pass 期存续）。NULL =
     非构造钩子帧，零分流。 */
  const char *hook_self;
  int hook_tdz;
  int failed;
} mnt_env_t;

/* 名字形态：无孩子 SYMBOL / LITERAL_IDENTIFIER 叶（与
   sema_is_name_form 同判据）。 */
static int mnt_is_name_form(node_t *node) {
  return node && vec_get_size(node_get_children(node)) == 0 &&
         (node_get_kind(node) == CLUX_NODE_SYMBOL ||
          node_get_kind(node) == CLUX_NODE_LITERAL_IDENTIFIER);
}

static void *mnt_alloc(mnt_env_t *m, size_t size) {
  return pass_arena_alloc(m->ctx->arena, size);
}

/* pass arena 上字符串副本（含 NUL）。 */
static char *mnt_text(mnt_env_t *m, const char *text, size_t len) {
  char *out = mnt_alloc(m, len + 1);
  if (out) {
    memcpy(out, text, len + 1);
  }
  return out;
}

/* 结构化路径键：模块帧 prefix 为空 → 键即名；嵌套帧 prefix + "." +
   name（"." 分隔与块帧 "bN" 后缀共同保证同级兄弟块同名函数不撞键）。
   上限 512：名字/前缀由源码规模约束，超限按失败处理（防截断撞键）。 */
static char *mnt_join_key(mnt_env_t *m, const char *prefix, const char *name) {
  size_t prefix_len = prefix ? strlen(prefix) : 0;
  size_t name_len = strlen(name);
  size_t sep = prefix_len ? 1 : 0;
  if (prefix_len + sep + name_len + 1 > 512) {
    return NULL;
  }
  char *key = mnt_alloc(m, prefix_len + sep + name_len + 1);
  if (!key) {
    return NULL;
  }
  snprintf(key,
           prefix_len + sep + name_len + 1,
           "%s%s%s",
           prefix ? prefix : "",
           sep ? "." : "",
           name);
  return key;
}

static int mnt_push_frame(mnt_env_t *m, const char *prefix) {
  mnt_frame_t *frame = mnt_alloc(m, sizeof(mnt_frame_t));
  if (!frame) {
    return -1;
  }
  frame->prefix =
      mnt_text(m, prefix ? prefix : "", prefix ? strlen(prefix) : 0);
  frame->bindings = create_vec(m->channel);
  if (!frame->prefix || !frame->bindings) {
    return -1;
  }
  vec_push(m->frames, frame);
  return 0;
}

static void mnt_pop_frame(mnt_env_t *m) {
  vec_pop(m->frames); /* 帧本体/绑定随 arena 批量释放 */
}

static mnt_frame_t *mnt_top_frame(mnt_env_t *m) {
  size_t size = vec_get_size(m->frames);
  return size ? (mnt_frame_t *)vec_get(m->frames, size - 1) : NULL;
}

static int mnt_register(mnt_env_t *m, const char *name, const char *func_id) {
  mnt_frame_t *frame = mnt_top_frame(m);
  if (!frame) {
    return -1;
  }
  mnt_binding_t *binding = mnt_alloc(m, sizeof(mnt_binding_t));
  if (!binding) {
    return -1;
  }
  binding->name = mnt_text(m, name, strlen(name));
  binding->func_id = func_id;
  if (!binding->name) {
    return -1;
  }
  vec_push(frame->bindings, binding);
  return 0;
}

/* 自栈顶向下解析名字（内层遮蔽外层）；返回命中函数绑定的 id，
   命中遮蔽绑定/未命中返回 NULL。 */
static const char *mnt_resolve(mnt_env_t *m, const char *name) {
  for (size_t f = vec_get_size(m->frames); f-- > 0;) {
    mnt_frame_t *frame = (mnt_frame_t *)vec_get(m->frames, f);
    for (size_t b = vec_get_size(frame->bindings); b-- > 0;) {
      mnt_binding_t *binding = (mnt_binding_t *)vec_get(frame->bindings, b);
      if (strcmp(binding->name, name) == 0) {
        return binding->func_id;
      }
    }
  }
  return NULL;
}

static int mnt_visit(mnt_env_t *m, node_t *node);
static void mnt_fix_member_call(mnt_env_t *m, node_t *node);
static void mnt_fix_value_call(mnt_env_t *m, node_t *node);
static node_t *mnt_value(mnt_env_t *m, node_t *node);
static node_t *
mnt_symbol_leaf(mnt_env_t *m, const char *text, const location_t *ref);
static void mnt_type(mnt_env_t *m, node_t *node);
static int mnt_stmt(mnt_env_t *m, node_t *node);
static int mnt_register_shadow(mnt_env_t *m, node_t *captures, node_t *params);

static int mnt_visit_children(mnt_env_t *m, node_t *node) {
  size_t count = vec_get_size(node_get_children(node));
  for (size_t idx = 0; idx < count; idx++) {
    if (mnt_visit(m, node_get_child(node, idx)) != 0) {
      return -1;
    }
  }
  return 0;
}

/* 名字叶文本读取（scratch 通道，调用方负责释放）。 */
static char *mnt_leaf_text(mnt_env_t *m, node_t *leaf) {
  return location_get(node_get_location(leaf), m->scratch);
}

/* 用户源码名判定：名字形态 + 文本不含 '$'（synthetic 实例名/内部
   合成名跳过挂载——$ 是合成名通道，语义上已属内部 id 体系）。 */
static int mnt_is_plain_name(mnt_env_t *m, node_t *leaf) {
  if (!mnt_is_name_form(leaf)) {
    return 0;
  }
  char *text = mnt_leaf_text(m, leaf);
  if (!text) {
    return 0;
  }
  int plain = strchr(text, '$') == NULL;
  allocator_free(m->scratch, (void **)&text);
  return plain;
}

/* 值位置名字叶改写：命中函数绑定（func_id 非空）换 id 叶；命中遮蔽
   绑定（变量/形参/捕获）/未命中（前向声明引用）/合成名（$）不动。
   返回替换叶，NULL = 保持原叶。 */
static node_t *mnt_value_leaf(mnt_env_t *m, node_t *leaf) {
  if (!mnt_is_plain_name(m, leaf)) {
    return NULL;
  }
  char *text = mnt_leaf_text(m, leaf);
  if (!text) {
    m->failed = 1;
    return NULL;
  }
  const char *id = mnt_resolve(m, text);
  allocator_free(m->scratch, (void **)&text);
  if (!id) {
    return NULL;
  }
  node_t *rep =
      sema_ident_leaf(m->ctx, m->channel, id, node_get_location(leaf));
  if (!rep) {
    m->failed = 1;
  }
  return rep;
}

/* 父节点槽位值位置遍历：替换叶写回槽位，其余保持。 */
static void mnt_value_slot(mnt_env_t *m, node_t *parent, size_t slot) {
  node_t *rep = mnt_value(m, node_get_child(parent, slot));
  if (rep) {
    node_set_child(parent, slot, rep);
  }
}

/* 形参列表分槽：TYPE 走类型位置（不改写），DEFAULT 走值位置，跳过
   NAME。 */
static void mnt_params(mnt_env_t *m, node_t *params) {
  if (!params || node_get_kind(params) != CLUX_NODE_FUNC_PARAMS) {
    return;
  }
  size_t count = func_params_node_get_param_count(params);
  for (size_t idx = 0; idx < count; idx++) {
    node_t *param = func_params_node_get_param(params, idx);
    if (!param || node_get_kind(param) != CLUX_NODE_FUNC_PARAM) {
      continue;
    }
    mnt_type(m, func_param_node_get_type(param));
    mnt_value_slot(m, param, CLUX_FUNC_PARAM_DEFAULT);
  }
}

/* 捕获表类型槽（FUNC_PARAMS 容错形态与 flowcheck 同构展开）。 */
static void mnt_capture_types(mnt_env_t *m, node_t *captures) {
  if (!captures) {
    return;
  }
  vec_t *children = node_get_children(captures);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    node_t *child = (node_t *)vec_get(children, idx);
    if (!child) {
      continue;
    }
    if (node_get_kind(child) == CLUX_NODE_FUNC_CAPTURE) {
      mnt_type(m, func_capture_node_get_type(child));
    } else if (node_get_kind(child) == CLUX_NODE_FUNC_PARAMS) {
      mnt_params(m, child);
    }
  }
}

/* 类型位置表达式遍历：零改写（5.12 规则 1——同层同名不同种类合法，
   struct S 与 func S 共存时 var x: S 的 S 不得误换）。唯一处理点 =
   func 类型形参 DEFAULT 属值位置。 */
static void mnt_type(mnt_env_t *m, node_t *node) {
  if (!node) {
    return;
  }
  switch (node_get_kind(node)) {
  case CLUX_NODE_EXPR_BINARY:
    mnt_type(m, binary_node_get_left(node));
    mnt_type(m, binary_node_get_right(node));
    return;
  case CLUX_NODE_EXPR_SUBSCRIPT:
    /* 泛型实例化 T[N]/数组 [N]T 形态（含 TYPE 参数）。 */
    mnt_type(m, subscript_node_get_base(node));
    {
      size_t count = subscript_node_get_arg_count(node);
      for (size_t idx = 0; idx < count; idx++) {
        mnt_type(m, subscript_node_get_arg(node, idx));
      }
    }
    return;
  case CLUX_NODE_EXPR_TUPLE: {
    size_t count = tuple_node_get_elem_count(node);
    for (size_t idx = 0; idx < count; idx++) {
      mnt_type(m, tuple_node_get_elem(node, idx));
    }
    return;
  }
  case CLUX_NODE_EXPR_GROUP:
    mnt_type(m, group_node_get_expr(node));
    return;
  case CLUX_NODE_EXPR_FUNC_TYPE:
    mnt_capture_types(m, func_type_node_get_captures(node));
    mnt_params(m, func_type_node_get_params(node));
    mnt_type(m, func_type_node_get_return(node));
    return;
  default:
    return;
  }
}

/* ---- magic 运算符固化（#546 批 1）：exec magic.c 钩子映射/派发判据的
   mount 侧镜像。跨目标编译不共享 exec static 表，一致性靠 exec Magic*
   回归 + golden 兜底。二元固化无 const 矩阵分叉（exec 权威源
   exec_magic_binary_view 不走 magic_select_hook，判据为 unwrap 后
   CLASS 且钩子在册；const 矩阵仅存在于链族——批 4 范围）；比较族/逻辑非
   的 bool 返回强制归 check 层，此处零重复。 */

/* 二元运算符文本 → 钩子名：15 op，==/!= 共用 __eq__（!= 产物外包 "!"
   取反）。权威源：magic.c magic_binary_hook。 */
static const char *mnt_binary_hook(const char *op) {
  static const struct {
    const char *op;
    const char *hook;
  } k_hooks[] = {
      {"+", "__add__"},
      {"-", "__sub__"},
      {"*", "__mul__"},
      {"/", "__div__"},
      {"%", "__mod__"},
      {"&", "__and__"},
      {"|", "__or__"},
      {"^", "__xor__"},
      {"<<", "__shl__"},
      {">>", "__shr__"},
      {"==", "__eq__"},
      {"!=", "__eq__"},
      {"<", "__lt__"},
      {"<=", "__le__"},
      {">", "__gt__"},
      {">=", "__ge__"},
  };
  for (size_t idx = 0; idx < sizeof(k_hooks) / sizeof(k_hooks[0]); idx++) {
    if (strcmp(op, k_hooks[idx].op) == 0) {
      return k_hooks[idx].hook;
    }
  }
  return NULL;
}

/* 前缀一元运算符文本 → 钩子名（AST 形态 = binary LEFT 缺失、操作数在
   RIGHT，exec_expr_binary 前缀分支同判据）。权威源：magic.c
   magic_prefix_hook；一元 "+" 无映射不派发（返回 NULL）。 */
static const char *mnt_prefix_hook(const char *op) {
  if (strcmp(op, "-") == 0) {
    return "__neg__";
  }
  if (strcmp(op, "~") == 0) {
    return "__bnot__";
  }
  if (strcmp(op, "!") == 0) {
    return "__not__";
  }
  return NULL;
}

/* 值形态取址包裹：后缀 .& binary（无右叶），mnt_fix_member_call 值
   接收者同款。失败返回 NULL（调用方置 failed）。 */
static node_t *mnt_addr_of(mnt_env_t *m, node_t *value) {
  node_t *addr = create_binary_node(m->channel);
  node_t *sym = mnt_symbol_leaf(m, ".&", node_get_location(value));
  if (!addr || !sym) {
    delete_node(&addr);
    delete_node(&sym);
    return NULL;
  }
  node_set_location(addr, node_get_location(value));
  binary_node_set_left(addr, value);
  binary_node_set_symbol(addr, sym);
  return addr;
}

/* ======== #546 批 4：链族固化（index/slice，T4.1） ========
   exec magic_index_view/magic_slice_view 的编译期同构：v[i] / a[lo:hi]
   整节点换普通调用 `C.__index__(v.&, i)` / `C.__slice__(a.&, lo, hi)`
   （点号键与方法本体挂载键同源，sema_fixpoint_func_id 幂等——先遇
   调用点后遇本体同号）。 */

/* 链族 const 矩阵选钩子（exec magic_select_hook 逐字镜像，check 层
   check_magic_select_hook 同构）：const 接收者仅认 fallback 钩子名——
   仅有 prefer 不固化（丢 const 的拒绝诊断归 check 层收口，mount 不产
   错误，exec 兜底同形）；非 const prefer 优先、fallback 降级（加
   const 安全，safe_cast 吸收）。链断返回 NULL（原形态保留）。 */
static const char *mnt_select_chain_hook(clux_type_t *raw,
                                         clux_type_t *host,
                                         const char *prefer,
                                         const char *fallback) {
  int is_const = clux_type_is_const(raw);
  int has_prefer = clux_class_is_method(host, prefer);
  int has_fallback = clux_class_is_method(host, fallback);
  if (is_const) {
    return has_fallback ? fallback : NULL;
  }
  return has_prefer ? prefer : (has_fallback ? fallback : NULL);
}

/* 钩子返回类型判 PTR——index 固化的 .* 包裹判据（exec magic_index_view
   补 deref 产元素视图的编译期等价）。查询通道与 check_magic_invoke_hook
   同款：clux_context_class_attr 取 method 值 + clux_func_get_return_type。
   返回类型 unwrap 后为 PTR 返回 1，非 PTR 返回 0，查询失败/签名未定
   返回 -1（调用方整体降级不固化，保 exec 兜底）。 */
static int mnt_hook_returns_ptr(mnt_env_t *m,
                                clux_type_t *host,
                                const char *hook,
                                const location_t *ref) {
  clux_value_t *method =
      clux_context_class_attr(m->ctx->engine, host, hook, ref);
  if (!method || clux_value_is_error(method)) {
    return -1;
  }
  clux_type_t *rtype = clux_func_get_return_type(clux_value_get_type(method));
  if (!rtype) {
    return -1;
  }
  clux_type_t *base = clux_type_unwrap(rtype);
  if (!base) {
    base = rtype;
  }
  return clux_type_get_kind(base) == CLUX_TYPE_PTR ? 1 : 0;
}

/* "0usize" 数值叶（slice lo 缺省补全，exec magic_slice_view 同款值）：
   文本用 static 串（跨 pass 天然存活，mnt_symbol_leaf 的 arena 复制仅
   服务挂载 id/符号名），synthetic loc 与既有叶协议一致；usize 后缀供
   输出期定类型（cbe 渲染期剥除，批 24c）。 */
static node_t *mnt_usize_zero(mnt_env_t *m, const location_t *ref) {
  static char k_zero[] = "0usize";
  node_t *node = create_literal_numeric_node(m->channel);
  if (!node) {
    return NULL;
  }
  location_t loc = *ref;
  loc.begin.offset = k_zero;
  loc.end.offset = k_zero + strlen(k_zero);
  location_mark_synthetic(&loc);
  node_set_location(node, &loc);
  return node;
}

/* 链族钩子调用 callee 叶：点号键（"C.__x__"，与方法本体挂载键同源）→
   fixpoint id（幂等）→ id 叶。失败置 failed 返回 NULL（仅在确定固化
   后调用，失败语义 = OOM 硬失败）。 */
static node_t *mnt_chain_callee(mnt_env_t *m,
                                clux_type_t *host,
                                const char *hook,
                                const location_t *ref) {
  const char *class_name = clux_type_get_name(host);
  char *key = class_name ? mnt_join_key(m, class_name, hook) : NULL;
  if (!key) {
    m->failed = 1;
    return NULL;
  }
  const char *id = sema_fixpoint_func_id(m->fp, key);
  if (!id) {
    m->failed = 1;
    return NULL;
  }
  return sema_ident_leaf(m->ctx, m->channel, id, ref);
}

/* ======== #546 批 3：$eq 按需合成（类型判等编译期折叠） ========
   无 __eq__ 钩子的 class 与 struct（运算全部内建，无方法表）在
   ==/!= 比较点按需合成
   `func C$$eq(self: *C, o: *C) -> bool { return <逐字段判等>; }`，
   本比较点整节点固化为普通调用（NE 外包 "!"，批 1 同协议）：
   - 钩子优先（delta-design 2.4）：__eq__ 在册走批 1 magic_fix 点号键
     通道，本段不参与；
   - 方案 B 直产终端形态：合成体在 mnt_visit 完成后追加挂载（不进树
     内遍历，零重入），体内节点无 typecheck 锚点（sema_get_node_type
     键 = 原节点指针）——字段访问直产 PTR_MEMBER（self/o 形参为 *C，
     cbe 渲 left->field，批 31 节点协议）、str 字段比较显式带 $str
     TYPE 槽（批 22 协议——cbe 缺槽渲原生指针判等，语义错误）、class
     值字段产 id 叶调用（实参包 .&）；
   - 指针字段白名单分流：PTR 走原生 ==（地址比较，白皮书 §5.5）——
     分叉判据 unwrap + 剥 OUT 后不剥 PTR（与 magic_base 故意不同），
     指针形态天然不命中 CLASS 分叉；标量族/枚举/BOOL 原生 ==；
     白名单外字段类型（tuple/optional/array/slice/union/func 等）
     整类降级 unsupported——本比较点不折叠，落 exec 通道兜底；
   - 防环：eq_synthed 表占位协议——递归合成前 push stmt=NULL 条目，
     嵌套合成命中 NULL 条目即值字段环（值环即无限大小，防御性）判
     unsupported；unsupported 时 vec_pop 回滚占位（防后续同类的 ==
     命中无体条目产生悬空调用点；fixpoint 孤儿 id 条目无害不清理）；
   - display 定夺：mount 期显式 sema_fixpoint_set_display("C$$eq")——
     若依赖 output 未定夺回退 key 尾段，多类合成会撞裸名 "$eq"；cbe
     naming $→_ 逐字符映射得 C__eq，与 __eq__ 钩子（C___eq__）不冲突；
   - 合成体定义名叶产自 sema_ident_leaf(id)：output 按叶前缀 $f$ 消解
     display——未走挂载改写的定义名必须天然为 id 叶；
   - 失败语义：返回 NULL 且 m->failed==0 = unsupported（整体降级）；
     返回 NULL 且 failed==1 = OOM（上冒报错）。零字段 class 无比较
     语义不合成。 */
static const char *
mnt_eq_callee_id(mnt_env_t *m, clux_type_t *type, const location_t *ref);

/* 前缀指针类型 *name（classhook_ptr_type 同构）：节点 loc 完整跨越
   合成文本 "*name"（mount_arena 自持）——TYPE 槽按 loc 原文判指针
   形态是消费面判据。 */
static node_t *
mnt_eq_ptr_type(mnt_env_t *m, const char *name, const location_t *ref) {
  node_t *sym = mnt_symbol_leaf(m, "*", ref);
  node_t *inner = sym ? sema_ident_leaf(m->ctx, m->channel, name, ref) : NULL;
  node_t *binary = inner ? create_binary_node(m->channel) : NULL;
  if (!binary) {
    return NULL;
  }
  size_t len = strlen(name);
  pass_arena_t *text_arena = (m->ctx->sema && m->ctx->sema->mount_arena)
                                 ? m->ctx->sema->mount_arena
                                 : m->ctx->arena;
  char *owned = pass_arena_alloc(text_arena, len + 2);
  if (!owned) {
    return NULL;
  }
  owned[0] = '*';
  memcpy(owned + 1, name, len + 1);
  location_t loc = *ref;
  loc.begin.offset = owned;
  loc.end.offset = owned + len + 1;
  location_mark_synthetic(&loc);
  node_set_location(binary, &loc);
  binary_node_set_left(binary, NULL);
  binary_node_set_symbol(binary, sym);
  binary_node_set_right(binary, inner);
  return binary;
}

/* <base>.<field>：PTR_MEMBER 终端形态（base 为指针形参，cbe 渲
   left->field）；字段访问名叶每次新建（节点不可复挂）。 */
static node_t *mnt_eq_member_of(mnt_env_t *m,
                                const char *base,
                                const char *field,
                                const location_t *ref) {
  node_t *base_leaf = sema_ident_leaf(m->ctx, m->channel, base, ref);
  node_t *field_leaf =
      base_leaf ? sema_ident_leaf(m->ctx, m->channel, field, ref) : NULL;
  node_t *sym = field_leaf ? mnt_symbol_leaf(m, ".", ref) : NULL;
  node_t *member = sym ? create_ptr_member_node(m->channel) : NULL;
  if (!member) {
    return NULL;
  }
  node_set_location(member, ref);
  binary_node_set_left(member, base_leaf);
  binary_node_set_symbol(member, sym);
  binary_node_set_right(member, field_leaf);
  return member;
}

/* 标量族白名单：整数/浮点/bool/isize/usize/enum——原生 == 直接可判。 */
static int mnt_eq_scalar_kind(clux_type_kind_t kind) {
  switch (kind) {
  case CLUX_TYPE_I8:
  case CLUX_TYPE_I16:
  case CLUX_TYPE_I32:
  case CLUX_TYPE_I64:
  case CLUX_TYPE_U8:
  case CLUX_TYPE_U16:
  case CLUX_TYPE_U32:
  case CLUX_TYPE_U64:
  case CLUX_TYPE_F32:
  case CLUX_TYPE_F64:
  case CLUX_TYPE_BOOL:
  case CLUX_TYPE_ISIZE:
  case CLUX_TYPE_USIZE:
  case CLUX_TYPE_ENUM:
    return 1;
  default:
    return 0;
  }
}

/* self.f == o.f 比较单元（白名单分类见段头）。返回 NULL = unsupported
   （或 OOM，failed 已置）。 */
static node_t *mnt_eq_field_unit(mnt_env_t *m,
                                 const char *fname,
                                 clux_type_t *ftype,
                                 const location_t *ref) {
  clux_type_t *base = ftype ? clux_type_unwrap(ftype) : NULL;
  if (!base || !fname) {
    return NULL; /* 类型不可达：unsupported 容错 */
  }
  clux_type_kind_t kind = clux_type_get_kind(base);
  if (mnt_eq_scalar_kind(kind) || kind == CLUX_TYPE_PTR) {
    /* 标量/枚举/指针：原生 ==（指针即地址比较）。 */
    node_t *left = mnt_eq_member_of(m, "self", fname, ref);
    node_t *right = left ? mnt_eq_member_of(m, "o", fname, ref) : NULL;
    node_t *sym = right ? mnt_symbol_leaf(m, "==", ref) : NULL;
    node_t *binary = sym ? create_binary_node(m->channel) : NULL;
    if (!binary) {
      return NULL;
    }
    node_set_location(binary, ref);
    binary_node_set_left(binary, left);
    binary_node_set_symbol(binary, sym);
    binary_node_set_right(binary, right);
    return binary;
  }
  if (kind == CLUX_TYPE_STR) {
    /* str：内容比较（strcmp）显式带 $str TYPE 槽。 */
    node_t *left = mnt_eq_member_of(m, "self", fname, ref);
    node_t *right = left ? mnt_eq_member_of(m, "o", fname, ref) : NULL;
    node_t *sym = right ? mnt_symbol_leaf(m, "==", ref) : NULL;
    node_t *unit = sym ? create_binary_node(m->channel) : NULL;
    node_t *str_leaf =
        unit ? sema_ident_leaf(m->ctx, m->channel, "$str", ref) : NULL;
    if (!str_leaf) {
      return NULL;
    }
    node_set_location(unit, ref);
    binary_node_set_left(unit, left);
    binary_node_set_symbol(unit, sym);
    binary_node_set_right(unit, right);
    binary_node_set_type(unit, str_leaf);
    return unit;
  }
  if (kind == CLUX_TYPE_CLASS || kind == CLUX_TYPE_STRUCT) {
    /* class/struct 值字段：递归判等（$eq/__eq__ 同 id 通道），实参值
       形态包 .&（本分叉不剥 PTR——指针字段已走原生 == 不可达此处）。
       struct 字段类型同构 clux_struct_field_t，递归通道无分叉。 */
    const char *cid = mnt_eq_callee_id(m, base, ref);
    if (!cid) {
      return NULL; /* unsupported 降级 / OOM 上冒（failed 已置） */
    }
    node_t *callee = sema_ident_leaf(m->ctx, m->channel, cid, ref);
    node_t *call = callee ? create_call_node(m->channel) : NULL;
    node_t *self_arg = call ? mnt_eq_member_of(m, "self", fname, ref) : NULL;
    if (self_arg) {
      self_arg = mnt_addr_of(m, self_arg);
    }
    node_t *o_arg = self_arg ? mnt_eq_member_of(m, "o", fname, ref) : NULL;
    if (o_arg) {
      o_arg = mnt_addr_of(m, o_arg);
    }
    if (!call || !self_arg || !o_arg) {
      m->failed = 1;
      return NULL;
    }
    node_set_location(call, ref);
    call_node_set_callee(call, callee);
    call_node_add_arg(call, self_arg);
    call_node_add_arg(call, o_arg);
    return call;
  }
  return NULL; /* 白名单外字段类型：unsupported */
}

/* 左结合 && 折叠：acc && unit。失败置 failed 返回 NULL。 */
static node_t *mnt_eq_fold_and(mnt_env_t *m,
                               node_t *acc,
                               node_t *unit,
                               const location_t *ref) {
  node_t *sym = mnt_symbol_leaf(m, "&&", ref);
  node_t *binary = sym ? create_binary_node(m->channel) : NULL;
  if (!binary) {
    m->failed = 1;
    return NULL;
  }
  node_set_location(binary, ref);
  binary_node_set_left(binary, acc);
  binary_node_set_symbol(binary, sym);
  binary_node_set_right(binary, unit);
  return binary;
}

/* $eq 函数体合成：逐字段单元 && 折叠 → return 语句 → 函数壳逐槽构造
   （classhook_synth_method 先例）。定义名叶 = id 叶（段头协议）。
   返回 STMT_FUNC；NULL 按 failed 语义上抛。 */
static node_t *mnt_eq_build(mnt_env_t *m,
                            clux_type_t *type,
                            const char *id,
                            const location_t *ref) {
  const char *name = clux_type_get_name(type);
  if (!name) {
    return NULL;
  }
  /* 字段枚举按宿主 kind 分派（meta 布局 class/struct 不同，API 不可
     混用；字段结构同构 clux_struct_field_t）。 */
  int host_is_struct = clux_type_get_kind(type) == CLUX_TYPE_STRUCT;
  size_t count = host_is_struct ? clux_struct_field_count(type)
                                : clux_class_field_count(type);
  if (count == 0) {
    return NULL; /* 零字段：无比较语义不合成 */
  }
  node_t *acc = NULL;
  for (size_t idx = 0; idx < count; idx++) {
    const clux_struct_field_t *field = host_is_struct
                                           ? clux_struct_get_field(type, idx)
                                           : clux_class_get_field(type, idx);
    node_t *unit = field && field->name
                       ? mnt_eq_field_unit(m, field->name, field->type, ref)
                       : NULL;
    if (!unit) {
      return NULL; /* unsupported / OOM（failed 已置即上冒） */
    }
    acc = acc ? mnt_eq_fold_and(m, acc, unit, ref) : unit;
    if (m->failed) {
      return NULL;
    }
  }
  node_t *keyword = mnt_symbol_leaf(m, "func", ref);
  node_t *name_node =
      keyword ? sema_ident_leaf(m->ctx, m->channel, id, ref) : NULL;
  node_t *decl = name_node ? create_func_decl_node(m->channel) : NULL;
  node_t *self_name =
      decl ? sema_ident_leaf(m->ctx, m->channel, "self", ref) : NULL;
  node_t *self_ptr = self_name ? mnt_eq_ptr_type(m, name, ref) : NULL;
  node_t *self_param = self_ptr ? create_func_param_node(m->channel) : NULL;
  node_t *params = self_param ? create_func_params_node(m->channel) : NULL;
  node_t *o_name =
      params ? sema_ident_leaf(m->ctx, m->channel, "o", ref) : NULL;
  node_t *o_ptr = o_name ? mnt_eq_ptr_type(m, name, ref) : NULL;
  node_t *o_param = o_ptr ? create_func_param_node(m->channel) : NULL;
  node_t *ret =
      o_param ? sema_ident_leaf(m->ctx, m->channel, "bool", ref) : NULL;
  node_t *body = ret ? create_stmt_block_node(m->channel) : NULL;
  node_t *rtn = body ? create_stmt_return_node(m->channel) : NULL;
  node_t *stmt = rtn ? create_stmt_func_node(m->channel) : NULL;
  if (!stmt) {
    m->failed = 1;
    return NULL;
  }
  node_set_location(rtn, ref);
  stmt_return_node_set_value(rtn, acc);
  stmt_block_node_add_stmt(body, rtn);
  node_set_location(decl, ref);
  func_decl_node_set_keyword(decl, keyword);
  func_decl_node_set_name(decl, name_node);
  func_decl_node_set_generics(decl, NULL); /* 合成体非泛型 */
  func_decl_node_set_captures(decl, NULL);
  func_param_node_set_name(self_param, self_name);
  func_param_node_set_type(self_param, self_ptr);
  func_params_node_add_param(params, self_param);
  func_param_node_set_name(o_param, o_name);
  func_param_node_set_type(o_param, o_ptr);
  func_params_node_add_param(params, o_param);
  func_decl_node_set_params(decl, params);
  func_decl_node_set_return(decl, ret);
  func_decl_node_set_body(decl, body);
  node_set_location(stmt, ref);
  stmt_func_node_set_func_decl(stmt, decl);
  stmt_func_node_set_export(stmt, NULL);
  stmt_func_node_set_comptime(stmt, NULL);
  return stmt;
}

/* 判等 callee id 取号（钩子优先 → 登记表命中 → 按需合成）：
   返回 id；NULL = unsupported（failed==0）或 OOM（failed==1）。 */
static const char *
mnt_eq_callee_id(mnt_env_t *m, clux_type_t *type, const location_t *ref) {
  const char *name = clux_type_get_name(type);
  if (!name) {
    m->failed = 1;
    return NULL;
  }
  if (clux_type_get_kind(type) == CLUX_TYPE_CLASS &&
      clux_class_is_method(type, "__eq__")) {
    /* 钩子优先：批 1 点号键同源——调用点与本体同号，无需合成。
       is_method 限 CLASS（struct 无方法表，meta 布局不同防误读）。 */
    char *key = mnt_join_key(m, name, "__eq__");
    const char *id = key ? sema_fixpoint_func_id(m->fp, key) : NULL;
    if (!id) {
      m->failed = 1;
      return NULL;
    }
    return id;
  }
  for (size_t idx = 0; idx < vec_get_size(m->eq_synthed); idx++) {
    mnt_eq_entry_t *entry = (mnt_eq_entry_t *)vec_get(m->eq_synthed, idx);
    if (entry && strcmp(entry->name, name) == 0) {
      if (!entry->stmt) {
        return NULL; /* 占位命中 = 值字段环：unsupported */
      }
      return entry->id;
    }
  }
  char *key = mnt_join_key(m, name, "$eq");
  const char *id = key ? sema_fixpoint_func_id(m->fp, key) : NULL;
  if (!id) {
    m->failed = 1;
    return NULL;
  }
  /* display 定夺 "C$$eq"（pass arena 文本仅供本次 fp_dup 拷贝）。 */
  size_t len = strlen(name);
  char *display = mnt_alloc(m, len + 5);
  if (display) {
    memcpy(display, name, len);
    memcpy(display + len, "$$eq", 5); /* 含 NUL */
  }
  if (!display || sema_fixpoint_set_display(m->fp, id, display) != 0) {
    m->failed = 1;
    return NULL;
  }
  mnt_eq_entry_t *entry = mnt_alloc(m, sizeof(mnt_eq_entry_t));
  if (!entry) {
    m->failed = 1;
    return NULL;
  }
  entry->name = name; /* 借用类型表（clux_type_get_name 持有） */
  entry->id = id;
  entry->stmt = NULL;
  vec_push(m->eq_synthed, entry);
  node_t *stmt = mnt_eq_build(m, type, id, ref);
  if (!stmt) {
    vec_pop(m->eq_synthed); /* 回滚占位：无体条目不可被后续命中 */
    return NULL;
  }
  entry->stmt = stmt;
  /* T2.2 登记接线：合成判等核登记为 magic 豁免（比较点消费与合成同点
     发生，typecheck 不再途经引用——不登记则 unused 报根误报合成体）。
     D4「$eq 折叠消费 | typecheck」行的落点偏差：#546 批 3 折叠已前移
     mount，本点即消费点。 */
  (void)use_mark_exempt(m->ctx->uses, id, USE_EXEMPT_MAGIC);
  return id;
}

/* 值位置表达式遍历（mnt_visit 的表达式半边，镜像 flowcheck flowcheck_walk_value
   分派）：名字叶按作用域栈解析命中函数绑定换 id 叶；容器改子槽返回
   NULL、名字叶返回替换叶。"."/"::" 右侧为成员名（字段/成员访问）非
   引用点不改写；CALL 入口先过 mnt_fix_member_call（嵌套调用同规）。 */
/* US202612150001 M2-3（spec 规则 11）：构造钩子帧内 self.* 整体解引用
   且 self 尚处 TDZ（无整体固化）。命中时 class 赋值链固化改派
   __init_copy__（构造出生）而非 __assign__；整体固化成功即离开 TDZ。
   形态判据镜像 flowcheck_out_deref_fulfill：EXPR_BINARY + ".*" +
   RIGHT 为 NULL（一元后缀）+ base 名叶。base 名叶非名字形态 /
   非构造钩子帧零命中（hook_self NULL 短路）。 */
static int mnt_ctor_tdz_hit(mnt_env_t *m, node_t *left) {
  if (!m->hook_self || !m->hook_tdz ||
      node_get_kind(left) != CLUX_NODE_EXPR_BINARY ||
      binary_node_get_right(left)) {
    return 0;
  }
  node_t *symbol = binary_node_get_symbol(left);
  if (!symbol || !location_is(node_get_location(symbol), ".*")) {
    return 0;
  }
  node_t *base = binary_node_get_left(left);
  if (!mnt_is_name_form(base)) {
    return 0;
  }
  char *text = mnt_leaf_text(m, base);
  if (!text) {
    m->failed = 1; /* location_get 失败：按 pass 失败处理 */
    return 0;
  }
  int hit = strcmp(text, m->hook_self) == 0;
  allocator_free(m->scratch, (void **)&text);
  return hit;
}

/* US202612150001 M2-4（spec 规则 12）：out 出生写目标形态——后缀 .*
   整体解引用（形态判据镜像 mnt_ctor_tdz_hit 前半）。命中 + 解引用结果
   带 const 即出生写：检查期 const 静态拒绝只对 out 出生豁免放行 const
   pointee 的写（普通 const 写在 check 即拒，零到达 mount）。 */
static int mnt_out_const_deref_shape(node_t *left) {
  if (node_get_kind(left) != CLUX_NODE_EXPR_BINARY ||
      binary_node_get_right(left)) {
    return 0;
  }
  node_t *symbol = binary_node_get_symbol(left);
  return symbol && location_is(node_get_location(symbol), ".*");
}

/* M2-4（规则 12 出生写 cast）：擦除规则 14 只擦 out——*out const T 收敛
   *const T，C 签名保留 const（规则 2 禁写契约对 FFI 存活）。出生写在 C 层
   经 cast away const 完成等价语义：base 包 (base as *<pointee>) 再外包
   .*，cbe 渲 (*(<T> *)(base)) = v（目标本体是调用方非 const 内存，非
   UB）。原 deref 节点三槽清 NULL 孤儿化（as_fix 固化同协议）。失败返回
   0（调用方置 failed——OOM 与不支持不再区分，const pointee 无名即不
   可渲）。 */
static int
mnt_birth_write_cast(mnt_env_t *m, node_t *assign, clux_type_t *pointee) {
  node_t *old = assign_node_get_left(assign);
  const location_t *ref = node_get_location(old);
  const char *name = clux_type_get_name(pointee);
  node_t *as_sym = name ? mnt_symbol_leaf(m, "as", ref) : NULL;
  node_t *as_type = as_sym ? mnt_eq_ptr_type(m, name, ref) : NULL;
  node_t *as_node = as_type ? create_binary_node(m->channel) : NULL;
  node_t *deref_sym = as_node ? mnt_symbol_leaf(m, ".*", ref) : NULL;
  node_t *deref = deref_sym ? create_binary_node(m->channel) : NULL;
  if (!deref) {
    if (as_node) {
      binary_node_set_left(as_node, NULL);
      delete_node(&as_node);
    }
    delete_node(&deref_sym);
    delete_node(&as_type);
    delete_node(&as_sym);
    return 0;
  }
  node_set_location(as_node, ref);
  binary_node_set_left(as_node, binary_node_get_left(old));
  binary_node_set_symbol(as_node, as_sym);
  binary_node_set_right(as_node, as_type);
  node_set_location(deref, ref);
  binary_node_set_left(deref, as_node);
  binary_node_set_symbol(deref, deref_sym);
  binary_node_set_right(deref, NULL);
  binary_node_set_left(old, NULL);
  binary_node_set_symbol(old, NULL);
  binary_node_set_right(old, NULL);
  assign_node_set_left(assign, deref);
  return 1;
}

static node_t *mnt_value(mnt_env_t *m, node_t *node) {
  if (!node) {
    return NULL;
  }
  switch (node_get_kind(node)) {
  case CLUX_NODE_SYMBOL:
  case CLUX_NODE_LITERAL_IDENTIFIER:
    return mnt_value_leaf(m, node);
  case CLUX_NODE_EXPR_ASSIGN: {
    /* #546 批 4 T4.2：class 赋值链固化（exec_magic_assign_view :537-586
       协议编译期化，前置取型——type_results 键 = 原节点指针，改写前取）。
       host = left unwrap（剥 OUT）后 CLASS 且带 __assign__、目标非
       const（const 目标 exec 不派发，撕写保护报错归 check/exec）、rhs
       存在才固化。rhs 传参形态镜像 exec :556-562——rhs 类型（不
       unwrap）为 PTR 原样直传，否则包 .&。整节点移交 call 单一所有，
       三槽清 NULL 成孤儿归 pass arena；__assign__ 必须返 void 的契约
       检查归 check 层（mount 不重复校验）。
       US202612150001 M2-3（spec 规则 11）：构造钩子帧内 TDZ 态
       self.* 整体赋值改派 __init_copy__（构造出生，不进 $assign$），
       整体固化成功后 self 离开 TDZ（后续整体赋值回 __assign__）；无
       __init_copy__ 方法回退 __assign__；字段赋值不影响整体 TDZ 位。 */
    node_t *as_left = assign_node_get_left(node);
    clux_type_t *as_raw = as_left ? sema_get_node_type(m->sema, as_left) : NULL;
    clux_type_t *as_host = as_raw ? clux_type_unwrap(as_raw) : NULL;
    node_t *as_rhs = assign_node_get_value(node);
    clux_type_t *as_rhs_raw =
        as_rhs ? sema_get_node_type(m->sema, as_rhs) : NULL;
    int as_fix = as_host && clux_type_get_kind(as_host) == CLUX_TYPE_CLASS &&
                 !clux_type_is_const(as_raw) &&
                 clux_class_is_method(as_host, "__assign__") && as_rhs;
    int as_ctor = as_fix && mnt_ctor_tdz_hit(m, as_left) &&
                  clux_class_is_method(as_host, "__init_copy__");
    mnt_value_slot(m, node, CLUX_EXPR_ASSIGN_LEFT);
    mnt_value_slot(m, node, CLUX_EXPR_ASSIGN_VALUE);
    /* US202612150001 M2-4（规则 12 出生写 cast）：slot 递归后 left 未被替换
       （deref 固化路径归 as_fix 通道，指针校验互斥）+ 解引用结果带 const +
       后缀 .* 整体解引用形态即 out const 出生写——包 cast away const。
       与 as_fix 互斥：固化要求非 const，出生写要求 const。 */
    node_t *live_left = node_get_child(node, CLUX_EXPR_ASSIGN_LEFT);
    if (!as_fix && !m->failed && live_left == as_left && as_raw &&
        clux_type_is_const(as_raw) && mnt_out_const_deref_shape(live_left)) {
      if (!mnt_birth_write_cast(m, node, as_host) && !m->failed) {
        m->failed = 1;
      }
    }
    if (as_fix && !m->failed) {
      node_t *callee =
          mnt_chain_callee(m,
                           as_host,
                           as_ctor ? "__init_copy__" : "__assign__",
                           node_get_location(node));
      node_t *call = callee ? create_call_node(m->channel) : NULL;
      if (call) {
        node_set_location(call, node_get_location(node));
        call_node_set_callee(call, callee);
      }
      node_t *self_arg =
          call ? mnt_addr_of(m, node_get_child(node, CLUX_EXPR_ASSIGN_LEFT))
               : NULL;
      node_t *rhs_arg = NULL;
      if (call) {
        rhs_arg = node_get_child(node, CLUX_EXPR_ASSIGN_VALUE);
        if (rhs_arg &&
            (!as_rhs_raw || clux_type_get_kind(as_rhs_raw) != CLUX_TYPE_PTR)) {
          rhs_arg = mnt_addr_of(m, rhs_arg);
        }
      }
      if (!call || !self_arg || !rhs_arg) {
        if (self_arg) {
          binary_node_set_left(self_arg, NULL); /* 槽产物防级联删除 */
        }
        if (rhs_arg &&
            rhs_arg != node_get_child(node, CLUX_EXPR_ASSIGN_VALUE)) {
          binary_node_set_left(rhs_arg, NULL);
          delete_node(&rhs_arg);
        }
        delete_node(&self_arg);
        delete_node(&call);
        m->failed = 1;
        return NULL;
      }
      call_node_add_arg(call, self_arg);
      call_node_add_arg(call, rhs_arg);
      node_set_child(node, CLUX_EXPR_ASSIGN_LEFT, NULL);
      node_set_child(node, CLUX_EXPR_ASSIGN_SYMBOL, NULL);
      node_set_child(node, CLUX_EXPR_ASSIGN_VALUE, NULL);
      if (as_ctor) {
        m->hook_tdz = 0; /* 整体固化成功：self 离开 TDZ */
      }
      return call;
    }
    return NULL;
  }
  case CLUX_NODE_EXPR_BINARY: {
    /* 成员访问 binary 右侧不改写：字段/属性名（func 值字段的
       s.cb(...) 场景字段名与模块级函数同名时误换即破坏分派）。 */
    node_t *symbol = binary_node_get_symbol(node);
    char *op = symbol ? mnt_leaf_text(m, symbol) : NULL;
    if (symbol && !op) {
      m->failed = 1;
      return NULL;
    }
    int member = op && (strcmp(op, ".") == 0 || strcmp(op, "::") == 0);
    /* M2-7b 批 20：`.!` 后缀断言取载荷糖改写为 #take 内建（exec/check
       两侧同走 clux_context_take，语义同构）。判别通道借 EXPR_BUILTIN
       TYPE 槽复用批 16 的 is_none/take 通道回填逻辑。类型取于
       mnt_value 替换前（type_results 键是原节点指针，typecheck 检查点
       已对 left 登记）；?T base 为 PTR/STR（尾星零开销表示）填 $ptr，
       其余填 $opt（channel_builtins 同判据）。非 optional/无类型不强
       改写，cbe 按缺槽显式拒绝。
       M2-7b 批 22：EXPR_BINARY 扩 TYPE 槽（4 槽，TYPE=3）——str 的
       ==/!= 是内容比较语义（strcmp 判等，C 表示 const char* 指针判等
       不等价），left 类型 unwrap 后为 STR 时回填 $str 合成叶（$
       前缀用户不可达，cbe printer 只作 location_is 判据永不渲出）。
       类型同样取于替换前；非 str/无类型不强填，cbe 缺槽渲原生比较。 */
    node_t *take_left = node_get_child(node, CLUX_EXPR_BINARY_LEFT);
    int take_sugar = op && strcmp(op, ".!") == 0 &&
                     !node_get_child(node, CLUX_EXPR_BINARY_RIGHT) && take_left;
    clux_type_t *take_type =
        take_sugar ? sema_get_node_type(m->sema, take_left) : NULL;
    clux_type_t *take_base =
        take_type && clux_type_get_kind(take_type) == CLUX_TYPE_OPTIONAL
            ? clux_type_get_optional_base(take_type)
            : NULL;
    node_t *eq_right = node_get_child(node, CLUX_EXPR_BINARY_RIGHT);
    int str_eq = op && (strcmp(op, "==") == 0 || strcmp(op, "!=") == 0) &&
                 take_left && eq_right;
    clux_type_t *str_eq_type =
        str_eq ? sema_get_node_type(m->sema, take_left) : NULL;
    clux_type_t *str_eq_base =
        str_eq_type ? clux_type_unwrap(str_eq_type) : NULL;
    /* #546 批 1：magic 运算符固化候选（类型/判据全部取于
       mnt_value_slot 改写前——typecheck 结果表键是原节点指针）。
       二元（left+right 齐）与一元前缀（left 缺、right 为操作数）共用
       判据：unwrap（OUT 链再剥）后为 CLASS 且钩子在册。self 通道 =
       二元 left/一元 right 操作数；rhs 传参形态镜像 exec：非 PTR 包
       .&，指针原样。str_eq（STR）与 magic（CLASS）按类型互斥。 */
    int magic_ne = op && strcmp(op, "!=") == 0 && take_left && eq_right;
    const char *magic_hook =
        op ? (take_left && eq_right    ? mnt_binary_hook(op)
              : !take_left && eq_right ? mnt_prefix_hook(op)
                                       : NULL)
           : NULL;
    clux_type_t *magic_type =
        magic_hook
            ? sema_get_node_type(m->sema, take_left ? take_left : eq_right)
            : NULL;
    clux_type_t *magic_base = magic_type ? clux_type_unwrap(magic_type) : NULL;
    int magic_by_ptr =
        magic_base && clux_type_get_kind(magic_base) == CLUX_TYPE_PTR;
    if (magic_by_ptr) {
      magic_base = clux_type_unwrap(clux_type_get_ptr_base(magic_base));
    }
    clux_type_t *magic_rhs_type = magic_hook && take_left && eq_right
                                      ? sema_get_node_type(m->sema, eq_right)
                                      : NULL;
    clux_type_t *magic_rhs_base =
        magic_rhs_type ? clux_type_unwrap(magic_rhs_type) : NULL;
    int magic_fix = magic_base &&
                    clux_type_get_kind(magic_base) == CLUX_TYPE_CLASS &&
                    clux_class_is_method(magic_base, magic_hook);
    /* M2-7b 批 31：指针接收者 member 访问——left 类型 unwrap 后为
       PTR 时将本节点替换为 PTR_MEMBER 专用节点（cbe 渲 left->field；
       clux 的 p.x 指针自动解引用语义与 C 的 -> 同构）。类型取于替换
       前；非指针/无类型不替换，维持 binary "."（struct 值接收者原
       形态）。 */
    int ptr_member = op && strcmp(op, ".") == 0 && take_left && eq_right;
    clux_type_t *member_type =
        ptr_member ? sema_get_node_type(m->sema, take_left) : NULL;
    /* #546 批 4 T4.2：后缀 .* 解引用固化候选——left 类型 unwrap（剥
       OUT，批 3 分叉同款；不剥 PTR——指针走引擎原生 deref 不固化）后
       CLASS 且钩子在册。类型/判据全部取于 mnt_value_slot 改写前。 */
    int deref_form = op && strcmp(op, ".*") == 0 && take_left && !eq_right;
    clux_type_t *deref_raw =
        deref_form ? sema_get_node_type(m->sema, take_left) : NULL;
    clux_type_t *deref_host = deref_raw ? clux_type_unwrap(deref_raw) : NULL;
    const char *deref_hook = NULL;
    if (deref_host && clux_type_get_kind(deref_host) == CLUX_TYPE_CLASS) {
      deref_hook = mnt_select_chain_hook(
          deref_raw, deref_host, "__deref__", "__const_deref__");
    }
    allocator_free(m->scratch, (void **)&op);
    mnt_value_slot(m, node, CLUX_EXPR_BINARY_LEFT);
    if (!member) {
      mnt_value_slot(m, node, CLUX_EXPR_BINARY_RIGHT);
    }
    if (str_eq && str_eq_base &&
        clux_type_get_kind(str_eq_base) == CLUX_TYPE_STR && !m->failed &&
        !node_get_child(node, CLUX_EXPR_BINARY_TYPE)) {
      node_t *leaf =
          sema_ident_leaf(m->ctx, m->channel, "$str", node_get_location(node));
      if (!leaf) {
        m->failed = 1;
        return NULL;
      }
      binary_node_set_type(node, leaf);
    }
    if (magic_fix && !m->failed) {
      /* #546 批 1：magic 运算符整节点固化——本 binary 替换为普通调用
         `C.__x__(self, rhs?)`（点号键与方法本体挂载键同源，
         sema_fixpoint_func_id 幂等——先遇调用点后遇本体同号）。槽内
         left/right 已是 mnt_value_slot 改写后产物，整节点移交 call 单
         一所有，原 binary 三槽清 NULL 成孤儿归 pass arena（TYPE 槽与
         magic 判据互斥必空，防御性一并清）。NE 产物外包前缀 "!"
         （binary LEFT 缺失形态，exec k_prefix_ops 同构）。 */
      const char *class_name = clux_type_get_name(magic_base);
      char *key = class_name ? mnt_join_key(m, class_name, magic_hook) : NULL;
      if (!key) {
        m->failed = 1;
        return NULL;
      }
      const char *id = sema_fixpoint_func_id(m->fp, key);
      if (!id) {
        m->failed = 1;
        return NULL;
      }
      node_t *callee = sema_ident_leaf(
          m->ctx,
          m->channel,
          id,
          node_get_location(node_get_child(node, CLUX_EXPR_BINARY_SYMBOL)));
      node_t *call = callee ? create_call_node(m->channel) : NULL;
      if (call) {
        node_set_location(call, node_get_location(node));
        call_node_set_callee(call, callee);
      }
      /* self 通道取改写后操作数槽；值形态（非 PTR）包 .&，指针原样
         （argv[0] 判据与 exec magic_invoke_hook 对齐）。 */
      node_t *self_arg =
          call ? node_get_child(node,
                                take_left ? CLUX_EXPR_BINARY_LEFT
                                          : CLUX_EXPR_BINARY_RIGHT)
               : NULL;
      if (call && self_arg && !magic_by_ptr) {
        self_arg = mnt_addr_of(m, self_arg);
      }
      /* rhs 同规：非 PTR 包 .&（exec rhs 按值取址语义）。锚点缺失
         （magic_rhs_base NULL）按值形态包 .& 兜底——typecheck 检查点
         已对二元右操作数显式登记，正常路径不可达，防御 NULL 解引用
         （T1.4 WSL ASAN 实证）。 */
      node_t *rhs_arg = NULL;
      if (call && take_left) {
        rhs_arg = node_get_child(node, CLUX_EXPR_BINARY_RIGHT);
        if (rhs_arg && (!magic_rhs_base ||
                        clux_type_get_kind(magic_rhs_base) != CLUX_TYPE_PTR)) {
          rhs_arg = mnt_addr_of(m, rhs_arg);
        }
      }
      if (!call || !self_arg || (take_left && eq_right && !rhs_arg)) {
        delete_node(&self_arg);
        delete_node(&rhs_arg);
        delete_node(&call);
        m->failed = 1;
        return NULL;
      }
      call_node_add_arg(call, self_arg);
      if (rhs_arg) {
        call_node_add_arg(call, rhs_arg);
      }
      node_set_child(node, CLUX_EXPR_BINARY_LEFT, NULL);
      node_set_child(node, CLUX_EXPR_BINARY_SYMBOL, NULL);
      node_set_child(node, CLUX_EXPR_BINARY_RIGHT, NULL);
      node_set_child(node, CLUX_EXPR_BINARY_TYPE, NULL);
      if (magic_ne) {
        /* != 取反：__eq__ 的 bool 结果外包前缀 "!"（LEFT 缺失、符号
           "!"、操作数在 RIGHT——exec 前缀一元同形态）。 */
        node_t *not = create_binary_node(m->channel);
        node_t *sym = mnt_symbol_leaf(
            m, "!", node_get_location(call_node_get_callee(call)));
        if (!not || !sym) {
          delete_node(&not);
          delete_node(&sym);
          delete_node(&call);
          m->failed = 1;
          return NULL;
        }
        node_set_location(not, node_get_location(node));
        binary_node_set_symbol(not, sym);
        binary_node_set_right(not, call);
        return not;
      }
      return call;
    }
    /* #546 批 3：类型判等编译期折叠——无 __eq__ 钩子的 class 的 ==/!=
       固化为 $eq 调用（有钩子已由批 1 magic_fix 承接）。分叉判据与
       magic_base 故意不同：unwrap + 剥 OUT 后不剥 PTR——指针形态不
       命中 CLASS 分叉，原生指针 ==（地址比较）语义由 cbe 原生渲染；
       $eq 按需合成（mnt_eq_callee_id）：unsupported（白名单外字段/
       值字段环/零字段）返回 NULL 不折叠，本节点落 exec 通道兜底。 */
    if (str_eq && str_eq_base && !magic_fix && !m->failed) {
      clux_type_t *eq_base = str_eq_base;
      clux_type_kind_t eq_kind =
          eq_base ? clux_type_get_kind(eq_base) : CLUX_TYPE_VOID;
      /* struct 宿主运算全部内建（#421 终态）无 __eq__ 方法表，直入
         $eq 合成通道；class 宿主有钩子走批 1 magic_fix，无钩子才入合成
         （delta-spec 规则 5：未定义 __eq__ 的 struct/class）。 */
      int eq_fold = eq_base && (eq_kind == CLUX_TYPE_STRUCT ||
                                (eq_kind == CLUX_TYPE_CLASS &&
                                 !clux_class_is_method(eq_base, "__eq__")));
      if (eq_fold) {
        const char *eq_id =
            mnt_eq_callee_id(m, eq_base, node_get_location(node));
        if (m->failed) {
          return NULL;
        }
        if (eq_id) {
          node_t *callee = sema_ident_leaf(
              m->ctx,
              m->channel,
              eq_id,
              node_get_location(node_get_child(node, CLUX_EXPR_BINARY_SYMBOL)));
          node_t *call = callee ? create_call_node(m->channel) : NULL;
          if (call) {
            node_set_location(call, node_get_location(node));
            call_node_set_callee(call, callee);
          }
          /* 双操作数均 class 值形态（PTR 不入本分叉）：一律包 .&
             （exec 判等传参按值取址语义）。 */
          node_t *self_arg =
              call ? mnt_addr_of(m, node_get_child(node, CLUX_EXPR_BINARY_LEFT))
                   : NULL;
          node_t *rhs_arg =
              call
                  ? mnt_addr_of(m, node_get_child(node, CLUX_EXPR_BINARY_RIGHT))
                  : NULL;
          if (!call || !self_arg || !rhs_arg) {
            delete_node(&self_arg);
            delete_node(&rhs_arg);
            delete_node(&call);
            m->failed = 1;
            return NULL;
          }
          call_node_add_arg(call, self_arg);
          call_node_add_arg(call, rhs_arg);
          /* 整节点移交 call 单一所有，原 binary 四槽清 NULL 成孤儿归
             pass arena（magic_fix 同协议）。 */
          node_set_child(node, CLUX_EXPR_BINARY_LEFT, NULL);
          node_set_child(node, CLUX_EXPR_BINARY_SYMBOL, NULL);
          node_set_child(node, CLUX_EXPR_BINARY_RIGHT, NULL);
          node_set_child(node, CLUX_EXPR_BINARY_TYPE, NULL);
          if (magic_ne) {
            /* != 取反：$eq 的 bool 结果外包前缀 "!"（批 1 NE 同协议）。 */
            node_t *not = create_binary_node(m->channel);
            node_t *sym = mnt_symbol_leaf(
                m, "!", node_get_location(call_node_get_callee(call)));
            if (!not || !sym) {
              delete_node(&not);
              delete_node(&sym);
              delete_node(&call);
              m->failed = 1;
              return NULL;
            }
            node_set_location(not, node_get_location(node));
            binary_node_set_symbol(not, sym);
            binary_node_set_right(not, call);
            return not;
          }
          return call;
        }
      }
    }
    if (deref_hook && !m->failed) {
      /* #546 批 4 T4.2：后缀 .* 整节点固化——本 binary 替换为普通调用
         `C.__deref__(left.&)`（exec magic_walk :185-221 的 struct/class
         链编译期化；const 矩阵 mnt_select_chain_hook 镜像，指针形态不
         入本分叉走引擎原生 deref）。self 包 .&（argv[0] 值形态判据对
         齐）；整节点移交 call 单一所有，原 binary 四槽清 NULL 成孤儿
         归 pass arena（RIGHT/TYPE 槽与本形态判据互斥必空，防御性一并
         清）。
         钩子返回指针时 check 层补 deref 影子产 base 视图
         （check_magic_deref_once 尾部分支）——固化侧镜像：call 外包
         后缀 .* 产元素视图（member-miss 固化 member_deref_ptr 同
         协议，cbe 批 20 渲 `(*call)`），否则 C 表达式停留在指针形态
         与 typecheck 登记的 base 视图类型错位（`w.*.n` 渲
         `call.n` 非法 C）。 */
      node_t *callee =
          mnt_chain_callee(m, deref_host, deref_hook, node_get_location(node));
      node_t *call = callee ? create_call_node(m->channel) : NULL;
      if (call) {
        node_set_location(call, node_get_location(node));
        call_node_set_callee(call, callee);
      }
      node_t *self_arg =
          call ? mnt_addr_of(m, node_get_child(node, CLUX_EXPR_BINARY_LEFT))
               : NULL;
      if (!call || !self_arg) {
        if (self_arg) {
          binary_node_set_left(self_arg, NULL); /* 槽产物防级联删除 */
        }
        delete_node(&self_arg);
        delete_node(&call);
        m->failed = 1;
        return NULL;
      }
      call_node_add_arg(call, self_arg);
      node_set_child(node, CLUX_EXPR_BINARY_LEFT, NULL);
      node_set_child(node, CLUX_EXPR_BINARY_SYMBOL, NULL);
      node_set_child(node, CLUX_EXPR_BINARY_RIGHT, NULL);
      node_set_child(node, CLUX_EXPR_BINARY_TYPE, NULL);
      int deref_ret_ptr = 0;
      clux_value_t *method = clux_context_class_attr(
          m->ctx->engine, deref_host, deref_hook, node_get_location(node));
      clux_type_t *rtype =
          method && !clux_value_is_error(method)
              ? clux_func_get_return_type(clux_value_get_type(method))
              : NULL;
      clux_type_t *rbase = rtype ? clux_type_unwrap(rtype) : NULL;
      if (rbase && clux_type_get_kind(rbase) == CLUX_TYPE_PTR) {
        deref_ret_ptr = 1;
      }
      if (deref_ret_ptr) {
        node_t *deref = create_binary_node(m->channel);
        node_t *sym =
            deref ? mnt_symbol_leaf(m, ".*", node_get_location(node)) : NULL;
        if (!deref || !sym) {
          binary_node_set_left(deref, NULL); /* call 防级联 */
          delete_node(&deref);
          delete_node(&sym);
          delete_node(&call);
          m->failed = 1;
          return NULL;
        }
        node_set_location(deref, node_get_location(node));
        binary_node_set_symbol(deref, sym);
        binary_node_set_left(deref, call);
        return deref;
      }
      return call;
    }
    clux_type_t *member_base =
        member_type ? clux_type_unwrap(member_type) : NULL;
    if (ptr_member && member_base &&
        clux_type_get_kind(member_base) == CLUX_TYPE_PTR && !m->failed) {
      /* M2-7b 批 31：$ptr TYPE 槽回填协议切换为 PTR_MEMBER 专用节点
         （节点替换，take_sugar 同款协议）——`->` 渲染判别由 kind 本身
         承载，TYPE 槽协议对该形态弃用。left 已是 mnt_value_slot 改写后
         的产物；right 为成员名叶不递归。三槽移交新节点单一所有，原
         binary 成孤儿归 pass arena。 */
      node_t *repl = create_ptr_member_node(m->channel);
      if (!repl) {
        m->failed = 1;
        return NULL;
      }
      node_set_location(repl, node_get_location(node));
      binary_node_set_left(repl, node_get_child(node, CLUX_EXPR_BINARY_LEFT));
      binary_node_set_symbol(repl,
                             node_get_child(node, CLUX_EXPR_BINARY_SYMBOL));
      binary_node_set_right(repl, node_get_child(node, CLUX_EXPR_BINARY_RIGHT));
      node_set_child(node, CLUX_EXPR_BINARY_LEFT, NULL);
      node_set_child(node, CLUX_EXPR_BINARY_SYMBOL, NULL);
      node_set_child(node, CLUX_EXPR_BINARY_RIGHT, NULL);
      return repl;
    }
    /* #546 批 5：member miss → __deref__ 回退链一层固化（check 层
       check_field_value miss 回退 / exec magic_walk accept_field 链的
       编译期化：`w.n`（n 不在宿主而经 __deref__ 可达）→ 本节点 LEFT 槽
       替换为 `C.__deref__(&(w))` 调用，成员名 RIGHT 与 binary "." 节点
       身份原样保留（读/写位置通用：`w.n = x` 落通用 assign 写穿）。
       判据：`.` 成员访问（ptr_member 即 "."+left+right）、left 类型
       unwrap（剥 OUT，member_base 已算）为 CLASS（PTR 走上方
       ptr_member 原生路径）、成员名 miss（字段/方法均不在册）、const
       矩阵 mnt_select_chain_hook 选中 deref 钩子、且一层可达——钩子
       返回形态（PTR 取 base / 值形态直接宿主）上该字段存在；链需继续
       递进（一层仍 miss）或查询失败整体降级不固化，保 exec 兜底与
       check 诊断。self 包 .&（deref_form 固化同款，exec
       magic_invoke_hook argv[0] 值形态判据对齐）。 */
    if (ptr_member && member_base &&
        clux_type_get_kind(member_base) == CLUX_TYPE_CLASS && !m->failed) {
      node_t *member_ref = node_get_child(node, CLUX_EXPR_BINARY_RIGHT);
      char *mname = member_ref ? mnt_leaf_text(m, member_ref) : NULL;
      const char *member_hook = NULL;
      int member_deref_ptr = 0;
      if (mname && !clux_class_find_field(member_base, mname) &&
          !clux_class_is_method(member_base, mname)) {
        member_hook = mnt_select_chain_hook(
            member_type, member_base, "__deref__", "__const_deref__");
        if (member_hook) {
          /* 一层可达性：钩子返回形态（签名查询，mnt_hook_returns_ptr
             同款通道）上该字段必须存在——PTR 取 base、其余 unwrap 即
             宿主。 */
          clux_value_t *method =
              clux_context_class_attr(m->ctx->engine,
                                      member_base,
                                      member_hook,
                                      node_get_location(node));
          clux_type_t *rtype =
              method && !clux_value_is_error(method)
                  ? clux_func_get_return_type(clux_value_get_type(method))
                  : NULL;
          clux_type_t *rbase = rtype ? clux_type_unwrap(rtype) : NULL;
          if (rbase) {
            if (clux_type_get_kind(rbase) == CLUX_TYPE_PTR) {
              member_deref_ptr = 1;
              rbase = clux_type_unwrap(clux_type_get_ptr_base(rbase));
            }
            clux_type_kind_t rkind =
                rbase ? clux_type_get_kind(rbase) : CLUX_TYPE_VOID;
            int reach = 0;
            if (rkind == CLUX_TYPE_CLASS) {
              reach = clux_class_find_field(rbase, mname) != NULL;
            } else if (rkind == CLUX_TYPE_STRUCT) {
              reach = clux_struct_find_field(rbase, mname) != NULL;
            }
            if (!reach) {
              member_hook = NULL; /* 链需递进/形态不可达：降级 */
            }
          } else {
            member_hook = NULL; /* 签名不可知：降级 */
          }
        }
      }
      if (member_hook) {
        node_t *callee = mnt_chain_callee(
            m, member_base, member_hook, node_get_location(node));
        node_t *call = callee ? create_call_node(m->channel) : NULL;
        if (call) {
          node_set_location(call, node_get_location(node));
          call_node_set_callee(call, callee);
        }
        node_t *self_arg =
            call ? mnt_addr_of(m, node_get_child(node, CLUX_EXPR_BINARY_LEFT))
                 : NULL;
        if (!call || !self_arg) {
          if (self_arg) {
            binary_node_set_left(self_arg, NULL); /* 槽产物防级联删除 */
          }
          delete_node(&self_arg);
          delete_node(&call);
          m->failed = 1;
          return NULL;
        }
        call_node_add_arg(call, self_arg);
        if (member_deref_ptr) {
          /* 钩子返回指针：外包后缀 .* 产元素视图（index 固化批 4 同
             协议，cbe 批 20 渲 `(*call)`；写穿经通用 assign）。 */
          node_t *deref = create_binary_node(m->channel);
          node_t *sym =
              deref ? mnt_symbol_leaf(m, ".*", node_get_location(node)) : NULL;
          if (!deref || !sym) {
            binary_node_set_left(deref, NULL); /* call 防级联 */
            delete_node(&deref);
            delete_node(&sym);
            delete_node(&call);
            m->failed = 1;
            return NULL;
          }
          node_set_location(deref, node_get_location(node));
          binary_node_set_symbol(deref, sym);
          binary_node_set_left(deref, call);
          call = deref;
        }
        /* 原 LEFT 已移入 self_arg（mnt_addr_of 消费）；槽清 NULL 后挂
           固化调用，binary "." 与 RIGHT 不动。 */
        node_set_child(node, CLUX_EXPR_BINARY_LEFT, NULL);
        node_set_child(node, CLUX_EXPR_BINARY_LEFT, call);
      }
      allocator_free(m->scratch, (void **)&mname);
    }
    if (take_sugar && take_base && !m->failed) {
      clux_type_kind_t base_kind = clux_type_get_kind(take_base);
      node_t *builtin = create_builtin_node(m->channel);
      node_t *name =
          builtin ? sema_ident_leaf(
                        m->ctx, m->channel, "take", node_get_location(node))
                  : NULL;
      node_t *channel = builtin ? sema_ident_leaf(m->ctx,
                                                  m->channel,
                                                  (base_kind == CLUX_TYPE_PTR ||
                                                   base_kind == CLUX_TYPE_STR)
                                                      ? "$ptr"
                                                      : "$opt",
                                                  node_get_location(node))
                                : NULL;
      if (!builtin || !name || !channel) {
        delete_node(&builtin);
        delete_node(&name);
        delete_node(&channel);
        m->failed = 1;
        return NULL;
      }
      builtin_node_set_name(builtin, name);
      builtin_node_set_type(builtin, channel);
      builtin_node_add_arg(builtin,
                           node_get_child(node, CLUX_EXPR_BINARY_LEFT));
      node_set_location(builtin, node_get_location(node));
      /* left 移交 builtin 单一所有，原 binary 成孤儿归 pass arena
         （mnt_value 替换协议：返回节点顶替本槽位）。 */
      node_set_child(node, CLUX_EXPR_BINARY_LEFT, NULL);
      return builtin;
    }
    return NULL;
  }
  case CLUX_NODE_EXPR_PTR_MEMBER:
    /* 批 31 产物重入（fixpoint 幂等）：left 递归改写，成员名右侧不动。 */
    mnt_value_slot(m, node, CLUX_EXPR_BINARY_LEFT);
    return NULL;
  case CLUX_NODE_EXPR_TERNARY:
    mnt_value_slot(m, node, CLUX_EXPR_TERNARY_CONDITION);
    mnt_value_slot(m, node, CLUX_EXPR_TERNARY_THEN);
    mnt_value_slot(m, node, CLUX_EXPR_TERNARY_ELSE);
    return NULL;
  case CLUX_NODE_EXPR_CALL:
    mnt_fix_member_call(m, node);
    if (m->failed) {
      return NULL;
    }
    mnt_fix_value_call(m, node);
    if (m->failed) {
      return NULL;
    }
    mnt_value_slot(m, node, CLUX_EXPR_CALL_CALLEE);
    {
      size_t count = call_node_get_arg_count(node);
      for (size_t idx = 0; idx < count; idx++) {
        node_t *rep = mnt_value(m, call_node_get_arg(node, idx));
        if (rep) {
          node_set_child(node, CLUX_EXPR_CALL_FIRST_ARG + idx, rep);
        }
      }
    }
    return NULL;
  case CLUX_NODE_EXPR_SUBSCRIPT: {
    /* #546 批 4 T4.1：class 下标链固化（前置取型——type_results 键 =
       原节点指针，改写前取）。host 判据镜像 exec exec_magic_is_host：
       base 类型 unwrap 后为 CLASS（指针不自动派发）；单实参（多实参是
       实例化糖，值通道 class base 不可达，防御跳过）。const 矩阵
       mnt_select_chain_hook 逐字对齐 exec magic_select_hook。钩子返回
       指针 R 时外包后缀 .*（exec :304 补 deref 产元素视图的编译期等
       价）；R 为带 __deref__ 的宿主等复杂形态 exec 走 deref_once 推
       进，mount 侧签名查询返回非 PTR 即整体降级（保 exec 兜底，不做
       宿主链递归固化）。 */
    node_t *mag_base = subscript_node_get_base(node);
    clux_type_t *mag_raw =
        mag_base ? sema_get_node_type(m->sema, mag_base) : NULL;
    clux_type_t *mag_host = mag_raw ? clux_type_unwrap(mag_raw) : NULL;
    const char *mag_hook = NULL;
    int mag_deref = 0;
    if (mag_host && clux_type_get_kind(mag_host) == CLUX_TYPE_CLASS &&
        subscript_node_get_arg_count(node) == 1) {
      mag_hook = mnt_select_chain_hook(
          mag_raw, mag_host, "__index__", "__const_index__");
      if (mag_hook) {
        int r = mnt_hook_returns_ptr(
            m, mag_host, mag_hook, node_get_location(node));
        if (r < 0) {
          mag_hook = NULL;
        } else {
          mag_deref = r;
        }
      }
    }
    /* M2-7b 批 22：下标判别通道 TYPE 槽回填（TYPE=1、FIRST_ARG=2）——
       clux 数组是值类型（传递即 copy），C 表示为 struct 包裹，base
       类型 unwrap 后为 ARRAY 填 $arr（cbe 渲 .data[i] 零开销）、为
       SLICE 填 $slice（渲 .ptr[cluxrt_check_index]，越界走确定性报错）。
       类型取于 mnt_value 替换前（type_results 键是原节点指针）。
       其余（含类型位置的实例化糖）不强填，cbe 按缺槽显式拒绝。
       class host 固化与 $arr/$slice 填槽类型维互斥。 */
    if (!subscript_node_get_type(node)) {
      node_t *sub_base = subscript_node_get_base(node);
      clux_type_t *sub_type =
          sub_base ? sema_get_node_type(m->sema, sub_base) : NULL;
      clux_type_t *sub_unwrapped = sub_type ? clux_type_unwrap(sub_type) : NULL;
      if (sub_unwrapped) {
        clux_type_kind_t sub_kind = clux_type_get_kind(sub_unwrapped);
        if (sub_kind == CLUX_TYPE_ARRAY || sub_kind == CLUX_TYPE_SLICE) {
          node_t *leaf =
              sema_ident_leaf(m->ctx,
                              m->channel,
                              sub_kind == CLUX_TYPE_ARRAY ? "$arr" : "$slice",
                              node_get_location(node));
          if (!leaf) {
            m->failed = 1;
            return NULL;
          }
          subscript_node_set_type(node, leaf);
        }
      }
    }
    mnt_value_slot(m, node, CLUX_EXPR_SUBSCRIPT_BASE);
    {
      size_t count = subscript_node_get_arg_count(node);
      for (size_t idx = 0; idx < count; idx++) {
        node_t *rep = mnt_value(m, subscript_node_get_arg(node, idx));
        if (rep) {
          node_set_child(node, CLUX_EXPR_SUBSCRIPT_FIRST_ARG + idx, rep);
        }
      }
    }
    if (mag_hook && !m->failed) {
      /* 组装固化（批 1 magic_fix 同协议）：self 取改写后 BASE 槽（host
         判据保证值形态，包 .&——exec magic_invoke_hook argv[0] 判据对
         齐）；index 按值第二实参（槽产物直传，safe_cast 语义交验）。
         整节点移交 call 单一所有，三槽清 NULL 成孤儿归 pass arena
         （TYPE 槽与 host 判据互斥必空，防御性一并清）。 */
      node_t *callee =
          mnt_chain_callee(m, mag_host, mag_hook, node_get_location(node));
      node_t *call = callee ? create_call_node(m->channel) : NULL;
      if (call) {
        node_set_location(call, node_get_location(node));
        call_node_set_callee(call, callee);
      }
      node_t *self_arg =
          call ? mnt_addr_of(m, node_get_child(node, CLUX_EXPR_SUBSCRIPT_BASE))
               : NULL;
      node_t *idx_arg =
          call ? node_get_child(node, CLUX_EXPR_SUBSCRIPT_FIRST_ARG) : NULL;
      if (!call || !self_arg || !idx_arg) {
        if (self_arg) {
          binary_node_set_left(self_arg, NULL); /* 槽产物防级联删除 */
        }
        delete_node(&self_arg);
        delete_node(&call);
        m->failed = 1;
        return NULL;
      }
      call_node_add_arg(call, self_arg);
      call_node_add_arg(call, idx_arg);
      node_set_child(node, CLUX_EXPR_SUBSCRIPT_BASE, NULL);
      node_set_child(node, CLUX_EXPR_SUBSCRIPT_TYPE, NULL);
      node_set_child(node, CLUX_EXPR_SUBSCRIPT_FIRST_ARG, NULL);
      if (mag_deref) {
        /* R 为指针：外包后缀 .*（LEFT=call、".*" 符号叶、RIGHT 缺——
           cbe 批 20 后缀渲染协议）。返回元素视图，写位置 b[i]=x 落
           (call).* 作左值通用 assign 写穿。 */
        node_t *deref = create_binary_node(m->channel);
        node_t *sym =
            deref ? mnt_symbol_leaf(m, ".*", node_get_location(node)) : NULL;
        if (!deref || !sym) {
          binary_node_set_left(deref, NULL); /* call 防级联 */
          delete_node(&deref);
          delete_node(&sym);
          delete_node(&call);
          m->failed = 1;
          return NULL;
        }
        node_set_location(deref, node_get_location(node));
        binary_node_set_left(deref, call);
        binary_node_set_symbol(deref, sym);
        return deref;
      }
      return call;
    }
    return NULL;
  }
  case CLUX_NODE_EXPR_SLICE: {
    /* #546 批 4 T4.1：class 切片链固化（前置取型——type_results 键 =
       原节点指针，改写前取）。host 判据/const 矩阵与下标固化同构
       （mnt_select_chain_hook，prefer=__slice__/fallback=__const_slice__）。
       lo 缺省固化时补 0usize（mnt_usize_zero，无语义风险无条件放行）；
       hi 缺省固化时展开 __len__ 调用（exec magic.c:347-362 协议编译期
       化）——仅 base 为纯名引用（复制名叶造第二 self 零求值副作用）且
       host 有 __len__ 时放行，复杂 base 双求值有语义差异（exec 对同一
       receiver 一次求值），整体降级保 exec 兜底。结果不补解引用
       （exec magic_slice_view :363 同判据）。 */
    node_t *mag_base = slice_node_get_base(node);
    clux_type_t *mag_raw =
        mag_base ? sema_get_node_type(m->sema, mag_base) : NULL;
    clux_type_t *mag_host = mag_raw ? clux_type_unwrap(mag_raw) : NULL;
    const char *mag_hook = NULL;
    if (mag_host && clux_type_get_kind(mag_host) == CLUX_TYPE_CLASS) {
      mag_hook = mnt_select_chain_hook(
          mag_raw, mag_host, "__slice__", "__const_slice__");
      if (mag_hook && !slice_node_get_hi(node) &&
          (!mnt_is_plain_name(m, mag_base) ||
           !clux_class_is_method(mag_host, "__len__"))) {
        mag_hook = NULL;
      }
    }
    /* M2-7b 批 15：TYPE 槽回填（T7b 显式化协议扩展，mnt_var_fixup 同
       规则）——typecheck 对切片节点登记了产出类型（[]T 形态），取元素
       类型 T 的具名标量名造 id 叶回填；T 自身登记进不动点表；复合
       元素（嵌套 slice/指针等）/无名/func 不强填（首字符非字母即跳过），
       cbe 按缺槽显式拒绝。类型位置零改写（下方 mnt_type 只注册遍历）。
       */
    if (!node_get_child(node, CLUX_EXPR_SLICE_TYPE)) {
      clux_type_t *slice_type = sema_get_node_type(m->sema, node);
      clux_type_t *elem =
          slice_type && clux_type_get_kind(slice_type) == CLUX_TYPE_SLICE
              ? clux_slice_get_base(slice_type)
              : NULL;
      const char *elem_name = elem ? clux_type_get_name(elem) : NULL;
      if (elem_name && elem_name[0] && isalpha((unsigned char)elem_name[0])) {
        if (!sema_fixpoint_type_id(m->fp, elem)) {
          m->failed = 1;
          return NULL;
        }
        node_t *leaf = sema_ident_leaf(
            m->ctx, m->channel, elem_name, node_get_location(node));
        if (!leaf) {
          m->failed = 1;
          return NULL;
        }
        node_set_child(node, CLUX_EXPR_SLICE_TYPE, leaf);
      }
    }
    mnt_type(m, node_get_child(node, CLUX_EXPR_SLICE_TYPE));
    /* M2-7b 批 29：base 判别通道 CHANNEL 槽回填（镜像批 22 下标前例）——
       base 类型 unwrap 后为 SLICE 填 $slice（cbe 渲 (base).ptr + lo）、
       ARRAY 填 $arr（渲 (base).data + lo）；指针/str 基不强填（cbe 走
       原生指针算术）。类型取于 mnt_value 替换前（type_results 键是
       原节点指针）。 */
    if (!slice_node_get_channel(node)) {
      node_t *slice_base = slice_node_get_base(node);
      clux_type_t *base_type =
          slice_base ? sema_get_node_type(m->sema, slice_base) : NULL;
      clux_type_t *base_unwrapped =
          base_type ? clux_type_unwrap(base_type) : NULL;
      if (base_unwrapped) {
        clux_type_kind_t base_kind = clux_type_get_kind(base_unwrapped);
        if (base_kind == CLUX_TYPE_ARRAY || base_kind == CLUX_TYPE_SLICE) {
          node_t *leaf =
              sema_ident_leaf(m->ctx,
                              m->channel,
                              base_kind == CLUX_TYPE_ARRAY ? "$arr" : "$slice",
                              node_get_location(node));
          if (!leaf) {
            m->failed = 1;
            return NULL;
          }
          slice_node_set_channel(node, leaf);
        }
      }
    }
    mnt_value_slot(m, node, CLUX_EXPR_SLICE_BASE);
    mnt_value_slot(m, node, CLUX_EXPR_SLICE_LO);
    mnt_value_slot(m, node, CLUX_EXPR_SLICE_HI);
    if (mag_hook && !m->failed) {
      /* 组装固化（下标同协议）：self 取改写后 BASE 槽包 .&；lo 取 LO 槽
         或 mnt_usize_zero；hi 取 HI 槽或固化期展开 `C$__len__(b.&)`
         子调用（复制 BASE 槽叶文本——前置判定保证纯名形态，mnt_value
         改写后 id/原名叶皆可忠复制）。整节点移交 call 单一所有，五槽清
         NULL 成孤儿归 pass arena（TYPE 槽可能已被批 15 填 elem 叶，
         孤儿化后 fixpoint 登记无害）。结果直调返回（无 deref 包裹）。 */
      const location_t *loc = node_get_location(node);
      node_t *callee = mnt_chain_callee(m, mag_host, mag_hook, loc);
      node_t *call = callee ? create_call_node(m->channel) : NULL;
      if (call) {
        node_set_location(call, loc);
        call_node_set_callee(call, callee);
      }
      node_t *self_arg =
          call ? mnt_addr_of(m, node_get_child(node, CLUX_EXPR_SLICE_BASE))
               : NULL;
      node_t *lo_node = self_arg ? slice_node_get_lo(node) : NULL;
      node_t *lo_arg =
          self_arg ? (lo_node ? lo_node : mnt_usize_zero(m, loc)) : NULL;
      int lo_owned = self_arg && !lo_node; /* mnt_usize_zero 产物需手删 */
      node_t *hi_node = (self_arg && lo_arg) ? slice_node_get_hi(node) : NULL;
      node_t *hi_arg = hi_node;
      if (self_arg && lo_arg && !hi_node) {
        /* hi 缺省：展开 __len__ 子调用。 */
        node_t *base_node = node_get_child(node, CLUX_EXPR_SLICE_BASE);
        char *base_text = base_node ? mnt_leaf_text(m, base_node) : NULL;
        node_t *dup = base_text ? sema_ident_leaf(m->ctx,
                                                  m->channel,
                                                  base_text,
                                                  node_get_location(base_node))
                                : NULL;
        if (base_text) {
          allocator_free(m->scratch, (void **)&base_text);
        }
        node_t *len_callee =
            dup ? mnt_chain_callee(m, mag_host, "__len__", loc) : NULL;
        if (dup && !len_callee) {
          delete_node(&dup); /* len 展开 OOM 时局部产物回收 */
        }
        node_t *len_call = len_callee ? create_call_node(m->channel) : NULL;
        node_t *len_self = (len_call && dup) ? mnt_addr_of(m, dup) : NULL;
        if (!len_call || !len_self) {
          if (len_self) {
            binary_node_set_left(len_self, NULL); /* dup 防级联 */
          }
          delete_node(&len_self);
          delete_node(&len_call);
          if (lo_owned) {
            delete_node(&lo_arg);
          }
          if (self_arg) {
            binary_node_set_left(self_arg, NULL); /* 槽产物防级联 */
          }
          delete_node(&self_arg);
          delete_node(&call);
          m->failed = 1;
          return NULL;
        }
        node_set_location(len_call, loc);
        call_node_set_callee(len_call, len_callee);
        call_node_add_arg(len_call, len_self);
        hi_arg = len_call;
      }
      if (!call || !self_arg || !lo_arg || !hi_arg) {
        if (lo_owned) {
          delete_node(&lo_arg);
        }
        if (self_arg) {
          binary_node_set_left(self_arg, NULL); /* 槽产物防级联 */
        }
        delete_node(&self_arg);
        delete_node(&call);
        m->failed = 1;
        return NULL;
      }
      call_node_add_arg(call, self_arg);
      call_node_add_arg(call, lo_arg);
      call_node_add_arg(call, hi_arg);
      node_set_child(node, CLUX_EXPR_SLICE_BASE, NULL);
      node_set_child(node, CLUX_EXPR_SLICE_LO, NULL);
      node_set_child(node, CLUX_EXPR_SLICE_HI, NULL);
      node_set_child(node, CLUX_EXPR_SLICE_TYPE, NULL);
      node_set_child(node, CLUX_EXPR_SLICE_CHANNEL, NULL);
      return call;
    }
    return NULL;
  }
  case CLUX_NODE_EXPR_GROUP:
    mnt_value_slot(m, node, CLUX_EXPR_GROUP_EXPR);
    return NULL;
  case CLUX_NODE_EXPR_REST:
    mnt_value_slot(m, node, CLUX_EXPR_REST_EXPR);
    return NULL;
  case CLUX_NODE_EXPR_TUPLE: {
    size_t count = tuple_node_get_elem_count(node);
    for (size_t idx = 0; idx < count; idx++) {
      node_t *rep = mnt_value(m, tuple_node_get_elem(node, idx));
      if (rep) {
        node_set_child(node, idx, rep);
      }
    }
    return NULL;
  }
  case CLUX_NODE_EXPR_CONSTRUCT:
    mnt_type(m, construct_node_get_type(node));
    {
      size_t count = construct_node_get_elem_count(node);
      for (size_t idx = 0; idx < count; idx++) {
        node_t *elem = construct_node_get_elem(node, idx);
        /* CONSTRUCT_FIELD 的 NAME 是字段名（非引用），只走 VALUE。 */
        if (elem && node_get_kind(elem) == CLUX_NODE_EXPR_CONSTRUCT_FIELD) {
          mnt_value_slot(m, elem, CLUX_EXPR_CONSTRUCT_FIELD_VALUE);
        } else {
          node_t *rep = mnt_value(m, elem);
          if (rep) {
            node_set_child(node, CLUX_EXPR_CONSTRUCT_FIRST_ELEM + idx, rep);
          }
        }
      }
    }
    return NULL;
  case CLUX_NODE_EXPR_BUILTIN:
    /* NAME 是内建指令名（#typeof 等），非引用。 */
    {
      /* M2-7b 批 16：is_none/take 判别通道 TYPE 槽回填（slice TYPE 槽
         同协议）——typecheck 对实参 0 登记了 ?T 类型（type_results 键
         是原节点指针，故必须先于下方 mnt_value 替换取类型）。指针/
         str 元素（尾星零开销表示）回填 $ptr 合成叶，其余回填 $opt；
         $ 前缀合成名用户不可达，cbe printer 只作 location_is 判据，
         永不渲出。非 optional 实参/无类型不强填，cbe 按缺槽显式拒绝。 */
      if (!node_get_child(node, CLUX_EXPR_BUILTIN_TYPE)) {
        node_t *bname = builtin_node_get_name(node);
        char *name = bname ? mnt_leaf_text(m, bname) : NULL;
        int channel_builtins =
            name && (strcmp(name, "is_none") == 0 || strcmp(name, "take") == 0);
        int len_builtin = name && strcmp(name, "len") == 0;
        allocator_free(m->scratch, (void **)&name);
        if (len_builtin) {
          /* M2-7b 批 19：#len 判别通道回填，与 exec len 分支同构
             （语义优先级 slice → str → class __len__；array 归定长
             数组批次，未命中均不强填，cbe 按缺槽显式拒绝）。slice/
             str 回填 $slice/$str 合成叶（$ 前缀用户不可达，cbe 只作
             location_is 判据永不渲出）；class 本体命中 __len__ 方法
             回填方法全局 id 叶（键 "C.__len__" 与 mnt_fix_member_call
             同源，sema_fixpoint_func_id 幂等——先遇调用点后遇本体
             同号），值接收者包 .& 后缀（__len__ 签名 (self: *const T)
             指针接收，与 exec_member_call 值形态取址同构）。类型取
             于 mnt_value 替换前（type_results 键是原节点指针）。 */
          clux_type_t *arg_type =
              builtin_node_get_arg_count(node) >= 1
                  ? sema_get_node_type(m->sema, builtin_node_get_arg(node, 0))
                  : NULL;
          clux_type_t *type = arg_type ? clux_type_unwrap(arg_type) : NULL;
          clux_type_kind_t kind =
              type ? clux_type_get_kind(type) : CLUX_TYPE_VOID;
          node_t *leaf = NULL;
          int hit = 0;
          if (kind == CLUX_TYPE_SLICE || kind == CLUX_TYPE_STR) {
            hit = 1;
            leaf = sema_ident_leaf(m->ctx,
                                   m->channel,
                                   kind == CLUX_TYPE_SLICE ? "$slice" : "$str",
                                   node_get_location(node));
          } else if (kind == CLUX_TYPE_CLASS &&
                     clux_class_is_method(type, "__len__")) {
            hit = 1;
            const char *class_name = clux_type_get_name(type);
            char *key =
                class_name ? mnt_join_key(m, class_name, "__len__") : NULL;
            const char *id = key ? sema_fixpoint_func_id(m->fp, key) : NULL;
            /* key 借用 pass arena（mnt_join_key 分配自 ctx->arena，与
               mnt_fix_member_call 同协议），跨 pass 存活不释放。 */
            if (id) {
              leaf = sema_ident_leaf(
                  m->ctx, m->channel, id, node_get_location(node));
              /* 值接收者取址：后缀形态复用 binary（无右叶），符号
                 ".&"（mnt_fix_member_call 同构）。指针接收者按 exec
                 魔法严格本体规则不派发，保持缺槽。 */
              node_t *arg0 = builtin_node_get_arg(node, 0);
              if (leaf && clux_type_get_kind(arg_type) != CLUX_TYPE_PTR) {
                node_t *addr = create_binary_node(m->channel);
                node_t *sym = mnt_symbol_leaf(m, ".&", node_get_location(arg0));
                if (addr && sym) {
                  node_set_location(addr, node_get_location(arg0));
                  binary_node_set_left(addr, arg0);
                  binary_node_set_symbol(addr, sym);
                  node_set_child(node, CLUX_EXPR_BUILTIN_FIRST_ARG, addr);
                } else {
                  if (addr) {
                    delete_node(&addr);
                  }
                  if (sym) {
                    delete_node(&sym);
                  }
                  delete_node(&leaf);
                  leaf = NULL;
                }
              }
            }
          }
          /* 未命中（array/无钩子/不可演算）不强填不打挂管线——cbe 按
             缺槽显式拒绝（array 归定长数组批次）；命中后构造失败
             （OOM）才是 mount 内部错误。 */
          if (hit) {
            if (!leaf) {
              m->failed = 1;
              return NULL;
            }
            node_set_child(node, CLUX_EXPR_BUILTIN_TYPE, leaf);
          }
        }
        if (channel_builtins) {
          clux_type_t *arg_type =
              builtin_node_get_arg_count(node) >= 1
                  ? sema_get_node_type(m->sema, builtin_node_get_arg(node, 0))
                  : NULL;
          clux_type_t *base =
              arg_type && clux_type_get_kind(arg_type) == CLUX_TYPE_OPTIONAL
                  ? clux_type_get_optional_base(arg_type)
                  : NULL;
          clux_type_kind_t base_kind =
              base ? clux_type_get_kind(base) : CLUX_TYPE_ERROR;
          if (base) {
            const char *channel =
                (base_kind == CLUX_TYPE_PTR || base_kind == CLUX_TYPE_STR)
                    ? "$ptr"
                    : "$opt";
            node_t *leaf = sema_ident_leaf(
                m->ctx, m->channel, channel, node_get_location(node));
            if (!leaf) {
              m->failed = 1;
              return NULL;
            }
            node_set_child(node, CLUX_EXPR_BUILTIN_TYPE, leaf);
          }
        }
      }
      size_t count = builtin_node_get_arg_count(node);
      for (size_t idx = 0; idx < count; idx++) {
        node_t *rep = mnt_value(m, builtin_node_get_arg(node, idx));
        if (rep) {
          node_set_child(node, CLUX_EXPR_BUILTIN_FIRST_ARG + idx, rep);
        }
      }
    }
    return NULL;
  case CLUX_NODE_EXPR_FUNC_DECL: {
    /* 匿名函数值：换帧（前缀继承外层——嵌套具名函数键空间与旧通道
     一致）+ 捕获/形参遮蔽注册 + 签名分槽 + 体递归。 */
    node_t *captures = func_decl_node_get_captures(node);
    node_t *params = func_decl_node_get_params(node);
    mnt_frame_t *outer = mnt_top_frame(m);
    if (mnt_push_frame(m, outer ? outer->prefix : "") != 0) {
      m->failed = 1;
      return NULL;
    }
    if (mnt_register_shadow(m, captures, params) != 0) {
      mnt_pop_frame(m);
      m->failed = 1;
      return NULL;
    }
    mnt_capture_types(m, captures);
    mnt_params(m, params);
    mnt_type(m, func_decl_node_get_return(node));
    int rc = mnt_visit(m, func_decl_node_get_body(node));
    mnt_pop_frame(m);
    if (rc != 0) {
      m->failed = 1;
    }
    return NULL;
  }
  default:
    return NULL; /* 声明表达式等异常形态：语义期已报，保守不动 */
  }
}

/* 捕获名/形参名登记为当前帧遮蔽绑定——同名函数被内层捕获/形参遮蔽
   时引用不改写（closure 条目/捕获文本匹配正确性的前置）。仅用户源码名
   （$ 合成名跳过）。容器容错形态与 flowcheck_register_captures 同构。 */
static int mnt_register_capture_names(mnt_env_t *m, node_t *captures) {
  if (!captures) {
    return 0;
  }
  vec_t *children = node_get_children(captures);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    node_t *child = (node_t *)vec_get(children, idx);
    if (!child) {
      continue;
    }
    node_t *name_node = NULL;
    if (node_get_kind(child) == CLUX_NODE_FUNC_CAPTURE) {
      name_node = func_capture_node_get_name(child);
    } else if (node_get_kind(child) == CLUX_NODE_FUNC_PARAMS) {
      for (size_t pidx = 0; pidx < func_params_node_get_param_count(child);
           pidx++) {
        node_t *param = func_params_node_get_param(child, pidx);
        node_t *pname = param ? func_param_node_get_name(param) : NULL;
        if (pname && mnt_is_name_form(pname)) {
          char *text = mnt_leaf_text(m, pname);
          if (!text) {
            return -1;
          }
          int plain = strchr(text, '$') == NULL;
          int rc = plain ? mnt_register(m, text, NULL) : 0;
          allocator_free(m->scratch, (void **)&text);
          if (rc != 0) {
            return -1;
          }
        }
      }
      continue;
    }
    if (name_node && mnt_is_name_form(name_node)) {
      char *text = mnt_leaf_text(m, name_node);
      if (!text) {
        return -1;
      }
      int plain = strchr(text, '$') == NULL;
      int rc = plain ? mnt_register(m, text, NULL) : 0;
      allocator_free(m->scratch, (void **)&text);
      if (rc != 0) {
        return -1;
      }
    }
  }
  return 0;
}

/* 具名/匿名函数共用的形参名遮蔽注册。 */
static int mnt_register_param_names(mnt_env_t *m, node_t *params) {
  for (size_t idx = 0; params && idx < func_params_node_get_param_count(params);
       idx++) {
    node_t *param = func_params_node_get_param(params, idx);
    node_t *name_node = param ? func_param_node_get_name(param) : NULL;
    if (name_node && mnt_is_name_form(name_node)) {
      char *text = mnt_leaf_text(m, name_node);
      if (!text) {
        return -1;
      }
      int plain = strchr(text, '$') == NULL;
      int rc = plain ? mnt_register(m, text, NULL) : 0;
      allocator_free(m->scratch, (void **)&text);
      if (rc != 0) {
        return -1;
      }
    }
  }
  return 0;
}

static int mnt_register_shadow(mnt_env_t *m, node_t *captures, node_t *params) {
  if (mnt_register_capture_names(m, captures) != 0 ||
      mnt_register_param_names(m, params) != 0) {
    return -1;
  }
  return 0;
}

/* 语句分槽遍历（mnt_visit 的语句半边，镜像 flowcheck flowcheck_walk_stmt 分派
   表——不携带 DFA）：条件/表达式走值位置，类型标注走类型位置，嵌套
   语句递归 mnt_visit（块/func/var 帧语义保留）。switch patterns 是
   模式形态（enum variant 引用非值引用）不改写；声明形态（struct/
   enum/union/interface/extern 等保守 child 遍历不改写——漏改由
   flowcheck 显式报错暴露，误改静默破坏 closure/lift，宁漏勿误）。 */
static int mnt_stmt(mnt_env_t *m, node_t *node) {
  if (!node) {
    return 0;
  }
  switch (node_get_kind(node)) {
  case CLUX_NODE_STMT_EXPR:
    mnt_value_slot(m, node, CLUX_STMT_EXPR_EXPR);
    break;
  case CLUX_NODE_STMT_RETURN:
    mnt_value_slot(m, node, CLUX_STMT_RETURN_VALUE);
    break;
  case CLUX_NODE_STMT_IF:
    mnt_value_slot(m, node, CLUX_STMT_IF_CONDITION);
    if (mnt_visit(m, node_get_child(node, CLUX_STMT_IF_THEN)) != 0) {
      return -1;
    }
    return mnt_visit(m, node_get_child(node, CLUX_STMT_IF_ELSE));
  case CLUX_NODE_STMT_WHILE:
    mnt_value_slot(m, node, CLUX_STMT_WHILE_CONDITION);
    return mnt_visit(m, node_get_child(node, CLUX_STMT_WHILE_BODY));
  case CLUX_NODE_STMT_DO_WHILE:
    if (mnt_visit(m, node_get_child(node, CLUX_STMT_DO_WHILE_BODY)) != 0) {
      return -1;
    }
    mnt_value_slot(m, node, CLUX_STMT_DO_WHILE_CONDITION);
    break;
  case CLUX_NODE_STMT_FOR: {
    node_t *init = node_get_child(node, CLUX_STMT_FOR_INIT);
    if (init) {
      if (node_get_kind(init) == CLUX_NODE_STMT_VAR) {
        if (mnt_visit(m, init) != 0) {
          return -1;
        }
      } else {
        mnt_value(m, init);
      }
    }
    mnt_value_slot(m, node, CLUX_STMT_FOR_CONDITION);
    mnt_value_slot(m, node, CLUX_STMT_FOR_UPDATE);
    return mnt_visit(m, node_get_child(node, CLUX_STMT_FOR_BODY));
  }
  case CLUX_NODE_STMT_SWITCH: {
    mnt_value_slot(m, node, CLUX_STMT_SWITCH_VALUE);
    node_t *branches = node_get_child(node, CLUX_STMT_SWITCH_BODY);
    size_t count =
        branches ? switch_branches_node_get_branch_count(branches) : 0;
    for (size_t idx = 0; idx < count; idx++) {
      node_t *branch = switch_branches_node_get_branch(branches, idx);
      /* patterns 不改写（模式形态非值引用）。 */
      if (mnt_visit(m, branch ? switch_branch_node_get_body(branch) : NULL) !=
          0) {
        return -1;
      }
    }
    break;
  }
  case CLUX_NODE_STMT_ASSERT:
    mnt_value_slot(m, node, CLUX_STMT_ASSERT_CONDITION);
    break;
  case CLUX_NODE_STMT_STATIC_ASSERT:
    mnt_value_slot(m, node, CLUX_STMT_STATIC_ASSERT_CONDITION);
    break;
  case CLUX_NODE_STMT_TYPE:
    /* 别名值是类型表达式：类型位置零改写。 */
    mnt_type(m, stmt_type_node_get_value(node));
    break;
  case CLUX_NODE_STMT_FOREACH: {
    /* 迭代名遮蔽：iterable 之后注册（声名作用于体），帧内登记防泄漏
       污染后续语句解析。 */
    if (mnt_push_frame(m, mnt_top_frame(m) ? mnt_top_frame(m)->prefix : "") !=
        0) {
      return -1;
    }
    mnt_value_slot(m, node, CLUX_STMT_FOREACH_ITERABLE);
    node_t *iter_name = stmt_foreach_node_get_name(node);
    if (iter_name && mnt_is_name_form(iter_name)) {
      char *text = mnt_leaf_text(m, iter_name);
      if (!text) {
        mnt_pop_frame(m);
        return -1;
      }
      int plain = strchr(text, '$') == NULL;
      int rc = plain ? mnt_register(m, text, NULL) : 0;
      allocator_free(m->scratch, (void **)&text);
      if (rc != 0) {
        mnt_pop_frame(m);
        return -1;
      }
    }
    mnt_type(m, stmt_foreach_node_get_type(node));
    int rc = mnt_visit(m, node_get_child(node, CLUX_STMT_FOREACH_BODY));
    mnt_pop_frame(m);
    return rc;
  }
  case CLUX_NODE_STMT_DEFER: {
    /* 捕获名遮蔽 + 帧：体内捕获名引用不误命中外层函数绑定（desugar/closure
       捕获文本匹配前置）。 */
    if (mnt_push_frame(m, mnt_top_frame(m) ? mnt_top_frame(m)->prefix : "") !=
        0) {
      return -1;
    }
    int rc = mnt_register_capture_names(
        m, node_get_child(node, CLUX_STMT_DEFER_CAPTURES));
    if (rc == 0) {
      rc = mnt_visit(m, node_get_child(node, CLUX_STMT_DEFER_BODY));
    }
    mnt_pop_frame(m);
    return rc;
  }
  default:
    /* struct/enum/union/interface/extern 等声明形态：保守 child 遍历
       （方法体经 STMT_FUNC 正常分派）。 */
    return mnt_visit_children(m, node);
  }
  return m->failed ? -1 : 0;
}

/* SYMBOL 叶（sema_ident_leaf 同款通道协议，kind 换 SYMBOL）：文本进
   sema mount_arena（树上 loc 借用跨 pass 存活）+ synthetic loc。
   返回 NULL = 分配失败。 */
static node_t *
mnt_symbol_leaf(mnt_env_t *m, const char *text, const location_t *ref) {
  pass_arena_t *text_arena = (m->ctx->sema && m->ctx->sema->mount_arena)
                                 ? m->ctx->sema->mount_arena
                                 : m->ctx->arena;
  size_t len = strlen(text);
  char *owned = pass_arena_alloc(text_arena, len + 1);
  node_t *node = owned ? create_symbol_node(m->channel) : NULL;
  if (!owned || !node) {
    if (node) {
      delete_node(&node);
    }
    return NULL;
  }
  memcpy(owned, text, len + 1);
  location_t loc = *ref;
  loc.begin.offset = owned;
  loc.end.offset = owned + len;
  location_mark_synthetic(&loc);
  node_set_location(node, &loc);
  return node;
}

/* 成员方法调用固化（T9 路线 A，method 前移）：callee 为 "." binary（左
   receiver、右方法名叶）且 receiver 类型（typecheck 结果表，本 pass
   输入 = 语义期 原树指针有效）unwrap 后为 class、方法名在 method
   名单（typecheck 已 install 三表）→ 改写为普通调用：callee 换方法
   id 叶（键 "C.m" 与方法本体挂载键同源，sema_fixpoint_func_id 幂等
   ——先遇调用点后遇本体同号）、receiver 前置首参。self 形态判据与
   exec_member_call 对齐：值接收者包 .&（后缀 binary 无右叶），指针
   接收者原样。非方法形态（func 值字段/attribute/非 class 接收者/
   合成方法名）不动——func 值字段调用落通用 callee 求值路径，合成名
   （$）方法随 T4 实例化通道，本体不挂载（plain 判定对偶），固化反致
   调用点与本体脱钩。
   #546 批 2（delta-design 2.3）："::" 静态方法调用固化——左叶为
   class 名（typecheck :: 分支登记 described type 锚点）且方法在册时
   callee 换同键 id 叶，receiver 不前置（静态方法无 self 语义）；
   属性访问（Type::attr）不在 method 表，is_method 判据天然排除。 */
static void mnt_fix_member_call(mnt_env_t *m, node_t *node) {
  node_t *callee = call_node_get_callee(node);
  if (!callee || node_get_kind(callee) != CLUX_NODE_EXPR_BINARY) {
    return;
  }
  node_t *receiver = binary_node_get_left(callee);
  node_t *symbol = binary_node_get_symbol(callee);
  node_t *method_ref = binary_node_get_right(callee);
  if (!receiver || !symbol ||
      node_get_kind(method_ref) != CLUX_NODE_LITERAL_IDENTIFIER) {
    return;
  }
  /* 只处理 "."："::" 命名空间访问同形，文本判别。 */
  char *op = mnt_leaf_text(m, symbol);
  if (!op) {
    m->failed = 1;
    return;
  }
  /* "." member call vs "::" static call，文本判别（":"/"as" 等同形
     binary 不入）。 */
  int is_member = strcmp(op, ".") == 0;
  int is_static = strcmp(op, "::") == 0;
  allocator_free(m->scratch, (void **)&op);
  if (!is_member && !is_static) {
    return;
  }
  char *mname = mnt_leaf_text(m, method_ref);
  if (!mname) {
    m->failed = 1;
    return;
  }
  if (strchr(mname, '$') != NULL) {
    allocator_free(m->scratch, (void **)&mname);
    return; /* 合成方法名：本体不挂载，保持原样 */
  }
  /* receiver 类型锚点：qualifier unwrap；指针接收者取 base 作查找
     通道（argv[0] 形态仍按原 receiver 判定，exec 同构）。 */
  clux_type_t *type = clux_type_unwrap(sema_get_node_type(m->sema, receiver));
  int by_ptr = 0;
  if (type && clux_type_get_kind(type) == CLUX_TYPE_PTR) {
    by_ptr = 1;
    type = clux_type_unwrap(clux_type_get_ptr_base(type));
  }
  /* 方法名单门禁（#420 三表删除后 CLASS-only，镜像 exec_magic_is_host）：
     class 退化为 struct+方法（2026-12-07 裁决），方法键带类名限定
     （"C.m"），固化后调用点直接命中 method 全局化的模块级真值。struct 是
     纯数据记录，无方法表，走通用路径。 */
  clux_type_kind_t host_kind = type ? clux_type_get_kind(type) : CLUX_TYPE_VOID;
  int is_method =
      host_kind == CLUX_TYPE_CLASS && clux_class_is_method(type, mname);
  if (!type || !is_method) {
    allocator_free(m->scratch, (void **)&mname);
    return; /* func 值字段调用/非方法名/非宿主接收者：通用路径 */
  }
  const char *struct_name = clux_type_get_name(type);
  char *key = struct_name ? mnt_join_key(m, struct_name, mname) : NULL;
  if (!key) {
    allocator_free(m->scratch, (void **)&mname);
    m->failed = 1;
    return;
  }
  const char *id = sema_fixpoint_func_id(m->fp, key);
  allocator_free(m->scratch, (void **)&mname);
  if (!id) {
    m->failed = 1;
    return;
  }
  node_t *leaf =
      sema_ident_leaf(m->ctx, m->channel, id, node_get_location(method_ref));
  if (!leaf) {
    m->failed = 1;
    return;
  }
  if (is_static) {
    /* "::" 静态调用（#546 批 2）：receiver（类型名）不前置——静态方法
       无 self 语义，前置即伪造签名。callee 换方法 id 叶，实参原位。 */
    call_node_set_callee(node, leaf);
    return;
  }
  node_t *self_arg = receiver;
  if (leaf && !by_ptr) {
    /* 值接收者取址：后缀形态复用 binary（无右叶），符号 ".&"。 */
    node_t *addr = create_binary_node(m->channel);
    node_t *sym = mnt_symbol_leaf(m, ".&", node_get_location(receiver));
    if (addr && sym) {
      node_set_location(addr, node_get_location(receiver));
      binary_node_set_left(addr, receiver);
      binary_node_set_symbol(addr, sym);
      self_arg = addr;
    } else {
      if (addr) {
        delete_node(&addr);
      }
      if (sym) {
        delete_node(&sym);
      }
      leaf = NULL;
    }
  }
  if (!leaf) {
    m->failed = 1;
    return;
  }
  call_node_set_callee(node, leaf);
  vec_insert(node_get_children(node), CLUX_EXPR_CALL_FIRST_ARG, self_arg);
}

/* __call__ 调用值固化（M2-7b 批 30，mnt_fix_member_call 同协议镜像）：
   callee 为名字叶且其类型（typecheck 结果表锚点，检查点显式登记）
   unwrap 后为 CLASS（指针形态取 base，实参 0 形态按原 callee 判定）
   且类有 __call__ 方法 → 改写为普通调用：callee 换 "C.__call__" 方法
   id 叶（sema_fixpoint_func_id 幂等——先遇调用点后遇本体同号）、原
   callee 前置首参（值接收者包 .&，指针接收者原样）。合法性由 check
   层 check_magic_call_value 独占校验，这里只做渲染期固化。非 __call__
   宿主（struct 无方法表/函数值/普通函数）不动——走通用 callee 路径。 */
static void mnt_fix_value_call(mnt_env_t *m, node_t *node) {
  node_t *callee = call_node_get_callee(node);
  if (!callee || node_get_kind(callee) != CLUX_NODE_LITERAL_IDENTIFIER) {
    return;
  }
  char *cname = mnt_leaf_text(m, callee);
  if (!cname) {
    m->failed = 1;
    return;
  }
  int is_synth = strchr(cname, '$') != NULL;
  allocator_free(m->scratch, (void **)&cname);
  if (is_synth) {
    return; /* 合成名（$ 协议调用等）：保持原样 */
  }
  clux_type_t *type = clux_type_unwrap(sema_get_node_type(m->sema, callee));
  int by_ptr = 0;
  if (type && clux_type_get_kind(type) == CLUX_TYPE_PTR) {
    by_ptr = 1;
    type = clux_type_unwrap(clux_type_get_ptr_base(type));
  }
  if (!type || clux_type_get_kind(type) != CLUX_TYPE_CLASS ||
      !clux_class_is_method(type, "__call__")) {
    return;
  }
  const char *class_name = clux_type_get_name(type);
  char *key = class_name ? mnt_join_key(m, class_name, "__call__") : NULL;
  if (!key) {
    m->failed = 1;
    return;
  }
  const char *id = sema_fixpoint_func_id(m->fp, key);
  /* key 经 mnt_alloc 登记进 pass arena 块表（mount.c:123），销毁权归
     层收尾批释放——此处手动 free 即 double free（首个 value_call 用例
     WSL ASAN 定位）。member_call 同协议：key 不释放。 */
  if (!id) {
    m->failed = 1;
    return;
  }
  node_t *leaf =
      sema_ident_leaf(m->ctx, m->channel, id, node_get_location(callee));
  node_t *self_arg = callee;
  if (leaf && !by_ptr) {
    /* 值接收者取址：后缀形态复用 binary（无右叶），符号 ".&"。 */
    node_t *addr = create_binary_node(m->channel);
    node_t *sym = mnt_symbol_leaf(m, ".&", node_get_location(callee));
    if (addr && sym) {
      node_set_location(addr, node_get_location(callee));
      binary_node_set_left(addr, callee);
      binary_node_set_symbol(addr, sym);
      self_arg = addr;
    } else {
      if (addr) {
        delete_node(&addr);
      }
      if (sym) {
        delete_node(&sym);
      }
      leaf = NULL;
    }
  }
  if (!leaf) {
    m->failed = 1;
    return;
  }
  call_node_set_callee(node, leaf);
  vec_insert(node_get_children(node), CLUX_EXPR_CALL_FIRST_ARG, self_arg);
}

/* 渲染后缀剥离（M2-7b）：数字字面量渲染时去掉类型后缀（i32 等），sema
   类型判别与 mount 回填共用；与 parser/literal.c 同一白名单，exec 侧
   是 static 不可复用）。返回后缀静态串或 NULL，*num_len 写数字部分
   长度。 */
const char *
sema_render_strip_suffix(const char *text, size_t len, size_t *num_len) {
  static const char *suffixes[] = {"isize",
                                   "usize",
                                   "i8",
                                   "i16",
                                   "i32",
                                   "i64",
                                   "u8",
                                   "u16",
                                   "u32",
                                   "u64",
                                   "f32",
                                   "f64",
                                   NULL};
  for (size_t idx = 0; suffixes[idx] != NULL; idx++) {
    size_t slen = strlen(suffixes[idx]);
    if (len > slen && strncmp(text + len - slen, suffixes[idx], slen) == 0) {
      *num_len = len - slen;
      return suffixes[idx];
    }
  }
  *num_len = len;
  return NULL;
}

/* STMT_VAR TYPE 槽回填（移植 clone.c sema_clone_var_fixup 的守卫与
   分层语义，目标通道换 pass arena id 叶）。 */
static void mnt_var_fixup(mnt_env_t *m, node_t *stmt, node_t *value) {
  const location_t *loc = node_get_location(value);
  const char *type_name = NULL;
  char *owned_name = NULL;
  node_kind_t kind = node_get_kind(value);
  if (kind == CLUX_NODE_LITERAL_BOOLEAN) {
    type_name = "bool";
  } else if (kind == CLUX_NODE_LITERAL_NUMERIC) {
    char *text = location_get(loc, m->scratch);
    if (!text) {
      m->failed = 1;
      return;
    }
    size_t num_len = 0;
    const char *suffix = sema_render_strip_suffix(text, strlen(text), &num_len);
    if (suffix) {
      type_name = suffix;
    } else {
      /* 无后缀整数默认 i32：VALUE 文本补后缀（mount_arena——树上 loc
         offset 指向该文本，须跨 pass 存活；synthetic loc 原地改写，
         不替换节点）。 */
      char suffixed[64];
      if (snprintf(suffixed, sizeof(suffixed), "%si32", text) <
          (int)sizeof(suffixed)) {
        size_t len = strlen(suffixed);
        char *owned =
            m->ctx->sema && m->ctx->sema->mount_arena
                ? (char *)pass_arena_alloc(m->ctx->sema->mount_arena, len + 1)
                : mnt_text(m, suffixed, len);
        if (owned && m->ctx->sema && m->ctx->sema->mount_arena) {
          memcpy(owned, suffixed, len + 1);
        }
        if (owned) {
          location_t relocated = *loc;
          relocated.begin.offset = owned;
          relocated.end.offset = owned + len;
          location_mark_synthetic(&relocated);
          node_set_location(value, &relocated);
          type_name = "i32";
        } else {
          m->failed = 1;
        }
      }
    }
    allocator_free(m->scratch, (void **)&text);
  } else if (kind == CLUX_NODE_EXPR_CONSTRUCT) {
    node_t *value_type = construct_node_get_type(value);
    if (value_type) {
      owned_name = mnt_leaf_text(m, value_type);
      if (owned_name) {
        type_name = owned_name;
      }
    }
  }
  /* 第一层（字面量/构造）不覆盖：兜底查类型结果表（§8.5）。具名类型
     原名即 id 顺带登记进不动点表；func 类型/无名类型不强填（§2.8
     边界，回填面与旧管线一致）。 */
  if (!type_name) {
    clux_type_t *type = sema_get_node_type(m->sema, stmt);
    if (type && clux_type_get_kind(type) != CLUX_TYPE_FUNC) {
      const char *name = clux_type_get_name(type);
      if (name && name[0]) {
        type_name = name;
        if (!sema_fixpoint_type_id(m->fp, type)) {
          m->failed = 1;
        }
      }
    }
  }
  if (type_name && !m->failed) {
    node_t *leaf = sema_ident_leaf(m->ctx, m->channel, type_name, loc);
    if (!leaf) {
      m->failed = 1;
    } else {
      node_set_child(stmt, CLUX_STMT_VAR_TYPE, leaf);
    }
  }
  allocator_free(m->scratch, (void **)&owned_name);
}

static int mnt_visit_var(mnt_env_t *m, node_t *node) {
  /* 变量名登记为遮蔽绑定（引用解析时同名函数被遮蔽）。 */
  node_t *name = stmt_var_node_get_name(node);
  if (name && mnt_is_name_form(name)) {
    char *text = mnt_leaf_text(m, name);
    if (!text) {
      return -1;
    }
    int plain = strchr(text, '$') == NULL;
    if (plain && mnt_register(m, text, NULL) != 0) {
      allocator_free(m->scratch, (void **)&text);
      return -1;
    }
    allocator_free(m->scratch, (void **)&text);
  }
  vec_t *children = node_get_children(node);
  if (vec_get_size(children) < (size_t)CLUX_STMT_VAR_FIRST_DECORATOR) {
    return mnt_visit_children(m, node);
  }
  node_t *type_child = (node_t *)vec_get(children, CLUX_STMT_VAR_TYPE);
  node_t *value_child = (node_t *)vec_get(children, CLUX_STMT_VAR_VALUE);
  if (!type_child && value_child) {
    mnt_var_fixup(m, node, value_child);
    if (m->failed) {
      return -1;
    }
  }
  /* 分槽：TYPE 类型位置零改写；VALUE 值位置固化函数名引用。 */
  mnt_type(m, type_child);
  mnt_value_slot(m, node, CLUX_STMT_VAR_VALUE);
  /* 装饰器子（slot≥6，语义期 已材质化常态无残留）：保留原 child
     遍历行为（装饰器 CALL callee 改写与切换前一致）。 */
  for (size_t idx = (size_t)CLUX_STMT_VAR_FIRST_DECORATOR;
       idx < vec_get_size(children);
       idx++) {
    if (mnt_visit(m, node_get_child(node, idx)) != 0) {
      return -1;
    }
  }
  return m->failed ? -1 : 0;
}

/* T2.2 magic 钩子名单判据：__name__ 形态（名字合成三分法保留域全部
   钩子——生命周期四钩子/运算符 15+3/链族/__call__/__len__/__eq__ 等）
   的并集谓词（len>=5 排除裸 "__"/"____"）。USE_EXEMPT_MAGIC 豁免登记
   落本挂载点而非 D4 表的 classhook 行：classhook 层 $f$N 尚未取号，
   name+id 只在本点共存；方法与顶层自由函数同名单判定（三分法保留
   域语义一致）。 */
static int mnt_is_magic_name(const char *text) {
  size_t len = strlen(text);
  return len >= 5 && strncmp(text, "__", 2) == 0 &&
         strcmp(text + len - 2, "__") == 0;
}

static int mnt_visit_func(mnt_env_t *m, node_t *node) {
  node_t *decl = stmt_func_node_get_func_decl(node);
  if (!decl) {
    return mnt_visit_children(m, node);
  }
  node_t *name = func_decl_node_get_name(decl);
  node_t *body = func_decl_node_get_body(decl);
  /* 无体=前向声明壳（未 seal）：不挂载不注册，名字与引用点保持原文
     （输出期展示名与原名一致，树文本自洽）。合成名（$）跳过。 */
  if (!name || !body || !mnt_is_plain_name(m, name)) {
    return mnt_visit_children(m, node);
  }
  char *text = mnt_leaf_text(m, name);
  if (!text) {
    return -1;
  }
  /* M2-3（spec 规则 11）：构造钩子帧判据在 text 释放前捕获——帧内
     self 整体 TDZ，整体赋值派发 __init_copy__（构造出生）。 */
  int is_ctor =
      strcmp(text, "__init__") == 0 || strcmp(text, "__init_copy__") == 0;
  int is_magic = mnt_is_magic_name(text);
  mnt_frame_t *frame = mnt_top_frame(m);
  char *key = mnt_join_key(m, frame ? frame->prefix : "", text);
  allocator_free(m->scratch, (void **)&text);
  if (!key) {
    return -1;
  }
  const char *id = sema_fixpoint_func_id(m->fp, key);
  if (!id) {
    return -1;
  }
  /* T2.2 登记：①magic 名单豁免（活根保证派发链免剪）；②mount 前按
     原名登记的状态（install/decorate 层）归并到本 id 条目——方法/嵌
     函数与顶层同名归并是保守放行（误豁免方向安全）。归并幂等，
     顶层函数已由 mount_ids 预登记环节数归并（同键同 id）。 */
  if (is_magic) {
    (void)use_mark_exempt(m->ctx->uses, id, USE_EXEMPT_MAGIC);
  }
  node_t *leaf =
      sema_ident_leaf(m->ctx, m->channel, id, node_get_location(name));
  if (!leaf) {
    return -1;
  }
  func_decl_node_set_name(decl, leaf);
  /* 定义名在所属作用域可见（源码序）；体帧另注册供递归解析。 */
  text = mnt_leaf_text(m, name);
  if (!text) {
    return -1;
  }
  int rc = mnt_register(m, text, id);
  if (rc == 0 && m->ctx->uses) {
    /* 挂载本身不构成引用（不加 module_used 活根）——仅归并 pre-mount
       原名登记（install/decorate；归并幂等，顶层已由预登记环节处理）。 */
    rc = use_alias(m->ctx->uses, text, id) == 0 ? 0 : -1;
  }
  allocator_free(m->scratch, (void **)&text);
  if (rc != 0) {
    return -1;
  }
  /* 体帧前缀 = key：声明头（捕获/形参/返回类型）随体帧遍历（类型
     表达式不改写），嵌套函数键由此逐层累积。 */
  if (mnt_push_frame(m, key) != 0) {
    return -1;
  }
  /* M2-3（spec 规则 11）：构造钩子帧状态——嵌套帧保存外层、退出恢复
     （嵌套闭包帧天然隔离不误分流）。self 名取首参，借 channel arena
     副本（pass 期存续）；非构造帧 / 首参非名字形态 → hook_self NULL
     短路零分流。 */
  const char *saved_self = m->hook_self;
  int saved_tdz = m->hook_tdz;
  int hook_fail = 0;
  m->hook_self = NULL;
  m->hook_tdz = 0;
  node_t *captures = func_decl_node_get_captures(decl);
  node_t *params = func_decl_node_get_params(decl);
  if (is_ctor) {
    node_t *first = func_params_node_get_param_count(params) > 0
                        ? func_params_node_get_param(params, 0)
                        : NULL;
    node_t *self_name = first ? func_param_node_get_name(first) : NULL;
    if (self_name && mnt_is_name_form(self_name)) {
      char *self_text = mnt_leaf_text(m, self_name);
      if (self_text) {
        m->hook_self = mnt_text(m, self_text, strlen(self_text));
        allocator_free(m->scratch, (void **)&self_text);
      }
      if (m->hook_self) {
        m->hook_tdz = 1;
      } else {
        hook_fail = 1;
      }
    }
  }
  /* 捕获名/形参名登记为体帧遮蔽绑定——同名函数被内层形参/捕获遮蔽时
     引用不改写（closure 条目/捕获文本匹配正确性的前置）。仅用户源码名。 */
  if (!hook_fail && mnt_register_shadow(m, captures, params) != 0) {
    hook_fail = 1;
  }
  if (hook_fail) {
    mnt_pop_frame(m);
    m->hook_self = saved_self;
    m->hook_tdz = saved_tdz;
    return -1;
  }
  /* 签名分槽：捕获/形参类型槽走类型位置（DEFAULT 值位置）、返回类型
     类型位置；GENERICS 模板参数不进遍历。 */
  mnt_capture_types(m, captures);
  mnt_params(m, params);
  mnt_type(m, func_decl_node_get_return(decl));
  rc = mnt_visit(m, func_decl_node_get_body(decl));
  if (rc == 0) {
    /* STMT_FUNC 装饰器子（slot≥1，本批未收编）：保留原 child 遍历
       行为（与切换前的 callee 改写一致，收编后随 语义期 出口消解）。 */
    vec_t *children = node_get_children(node);
    for (size_t idx = 1; idx < vec_get_size(children); idx++) {
      if (mnt_visit(m, node_get_child(node, idx)) != 0) {
        rc = -1;
        break;
      }
    }
  }
  mnt_pop_frame(m);
  m->hook_self = saved_self;
  m->hook_tdz = saved_tdz;
  return rc;
}

static int mnt_visit(mnt_env_t *m, node_t *node) {
  if (!node) {
    return 0;
  }
  switch (node_get_kind(node)) {
  case CLUX_NODE_STMT_FUNC:
    return mnt_visit_func(m, node);
  case CLUX_NODE_STMT_VAR:
    return mnt_visit_var(m, node);
  case CLUX_NODE_EXPR_CALL:
    mnt_fix_member_call(m, node);
    if (m->failed) {
      return -1;
    }
    mnt_fix_value_call(m, node);
    if (m->failed) {
      return -1;
    }
    /* callee + 实参一体走值位置遍历（嵌套调用递归同规）。 */
    mnt_value(m, node);
    return m->failed ? -1 : 0;
  case CLUX_NODE_STMT_STRUCT: {
    /* struct 帧（T9→#420 收口）：struct 是纯数据记录，方法/属性成员
       已被 parser 门禁拒绝，本帧不再产出 "S.m" 方法键；保留仅作
       children 遍历的前缀限定与过渡期防御（批 3 收死前若仍有方法
       形态混入，键形态不漂移）。无名/非名字形态退化为不 push。 */
    node_t *decl = stmt_struct_node_get_struct_decl(node);
    node_t *name = decl ? struct_decl_node_get_name(decl) : NULL;
    if (!name || !mnt_is_name_form(name)) {
      return mnt_visit_children(m, node);
    }
    char *text = mnt_leaf_text(m, name);
    if (!text) {
      return -1;
    }
    int rc = mnt_push_frame(m, text);
    allocator_free(m->scratch, (void **)&text);
    if (rc != 0) {
      return -1;
    }
    rc = mnt_visit_children(m, node);
    mnt_pop_frame(m);
    return rc;
  }
  case CLUX_NODE_STMT_CLASS: {
    /* class 帧（批 3，#409 黑盒解除）：class 退化为 struct+方法
       （2026-12-07 裁决）——prefix=类名 → 方法键 "C.m" 带类型限定（id
       + 命名空间容器名），跨类同名方法天然不撞；方法体帧随之嵌套
       "C.m.<inner>"。与 struct 帧同构，method 之后搬运到模块级时 $f$N
       id 叶已固化，display 定夺按键末段产 "C$m"。 */
    node_t *decl = stmt_class_node_get_class_decl(node);
    node_t *name = decl ? class_decl_node_get_name(decl) : NULL;
    if (!name || !mnt_is_name_form(name)) {
      return mnt_visit_children(m, node);
    }
    char *text = mnt_leaf_text(m, name);
    if (!text) {
      return -1;
    }
    int rc = mnt_push_frame(m, text);
    allocator_free(m->scratch, (void **)&text);
    if (rc != 0) {
      return -1;
    }
    rc = mnt_visit_children(m, node);
    mnt_pop_frame(m);
    return rc;
  }
  case CLUX_NODE_STMT_BLOCK: {
    /* 块帧：序号入键路径，同级兄弟块同名函数天然消歧。"#" 不出现在
       标识符中——块前缀与函数名的键空间隔离（模块级块 "#b3" ≠ 函数
       "b3" 键 "b3"，嵌套键不双源撞键）。上限同 join_key 512。 */
    mnt_frame_t *parent = mnt_top_frame(m);
    const char *parent_prefix = parent && parent->prefix ? parent->prefix : "";
    char prefix[512];
    int wrote = snprintf(
        prefix, sizeof(prefix), "%s#b%zu", parent_prefix, ++m->scope_seq);
    if (wrote < 0 || (size_t)wrote >= sizeof(prefix)) {
      return -1; /* 前缀超限：防截断撞键 */
    }
    if (mnt_push_frame(m, prefix) != 0) {
      return -1;
    }
    int rc = mnt_visit_children(m, node);
    mnt_pop_frame(m);
    return rc;
  }
  default:
    return mnt_stmt(m, node);
  }
}

int mount_ids(pipe_ctx_t *ctx, node_t *tree) {
  if (!ctx || !tree) {
    return -1;
  }
  allocator_t *facade = pass_arena_facade(ctx->arena);
  if (!facade) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return -1;
  }
  mnt_env_t env;
  env.ctx = ctx;
  env.sema = ctx->sema;
  env.fp = &ctx->sema->fixpoint;
  env.channel = facade;
  env.scratch = clux_context_get_allocator(ctx->engine);
  env.scope_seq = 0;
  env.hook_self = NULL;
  env.hook_tdz = 0;
  env.failed = 0;
  env.frames = create_vec(facade);
  env.eq_synthed = create_vec(facade);
  if (!env.frames || !env.eq_synthed || mnt_push_frame(&env, "") != 0) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return -1;
  }
  /* 模块级函数预登记（5.14 规则 6 全序可见）：函数定义不问源码序对
     全模块可见，源码序注册会让先 walk 的函数体漏解析后置定义的调用点
     （callee 保持用户文本，与 flowcheck 按 id 登记的模块帧相位错位）。
     先按源码序把全部有体 + plain name 的模块级函数以同名键取号并登记
     进模块帧，再进树 walk：id 取号顺序与逐定义 walk 一致（同键恒同
     id，mnt_visit_func 的重复注册幂等）；无体前向声明壳不预登记（与
     挂载跳过条件一致，引用点文本由检查期模块帧声明条目兜住）。 */
  {
    vec_t *tops = node_get_children(tree);
    for (size_t idx = 0; idx < vec_get_size(tops); idx++) {
      node_t *stmt = node_get_child(tree, idx);
      if (!stmt || node_get_kind(stmt) != CLUX_NODE_STMT_FUNC) {
        continue;
      }
      node_t *decl = stmt_func_node_get_func_decl(stmt);
      node_t *name = decl ? func_decl_node_get_name(decl) : NULL;
      node_t *body = decl ? func_decl_node_get_body(decl) : NULL;
      if (!name || !body || !mnt_is_plain_name(&env, name)) {
        continue;
      }
      char *text = mnt_leaf_text(&env, name);
      if (!text) {
        mnt_pop_frame(&env);
        clux_context_diag(
            ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
        return -1;
      }
      char *key = mnt_join_key(&env, "", text);
      if (key) {
        const char *id = sema_fixpoint_func_id(env.fp, key);
        if (id && mnt_register(&env, text, id) != 0) {
          key = NULL;
        }
        /* T2.2：模块级函数预登记环节兼任名字→id 归并点——install/
           decorate 层按源码原名登记的引用/豁免（彼时 $f$N 未取号）
           在 name+id 共存点归并；登记侧不预取号以维持 $f$N 分配序
           （golden 稳定），归并在此单点补账。 */
        if (id) {
          (void)use_alias(ctx->uses, text, id);
        }
      }
      allocator_free(env.scratch, (void **)&text);
      if (!key) {
        mnt_pop_frame(&env);
        clux_context_diag(
            ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
        return -1;
      }
    }
  }
  int rc = mnt_visit(&env, tree);
  mnt_pop_frame(&env);
  if (rc != 0 || env.failed) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return -1;
  }
  /* $eq 合成体挂载（#546 批 3）：walk 后追加——不进树内遍历，self/o
     形参名不会被叶解析误换，零重入；unsupported 条目已回滚不在表内。 */
  for (size_t idx = 0; idx < vec_get_size(env.eq_synthed); idx++) {
    mnt_eq_entry_t *entry = (mnt_eq_entry_t *)vec_get(env.eq_synthed, idx);
    if (entry && entry->stmt) {
      program_node_add_stmt(tree, entry->stmt);
    }
  }
  return 0;
}

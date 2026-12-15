/* flowcheck 层——out 义务（T2.5 拆分）：*out 形参类型判定/
   履行置位与解引用读检查/钩子帧判定/签名清除与调用点守卫。 */
#include "sema/flowcheck_internal.h"

/* ---- out 指针与 TDZ 类型化（5.17，US202612080001 批C-1）----
   帧状态机：*out T 形参 assigned=0 入帧（out_pending），out_param 位
   标记通道；履行（p.* = v）置位，转传置位由批C-3 签名清除落点承担。
   all-paths 履行复用既有确定性赋值框架（snapshot/restore/merge 按
   帧表下标运作，out 条目自动获得路径敏感）。义务通道 out *T：字段级
   TDZ 复用钩子帧 FIELD 条目机制，宿主表记录帧退出终态校验依据。 */

/* 类型表达式前缀修饰符叶判定（*T/out T/const T 等）：左无操作数形态，
   symbol 叶 loc 全等匹配。 */
bool flowcheck_type_prefix_is(node_t *node, const char *op) {
  if (!node || node_get_kind(node) != CLUX_NODE_EXPR_BINARY ||
      binary_node_get_left(node)) {
    return false;
  }
  node_t *symbol = binary_node_get_symbol(node);
  return symbol && location_is(node_get_location(symbol), op);
}

/* *out T（out 在内）：整体通道——指向整体未初始化 T，必写且写前禁读
   （must-init 履行态由帧表 assigned 承载）。 */
bool flowcheck_param_type_is_out_ptr(node_t *ptype) {
  return flowcheck_type_prefix_is(ptype, "*") &&
         flowcheck_type_prefix_is(binary_node_get_right(ptype), "out");
}

/* *out const T：整体通道 + const 时序门（5.17.1 规则3）——前缀链
   *→out→const，首履行即 const 锁定点。 */
bool flowcheck_param_type_is_out_const_ptr(node_t *ptype) {
  if (!flowcheck_param_type_is_out_ptr(ptype)) {
    return false;
  }
  node_t *inner = binary_node_get_right(ptype);
  return flowcheck_type_prefix_is(binary_node_get_right(inner), "const");
}

/* out *T（out 在外）：义务通道——指向字段级 TDZ 对象；T 为 base 名叶
   （struct/class 名，字段表查询键），命中回传文本，返回真。 */
bool flowcheck_param_type_is_ptr_out(node_t *ptype,
                                     const char **out_base,
                                     size_t *out_base_len) {
  if (!flowcheck_type_prefix_is(ptype, "out")) {
    return false;
  }
  node_t *inner = binary_node_get_right(ptype);
  if (!flowcheck_type_prefix_is(inner, "*")) {
    return false;
  }
  node_t *base = binary_node_get_right(inner);
  if (!flowcheck_is_name_leaf(base)) {
    return false;
  }
  return flowcheck_name_text(node_get_location(base), out_base, out_base_len);
}

void flowcheck_out_host_push(flowcheck_env_t *env,
                             vec_t *hosts,
                             flowcheck_bind_t *entry,
                             const location_t *loc,
                             const char *prefix,
                             size_t prefix_len,
                             const char *label,
                             size_t label_len) {
  flowcheck_out_host_t *host = pass_arena_alloc(env->ctx->arena, sizeof(*host));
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

/* M2-4 出生写 cast base 解包：mount 把 out const 出生写 p.* = v 改写为
   (p as *T).* = v（cast away const，规则 12 / 擦除规则 14 收敛 *const T）。
   flowcheck 晚于 typecheck 运行，deref base 须穿透 `as` 二元节点取左
   名字叶；裸名字叶形态原样返回。非名字叶返回 NULL。 */
static node_t *flowcheck_deref_base_name(node_t *deref) {
  node_t *base = binary_node_get_left(deref);
  if (flowcheck_is_name_leaf(base)) {
    return base;
  }
  if (base && node_get_kind(base) == CLUX_NODE_EXPR_BINARY) {
    node_t *symbol = binary_node_get_symbol(base);
    if (symbol && location_is(node_get_location(symbol), "as") &&
        flowcheck_is_name_leaf(binary_node_get_left(base))) {
      return binary_node_get_left(base);
    }
  }
  return NULL;
}

/* *out 履行（规则4 封闭集）：纯 '=' 且目标为 p.*（后缀一元 deref，
   base 名叶——M2-4 出生写经 flowcheck_deref_base_name 兼容 cast 包裹
   形态）→ 置位。先置位再求值左侧，目标求值不再误报读检查；
   复合赋值不置位——隐含读取走 flowcheck_out_deref_read 报错。
   C-4 扩展①（规则3 时序门）：*out const T 的首履行即 const 锁定点，
   已履行再赋值违约（5.17.3 场景4）。
   C-4 扩展②（规则11，用例7）：p.* 整体赋值 = 构造语义——目标无旧值
   可析构，全字段一并出生，p.<field> 前缀 FIELD 条目（钩子帧 self /
   out *T 义务通道）全量置位消除字段级 TDZ。普通局部（无 FIELD 条目）
   前缀扫描天然 no-op，无误消除。 */
void flowcheck_out_deref_fulfill(flowcheck_env_t *env, node_t *left) {
  if (node_get_kind(left) != CLUX_NODE_EXPR_BINARY ||
      binary_node_get_right(left)) {
    return;
  }
  node_t *symbol = binary_node_get_symbol(left);
  if (!symbol || !location_is(node_get_location(symbol), ".*")) {
    return;
  }
  node_t *base = flowcheck_deref_base_name(left);
  if (!base) {
    return;
  }
  const location_t *loc = node_get_location(base);
  const char *text = NULL;
  size_t len = 0;
  if (!flowcheck_name_text(loc, &text, &len)) {
    return;
  }
  flowcheck_bind_t *hit = flowcheck_find(env->entries, text, len);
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
    hit->ever = 1; /* M3-1：任一路径履行即单调置位 */
  }
  /* 整体赋值消除全部字段 TDZ：复合键 <base>.<field> 前缀匹配（FIELD
     条目一层复合键，宿主精确命中——entry[len]=='.' 排除同前缀名）。 */
  for (size_t idx = 0; idx < vec_get_size(env->entries); idx++) {
    flowcheck_bind_t *entry = (flowcheck_bind_t *)vec_get(env->entries, idx);
    if (entry->kind_tag == CLUX_NODE_FIELD && entry->len > len + 1 &&
        memcmp(entry->text, text, len) == 0 && entry->text[len] == '.') {
      entry->assigned = 1;
      entry->ever = 1; /* M3-1：任一路径消解即单调置位 */
    }
  }
}

/* *out 解引用读检查（规则4 写前禁读）：p.* 读时宿主条目未履行即报
   （5.17.3 异常场景2 文案）。履行后视作 *T 可读（规则7 帧内降级，
   类型不变，仅帧内 DFA 状态迁移）。 */
void flowcheck_out_deref_read(flowcheck_env_t *env, node_t *node) {
  node_t *base = flowcheck_deref_base_name(node);
  if (!base) {
    return;
  }
  const location_t *loc = node_get_location(base);
  const char *text = NULL;
  size_t len = 0;
  if (!flowcheck_name_text(loc, &text, &len)) {
    return;
  }
  flowcheck_bind_t *hit = flowcheck_find(env->entries, text, len);
  if (hit && hit->out_param && !hit->assigned) {
    clux_context_diag(env->ctx->engine,
                      CLUX_DIAG_ERROR,
                      node_get_location(node),
                      "cannot read out target before initialization");
    env->failed = 1;
  }
}

/* 层2 钩子帧判定：声明名 $f$N id 经 fixpoint key 尾段 ∈
   {__init__, __init_copy__}（排除 __dispose__）+ struct 字段表命中 +
   首参 TYPE 槽首字符 '*' 或 "out *" 前缀（指针 self 到位构造形态，
   与 raii 退化通道同界；批D 后构造钩子源级 self 为 out *T）。
   命中回传 self 名与 key 尾段（方法名，借用），返回字段表。 */
flowcheck_struct_def_t *flowcheck_hook_frame_info(flowcheck_env_t *env,
                                                  node_t *decl,
                                                  const char **out_self,
                                                  size_t *out_self_len,
                                                  const char **out_method) {
  *out_self = NULL;
  *out_self_len = 0;
  *out_method = NULL;
  node_t *name_node = func_decl_node_get_name(decl);
  if (!flowcheck_is_name_leaf(name_node)) {
    return NULL;
  }
  const location_t *loc = node_get_location(name_node);
  const char *text = NULL;
  size_t len = 0;
  if (!flowcheck_name_text(loc, &text, &len) ||
      !flowcheck_text_has_dollar(text, len)) {
    return NULL;
  }
  sema_fixpoint_func_t *fn = flowcheck_fixpoint_func_by_id(env, text, len);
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
  flowcheck_struct_def_t *def =
      flowcheck_struct_find(env, fn->key, (size_t)(dot - fn->key));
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
  if (!pname || !flowcheck_is_name_leaf(pname) || !tloc ||
      !flowcheck_name_text(tloc, &ttext, &tlen) || tlen == 0 ||
      (ttext[0] != '*' && !(tlen >= 5 && memcmp(ttext, "out *", 5) == 0))) {
    return NULL;
  }
  const location_t *sloc = node_get_location(pname);
  const char *stext = NULL;
  size_t slen = 0;
  if (!flowcheck_name_text(sloc, &stext, &slen)) {
    return NULL;
  }
  *out_self = stext;
  *out_self_len = slen;
  *out_method = tail;
  return def;
}

/* 调用点 callee 定义名提取（C-2）：两形态——直接名字叶（帧内局部
   函数等未退化路径）；闭包协议调用形态 `$f$N.$callee`（closure 退化后
   模块级函数调用，定义名挂 fixpoint id 叶，left 即定义 id）。 */
bool flowcheck_callee_def_name(node_t *callee, const char **text, size_t *len) {
  if (flowcheck_is_name_leaf(callee)) {
    return flowcheck_name_text(node_get_location(callee), text, len);
  }
  if (callee && node_get_kind(callee) == CLUX_NODE_EXPR_BINARY) {
    node_t *left = binary_node_get_left(callee);
    node_t *symbol = binary_node_get_symbol(callee);
    node_t *right = binary_node_get_right(callee);
    if (flowcheck_is_name_leaf(left) && flowcheck_is_name_leaf(symbol) &&
        flowcheck_is_name_leaf(right) &&
        location_is(node_get_location(symbol), ".") &&
        location_is(node_get_location(right), "$callee")) {
      return flowcheck_name_text(node_get_location(left), text, len);
    }
  }
  return false;
}

/* *out 形参实参目标叶提取（C-3 签名清除/转传履行，5.17.1 规则4/9）：
   两形态——x.&（取址轨，postfix binary）；裸名字叶（转传轨，实参即
   指针值本身）。命中回传目标叶，bare 回传是否裸名形态（签名清除只认
   取址轨——裸名仅转传履行合法，普通值裸传是类型层错误，不在此置位）。
   #out 内建已删除（US202612150001 R3），原委托轨不复存在。 */
node_t *flowcheck_out_arg_target(node_t *arg, int *bare) {
  *bare = 0;
  if (!arg) {
    return NULL;
  }
  if (flowcheck_is_name_leaf(arg)) {
    *bare = 1;
    return arg;
  }
  if (node_get_kind(arg) == CLUX_NODE_EXPR_BINARY &&
      !binary_node_get_right(arg)) {
    node_t *symbol = binary_node_get_symbol(arg);
    node_t *base = binary_node_get_left(arg);
    if (symbol && location_is(node_get_location(symbol), ".&") &&
        flowcheck_is_name_leaf(base)) {
      return base;
    }
    return NULL;
  }
  return NULL;
}

/* 复合字段路径文本重建（批D）：沿名字叶 + '.' 二元链自底向上拼接
   "a.b.c"——raii 合成 $copy$ 体内的 self.f.& 等复合目标 loc 为引用拷贝
   不可靠，必须沿 AST 结构链重建。文本经 pass_arena 分配，回传指针。 */
bool flowcheck_field_path_build(flowcheck_env_t *env,
                                node_t *node,
                                char **out_text,
                                size_t *out_len) {
  const char *text = NULL;
  size_t len = 0;
  *out_text = NULL;
  *out_len = 0;
  if (flowcheck_is_name_leaf(node)) {
    if (!flowcheck_name_text(node_get_location(node), &text, &len)) {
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
  if (node && node_get_kind(node) == CLUX_NODE_EXPR_BINARY &&
      !binary_node_get_right(node)) {
    /* #546 批 4：后缀一元 deref（p.*）——mount assign 固化把
       `dst.* = src.*` 改写为 __assign__(&(dst.*), src.*)，整体目标即
       base 名叶本身（规则11 构造语义：指针指向整对象），path 递归
       到 base 即止，不拼接。 */
    node_t *symbol = binary_node_get_symbol(node);
    if (symbol && location_is(node_get_location(symbol), ".*")) {
      return flowcheck_field_path_build(
          env, binary_node_get_left(node), out_text, out_len);
    }
    return false;
  }
  if (node && (node_get_kind(node) == CLUX_NODE_EXPR_BINARY ||
               /* 批 31：PTR_MEMBER 专用节点（base 恒指针接收者）与
                  binary "." 槽位同构，path 重建同规则（mount 固化合成
                  的 self.f 终端即此形态）。 */
               node_get_kind(node) == CLUX_NODE_EXPR_PTR_MEMBER)) {
    node_t *left = binary_node_get_left(node);
    node_t *symbol = binary_node_get_symbol(node);
    node_t *right = binary_node_get_right(node);
    char *ltext = NULL;
    size_t llen = 0;
    if (!left || !right || !symbol ||
        !location_is(node_get_location(symbol), ".") ||
        !flowcheck_is_name_leaf(right)) {
      return false;
    }
    if (!flowcheck_field_path_build(env, left, &ltext, &llen)) {
      return false;
    }
    if (!flowcheck_name_text(node_get_location(right), &text, &len)) {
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

/* M2-1：按文本精确+前缀消除未消解 FIELD 条目（从 flowcheck_out_ptr_
   target_clear 循环提取，供整体委托（f(x.&) 清 x.* FIELD 残余）与
   字段级委托（f(x.a.&) 只清子目标）两级粒度共用）。M2-2 起公开：
   flowcheck_assign_target 对显式 out var 整体赋值（TDZ 整体赋值=
   构造语义）同款复用。 */
void flowcheck_field_entries_clear(flowcheck_env_t *env,
                                   const char *text,
                                   size_t len) {
  for (size_t eidx = 0; eidx < vec_get_size(env->entries); eidx++) {
    flowcheck_bind_t *entry = (flowcheck_bind_t *)vec_get(env->entries, eidx);
    if (entry->kind_tag != CLUX_NODE_FIELD || entry->assigned) {
      continue;
    }
    if ((entry->len == len && memcmp(entry->text, text, len) == 0) ||
        (entry->len > len + 1 && memcmp(entry->text, text, len) == 0 &&
         entry->text[len] == '.')) {
      entry->assigned = 1;
      entry->ever = 1; /* M3-1：任一路径消解即单调置位 */
    }
  }
}

/* out *T 实参目标 FIELD 条目消除（批D，C-3 勘误③）：构造义务转交
   callee，调用点消除目标前缀 p.<field> FIELD 条目——帧退出终态校验
   不误报。三轨目标：x.&（整体取址）/ 裸名（转传，只清 FIELD 条目
   ——义务通道整对象入帧即 assigned）；复合字段目标 x.f.&（raii
   $copy$ 体内递归直调）按重建文本精确/前缀消除。 */
void flowcheck_out_ptr_target_clear(flowcheck_env_t *env, node_t *arg) {
  int bare = 0;
  node_t *leaf = flowcheck_out_arg_target(arg, &bare);
  const char *text = NULL;
  size_t len = 0;
  if (leaf) {
    if (!flowcheck_name_text(node_get_location(leaf), &text, &len) ||
        flowcheck_text_has_dollar(text, len)) {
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
        !flowcheck_field_path_build(
            env, binary_node_get_left(arg), &built, &len) ||
        flowcheck_text_has_dollar(built, len)) {
      return;
    }
    text = built;
  }
  flowcheck_field_entries_clear(env, text, len);
  if (!bare) {
    /* 取址/委托轨：callee 签名承诺到位构造，整对象同 *out 签名
       清除置位（义务通道条目本就 assigned=1，此处置位覆盖普通
       TDZ 局部目标）。 */
    flowcheck_bind_t *target = flowcheck_find(env->entries, text, len);
    if (target && !target->is_type) {
      target->assigned = 1;
      target->ever = 1; /* M3-1：任一路径消解即单调置位 */
    }
  }
}

/* M2-2 FIELD 条目残留探针（规则9 逃逸门）：text 精确命中或 <text>.<field>
   前缀命中任一未消解 FIELD 条目 → 目标处于字段级 TDZ。 */
static int flowcheck_out_field_tdz_live(flowcheck_env_t *env,
                                        const char *text,
                                        size_t len) {
  for (size_t idx = 0; idx < vec_get_size(env->entries); idx++) {
    flowcheck_bind_t *entry = (flowcheck_bind_t *)vec_get(env->entries, idx);
    if (entry->kind_tag != CLUX_NODE_FIELD || entry->assigned) {
      continue;
    }
    if ((entry->len == len && memcmp(entry->text, text, len) == 0) ||
        (entry->len > len + 1 && memcmp(entry->text, text, len) == 0 &&
         entry->text[len] == '.')) {
      return 1;
    }
  }
  return 0;
}

/* M2-2 局部 TDZ 逃逸门（规则9，2026-12-15 二次裁决）：`*T` 形参契约 =
   非 TDZ 值地址——TDZ 值地址的唯一合法逃逸通道是 `*out T` 形参。任意
   局部 TDZ 源（undefined 起底变量 / 复合未消解字段 / 构造钩子内处于
   局部 TDZ 的 self）传普通 `*T` 形参 → 拒（场景3 文案，变量名插值沿
   use-before-assignment 先例）。两轨实参：
   - 取址轨 x.&：帧内整体条目未赋（out_param 条目承载履行态，其取址
     是指针变量的地址另行分派）即 TDZ；复合轨 x.f.& 另查根整体 TDZ
     （普通 undefined 局部无 FIELD 条目）与 FIELD 残留。
   - 裸名轨 p（指针值本身）：仅限定量位——*out 形参未履行（指针指向
     TDZ 目标）或 FIELD 残留（钩子帧 self / out *T 义务通道宿主）。
   已消解目标（整体已赋且 FIELD 全清）放行——规则10 降级门不在此层。 */
static void flowcheck_out_escape_gate(flowcheck_env_t *env, node_t *arg) {
  int bare = 0;
  node_t *leaf = flowcheck_out_arg_target(arg, &bare);
  const char *text = NULL;
  size_t len = 0;
  char *built = NULL;
  if (leaf) {
    if (!flowcheck_name_text(node_get_location(leaf), &text, &len) ||
        flowcheck_text_has_dollar(text, len)) {
      return;
    }
  } else {
    if (!arg || node_get_kind(arg) != CLUX_NODE_EXPR_BINARY ||
        binary_node_get_right(arg)) {
      return;
    }
    node_t *symbol = binary_node_get_symbol(arg);
    if (!symbol || !location_is(node_get_location(symbol), ".&") ||
        !flowcheck_field_path_build(
            env, binary_node_get_left(arg), &built, &len) ||
        flowcheck_text_has_dollar(built, len)) {
      return;
    }
    text = built;
  }
  flowcheck_bind_t *target = flowcheck_find(env->entries, text, len);
  int tdz = 0;
  if (target && !target->is_type) {
    tdz = (!target->assigned &&
           (bare ? target->out_param : !target->out_param)) ||
          flowcheck_out_field_tdz_live(env, text, len);
  } else if (!bare) {
    /* 复合路径 x.f.& 无整体条目：根整体 TDZ（undefined 局部复合值）或
       FIELD 精确条目未消解（钩子/义务通道宿主的子字段）。 */
    size_t root_len = 0;
    while (root_len < len && text[root_len] != '.') {
      root_len++;
    }
    flowcheck_bind_t *root =
        root_len < len ? flowcheck_find(env->entries, text, root_len) : NULL;
    tdz = (root && !root->is_type && !root->assigned && !root->out_param) ||
          flowcheck_out_field_tdz_live(env, text, len);
  }
  if (tdz) {
    clux_context_diag(env->ctx->engine,
                      CLUX_DIAG_ERROR,
                      node_get_location(arg),
                      "cannot pass address of uninitialized value "
                      "'%.*s' to *T parameter (expected *out T)",
                      (int)len,
                      text);
    env->failed = 1;
  }
}

void flowcheck_out_call_guard(flowcheck_env_t *env, node_t *call) {
  node_t *callee = call_node_get_callee(call);
  const char *text = NULL;
  size_t len = 0;
  if (!flowcheck_callee_def_name(callee, &text, &len)) {
    return;
  }
  /* 两形态皆可达成：STMT_FUNC（chan=FUNC，decl=func_decl 本体）与 closure
     退化后的 STMT_VAR（chan=VALUE，decl=初始化器闭包 EXPR_FUNC_DECL）。
     判定统一收敛到 decl kind，帧内条目缺 decl 时回落模块表。 */
  flowcheck_bind_t *fn = flowcheck_find(env->entries, text, len);
  if (!fn || !fn->decl || node_get_kind(fn->decl) != CLUX_NODE_EXPR_FUNC_DECL) {
    flowcheck_bind_t *mod_fn = flowcheck_find(env->module, text, len);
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
  /* M3-1 合成析构调用判别（US202612150001 规则 13）：hoist 块尾自动
     dispose 调用两形态——无钩子非平凡类型走 $dispose$<mangled> 合成体、
     有 __dispose__ 钩子走 $f$N id（fixpoint key 尾段 __dispose__）。两
     形态首参均纯 *T 取目标地址：规则 9 逃逸门豁免（沿 assign_fixup
     先例——析构是离场读非逃逸初始化）；目标全路径从未初始化
     （!assigned && !ever）时该 CALL 节点指针记入 sema 级 dead-dispose
     表，erase_out 层克隆 STMT_BLOCK 时剪除其 STMT_EXPR 包装（undefined
     变量不析构）。maybe-assigned（ever=1 分支赋值）保留 dispose——跳过
     分支对未初始化值 dispose 的运行期风险按 drop 留口政策文档化。 */
  int dispose_call = (len > 9 && memcmp(text, "$dispose$", 9) == 0);
  if (!dispose_call) {
    sema_fixpoint_func_t *fn_info =
        flowcheck_fixpoint_func_by_id(env, text, len);
    if (fn_info && fn_info->key) {
      const char *dot = strrchr(fn_info->key, '.');
      const char *tail = dot ? dot + 1 : fn_info->key;
      if (strcmp(tail, "__dispose__") == 0) {
        dispose_call = 1;
      }
    }
  }
  if (dispose_call) {
    int dbare = 0;
    node_t *dleaf =
        flowcheck_out_arg_target(call_node_get_arg(call, 0), &dbare);
    if (dleaf) {
      const char *dtext = NULL;
      size_t dlen = 0;
      if (flowcheck_name_text(node_get_location(dleaf), &dtext, &dlen) &&
          !flowcheck_text_has_dollar(dtext, dlen)) {
        flowcheck_bind_t *dtarget = flowcheck_find(env->entries, dtext, dlen);
        if (dtarget && !dtarget->is_type && !dtarget->out_param &&
            !dtarget->assigned && !dtarget->ever) {
          vec_push(env->ctx->sema->dead_disposes, call);
        }
      }
    }
  }
  /* mount assign 固化承接（#546 批4）：exec '=' 无条件派发 magic assign
     且 TDZ 首赋值合法（构造语义，规则11）——固化后的 __assign__(&dst,&src)
     对调用帧整体写穿 *dst。__assign__ self 按批D 裁决是纯 *T（读改写
     语义，非义务通道），签名三通道不命中，改按 fixpoint key 尾段判别
     （flowcheck_hook_frame_info 同款尾段协议）：命中即首实参走
     flowcheck_out_ptr_target_clear 消除目标 FIELD TDZ（构造/拷贝钩子帧
     内 self.f = f / self.f = o.f 固化后无 EXPR_ASSIGN 可置位，置位语义
     由本通道按调用形态承接）。 */
  int assign_fixup = 0;
  {
    sema_fixpoint_func_t *fn_info =
        flowcheck_fixpoint_func_by_id(env, text, len);
    if (fn_info && fn_info->key) {
      const char *dot = strrchr(fn_info->key, '.');
      const char *tail = dot ? dot + 1 : fn_info->key;
      if (strcmp(tail, "__assign__") == 0) {
        flowcheck_out_ptr_target_clear(env, call_node_get_arg(call, 0));
        /* M2-2：TDZ 首赋值经 assign 固化合法（规则11 构造语义）——
           self 形参虽是 *T，目标可能整体 TDZ，逃逸门对本调用豁免。 */
        assign_fixup = 1;
      }
    }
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
       到时已见 assigned=1，天然无报错，无需豁免机制）。两轨分派：
       取址（x.&）对帧内普通 TDZ 条目置位（签名清除，只看签名零函数体
       回溯）；裸名仅当 target 自身是 *out 形参（out_param）时置位（转传
       履行）——普通值裸传 *out 是类型层错误，不在此置位。模块表条目
       不动（帧内执行不改模块时序，同 flowcheck_assign_target 原则）。 */
    /* 批D（C-3 勘误③）：out *T 义务通道形参——实参目标的构造义务转交
       callee，调用点消除其 FIELD 条目（帧退出终态校验不误报），支撑
       $copy$T(self: out *T) 钩子帧体内转传与 self.f.& 复合字段递归
       直调。 */
    {
      const char *po_base = NULL;
      size_t po_base_len = 0;
      if (flowcheck_param_type_is_ptr_out(ptype, &po_base, &po_base_len)) {
        flowcheck_out_ptr_target_clear(env, arg);
        continue;
      }
    }
    if (flowcheck_param_type_is_out_ptr(ptype)) {
      int bare = 0;
      node_t *leaf = flowcheck_out_arg_target(arg, &bare);
      if (leaf && flowcheck_name_text(node_get_location(leaf), &text, &len) &&
          !flowcheck_text_has_dollar(text, len)) {
        flowcheck_bind_t *target = flowcheck_find(env->entries, text, len);
        if (target && !target->is_type && (target->out_param || !bare)) {
          target->assigned = 1;
          target->ever = 1; /* M3-1：任一路径履行即单调置位 */
          /* M2-1 两级粒度（规则 6 通道④）：整体委托 f(x.&) 置位整体
             后连带消除 x.<field> FIELD 残余——callee 对整对象到位构造，
             字段级 TDZ 随整体消解。字段级委托走下方 else 轨只清子目标，
             整体条目不动（验收 A：读其它未消解字段仍报）。 */
          flowcheck_field_entries_clear(env, text, len);
        }
      } else if (leaf == NULL && arg &&
                 node_get_kind(arg) == CLUX_NODE_EXPR_BINARY &&
                 !binary_node_get_right(arg)) {
        node_t *symbol = binary_node_get_symbol(arg);
        if (symbol && location_is(node_get_location(symbol), ".&")) {
          char *built = NULL;
          size_t blen = 0;
          if (flowcheck_field_path_build(
                  env, binary_node_get_left(arg), &built, &blen) &&
              !flowcheck_text_has_dollar(built, blen)) {
            flowcheck_field_entries_clear(env, built, blen);
          }
        }
      }
      continue;
    }
    /* M2-2 局部 TDZ 逃逸门（规则9）：普通 `*T` 形参（`*` 前缀、非
       out 内衬）收 TDZ 目标地址 → 拒；`*out T` 形参是 TDZ 地址唯一
       合法逃逸通道（接收即义务转移）。assign 固化调用与合成析构调用
       已豁免。 */
    if (!assign_fixup && !dispose_call &&
        flowcheck_type_prefix_is(ptype, "*") &&
        !flowcheck_type_prefix_is(binary_node_get_right(ptype), "out")) {
      flowcheck_out_escape_gate(env, arg);
    }
  }
}

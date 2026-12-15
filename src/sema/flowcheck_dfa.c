/* flowcheck 层——帧表+DFA 框架（T2.5 拆分）：名字绑定条目/内建
   类型白名单/通道判重/引用与赋值目标检查/水位栈/快照-恢复-合流/
   fixpoint 表匹配/struct 字段表钩子。 */
#include "sema/flowcheck_internal.h"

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

bool flowcheck_is_builtin_type(const char *text, size_t len) {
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

bool flowcheck_text_eq(const flowcheck_bind_t *entry,
                       const char *text,
                       size_t len) {
  return entry->len == len && memcmp(entry->text, text, len) == 0;
}

bool flowcheck_text_has_dollar(const char *text, size_t len) {
  for (size_t idx = 0; idx < len; idx++) {
    if (text[idx] == '$') {
      return true;
    }
  }
  return false;
}

/* loc 文本区间（零拷贝借用）。 */
bool flowcheck_name_text(const location_t *loc,
                         const char **out_text,
                         size_t *out_len) {
  if (!loc || !loc->begin.offset || loc->begin.offset >= loc->end.offset) {
    return false;
  }
  *out_text = loc->begin.offset;
  *out_len = (size_t)(loc->end.offset - loc->begin.offset);
  return true;
}

/* 名字叶：无孩子的 SYMBOL/LITERAL_IDENTIFIER（与 check_is_name_form
   同构）。 */
bool flowcheck_is_name_leaf(node_t *node) {
  if (!node) {
    return false;
  }
  node_kind_t kind = node_get_kind(node);
  return (kind == CLUX_NODE_SYMBOL || kind == CLUX_NODE_LITERAL_IDENTIFIER) &&
         vec_get_size(node_get_children(node)) == 0;
}

flowcheck_bind_t *flowcheck_find(vec_t *entries, const char *text, size_t len) {
  for (size_t idx = vec_get_size(entries); idx > 0; idx--) {
    flowcheck_bind_t *entry = (flowcheck_bind_t *)vec_get(entries, idx - 1);
    if (flowcheck_text_eq(entry, text, len)) {
      return entry;
    }
  }
  return NULL;
}

/* 注册（帧栈顶 push）。分配失败置 oom 由出口统一报告，返回 NULL；
   成功返回条目指针（out 形参等注册方按需回填正交位）。 */
flowcheck_bind_t *flowcheck_bind_name(flowcheck_env_t *env,
                                      vec_t *entries,
                                      const char *text,
                                      size_t len,
                                      int is_type,
                                      int assigned,
                                      int chan,
                                      node_kind_t kind_tag,
                                      int declared_only) {
  flowcheck_bind_t *entry = pass_arena_alloc(env->ctx->arena, sizeof(*entry));
  if (!entry) {
    env->oom = 1;
    return NULL;
  }
  entry->text = text;
  entry->len = len;
  entry->is_type = is_type;
  entry->assigned = assigned;
  entry->ever = assigned; /* M3-1：ever 初始化=注册时序态，后续置位点同步单调 */
  entry->defined = assigned;
  entry->chan = chan;
  entry->kind_tag = kind_tag;
  entry->declared_only = declared_only;
  entry->out_param = 0;
  entry->out_const = 0;
  entry->out_explicit = 0;
  entry->decl = NULL; /* FUNC 条目由注册方（flowcheck_declare_module）回填 */
  vec_push(entries, entry);
  return entry;
}

/* 模块级同通道同名判定（5.14 规则 2/3/4）：既有条目为声明形态
   （declared_only）且当前语句为定义形态且同亚种（kind_tag）= 首
   定义补完（合法，置位 defined，不报）；同通道其余同名命中 →
   "duplicate declaration"（与引擎 declare_value 文案一致）。
   跨通道同名（5.12）共存不报。诊断带名字叶用户源码 loc。
   注意：不置 assigned——TDZ 时序由 Phase 2 源码序 walk 置位。 */
void flowcheck_dup_or_complete(flowcheck_env_t *env,
                               flowcheck_bind_t *hit,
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
void flowcheck_check_decl_name(flowcheck_env_t *env, node_t *name_node) {
  if (!name_node) {
    return;
  }
  const location_t *loc = node_get_location(name_node);
  if (location_is_synthetic(loc)) {
    return;
  }
  const char *text = NULL;
  size_t len = 0;
  if (!flowcheck_name_text(loc, &text, &len) ||
      !flowcheck_text_has_dollar(text, len)) {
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
void flowcheck_reference(flowcheck_env_t *env, node_t *node) {
  const location_t *loc = node_get_location(node);
  if (location_is_synthetic(loc)) {
    return;
  }
  const char *text = NULL;
  size_t len = 0;
  if (!flowcheck_name_text(loc, &text, &len)) {
    return;
  }
  if (flowcheck_text_has_dollar(text, len)) {
    return; /* 编译器协议名（$closure$N 等），非用户可写 */
  }
  if (len == 1 && text[0] == '_') {
    return; /* '_' 丢弃绑定：typecheck 已拒绝读取/声明/复合赋值，干净树中
               仅以纯 '=' 目标形态存活（无绑定、无消费） */
  }
  flowcheck_bind_t *hit = flowcheck_find(env->entries, text, len);
  int from_module = 0;
  if (!hit && env->in_frame) {
    hit = flowcheck_find(env->module, text, len);
    from_module = 1;
  }
  if (!hit && !flowcheck_is_builtin_type(text, len)) {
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
     可读可传（转传/取址），仅解引用读走 flowcheck_out_deref_read 限量通道。 */
  if (hit && !hit->is_type && !from_module && !hit->assigned &&
      !hit->out_param && !env->addr_of_exempt) {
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
void flowcheck_assign_target(flowcheck_env_t *env, node_t *left) {
  if (!flowcheck_is_name_leaf(left)) {
    return;
  }
  const location_t *loc = node_get_location(left);
  if (location_is_synthetic(loc)) {
    return;
  }
  const char *text = NULL;
  size_t len = 0;
  if (!flowcheck_name_text(loc, &text, &len) ||
      flowcheck_text_has_dollar(text, len)) {
    return;
  }
  flowcheck_bind_t *hit = flowcheck_find(env->entries, text, len);
  /* *out 形参重绑定（p = q）不在履行封闭集（5.17.1 规则4）：保持
     未履行态，return 汇合点 must-init 拦截——履行仅 p.* = v 与转传。 */
  if (hit && !hit->out_param) {
    hit->assigned = 1;
    hit->ever = 1; /* M3-1：任一路径赋过即单调置位 */
    /* M2-2 TDZ 整体赋值=构造语义：显式 out var 整体赋值时字段义务
       整体消解——清除其 FIELD 窗口（f(t.a.&) 字段级委托/字段赋值逐
       字段消解，t = expr 整体构造全消解，两级粒度一致）。 */
    if (hit->out_explicit) {
      flowcheck_field_entries_clear(env, hit->text, hit->len);
    }
  }
}

/* 水位标记：与块/for push/pop 配对，pop 截断帧栈（条目归 arena，
   无逐条释放）。 */
void flowcheck_mark_push(flowcheck_env_t *env) {
  size_t *mark = pass_arena_alloc(env->ctx->arena, sizeof(*mark));
  if (!mark) {
    env->oom = 1;
    return;
  }
  *mark = vec_get_size(env->entries);
  vec_push(env->marks, mark);
}

void flowcheck_mark_pop(flowcheck_env_t *env) {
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
int *flowcheck_snapshot(flowcheck_env_t *env, size_t *out_size) {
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
    flags[idx] = ((flowcheck_bind_t *)vec_get(env->entries, idx))->assigned;
  }
  return flags;
}

void flowcheck_restore(flowcheck_env_t *env, int *flags, size_t size) {
  if (!flags) {
    return;
  }
  for (size_t idx = 0; idx < size && idx < vec_get_size(env->entries); idx++) {
    ((flowcheck_bind_t *)vec_get(env->entries, idx))->assigned = flags[idx];
  }
}

void flowcheck_merge(flowcheck_env_t *env, int *then_flags, size_t then_size) {
  if (!then_flags) {
    return;
  }
  for (size_t idx = 0; idx < then_size && idx < vec_get_size(env->entries);
       idx++) {
    flowcheck_bind_t *entry = (flowcheck_bind_t *)vec_get(env->entries, idx);
    entry->assigned = entry->assigned && then_flags[idx];
  }
}

/* fixpoint 表函数匹配（display 优先、结构化键回退）：无体 func 前向
   声明的完备性验证通道——模块级 func 定义名挂 $f$N id 叶（synthetic），
   树上按名匹配失效，display/key 保留了用户名。 */
bool flowcheck_fixpoint_has_func(flowcheck_env_t *env,
                                 const char *text,
                                 size_t len) {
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
   层1 调用点：raii 退化形 var a: T = undefined; T::__init__(a.&, ...)
   的钩子调用第一实参是 TDZ 绑定取址——钩子完成到位构造后再消费。
   E-1（US202612080001）：按名豁免（钩子尾段/$copy$/$assign$ 前缀
   识别）已删，置位由类型驱动承接——callee 签名首参 out *T /
   *out T 时 flowcheck_out_call_guard 在实参 walk 前对目标置位（批D raii
   产物类型化后 __init__/__init_copy__/$copy$ 合成体首参均带 out）。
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
sema_fixpoint_func_t *flowcheck_fixpoint_func_by_id(flowcheck_env_t *env,
                                                    const char *text,
                                                    size_t len) {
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

flowcheck_struct_def_t *
flowcheck_struct_find(flowcheck_env_t *env, const char *text, size_t len) {
  for (size_t idx = 0; idx < vec_get_size(env->struct_defs); idx++) {
    flowcheck_struct_def_t *def =
        (flowcheck_struct_def_t *)vec_get(env->struct_defs, idx);
    if (def->len == len && memcmp(def->text, text, len) == 0) {
      return def;
    }
  }
  return NULL;
}

/* 复合条目文本匹配（base '.' field 全等）。 */
bool flowcheck_text_is_dotted(const flowcheck_bind_t *entry,
                              const char *base,
                              size_t base_len,
                              const char *field,
                              size_t field_len) {
  return entry->len == base_len + 1 + field_len &&
         memcmp(entry->text, base, base_len) == 0 &&
         entry->text[base_len] == '.' &&
         memcmp(entry->text + base_len + 1, field, field_len) == 0;
}

flowcheck_bind_t *flowcheck_hook_field_find(flowcheck_env_t *env,
                                            const char *base,
                                            size_t base_len,
                                            const char *field,
                                            size_t field_len) {
  for (size_t idx = vec_get_size(env->entries); idx > 0; idx--) {
    flowcheck_bind_t *entry =
        (flowcheck_bind_t *)vec_get(env->entries, idx - 1);
    if (entry->kind_tag == CLUX_NODE_FIELD &&
        flowcheck_text_is_dotted(entry, base, base_len, field, field_len)) {
      return entry;
    }
  }
  return NULL;
}

/* 钩子帧字段条目登记：self.<field> 复合名投 pass arena（查询键），
   kind_tag=FIELD 标记供读检查/退出检查识别。 */
void flowcheck_hook_bind_fields(flowcheck_env_t *env,
                                flowcheck_struct_def_t *def,
                                const char *self_text,
                                size_t self_len) {
  for (size_t idx = 0; idx < vec_get_size(def->fields); idx++) {
    flowcheck_field_name_t *field =
        (flowcheck_field_name_t *)vec_get(def->fields, idx);
    size_t len = self_len + 1 + field->len;
    char *owned = pass_arena_alloc(env->ctx->arena, len);
    if (!owned) {
      env->oom = 1;
      return;
    }
    memcpy(owned, self_text, self_len);
    owned[self_len] = '.';
    memcpy(owned + self_len + 1, field->text, field->len);
    flowcheck_bind_name(
        env, env->entries, owned, len, 0, 0, PC_CHAN_VALUE, CLUX_NODE_FIELD, 0);
  }
}

/* binary '.' 节点的字段访问形态拆解：base 名叶 + right 名叶（字段名）。
   5.17 泛化：不再限定钩子帧 self——FIELD 条目（self.<field> 钩子帧 /
   out *T 形参 p.<field> 义务通道）统一经 flowcheck_hook_field_find 精确匹配，
   帧内无 FIELD 条目时天然无操作。命中回传两段文本，返回 1。 */
int flowcheck_field_member_split(node_t *node,
                                 const char **out_base,
                                 size_t *out_base_len,
                                 const char **out_field,
                                 size_t *out_field_len) {
  if (node_get_kind(node) == CLUX_NODE_EXPR_PTR_MEMBER) {
    /* 批 31：PTR_MEMBER 专用节点——base 恒指针接收者，字段访问形态
       拆解与 binary "." 同构（层2 读检查/写置位共用本拆解）。 */
    node_t *base = binary_node_get_left(node);
    node_t *field = binary_node_get_right(node);
    if (!flowcheck_is_name_leaf(base) || !flowcheck_is_name_leaf(field)) {
      return 0;
    }
    const location_t *bloc = node_get_location(base);
    const char *btext = NULL;
    size_t blen = 0;
    if (!flowcheck_name_text(bloc, &btext, &blen)) {
      return 0;
    }
    const location_t *floc = node_get_location(field);
    const char *ftext = NULL;
    size_t flen = 0;
    if (!flowcheck_name_text(floc, &ftext, &flen)) {
      return 0;
    }
    *out_base = btext;
    *out_base_len = blen;
    *out_field = ftext;
    *out_field_len = flen;
    return 1;
  }
  if (node_get_kind(node) != CLUX_NODE_EXPR_BINARY) {
    return 0;
  }
  node_t *symbol = binary_node_get_symbol(node);
  if (!symbol || !location_is(node_get_location(symbol), ".")) {
    return 0;
  }
  node_t *base = binary_node_get_left(node);
  node_t *field = binary_node_get_right(node);
  if (!flowcheck_is_name_leaf(base) || !flowcheck_is_name_leaf(field)) {
    return 0;
  }
  /* 不拒绝合成名叶：合成钩子体（②d classhook_synth_method）与 ②e 平铺
     进用户 __init__ 前部的合成字段赋值同为合法检查目标，且 base/字段
     名均有精确 memcmp 判据，synthetic 标记本身无判据价值。 */
  const location_t *bloc = node_get_location(base);
  const char *btext = NULL;
  size_t blen = 0;
  if (!flowcheck_name_text(bloc, &btext, &blen)) {
    return 0;
  }
  const location_t *floc = node_get_location(field);
  const char *ftext = NULL;
  size_t flen = 0;
  if (!flowcheck_name_text(floc, &ftext, &flen)) {
    return 0;
  }
  *out_base = btext;
  *out_base_len = blen;
  *out_field = ftext;
  *out_field_len = flen;
  return 1;
}

/* 层2 读检查：帧内 <base>.<field> 读取命中未赋 FIELD 条目即报
   （字段名叶 loc 精确指位；5.17.1 规则10 义务通道同款）。
   M2-2 两道前置跳过：`.&` 豁免窗口内成员访问是地址转交非值读取
   （规则5 覆盖② 同款，f(t.a.&) 不误报）；base 根条目未赋时根名读
   已由 flowcheck_reference 报 "use before assignment"，字段级检查
   跳过防双报（*out 形参根不受此限——out_param 位豁免，义务通道
   字段 TDZ 检查维持）。 */
void flowcheck_hook_field_read(flowcheck_env_t *env, node_t *node) {
  if (env->addr_of_exempt) {
    return;
  }
  const char *btext = NULL;
  size_t blen = 0;
  const char *ftext = NULL;
  size_t flen = 0;
  if (!flowcheck_field_member_split(node, &btext, &blen, &ftext, &flen)) {
    return;
  }
  flowcheck_bind_t *root = flowcheck_find(env->entries, btext, blen);
  if (root && !root->is_type && !root->assigned && !root->out_param) {
    return;
  }
  flowcheck_bind_t *hit =
      flowcheck_hook_field_find(env, btext, blen, ftext, flen);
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
void flowcheck_hook_field_mark(flowcheck_env_t *env, node_t *left) {
  const char *btext = NULL;
  size_t blen = 0;
  const char *ftext = NULL;
  size_t flen = 0;
  if (!flowcheck_field_member_split(left, &btext, &blen, &ftext, &flen)) {
    return;
  }
  flowcheck_bind_t *hit =
      flowcheck_hook_field_find(env, btext, blen, ftext, flen);
  if (hit) {
    hit->assigned = 1;
    hit->ever = 1; /* M3-1：任一路径赋过即单调置位 */
  }
}

/* 模块帧同名定义判定（类型前向声明完备性）：Phase 1 全序收集后，
   同名类型条目存在定义（defined=1）即完备。 */
bool flowcheck_module_type_defined(flowcheck_env_t *env,
                                   const char *text,
                                   size_t len) {
  for (size_t idx = 0; idx < vec_get_size(env->module); idx++) {
    flowcheck_bind_t *entry = (flowcheck_bind_t *)vec_get(env->module, idx);
    if (entry->is_type && entry->defined &&
        flowcheck_text_eq(entry, text, len)) {
      return true;
    }
  }
  return false;
}

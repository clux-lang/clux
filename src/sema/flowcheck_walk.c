/* flowcheck 层——walk 家族（T2.5 拆分）：值/类型/语句/函数体/
   模块语句 walk 与模块帧声明收集（Phase 1/2 主循环）。 */
#include "sema/flowcheck_internal.h"

/* M1-4（US202612150001 规则 5 覆盖②）：`.&` 操作数的名字根成员链
   判定——沿 binary "." 下探至名字叶（深度防御 64），非纯链返回 NULL。
   链命中时取址豁免窗口打开：链根名字不算 DFA 读消费（地址转交非
   值读取），undefined 检查照常生效。 */
static node_t *flowcheck_name_chain_root(node_t *node) {
  int depth = 0;
  while (node && node_get_kind(node) == CLUX_NODE_EXPR_BINARY && depth < 64) {
    node_t *symbol = binary_node_get_symbol(node);
    if (!symbol || !location_is(node_get_location(symbol), ".") ||
        !binary_node_get_left(node)) {
      return NULL;
    }
    node = binary_node_get_left(node);
    depth++;
  }
  return node && flowcheck_is_name_leaf(node) ? node : NULL;
}

/* 值位置表达式 walk：名字叶做引用检查；短路 (`&&`/`||`) 右侧与三元
   两臂赋值不提升（快照-求值-恢复，与旧 check 表达式级策略同构）。 */
void flowcheck_walk_value(flowcheck_env_t *env, node_t *node) {
  if (!node) {
    return;
  }
  switch (node_get_kind(node)) {
  case CLUX_NODE_SYMBOL:
  case CLUX_NODE_LITERAL_IDENTIFIER:
    if (flowcheck_is_name_leaf(node)) {
      flowcheck_reference(env, node);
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
      flowcheck_hook_field_mark(env, left);
      flowcheck_out_deref_fulfill(env, left);
    }
    flowcheck_assign_target(env, left);
    flowcheck_walk_value(env, left);
    flowcheck_walk_value(env, assign_node_get_value(node));
    return;
  }
  case CLUX_NODE_EXPR_BINARY: {
    node_t *symbol = binary_node_get_symbol(node);
    if (symbol && (location_is(node_get_location(symbol), "&&") ||
                   location_is(node_get_location(symbol), "||"))) {
      flowcheck_walk_value(env, binary_node_get_left(node));
      size_t rhs_size = 0;
      int *rhs_flags = flowcheck_snapshot(env, &rhs_size);
      flowcheck_walk_value(env, binary_node_get_right(node));
      flowcheck_restore(env, rhs_flags, rhs_size);
      return;
    }
    /* `.`/`::`/`is` 右侧恒为成员名/判别名叶子，不按名字解析（旧
       check_field_value/check_member_value/is 通道语义）；left 正常
       消费。`as` 右侧走类型名（模块表/内建白名单可解析），`.&` 等
       后缀一元 right==NULL 天然无影响。层2：钩子帧 self.<field> 的
       未赋读取在 `.` 分支报错（`::`/`is` 不是字段访问）。 */
    if (symbol && location_is(node_get_location(symbol), ".")) {
      flowcheck_hook_field_read(env, node);
      flowcheck_walk_value(env, binary_node_get_left(node));
      return;
    }
    /* p.* 解引用读（后缀一元 right==NULL）：*out 目标写前禁读；履行
       后视作 *T（规则7 帧内状态机），`.&` 等其余后缀一元天然不进。 */
    if (symbol && location_is(node_get_location(symbol), ".*") &&
        !binary_node_get_right(node)) {
      flowcheck_out_deref_read(env, node);
      flowcheck_walk_value(env, binary_node_get_left(node));
      return;
    }
    /* t.a.& 取址（后缀一元 right==NULL，M1-4 规则 5 覆盖②）：操作数
       是名字根成员链时开豁免窗口——链根名字不报未赋读（地址转交非值
       读取），undefined 检查保留；窗口 walk 完即恢复。 */
    if (symbol && location_is(node_get_location(symbol), ".&") &&
        !binary_node_get_right(node)) {
      int saved_exempt = env->addr_of_exempt;
      if (flowcheck_name_chain_root(binary_node_get_left(node))) {
        env->addr_of_exempt = 1;
      }
      flowcheck_walk_value(env, binary_node_get_left(node));
      env->addr_of_exempt = saved_exempt;
      return;
    }
    if (symbol && location_is(node_get_location(symbol), "::")) {
      /* T1.8（US202612160001）：'::' 两侧均非本模块引用检查面——左侧
         import alias 仅作链内模块名（不再登记值绑定，delta-spec §5.21
         规则 6），右侧导出名合法性归 typecheck 门禁（exports 检查），
         整链跳过。 */
      return;
    }
    if (symbol && location_is(node_get_location(symbol), "is")) {
      flowcheck_walk_value(env, binary_node_get_left(node));
      return;
    }
    flowcheck_walk_value(env, binary_node_get_left(node));
    flowcheck_walk_value(env, binary_node_get_right(node));
    return;
  }
  case CLUX_NODE_EXPR_PTR_MEMBER: {
    /* 批 31：PTR_MEMBER 专用节点——base 恒指针接收者，字段访问读取
       与 binary "." 同构（层2 未赋读取检查）；成员名右侧叶不按名字
       解析。 */
    flowcheck_hook_field_read(env, node);
    flowcheck_walk_value(env, binary_node_get_left(node));
    return;
  }
  case CLUX_NODE_EXPR_TERNARY: {
    flowcheck_walk_value(env, ternary_node_get_condition(node));
    size_t then_size = 0;
    int *then_flags = flowcheck_snapshot(env, &then_size);
    flowcheck_walk_value(env, ternary_node_get_then(node));
    flowcheck_restore(env, then_flags, then_size);
    size_t else_size = 0;
    int *else_flags = flowcheck_snapshot(env, &else_size);
    flowcheck_walk_value(env, ternary_node_get_else(node));
    flowcheck_restore(env, else_flags, else_size);
    return;
  }
  case CLUX_NODE_EXPR_CALL: {
    flowcheck_walk_value(env, call_node_get_callee(node));
    /* E-1（US202612080001）：层1 调用点豁免已删——退化形首实参
       x.& 的目标置位由 C-3 类型驱动通道（flowcheck_out_call_guard 按
       callee 签名 *out T）在实参 walk 前承接。 */
    flowcheck_out_call_guard(env, node);
    size_t count = call_node_get_arg_count(node);
    for (size_t idx = 0; idx < count; idx++) {
      flowcheck_walk_value(env, call_node_get_arg(node, idx));
    }
    return;
  }
  case CLUX_NODE_EXPR_SUBSCRIPT: {
    flowcheck_walk_value(env, subscript_node_get_base(node));
    size_t count = subscript_node_get_arg_count(node);
    for (size_t idx = 0; idx < count; idx++) {
      flowcheck_walk_value(env, subscript_node_get_arg(node, idx));
    }
    return;
  }
  case CLUX_NODE_EXPR_SLICE:
    flowcheck_walk_value(env, slice_node_get_base(node));
    flowcheck_walk_value(env, slice_node_get_lo(node));
    flowcheck_walk_value(env, slice_node_get_hi(node));
    return;
  case CLUX_NODE_EXPR_GROUP:
    flowcheck_walk_value(env, group_node_get_expr(node));
    return;
  case CLUX_NODE_EXPR_REST:
    flowcheck_walk_value(env, rest_node_get_expr(node));
    return;
  case CLUX_NODE_EXPR_TUPLE: {
    size_t count = tuple_node_get_elem_count(node);
    for (size_t idx = 0; idx < count; idx++) {
      flowcheck_walk_value(env, tuple_node_get_elem(node, idx));
    }
    return;
  }
  case CLUX_NODE_EXPR_CONSTRUCT: {
    flowcheck_walk_type(env, construct_node_get_type(node));
    size_t count = construct_node_get_elem_count(node);
    for (size_t idx = 0; idx < count; idx++) {
      node_t *elem = construct_node_get_elem(node, idx);
      /* CONSTRUCT_FIELD NAME 是字段名（非引用），只走 VALUE。 */
      if (elem && node_get_kind(elem) == CLUX_NODE_EXPR_CONSTRUCT_FIELD) {
        flowcheck_walk_value(env, construct_field_node_get_value(elem));
      } else {
        flowcheck_walk_value(env, elem);
      }
    }
    return;
  }
  case CLUX_NODE_EXPR_BUILTIN: {
    /* NAME 是内建指令名（#typeof 等），非引用。#out 已删除
       （US202612150001 R3）——残余 '#out' 只按普通实参 walk。 */
    size_t count = builtin_node_get_arg_count(node);
    for (size_t idx = 0; idx < count; idx++) {
      flowcheck_walk_value(env, builtin_node_get_arg(node, idx));
    }
    return;
  }
  case CLUX_NODE_EXPR_FUNC_DECL:
    /* 防御：closure 后函数体值位置不应再有匿名函数（退化已搬模块级）；
       剩余形态按匿名函数帧处理。 */
    flowcheck_walk_func_decl(env, node);
    return;
  default:
    return; /* 声明表达式等异常形态：检查期不进（语义期已报） */
  }
}

/* 形参列表类型槽 walk（VALUE 走值通道、跳过 NAME）。 */
void flowcheck_walk_params(flowcheck_env_t *env, node_t *params) {
  if (!params || node_get_kind(params) != CLUX_NODE_FUNC_PARAMS) {
    return;
  }
  size_t count = func_params_node_get_param_count(params);
  for (size_t idx = 0; idx < count; idx++) {
    node_t *param = func_params_node_get_param(params, idx);
    if (!param || node_get_kind(param) != CLUX_NODE_FUNC_PARAM) {
      continue;
    }
    flowcheck_walk_type(env, func_param_node_get_type(param));
    flowcheck_walk_value(env, func_param_node_get_default(param));
  }
}

/* 捕获表类型槽 walk（FUNC_PARAMS 容错形态与旧通道一致展开）。 */
void flowcheck_walk_capture_types(flowcheck_env_t *env, node_t *captures) {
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
      flowcheck_walk_type(env, func_capture_node_get_type(child));
    } else if (node_get_kind(child) == CLUX_NODE_FUNC_PARAMS) {
      flowcheck_walk_params(env, child);
    }
  }
}

/* 捕获名注册（帧内可见）+ 消费点检查（捕获即拷贝——按定义点外层
   条目引用检查，复用 flowcheck_reference 的 undeclared/DFA 一体通道）。 */
void flowcheck_register_captures(flowcheck_env_t *env, node_t *captures) {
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
      flowcheck_check_decl_name(env, name_node);
      flowcheck_reference(env, name_node); /* 换帧前按外层表消费点检查 */
      const location_t *loc = node_get_location(name_node);
      const char *text = NULL;
      size_t len = 0;
      if (name_node && flowcheck_name_text(loc, &text, &len) &&
          !env->in_frame) {
        flowcheck_bind_name(env,
                            env->entries,
                            text,
                            len,
                            0,
                            1,
                            PC_CHAN_VALUE,
                            CLUX_NODE_FUNC_CAPTURE,
                            0);
      } else if (name_node && flowcheck_name_text(loc, &text, &len)) {
        flowcheck_bind_name(env,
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
        flowcheck_check_decl_name(env, name_node);
        const location_t *loc = node_get_location(name_node);
        const char *text = NULL;
        size_t len = 0;
        if (name_node && flowcheck_name_text(loc, &text, &len)) {
          flowcheck_bind_name(env,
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
void flowcheck_walk_type(flowcheck_env_t *env, node_t *node) {
  if (!node) {
    return;
  }
  switch (node_get_kind(node)) {
  case CLUX_NODE_SYMBOL:
  case CLUX_NODE_LITERAL_IDENTIFIER:
    if (flowcheck_is_name_leaf(node)) {
      flowcheck_reference(env, node);
    }
    return;
  case CLUX_NODE_EXPR_BINARY:
    /* 复合类型（*T/[]T/const T 等）与限定名：SYMBOL 槽跳过（运算符
       也是 SYMBOL 叶）；'::' 两侧均非本模块引用检查面——左侧 import
       alias 仅作链内模块名（T1.8 不再登记值绑定），右侧导出名合法性
       归 typecheck 门禁（exports 检查），整链跳过（镜像值位置
       flowcheck_walk_value 的 "::" 整跳）。 */
    if (binary_node_get_symbol(node) &&
        location_is(node_get_location(binary_node_get_symbol(node)), "::")) {
      return;
    }
    flowcheck_walk_type(env, binary_node_get_left(node));
    flowcheck_walk_type(env, binary_node_get_right(node));
    return;
  case CLUX_NODE_EXPR_SUBSCRIPT:
    /* 泛型实例化 T[N]/数组 [N]T 形态。 */
    flowcheck_walk_type(env, subscript_node_get_base(node));
    {
      size_t count = subscript_node_get_arg_count(node);
      for (size_t idx = 0; idx < count; idx++) {
        flowcheck_walk_type(env, subscript_node_get_arg(node, idx));
      }
    }
    return;
  case CLUX_NODE_EXPR_TUPLE: {
    size_t count = tuple_node_get_elem_count(node);
    for (size_t idx = 0; idx < count; idx++) {
      flowcheck_walk_type(env, tuple_node_get_elem(node, idx));
    }
    return;
  }
  case CLUX_NODE_EXPR_GROUP:
    flowcheck_walk_type(env, group_node_get_expr(node));
    return;
  case CLUX_NODE_EXPR_FUNC_TYPE:
    flowcheck_walk_capture_types(env, func_type_node_get_captures(node));
    flowcheck_walk_params(env, func_type_node_get_params(node));
    flowcheck_walk_type(env, func_type_node_get_return(node));
    return;
  default:
    return;
  }
}

/* M2-2 显式 out var 帧退出终态校验（规则7，函数帧/测试帧共用）：
   宿主整体已赋（整体构造）→ 跳过；标量（无 FIELD 窗口）未赋 → 报；
   struct 窗口全消解 → 干净；有未消解字段 → 报一条（整体场景1 文案，
   不逐字段报）。宿主名是标识符不含 '.'，前缀精确匹配不跨宿主误命中。 */
static void flowcheck_explicit_out_check(flowcheck_env_t *env,
                                         const location_t *loc) {
  for (size_t idx = 0; idx < vec_get_size(env->explicit_hosts); idx++) {
    flowcheck_bind_t *entry =
        (flowcheck_bind_t *)vec_get(env->explicit_hosts, idx);
    if (!entry->out_explicit || entry->assigned) {
      continue;
    }
    int window = 0;
    int unresolved = 0;
    for (size_t fidx = 0; fidx < vec_get_size(env->explicit_hosts); fidx++) {
      flowcheck_bind_t *fentry =
          (flowcheck_bind_t *)vec_get(env->explicit_hosts, fidx);
      if (fentry->kind_tag != CLUX_NODE_FIELD ||
          fentry->len <= entry->len + 1 ||
          memcmp(fentry->text, entry->text, entry->len) != 0 ||
          fentry->text[entry->len] != '.') {
        continue;
      }
      window = 1;
      if (!fentry->assigned) {
        unresolved = 1;
        break;
      }
    }
    if (!window || unresolved) {
      clux_context_diag(env->ctx->engine,
                        CLUX_DIAG_ERROR,
                        loc,
                        "out target '%.*s' must be initialized "
                        "before return (assign %.*s.* or pass to "
                        "another *out parameter)",
                        (int)entry->len,
                        entry->text,
                        (int)entry->len,
                        entry->text);
      env->failed = 1;
    }
  }
}

/* 函数体帧（STMT_FUNC 定义 / 匿名 EXPR_FUNC_DECL 防御共用）：
   换空白帧（嵌套帧不查外层自由名的 DFA，首版保守）→ 捕获（消费点
   检查 + 帧内登记）→ 形参（先全部登记再查默认值）→ 签名类型槽 →
   逐语句。泛型定义体整跳（模板；实例体已由 语义期 物化单独进树，
   与旧 check_func_decl 同构）。 */
void flowcheck_walk_func_decl(flowcheck_env_t *env, node_t *decl) {
  if (!decl || node_get_kind(decl) != CLUX_NODE_EXPR_FUNC_DECL ||
      func_decl_node_get_generics(decl)) {
    return;
  }
  vec_t *saved_entries = env->entries;
  vec_t *saved_explicit_hosts = env->explicit_hosts;
  int saved_in_frame = env->in_frame;
  int saved_loop_depth = env->loop_depth;
  env->entries = create_vec(env->facade);
  vec_t *out_hosts = create_vec(env->facade);
  env->explicit_hosts = create_vec(env->facade);
  if (!env->entries || !out_hosts || !env->explicit_hosts) {
    env->oom = 1;
    env->entries = saved_entries;
    env->explicit_hosts = saved_explicit_hosts;
    return;
  }
  env->in_frame = saved_in_frame; /* 捕获消费点按定义点外层表检查 */
  flowcheck_register_captures(env, func_decl_node_get_captures(decl));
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
  flowcheck_struct_def_t *hook_def = flowcheck_hook_frame_info(
      env, decl, &hook_self, &hook_self_len, &hook_method);
  for (size_t idx = 0; idx < count; idx++) {
    node_t *param = func_params_node_get_param(params, idx);
    if (!param) {
      continue;
    }
    node_t *name_node = func_param_node_get_name(param);
    flowcheck_check_decl_name(env, name_node);
    const location_t *loc = node_get_location(name_node);
    const char *text = NULL;
    size_t len = 0;
    if (!name_node || !flowcheck_name_text(loc, &text, &len)) {
      continue;
    }
    node_t *ptype = func_param_node_get_type(param);
    /* *out T 整体通道（5.17.1 规则1/4）：assigned=0 入帧（out_pending），
       履行经 flowcheck_out_deref_fulfill 置位（转传置位批C-3 承担），all-paths
       汇合由既有确定性赋值框架免费获得。out_param 位豁免名字叶读。
       US202612150001 M1-2 勘误：构造钩子 self（*out T）不进整体通道——
       履行形态是帧体内逐字段 self.<field> 赋值，走下方钩子帧 FIELD 登记
       （字段级 TDZ 终态校验），整体 must-init 会把全部合成钩子误报成
       "must be initialized"。语义融合归 M2。 */
    int is_hook_self =
        hook_def && len == hook_self_len && memcmp(text, hook_self, len) == 0;
    int is_out_ptr = flowcheck_param_type_is_out_ptr(ptype);
    int out_whole = is_out_ptr && !is_hook_self;
    flowcheck_bind_t *pentry = flowcheck_bind_name(env,
                                                   env->entries,
                                                   text,
                                                   len,
                                                   0,
                                                   out_whole ? 0 : 1,
                                                   PC_CHAN_VALUE,
                                                   CLUX_NODE_FUNC_PARAM,
                                                   0);
    if (pentry && out_whole) {
      pentry->out_param = 1;
      /* *out const T（规则3）：const 锁定标记入帧，二次履行由
         flowcheck_out_deref_fulfill 时序门拒绝（场景4 文案）。 */
      if (flowcheck_param_type_is_out_const_ptr(ptype)) {
        pentry->out_const = 1;
      }
      flowcheck_out_host_push(env, out_hosts, pentry, loc, NULL, 0, NULL, 0);
    }
    /* out *T 义务通道（规则10）：指向字段级 TDZ 对象——struct/class
       字段表命中即登记 p.<field> FIELD 条目（与钩子帧同款字段级
       TDZ）；字段表未命中（内建类型点目标等）无字段约束。 */
    const char *base_text = NULL;
    size_t base_len = 0;
    if (pentry && !is_out_ptr &&
        !(hook_def && len == hook_self_len &&
          memcmp(text, hook_self, len) == 0) &&
        flowcheck_param_type_is_ptr_out(ptype, &base_text, &base_len)) {
      flowcheck_struct_def_t *odef =
          flowcheck_struct_find(env, base_text, base_len);
      if (odef) {
        flowcheck_hook_bind_fields(env, odef, text, len);
        flowcheck_out_host_push(
            env, out_hosts, NULL, loc, text, len, text, len);
      }
    }
  }
  flowcheck_walk_params(env, params);
  /* 层2：__init__/__init_copy__（指针 self）帧登记 self.<field>
   * 复合条目进帧表（帧内 DFA 机制按 vec 下标运作，字段条目自动
   * 获得路径敏感）。5.17 泛化：宿主表统一记录钩子帧/out 通道帧，
   * 层3 终态检查按宿主前缀扫描 FIELD 条目（binary '.' 读/写检查
   * 已无条件激活——FIELD 条目精确匹配即限界）。检测已提升至形参
   * 循环之前（批D：防 out *T self 双登记），此处仅登记。 */
  if (hook_def && !env->oom) {
    flowcheck_hook_bind_fields(env, hook_def, hook_self, hook_self_len);
    flowcheck_out_host_push(env,
                            out_hosts,
                            NULL,
                            NULL,
                            hook_self,
                            hook_self_len,
                            hook_method,
                            strlen(hook_method));
  }
  flowcheck_walk_type(env, func_decl_node_get_return(decl));
  flowcheck_walk_stmt(env, func_decl_node_get_body(decl));
  /* 帧退出终态校验（全控制流合流后态；提前 return 路径不覆盖，与
     既有 var DFA 同粒度）：must-init 宿主（规则4/5——*out 形参全路径
     未履行即报）与字段 TDZ 宿主（规则10——FIELD 条目未全消除即报）。 */
  if (!env->oom) {
    for (size_t hidx = 0; hidx < vec_get_size(out_hosts); hidx++) {
      flowcheck_out_host_t *host =
          (flowcheck_out_host_t *)vec_get(out_hosts, hidx);
      if (host->entry) {
        if (!host->entry->assigned) {
          clux_context_diag(env->ctx->engine,
                            CLUX_DIAG_ERROR,
                            host->loc,
                            "out target '%.*s' must be initialized "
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
        flowcheck_bind_t *entry =
            (flowcheck_bind_t *)vec_get(env->entries, idx);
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
    /* M2-2 显式 out var 终态校验（规则7）：宿主表统一走
       flowcheck_explicit_out_check（标量整体判定 / struct 字段窗口
       两级粒度）；隐式 TDZ var 无 out_explicit 位，离场免检维持。 */
    flowcheck_explicit_out_check(
        env, node_get_location(func_decl_node_get_body(decl)));
  }
  env->entries = saved_entries;
  env->explicit_hosts = saved_explicit_hosts;
  env->in_frame = saved_in_frame;
  env->loop_depth = saved_loop_depth;
}

/* 语句 walk（函数帧内）：DFA 语句级策略与旧 check_stmt 同构——
   if 两臂快照合流（两臂都赋才算赋）、while/for 快照恢复（体内赋值
   不提升）、do-while 不恢复（至少执行一次）、switch 逐分支无快照。 */
void flowcheck_walk_stmt(flowcheck_env_t *env, node_t *stmt) {
  if (!stmt) {
    return;
  }
  switch (node_get_kind(stmt)) {
  case CLUX_NODE_STMT_BLOCK: {
    flowcheck_mark_push(env);
    size_t count = stmt_block_node_get_stmt_count(stmt);
    for (size_t idx = 0; idx < count; idx++) {
      flowcheck_walk_stmt(env, stmt_block_node_get_stmt(stmt, idx));
    }
    flowcheck_mark_pop(env);
    return;
  }
  case CLUX_NODE_STMT_VAR: {
    node_t *name_node = stmt_var_node_get_name(stmt);
    flowcheck_check_decl_name(env, name_node);
    flowcheck_walk_type(env, stmt_var_node_get_type(stmt));
    node_t *value_node = stmt_var_node_get_value(stmt);
    flowcheck_walk_value(env, value_node);
    const location_t *loc = node_get_location(name_node);
    const char *text = NULL;
    size_t len = 0;
    int assigned =
        value_node && node_get_kind(value_node) != CLUX_NODE_LITERAL_UNDEFINED;
    if (name_node && flowcheck_name_text(loc, &text, &len)) {
      flowcheck_bind_t *entry = flowcheck_bind_name(env,
                                                    env->entries,
                                                    text,
                                                    len,
                                                    0,
                                                    assigned,
                                                    PC_CHAN_VALUE,
                                                    CLUX_NODE_STMT_VAR,
                                                    0);
      /* M2-2 显式 out var（规则7）：值位 `out T` 标注 + undefined 起底
         → 帧 must-init 宿主（与隐式 TDZ 分野——隐式离场免检）；帧退出
         终态校验按 assigned 全路径合流判定。条目压宿主表（entries 会被
         块水位截断，arena 条目指针存活）。 */
      if (entry && !assigned && env->in_frame &&
          flowcheck_type_prefix_is(stmt_var_node_get_type(stmt), "out")) {
        entry->out_explicit = 1;
        vec_push(env->explicit_hosts, entry);
        /* M2-2 字段粒度窗口：基类型为 struct 时登记 t.<field> FIELD
           条目（复用钩子帧字段机制），一并压宿主表——帧退出终态校验按
           窗口判定（f(t.a.&) 字段级委托/t.a = v 字段赋值逐字段消解，
           全消解即义务履行；t = expr 整体赋值清窗口，两级粒度一致）。
           out *T / out const T 值位形态 right 非名叶 → 无字段登记，
           按标量处理。 */
        node_t *base = binary_node_get_right(stmt_var_node_get_type(stmt));
        const char *base_text = NULL;
        size_t base_len = 0;
        if (base && flowcheck_is_name_leaf(base) &&
            flowcheck_name_text(
                node_get_location(base), &base_text, &base_len)) {
          flowcheck_struct_def_t *odef =
              flowcheck_struct_find(env, base_text, base_len);
          if (odef && !env->oom) {
            size_t base_size = vec_get_size(env->entries);
            flowcheck_hook_bind_fields(env, odef, text, len);
            for (size_t fidx = base_size; fidx < vec_get_size(env->entries);
                 fidx++) {
              vec_push(env->explicit_hosts, vec_get(env->entries, fidx));
            }
          }
        }
      }
    }
    return;
  }
  case CLUX_NODE_STMT_IF: {
    flowcheck_walk_value(env, stmt_if_node_get_condition(stmt));
    size_t base_size = 0;
    int *base_flags = flowcheck_snapshot(env, &base_size);
    flowcheck_walk_stmt(env, stmt_if_node_get_then(stmt));
    size_t then_size = 0;
    int *then_flags = flowcheck_snapshot(env, &then_size);
    flowcheck_restore(env, base_flags, base_size);
    flowcheck_walk_stmt(env, stmt_if_node_get_else(stmt));
    flowcheck_merge(env, then_flags, then_size);
    return;
  }
  case CLUX_NODE_STMT_WHILE: {
    size_t snap_size = 0;
    int *snap_flags = flowcheck_snapshot(env, &snap_size);
    flowcheck_walk_value(env, stmt_while_node_get_condition(stmt));
    env->loop_depth++;
    flowcheck_walk_stmt(env, stmt_while_node_get_body(stmt));
    env->loop_depth--;
    flowcheck_restore(env, snap_flags, snap_size);
    return;
  }
  case CLUX_NODE_STMT_DO_WHILE:
    env->loop_depth++;
    flowcheck_walk_stmt(env, stmt_do_while_node_get_body(stmt));
    env->loop_depth--;
    flowcheck_walk_value(env, stmt_do_while_node_get_condition(stmt));
    return;
  case CLUX_NODE_STMT_FOR: {
    flowcheck_mark_push(env);
    node_t *init = stmt_for_node_get_init(stmt);
    if (init) {
      if (node_get_kind(init) == CLUX_NODE_STMT_VAR) {
        flowcheck_walk_stmt(env, init);
      } else {
        flowcheck_walk_value(env, init);
      }
    }
    size_t snap_size = 0;
    int *snap_flags = flowcheck_snapshot(env, &snap_size);
    flowcheck_walk_value(env, stmt_for_node_get_condition(stmt));
    flowcheck_walk_value(env, stmt_for_node_get_update(stmt));
    env->loop_depth++;
    flowcheck_walk_stmt(env, stmt_for_node_get_body(stmt));
    env->loop_depth--;
    flowcheck_restore(env, snap_flags, snap_size);
    flowcheck_mark_pop(env);
    return;
  }
  case CLUX_NODE_STMT_SWITCH: {
    flowcheck_walk_value(env, stmt_switch_node_get_value(stmt));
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
        flowcheck_walk_value(env,
                             switch_patterns_node_get_pattern(patterns, pidx));
      }
      flowcheck_walk_stmt(env, switch_branch_node_get_body(branch));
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
    flowcheck_walk_value(env, stmt_return_node_get_value(stmt));
    return;
  case CLUX_NODE_STMT_EXPR:
    flowcheck_walk_value(env, stmt_expr_node_get_expr(stmt));
    return;
  case CLUX_NODE_STMT_ASSERT:
    flowcheck_walk_value(env, stmt_assert_node_get_condition(stmt));
    return;
  case CLUX_NODE_STMT_STATIC_ASSERT:
    flowcheck_walk_value(env, stmt_static_assert_node_get_condition(stmt));
    return;
  case CLUX_NODE_STMT_EMPTY:
    return;
  case CLUX_NODE_STMT_TYPE: {
    node_t *name_node = stmt_type_node_get_name(stmt);
    flowcheck_check_decl_name(env, name_node);
    const location_t *loc = node_get_location(name_node);
    const char *text = NULL;
    size_t len = 0;
    if (name_node && flowcheck_name_text(loc, &text, &len)) {
      flowcheck_bind_name(env,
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
      flowcheck_walk_type(env, stmt_type_node_get_value(stmt));
    }
    return;
  }
  case CLUX_NODE_STMT_FUNC: {
    /* 防御：lift 后函数体内不应再有嵌套函数（已提升模块级）。剩余
       形态按定义点登记 + 帧检查（源码序，与语义期定型一致）。 */
    node_t *decl = stmt_func_node_get_func_decl(stmt);
    node_t *name_node = decl ? func_decl_node_get_name(decl) : NULL;
    flowcheck_check_decl_name(env, name_node);
    const location_t *loc = node_get_location(name_node);
    const char *text = NULL;
    size_t len = 0;
    if (name_node && flowcheck_name_text(loc, &text, &len)) {
      flowcheck_bind_name(env,
                          env->entries,
                          text,
                          len,
                          0,
                          1,
                          PC_CHAN_FUNC,
                          CLUX_NODE_STMT_FUNC,
                          0);
    }
    flowcheck_walk_func_decl(env, decl);
    return;
  }
  case CLUX_NODE_STMT_DEFER:
    /* 防御：desugar 后 defer 已脱糖（func 对象 + scope 栈展开），树上
       不应再有。剩余形态按帧隔离块处理（体内登记不外泄）。 */
    flowcheck_mark_push(env);
    flowcheck_register_captures(env, stmt_defer_node_get_captures(stmt));
    flowcheck_walk_stmt(env, stmt_defer_node_get_body(stmt));
    flowcheck_mark_pop(env);
    return;
  case CLUX_NODE_STMT_COMPTIME_IF:
    /* 防御：语义期 已剪枝，树上不应再有。按 if 同构处理。 */
    flowcheck_walk_value(env, stmt_if_node_get_condition(stmt));
    flowcheck_walk_stmt(env, stmt_if_node_get_then(stmt));
    flowcheck_walk_stmt(env, stmt_if_node_get_else(stmt));
    return;
  case CLUX_NODE_STMT_FOREACH:
  case CLUX_NODE_STMT_COMPTIME_FOREACH: {
    /* 防御：desugar 已脱糖为索引 for，树上不应再有。var 形态迭代变量
       按轮作用域登记；裸名形态给既有绑定置位。 */
    flowcheck_mark_push(env);
    flowcheck_walk_value(env, stmt_foreach_node_get_iterable(stmt));
    node_t *name_node = stmt_foreach_node_get_name(stmt);
    flowcheck_check_decl_name(env, name_node);
    const location_t *loc = node_get_location(name_node);
    const char *text = NULL;
    size_t len = 0;
    if (name_node && flowcheck_name_text(loc, &text, &len)) {
      if (stmt_foreach_node_get_keyword(stmt)) {
        flowcheck_bind_name(env,
                            env->entries,
                            text,
                            len,
                            0,
                            1,
                            PC_CHAN_VALUE,
                            CLUX_NODE_STMT_FOREACH,
                            0);
      } else {
        flowcheck_bind_t *hit = flowcheck_find(env->entries, text, len);
        if (hit) {
          hit->assigned = 1;
        }
      }
    }
    flowcheck_walk_type(env, stmt_foreach_node_get_type(stmt));
    env->loop_depth++;
    flowcheck_walk_stmt(env, stmt_foreach_node_get_body(stmt));
    env->loop_depth--;
    flowcheck_mark_pop(env);
    return;
  }
  default:
    return; /* 其余语句形态（import 等）不进函数帧 */
  }
}

/* Phase 2：模块级语句 walk（源码序）。DFA 在模块域同样活跃（模块级
   var TDZ：声明后补定义前的引用点报错，5.14 规则 2 验收面）。 */
void flowcheck_walk_module_stmt(flowcheck_env_t *env, node_t *stmt) {
  if (!stmt) {
    return;
  }
  switch (node_get_kind(stmt)) {
  case CLUX_NODE_STMT_VAR: {
    node_t *name_node = stmt_var_node_get_name(stmt);
    flowcheck_check_decl_name(env, name_node);
    flowcheck_walk_type(env, stmt_var_node_get_type(stmt));
    node_t *value_node = stmt_var_node_get_value(stmt);
    flowcheck_walk_value(env, value_node);
    /* 声明/定义分离：本语句是定义（有初值且非 undefined）时置位
       既有同名条目（Phase 1 首个同名登记；TDZ 时序靠源码序置位）。 */
    if (value_node &&
        node_get_kind(value_node) != CLUX_NODE_LITERAL_UNDEFINED) {
      const location_t *loc = node_get_location(name_node);
      const char *text = NULL;
      size_t len = 0;
      if (name_node && flowcheck_name_text(loc, &text, &len)) {
        flowcheck_bind_t *hit = flowcheck_find(env->module, text, len);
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
    flowcheck_check_decl_name(env, name_node);
    if (decl && !func_decl_node_get_generics(decl) &&
        !func_decl_node_get_body(decl)) {
      /* 无体 = 前向声明：完备性走 fixpoint 表（定义名挂 $f$N id 叶，
         树上按名匹配失效；display 优先、key 回退）。 */
      const location_t *loc = node_get_location(name_node);
      const char *text = NULL;
      size_t len = 0;
      if (name_node && !location_is_synthetic(loc) &&
          flowcheck_name_text(loc, &text, &len) &&
          !flowcheck_fixpoint_has_func(env, text, len)) {
        clux_context_diag(env->ctx->engine,
                          CLUX_DIAG_ERROR,
                          loc,
                          "func '%.*s' is declared but has no definition",
                          (int)len,
                          text);
        env->failed = 1;
      }
    }
    flowcheck_walk_func_decl(env, decl);
    return;
  }
  case CLUX_NODE_STMT_TYPE: {
    node_t *name_node = stmt_type_node_get_name(stmt);
    flowcheck_check_decl_name(env, name_node);
    if (!stmt_type_node_get_value(stmt)) {
      /* 无体 = 类型前向声明（5.14 规则 4）：同名定义须存在于模块帧
       （类型定义树上 id==原名零改写，按名匹配成立）。 */
      const location_t *loc = node_get_location(name_node);
      const char *text = NULL;
      size_t len = 0;
      if (name_node && !location_is_synthetic(loc) &&
          flowcheck_name_text(loc, &text, &len) &&
          !flowcheck_module_type_defined(env, text, len)) {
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
      flowcheck_walk_type(env, stmt_type_node_get_value(stmt));
    }
    return;
  }
  case CLUX_NODE_STMT_ENUM: {
    node_t *decl = stmt_enum_node_get_enum_decl(stmt);
    flowcheck_check_decl_name(env, decl ? enum_decl_node_get_name(decl) : NULL);
    if (!decl) {
      return;
    }
    flowcheck_walk_type(env, enum_decl_node_get_underlying(decl));
    node_t *variants = enum_decl_node_get_body(decl);
    size_t count =
        variants ? enum_variants_node_get_variant_count(variants) : 0;
    for (size_t idx = 0; idx < count; idx++) {
      node_t *variant = enum_variants_node_get_variant(variants, idx);
      if (variant) {
        flowcheck_walk_value(env, enum_variant_node_get_value(variant));
      }
    }
    return;
  }
  case CLUX_NODE_STMT_UNION: {
    node_t *decl = stmt_union_node_get_union_decl(stmt);
    flowcheck_check_decl_name(env, decl ? union_node_get_name(decl) : NULL);
    if (decl) {
      flowcheck_walk_type(env, union_node_get_body(decl));
    }
    return;
  }
  case CLUX_NODE_STMT_STRUCT: {
    node_t *decl = stmt_struct_node_get_struct_decl(stmt);
    flowcheck_check_decl_name(env,
                              decl ? struct_decl_node_get_name(decl) : NULL);
    if (!decl || struct_decl_node_get_generics(decl)) {
      return;
    }
    node_t *implements = struct_decl_node_get_implements(decl);
    size_t icount = implements ? implements_node_get_type_count(implements) : 0;
    for (size_t idx = 0; idx < icount; idx++) {
      flowcheck_walk_type(env, implements_node_get_type(implements, idx));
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
        flowcheck_walk_type(env, field_node_get_type(member));
        break;
      case CLUX_NODE_STMT_VAR:
        flowcheck_walk_type(env, stmt_var_node_get_type(member));
        break;
      case CLUX_NODE_STRUCT_EMBED:
        flowcheck_walk_type(env, struct_embed_node_get_type(member));
        break;
      default:
        break; /* STMT_FUNC 方法体已由 method 全局化，防御跳过 */
      }
    }
    return;
  }
  case CLUX_NODE_STMT_CLASS: {
    node_t *decl = stmt_class_node_get_class_decl(stmt);
    flowcheck_check_decl_name(env,
                              decl ? class_decl_node_get_name(decl) : NULL);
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
        flowcheck_walk_type(env, field_node_get_type(member));
        break;
      case CLUX_NODE_STMT_VAR:
        flowcheck_walk_type(env, stmt_var_node_get_type(member));
        break;
      default:
        break; /* 方法/钩子体已由 method 全局化（批 3 起 class 同守此律），
                  到达此处的 STMT_FUNC 仅剩防御意义：其检查走模块级
                  顶层的 dup/name 通道 */
      }
    }
    return;
  }
  case CLUX_NODE_STMT_BITFIELD: {
    node_t *decl = stmt_bitfield_node_get_bitfield_decl(stmt);
    flowcheck_check_decl_name(env,
                              decl ? bitfield_decl_node_get_name(decl) : NULL);
    if (!decl) {
      return;
    }
    flowcheck_walk_type(env, bitfield_decl_node_get_underlying(decl));
    node_t *fields = bitfield_decl_node_get_body(decl);
    size_t count = fields ? bitfield_fields_node_get_field_count(fields) : 0;
    for (size_t idx = 0; idx < count; idx++) {
      node_t *field = bitfield_fields_node_get_field(fields, idx);
      if (field) {
        flowcheck_walk_value(env, bitfield_field_node_get_width(field));
      }
    }
    return;
  }
  case CLUX_NODE_STMT_INTERFACE: {
    node_t *decl = stmt_interface_node_get_interface_decl(stmt);
    flowcheck_check_decl_name(env,
                              decl ? interface_decl_node_get_name(decl) : NULL);
    if (!decl || interface_decl_node_get_generics(decl)) {
      return;
    }
    node_t *members = interface_decl_node_get_body(decl);
    size_t count =
        members ? interface_members_node_get_member_count(members) : 0;
    for (size_t idx = 0; idx < count; idx++) {
      node_t *member = interface_members_node_get_member(members, idx);
      if (member && node_get_kind(member) == CLUX_NODE_EXPR_FUNC_DECL) {
        flowcheck_walk_params(env, func_decl_node_get_params(member));
        flowcheck_walk_type(env, func_decl_node_get_return(member));
      }
    }
    return;
  }
  case CLUX_NODE_STMT_TEST: {
    /* 测试块体按函数帧处理（执行期独立调用单元）。 */
    vec_t *saved_entries = env->entries;
    vec_t *saved_explicit_hosts = env->explicit_hosts;
    int saved_in_frame = env->in_frame;
    int saved_loop_depth = env->loop_depth;
    env->entries = create_vec(env->facade);
    env->explicit_hosts = create_vec(env->facade);
    if (!env->entries || !env->explicit_hosts) {
      env->oom = 1;
      env->entries = saved_entries;
      env->explicit_hosts = saved_explicit_hosts;
      return;
    }
    env->in_frame = 1;
    env->loop_depth = 0;
    flowcheck_walk_stmt(env, stmt_test_node_get_body(stmt));
    /* 帧退出终态校验（与函数帧同款，规则7）：显式 out var 终态判定
       统一走 flowcheck_explicit_out_check。 */
    if (!env->oom) {
      flowcheck_explicit_out_check(env, node_get_location(stmt));
    }
    env->entries = saved_entries;
    env->explicit_hosts = saved_explicit_hosts;
    env->in_frame = saved_in_frame;
    env->loop_depth = saved_loop_depth;
    return;
  }
  default:
    return; /* import/reexport/extern 系在 Phase 1 登记后整跳 */
  }
}

/* Phase 1：模块帧全序收集（名字可见性 + 声明/定义分离终态）。
   首个同名入表；后续同通道同名走 flowcheck_dup_or_complete（5.14 补完/
   判重协议），跨通道同名（5.12）共存不报。assigned 保持首个声明
   形态，TDZ 时序置位由 Phase 2 源码序 walk 应用。 */
void flowcheck_declare_module(flowcheck_env_t *env, node_t *stmt) {
  if (!stmt) {
    return;
  }
  switch (node_get_kind(stmt)) {
  case CLUX_NODE_STMT_VAR: {
    node_t *name_node = stmt_var_node_get_name(stmt);
    const location_t *loc = node_get_location(name_node);
    const char *text = NULL;
    size_t len = 0;
    if (!name_node || !flowcheck_name_text(loc, &text, &len)) {
      return;
    }
    node_t *value_node = stmt_var_node_get_value(stmt);
    int has_def =
        value_node && node_get_kind(value_node) != CLUX_NODE_LITERAL_UNDEFINED;
    flowcheck_bind_t *hit = flowcheck_find(env->module, text, len);
    if (hit) {
      flowcheck_dup_or_complete(
          env, hit, PC_CHAN_VALUE, CLUX_NODE_STMT_VAR, has_def, loc, text, len);
      if (!hit->decl && value_node &&
          node_get_kind(value_node) == CLUX_NODE_EXPR_FUNC_DECL) {
        hit->decl = value_node; /* C-2：退化闭包形参签名可达 */
      }
      return;
    }
    flowcheck_bind_name(env,
                        env->module,
                        text,
                        len,
                        0,
                        has_def ? 1 : 0,
                        PC_CHAN_VALUE,
                        CLUX_NODE_STMT_VAR,
                        has_def ? 0 : 1);
    /* C-2：closure 退化后模块级函数是 `var $f$N = <闭包>` 形态，形参签名
       挂初始化器 EXPR_FUNC_DECL——回填 decl 供调用点 flowcheck_out_call_guard
       读取形参类型（FUNC_DECL 与函数表达式共用 kind）。 */
    flowcheck_bind_t *fresh = flowcheck_find(env->module, text, len);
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
    if (name_node && flowcheck_name_text(loc, &text, &len)) {
      int has_body = decl && func_decl_node_get_body(decl) ? 1 : 0;
      flowcheck_bind_t *hit = flowcheck_find(env->module, text, len);
      if (hit) {
        flowcheck_dup_or_complete(env,
                                  hit,
                                  PC_CHAN_FUNC,
                                  CLUX_NODE_STMT_FUNC,
                                  has_body,
                                  loc,
                                  text,
                                  len);
        if (!hit->decl) {
          hit->decl =
              decl; /* C-2：调用点 flowcheck_out_call_guard 形参类型可达 */
        }
        return;
      }
      /* func 不参与 DFA/never-defined：assigned 恒 1（Phase 3 清扫
         豁免），无体前向声明由 declared_only 记录、Phase 2 fixpoint
         表消费。 */
      flowcheck_bind_t *entry = flowcheck_bind_name(env,
                                                    env->module,
                                                    text,
                                                    len,
                                                    0,
                                                    1,
                                                    PC_CHAN_FUNC,
                                                    CLUX_NODE_STMT_FUNC,
                                                    has_body ? 0 : 1);
      if (entry) {
        entry->decl =
            decl; /* C-2：调用点 flowcheck_out_call_guard 形参类型可达 */
      }
    }
    return;
  }
  case CLUX_NODE_STMT_TYPE: {
    node_t *name_node = stmt_type_node_get_name(stmt);
    const location_t *loc = node_get_location(name_node);
    const char *text = NULL;
    size_t len = 0;
    if (!name_node || !flowcheck_name_text(loc, &text, &len)) {
      return;
    }
    int has_def = stmt_type_node_get_value(stmt) ? 1 : 0;
    flowcheck_bind_t *hit = flowcheck_find(env->module, text, len);
    if (hit) {
      flowcheck_dup_or_complete(
          env, hit, PC_CHAN_TYPE, CLUX_NODE_STMT_TYPE, has_def, loc, text, len);
      return;
    }
    flowcheck_bind_name(env,
                        env->module,
                        text,
                        len,
                        1,
                        1,
                        PC_CHAN_TYPE,
                        CLUX_NODE_STMT_TYPE,
                        has_def ? 0 : 1);
    flowcheck_bind_t *fresh = flowcheck_find(env->module, text, len);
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
    if (name_node && flowcheck_name_text(loc, &text, &len)) {
      int has_def = decl && enum_decl_node_get_body(decl) ? 1 : 0;
      flowcheck_bind_t *hit = flowcheck_find(env->module, text, len);
      if (hit) {
        flowcheck_dup_or_complete(env,
                                  hit,
                                  PC_CHAN_TYPE,
                                  CLUX_NODE_STMT_ENUM,
                                  has_def,
                                  loc,
                                  text,
                                  len);
        return;
      }
      flowcheck_bind_name(env,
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
    if (name_node && flowcheck_name_text(loc, &text, &len)) {
      int has_def = decl && union_node_get_body(decl) ? 1 : 0;
      flowcheck_bind_t *hit = flowcheck_find(env->module, text, len);
      if (hit) {
        flowcheck_dup_or_complete(env,
                                  hit,
                                  PC_CHAN_TYPE,
                                  CLUX_NODE_STMT_UNION,
                                  has_def,
                                  loc,
                                  text,
                                  len);
        return;
      }
      flowcheck_bind_name(env,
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
    if (name_node && flowcheck_name_text(loc, &text, &len)) {
      int has_def = decl && struct_decl_node_get_body(decl) ? 1 : 0;
      flowcheck_bind_t *hit = flowcheck_find(env->module, text, len);
      if (hit) {
        flowcheck_dup_or_complete(env,
                                  hit,
                                  PC_CHAN_TYPE,
                                  CLUX_NODE_STMT_STRUCT,
                                  has_def,
                                  loc,
                                  text,
                                  len);
        return;
      }
      flowcheck_bind_name(env,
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
    if (name_node && flowcheck_name_text(loc, &text, &len)) {
      int has_def = decl && class_decl_node_get_body(decl) ? 1 : 0;
      flowcheck_bind_t *hit = flowcheck_find(env->module, text, len);
      if (hit) {
        flowcheck_dup_or_complete(env,
                                  hit,
                                  PC_CHAN_TYPE,
                                  CLUX_NODE_STMT_CLASS,
                                  has_def,
                                  loc,
                                  text,
                                  len);
        return;
      }
      flowcheck_bind_name(env,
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
    if (name_node && flowcheck_name_text(loc, &text, &len)) {
      int has_def = decl && bitfield_decl_node_get_body(decl) ? 1 : 0;
      flowcheck_bind_t *hit = flowcheck_find(env->module, text, len);
      if (hit) {
        flowcheck_dup_or_complete(env,
                                  hit,
                                  PC_CHAN_TYPE,
                                  CLUX_NODE_STMT_BITFIELD,
                                  has_def,
                                  loc,
                                  text,
                                  len);
        return;
      }
      flowcheck_bind_name(env,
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
    if (name_node && flowcheck_name_text(loc, &text, &len)) {
      int has_def = decl && interface_decl_node_get_body(decl) ? 1 : 0;
      flowcheck_bind_t *hit = flowcheck_find(env->module, text, len);
      if (hit) {
        flowcheck_dup_or_complete(env,
                                  hit,
                                  PC_CHAN_TYPE,
                                  CLUX_NODE_STMT_INTERFACE,
                                  has_def,
                                  loc,
                                  text,
                                  len);
        return;
      }
      flowcheck_bind_name(env,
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
  case CLUX_NODE_STMT_IMPORT:
    /* T1.8 裸名兜底收紧（US202612160001，delta-spec §5.21 规则 6）：
       import alias 仅作 `mod::name` 链的模块名——不再登记值绑定，
       裸名消费（alias 未加 `::` 限定）按 undefined name 拒绝，禁止
       绕过 export 门禁的可见性旁路。 */
    return;
  case CLUX_NODE_STMT_EXTERN_CFUNC:
  case CLUX_NODE_STMT_EXTERN_VAR:
  case CLUX_NODE_STMT_EXTERN_LIB: {
    /* 外部符号：可见性登记（裸名引用兜底）。外部符号不参与判重：
       跨翻译单元聚合以链接期为主，检查期静默共存。 */
    node_t *name_node = NULL;
    if (node_get_kind(stmt) == CLUX_NODE_STMT_EXTERN_CFUNC) {
      name_node = stmt_extern_cfunc_node_get_name(stmt);
    } else if (node_get_kind(stmt) == CLUX_NODE_STMT_EXTERN_VAR) {
      name_node = stmt_extern_var_node_get_name(stmt);
    } else {
      name_node = stmt_extern_lib_node_get_alias(stmt);
    }
    const location_t *loc = node_get_location(name_node);
    const char *text = NULL;
    size_t len = 0;
    if (name_node && flowcheck_name_text(loc, &text, &len) &&
        !flowcheck_find(env->module, text, len)) {
      flowcheck_bind_name(env,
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

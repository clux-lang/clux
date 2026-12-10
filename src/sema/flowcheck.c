/* flowcheck 层——入口/编排（T2.5 拆分）：Phase 0
   struct 字段表收集 + pass_flowcheck 检查期编排（Phase 0-3）。 */
#include "sema/flowcheck_internal.h"

/* Phase 0：非泛型 struct/class 字段名收集（层2 钩子帧字段表）。批 3：
   class 钩子全局化后 fixpoint key 与 struct 同构（"S.m"），钩子帧
   判定对 class 同样成立，字段表须双宿主——class 成员经 CLASS_MEMBER
   包装解包，字段仅 FIELD（属性已由 ②e 平铺为模块级，类体内无
   STMT_VAR）。名字文本借用 loc（树生命周期覆盖本 pass）；零字段/
   无有效字段名的类型不登记；STRUCT_EMBED/嵌入域展开字段不入简单
   字段表（后续批）。 */
void flowcheck_collect_struct_fields(flowcheck_env_t *env, node_t *stmt) {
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
  if (!flowcheck_is_name_leaf(name_node)) {
    return;
  }
  const location_t *nloc = node_get_location(name_node);
  const char *ntext = NULL;
  size_t nlen = 0;
  if (location_is_synthetic(nloc) ||
      !flowcheck_name_text(nloc, &ntext, &nlen) ||
      flowcheck_text_has_dollar(ntext, nlen)) {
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
  flowcheck_struct_def_t *def = pass_arena_alloc(env->ctx->arena, sizeof(*def));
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
    if (!flowcheck_is_name_leaf(fname)) {
      continue;
    }
    const location_t *floc = node_get_location(fname);
    const char *ftext = NULL;
    size_t flen = 0;
    if (location_is_synthetic(floc) ||
        !flowcheck_name_text(floc, &ftext, &flen) ||
        flowcheck_text_has_dollar(ftext, flen)) {
      continue;
    }
    flowcheck_field_name_t *field =
        pass_arena_alloc(env->ctx->arena, sizeof(*field));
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

node_t *pass_flowcheck(pipe_ctx_t *ctx, node_t *tree_in) {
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
                      "flowcheck requires a program node");
    return NULL;
  }
  flowcheck_env_t env;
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
    flowcheck_collect_struct_fields(&env, (node_t *)vec_get(tops, idx));
  }
  /* Phase 1：模块帧全序收集。 */
  for (size_t idx = 0; idx < vec_get_size(tops); idx++) {
    flowcheck_declare_module(&env, (node_t *)vec_get(tops, idx));
  }
  /* comptime 常量补收（T12 修③）：comptime var 定义已由 语义期 摘除，
     模块帧对其名不可见——补登记为值通道已赋条目（assigned=1 即
     defined），防初始化器中 K.& 的名字叶被 undeclared / never-defined
     误报。名字文本借用 const_defs（sema 生命周期覆盖本 pass）；
     普通折叠使用点已折成字面量不残留名字，唯 .& 操作数经豁免留存。 */
  for (size_t idx = 0; idx < vec_get_size(ctx->sema->const_defs); idx++) {
    sema_const_def_t *def =
        (sema_const_def_t *)vec_get(ctx->sema->const_defs, idx);
    if (!def->name ||
        flowcheck_find(env.module, def->name, strlen(def->name))) {
      continue; /* 普通同名 var 已入帧（遮蔽合法）：不重复登记 */
    }
    flowcheck_bind_name(&env,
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
    flowcheck_walk_module_stmt(&env, (node_t *)vec_get(tops, idx));
  }
  /* Phase 3：模块级 never-defined 清扫（仅 var——func 走 fixpoint、
     type 走 Phase 2 声明点检查，均不重复报）。 */
  for (size_t idx = 0; idx < vec_get_size(env.module); idx++) {
    flowcheck_bind_t *entry = (flowcheck_bind_t *)vec_get(env.module, idx);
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

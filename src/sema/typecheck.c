/* typecheck 层——骨架（delta-design 2.7.2 T2.4 拆分）：typecheck
   单遍 shadow 演算入口 typecheck_run（sema_internal.h 契约保持原名）与
   check_stmt/check_expr/check_func_decl 家族、名字定义门、DFA 确定性
   赋值帧表。单遍演算语义不动（用户裁决 2026-12-09：拆文件不拆层）；
   跨文件共享函数经 typecheck_internal.h 声明（static 升格），算法
   语义全述见该头文件所录原 typecheck.c 头注释。 */
#include "sema/typecheck_internal.h"

/* ---- 基础提取 ---- */

/* 名字提取：location 文本拷贝（调用方 allocator_free）。 */
char *check_name_of(allocator_t *allocator, node_t *node) {
  if (!node) {
    return NULL;
  }
  return location_get(node_get_location(node), allocator);
}

/* 名字形态：无孩子叶子且 kind ∈ {SYMBOL, LITERAL_IDENTIFIER}。 */
int check_is_name_form(node_t *node) {
  if (!node) {
    return 0;
  }
  node_kind_t kind = node_get_kind(node);
  if (kind != CLUX_NODE_SYMBOL && kind != CLUX_NODE_LITERAL_IDENTIFIER) {
    return 0;
  }
  return vec_get_size(node_get_children(node)) == 0;
}

/* 丢弃绑定 '_'（保留名）：仅可作纯 '=' 赋值目标——无需声明、可反复
   赋任意类型、不可读取。name-form 叶子按文本判别。 */
int check_is_discard_name(clux_sema_t *sema, node_t *node) {
  if (!check_is_name_form(node)) {
    return 0;
  }
  allocator_t *allocator = clux_context_get_allocator(sema->ctx);
  char *name = check_name_of(allocator, node);
  int is_discard = name && strcmp(name, "_") == 0;
  allocator_free(allocator, (void **)&name);
  return is_discard;
}

/* 数值叶子 → u64（负数/非数值叶子返回 0）。数组长度与 bitfield 宽度用。 */
int check_numeric_u64(allocator_t *allocator, node_t *node, uint64_t *out) {
  if (!node || node_get_kind(node) != CLUX_NODE_LITERAL_NUMERIC ||
      vec_get_size(node_get_children(node)) != 0) {
    return 0;
  }
  char *text = check_name_of(allocator, node);
  if (!text) {
    return 0;
  }
  char *end = NULL;
  unsigned long long value = strtoull(text, &end, 0);
  int ok = end && *end == '\0' && end != text && text[0] != '-';
  allocator_free(allocator, (void **)&text);
  if (ok) {
    *out = value;
  }
  return ok;
}

/* ---- P8：错误值通道 ---- */

/* 真 error：type 为 ERROR 且 data!=0。占位值（error 类型 + data==0）是
   shadow——被引用时静默降级，防 error 假传播。 */
int check_is_real_error(clux_value_t *value) {
  return value && clux_value_is_error(value) && !clux_value_is_shadow(value);
}

/* 真 error 值 → diag（stmt 边界消费）：raw 里是 clux_error_t*，消息经
   diag 入列后从下一条语句继续。 */
void check_error_diag(clux_sema_t *sema, node_t *node, clux_value_t *value) {
  clux_error_t *error = *(clux_error_t **)clux_value_get_raw(value, 0);
  clux_context_diag(sema->ctx,
                    CLUX_DIAG_ERROR,
                    node_get_location(node),
                    "%s",
                    error_get_message(error));
}

/* 表达式求值 + stmt 边界消费：真 error 转 diag 后丢弃（错误到此为止，
   不再向上传播）。 */
clux_value_t *check_expr_checked(clux_sema_t *sema, node_t *node) {
  clux_value_t *value = check_expr(sema, node);
  if (check_is_real_error(value)) {
    check_error_diag(sema, node, value);
    return NULL;
  }
  return value;
}

/* ---- P8：字面量定型（与 exec/literal.c 同构） ---- */

static const struct {
  const char *text;
  clux_binary_op_t op;
} k_check_binary_ops[] = {
    {"+", CLUX_OP_ADD},
    {"-", CLUX_OP_SUB},
    {"*", CLUX_OP_MUL},
    {"/", CLUX_OP_DIV},
    {"%", CLUX_OP_MOD},
    {"&", CLUX_OP_AND},
    {"|", CLUX_OP_OR},
    {"^", CLUX_OP_XOR},
    {"<<", CLUX_OP_SHL},
    {">>", CLUX_OP_SHR},
    {"==", CLUX_OP_EQ},
    {"!=", CLUX_OP_NE},
    {"<", CLUX_OP_LT},
    {"<=", CLUX_OP_LE},
    {">", CLUX_OP_GT},
    {">=", CLUX_OP_GE},
};

static const struct {
  const char *text;
  clux_prefix_op_t op;
} k_check_prefix_ops[] = {
    {"+", CLUX_OP_PLUS},
    {"-", CLUX_OP_NEGATIVE},
    {"~", CLUX_OP_NOT},
    {"!", CLUX_OP_LNOT},
};

int check_binary_op_text(const char *text, clux_binary_op_t *out) {
  for (size_t idx = 0;
       idx < sizeof(k_check_binary_ops) / sizeof(k_check_binary_ops[0]);
       idx++) {
    if (strcmp(text, k_check_binary_ops[idx].text) == 0) {
      *out = k_check_binary_ops[idx].op;
      return 1;
    }
  }
  return 0;
}

int check_prefix_op_text(const char *text, clux_prefix_op_t *out) {
  for (size_t idx = 0;
       idx < sizeof(k_check_prefix_ops) / sizeof(k_check_prefix_ops[0]);
       idx++) {
    if (strcmp(text, k_check_prefix_ops[idx].text) == 0) {
      *out = k_check_prefix_ops[idx].op;
      return 1;
    }
  }
  return 0;
}

/* 类型族值（type/模板/占位）：作为操作数时类型不可演算，降级。 */
int check_is_opaque_value(clux_value_t *value) {
  clux_type_kind_t kind = clux_type_get_kind(clux_value_get_type(value));
  return kind == CLUX_TYPE_TYPE || kind == CLUX_TYPE_TYPE_TEMPLATE ||
         kind == CLUX_TYPE_FUNC_TEMPLATE || kind == CLUX_TYPE_ERROR;
}

/* 数字字面量定性：loc 直读文本剥后缀（白名单同 parser）；无后缀整数
   默认 i32，浮点后缀 f32/f64，exec/literal.c 同构。 */
clux_type_t *check_numeric_type(clux_sema_t *sema, node_t *node) {
  const location_t *loc = node_get_location(node);
  const char *text = loc->begin.offset;
  size_t len = (size_t)(loc->end.offset - loc->begin.offset);
  size_t num_len = len;
  const char *suffix = sema_render_strip_suffix(text, len, &num_len);
  clux_type_kind_t kind = CLUX_TYPE_I32;
  if (suffix) {
    if (strcmp(suffix, "i8") == 0) {
      kind = CLUX_TYPE_I8;
    } else if (strcmp(suffix, "i16") == 0) {
      kind = CLUX_TYPE_I16;
    } else if (strcmp(suffix, "i64") == 0) {
      kind = CLUX_TYPE_I64;
    } else if (strcmp(suffix, "u8") == 0) {
      kind = CLUX_TYPE_U8;
    } else if (strcmp(suffix, "u16") == 0) {
      kind = CLUX_TYPE_U16;
    } else if (strcmp(suffix, "u32") == 0) {
      kind = CLUX_TYPE_U32;
    } else if (strcmp(suffix, "u64") == 0) {
      kind = CLUX_TYPE_U64;
    } else if (strcmp(suffix, "isize") == 0) {
      kind = CLUX_TYPE_ISIZE;
    } else if (strcmp(suffix, "usize") == 0) {
      kind = CLUX_TYPE_USIZE;
    } else if (strcmp(suffix, "f32") == 0) {
      kind = CLUX_TYPE_F32;
    } else if (strcmp(suffix, "f64") == 0) {
      kind = CLUX_TYPE_F64;
    }
  }
  return clux_context_builtin_type(sema->ctx, kind);
}

/* 字面量 → 定型 shadow（表达式结果形态静态可知）：
   STRING→str、CHARACTER→u8、BOOLEAN→bool、UNDEFINED→NULL（TDZ，
   类型由声明标注决定）。 */
clux_value_t *check_literal_value(clux_sema_t *sema, node_t *node) {
  clux_context_t *ctx = sema->ctx;
  switch (node_get_kind(node)) {
  case CLUX_NODE_LITERAL_NUMERIC:
    return clux_context_create_shadow_value(ctx,
                                            check_numeric_type(sema, node));
  case CLUX_NODE_LITERAL_STRING:
    return clux_context_create_shadow_value(
        ctx, clux_context_builtin_type(ctx, CLUX_TYPE_STR));
  case CLUX_NODE_LITERAL_CHARACTER:
    return clux_context_create_shadow_value(
        ctx, clux_context_builtin_type(ctx, CLUX_TYPE_U8));
  case CLUX_NODE_LITERAL_BOOLEAN:
    return clux_context_create_shadow_value(
        ctx, clux_context_builtin_type(ctx, CLUX_TYPE_BOOL));
  default:
    return NULL;
  }
}

/* ---- 名字登记 ---- */

/* 登记前门禁：本层判重 + 内建类型遮蔽诊断。
   - 本层已有同名：dup_diag（局部语句）报 "duplicate declaration"；静默
     （模块级/块级预扫描）直接跳过——模块级同名判重/补完由检查期
     flowcheck Phase 1 模块表（flowcheck_dup_or_complete，5.12/5.14 通道协议）
     统一产出，typecheck 的 scope-shadow 登记不重复报。
   - 命中 global 内建类型名（TYPE kind 值）：报 "cannot shadow builtin
     type"，仍继续登记（外层名字允许遮蔽，遮蔽本身合法只是要提示）。
   - §1.3 三分法：'$' 为编译器保留（$ 前缀合成符号 / $ 中缀连接符；
     lexer 禁 '$' 首字符故合成名用户不可写出，但 '$' 可作后续字符——
     用户仍能写出 id$x，真名含 '$' 照报不误）。用户声明名含 '$' 报
     "reserved for compiler-generated symbols" 并引导改名，仍继续
     登记（防级联）。物化实例体豁免走 synthetic loc（T4 inst_clone
     改名时已标 synthetic；旧管线查 instance_bodies 表的通道在新管线
     恒空失效，typecheck 副本据此改判 loc），体内源码代换名不含 '$'
     照常受检。
   返回 1 = 允许登记（*name_out 由调用方释放），0 = 跳过。 */

int check_define_gate(clux_sema_t *sema,
                      node_t *name_node,
                      int dup_diag,
                      char **name_out) {
  if (!name_node || !check_is_name_form(name_node)) {
    return 0;
  }
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  char *name = check_name_of(allocator, name_node);
  if (!name) {
    return 0;
  }
  if (strchr(name, '$') &&
      !location_is_synthetic(node_get_location(name_node))) {
    clux_context_diag(ctx,
                      CLUX_DIAG_ERROR,
                      node_get_location(name_node),
                      "declaration name '%s' contains '$', which is reserved "
                      "for compiler-generated symbols; rename without '$'",
                      name);
  }
  clux_scope_t *scope = clux_context_get_scope(ctx);
  if (clux_scope_defined_here(scope, name)) {
    if (dup_diag) {
      clux_context_diag(ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(name_node),
                        "duplicate declaration '%s'",
                        name);
    }
    allocator_free(allocator, (void **)&name);
    return 0;
  }
  clux_value_t *builtin =
      clux_scope_get(clux_context_get_global_scope(ctx), name);
  if (builtin &&
      clux_type_get_kind(clux_value_get_type(builtin)) == CLUX_TYPE_TYPE) {
    clux_context_diag(ctx,
                      CLUX_DIAG_ERROR,
                      node_get_location(name_node),
                      "cannot shadow builtin type '%s'",
                      name);
  }
  *name_out = name;
  return 1;
}

/* 类型名登记（type alias / struct / enum / union / bitfield 名）：
   described 非空 → type value（名字即类型名，check_type_find 命中）；
   空 → 占位值（error 类型 + 零存储——名字可解析但不可当类型用，
   防引用级联 "undefined name" 假阳性）。 */
void check_define_type_name(clux_sema_t *sema,
                            node_t *name_node,
                            clux_type_t *described,
                            int dup_diag) {
  char *name = NULL;
  if (!check_define_gate(sema, name_node, dup_diag, &name)) {
    return;
  }
  clux_context_t *ctx = sema->ctx;
  if (described) {
    clux_context_create_type_value(
        ctx, described, name, node_get_location(name_node));
  } else {
    clux_context_create_value(ctx,
                              clux_context_get_error_type(ctx),
                              0,
                              name,
                              node_get_location(name_node));
  }
  allocator_free(clux_context_get_allocator(ctx), (void **)&name);
}

/* 值名登记（var / 形参 / 捕获 / 函数名）：create_value 挂当前 scope，
   携带值的类型（缺省占位 error 类型，零存储）。data==0 即 shadow——
   check pass 登记的值天然无存储，引用点按 shadow 演算。 */
void check_define_value_name(clux_sema_t *sema,
                             node_t *name_node,
                             clux_type_t *value_type,
                             int dup_diag) {
  char *name = NULL;
  if (!check_define_gate(sema, name_node, dup_diag, &name)) {
    return;
  }
  clux_context_t *ctx = sema->ctx;
  clux_context_create_value(ctx,
                            value_type ? value_type
                                       : clux_context_get_error_type(ctx),
                            0,
                            name,
                            node_get_location(name_node));
  allocator_free(clux_context_get_allocator(ctx), (void **)&name);
}

/* 泛型定义登记：模板值（AST 载荷借用原树，P7 仅作名字环境占位——
   泛型使用点 EXPR_SUBSCRIPT 静默跳过，载荷无人读取）。 */
void check_define_template(clux_sema_t *sema,
                           node_t *name_node,
                           node_t *ast,
                           int is_func) {
  char *name = NULL;
  if (!check_define_gate(sema, name_node, 0, &name)) {
    return;
  }
  clux_context_t *ctx = sema->ctx;
  if (is_func) {
    clux_context_create_func_template(
        ctx, ast, name, node_get_location(name_node));
  } else {
    clux_context_create_type_template(
        ctx, ast, name, node_get_location(name_node));
  }
  allocator_free(clux_context_get_allocator(ctx), (void **)&name);
}

/* ---- 函数体帧（第二遍） ---- */

/* 捕获表：FUNC_CAPTURES（FUNC_CAPTURE 单项，或 defer 容错下的
   FUNC_PARAMS 形态）。类型标注按类型位置报 diag，默认值 P7 跳过。 */
void check_captures(clux_sema_t *sema, node_t *captures) {
  if (!captures || node_get_kind(captures) != CLUX_NODE_FUNC_CAPTURES) {
    return;
  }
  vec_t *children = node_get_children(captures);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    node_t *child = vec_get(children, idx);
    if (!child) {
      continue;
    }
    if (node_get_kind(child) == CLUX_NODE_FUNC_CAPTURE) {
      clux_type_t *type =
          check_type_eval(sema, func_capture_node_get_type(child), 1);
      check_out_position_gate(sema, func_capture_node_get_type(child), type);
      check_define_value_name(sema, func_capture_node_get_name(child), type, 1);
    } else if (node_get_kind(child) == CLUX_NODE_FUNC_PARAMS) {
      size_t count = func_params_node_get_param_count(child);
      for (size_t pidx = 0; pidx < count; pidx++) {
        node_t *param = func_params_node_get_param(child, pidx);
        clux_type_t *type =
            check_type_eval(sema, func_param_node_get_type(param), 1);
        check_out_position_gate(sema, func_param_node_get_type(param), type);
        check_define_value_name(sema, func_param_node_get_name(param), type, 1);
      }
    }
  }
}

/* ---- §8.8 P10：DFA 确定性赋值（§8.6） ---- */

/* 局部 var 赋值状态栈：栈顶向下首个同名即内层遮蔽（与作用域链同构）。
   帧内活动（dfa_frames>0）才启用——模块级 var 不参与。 */

/* 自栈顶向下找首个同名条目（内层遮蔽）。 */
sema_dfa_entry_t *check_dfa_find(clux_sema_t *sema, const char *name) {
  if (!name) {
    return NULL;
  }
  for (size_t idx = vec_get_size(sema->dfa_entries); idx > 0; idx--) {
    sema_dfa_entry_t *entry =
        (sema_dfa_entry_t *)vec_get(sema->dfa_entries, idx - 1);
    if (entry->name && strcmp(entry->name, name) == 0) {
      return entry;
    }
  }
  return NULL;
}

/* 注册点：只有函数体局部 STMT_VAR（形参/迭代变量/嵌套函数名天然已赋
   或不参与）。assigned 按初值 AST 形态：有初值且非 undefined 即已赋
   （运行期 TDZ 只在无初值/undefined 时出现，shadow 可演算性与之无关）。
   名字取 location 文本拷贝，所有权归条目（截断/销毁时释放）。 */
void check_dfa_define(clux_sema_t *sema, node_t *name_node, int assigned) {
  if (!sema->dfa_frames || !name_node) {
    return;
  }
  allocator_t *allocator = clux_context_get_allocator(sema->ctx);
  char *name = check_name_of(allocator, name_node);
  if (!name) {
    return;
  }
  sema_dfa_entry_t *entry = allocator_alloc(allocator, sizeof(*entry));
  entry->name = name;
  entry->assigned = assigned;
  entry->out_root = 0; /* M1-4：out 绑定根由 STMT_VAR 值位 out 标注随后置位 */
  vec_push(sema->dfa_entries, entry);
}

/* 消费点：名字引用命中未赋条目即报（与运行期 TDZ 消息分离的静态消息，
   §8.6）。 */
void check_dfa_consume(clux_sema_t *sema, node_t *node, const char *name) {
  if (!sema->dfa_frames || !name) {
    return;
  }
  /* M1-4 取址豁免（规则 5 覆盖②）：`.&` 名字根成员链求值窗口内
     链根名字不算 DFA 读消费——地址转交非值读取，读检查独立生效。 */
  if (sema->addr_of_exempt) {
    return;
  }
  sema_dfa_entry_t *entry = check_dfa_find(sema, name);
  if (entry && !entry->assigned) {
    clux_context_diag(sema->ctx,
                      CLUX_DIAG_ERROR,
                      node_get_location(node),
                      "use before assignment '%s'",
                      name);
  }
}

/* const 静态检查的 TDZ 豁免探针：name-form 目标命中未赋条目（对齐
   运行期 TDZ 首赋值旁路 mutable 检查）。必须在 check_dfa_assign_target
   置位前调用；非 name-form/无条目（模块级 var/形参）视为已赋。 */
int check_dfa_target_is_unassigned(clux_sema_t *sema, node_t *left) {
  if (!sema->dfa_frames || !check_is_name_form(left)) {
    return 0;
  }
  allocator_t *allocator = clux_context_get_allocator(sema->ctx);
  char *name = check_name_of(allocator, left);
  sema_dfa_entry_t *entry = check_dfa_find(sema, name);
  int unassigned = entry && !entry->assigned;
  allocator_free(allocator, (void **)&name);
  return unassigned;
}

/* 赋值标记：EXPR_ASSIGN 左操作数 name-form 时先置位（赋值目标不是
   消费点；先置位再求值左侧，查表天然不再误报）。非 name-form 目标
   （member/subscript）不标记——其 base 读取按正常消费点检查。 */
void check_dfa_assign_target(clux_sema_t *sema, node_t *left) {
  if (!sema->dfa_frames || !check_is_name_form(left)) {
    return;
  }
  allocator_t *allocator = clux_context_get_allocator(sema->ctx);
  char *name = check_name_of(allocator, left);
  sema_dfa_entry_t *entry = check_dfa_find(sema, name);
  if (entry) {
    entry->assigned = 1;
  }
  allocator_free(allocator, (void **)&name);
}

/* assigned 快照（if 合流/循环保守/短路与三元不提升/defer 隔离用）。
   调用方持 flags 数组，check_dfa_restore 恢复并释放。 */
int *check_dfa_snapshot(clux_sema_t *sema, size_t *out_size) {
  size_t size = vec_get_size(sema->dfa_entries);
  *out_size = size;
  if (!size) {
    return NULL;
  }
  allocator_t *allocator = clux_context_get_allocator(sema->ctx);
  int *flags = allocator_alloc(allocator, size * sizeof(int));
  for (size_t idx = 0; idx < size; idx++) {
    flags[idx] =
        ((sema_dfa_entry_t *)vec_get(sema->dfa_entries, idx))->assigned;
  }
  return flags;
}

void check_dfa_restore(clux_sema_t *sema, int *flags, size_t size) {
  if (flags) {
    for (size_t idx = 0; idx < size && idx < vec_get_size(sema->dfa_entries);
         idx++) {
      ((sema_dfa_entry_t *)vec_get(sema->dfa_entries, idx))->assigned =
          flags[idx];
    }
    allocator_t *allocator = clux_context_get_allocator(sema->ctx);
    allocator_free(allocator, (void **)&flags);
  }
}

/* 水位标记：与 5 对 scope push/pop 配对（块/for/foreach/defer + 帧内
   任意嵌套），pop 截断 entries（vec 不持元素所有权，条目手工释放）。 */
void check_dfa_mark_push(clux_sema_t *sema) {
  if (!sema->dfa_frames) {
    return;
  }
  allocator_t *allocator = clux_context_get_allocator(sema->ctx);
  size_t *mark = allocator_alloc(allocator, sizeof(size_t));
  *mark = vec_get_size(sema->dfa_entries);
  vec_push(sema->dfa_marks, mark);
}

void check_dfa_mark_pop(clux_sema_t *sema) {
  if (!sema->dfa_frames) {
    return;
  }
  allocator_t *allocator = clux_context_get_allocator(sema->ctx);
  size_t size = vec_get_size(sema->dfa_marks);
  if (!size) {
    return;
  }
  size_t *mark = (size_t *)vec_get(sema->dfa_marks, size - 1);
  size_t target = *mark;
  allocator_free(allocator, (void **)&mark);
  vec_pop(sema->dfa_marks);
  size = vec_get_size(sema->dfa_entries);
  while (size > target) {
    sema_dfa_entry_t *entry =
        (sema_dfa_entry_t *)vec_get(sema->dfa_entries, size - 1);
    allocator_free(allocator, (void **)&entry->name);
    allocator_free(allocator, (void **)&entry);
    vec_pop(sema->dfa_entries);
    size--;
  }
}

/* M1-4（US202612150001 规则 5）：名字根成员链探针——x / x.a / x.a.b
   返回链根节点；调用/下标等非名字根形态返回 NULL。沿 binary "." 下探
   （深度上限防御）。 */
static node_t *check_name_chain_root(node_t *node) {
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
  return node && check_is_name_form(node) ? node : NULL;
}

/* M1-4：链根是否 out 绑定（值位 `out T` 形态 var 声明，DFA 条目
   out_root 字段）。out 契约编码在 DFA 绑定而非类型对象（M1-1 值位
   out 类型层零职责裁决）。 */
static int check_dfa_root_is_out(clux_sema_t *sema, node_t *root) {
  if (!root || !sema->dfa_frames) {
    return 0;
  }
  allocator_t *allocator = clux_context_get_allocator(sema->ctx);
  char *name = check_name_of(allocator, root);
  sema_dfa_entry_t *entry = name ? check_dfa_find(sema, name) : NULL;
  allocator_free(allocator, (void **)&name);
  return entry && entry->out_root;
}

/* M1-4：var 类型标注值位 out 前缀形态（`out T`，EXPR_BINARY "out"
   单右子）。仅判 AST 形态，类型演算仍按 plain T（M1-1）。 */
static int check_type_is_value_out_form(node_t *type) {
  if (!type || node_get_kind(type) != CLUX_NODE_EXPR_BINARY ||
      binary_node_get_left(type)) {
    return 0;
  }
  node_t *symbol = binary_node_get_symbol(type);
  return symbol && location_is(node_get_location(symbol), "out");
}

/* M2-1 隐式 TDZ 改写门探针（规则 9）：实参位 `*out T` 形参且实参是
   `.&` 名字根成员链取址、链根 DFA 条目是隐式 TDZ（assigned==0）时，
   返回形参类型供 `.&` 检查点借用（addr_of_out_slot）——产物按槽 base
   升级 `*out T`。实参循环中在 check_out_signature_clear 之前调用（其
   会置位整体条目，晚调用探不到 TDZ 态）。非 TDZ / 形态不符返回
   NULL，规则 10 判等严格维持。 */
static clux_type_t *check_implicit_tdz_out_slot(clux_sema_t *sema,
                                                clux_type_t *param,
                                                node_t *arg) {
  if (!param || !clux_type_is_out_qualified(param) || !arg ||
      node_get_kind(arg) != CLUX_NODE_EXPR_BINARY ||
      binary_node_get_right(arg)) {
    return NULL;
  }
  node_t *symbol = binary_node_get_symbol(arg);
  if (!symbol || !location_is(node_get_location(symbol), ".&")) {
    return NULL;
  }
  node_t *root = check_name_chain_root(binary_node_get_left(arg));
  if (!root || !sema->dfa_frames) {
    return NULL;
  }
  allocator_t *allocator = clux_context_get_allocator(sema->ctx);
  char *name = check_name_of(allocator, root);
  sema_dfa_entry_t *entry = name ? check_dfa_find(sema, name) : NULL;
  allocator_free(allocator, (void **)&name);
  return entry && !entry->assigned ? param : NULL;
}

/* M2-4（规则 12 出生豁免探针）：赋值目标 p.*（后缀整体解引用）且
   base 名叶绑定类型带 out 限定符（*out [const] T 形参）——const 静态
   拒绝豁免（out 出生语义：未初始化可写一次）。首赋值/再赋值的时序
   判定全部交 flowcheck 时序门（out_const 帧位，
   flowcheck_out_deref_fulfill）。仅在 const 拒绝即将触发时求值（条件
   短路天然保证，不进热路径）。 */
static int check_assign_target_is_out_deref(clux_sema_t *sema, node_t *left) {
  if (!left || node_get_kind(left) != CLUX_NODE_EXPR_BINARY ||
      binary_node_get_right(left)) {
    return 0;
  }
  node_t *symbol = binary_node_get_symbol(left);
  if (!symbol || !location_is(node_get_location(symbol), ".*")) {
    return 0;
  }
  node_t *base = binary_node_get_left(left);
  if (!base || !check_is_name_form(base)) {
    return 0;
  }
  allocator_t *allocator = clux_context_get_allocator(sema->ctx);
  char *name = check_name_of(allocator, base);
  clux_value_t *found =
      name ? clux_scope_get(clux_context_get_scope(sema->ctx), name) : NULL;
  allocator_free(allocator, (void **)&name);
  return found && clux_type_is_out_qualified(clux_value_get_type(found));
}

/* 捕获消费检查：FUNC_CAPTURE 名字按定义点外层条目做消费点检查
   （捕获即拷贝，捕获点即消费点）。帧换栈/defer 隔离前调用。
   FUNC_PARAMS 容错形态与 check_captures 一致地展开。 */
void check_dfa_capture_consumes(clux_sema_t *sema, node_t *captures) {
  if (!captures || node_get_kind(captures) != CLUX_NODE_FUNC_CAPTURES ||
      !sema->dfa_frames) {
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
      allocator_t *allocator = clux_context_get_allocator(sema->ctx);
      char *name = check_name_of(allocator, name_node);
      check_dfa_consume(sema, name_node, name);
      allocator_free(allocator, (void **)&name);
    } else if (node_get_kind(child) == CLUX_NODE_FUNC_PARAMS) {
      size_t count = func_params_node_get_param_count(child);
      for (size_t pidx = 0; pidx < count; pidx++) {
        node_t *param = func_params_node_get_param(child, pidx);
        node_t *name_node = func_param_node_get_name(param);
        allocator_t *allocator = clux_context_get_allocator(sema->ctx);
        char *name = check_name_of(allocator, name_node);
        check_dfa_consume(sema, name_node, name);
        allocator_free(allocator, (void **)&name);
      }
    }
  }
}

/* 函数体帧：push scope → 捕获 → 形参（先全部登记再查默认值——默认
   值可引用任意形参）→ 返回类型 → 逐语句检查 → pop。
   STMT_FUNC 与闭包 EXPR_FUNC_DECL 共用本通道。泛型定义体不检查
   （实例体的检查随实例化通道，P8+）。P10：帧换栈——捕获名先按外层
   条目做消费点检查，再换空白帧进体（嵌套帧不查外层自由名，首版
   保守）；出帧清空 entries 还原外层栈。 */
void check_func_decl(clux_sema_t *sema, node_t *decl) {
  if (!decl || func_decl_node_get_generics(decl)) {
    return;
  }
  clux_context_t *ctx = sema->ctx;
  check_dfa_capture_consumes(sema, func_decl_node_get_captures(decl));
  /* T2.2 登记帧上下文（US202612180001 D4 typecheck 行）：当前检查函数
     id 文本（post-mount 名叶 = $f$N）与本帧形参名表（check_lookup_value
     形参读判别）。无登记表（uses NULL）或名叶缺失时保持 NULL——体内
     名字引用保守降级模块级活根登记（不误剪优先）。帧进出保存恢复配对，
     帧私有文本 independent 持有（ctx channel，帧尾释放）。 */
  char *saved_use_func_id = sema->use_func_id;
  vec_t *saved_use_params = sema->use_params;
  sema->use_func_id = NULL;
  sema->use_params = NULL;
  if (sema->uses) {
    allocator_t *use_channel = clux_context_get_allocator(ctx);
    sema->use_params = create_vec(use_channel);
    if (sema->use_params) {
      sema->use_func_id =
          check_name_of(use_channel, func_decl_node_get_name(decl));
    }
  }
  vec_t *saved_entries = sema->dfa_entries;
  sema->dfa_entries = create_vec(clux_context_get_allocator(ctx));
  sema->dfa_frames++;
  clux_context_push_scope(ctx);
  node_t *body = func_decl_node_get_body(decl);
  check_captures(sema, func_decl_node_get_captures(decl));
  node_t *params = func_decl_node_get_params(decl);
  size_t count = params ? func_params_node_get_param_count(params) : 0;
  for (size_t idx = 0; idx < count; idx++) {
    node_t *param = func_params_node_get_param(params, idx);
    clux_type_t *type =
        check_type_eval(sema, func_param_node_get_type(param), 1);
    check_define_value_name(sema, func_param_node_get_name(param), type, 1);
    if (sema->use_params) {
      char *use_pname =
          check_name_of(clux_context_get_allocator(ctx),
                        func_param_node_get_name(param));
      if (use_pname) {
        vec_push(sema->use_params, use_pname);
      }
    }
  }
  for (size_t idx = 0; idx < count; idx++) {
    node_t *param = func_params_node_get_param(params, idx);
    check_expr_checked(sema, func_param_node_get_default(param));
  }
  /* P9：签名返回类型进 return_type 上下文（体内 return 匹配依据），
     出体恢复外层（嵌套函数互不串扰）。 */
  clux_type_t *saved_return = sema->return_type;
  sema->return_type = check_type_eval(sema, func_decl_node_get_return(decl), 1);
  check_out_position_gate(
      sema, func_decl_node_get_return(decl), sema->return_type);
  if (body) {
    check_stmt(sema, body);
  }
  sema->return_type = saved_return;
  clux_context_pop_scope(ctx);
  /* P10：帧收尾——清空本帧 entries（vec 不持所有权，条目手工释放）
     后还原外层栈。 */
  {
    allocator_t *allocator = clux_context_get_allocator(ctx);
    size_t size = vec_get_size(sema->dfa_entries);
    while (size > 0) {
      sema_dfa_entry_t *entry =
          (sema_dfa_entry_t *)vec_get(sema->dfa_entries, size - 1);
      allocator_free(allocator, (void **)&entry->name);
      allocator_free(allocator, (void **)&entry);
      vec_pop(sema->dfa_entries);
      size--;
    }
    delete_vec(&sema->dfa_entries);
  }
  sema->dfa_entries = saved_entries;
  sema->dfa_frames--;
  /* T2.2 登记帧收尾：释放帧私有 id/形参名文本与容器，还原外层上下文
     （嵌套函数配对，模块级语句恢复 NULL=模块级登记面）。 */
  if (sema->uses) {
    allocator_t *use_channel = clux_context_get_allocator(ctx);
    allocator_free(use_channel, (void **)&sema->use_func_id);
    for (size_t idx = 0; sema->use_params && idx < vec_get_size(sema->use_params);
         idx++) {
      char *use_pname = vec_get(sema->use_params, idx);
      allocator_free(use_channel, (void **)&use_pname);
    }
    delete_vec(&sema->use_params);
  }
  sema->use_func_id = saved_use_func_id;
  sema->use_params = saved_use_params;
}

/* ---- 语句检查 ---- */

/* 值 → 绑定类型：可演算的值类型（排除占位 error/类型族——var 不可绑
   定 type value，var T = i32 的类型标注治理是 STMT_TYPE 的职责）。 */
clux_type_t *check_value_bind_type(clux_value_t *value) {
  if (!value || check_is_opaque_value(value)) {
    return NULL;
  }
  return clux_value_get_type(value);
}

/* 条件须 bool（if/while/do-while/for/assert/static assert，与 exec/stmt.c
   的运行期判定同构、消息逐字一致）。可演算非 bool 报 diag；不可演算
   降级。what 为语句名（"while"/"assert" 等）。 */
void check_cond_bool(clux_sema_t *sema,
                     clux_value_t *cond,
                     node_t *node,
                     const char *what) {
  if (!cond || check_is_opaque_value(cond)) {
    return;
  }
  clux_type_t *type = clux_value_get_type(cond);
  if (clux_type_get_kind(type) != CLUX_TYPE_BOOL) {
    const char *type_name = clux_type_get_name(type);
    clux_context_diag(sema->ctx,
                      CLUX_DIAG_ERROR,
                      node_get_location(node),
                      "%s condition must be 'bool', got '%s'",
                      what,
                      type_name ? type_name : "<unknown>");
  }
}

void check_stmt(clux_sema_t *sema, node_t *stmt) {
  if (!stmt) {
    return;
  }
  clux_context_t *ctx = sema->ctx;
  switch (node_get_kind(stmt)) {
  case CLUX_NODE_STMT_BLOCK: {
    clux_context_push_scope(ctx);
    check_dfa_mark_push(sema);
    size_t count = stmt_block_node_get_stmt_count(stmt);
    for (size_t idx = 0; idx < count; idx++) {
      check_stmt(sema, stmt_block_node_get_stmt(stmt, idx));
    }
    check_dfa_mark_pop(sema);
    clux_context_pop_scope(ctx);
    return;
  }
  case CLUX_NODE_STMT_VAR: {
    /* 标注优先、推断兜底（声明类型治理 var 绑定）；类型结果表锚点
       是 STMT_VAR 语句节点本体。P9：标注与初值兼有时走 safe_cast
       兼容判定（与运行期 var 初始化同一通道）。 */
    if (check_is_discard_name(sema, stmt_var_node_get_name(stmt))) {
      clux_context_diag(sema->ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(stmt),
                        "'_' is reserved for discarding values and "
                        "cannot be declared");
    }
    clux_type_t *type = check_type_eval(sema, stmt_var_node_get_type(stmt), 1);
    check_out_position_gate(sema, stmt_var_node_get_type(stmt), type);
    node_t *value_node = stmt_var_node_get_value(stmt);
    /* 批F-2/F-3（#402 修复）：初值上下文标志仅在初值本身是构造时置位
       （CONSTRUCT 字段槽放行面见 EXPR_CONSTRUCT）——非构造初值（如
       g(.S{f: y}) 的调用）不得让嵌套构造错误继承 var 目标位；初值检
       查完即清——后续兄弟语句的构造不再享受。 */
    if (value_node && node_get_kind(value_node) == CLUX_NODE_EXPR_CONSTRUCT) {
      sema->construct_in_var_value = 1;
      sema->construct_slot_target = type; /* 批F-3 到位判定：第一层构造可判位 */
    }
    clux_value_t *value = check_expr_checked(sema, value_node);
    sema->construct_in_var_value = 0;
    sema->construct_slot_target = NULL;
    if (type && value) {
      /* 异型源命中 __init__ 隐式构造（名字叶源，raii INIT_SINGLE 退化面
  内）或构造源命中（匿名/异型 .V{args}，raii INIT_ARG 退化面内）免报；
         先判再查避免产生 gap error 值（§3.15 矩阵，批F-2/批F-3）。 */
      int init_hit = check_implicit_init_hit(
                         type, clux_value_get_type(value), value_node) ||
                     (value_node &&
                      node_get_kind(value_node) == CLUX_NODE_EXPR_CONSTRUCT &&
                      check_construct_init_hit(type));
      clux_value_t *gap =
          init_hit ? NULL : check_safe_cast_gap(sema, value, type);
      if (gap) {
        check_error_diag(sema, value_node ? value_node : stmt, gap);
      }
    }
    clux_type_t *bind = type ? type : check_value_bind_type(value);
    /* §8.12 P15：有初值且非 undefined 时装饰器链式包装绑定类型（TDZ
       与 exec 同构跳过；无初值也不适用）。失败回退 last-good 防级联。 */
    if (value_node &&
        node_get_kind(value_node) != CLUX_NODE_LITERAL_UNDEFINED && bind) {
      clux_type_t *subject = bind;
      for (size_t didx = 0; didx < stmt_var_node_get_decorator_count(stmt);
           didx++) {
        subject = check_decorator(
            sema, stmt_var_node_get_decorator(stmt, didx), subject);
        if (subject) {
          bind = subject;
        }
      }
    }
    check_define_value_name(sema, stmt_var_node_get_name(stmt), bind, 1);
    sema_record_node_type(sema, stmt, bind);
    /* P10：函数体局部 var 登记赋值状态（形态级，与 flowcheck 同粒度：有
       初值且非 undefined 即已赋；`var x: T;` 与 `= undefined` 均未赋）。
       不得以演算值非 NULL 判已赋——匿名构造源（TYPE 槽 NULL）check 演算
       按设计降级返回 NULL（EXPR_CONSTRUCT 出口），以其判已赋会让构造源
       var 的消费误报 use before assignment。 */
    check_dfa_define(sema,
                     stmt_var_node_get_name(stmt),
                     value_node && node_get_kind(value_node) !=
                                       CLUX_NODE_LITERAL_UNDEFINED);
    /* M1-4：值位 `out T` 标注登记 DFA 绑定根（qualifier 传播消费，
       规则 5 覆盖①）。 */
    if (check_type_is_value_out_form(stmt_var_node_get_type(stmt))) {
      allocator_t *allocator = clux_context_get_allocator(ctx);
      char *name = check_name_of(allocator, stmt_var_node_get_name(stmt));
      sema_dfa_entry_t *entry = name ? check_dfa_find(sema, name) : NULL;
      if (entry) {
        entry->out_root = 1;
      }
      allocator_free(allocator, (void **)&name);
    }
    return;
  }
  case CLUX_NODE_STMT_IF: {
    node_t *cond_node = stmt_if_node_get_condition(stmt);
    check_cond_bool(sema, check_expr_checked(sema, cond_node), cond_node, "if");
    /* P10：两臂分别演算后合流——未赋集合取并集（两臂都赋才算赋）。
       无 else 时 else 臂等价于快照（不提升）。 */
    size_t base_size = 0;
    int *base = sema->dfa_frames ? check_dfa_snapshot(sema, &base_size) : NULL;
    check_stmt(sema, stmt_if_node_get_then(stmt));
    size_t then_size = 0;
    int *then_flags =
        sema->dfa_frames ? check_dfa_snapshot(sema, &then_size) : NULL;
    check_dfa_restore(sema, base, base_size);
    check_stmt(sema, stmt_if_node_get_else(stmt));
    if (then_flags) {
      for (size_t idx = 0;
           idx < then_size && idx < vec_get_size(sema->dfa_entries);
           idx++) {
        sema_dfa_entry_t *entry =
            (sema_dfa_entry_t *)vec_get(sema->dfa_entries, idx);
        entry->assigned = entry->assigned && then_flags[idx];
      }
      allocator_t *allocator = clux_context_get_allocator(ctx);
      allocator_free(allocator, (void **)&then_flags);
    }
    return;
  }
  case CLUX_NODE_STMT_WHILE: {
    /* P10：循环保守——出口保持循环前状态（体内赋值不提升，可能零次
       执行；cond 内赋值按循环前快照一并恢复）。 */
    size_t snap_size = 0;
    int *snap = sema->dfa_frames ? check_dfa_snapshot(sema, &snap_size) : NULL;
    node_t *cond_node = stmt_while_node_get_condition(stmt);
    check_cond_bool(
        sema, check_expr_checked(sema, cond_node), cond_node, "while");
    check_stmt(sema, stmt_while_node_get_body(stmt));
    check_dfa_restore(sema, snap, snap_size);
    return;
  }
  case CLUX_NODE_STMT_DO_WHILE: {
    check_stmt(sema, stmt_do_while_node_get_body(stmt));
    node_t *cond_node = stmt_do_while_node_get_condition(stmt);
    check_cond_bool(
        sema, check_expr_checked(sema, cond_node), cond_node, "do-while");
    return;
  }
  case CLUX_NODE_STMT_FOR: {
    clux_context_push_scope(ctx);
    check_dfa_mark_push(sema);
    node_t *init = stmt_for_node_get_init(stmt);
    if (init) {
      if (node_get_kind(init) == CLUX_NODE_STMT_VAR) {
        check_stmt(sema, init);
      } else {
        check_expr_checked(sema, init);
      }
    }
    /* P10：循环保守——init 后快照，cond/update/body 的赋值不提升。 */
    size_t snap_size = 0;
    int *snap = sema->dfa_frames ? check_dfa_snapshot(sema, &snap_size) : NULL;
    node_t *cond_node = stmt_for_node_get_condition(stmt);
    check_cond_bool(
        sema, check_expr_checked(sema, cond_node), cond_node, "for");
    check_expr_checked(sema, stmt_for_node_get_update(stmt));
    check_stmt(sema, stmt_for_node_get_body(stmt));
    check_dfa_restore(sema, snap, snap_size);
    check_dfa_mark_pop(sema);
    clux_context_pop_scope(ctx);
    return;
  }
  case CLUX_NODE_STMT_FOREACH: {
    /* iterable 在外层作用域求值（迭代变量对 iterable 不可见）。迭代
       变量绑定：标注优先、iterable 元素类型兜底（ARRAY/SLICE 取 base）；
       类型结果表锚点是迭代变量 NAME 节点。var/裸名两形态（§4.9）：
       var 每轮在轮作用域内重新定义；裸名前提是 name 已在外层定义，
       每轮给既有绑定赋值——解析既有绑定（未定义自动 diag），元素
       类型兼容性走 safe_cast 判定（与赋值同通道）。 */
    clux_value_t *iterable =
        check_expr_checked(sema, stmt_foreach_node_get_iterable(stmt));
    /* 类型结果表锚点：iterable 节点（脱糖 $iter 提升的类型回填）。 */
    sema_record_node_type(sema,
                          stmt_foreach_node_get_iterable(stmt),
                          iterable ? clux_value_get_type(iterable) : NULL);
    clux_context_push_scope(ctx);
    check_dfa_mark_push(sema);
    clux_type_t *type =
        check_type_eval(sema, stmt_foreach_node_get_type(stmt), 1);
    check_out_position_gate(sema, stmt_foreach_node_get_type(stmt), type);
    clux_type_t *bind = type;
    if (!bind && iterable) {
      clux_type_t *source = clux_value_get_type(iterable);
      clux_type_kind_t kind = clux_type_get_kind(source);
      if (kind == CLUX_TYPE_ARRAY) {
        bind = clux_array_get_base(source);
      } else if (kind == CLUX_TYPE_SLICE) {
        bind = clux_slice_get_base(source);
      }
    }
    node_t *name_node = stmt_foreach_node_get_name(stmt);
    if (stmt_foreach_node_get_keyword(stmt)) {
      check_define_value_name(sema, name_node, bind, 1);
      sema_record_node_type(sema, name_node, bind);
    } else {
      /* 裸名不是消费点（循环可能零次，赋值也不提升 DFA）。 */
      check_dfa_assign_target(sema, name_node);
      clux_value_t *target = check_expr_checked(sema, name_node);
      if (target && bind) {
        clux_value_t *element = clux_context_create_shadow_value(ctx, bind);
        clux_value_t *gap =
            check_safe_cast_gap(sema, element, clux_value_get_type(target));
        if (gap) {
          check_error_diag(sema, name_node, gap);
        }
      }
    }
    /* P10：循环保守——体内赋值不提升到出口（可能零次执行）。 */
    size_t snap_size = 0;
    int *snap = sema->dfa_frames ? check_dfa_snapshot(sema, &snap_size) : NULL;
    check_stmt(sema, stmt_foreach_node_get_body(stmt));
    check_dfa_restore(sema, snap, snap_size);
    check_dfa_mark_pop(sema);
    clux_context_pop_scope(ctx);
    return;
  }
  case CLUX_NODE_STMT_COMPTIME_IF:
  case CLUX_NODE_STMT_COMPTIME_FOREACH:
    return; /* 编译期构造整树跳过（walk 已剪枝/展开，emit 通道负责） */
  case CLUX_NODE_STMT_SWITCH: {
    check_expr_checked(sema, stmt_switch_node_get_value(stmt));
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
        check_expr_checked(sema,
                           switch_patterns_node_get_pattern(patterns, pidx));
      }
      check_stmt(sema, switch_branch_node_get_body(branch));
    }
    return;
  }
  case CLUX_NODE_STMT_DEFER:
    /* P10：捕获点即消费点（先按外层条目检查）；体内赋值/登记不外泄
     （快照恢复 + 水位截断）。 */
    clux_context_push_scope(ctx);
    check_dfa_capture_consumes(sema, stmt_defer_node_get_captures(stmt));
    size_t defer_snap_size = 0;
    int *defer_snap =
        sema->dfa_frames ? check_dfa_snapshot(sema, &defer_snap_size) : NULL;
    check_dfa_mark_push(sema);
    check_captures(sema, stmt_defer_node_get_captures(stmt));
    check_stmt(sema, stmt_defer_node_get_body(stmt));
    check_dfa_mark_pop(sema);
    check_dfa_restore(sema, defer_snap, defer_snap_size);
    clux_context_pop_scope(ctx);
    return;
  case CLUX_NODE_STMT_RETURN: {
    /* P9：return 值与签名返回类型走 safe_cast 兼容判定（与帧边界的
       运行期 cast 同一通道）。return_type 上下文 NULL（不在函数体/
       void/未定局）或值不可演算时放行。 */
    node_t *value_node = stmt_return_node_get_value(stmt);
    /* 批F-3（#402）：return 槽到位目标位（raii ret plan construct_hit
       退化面）——构造值检查前置 slot_target，捕获即清。 */
    if (value_node && node_get_kind(value_node) == CLUX_NODE_EXPR_CONSTRUCT &&
        sema->return_type) {
      sema->construct_slot_target = sema->return_type;
    }
    clux_value_t *value = check_expr_checked(sema, value_node);
    sema->construct_slot_target = NULL;
    if (value && sema->return_type) {
      /* 异型源命中单参 __init__ 隐式构造（raii ret plan 退化面内）免报。 */
      clux_value_t *gap =
          check_implicit_init_hit(
              sema->return_type, clux_value_get_type(value), value_node)
              ? NULL
              : check_safe_cast_gap(sema, value, sema->return_type);
      if (gap) {
        check_error_diag(sema, value_node ? value_node : stmt, gap);
      }
    }
    return;
  }
  case CLUX_NODE_STMT_ASSERT: {
    node_t *cond_node = stmt_assert_node_get_condition(stmt);
    check_cond_bool(
        sema, check_expr_checked(sema, cond_node), cond_node, "assert");
    return;
  }
  case CLUX_NODE_STMT_STATIC_ASSERT: {
    node_t *cond_node = stmt_static_assert_node_get_condition(stmt);
    check_cond_bool(
        sema, check_expr_checked(sema, cond_node), cond_node, "static assert");
    return;
  }
  case CLUX_NODE_STMT_EXPR: {
    /* 丢弃检查：表达式语句必须无值可用——void 调用/不可演算降级放行；
       非 void 演算结果丢弃即报（显式丢弃写 '_ = expr;'）。赋值（含
       复合）语句的顶层操作是写入，不属于丢弃求值结果，放行。真
       error 已由 check_expr_checked 转 diag，值为 NULL 不再报。 */
    node_t *expr_stmt_value = stmt_expr_node_get_expr(stmt);
    while (expr_stmt_value &&
           node_get_kind(expr_stmt_value) == CLUX_NODE_EXPR_GROUP) {
      expr_stmt_value = group_node_get_expr(expr_stmt_value);
    }
    if (expr_stmt_value &&
        node_get_kind(expr_stmt_value) == CLUX_NODE_EXPR_ASSIGN) {
      check_expr_checked(sema, expr_stmt_value);
      return;
    }
    clux_value_t *value = check_expr_checked(sema, expr_stmt_value);
    if (value && !check_is_opaque_value(value) &&
        clux_type_get_kind(clux_value_get_type(value)) != CLUX_TYPE_VOID) {
      const char *tname = clux_type_get_name(clux_value_get_type(value));
      clux_context_diag(sema->ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(expr_stmt_value),
                        "expression result of type '%s' is discarded; "
                        "use '_ = ...' to discard explicitly",
                        tname ? tname : "<unknown>");
    }
    return;
  }
  case CLUX_NODE_STMT_FUNC: {
    /* L 批（US202611280001）：块级预扫描废除——嵌套函数在定义点按
       源码序登记（前向引用由显式无体声明表达）。无体 = 前向声明：
       只静默登记签名（声明后定义前调用按签名交验），不进体检查。
       泛型走模板登记（定义体随实例化通道）。§8.12 P15：装饰器对
       登记的 shadow 签名就地 retype（链式包装）；error 类型占位
       （签名构建失败）不 retype，防二次误报。 */
    node_t *decl = stmt_func_node_get_func_decl(stmt);
    node_t *name = decl ? func_decl_node_get_name(decl) : NULL;
    if (decl && func_decl_node_get_generics(decl)) {
      check_define_template(sema, name, decl, 1);
    } else if (decl) {
      clux_type_t *signature = check_func_signature(sema, decl, 0);
      check_define_value_name(sema, name, signature, 0);
      if (stmt_func_node_get_decorator_count(stmt) > 0) {
        allocator_t *allocator = clux_context_get_allocator(ctx);
        char *entry_name = check_name_of(allocator, name);
        clux_value_t *entry =
            entry_name ? clux_scope_get(clux_context_get_scope(ctx), entry_name)
                       : NULL;
        if (entry && clux_value_is_shadow(entry) &&
            clux_type_get_kind(clux_value_get_type(entry)) != CLUX_TYPE_ERROR) {
          clux_type_t *subject = clux_value_get_type(entry);
          for (size_t didx = 0; didx < stmt_func_node_get_decorator_count(stmt);
               didx++) {
            clux_type_t *wrapped = check_decorator(
                sema, stmt_func_node_get_decorator(stmt, didx), subject);
            if (wrapped) {
              subject = wrapped;
              clux_value_retype(entry, subject);
            }
          }
        }
        allocator_free(allocator, (void **)&entry_name);
      }
      if (func_decl_node_get_body(decl)) {
        check_func_decl(sema, decl);
      }
    } else {
      check_define_value_name(sema, name, NULL, 0);
    }
    return;
  }
  case CLUX_NODE_STMT_TYPE: {
    /* L 批：类型别名在定义点登记（源码序）。非泛型急切求值（体内
       `var x: Foo` 引用局部别名须先行入库）；泛型走模板；类型位置
       装饰器 eval-only（§8.13 P16，与模块级同构）。 */
    node_t *name = stmt_type_node_get_name(stmt);
    if (stmt_type_node_get_generics(stmt)) {
      check_define_template(sema, name, stmt, 0);
    } else {
      clux_type_t *type =
          check_type_eval(sema, stmt_type_node_get_value(stmt), 0);
      for (size_t didx = 0; didx < stmt_type_node_get_decorator_count(stmt);
           didx++) {
        check_decorator(sema, stmt_type_node_get_decorator(stmt, didx), NULL);
      }
      check_define_type_name(sema, name, type, 0);
    }
    return;
  }
  case CLUX_NODE_STMT_STRUCT:
  case CLUX_NODE_STMT_ENUM:
  case CLUX_NODE_STMT_UNION:
  case CLUX_NODE_STMT_BITFIELD:
  case CLUX_NODE_STMT_INTERFACE: {
    /* L 批（US202611280001）：块级预扫描废除——局部类型族语句在定义
       点登记（源码序；泛型走模板，§8.14 P17 同模块级）。§8.12 P15：
       顶层装饰器 eval-only（exec 同构丢弃类型改写，仅求值表达式）。 */
    switch (node_get_kind(stmt)) {
    case CLUX_NODE_STMT_STRUCT: {
      node_t *decl = stmt_struct_node_get_struct_decl(stmt);
      node_t *name = decl ? struct_decl_node_get_name(decl) : NULL;
      if (decl && struct_decl_node_get_generics(decl)) {
        check_define_template(sema, name, stmt, 0);
      } else {
        check_define_type_name(sema, name, check_build_struct(sema, stmt), 0);
      }
      for (size_t didx = 0; didx < stmt_struct_node_get_decorator_count(stmt);
           didx++) {
        check_decorator(sema, stmt_struct_node_get_decorator(stmt, didx), NULL);
      }
      break;
    }
    case CLUX_NODE_STMT_ENUM: {
      node_t *decl = stmt_enum_node_get_enum_decl(stmt);
      node_t *name = decl ? enum_decl_node_get_name(decl) : NULL;
      check_define_type_name(sema, name, check_build_enum(sema, stmt), 0);
      for (size_t didx = 0; didx < stmt_enum_node_get_decorator_count(stmt);
           didx++) {
        check_decorator(sema, stmt_enum_node_get_decorator(stmt, didx), NULL);
      }
      break;
    }
    case CLUX_NODE_STMT_UNION: {
      node_t *decl = stmt_union_node_get_union_decl(stmt);
      node_t *name = decl ? union_node_get_name(decl) : NULL;
      if (decl && union_node_get_generics(decl)) {
        check_define_template(sema, name, stmt, 0);
      } else {
        check_define_type_name(sema, name, check_build_union(sema, stmt), 0);
      }
      for (size_t didx = 0; didx < stmt_union_node_get_decorator_count(stmt);
           didx++) {
        check_decorator(sema, stmt_union_node_get_decorator(stmt, didx), NULL);
      }
      break;
    }
    case CLUX_NODE_STMT_BITFIELD: {
      node_t *decl = stmt_bitfield_node_get_bitfield_decl(stmt);
      node_t *name = decl ? bitfield_decl_node_get_name(decl) : NULL;
      check_define_type_name(sema, name, check_build_bitfield(sema, stmt), 0);
      for (size_t didx = 0; didx < stmt_bitfield_node_get_decorator_count(stmt);
           didx++) {
        check_decorator(
            sema, stmt_bitfield_node_get_decorator(stmt, didx), NULL);
      }
      break;
    }
    default: { /* STMT_INTERFACE */
      node_t *decl = stmt_interface_node_get_interface_decl(stmt);
      node_t *name = decl ? interface_decl_node_get_name(decl) : NULL;
      if (decl && interface_decl_node_get_generics(decl)) {
        check_define_template(sema, name, stmt, 0);
      } else {
        check_define_type_name(
            sema, name, check_build_interface(sema, stmt), 0);
      }
      for (size_t didx = 0;
           didx < stmt_interface_node_get_decorator_count(stmt);
           didx++) {
        check_decorator(
            sema, stmt_interface_node_get_decorator(stmt, didx), NULL);
      }
      break;
    }
    }
    return;
  }
  default:
    return; /* import/extern/test/comptime 块等跳过 */
  }
}

clux_value_t *check_expr(clux_sema_t *sema, node_t *node) {
  if (!node) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  switch (node_get_kind(node)) {
  case CLUX_NODE_SYMBOL:
  case CLUX_NODE_SOURCE_TEXT:
    return NULL; /* 运算符/源码片段叶子，不是可求值表达式 */
  case CLUX_NODE_LITERAL_IDENTIFIER:
    return check_lookup_value(sema, node);
  case CLUX_NODE_LITERAL_NUMERIC:
  case CLUX_NODE_LITERAL_STRING:
  case CLUX_NODE_LITERAL_CHARACTER:
  case CLUX_NODE_LITERAL_BOOLEAN:
    return check_literal_value(sema, node);
  case CLUX_NODE_LITERAL_UNDEFINED:
    return NULL; /* TDZ：类型由声明标注决定（§4.1） */
  case CLUX_NODE_EXPR_GROUP:
    return check_expr(sema, group_node_get_expr(node));
  case CLUX_NODE_EXPR_TUPLE: {
    /* 值位置元组（§8.5）：逐元素影子检查后聚合类型产影子——var 推断
       bind、dispose 登记与推断显式化均经类型表消费该结果。元素真
       error 透传；元素不可演算（NULL/opaque）整体降级 NULL 防级联。 */
    size_t count = tuple_node_get_elem_count(node);
    clux_type_t **elems =
        count ? allocator_alloc(allocator, count * sizeof(clux_type_t *))
              : NULL;
    clux_value_t *result = NULL;
    int ok = 1;
    for (size_t idx = 0; idx < count; idx++) {
      clux_value_t *elem = check_expr(sema, tuple_node_get_elem(node, idx));
      if (check_is_real_error(elem)) {
        result = elem;
        ok = 0;
        break;
      }
      if (!elem || check_is_opaque_value(elem)) {
        ok = 0;
        break;
      }
      elems[idx] = clux_value_get_type(elem);
    }
    if (ok) {
      clux_type_t *type = clux_context_get_tuple_type(ctx, elems, count);
      result = type ? clux_context_create_shadow_value(ctx, type) : NULL;
      /* 类型结果表锚点：元组根节点记录聚合类型（§4.17 P3 return 槽
         $ret 物化的类型来源——锚点缺失时 materialize_return 保守跳过
         物化+析构，已捕获的 $tmp 泄漏）。 */
      if (result) {
        sema_record_node_type(sema, node, check_value_bind_type(result));
      }
    }
    allocator_free(allocator, (void **)&elems);
    return result;
  }
  case CLUX_NODE_EXPR_BINARY: {
    node_t *symbol = binary_node_get_symbol(node);
    char *op = check_name_of(allocator, symbol);
    if (!op) {
      return NULL;
    }
    node_t *left = binary_node_get_left(node);
    node_t *right = binary_node_get_right(node);
    clux_value_t *result = NULL;
    if (left == NULL) {
      /* 无左操作数：前缀一元（+ - ~ !）或类型前缀表达式
         （*T/[]T/[N]T/?T/const/volatile——后者按类型求值产 type value）。 */
      clux_prefix_op_t pop;
      if (check_prefix_op_text(op, &pop)) {
        result = check_prefix_value(sema, right, pop);
      } else {
        clux_type_t *type = check_type_eval(sema, node, 1);
        if (type) {
          result = clux_context_create_type_value(
              ctx, type, NULL, node_get_location(node));
        }
      }
    } else if (strcmp(op, ".") == 0) {
      clux_value_t *value = check_expr(sema, left);
      /* M2-7b 批 28：`.` 左操作数类型登记（.!/== 先例同模式）——
         mount 据此判别接收者通道（PTR/OUT 链渲 `->`、其余渲 `.`，
         批 24a 判据曾因该分支不登记而全管线 miss：单测是手工模拟
         回填，conformance 探针实证 322 个 dot member 全 NULL）。 */
      sema_record_node_type(sema,
                            left,
                            value && !check_is_real_error(value)
                                ? check_value_bind_type(value)
                                : NULL);
      if (check_is_real_error(value)) {
        result = value;
      } else {
        result = check_field_value(sema, value, right);
      }
    } else if (strcmp(op, "::") == 0) {
      /* T1.7 跨模块符号解析：left 名命中模块表（本地遮蔽优先）时走
         exports 门禁取值，拦截在 check_expr(left) 之前（否则报
         "undefined name"）；否则维持类型静态成员通道。 */
      clux_module_t *module = check_module_of_name(sema, left);
      if (module) {
        result = check_module_member_value(sema, module, right);
      } else {
        clux_value_t *value = check_expr(sema, left);
        if (check_is_real_error(value)) {
          result = value;
        } else {
          /* #546 batch 2 anchor: `::` left name leaf registers the
             described type (type value raw deref — check_member_value
             same protocol) rather than the TYPE type itself. mount
             consumes this to solidify static method calls
             (C::m → plain call, receiver not prepended). */
          if (value &&
              clux_type_get_kind(clux_value_get_type(value)) ==
                  CLUX_TYPE_TYPE) {
            clux_type_t *described =
                *(clux_type_t **)clux_value_get_raw(value, 0);
            sema_record_node_type(sema, left, described);
          }
          result = check_member_value(sema, value, right);
        }
      }
    } else if (strcmp(op, "as") == 0) {
      clux_value_t *value = check_expr(sema, left);
      if (check_is_real_error(value)) {
        result = value;
      } else {
        result = check_cast_value(sema, value, right, node);
      }
    } else if (strcmp(op, "is") == 0) {
      /* is 成员判定（§5.7）：引擎通道 shadow 感知——union 影子产 bool
         影子、非 union 产真 error。右侧是成员名叶子，不解析为表达式。 */
      clux_value_t *value = check_expr(sema, left);
      if (check_is_real_error(value)) {
        result = value;
      } else if (!check_is_name_form(right)) {
        result = NULL;
      } else {
        char *member = check_name_of(allocator, right);
        result = member ? clux_context_is_member(
                              ctx, value, member, node_get_location(right))
                        : NULL;
        allocator_free(allocator, (void **)&member);
      }
    } else if (right == NULL &&
               (strcmp(op, ".&") == 0 || strcmp(op, ".*") == 0 ||
                strcmp(op, ".!") == 0)) {
      /* 后缀一元（§5.12/§5.13）：取址 / 解引用 / 断言取 optional 载荷。
         引擎通道 shadow 感知——影子操作数产出对应类型影子、非法操作数
         产真 error，与运行期执行语义同构。
         M1-4 取址豁免（规则 5 覆盖②）：`.&` 操作数是名字根成员链
         （x / x.a / x.a.b）时链根名字不算 DFA 读消费（地址转交非值
         读取）；调用等非名字根形态不豁免。求值窗口内保存恢复标志，
         嵌套不泄漏。 */
      int is_addr_of = strcmp(op, ".&") == 0;
      node_t *chain_root = is_addr_of ? check_name_chain_root(left) : NULL;
      int saved_exempt = sema->addr_of_exempt;
      if (chain_root) {
        sema->addr_of_exempt = 1;
      }
      clux_value_t *value = check_expr(sema, left);
      sema->addr_of_exempt = saved_exempt;
      if (check_is_real_error(value)) {
        result = value;
      } else if (is_addr_of) {
        result = clux_context_ref(ctx, value, node_get_location(node));
        /* M1-4 qualifier 传播（规则 5 覆盖①）：链根是 out 绑定时取址
           产物升级 *out <字段类型>——静态契约沿成员访问递归传导，读
           检查独立生效（两轴正交）。
           M2-1 隐式 TDZ 改写门（规则 9）：实参位 *out 形参借用槽命中
           （addr_of_out_slot）且 ptr base 与槽 base 判等时同样升级——
           判等双方同为 *out T 自然通过，规则 10 严格性在 check_call_value
           零改动维持（非 TDZ / base 不等不升级，类型错照报）。
           M2-4（规则 12 const 变体）：槽 base 带 const 时按剥除后比对
           放行——*out const T 的 const 属出生锁定契约，TDZ 实参地址
           转交合法；命中产物直接借用槽类型（保留完整限定链，重建
           out_ptr_type 会丢 const）。 */
        if (result && !check_is_real_error(result)) {
          clux_type_t *field =
              clux_type_get_ptr_base(clux_value_get_type(result));
          clux_type_t *upgrade_type =
              check_dfa_root_is_out(sema, chain_root) && field
                  ? clux_type_get_out_ptr_type(field)
                  : NULL;
          if (!upgrade_type && field && sema->addr_of_out_slot) {
            clux_type_t *slot_base =
                clux_type_get_ptr_base(sema->addr_of_out_slot);
            int hit = slot_base && clux_type_equal(field, slot_base);
            if (!hit && slot_base && clux_type_is_const(slot_base)) {
              hit = clux_type_equal(field, clux_type_unwrap(slot_base));
            }
            if (hit) {
              upgrade_type = sema->addr_of_out_slot;
            }
          }
          if (upgrade_type) {
            result = clux_context_create_shadow_value(ctx, upgrade_type);
          }
        }
      } else if (strcmp(op, ".*") == 0) {
        /* #546 批 4 T4.2：`.*` 操作数类型登记（批 20 `.!` 同模式）——
           mount 据此判 left 是否 class 形态并整节点固化 __deref__ 调用
           （__deref__/__const_deref__ const 矩阵）。操作数可能是无锚
           点形态（名字叶），必须在检查点显式记录。 */
        sema_record_node_type(sema,
                              left,
                              value && !check_is_real_error(value)
                                  ? check_value_bind_type(value)
                                  : NULL);
        result = clux_context_deref(ctx, value, node_get_location(node));
        if ((!result || check_is_real_error(result)) &&
            !check_is_real_error(value)) {
          clux_value_t *magic =
              check_magic_deref_once(sema, value, node_get_location(node));
          if (magic) {
            result = magic;
          }
        }
      } else {
        /* M2-7b 批 20：`.!` 操作数类型登记（#len/#take 同模式）——
           mount 据此把后缀糖改写为 #take 内建并回填 TYPE 槽判别通道
           （?T base 尾星零开销 $ptr / 其余 $opt）。操作数可能是无锚点
           形态（binary "." 成员访问分支不登记），必须在检查点显式记录。 */
        sema_record_node_type(sema, left, check_value_bind_type(value));
        result = clux_context_take(ctx, value, node_get_location(node));
      }
    } else if (strcmp(op, "&&") == 0 || strcmp(op, "||") == 0) {
      clux_value_t *lvalue = check_expr(sema, left);
      /* P10：短路右侧可能不执行——赋值不提升（读取照常检查）。 */
      size_t rhs_size = 0;
      int *rhs_flags =
          sema->dfa_frames ? check_dfa_snapshot(sema, &rhs_size) : NULL;
      clux_value_t *rvalue = check_expr(sema, right);
      check_dfa_restore(sema, rhs_flags, rhs_size);
      if (check_is_real_error(lvalue)) {
        result = lvalue;
      } else if (check_is_real_error(rvalue)) {
        result = rvalue;
      } else {
        result = check_logic_value(sema, lvalue, rvalue, op, node);
      }
    } else {
      clux_binary_op_t bop;
      if (check_binary_op_text(op, &bop)) {
        clux_value_t *lvalue = check_expr(sema, left);
        clux_value_t *rvalue = check_expr(sema, right);
        /* 类型结果表锚点：二元两操作数（M2-7b 批 22 str_eq 依据 left；
           #546 批 1 magic 固化依据 left/right——self/rhs 传参形态按
           PTR 判定，覆盖 15 op 全集）。操作数可能是无锚点形态（成员
           访问等），必须在检查点显式记录（.! 先例）。 */
        sema_record_node_type(sema,
                              left,
                              lvalue && !check_is_real_error(lvalue)
                                  ? check_value_bind_type(lvalue)
                                  : NULL);
        sema_record_node_type(sema,
                              right,
                              rvalue && !check_is_real_error(rvalue)
                                  ? check_value_bind_type(rvalue)
                                  : NULL);
        if (check_is_real_error(lvalue)) {
          result = lvalue;
        } else if (check_is_real_error(rvalue)) {
          result = rvalue;
        } else {
          result = check_binary_value(sema, lvalue, rvalue, bop, node);
        }
      }
      /* 未知运算符：parser 容错产物，静默放行 */
    }
    allocator_free(allocator, (void **)&op);
    return result;
  }
  case CLUX_NODE_EXPR_TERNARY: {
    node_t *cond_node = ternary_node_get_condition(node);
    clux_value_t *cond = check_expr(sema, cond_node);
    /* P9：条件须 bool（与 exec/expr.c 的运行期判定同构、消息一致）。
       不可演算降级。 */
    if (cond && !check_is_real_error(cond) && !check_is_opaque_value(cond) &&
        clux_type_get_kind(clux_value_get_type(cond)) != CLUX_TYPE_BOOL) {
      const char *type_name = clux_type_get_name(clux_value_get_type(cond));
      clux_context_diag(ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(cond_node),
                        "type '%s' does not support operator '?:'",
                        type_name ? type_name : "<unknown>");
    }
    /* P10：两臂均可能不执行——赋值不提升（读取照常检查）。 */
    size_t then_size = 0;
    int *then_flags =
        sema->dfa_frames ? check_dfa_snapshot(sema, &then_size) : NULL;
    clux_value_t *then_value = check_expr(sema, ternary_node_get_then(node));
    check_dfa_restore(sema, then_flags, then_size);
    size_t else_size = 0;
    int *else_flags =
        sema->dfa_frames ? check_dfa_snapshot(sema, &else_size) : NULL;
    clux_value_t *else_value = check_expr(sema, ternary_node_get_else(node));
    check_dfa_restore(sema, else_flags, else_size);
    if (check_is_real_error(cond)) {
      return cond;
    }
    if (check_is_real_error(then_value)) {
      return then_value;
    }
    if (check_is_real_error(else_value)) {
      return else_value;
    }
    /* 两支类型一致时结果是该类型，否则降级（P8 不做合并）。 */
    if (then_value && else_value &&
        clux_type_equal(clux_value_get_type(then_value),
                        clux_value_get_type(else_value)) &&
        !check_is_opaque_value(then_value)) {
      return clux_context_create_shadow_value(ctx,
                                              clux_value_get_type(then_value));
    }
    return NULL;
  }
  case CLUX_NODE_EXPR_ASSIGN: {
    /* '_' 丢弃绑定：纯 '=' 只演算右侧（副作用检查保留），目标不演算、
       不登记 DFA，表达式无值（不可读取；STMT_EXPR 丢弃判据据此放行）。
       复合赋值读取 '_' 即报错。 */
    if (check_is_discard_name(sema, assign_node_get_left(node))) {
      if (!location_is(node_get_location(assign_node_get_symbol(node)), "=")) {
        clux_context_diag(sema->ctx,
                          CLUX_DIAG_ERROR,
                          node_get_location(assign_node_get_left(node)),
                          "cannot read discard binding '_'");
        return NULL;
      }
      clux_value_t *discard = check_expr(sema, assign_node_get_value(node));
      if (check_is_real_error(discard)) {
        return discard;
      }
      return NULL;
    }
    /* 双侧求值（左值形态错误照常传播）。P9：赋值兼容——目标可演算且
       值可演算时走 safe_cast 判定（与运行期 assign 同一通道），不兼容
       产真 error 沿表达式上抛（stmt 边界转 diag）。P10：左操作数
       name-form 时先置位再求值（赋值目标不是消费点）。 */
    /* P10（const 补）：TDZ 探针须在置位前捕获——const 静态检查的首赋值
       豁免依赖"未赋"状态，check_dfa_assign_target 会先置位。 */
    int target_tdz =
        check_dfa_target_is_unassigned(sema, assign_node_get_left(node));
    check_dfa_assign_target(sema, assign_node_get_left(node));
    clux_value_t *target = check_expr(sema, assign_node_get_left(node));
    clux_value_t *value = check_expr(sema, assign_node_get_value(node));
    if (check_is_real_error(target)) {
      return target;
    }
    if (check_is_real_error(value)) {
      return value;
    }
    /* 类型结果表锚点：赋值双操作数（#546 批 4 T4.2）——mount 据此把带
       __assign__ 的非 const class 目标整节点固化（left 判 CLASS/const、
       rhs 判 PTR 传参形态）。操作数可能是无锚点形态（名字叶），必须在
       检查点显式记录（批 1 二元登记同模式）。 */
    sema_record_node_type(sema,
                          assign_node_get_left(node),
                          target && !check_is_real_error(target)
                              ? check_value_bind_type(target)
                              : NULL);
    sema_record_node_type(sema,
                          assign_node_get_value(node),
                          value && !check_is_real_error(value)
                              ? check_value_bind_type(value)
                              : NULL);
    if (target &&
        location_is(node_get_location(assign_node_get_symbol(node)), "=")) {
      /* __assign__ 魔法回退影子验签（§3.15.2）：带钩子的 struct 目标改由
         钩子定义赋值语义；链断（无钩子/非 struct/const）走原 safe_cast
         判定。复合赋值不经此处（运算回退在 binary/once 通道）。 */
      clux_value_t *hook = check_magic_assign_once(sema, target, value, node);
      if (hook) {
        return hook; /* 成功产 value / 硬错误，二者都终结表达式 */
      }
    }
    if (target) {
      clux_value_t *gap =
          check_safe_cast_gap(sema, value, clux_value_get_type(target));
      if (gap) {
        return gap;
      }
    }
    /* const 静态拒绝（与运行期 context_assign 同语义同文案，顺序同样在
       safe_cast 之后）：目标限定链含 const 即拒写入（volatile 放行由
       is_const 只认 const 限定自然涵盖）；TDZ 首赋值豁免；opaque 降级。
       纯 '=' 与复合赋值同拒（运行期两路都经 context_assign）。M2-4：
       out 出生豁免——p.*（*out const T 形参整体履行）跳过本拒绝，时序
       由 flowcheck out_const 帧门裁决（探针经条件短路仅在拒点求值）。 */
    if (target && !target_tdz && !check_is_opaque_value(target) &&
        clux_type_is_const(clux_value_get_type(target)) &&
        !check_assign_target_is_out_deref(sema, assign_node_get_left(node))) {
      clux_type_t *target_type = clux_value_get_type(target);
      const char *target_name = clux_type_get_name(target_type);
      return clux_context_create_error_message(sema->ctx,
                                               node_get_location(node),
                                               "cannot assign to a value of "
                                               "type '%s'",
                                               target_name ? target_name
                                                           : "<unknown>");
    }
    return value;
  }
  case CLUX_NODE_EXPR_SUBSCRIPT: {
    if (check_is_generic_use(sema, node)) {
      return NULL; /* 泛型实例使用点：args 是类型实参 */
    }
    clux_value_t *base = check_expr(sema, subscript_node_get_base(node));
    size_t count = subscript_node_get_arg_count(node);
    clux_value_t **args =
        count ? allocator_alloc(allocator, count * sizeof(clux_value_t *))
              : NULL;
    for (size_t idx = 0; idx < count; idx++) {
      args[idx] = check_expr(sema, subscript_node_get_arg(node, idx));
    }
    clux_value_t *result = NULL;
    if (check_is_real_error(base)) {
      result = base;
    } else {
      for (size_t idx = 0; idx < count; idx++) {
        if (check_is_real_error(args[idx])) {
          result = args[idx];
          break;
        }
      }
    }
    /* 类型结果表锚点：base 节点（M2-7b 批 22 mount 下标判别通道回填
       依据——ARRAY 填 $arr / SLICE 填 $slice）。成员访问等 base 节点
       自身无锚点（binary "." 分支不登记），必须在检查点显式记录
       （.! / #len 同先例）。 */
    sema_record_node_type(sema,
                          subscript_node_get_base(node),
                          base && !check_is_real_error(base)
                              ? check_value_bind_type(base)
                              : NULL);
    if (!result && base && count == 1 && args[0] &&
        !check_is_opaque_value(base) && !check_is_opaque_value(args[0])) {
      /* 单实参值形态：数组/切片下标（引擎 index 槽位，shadow 演算）；
         miss 时按 §3.15.4 走 __index__ 魔法方法链影子回退（内建语义
         优先，链断保留原下标错误）。多实参/类型值 base 是实例化/类型
         构造形态，降级。 */
      result = clux_context_index(ctx, base, args[0], node_get_location(node));
      if ((!result || check_is_real_error(result)) &&
          !check_is_real_error(base)) {
        clux_value_t *view = check_magic_index_once(
            sema, base, args[0], node_get_location(node));
        if (view && !check_is_real_error(view)) {
          result = view;
        } else if (view) {
          result = view; /* 链上硬错误优先传播 */
        }
      }
    }
    allocator_free(allocator, (void **)&args);
    return result;
  }
  case CLUX_NODE_EXPR_SLICE: {
    clux_value_t *base = check_expr(sema, slice_node_get_base(node));
    clux_value_t *lo = check_expr(sema, slice_node_get_lo(node));
    clux_value_t *hi = check_expr(sema, slice_node_get_hi(node));
    /* 类型结果表锚点：base 节点（M2-7b 批 29 mount 切片判别通道回填
       依据——ARRAY 填 $arr / SLICE 填 $slice）。成员访问等 base 节点
       自身无锚点（binary "." 分支不登记），必须在检查点显式记录
       （镜像批 22 下标先例）。 */
    sema_record_node_type(sema,
                          slice_node_get_base(node),
                          base && !check_is_real_error(base)
                              ? check_value_bind_type(base)
                              : NULL);
    if (check_is_real_error(base)) {
      return base;
    }
    if (check_is_real_error(lo)) {
      return lo;
    }
    if (check_is_real_error(hi)) {
      return hi;
    }
    if (!base || check_is_opaque_value(base)) {
      return NULL;
    }
    if ((lo && check_is_opaque_value(lo)) ||
        (hi && check_is_opaque_value(hi))) {
      return NULL;
    }
    /* 切片：单实参值形态（引擎 slice 槽位，shadow 演算）；miss 时按
       §3.15.4 走 __slice__ 魔法方法影子回退（内建语义优先，缺省边界
       在回退通道内补全，链断保留原切片错误）。 */
    clux_value_t *result =
        clux_context_slice(ctx, base, lo, hi, node_get_location(node));
    if ((!result || check_is_real_error(result)) &&
        !check_is_real_error(base)) {
      clux_value_t *view =
          check_magic_slice_once(sema, base, lo, hi, node_get_location(node));
      if (view && !check_is_real_error(view)) {
        result = view;
      } else if (view) {
        result = view; /* 链上硬错误优先传播 */
      }
    }
    /* 类型结果表锚点（M2-7b 批 15）：切片产出类型供 mount 显式化 TYPE 槽
       （STMT_VAR 同规则，T7b 显式化协议扩展）。 */
    if (result && !check_is_real_error(result)) {
      sema_record_node_type(sema, node, check_value_bind_type(result));
    }
    return result;
  }
  case CLUX_NODE_EXPR_CALL: {
    node_t *callee_node = call_node_get_callee(node);
    /* 方法调用糖（obj.m(args) 的 "." callee）走专属通道：receiver 前置
       首参 + 方法名单查找（exec_member_call 同构）。 */
    if (callee_node && node_get_kind(callee_node) == CLUX_NODE_EXPR_BINARY &&
        location_is(node_get_location(binary_node_get_symbol(callee_node)),
                    ".")) {
      clux_value_t *member_result = check_member_call_value(sema, node);
      /* 类型结果表锚点：方法调用产出类型（§4.17 P3 临时根判定，
         与下方 call_done 处的普通调用同规则）。 */
      if (member_result && !check_is_real_error(member_result)) {
        sema_record_node_type(sema, node, check_value_bind_type(member_result));
      }
      return member_result;
    }
    clux_value_t *callee = check_expr(sema, callee_node);
    /* 类型结果表锚点（M2-7b 批 30）：callee 节点类型供 mount __call__
       调用值固化判别（callee 为 CLASS 值，指针形态取 base，改写为
       "C.__call__" 全局方法调用）。name-form callee 走 check_lookup_value
       无登记副作用，必须在检查点显式记录（镜像批 22 下标/批 29 切片显式
       登记先例）；其余 callee 形态此处覆写为同值，幂等无害。 */
    if (callee && !check_is_real_error(callee)) {
      sema_record_node_type(sema, callee_node, check_value_bind_type(callee));
    }
    size_t argc = call_node_get_arg_count(node);
    /* 批F-3（#402）：实参站到位目标位（raii args plan construct_hit 退化
       面）——callee 形态门控镜像 raii（$defer$ 协议调用跳过；member call
       早退不设、闭包实例 "$callee" 形态走 member 通道自身实参站）。 */
    clux_type_t *call_ftype =
        callee && !check_is_real_error(callee) &&
                clux_type_get_kind(clux_value_get_type(callee)) ==
                    CLUX_TYPE_FUNC
            ? clux_value_get_type(callee)
            : NULL;
    if (call_ftype && check_is_name_form(callee_node)) {
      char *cname = check_name_of(allocator, callee_node);
      if (cname && strncmp(cname, "$defer$", 7) == 0) {
        call_ftype = NULL; /* desugar defer 退出点协议调用：不设目标位 */
      }
      allocator_free(allocator, (void **)&cname);
    } else {
      call_ftype = NULL; /* 仅名字形态直调与 raii 退化面同构 */
    }
    clux_value_t **argv =
        argc ? allocator_alloc(allocator, argc * sizeof(clux_value_t *)) : NULL;
    for (size_t idx = 0; idx < argc; idx++) {
      node_t *arg_node = call_node_get_arg(node, idx);
      clux_type_t *param = call_ftype && idx < clux_func_param_count(call_ftype)
                               ? clux_func_get_param(call_ftype, idx)
                               : NULL;
      if (param && arg_node &&
          node_get_kind(arg_node) == CLUX_NODE_EXPR_CONSTRUCT) {
        sema->construct_slot_target = param;
      }
      /* M2-1 改写门探针先于签名清除（规则 9）：check_out_signature_clear
         会置位整体条目，晚调用探不到隐式 TDZ 态。命中即借用形参类型，
         `.&` 检查点据此升级产物，check_expr 后即清。 */
      sema->addr_of_out_slot =
          check_implicit_tdz_out_slot(sema, param, arg_node);
      /* C-3 签名清除（规则9）：*out 形参的 TDZ 目标实参在演算前清除
         DFA 登记——取址/委托两轨，时序即解法。 */
      check_out_signature_clear(sema, param, arg_node);
      argv[idx] = check_expr(sema, arg_node);
      sema->construct_slot_target = NULL; /* 捕获即清——逐实参独立判位 */
      sema->addr_of_out_slot = NULL;      /* 同款逐实参独立判位 */
    }
    /* 错误全收集后按序传播：callee 先于实参。 */
    clux_value_t *result = NULL;
    if (check_is_real_error(callee)) {
      result = callee;
    } else {
      for (size_t idx = 0; idx < argc; idx++) {
        if (check_is_real_error(argv[idx])) {
          result = argv[idx];
          break;
        }
      }
    }
    if (!result) {
      for (size_t idx = 0; idx < argc; idx++) {
        node_t *arg_node = call_node_get_arg(node, idx);
        if (arg_node && node_get_kind(arg_node) == CLUX_NODE_EXPR_REST) {
          result = NULL; /* 参数包实参降级（P8） */
          goto call_done;
        }
      }
      /* __call__ 调用魔法优先分流：struct callee 命中则整调按钩子签名
         交验；降级 NULL 走普通调用通道（struct callee 非 FUNC 在彼处
         沉默，诊断不重复）。 */
      result = check_magic_call_value(sema, node, callee, argv, argc);
      if (!result) {
        result = check_call_value(sema, node, callee, argv, argc);
      }
    }
  call_done:
    /* 类型结果表锚点：CALL 返回类型（§4.17 P3 clone 期临时根判定按
       此处登记类型做生命周期判定，raii 侧 raii_type_needs_dispose）。 */
    if (result && !check_is_real_error(result)) {
      sema_record_node_type(sema, node, check_value_bind_type(result));
    }
    allocator_free(allocator, (void **)&argv);
    return result;
  }
  case CLUX_NODE_EXPR_BUILTIN: {
    /* §4.17 #dispose 单实参：实参演算类型登记进类型结果表——emit
       脱糖改写 $dispose$T 时按实参节点取 T。 */
    int is_dispose = 0;
    /* M2-7b 批 16：is_none/take 实参 0 类型登记（dispose 同先例）——
       mount 据此回填 EXPR_BUILTIN TYPE 槽判别通道合成叶（$ptr/$opt）。 */
    int is_channel_builtin = 0;
    /* M2-7b 批 19：#len 实参 0 类型登记（is_none/take 同模式）——mount
       据此回填 EXPR_BUILTIN TYPE 槽判别通道（$slice/$str/类 __len__ 方法
       id）。成员访问等实参节点自身无锚点（binary "." 分支不登记），必须
       在 builtin 检查点显式记录。 */
    int is_len_builtin = 0;
    clux_value_t *first = NULL;
    if (builtin_node_get_arg_count(node) == 1) {
      char *bname = check_name_of(allocator, builtin_node_get_name(node));
      is_dispose = bname && strcmp(bname, "dispose") == 0;
      is_channel_builtin = bname && (strcmp(bname, "is_none") == 0 ||
                                     strcmp(bname, "take") == 0);
      is_len_builtin = bname && strcmp(bname, "len") == 0;
      allocator_free(allocator, (void **)&bname);
    }
    for (size_t idx = 0; idx < builtin_node_get_arg_count(node); idx++) {
      node_t *arg_node = builtin_node_get_arg(node, idx);
      clux_value_t *arg = check_expr(sema, arg_node);
      if (check_is_real_error(arg)) {
        return arg;
      }
      if (idx == 0) {
        first = arg;
      }
      if ((is_dispose || is_channel_builtin || is_len_builtin) && idx == 0) {
        sema_record_node_type(
            sema, builtin_node_get_arg(node, 0), check_value_bind_type(arg));
      }
    }
    /* §4.17 P1.5：optional 族内建的影子层类型规则（"P9+ 按名字接入"的
       首批）——#some(T,v)/#none(T) 产 ?T 影子（载荷类型走类型求值通道，
       arg0 是类型位置实体）；#take(?T)（`.!` 糖同通道）产载荷 T 影子、
       #is_none 产 bool 影子，二者直接复用引擎 shadow 感知原语，非
       optional 实参演算为真 error（消息与运行期同构）。RAII 合成体
       $dispose$T(#take(self.*).&) 过检查通道依赖 #take 的影子产出，
       缺失会被 DFA 误判 use before assignment。实参不可演算时按既有
       占位策略降级 NULL，不硬报。 */
    char *bname = check_name_of(allocator, builtin_node_get_name(node));
    clux_value_t *result = NULL;
    size_t argc = builtin_node_get_arg_count(node);
    if (bname && strcmp(bname, "some") == 0 && argc == 2) {
      clux_type_t *base =
          check_type_eval(sema, builtin_node_get_arg(node, 0), 0);
      if (base) {
        result = clux_context_create_shadow_value(
            ctx, clux_context_get_optional_type(ctx, base));
      }
    } else if (bname && strcmp(bname, "none") == 0 && argc == 1) {
      clux_type_t *base =
          check_type_eval(sema, builtin_node_get_arg(node, 0), 0);
      if (base) {
        result = clux_context_create_shadow_value(
            ctx, clux_context_get_optional_type(ctx, base));
      }
    } else if (bname && strcmp(bname, "take") == 0 && argc == 1 && first) {
      result = clux_context_take(ctx, first, node_get_location(node));
    } else if (bname && strcmp(bname, "is_none") == 0 && argc == 1 && first) {
      result = clux_context_is_none(ctx, first, node_get_location(node));
    } else if (bname && strcmp(bname, "len") == 0 && argc == 1) {
      /* §3.15.2 #len(a)：内建语义优先（slice/array/str 产 usize 影子），
         struct 带 __len__ 走钩子签名交验产 rtype 影子；不可演算降级
         NULL 不硬报（与 exec_expr_builtin 的 "len" 分支同构）。 */
      result = check_len_value(sema, node, first);
    }
    /* #out 内建已删除（US202612150001 R3）：此处不再有 "out" 影子分支，
       残余 '#out' 到达时产 NULL 走 unknown 诊断（exec 同构）。 */
    allocator_free(allocator, (void **)&bname);
    return result;
  }
  case CLUX_NODE_EXPR_CONSTRUCT: {
    /* 批F-2：捕获 var VALUE 槽标志后即清——只有第一层构造的字段槽享受
       隐式构造放行（精确对齐 raii fields plan 嵌套构造不退化）。 */
    int in_var_value = sema->construct_in_var_value;
    sema->construct_in_var_value = 0;
    clux_type_t *slot_target = sema->construct_slot_target;
    sema->construct_slot_target = NULL; /* 捕获即清——只有第一层可判位 */
    clux_type_t *type = check_type_eval(sema, construct_node_get_type(node), 1);
    check_out_position_gate(sema, construct_node_get_type(node), type);
    clux_value_t *first_error = NULL;
    size_t elem_count = construct_node_get_elem_count(node);
    clux_value_t *values[elem_count ? elem_count : 1];
    for (size_t idx = 0; idx < elem_count; idx++) {
      node_t *elem = construct_node_get_elem(node, idx);
      node_t *value_node =
          elem && node_get_kind(elem) == CLUX_NODE_EXPR_CONSTRUCT_FIELD
              ? construct_field_node_get_value(elem)
              : elem;
      /* 批F-3（#402）：字段槽到位目标位（raii fields plan construct_hit
         退化面）——var VALUE 一层构造（in_var_value && slot_target ==
         type 门控，精确对齐 raii 退化面）的字段值是构造时按字段名查
         field_type 判位，捕获即清。 */
      int field_slot = 0;
      if (in_var_value && slot_target == type && type &&
          clux_type_is_seal(type) &&
          clux_type_get_kind(type) == CLUX_TYPE_STRUCT && elem &&
          node_get_kind(elem) == CLUX_NODE_EXPR_CONSTRUCT_FIELD && value_node &&
          node_get_kind(value_node) == CLUX_NODE_EXPR_CONSTRUCT) {
        node_t *fname = construct_field_node_get_name(elem);
        if (fname) {
          char *fstr = location_get(node_get_location(fname), allocator);
          if (fstr) {
            size_t fcount = clux_struct_field_count(type);
            for (size_t fidx = 0; fidx < fcount; fidx++) {
              const clux_struct_field_t *field =
                  clux_struct_get_field(type, fidx);
              if (field && field->name && strcmp(field->name, fstr) == 0) {
                sema->construct_slot_target = field->type;
                field_slot = 1;
                break;
              }
            }
            allocator_free(allocator, (void **)&fstr);
          }
        }
      }
      clux_value_t *value = check_expr(sema, value_node);
      if (field_slot) {
        sema->construct_slot_target = NULL; /* 捕获即清——逐元素独立判位 */
      }
      values[idx] = value;
      if (check_is_real_error(value) && !first_error) {
        first_error = value;
      }
      /* 类型结果表锚点：构造字段节点记录字段值演算类型。 */
      if (elem && node_get_kind(elem) == CLUX_NODE_EXPR_CONSTRUCT_FIELD) {
        sema_record_node_type(sema, elem, check_value_bind_type(value));
      }
    }
    if (first_error) {
      return first_error;
    }
    /* P9：struct 构造完备性（与 exec/expr.c construct_named_struct 同构、
       消息逐字一致）——全 named 元素：未知字段/重复字段/缺字段/字段值
       safe_cast 兼容；位置元素按 mixed 报（位置构造随 exec 现状）。
       非 struct（union 族等）与未定局类型随 exec 通道，不静态硬报。 */
    if (type && clux_type_is_seal(type) &&
        clux_type_get_kind(type) == CLUX_TYPE_STRUCT) {
      const char *type_name = clux_type_get_name(type);
      type_name = type_name ? type_name : "<anonymous>";
      size_t field_count = clux_struct_field_count(type);
      /* 批F-3 到位位置构造（#402 扩三槽）：T 带指针 self __init__ 且本
         构造是 var/实参/return 槽的到位目标（同类型表指针相等，
         EXPR_CONSTRUCT 一层捕获）→ 位置构造放行（LIFECYCLE_INIT unpack
         /construct_hit 退化面），缺字段循环一并跳过。in_var_value 不
         参与判定（ret/args 槽无 var 上下文），仅保留字段槽 gap 门控
         职责。钩子形参交验后置到 flowcheck（裁决三）。 */
      int init_hooked = check_init_hook_present(type);
      int positional_ok = init_hooked && slot_target == type;
      int construct_rejected = 0; /* #405：钩子拒绝已报明确语义错误，
                                     缺字段二级诊断不再级联。 */
      unsigned char covered[field_count ? field_count : 1];
      memset(covered, 0, sizeof(covered));
      for (size_t idx = 0; idx < elem_count; idx++) {
        node_t *elem = construct_node_get_elem(node, idx);
        if (!elem) {
          continue;
        }
        if (node_get_kind(elem) != CLUX_NODE_EXPR_CONSTRUCT_FIELD) {
          /* 位置元素四态：到位位置放行；钩子存在但非到位位置报到位
             要求；无钩子维持 mixed 报错（随 exec 现状）。 */
          if (positional_ok) {
            continue;
          }
          if (init_hooked) {
            clux_context_diag(ctx,
                              CLUX_DIAG_ERROR,
                              node_get_location(elem),
                              "cannot construct '%s' here: '__init__' "
                              "requires an initialization target",
                              type_name);
            construct_rejected = 1;
            continue;
          }
          clux_context_diag(ctx,
                            CLUX_DIAG_ERROR,
                            node_get_location(elem),
                            "named and positional elements cannot be mixed "
                            "in construction");
          continue;
        }
        if (init_hooked) {
          /* 具名元素与钩子互斥（白皮书 §3.15 L630）：有 __init__ 的
             类型拒绝具名构造——初始化必须经钩子协议到位。 */
          clux_context_diag(ctx,
                            CLUX_DIAG_ERROR,
                            node_get_location(elem),
                            "cannot construct '%s' with named fields: "
                            "'__init__' is present",
                            type_name);
          construct_rejected = 1;
          continue;
        }
        node_t *name_node = construct_field_node_get_name(elem);
        if (!name_node) {
          continue;
        }
        char *name = location_get(node_get_location(name_node), allocator);
        size_t midx = (size_t)-1;
        for (size_t fidx = 0; fidx < field_count; fidx++) {
          const clux_struct_field_t *field = clux_struct_get_field(type, fidx);
          if (field && field->name && strcmp(field->name, name) == 0) {
            midx = fidx;
            break;
          }
        }
        if (midx == (size_t)-1) {
          clux_context_diag(ctx,
                            CLUX_DIAG_ERROR,
                            node_get_location(elem),
                            "type '%s' has no field '%s'",
                            type_name,
                            name);
          allocator_free(allocator, (void **)&name);
          continue;
        }
        if (covered[midx]) {
          clux_context_diag(ctx,
                            CLUX_DIAG_ERROR,
                            node_get_location(elem),
                            "duplicate field '%s' in construction of '%s'",
                            name,
                            type_name);
          allocator_free(allocator, (void **)&name);
          continue;
        }
        /* 字段值兼容：与 construct_write_view 的运行期 safe_cast 同通道
           （复用外层演算结果，不二次求值防双报）。var VALUE 槽一层构造
           的异型字段值命中单参 __init__ 隐式构造（raii fields plan 退化面
           内）免报；其余位置构造不退不放行。 */
        clux_type_t *field_type = clux_struct_get_field(type, midx)->type;
        /* #411：class 字段槽协议（§5.16.5-4 两合法来源——内层位置构造
           经 __init__ / 同类型值经 __init_copy__；字面异型直通报协议错
           并给指引），协议覆盖时跳过 safe_cast gap 防双报。 */
        if (check_class_slot_covered(sema, type, elem, values[idx])) {
          allocator_free(allocator, (void **)&name);
          covered[midx] = 1;
          continue;
        }
        /* values[idx] NULL 守卫：匿名构造字段源（form 4）不可静态演算，
           历史行为即 !value 静默放行（与 var 槽匿名构造同通道）——
           check_implicit_init_hit 只覆盖名字叶源，构造源不在此放行。 */
        clux_value_t *gap =
            (in_var_value && values[idx] &&
             check_implicit_init_hit(field_type,
                                     clux_value_get_type(values[idx]),
                                     construct_field_node_get_value(elem)))
                ? NULL
                : check_safe_cast_gap(sema, values[idx], field_type);
        if (gap) {
          node_t *value_node2 = construct_field_node_get_value(elem);
          check_error_diag(sema, value_node2 ? value_node2 : elem, gap);
        }
        allocator_free(allocator, (void **)&name);
        covered[midx] = 1;
      }
      if (!positional_ok && !construct_rejected) {
        for (size_t fidx = 0; fidx < field_count; fidx++) {
          if (!covered[fidx]) {
            clux_context_diag(ctx,
                              CLUX_DIAG_ERROR,
                              node_get_location(node),
                              "missing field '%s' in construction of '%s'",
                              clux_struct_get_field(type, fidx)->name,
                              type_name);
          }
        }
      }
    }
    /* #411：class 位置构造协议（§5.16.1-2）——具名 .C{args} / 匿名
       var 槽 .{args}（slot_target 捕获）统一按 __init__ 签名交验；
       匿名 struct 槽逐具名元素过 class 字段槽直通拒绝（§5.16.5-4
       匿名面）。struct 具名构造不受影响（上块原样保留）。 */
    if (type && clux_type_is_seal(type) &&
        clux_type_get_kind(type) == CLUX_TYPE_CLASS) {
      check_class_init_protocol(sema, type, node, values, elem_count, 0);
    } else if (!type && slot_target && clux_type_is_seal(slot_target) &&
               clux_type_get_kind(slot_target) == CLUX_TYPE_CLASS) {
      check_class_init_protocol(sema, slot_target, node, values, elem_count, 1);
    } else if (!type && slot_target && clux_type_is_seal(slot_target) &&
               clux_type_get_kind(slot_target) == CLUX_TYPE_STRUCT &&
               in_var_value) {
      for (size_t idx = 0; idx < elem_count; idx++) {
        (void)check_class_slot_covered(
            sema, slot_target, construct_node_get_elem(node, idx), values[idx]);
      }
    }
    if (type && clux_type_is_seal(type)) {
      /* 类型结果表锚点：构造根节点记录构造类型（§4.17 P3 临时根
         判定，字段节点锚点见上方）。 */
      sema_record_node_type(sema, node, type);
      return clux_context_create_shadow_value(ctx, type);
    }
    return NULL; /* 匿名构造（TYPE 槽 NULL）与未定局类型降级 */
  }
  case CLUX_NODE_EXPR_FUNC_DECL: {
    if (func_decl_node_get_generics(node)) {
      return NULL; /* 泛型闭包定义体随实例化通道（P8+） */
    }
    check_func_decl(sema, node); /* 帧 + diag */
    /* 出帧后静默重建签名（捕获查定义点外层作用域现值）作为闭包类型。 */
    clux_type_t *signature = check_func_signature(sema, node, 0);
    return signature ? clux_context_create_shadow_value(ctx, signature) : NULL;
  }
  case CLUX_NODE_EXPR_STRUCT_DECL:
  case CLUX_NODE_EXPR_ENUM_DECL:
  case CLUX_NODE_EXPR_UNION:
  case CLUX_NODE_EXPR_BITFIELD_DECL:
  case CLUX_NODE_EXPR_INTERFACE_DECL:
  case CLUX_NODE_EXPR_FUNC_TYPE:
    /* 声明本体/函数类型在表达式位置：名字归预扫描通道；成员名/捕获名/
       形参名是声明槽，不按引用查，不产出可演算值。 */
    return NULL;
  case CLUX_NODE_EXPR_REST:
    return NULL; /* rest 形态由使用点（调用/形参表）自行降级 */
  default:
    break;
  }
  /* 未覆盖节点：沿用 P7 的名字巡检（只查引用不演算）。 */
  vec_t *children = node_get_children(node);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    clux_value_t *child = check_expr(sema, vec_get(children, idx));
    if (check_is_real_error(child)) {
      return child;
    }
  }
  return NULL;
}

int typecheck_run(clux_sema_t *sema, node_t *tree) {
  if (!sema || !sema->ctx || !tree ||
      node_get_kind(tree) != CLUX_NODE_PROGRAM) {
    return -1;
  }
  /* current scope 须为 module scope（管线入口 pipeline_onion_run 已建 "main"
     模块并 set_current_module）。检查域 = 语义期 交付的固化树顶层：
     §8.7 P11 物化语义在 T4 后换形态——物化实例体拼接 prog 尾后随树
     深克隆固化，当普通声明走同一套 register/函数体/方法体循环（已在
     tops 内）；instance_bodies（T12 修④，语义期 登记）仅供 §8.9 P12
     约束判定 + 失败实例体剔除，此处不追加（防双计）。 */
  allocator_t *allocator = clux_context_get_allocator(sema->ctx);
  vec_t *tops = create_vec(allocator);
  size_t count = program_node_get_stmt_count(tree);
  for (size_t idx = 0; idx < count; idx++) {
    vec_push(tops, program_node_get_stmt(tree, idx));
  }
  count = vec_get_size(tops);
  for (size_t idx = 0; idx < count; idx++) {
    check_module_register(sema, vec_get(tops, idx));
  }
  /* §8.9 P12 约束检查（register 后：interface/struct 类型均已入库）：
     失败实例体从 tops 剔除，后续函数体/方法体/var 循环不再遍历。 */
  check_generic_constraints(sema, tops);
  count = vec_get_size(tops);
  for (size_t idx = 0; idx < count; idx++) {
    node_t *stmt = vec_get(tops, idx);
    if (!stmt || node_get_kind(stmt) != CLUX_NODE_STMT_FUNC) {
      continue;
    }
    node_t *decl = stmt_func_node_get_func_decl(stmt);
    /* L 批：无体 func = 前向声明——签名已由 register 循环登记，体内
       检查随定义到达。 */
    if (decl && !func_decl_node_get_generics(decl) &&
        func_decl_node_get_body(decl)) {
      check_func_decl(sema, decl);
    }
  }
  /* struct 方法体纳入检查通道（与模块级函数体同等待遇）：方法签名已于
     register 循环安装三表（check_struct_install_methods），这里逐个非
     泛型方法走 check_func_decl（帧 + 语句检查 + DFA）；泛型方法随实例
     化通道。方法名归三表（不裸 define），check_func_decl 只登记形参，
     不产生重复登记。class 方法体同构（#418：STMT_CLASS 的
     CLASS_MEMBER 包装内 STMT_FUNC，含 ②d 合成四钩子）。 */
  for (size_t idx = 0; idx < count; idx++) {
    node_t *stmt = vec_get(tops, idx);
    if (!stmt || (node_get_kind(stmt) != CLUX_NODE_STMT_STRUCT &&
                  node_get_kind(stmt) != CLUX_NODE_STMT_CLASS)) {
      continue;
    }
    if (node_get_kind(stmt) == CLUX_NODE_STMT_CLASS) {
      node_t *cdecl = stmt_class_node_get_class_decl(stmt);
      node_t *cbody = cdecl ? class_decl_node_get_body(cdecl) : NULL;
      if (!cbody) {
        continue;
      }
      /* #418：方法体检查期间设置 current_class_type——类内访问私有成员
         （self.x）经可见性门留缝放行（#412 语义：类外才判 private）；
         名字在 register 循环已 define，按名反查类型。检查完恢复 NULL。 */
      node_t *cname = class_decl_node_get_name(cdecl);
      char *class_name =
          cname ? location_get(node_get_location(cname),
                               clux_context_get_allocator(sema->ctx))
                : NULL;
      clux_type_t *saved_class_type = sema->current_class_type;
      sema->current_class_type =
          class_name ? check_type_find(sema, class_name) : NULL;
      if (class_name) {
        allocator_free(clux_context_get_allocator(sema->ctx),
                       (void **)&class_name);
      }
      size_t mcount = class_members_node_get_member_count(cbody);
      for (size_t midx = 0; midx < mcount; midx++) {
        node_t *wrapper = class_members_node_get_member(cbody, midx);
        node_t *member = wrapper ? class_member_node_get_member(wrapper) : NULL;
        if (!member || node_get_kind(member) != CLUX_NODE_STMT_FUNC) {
          continue;
        }
        node_t *func_decl = stmt_func_node_get_func_decl(member);
        if (func_decl && !func_decl_node_get_generics(func_decl)) {
          check_func_decl(sema, func_decl);
        }
      }
      sema->current_class_type = saved_class_type;
      continue;
    }
    node_t *decl = stmt_struct_node_get_struct_decl(stmt);
    node_t *body = decl ? struct_decl_node_get_body(decl) : NULL;
    if (!body) {
      continue;
    }
    vec_t *members = node_get_children(body);
    for (size_t midx = 0; midx < vec_get_size(members); midx++) {
      node_t *member = vec_get(members, midx);
      if (!member || node_get_kind(member) != CLUX_NODE_STMT_FUNC) {
        continue;
      }
      node_t *func_decl = stmt_func_node_get_func_decl(member);
      if (func_decl && !func_decl_node_get_generics(func_decl)) {
        check_func_decl(sema, func_decl);
      }
    }
  }
  /* comptime 常量影子安装（T12 修③消费点限制）：comptime var 定义已由
     语义期 摘除、真值走折叠通道，此处按 const_defs 把名字以物化类型
     shadow 安装进 scope——模块级 var 初始化器中 K.& 的操作数可解析
     定型（ref 产 *T 记入 type_results）。安装时点即消费点限制本体：
     函数/方法体在上方已检查完，体内 K.& 查无此名 → "undefined name"
     （comptime 指针不允许运行期消费，用户裁决 2026-12-01）。 */
  {
    clux_scope_t *scope = clux_context_get_scope(sema->ctx);
    for (size_t cidx = 0; cidx < vec_get_size(sema->const_defs); cidx++) {
      sema_const_def_t *def =
          (sema_const_def_t *)vec_get(sema->const_defs, cidx);
      if (!def->name || clux_scope_defined_here(scope, def->name)) {
        continue; /* 普通同名 var 已注册（阴影合法）：不覆盖 */
      }
      clux_type_t *type =
          def->value.kind == SEMA_CONST_BOOL
              ? clux_context_builtin_type(sema->ctx, CLUX_TYPE_BOOL)
              : (def->value.type_name
                     ? check_type_find(sema, def->value.type_name)
                     : NULL);
      if (!type) {
        continue; /* 类型不可解析：引用点按 undefined name 兜底 */
      }
      clux_context_create_value(sema->ctx, type, 0, def->name, NULL);
    }
  }
  /* 模块级 var 值检查（C 常量初始化器规则，§8.15 单遍收窄）：初值必须
     是编译期可知表达式（字面量 / comptime 常量 / 函数名地址常量 / 聚合
     构造的递归组合），引用普通模块 var（值形态）与函数调用等运行期求
     值形态一律拒绝。".&" 取址是地址常量不读操作数的值，但收窄为单遍
     源码序：操作数须为在前已就绪名字（comptime 常量 / 已定型 var /
     函数签名）——var a = b.&; var b = 1; 中 b 未声明即报 "undefined
     name"，补 var b: i32; 声明后通过（带标注声明即定型，a 单遍演算
     回填 *i32）。互引用/无标注自引用（类型无穷回归不可解）同报
     undefined name；带标注自引用 var a: *i32 = a.&; 合法。comptime
     var 跳过（初值合法性由 walk 期 CTFE 通道独占校验，防双报）。违规
     者报 ERROR 后跳过定型（占位留 error，防下游连锁假诊断）。 */
  for (size_t idx = 0; idx < count; idx++) {
    node_t *stmt = vec_get(tops, idx);
    if (!stmt || node_get_kind(stmt) != CLUX_NODE_STMT_VAR ||
        stmt_var_node_get_comptime(stmt)) {
      continue;
    }
    node_t *value_node = stmt_var_node_get_value(stmt);
    if (!value_node) {
      continue;
    }
    if (!check_modvar_init_is_const(sema, value_node)) {
      char *name = check_name_of(allocator, stmt_var_node_get_name(stmt));
      clux_context_diag(sema->ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(value_node),
                        "initializer of module-level var '%s' is not a "
                        "compile-time constant",
                        name ? name : "<unknown>");
      allocator_free(allocator, (void **)&name);
      continue;
    }
    if (!check_modvar_addr_operands_ready(sema, value_node)) {
      continue;
    }
    check_modvar_resolve(sema, stmt);
  }
  delete_vec(&tops); /* 只借原树/物化体指针，释放外壳 */
  return 0;
}

/* T1.4（US202612090001 §2.9）：typecheck 从 语义期 内部调用出列为管线
   第 2 表位 typecheck 层（T5 编排遗留形态解除）。调用点位等价平移：
   固化树产出（语义期 ⑥）之后、mount 挂载之前——mount 的 var 显式
   化/TYPE 槽回填读 typecheck 的 type_results（按节点指针记录），故两者
   必须同层保持「typecheck → mount」执行序与旧直调逐字同序（批2 拆层时
   mount 随 solidify 归位再分离，§2.6 映射表）。identity 复合层：树
   本体不变（mount 原位改写），mount 产块经 pass_arena_facade 落进
   本层 work arena，由薄壳 absorb 并入前一 arena。失败路径不逐节点
   销毁——固化树归 pass arena，由薄壳层销毁接管；诊断已收集即失败
   （typecheck 全收集不 fast-fail，此处汇总判定）。 */
node_t *pass_typecheck(pipe_ctx_t *ctx, node_t *tree) {
  if (!ctx || !tree) {
    return NULL;
  }
  if (typecheck_run(ctx->sema, tree) != 0 ||
      clux_context_diag_has_error(ctx->engine)) {
    return NULL;
  }
  if (mount_ids(ctx, tree) != 0) {
    return NULL;
  }
  return tree;
}

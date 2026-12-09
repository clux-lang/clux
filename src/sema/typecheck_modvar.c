/* typecheck 层——模块 var + 泛型约束（T2.4 拆分）：模块级 var
   前向引用两遍定型的编译期可知性校验（C 规范）、泛型 where 约束
   引用参数判定与满足性检查。 */
#include "sema/typecheck_internal.h"

/* ---- 模块级 var 初始化器（C 常量初始化器规则） ---- */

/* 名字判别：comptime 常量表命中（walk 期已按源码序入表）或模块级函数
   名（C 地址常量对应物）——二者是初值位置仅有的合法名字引用；普通
   模块 var（含已定型者）一律按运行期值拒绝（C 静态存储期规则：
   initializer element is not constant）。 */
int check_modvar_name_is_const(clux_sema_t *sema, const char *name) {
  for (size_t idx = 0; idx < vec_get_size(sema->const_defs); idx++) {
    sema_const_def_t *def = (sema_const_def_t *)vec_get(sema->const_defs, idx);
    if (def->name && strcmp(def->name, name) == 0) {
      return 1;
    }
  }
  clux_value_t *found = clux_scope_get(clux_context_get_scope(sema->ctx), name);
  return found &&
         clux_type_get_kind(clux_value_get_type(found)) == CLUX_TYPE_FUNC;
}

/* 名字已定型判定（§8.15 地址型第二遍用）：scope 中该名字解析到非
   error 类型（普通 var 已由第一遍 check_modvar_resolve 回填 / 函数注册
   期即定）。 */
int check_modvar_name_typed(clux_sema_t *sema, const char *name) {
  clux_value_t *found = clux_scope_get(clux_context_get_scope(sema->ctx), name);
  return found &&
         clux_type_get_kind(clux_value_get_type(found)) != CLUX_TYPE_ERROR;
}

/* 地址常量操作数就绪走查（§8.15 单遍收窄）：递归收集初始化器中的
   ".&" 纯名字操作数，逐一判定就绪——comptime 常量表命中，或名字在
   scope 中已定型（非 error 占位：源码序在前的已定义 var / 带标注
   声明 var / 函数注册签名）。未就绪者报 "undefined name"（与名字
   解析通道文案一致）后由调用方跳过定型（占位留 error 防级联）：
   无声明前向引用 / 互引用 / 无标注自引用的指针模式类型无穷回归
   不可解，一律按未声明名字拒收（C 靠显式声明+标注兜底）。纯名字
   形态以外的 ".&" 操作数已由 init_is_const 拒收，不会到达本函数。 */
int check_modvar_addr_operands_ready(clux_sema_t *sema, node_t *expr) {
  if (!expr) {
    return 1;
  }
  if (node_get_kind(expr) == CLUX_NODE_EXPR_BINARY) {
    if (!binary_node_get_right(expr)) {
      allocator_t *allocator = clux_context_get_allocator(sema->ctx);
      char *op = check_name_of(allocator, binary_node_get_symbol(expr));
      int is_addr = op && strcmp(op, ".&") == 0;
      allocator_free(allocator, (void **)&op);
      if (is_addr) {
        node_t *operand = binary_node_get_left(expr);
        if (!operand ||
            node_get_kind(operand) != CLUX_NODE_LITERAL_IDENTIFIER ||
            vec_get_size(node_get_children(operand)) != 0) {
          return 1; /* 非纯名字：init_is_const 已报，不重复诊断 */
        }
        char *name = check_name_of(allocator, operand);
        int ready = name && (check_modvar_name_is_const(sema, name) ||
                             check_modvar_name_typed(sema, name));
        if (!ready) {
          clux_context_diag(sema->ctx,
                            CLUX_DIAG_ERROR,
                            node_get_location(operand),
                            "undefined name '%s'",
                            name ? name : "<unknown>");
        }
        allocator_free(allocator, (void **)&name);
        return ready;
      }
    }
    return check_modvar_addr_operands_ready(sema, binary_node_get_left(expr)) &&
           check_modvar_addr_operands_ready(sema, binary_node_get_right(expr));
  }
  if (node_get_kind(expr) == CLUX_NODE_EXPR_TUPLE) {
    vec_t *children = node_get_children(expr);
    for (size_t idx = 0; idx < vec_get_size(children); idx++) {
      if (!check_modvar_addr_operands_ready(sema,
                                            (node_t *)vec_get(children, idx))) {
        return 0;
      }
    }
    return 1;
  }
  if (node_get_kind(expr) == CLUX_NODE_EXPR_CONSTRUCT) {
    size_t elem_count = construct_node_get_elem_count(expr);
    for (size_t idx = 0; idx < elem_count; idx++) {
      if (!check_modvar_addr_operands_ready(
              sema, construct_node_get_elem(expr, idx))) {
        return 0;
      }
    }
    return 1;
  }
  if (node_get_kind(expr) == CLUX_NODE_EXPR_CONSTRUCT_FIELD) {
    return check_modvar_addr_operands_ready(
        sema, construct_field_node_get_value(expr));
  }
  return 1;
}

/* 形态白名单（递归）：字面量 / 合法名字 / 二元运算（运算符限定算术/
   位/比较——下标 "[]"、member "."、赋值 "=" 等同为 EXPR_BINARY 形态，
   按符号拒收；一元 prefix 形态 LEFT 为 NULL 时同表限定）/ 元组聚合 /
   构造（类型槽与具名字段名槽跳过，字段值递归）。函数调用、ternary、
   闭包、内置函数等运行期求值形态一律拒绝——唯装饰器材质化 CALL
   （synthetic loc，实参递归校验）放行，见 case 内注。 */
int check_modvar_init_is_const(clux_sema_t *sema, node_t *expr) {
  if (!expr) {
    return 1;
  }
  switch (node_get_kind(expr)) {
  case CLUX_NODE_LITERAL_UNDEFINED:
  case CLUX_NODE_LITERAL_STRING:
  case CLUX_NODE_LITERAL_CHARACTER:
  case CLUX_NODE_LITERAL_NUMERIC:
  case CLUX_NODE_LITERAL_BOOLEAN:
    return 1;
  case CLUX_NODE_LITERAL_IDENTIFIER: {
    if (vec_get_size(node_get_children(expr)) != 0) {
      return 0;
    }
    allocator_t *allocator = clux_context_get_allocator(sema->ctx);
    char *name = check_name_of(allocator, expr);
    int ok = name && check_modvar_name_is_const(sema, name);
    allocator_free(allocator, (void **)&name);
    return ok;
  }
  case CLUX_NODE_EXPR_BINARY: {
    allocator_t *allocator = clux_context_get_allocator(sema->ctx);
    char *op = check_name_of(allocator, binary_node_get_symbol(expr));
    if (op && !binary_node_get_right(expr) && strcmp(op, ".&") == 0) {
      /* 地址常量（§8.15 单遍收窄）：&b 不读 b 的值、只取符号地址——C
         常量表达式。本层只验纯名字操作数形态（字面量/成员取址等拒收
         ——C 中字面量非对象）；名字就绪（源码序在前的已声明/已定型
         名字）由 check_modvar_addr_operands_ready 统一裁决并报
         "undefined name"。 */
      node_t *operand = binary_node_get_left(expr);
      int ok = operand &&
               node_get_kind(operand) == CLUX_NODE_LITERAL_IDENTIFIER &&
               vec_get_size(node_get_children(operand)) == 0;
      allocator_free(allocator, (void **)&op);
      return ok;
    }
    clux_binary_op_t binary;
    int ok = 0;
    if (op && check_binary_op_text(op, &binary)) {
      ok = 1; /* 算术/位/比较二元 */
    } else {
      clux_prefix_op_t prefix;
      ok = !binary_node_get_left(expr) && op &&
           check_prefix_op_text(op, &prefix); /* 一元 prefix 形态 */
    }
    allocator_free(allocator, (void **)&op);
    return ok && check_modvar_init_is_const(sema, binary_node_get_left(expr)) &&
           check_modvar_init_is_const(sema, binary_node_get_right(expr));
  }
  case CLUX_NODE_EXPR_TUPLE: {
    vec_t *children = node_get_children(expr);
    for (size_t idx = 0; idx < vec_get_size(children); idx++) {
      if (!check_modvar_init_is_const(sema, (node_t *)vec_get(children, idx))) {
        return 0;
      }
    }
    return 1;
  }
  case CLUX_NODE_EXPR_CONSTRUCT: {
    size_t elem_count = construct_node_get_elem_count(expr);
    for (size_t idx = 0; idx < elem_count; idx++) {
      if (!check_modvar_init_is_const(sema,
                                      construct_node_get_elem(expr, idx))) {
        return 0;
      }
    }
    return 1;
  }
  case CLUX_NODE_EXPR_CONSTRUCT_FIELD:
    return check_modvar_init_is_const(sema,
                                      construct_field_node_get_value(expr));
  case CLUX_NODE_EXPR_CALL: {
    /* phase_a 装饰器材质化 CALL 放行（delta-design 问题 5 定稿：材质化
       为 CALL 节点留待 check 期解析）：synthetic loc 是材质化标记
       （phase_a_decorate_var 打标），callee 为已过 exec-1 求值验证的
       装饰器表达式不再收窄，实参（用户原初值）递归保持常量校验。
       用户源码 CALL（真实 loc）仍属运行期求值形态，照拒。 */
    if (!location_is_synthetic(node_get_location(expr))) {
      return 0;
    }
    size_t arg_count = call_node_get_arg_count(expr);
    for (size_t idx = 0; idx < arg_count; idx++) {
      if (!check_modvar_init_is_const(sema, call_node_get_arg(expr, idx))) {
        return 0;
      }
    }
    return 1;
  }
  default:
    return 0;
  }
}

/* 模块级 var 定型：check_expr_checked 演算 + 回填类型结果表（§8.5—
   clone 渲染器按 STMT_VAR 锚点取推断类型）+ clux_value_retype 升级
   error 占位。DFA 天然 no-op（模块级不建帧）。 */
void check_modvar_resolve(clux_sema_t *sema, node_t *stmt) {
  allocator_t *allocator = clux_context_get_allocator(sema->ctx);
  char *name = check_name_of(allocator, stmt_var_node_get_name(stmt));
  if (!name) {
    return;
  }
  clux_value_t *value = check_expr_checked(sema, stmt_var_node_get_value(stmt));
  clux_type_t *bind = check_value_bind_type(value);
  if (bind && clux_type_get_kind(bind) != CLUX_TYPE_ERROR) {
    sema_record_node_type(sema, stmt, bind);
    clux_value_t *placeholder =
        clux_scope_get(clux_context_get_scope(sema->ctx), name);
    if (placeholder && clux_value_is_shadow(placeholder) &&
        clux_type_get_kind(clux_value_get_type(placeholder)) ==
            CLUX_TYPE_ERROR) {
      clux_value_retype(placeholder, bind);
    }
  }
  allocator_free(allocator, (void **)&name);
}

/* ---- 入口 ---- */

/* ---- §8.9 P12：泛型约束检查 ---- */

/* 约束子树是否引用任一形参名（F-bounded 形态如 IWriter[W]，§8.14 P17
   起在形参绑定环境内真实求值）。 */
int check_constraint_refs_param(node_t *node, vec_t *param_names) {
  if (!node) {
    return 0;
  }
  if (node_get_kind(node) == CLUX_NODE_LITERAL_IDENTIFIER) {
    for (size_t idx = 0; idx < vec_get_size(param_names); idx++) {
      const char *param = (const char *)vec_get(param_names, idx);
      if (param && location_is(node_get_location(node), param)) {
        return 1;
      }
    }
  }
  vec_t *children = node_get_children(node);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    if (check_constraint_refs_param(vec_get(children, idx), param_names)) {
      return 1;
    }
  }
  return 0;
}

/* 约束判定（消息与 exec generic.c check_generic_constraint 逐字对齐，
   测试对照保证两侧语义一致）：interface 约束按结构判定——实参类型提供
   全部成员（attr 表名字命中 + func 签名 type_equal）即满足；非 interface
   约束（类型模式）按派生关系判定。返回 0=满足，非 0=不满足（diag 已发）。 */
int check_constraint_satisfied(clux_sema_t *sema,
                               clux_type_t *actual,
                               clux_type_t *req,
                               const location_t *loc) {
  const char *actual_name = clux_type_get_name(actual);
  const char *req_name = clux_type_get_name(req);
  const char *arg_text = actual_name ? actual_name : "<unknown>";
  const char *req_text = req_name ? req_name : "<unknown>";
  if (clux_type_get_kind(req) == CLUX_TYPE_INTERFACE) {
    size_t count = clux_interface_member_count(req);
    for (size_t idx = 0; idx < count; idx++) {
      const clux_interface_member_t *member =
          clux_interface_get_member(req, idx);
      /* #420 三表删除后 method 本体只在 class 的 attribute 表。 */
      const clux_class_attr_t *attr =
          clux_type_get_kind(actual) == CLUX_TYPE_CLASS
              ? clux_class_find_attr(actual, member->name)
              : NULL;
      if (!attr || !attr->value) {
        clux_context_diag(sema->ctx,
                          CLUX_DIAG_ERROR,
                          loc,
                          "type '%s' does not satisfy interface constraint "
                          "'%s': missing member '%s'",
                          arg_text,
                          req_text,
                          member->name);
        return 1;
      }
      clux_type_t *attr_type = clux_value_get_type(attr->value);
      if (clux_type_get_kind(attr_type) != CLUX_TYPE_FUNC ||
          !clux_type_equal(attr_type, member->func)) {
        clux_context_diag(sema->ctx,
                          CLUX_DIAG_ERROR,
                          loc,
                          "type '%s' does not satisfy interface constraint "
                          "'%s': member '%s' signature mismatch",
                          arg_text,
                          req_text,
                          member->name);
        return 1;
      }
    }
    return 0;
  }
  if (!clux_type_extends(actual, req)) {
    clux_context_diag(sema->ctx,
                      CLUX_DIAG_ERROR,
                      loc,
                      "type '%s' does not satisfy constraint '%s'",
                      arg_text,
                      req_text);
    return 1;
  }
  return 0;
}

/* 约束检查 pass：物化体 GENERICS 槽已摘除（实例体非泛型），检查走原树
   ——sema_instance_body_t 的 stmt（泛型定义原树含约束槽）+ param_names /
   args 按 §2.3 收集序对齐。逐参判定：值参数（comptime，TYPE 槽非空）的
   约束暂缓；类型参数约束求值（双方均 check_type_eval，report=0——名字级
   错误由 P7 通道兜底防双报）后判定；F-bounded（约束引用形参名，§8.14
   P17）在形参绑定环境内求值（IWriter[W] 经 SUBSCRIPT 通道解析实例）。
   约束求值失败对齐 exec 报 evaluation failed；实参类型不可求值时静默剔除
   （既有通道/物化体已覆盖该错误）。失败实例体从 tops 原地剔除
   （2026-11-26 定稿：单一约束诊断，防 body 级联二次错误）。 */
void check_generic_constraints(clux_sema_t *sema, vec_t *tops) {
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  vec_t *excluded = create_vec(allocator);
  for (size_t b = 0; b < vec_get_size(sema->instance_bodies); b++) {
    sema_instance_body_t *body =
        (sema_instance_body_t *)vec_get(sema->instance_bodies, b);
    node_t *inst_stmt = body->inst_stmt;
    if (!inst_stmt) {
      continue;
    }
    node_t *generics = sema_stmt_generics_node(body->stmt);
    vec_t *params = generics ? node_get_children(generics) : NULL;
    size_t count = params ? vec_get_size(params) : 0;
    if (count > vec_get_size(body->args)) {
      count = vec_get_size(body->args); /* 防御：收集对齐已保证等长 */
    }
    for (size_t idx = 0; idx < count; idx++) {
      node_t *param = (node_t *)vec_get(params, idx);
      if (!param || node_get_kind(param) != CLUX_NODE_GENERIC_PARAM) {
        continue; /* rest（参数包）非逐参约束形态 */
      }
      node_t *constraint = generic_param_node_get_constraint(param);
      if (!constraint || generic_param_node_get_type(param)) {
        continue; /* 无约束 / comptime 值参数约束暂缓 */
      }
      clux_type_t *req = NULL;
      if (check_constraint_refs_param(constraint, body->param_names)) {
        /* F-bounded（§8.14 P17）：约束引用形参名（IWriter[W]）——push
           临时绑定 scope，按实例实参把全部形参 define 为类型值后在同一
           环境求值约束（SUBSCRIPT 通道解析泛型 interface 实例），求值
           完毕 pop 回。 */
        clux_context_push_scope(ctx);
        for (size_t p = 0; p < count; p++) {
          node_t *pnode = (node_t *)vec_get(params, p);
          if (!pnode || node_get_kind(pnode) != CLUX_NODE_GENERIC_PARAM) {
            continue;
          }
          clux_type_t *arg =
              check_type_eval(sema, (node_t *)vec_get(body->args, p), 0);
          check_define_type_name(
              sema, generic_param_node_get_name(pnode), arg, 0);
        }
        req = check_type_eval(sema, constraint, 0);
        clux_context_pop_scope(ctx);
      } else {
        req = check_type_eval(sema, constraint, 0);
      }
      if (!req) {
        clux_context_diag(ctx,
                          CLUX_DIAG_ERROR,
                          node_get_location(constraint),
                          "generic constraint evaluation failed");
        vec_push(excluded, inst_stmt);
        break;
      }
      clux_type_t *actual =
          check_type_eval(sema, (node_t *)vec_get(body->args, idx), 0);
      if (!actual) {
        vec_push(excluded, inst_stmt);
        break; /* 实参类型不可求值：错误已由使用点/物化体通道报告 */
      }
      if (check_constraint_satisfied(
              sema, actual, req, node_get_location(constraint))) {
        vec_push(excluded, inst_stmt);
        break;
      }
    }
  }
  if (vec_get_size(excluded) > 0) {
    size_t out = 0;
    for (size_t idx = 0; idx < vec_get_size(tops); idx++) {
      node_t *stmt = (node_t *)vec_get(tops, idx);
      int drop = 0;
      for (size_t e = 0; e < vec_get_size(excluded); e++) {
        if (stmt == vec_get(excluded, e)) {
          drop = 1;
          break;
        }
      }
      if (!drop) {
        vec_set(tops, out++, stmt);
      }
    }
    vec_resize(tops, out);
  }
  delete_vec(&excluded);
}

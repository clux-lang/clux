/* typecheck 层——类型环境构建（T2.4 拆分）：类型查找/求值、
   struct/class/enum/union/bitfield/interface 构建、class 方法安装与
   可见性、模块级登记、函数签名演算与装饰器协议。 */
#include "parser/node_func_type.h"
#include "sema/typecheck_internal.h"

/* 名字 → 类型（沿 scope 链查 TYPE kind 值并解引用）。 */
clux_type_t *check_type_find(clux_sema_t *sema, const char *name) {
  clux_value_t *found = clux_scope_get(clux_context_get_scope(sema->ctx), name);
  if (!found ||
      clux_type_get_kind(clux_value_get_type(found)) != CLUX_TYPE_TYPE) {
    return NULL;
  }
  return *(clux_type_t **)clux_value_get_raw(found, 0);
}

/* US202612170002 T2.1 variadic 语义收口：形参表孤立 `...`（EXPR_REST
   无子节点）的两条 check 层检查——非尾位一律拒绝（extern cfunc 也不
   例外）；尾位仅 extern cfunc 允许（allow_anonymous_tail）。具名参数包
   `...Args`（EXPR_REST 带子节点）与 `name: ...Args`（FUNC_PARAM 带
   类型）不受本检查影响。此前普通 func 孤立 rest 靠 exec 层 expr.c 偶然
   拦截，无明确诊断。 */
static void check_variadic_params(clux_sema_t *sema,
                                  node_t *params,
                                  int allow_anonymous_tail) {
  if (!params) {
    return;
  }
  size_t count = func_params_node_get_param_count(params);
  for (size_t idx = 0; idx < count; idx++) {
    node_t *param = func_params_node_get_param(params, idx);
    if (!param || node_get_kind(param) != CLUX_NODE_EXPR_REST ||
        rest_node_get_expr(param)) {
      continue; /* 仅孤立 `...`（无操作数） */
    }
    if (idx + 1 < count) {
      clux_context_diag(sema->ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(param),
                        "variadic '...' must be the last parameter");
    } else if (!allow_anonymous_tail) {
      clux_context_diag(sema->ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(param),
                        "anonymous variadic '...' is only allowed in extern "
                        "cfunc parameter lists");
    }
  }
}

/* M1-3 out 位置门禁（US202612150001 spec 规则 3/4）：类型求值后结构
   判定——type 对象带 out 限定符（*out T，M1-1 is_out 正交字段）合法
   位置仅函数形参类型（typecheck 走查的形参位不接此门）。其余位置
   （局部/模块级 var、字段、返回值、闭包捕获、foreach、构造、extern
   var）一拒了之；别名不洗白——`type P = *out i32` 定义合法（TYPE
   声明位不接门），使用点解析到同一 type 对象即在此 Intercept。
   诊断文案 = spec §5.17.3 场景 4/5。O(1) 结构检查，零别名分析。 */
void check_out_position_gate(clux_sema_t *sema,
                             node_t *node,
                             clux_type_t *type) {
  if (!node || !type || !clux_type_is_out_qualified(type)) {
    return;
  }
  /* 幂等：闭包捕获/返回类型节点在 帧 内检查与出帧签名重建两条通道
     各求值一次，同一节点只报一次（按节点指针登记；表随管线轮入口
     与 type_results 同步清空，见 sema_clear_type_results）。 */
  for (size_t idx = 0; idx < vec_get_size(sema->out_gate_nodes); idx++) {
    if ((node_t *)vec_get(sema->out_gate_nodes, idx) == node) {
      return;
    }
  }
  const char *tname = clux_type_get_name(type);
  clux_context_diag(sema->ctx,
                    CLUX_DIAG_ERROR,
                    node_get_location(node),
                    "'*out T' is only allowed as a function parameter type "
                    "(alias does not bypass: resolved type is %s)",
                    tname ? tname : "*out <unknown>");
  (void)vec_push(sema->out_gate_nodes, node);
}

/* 类型表达式 → clux_type_t。report=1 时未声明类型报 diag（形参/返回/
   局部 var/构造/标注等类型位置）；模块级与预扫描一律 report=0（求值
   失败降级占位即可，未声明的引用由名字检查通道兜底）。前缀 * / [] /
   [N] / ? / const / volatile 为 EXPR_BINARY 单/双子，tuple 为
   EXPR_TUPLE；func 类型表达式（EXPR_FUNC_TYPE）镜像 exec_expr_
   func_type 求值（捕获表/形参/返回 → 引擎结构去重）；未覆盖形态
   （声明本体）静默返回 NULL。 */
clux_type_t *check_type_eval(clux_sema_t *sema, node_t *node, int report) {
  if (!node) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  switch (node_get_kind(node)) {
  case CLUX_NODE_EXPR_GROUP:
    return check_type_eval(sema, group_node_get_expr(node), report);
  case CLUX_NODE_SYMBOL:
  case CLUX_NODE_LITERAL_IDENTIFIER: {
    if (!check_is_name_form(node)) {
      return NULL;
    }
    char *name = check_name_of(allocator, node);
    clux_type_t *type = name ? check_type_find(sema, name) : NULL;
    if (!type && report && name) {
      clux_context_diag(ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(node),
                        "undeclared type '%s'",
                        name);
    }
    allocator_free(allocator, (void **)&name);
    return type;
  }
  case CLUX_NODE_EXPR_BINARY: {
    node_t *symbol = binary_node_get_symbol(node);
    char *op = check_name_of(allocator, symbol);
    node_t *left = binary_node_get_left(node);
    node_t *right = binary_node_get_right(node);
    clux_type_t *result = NULL;
    if (op && strcmp(op, "*") == 0) {
      clux_type_t *base = check_type_eval(sema, right, report);
      /* *out T 感知（US202612150001 M1-1）：right 是 out 前缀形态
         （EXPR_BINARY "out" 单右子）时产 out-ptr（is_out 正交字段），
         否则 plain ptr。out 分支自身静默透传 base，out 信息在此接续。 */
      int is_out_form = 0;
      if (base && right && node_get_kind(right) == CLUX_NODE_EXPR_BINARY) {
        char *rop = check_name_of(allocator, binary_node_get_symbol(right));
        if (rop && strcmp(rop, "out") == 0 && !binary_node_get_left(right)) {
          is_out_form = 1;
        }
        allocator_free(allocator, (void **)&rop);
      }
      result = !base ? NULL
                     : (is_out_form ? clux_type_get_out_ptr_type(base)
                                    : clux_context_get_ptr_type(ctx, base));
    } else if (op && op[0] == '[' && op[strlen(op) - 1] == ']') {
      /* '[]' 切片与 '[N]' 数组共用二元形态：SYMBOL location 区间跨越
         方括号（长度居中时 location_get 读出 "[2]" 而非 "[]"），按
         首 '[' 尾 ']' 结构判别，LEFT 是否缺失区分切片/数组。 */
      clux_type_t *base = check_type_eval(sema, right, report);
      if (!base) {
        result = NULL;
      } else if (left) {
        uint64_t len = 0;
        result = check_numeric_u64(allocator, left, &len)
                     ? clux_context_get_array_type(ctx, base, (size_t)len)
                     : NULL;
      } else {
        result = clux_context_get_slice_type(ctx, base);
      }
    } else if (op && strcmp(op, "?") == 0) {
      clux_type_t *base = check_type_eval(sema, right, report);
      result = base ? clux_context_get_optional_type(ctx, base) : NULL;
    } else if (op && strcmp(op, "const") == 0) {
      clux_type_t *base = check_type_eval(sema, right, report);
      result =
          base ? clux_type_get_qualified_type(base, CLUX_TYPE_CONST) : NULL;
    } else if (op && strcmp(op, "volatile") == 0) {
      clux_type_t *base = check_type_eval(sema, right, report);
      result =
          base ? clux_type_get_qualified_type(base, CLUX_TYPE_VOLATILE) : NULL;
    } else if (op && strcmp(op, "out") == 0) {
      /* out 限定符静默透传（US202612150001 M1-1）：值位 out T 的类型
         层职责为零（值语义 x 就是 T）；*out T 由 * 分支感知产
         out-ptr。位置收窄（值位 out 报错）归 M1-2/M1-3。 */
      result = check_type_eval(sema, right, report);
    } else if (op && strcmp(op, "as") == 0) {
      result = check_type_eval(sema, right, report);
    } else if (op && strcmp(op, "::") == 0 && left) {
      /* T1.7 跨模块类型引用（lib::P，delta-spec §5.21）：模块路由 +
         exports 门禁取 TYPE 值解引用——同组合同一 type 对象（IMPORT→
         GET_MEMBER 不折叠，M5 不变式）。未命中静默 NULL（name 落
         check_type_find 原通道，report 由其控制）。 */
      clux_module_t *module = check_module_of_name(sema, left);
      clux_value_t *found =
          module ? check_module_member_value(sema, module, right) : NULL;
      if (found &&
          clux_type_get_kind(clux_value_get_type(found)) == CLUX_TYPE_TYPE) {
        result = *(clux_type_t **)clux_value_get_raw(found, 0);
      }
    }
    allocator_free(allocator, (void **)&op);
    return result;
  }
  case CLUX_NODE_EXPR_TUPLE: {
    size_t count = tuple_node_get_elem_count(node);
    if (!count) {
      return clux_context_get_tuple_type(ctx, NULL, 0);
    }
    clux_type_t **elems =
        allocator_alloc(allocator, count * sizeof(clux_type_t *));
    int ok = 1;
    for (size_t idx = 0; idx < count; idx++) {
      elems[idx] =
          check_type_eval(sema, tuple_node_get_elem(node, idx), report);
      if (!elems[idx]) {
        ok = 0;
      }
    }
    clux_type_t *result =
        ok ? clux_context_get_tuple_type(ctx, elems, count) : NULL;
    allocator_free(allocator, (void **)&elems);
    return result;
  }
  case CLUX_NODE_EXPR_SUBSCRIPT: {
    /* §8.14 P17：泛型 interface 实例使用点（类型位置/约束位置的
       IWriter[i32] / IWriter[W]——W 已由约束通道在临时绑定 scope 内
       define）。base 名查 type 模板值取载荷 interface decl，实参逐个
       check_type_eval 后 push scope 按参名 define，成员签名在绑定环境
       内经 check_build_interface_decl 构建（引擎结构去重，同组合恒等，
       §6.10）。非 interface 模板 / comptime 值参 / 参数包 / 实参不齐
       静默 NULL——使用点检查与实例体通道兜底。 */
    node_t *base = subscript_node_get_base(node);
    if (!check_is_name_form(base)) {
      return NULL;
    }
    char *name = check_name_of(allocator, base);
    clux_value_t *found =
        name ? clux_scope_get(clux_context_get_scope(ctx), name) : NULL;
    node_t *decl = found && clux_type_get_kind(clux_value_get_type(found)) ==
                                CLUX_TYPE_TYPE_TEMPLATE
                       ? (node_t *)clux_context_template_ast(found)
                       : NULL;
    if (decl && node_get_kind(decl) == CLUX_NODE_STMT_INTERFACE) {
      decl = stmt_interface_node_get_interface_decl(decl);
    }
    allocator_free(allocator, (void **)&name);
    node_t *generics =
        (decl && node_get_kind(decl) == CLUX_NODE_EXPR_INTERFACE_DECL)
            ? interface_decl_node_get_generics(decl)
            : NULL;
    if (!generics) {
      return NULL;
    }
    vec_t *params = node_get_children(generics);
    /* 批 22 协议：实参自 FIRST_ARG 起（children[1] 是 TYPE 槽，语义期
       恒 NULL——按旧 idx=1 起读会把 TYPE 槽吃进实参，约束/类型位置的
       泛型 interface 实例求值恒失败）。 */
    size_t arg_count = subscript_node_get_arg_count(node);
    size_t param_count = vec_get_size(params);
    if (!param_count || arg_count != param_count) {
      return NULL; /* 默认值省略槽由物化/实例化通道对齐，不在此补齐 */
    }
    clux_context_push_scope(ctx);
    clux_type_t *type = NULL;
    int ok = 1;
    for (size_t idx = 0; idx < param_count && ok; idx++) {
      node_t *param = (node_t *)vec_get(params, idx);
      if (!param || node_get_kind(param) != CLUX_NODE_GENERIC_PARAM ||
          generic_param_node_get_type(param)) {
        ok = 0; /* 参数包 / comptime 值参非 interface 实例求值形态 */
        break;
      }
      clux_type_t *arg =
          check_type_eval(sema, subscript_node_get_arg(node, idx), report);
      check_define_type_name(sema, generic_param_node_get_name(param), arg, 0);
      if (!arg) {
        ok = 0;
      }
    }
    if (ok) {
      type = check_build_interface_decl(sema, decl);
    }
    clux_context_pop_scope(ctx);
    return type;
  }
  case CLUX_NODE_EXPR_FUNC_TYPE: {
    /* 函数类型表达式 func |captures|(params) -> ret（白皮书 §2.7）：
       check 侧镜像 exec_expr_func_type——捕获表（标注类型递归求值；
       裸名只在闭包定义的捕获位合法，函数类型的捕获项必须携带类型
       标注——裸捕获在此显式拒绝）、形参与返回类型逐项求值后经
       clux_context_create_func_type 结构去重构造（捕获列表是类型签名
       的一部分，闭包注解与闭包签名结构一致即恒等，无需 safe_cast）。
       任何构造失败（裸捕获 / 捕获类型不可解 / 形参缺类型 / 缺返回
       类型 / 构造拒绝）必须在构造点显式诊断（report 门控）并整体返
       回 NULL——不得静默降级把 error 绑定泄漏到下游产生误导性二次
       诊断。 */
    node_t *captures_node = func_type_node_get_captures(node);
    size_t capture_count =
        captures_node && node_get_kind(captures_node) == CLUX_NODE_FUNC_CAPTURES
            ? func_captures_node_get_capture_count(captures_node)
            : 0;
    clux_func_capture_t *captures =
        capture_count
            ? allocator_alloc(allocator,
                              capture_count * sizeof(clux_func_capture_t))
            : NULL;
    size_t capture_filled = 0;
    int ok = 1;
    for (size_t idx = 0; idx < capture_count && ok; idx++) {
      node_t *capture = func_captures_node_get_capture(captures_node, idx);
      if (!capture || node_get_kind(capture) != CLUX_NODE_FUNC_CAPTURE) {
        ok = 0;
        break;
      }
      char *cname =
          check_name_of(allocator, func_capture_node_get_name(capture));
      node_t *ctype_node = func_capture_node_get_type(capture);
      if (!ctype_node) {
        /* 裸捕获 |f| 只在闭包定义的捕获位合法；函数类型的捕获项
           必须携带类型标注（捕获定义点快照语义由闭包侧签名通道
           负责，注解位不得回查作用域现值）。 */
        if (report) {
          clux_context_diag(sema->ctx,
                            CLUX_DIAG_ERROR,
                            node_get_location(node),
                            "capture '%s' in a func type requires a type "
                            "annotation (bare capture names are only "
                            "allowed in closure definitions)",
                            cname ? cname : "?");
        }
        allocator_free(allocator, (void **)&cname);
        ok = 0;
        break;
      }
      clux_type_t *ctype = check_type_eval(sema, ctype_node, report);
      check_out_position_gate(sema, ctype_node, ctype);
      if (!cname || !ctype) {
        if (report && cname) {
          clux_context_diag(sema->ctx,
                            CLUX_DIAG_ERROR,
                            node_get_location(ctype_node),
                            "cannot resolve the type of capture '%s' in a "
                            "func type",
                            cname);
        }
        allocator_free(allocator, (void **)&cname);
        ok = 0;
        break;
      }
      captures[capture_filled].name = cname;
      captures[capture_filled].type = ctype;
      capture_filled++;
    }
    node_t *params_node = func_type_node_get_params(node);
    size_t param_count =
        params_node ? func_params_node_get_param_count(params_node) : 0;
    clux_type_t **params =
        param_count
            ? allocator_alloc(allocator, param_count * sizeof(clux_type_t *))
            : NULL;
    int params_ok = 1;
    for (size_t idx = 0; idx < param_count && ok; idx++) {
      /* 函数类型的形参是裸类型表达式（parser 不包装 FUNC_PARAM，
         exec_expr_func_type 同款读法）；rest 形参（cfunc 变参 `...` /
         参数包 `...Args`）在 check 注解位无包绑定环境不可展开，按
         构造失败显式报告。 */
      node_t *param = func_params_node_get_param(params_node, idx);
      clux_type_t *ptype = NULL;
      if (!param) {
        if (report) {
          clux_context_diag(sema->ctx,
                            CLUX_DIAG_ERROR,
                            node_get_location(node),
                            "every parameter in a func type requires a type");
        }
        params_ok = 0;
        break;
      }
      if (node_get_kind(param) == CLUX_NODE_EXPR_REST) {
        if (report) {
          clux_context_diag(sema->ctx,
                            CLUX_DIAG_ERROR,
                            node_get_location(param),
                            "rest parameter in a func type cannot be resolved "
                            "in a type annotation");
        }
        params_ok = 0;
        break;
      }
      ptype = check_type_eval(sema, param, report);
      if (!ptype) {
        if (report) {
          clux_context_diag(sema->ctx,
                            CLUX_DIAG_ERROR,
                            node_get_location(param),
                            "cannot resolve the type of parameter %zu in a "
                            "func type",
                            idx);
        }
        params_ok = 0;
        break;
      }
      params[idx] = ptype;
    }
    node_t *return_node = func_type_node_get_return(node);
    if (!return_node && ok && report) {
      clux_context_diag(sema->ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(node),
                        "func type expression requires a return type");
    }
    clux_type_t *return_type =
        ok && return_node ? check_type_eval(sema, return_node, report) : NULL;
    if (ok && !return_type) {
      ok = 0;
    }
    clux_type_t *signature = NULL;
    if (ok && params_ok && return_type) {
      signature = clux_context_create_func_type(ctx,
                                                "func",
                                                captures,
                                                capture_filled,
                                                params,
                                                param_count,
                                                return_type);
      if (!signature && report) {
        clux_context_diag(sema->ctx,
                          CLUX_DIAG_ERROR,
                          node_get_location(node),
                          "failed to construct the func type expression");
      }
    }
    /* 捕获名经 create_func_type 驻留，临时名统一释放。 */
    for (size_t idx = 0; idx < capture_filled; idx++) {
      allocator_free(allocator, (void **)&captures[idx].name);
    }
    allocator_free(allocator, (void **)&params);
    allocator_free(allocator, (void **)&captures);
    return signature;
  }
  default:
    return NULL;
  }
}

/* ---- 类型构建（声明体 → 引擎类型） ---- */

/* 非泛型 STMT_STRUCT → struct 类型。FIELD 成员逐个求值，STMT_VAR /
   STMT_FUNC / EMBED 成员跳过（方法与属性已由 walk §2.10 hoist）；任一
   字段求值失败整体降级（返回 NULL，登记占位）。字段名经引擎 strs
   驻留，调用方临时 buffer 构建后释放。 */
clux_type_t *check_build_struct(clux_sema_t *sema, node_t *stmt) {
  node_t *decl = stmt_struct_node_get_struct_decl(stmt);
  node_t *body = decl ? struct_decl_node_get_body(decl) : NULL;
  if (!decl || !body) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  char *name = check_name_of(allocator, struct_decl_node_get_name(decl));
  if (!name) {
    return NULL;
  }
  vec_t *children = node_get_children(body);
  size_t count = vec_get_size(children);
  if (!count) {
    clux_type_t *empty = clux_context_begin_struct_type(ctx, name, NULL, 0);
    allocator_free(allocator, (void **)&name);
    return empty; /* 零字段合法 */
  }
  clux_struct_field_t *fields =
      allocator_alloc(allocator, count * sizeof(clux_struct_field_t));
  size_t filled = 0;
  int ok = 1;
  for (size_t idx = 0; idx < count; idx++) {
    node_t *member = vec_get(children, idx);
    if (member && node_get_kind(member) == CLUX_NODE_STRUCT_EMBED) {
      /* `...` 嵌入域门禁（§5.16.4-5，#414）：嵌入类型须为 struct——
         class 值形态成员禁止嵌入。嵌入展开随 exec 通道（sema 字段表
         展开缺口随后续批补齐），此处只落域门禁与 exec 同文案。 */
      node_t *embed_type_node = struct_embed_node_get_type(member);
      clux_type_t *embed_type =
          embed_type_node ? check_type_eval(sema, embed_type_node, 0) : NULL;
      if (embed_type && clux_type_get_kind(embed_type) != CLUX_TYPE_STRUCT) {
        const char *embed_type_name = clux_type_get_name(embed_type);
        clux_context_diag(sema->ctx,
                          CLUX_DIAG_ERROR,
                          node_get_location(member),
                          "struct '%s' embed requires a struct type, got '%s'",
                          name,
                          embed_type_name ? embed_type_name : "<unknown>");
      }
      continue;
    }
    if (!member || node_get_kind(member) != CLUX_NODE_FIELD) {
      continue; /* var/func 成员不参与字段表 */
    }
    char *name = check_name_of(allocator, field_node_get_name(member));
    clux_type_t *type = check_type_eval(sema, field_node_get_type(member), 0);
    check_out_position_gate(sema, field_node_get_type(member), type);
    /* §8.13 P16：字段装饰器 eval-only（exec 端以 type value 为实参
       invoke，check 层不可模拟同一形态——opaque gate）；求值诊断
       只报告，不影响字段表构建。 */
    for (size_t didx = 0; didx < field_node_get_decorator_count(member);
         didx++) {
      check_decorator(sema, field_node_get_decorator(member, didx), NULL);
    }
    if (name && type) {
      fields[filled].name = name;
      fields[filled].type = type;
      filled++;
    } else {
      ok = 0;
      allocator_free(allocator, (void **)&name);
    }
  }
  clux_type_t *result =
      ok ? clux_context_begin_struct_type(ctx, name, fields, filled) : NULL;
  for (size_t idx = 0; idx < filled; idx++) {
    allocator_free(allocator, (void **)&fields[idx].name);
  }
  allocator_free(allocator, (void **)&fields);
  allocator_free(allocator, (void **)&name);
  return result;
}

/* 非泛型 STMT_CLASS → class 类型（#411）：BODY 是 CLASS_MEMBERS 成员表
   （CLASS_MEMBER 包装，#406 协议），字段成员仅 FIELD——属性（STMT_VAR）
   与内部类型（STMT_TYPE）已由 语义期 ②e 平铺为模块级声明（C$x/C$T），
   类体内不再参与字段表，方法 STMT_FUNC 成员（含 ②d 合成四钩子）。字段
   表经 context 两阶段 begin 构建托管；extends 迁移（②c）与钩子合成
   （②d）已在 语义期 展开，此处成员即全量。无体前向声明（body NULL）
   降级 NULL 占位（前向声明 class 的类型登记随后续批次）。 */
clux_type_t *check_build_class(clux_sema_t *sema, node_t *stmt) {
  node_t *decl = stmt_class_node_get_class_decl(stmt);
  node_t *body = decl ? class_decl_node_get_body(decl) : NULL;
  if (!decl || !body) {
    return NULL; /* 无体前向声明：降级占位 */
  }
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  char *name = check_name_of(allocator, class_decl_node_get_name(decl));
  if (!name) {
    return NULL;
  }
  size_t count = class_members_node_get_member_count(body);
  if (!count) {
    clux_type_t *empty = clux_context_begin_class_type(ctx, name, NULL, 0);
    allocator_free(allocator, (void **)&name);
    return empty; /* 零字段合法 */
  }
  clux_struct_field_t *fields =
      allocator_alloc(allocator, count * sizeof(clux_struct_field_t));
  size_t filled = 0;
  int ok = 1;
  for (size_t idx = 0; idx < count; idx++) {
    node_t *wrapper = class_members_node_get_member(body, idx);
    node_t *member = wrapper ? class_member_node_get_member(wrapper) : NULL;
    if (member && node_get_kind(member) == CLUX_NODE_STRUCT_EMBED) {
      /* `...` 嵌入域门禁（§5.16.4-5，#414）：class 嵌入只接受 struct
         （class 嵌 class 报错，class 嵌 struct 合法）。展开随 exec 通道
         （sema 字段表展开缺口随后续批补齐），此处只落域门禁与 exec
         同文案。 */
      node_t *embed_type_node = struct_embed_node_get_type(member);
      clux_type_t *embed_type =
          embed_type_node ? check_type_eval(sema, embed_type_node, 0) : NULL;
      if (embed_type && clux_type_get_kind(embed_type) != CLUX_TYPE_STRUCT) {
        const char *embed_type_name = clux_type_get_name(embed_type);
        clux_context_diag(sema->ctx,
                          CLUX_DIAG_ERROR,
                          node_get_location(member),
                          "class '%s' embed requires a struct type, got '%s'",
                          name,
                          embed_type_name ? embed_type_name : "<unknown>");
      }
      continue;
    }
    if (!member || (node_get_kind(member) != CLUX_NODE_FIELD &&
                    node_get_kind(member) != CLUX_NODE_STMT_FUNC)) {
      continue; /* 属性（②e 已平铺为模块级 C$x）/未知成员不参与字段表 */
    }
    if (node_get_kind(member) == CLUX_NODE_STMT_FUNC) {
      continue; /* 方法随 install 通道 */
    }
    char *fname = check_name_of(allocator, field_node_get_name(member));
    clux_type_t *ftype = check_type_eval(sema, field_node_get_type(member), 0);
    check_out_position_gate(sema, field_node_get_type(member), ftype);
    if (fname && ftype) {
      fields[filled].name = fname;
      fields[filled].type = ftype;
      filled++;
    } else {
      ok = 0;
      allocator_free(allocator, (void **)&fname);
    }
  }
  clux_type_t *result =
      ok ? clux_context_begin_class_type(ctx, name, fields, filled) : NULL;
  for (size_t idx = 0; idx < filled; idx++) {
    allocator_free(allocator, (void **)&fields[idx].name);
  }
  allocator_free(allocator, (void **)&fields);
  allocator_free(allocator, (void **)&name);
  return result;
}

/* class 方法三表安装（#411，与 struct 侧同构）：壳 define 之后调用，
   STMT_FUNC 成员构建签名 + 产 func shadow 值（含 ②d 合成四钩子
   ——__init__ 天然在方法表中，位置构造签名交验的输入）。泛型方法跳过
   （随实例化通道）。安装失败静默（只允许一次，重复路径 no-op）。
   签名求值 report=1（#418）：class 方法按设计不走 exec-1 声明期通道
   （exec_stmt_class：方法/钩子不在 exec 值层），struct 侧由 exec-1
   检查的「签名中类型声明先于使用」职责由 install 承担——install 发生
   在 register 循环逐条处理本 class 语句时，时序与 struct 的 exec 期
   检查等价（后续顶层类型尚未登记），未解析名字即报。 */
void check_class_install_methods(clux_sema_t *sema,
                                 node_t *stmt,
                                 clux_type_t *type) {
  if (!type || clux_type_get_kind(type) != CLUX_TYPE_CLASS) {
    return;
  }
  node_t *decl = stmt_class_node_get_class_decl(stmt);
  node_t *body = decl ? class_decl_node_get_body(decl) : NULL;
  if (!body) {
    return;
  }
  size_t count = class_members_node_get_member_count(body);
  if (!count) {
    return;
  }
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  clux_class_attr_t attrs[count];
  const char *methods[count];
  size_t filled = 0;
  for (size_t idx = 0; idx < count; idx++) {
    node_t *wrapper = class_members_node_get_member(body, idx);
    node_t *member = wrapper ? class_member_node_get_member(wrapper) : NULL;
    if (!member || node_get_kind(member) != CLUX_NODE_STMT_FUNC) {
      continue;
    }
    node_t *func_decl = stmt_func_node_get_func_decl(member);
    node_t *name_node = func_decl ? func_decl_node_get_name(func_decl) : NULL;
    if (!func_decl || func_decl_node_get_generics(func_decl) || !name_node) {
      continue; /* 泛型方法/缺名：随实例化通道，不进名单 */
    }
    char *mname = location_get(node_get_location(name_node), allocator);
    clux_type_t *signature = check_func_signature(sema, func_decl, 1);
    if (!mname || !signature) {
      allocator_free(allocator, (void **)&mname);
      continue;
    }
    /* 方法装饰器链式交验（与 struct 侧同构）：实参不符恰报一条，
       回退原签名安装。 */
    clux_type_t *subject = signature;
    for (size_t didx = 0; didx < stmt_func_node_get_decorator_count(member);
         didx++) {
      subject = check_decorator(
          sema, stmt_func_node_get_decorator(member, didx), subject);
      if (subject) {
        signature = subject;
      }
    }
    attrs[filled].name = mname;
    attrs[filled].value = clux_context_create_shadow_value(ctx, signature);
    methods[filled] = mname;
    filled++;
  }
  if (filled) {
    (void)clux_context_install_class_tables(
        ctx, type, attrs, filled, methods, filled);
  }
  for (size_t idx = 0; idx < filled; idx++) {
    allocator_free(allocator, (void **)&attrs[idx].name);
  }
}

/* class pub 名单收集安装（#412，白皮书 §5.16.2 二元制）：遍历
   CLASS_MEMBER 包装的 PUB 槽收集公有成员名（字段 FIELD/STMT_VAR、方法
   STMT_FUNC；合成钩子 PUB 槽 NULL 即私有）交 context 驻留安装。有体即
   安装（空名单也置位——全私有类名单安装后 private 判定才生效）。 */
void check_class_install_visibility(clux_sema_t *sema,
                                    node_t *stmt,
                                    clux_type_t *type) {
  if (!type || clux_type_get_kind(type) != CLUX_TYPE_CLASS) {
    return;
  }
  node_t *decl = stmt_class_node_get_class_decl(stmt);
  node_t *body = decl ? class_decl_node_get_body(decl) : NULL;
  if (!body) {
    return;
  }
  size_t count = class_members_node_get_member_count(body);
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  const char *names[count ? count : 1];
  size_t filled = 0;
  for (size_t idx = 0; idx < count; idx++) {
    node_t *wrapper = class_members_node_get_member(body, idx);
    node_t *pub = wrapper ? class_member_node_get_pub(wrapper) : NULL;
    node_t *member = wrapper ? class_member_node_get_member(wrapper) : NULL;
    if (!pub || !member) {
      continue; /* 私有成员（PUB 槽 NULL）不入名单 */
    }
    node_t *name_node = NULL;
    if (node_get_kind(member) == CLUX_NODE_FIELD ||
        node_get_kind(member) == CLUX_NODE_STMT_VAR) {
      name_node = node_get_kind(member) == CLUX_NODE_FIELD
                      ? field_node_get_name(member)
                      : stmt_var_node_get_name(member);
    } else if (node_get_kind(member) == CLUX_NODE_STMT_FUNC) {
      node_t *func_decl = stmt_func_node_get_func_decl(member);
      name_node = func_decl ? func_decl_node_get_name(func_decl) : NULL;
    } else {
      continue; /* 其余成员形态不在二元制覆盖面 */
    }
    if (!name_node) {
      continue;
    }
    char *name = location_get(node_get_location(name_node), allocator);
    if (!name) {
      continue;
    }
    names[filled++] = name;
  }
  (void)clux_context_install_class_visibility(
      ctx, type, filled ? names : NULL, filled);
  for (size_t idx = 0; idx < filled; idx++) {
    allocator_free(allocator, (void **)&names[idx]);
  }
}

/* class 成员可见性判定门（#412，delta-design §2.7）：类外访问私有成员
   报 private——信息量优先，指明成员名与宿主类型，不假装 not found。
   公有（1）放行；非成员（-1）放行交 not found 通道诊断；类内访问经
   current_class_type 留缝放行（typecheck 现行不 walk 方法体，字段恒
   NULL=类外判定）；名单未安装（非 check 路径建的 class）放行保持旧行
   为。命中产 error value 堵 magic 链二次诊断。 */
clux_value_t *check_class_visibility_gate(clux_sema_t *sema,
                                          clux_type_t *type,
                                          const char *name,
                                          const location_t *loc) {
  if (!type || !name || clux_type_get_kind(type) != CLUX_TYPE_CLASS ||
      sema->current_class_type == type ||
      !clux_class_visibility_installed(type)) {
    return NULL;
  }
  if (clux_class_member_visibility(type, name) != 0) {
    return NULL;
  }
  const char *type_name = clux_type_get_name(type);
  return clux_context_create_error_message(sema->ctx,
                                           loc,
                                           "member '%s' of class '%s'"
                                           " is private",
                                           name,
                                           type_name ? type_name : "<unknown>");
}

/* 非泛型 STMT_ENUM → enum 类型。底层缺省 i32，须整数或 str；variant 值
   NULL 按序号、数值叶子按字面量，其余形态（含 str 底层常量）P7 降级。 */
clux_type_t *check_build_enum(clux_sema_t *sema, node_t *stmt) {
  node_t *decl = stmt_enum_node_get_enum_decl(stmt);
  node_t *body = decl ? enum_decl_node_get_body(decl) : NULL;
  if (!decl || !body) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  char *name = check_name_of(allocator, enum_decl_node_get_name(decl));
  clux_type_t *underlying =
      check_type_eval(sema, enum_decl_node_get_underlying(decl), 0);
  if (!underlying) {
    underlying = clux_context_builtin_type(ctx, CLUX_TYPE_I32);
  }
  clux_type_kind_t kind = clux_type_get_kind(underlying);
  int is_integer = (kind >= CLUX_TYPE_I8 && kind <= CLUX_TYPE_U64) ||
                   kind == CLUX_TYPE_ISIZE || kind == CLUX_TYPE_USIZE;
  vec_t *children = node_get_children(body);
  size_t count = vec_get_size(children);
  if (!name || (!is_integer && kind != CLUX_TYPE_STR) || !count) {
    allocator_free(allocator, (void **)&name);
    return NULL; /* 空表/底层非整数非 str 由引擎 error 通道兜底 */
  }
  clux_enum_variant_t *variants =
      allocator_alloc(allocator, count * sizeof(clux_enum_variant_t));
  size_t filled = 0;
  int ok = 1;
  for (size_t idx = 0; idx < count; idx++) {
    node_t *variant = vec_get(children, idx);
    if (!variant || node_get_kind(variant) != CLUX_NODE_ENUM_VARIANT) {
      continue;
    }
    char *vname = check_name_of(allocator, enum_variant_node_get_name(variant));
    node_t *value = enum_variant_node_get_value(variant);
    uint64_t raw = 0;
    if (!vname || kind == CLUX_TYPE_STR ||
        (value && !check_numeric_u64(allocator, value, &raw))) {
      ok = 0; /* str 底层常量与非数值形态留待 P8+（常量折叠通道） */
      allocator_free(allocator, (void **)&vname);
      continue;
    }
    variants[filled].name = vname;
    variants[filled].value = value ? raw : (uint64_t)filled;
    variants[filled].str = NULL;
    filled++;
  }
  clux_type_t *result = ok ? clux_context_create_enum_type(
                                 ctx, name, underlying, variants, filled)
                           : NULL;
  for (size_t idx = 0; idx < filled; idx++) {
    allocator_free(allocator, (void **)&variants[idx].name);
  }
  allocator_free(allocator, (void **)&variants);
  allocator_free(allocator, (void **)&name);
  return result;
}

/* 非泛型 STMT_UNION → tag union / cunion（按关键字文本分派）。成员
   FIELD 逐个求值，任一失败或空表降级。 */
clux_type_t *check_build_union(clux_sema_t *sema, node_t *stmt) {
  node_t *decl = stmt_union_node_get_union_decl(stmt);
  node_t *body = decl ? union_node_get_body(decl) : NULL;
  if (!decl || !body) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  char *name = check_name_of(allocator, union_node_get_name(decl));
  char *keyword = check_name_of(allocator, union_node_get_keyword(decl));
  int is_cunion = keyword && strcmp(keyword, "cunion") == 0;
  allocator_free(allocator, (void **)&keyword);
  vec_t *children = node_get_children(body);
  size_t count = vec_get_size(children);
  if (!name || !count) {
    allocator_free(allocator, (void **)&name);
    return NULL; /* 空成员表非法（引擎契约） */
  }
  clux_union_member_t *members =
      allocator_alloc(allocator, count * sizeof(clux_union_member_t));
  size_t filled = 0;
  int ok = 1;
  for (size_t idx = 0; idx < count; idx++) {
    node_t *member = vec_get(children, idx);
    if (!member || node_get_kind(member) != CLUX_NODE_FIELD) {
      continue;
    }
    char *mname = check_name_of(allocator, field_node_get_name(member));
    clux_type_t *type = check_type_eval(sema, field_node_get_type(member), 0);
    check_out_position_gate(sema, field_node_get_type(member), type);
    if (mname && type) {
      /* 域门禁（§5.16.4-5，2026-12-05 裁决）：cunion 无判别信息，class
         值形态成员的钩子派发无正确解，类型构造期拒绝——[N]A/?A 等容器
         嵌套由 trivial 递归推导覆盖；`*A` 指针借用平凡放行。tag union
         携带判别走 is 判定链派发变体钩子，不受此禁。与 exec 通道同文案。*/
      if (is_cunion && !clux_type_is_trivial(type)) {
        const char *tname = clux_type_get_name(type);
        if (!tname) {
          tname = "<unknown>";
        }
        clux_context_diag(sema->ctx,
                          CLUX_DIAG_ERROR,
                          node_get_location(member),
                          "cunion '%s' member '%s' has a non-trivial type "
                          "'%s' (cunion cannot hold class values; borrow "
                          "with '*%s' instead)",
                          name,
                          mname,
                          tname,
                          tname);
      }
      members[filled].name = mname;
      members[filled].type = type;
      filled++;
    } else {
      ok = 0;
      allocator_free(allocator, (void **)&mname);
    }
  }
  clux_type_t *result =
      ok && filled
          ? (is_cunion
                 ? clux_context_create_cunion_type(
                       ctx,
                       name,
                       (const clux_cunion_member_t *)(const void *)members,
                       filled)
                 : clux_context_create_union_type(ctx, name, members, filled))
          : NULL;
  for (size_t idx = 0; idx < filled; idx++) {
    allocator_free(allocator, (void **)&members[idx].name);
  }
  allocator_free(allocator, (void **)&members);
  allocator_free(allocator, (void **)&name);
  return result;
}

/* 非泛型 STMT_BITFIELD → bitfield 类型。底层缺省 u32 且仅 u8/u16/u32/
   u64；字段名 + 数值宽度，任一非法降级。 */
clux_type_t *check_build_bitfield(clux_sema_t *sema, node_t *stmt) {
  node_t *decl = stmt_bitfield_node_get_bitfield_decl(stmt);
  node_t *body = decl ? bitfield_decl_node_get_body(decl) : NULL;
  if (!decl || !body) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  char *name = check_name_of(allocator, bitfield_decl_node_get_name(decl));
  clux_type_t *underlying =
      check_type_eval(sema, bitfield_decl_node_get_underlying(decl), 0);
  if (!underlying) {
    underlying = clux_context_builtin_type(ctx, CLUX_TYPE_U32);
  }
  clux_type_kind_t kind = clux_type_get_kind(underlying);
  if (kind != CLUX_TYPE_U8 && kind != CLUX_TYPE_U16 && kind != CLUX_TYPE_U32 &&
      kind != CLUX_TYPE_U64) {
    allocator_free(allocator, (void **)&name);
    return NULL;
  }
  vec_t *children = node_get_children(body);
  size_t count = vec_get_size(children);
  if (!name || !count) {
    allocator_free(allocator, (void **)&name);
    return NULL; /* 空字段表非法（引擎契约） */
  }
  clux_bitfield_field_def_t *fields =
      allocator_alloc(allocator, count * sizeof(clux_bitfield_field_def_t));
  size_t filled = 0;
  int ok = 1;
  for (size_t idx = 0; idx < count; idx++) {
    node_t *field = vec_get(children, idx);
    if (!field || node_get_kind(field) != CLUX_NODE_BITFIELD_FIELD) {
      continue;
    }
    char *fname = check_name_of(allocator, bitfield_field_node_get_name(field));
    uint64_t width = 0;
    if (!fname ||
        !check_numeric_u64(
            allocator, bitfield_field_node_get_width(field), &width) ||
        width == 0) {
      ok = 0;
      allocator_free(allocator, (void **)&fname);
      continue;
    }
    fields[filled].name = fname;
    fields[filled].width = (size_t)width;
    filled++;
  }
  clux_type_t *result = ok ? clux_context_create_bitfield_type(
                                 ctx, name, underlying, fields, filled)
                           : NULL;
  for (size_t idx = 0; idx < filled; idx++) {
    allocator_free(allocator, (void **)&fields[idx].name);
  }
  allocator_free(allocator, (void **)&fields);
  allocator_free(allocator, (void **)&name);
  return result;
}

/* ---- P8：func 签名构建 ---- */

/* 声明 → func 类型（供模块级/局部函数名携带类型与闭包表达式定型）。
   report 转发给类型槽求值（模块级登记静默，帧内已由 check_func_decl
   报过）。捕获表支持 FUNC_CAPTURE 单项与 FUNC_PARAMS 容错两形态；
   无标注捕获从当前作用域现值取类型（|f| 捕获的是定义点的名字），
   缺返回类型/缺形参标注整体降级 NULL（登记占位，调用点静默放行）。 */
clux_type_t *check_func_signature(clux_sema_t *sema, node_t *decl, int report) {
  if (!decl || func_decl_node_get_generics(decl)) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  node_t *return_node = func_decl_node_get_return(decl);
  if (!return_node) {
    return NULL; /* 缺返回类型：exec 报硬错误，check 侧 P8 降级 */
  }
  clux_type_t *return_type = check_type_eval(sema, return_node, report);
  check_out_position_gate(sema, return_node, return_type);
  if (!return_type) {
    return NULL;
  }
  /* 匿名闭包无函数名——签名本身携带闭包类型（形参/返回/捕获俱全），
     缺名不应让整体降级为未知类型；用内部合成名构建（clux 中不存在
     未知类型的标识符）。 */
  static const char closure_name[] = "<closure>";
  char *name = check_name_of(allocator, func_decl_node_get_name(decl));
  if (!name) {
    name = allocator_alloc(allocator, sizeof(closure_name));
    memcpy(name, closure_name, sizeof(closure_name));
  }
  /* 捕获表：与 check_captures 同两形态——FUNC_CAPTURE 单项，或 parser
     归一化后的唯一 FUNC_PARAMS 子节点（逐项展开）。容量按展开后的
     捕获项总数预计算。 */
  node_t *captures_node = func_decl_node_get_captures(decl);
  vec_t *capture_children =
      captures_node ? node_get_children(captures_node) : NULL;
  size_t capture_capacity = 0;
  if (captures_node &&
      node_get_kind(captures_node) == CLUX_NODE_FUNC_CAPTURES) {
    for (size_t idx = 0; idx < vec_get_size(capture_children); idx++) {
      node_t *child = vec_get(capture_children, idx);
      if (!child) {
        continue;
      }
      if (node_get_kind(child) == CLUX_NODE_FUNC_CAPTURE) {
        capture_capacity++;
      } else if (node_get_kind(child) == CLUX_NODE_FUNC_PARAMS) {
        capture_capacity += func_params_node_get_param_count(child);
      }
    }
  }
  clux_func_capture_t *captures =
      capture_capacity
          ? allocator_alloc(allocator,
                            capture_capacity * sizeof(clux_func_capture_t))
          : NULL;
  size_t capture_filled = 0;
  if (captures_node &&
      node_get_kind(captures_node) == CLUX_NODE_FUNC_CAPTURES) {
    for (size_t idx = 0; idx < vec_get_size(capture_children); idx++) {
      node_t *child = vec_get(capture_children, idx);
      if (!child) {
        continue;
      }
      /* 两形态：FUNC_PARAMS 归一化（parser 把捕获并入唯一 FUNC_PARAMS
         子节点，逐 param 展开）与 FUNC_CAPTURE 单项。名字缺类型标注时
         均取定义点作用域现值。 */
      if (node_get_kind(child) == CLUX_NODE_FUNC_PARAMS) {
        size_t count = func_params_node_get_param_count(child);
        for (size_t pidx = 0; pidx < count; pidx++) {
          node_t *param = func_params_node_get_param(child, pidx);
          if (!param) {
            continue;
          }
          char *cname =
              check_name_of(allocator, func_param_node_get_name(param));
          node_t *ctype_node = func_param_node_get_type(param);
          clux_type_t *ctype =
              ctype_node ? check_type_eval(sema, ctype_node, report) : NULL;
          check_out_position_gate(sema, ctype_node, ctype);
          if (!ctype && !ctype_node && cname) {
            /* 裸名捕获：类型取定义点作用域现值。 */
            clux_value_t *found =
                clux_scope_get(clux_context_get_scope(ctx), cname);
            clux_type_t *found_type = found ? clux_value_get_type(found) : NULL;
            if (found_type &&
                clux_type_get_kind(found_type) != CLUX_TYPE_ERROR &&
                clux_type_get_kind(found_type) != CLUX_TYPE_TYPE) {
              ctype = found_type;
            }
          }
          if (!cname || !ctype) {
            allocator_free(allocator, (void **)&cname);
            continue; /* 不可定型的捕获项跳过（签名仍可构建） */
          }
          captures[capture_filled].name = cname;
          captures[capture_filled].type = ctype;
          capture_filled++;
        }
        continue;
      }
      if (node_get_kind(child) != CLUX_NODE_FUNC_CAPTURE) {
        continue;
      }
      char *cname = check_name_of(allocator, func_capture_node_get_name(child));
      node_t *ctype_node = func_capture_node_get_type(child);
      clux_type_t *ctype =
          ctype_node ? check_type_eval(sema, ctype_node, report) : NULL;
      check_out_position_gate(sema, ctype_node, ctype);
      if (!ctype && !ctype_node && cname) {
        /* |f| 无标注捕获：类型取定义点作用域现值。 */
        clux_value_t *found =
            clux_scope_get(clux_context_get_scope(ctx), cname);
        clux_type_t *found_type = found ? clux_value_get_type(found) : NULL;
        if (found_type && clux_type_get_kind(found_type) != CLUX_TYPE_ERROR &&
            clux_type_get_kind(found_type) != CLUX_TYPE_TYPE) {
          ctype = found_type;
        }
      }
      if (!cname || !ctype) {
        allocator_free(allocator, (void **)&cname);
        continue; /* 不可定型的捕获项跳过（签名仍可构建） */
      }
      captures[capture_filled].name = cname;
      captures[capture_filled].type = ctype;
      capture_filled++;
    }
  }
  /* 形参类型序列：任一缺类型整体降级。 */
  node_t *params_node = func_decl_node_get_params(decl);
  size_t param_count =
      params_node ? func_params_node_get_param_count(params_node) : 0;
  clux_type_t **params =
      param_count
          ? allocator_alloc(allocator, param_count * sizeof(clux_type_t *))
          : NULL;
  int params_ok = 1;
  for (size_t idx = 0; idx < param_count; idx++) {
    node_t *param = func_params_node_get_param(params_node, idx);
    node_t *ptype_node = param ? func_param_node_get_type(param) : NULL;
    clux_type_t *ptype =
        ptype_node ? check_type_eval(sema, ptype_node, report) : NULL;
    if (!ptype) {
      params_ok = 0;
      break;
    }
    params[idx] = ptype;
  }
  clux_type_t *signature = NULL;
  if (params_ok && name) {
    signature = clux_context_create_func_type(
        ctx, name, captures, capture_filled, params, param_count, return_type);
    /* 捕获名经 create_func_type 驻留，临时名统一释放。 */
    for (size_t idx = 0; idx < capture_filled; idx++) {
      allocator_free(allocator, (void **)&captures[idx].name);
    }
  } else {
    for (size_t idx = 0; idx < capture_filled; idx++) {
      allocator_free(allocator, (void **)&captures[idx].name);
    }
  }
  allocator_free(allocator, (void **)&params);
  allocator_free(allocator, (void **)&captures);
  allocator_free(allocator, (void **)&name);
  return signature;
}

/* §8.9 P12：interface 真实构建——成员签名逐个经 check_func_signature 求
   值（与显式 func 类型表达式结构一致即恒等），clux_context_create_
   interface_type 入库（结构去重、成员名经 strs 驻留）。§8.14 P17：非泛型
   定义与泛型实例体（物化后 GENERICS 已摘除，形参已代换为实参树）同构
   构建；成员非法（缺名/缺返回/带体/带捕获/带泛型/非签名节点）整体降级
   NULL——登记占位保持旧行为，定义体硬错误由 exec 通道兜底。 */
clux_type_t *check_build_interface_decl(clux_sema_t *sema, node_t *decl) {
  node_t *body = decl ? interface_decl_node_get_body(decl) : NULL;
  if (!decl || !body) {
    return NULL;
  }
  size_t count = interface_members_node_get_member_count(body);
  if (count == 0) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  clux_interface_member_t *members =
      allocator_alloc(allocator, count * sizeof(clux_interface_member_t));
  for (size_t idx = 0; idx < count; idx++) {
    members[idx].name = NULL;
    members[idx].func = NULL;
  }
  int failed = 0;
  for (size_t idx = 0; idx < count && !failed; idx++) {
    node_t *member = interface_members_node_get_member(body, idx);
    if (!member || node_get_kind(member) != CLUX_NODE_EXPR_FUNC_DECL ||
        func_decl_node_get_body(member) ||
        func_decl_node_get_captures(member) ||
        func_decl_node_get_generics(member)) {
      failed = 1;
      break;
    }
    members[idx].name =
        check_name_of(allocator, func_decl_node_get_name(member));
    members[idx].func = check_func_signature(sema, member, 0);
    if (!members[idx].name || !members[idx].func ||
        clux_type_get_kind(members[idx].func) != CLUX_TYPE_FUNC) {
      failed = 1;
    }
  }
  clux_type_t *type = NULL;
  if (!failed) {
    char *name = check_name_of(allocator, interface_decl_node_get_name(decl));
    type = clux_context_create_interface_type(
        ctx, name ? name : "interface", members, count);
    allocator_free(allocator, (void **)&name);
  }
  for (size_t idx = 0; idx < count; idx++) {
    allocator_free(allocator, (void **)&members[idx].name);
  }
  allocator_free(allocator, (void **)&members);
  return type;
}

clux_type_t *check_build_interface(clux_sema_t *sema, node_t *stmt) {
  return check_build_interface_decl(
      sema, stmt_interface_node_get_interface_decl(stmt));
}

void check_module_register_list(clux_sema_t *sema, node_t *block) {
  if (!block) {
    return;
  }
  vec_t *children = node_get_children(block);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    check_module_register(sema, vec_get(children, idx));
  }
}

void check_module_register(clux_sema_t *sema, node_t *stmt) {
  if (!stmt) {
    return;
  }
  switch (node_get_kind(stmt)) {
  case CLUX_NODE_STMT_VAR: {
    /* 模块级 var（含 comptime var）：TYPE 槽静默求值升级占位（值表达式
       P8 不检查——walk 的常量回填/CTFE 通道负责）。P15（§8.12）：
       有初值且非 undefined 时装饰器链式包装登记类型（TDZ 与 exec
       同构跳过；无标注 var 类型在定点通道定型，签名交验降级），
       失败回退未装饰类型登记防级联。 */
    clux_type_t *annotated =
        check_type_eval(sema, stmt_var_node_get_type(stmt), 0);
    check_out_position_gate(sema, stmt_var_node_get_type(stmt), annotated);
    node_t *value_node = stmt_var_node_get_value(stmt);
    clux_type_t *bound = annotated;
    if (value_node &&
        node_get_kind(value_node) != CLUX_NODE_LITERAL_UNDEFINED) {
      clux_type_t *subject = annotated;
      for (size_t didx = 0; didx < stmt_var_node_get_decorator_count(stmt);
           didx++) {
        subject = check_decorator(
            sema, stmt_var_node_get_decorator(stmt, didx), subject);
        if (subject) {
          bound = subject;
        }
      }
    }
    /* §4.17 P1（#424 统一 trivial，2026-12-05 裁决）：全局/模块级 var 禁
       非平凡——全局生存期无作用域出口，RAII 析构无插入点（显式 #dispose
       不受限，但全局本就罕见）。判定走 trivial 正交字段（非平凡 ⊇ 需
       析构，class 一律非平凡）。报错后照常登记名字，防级联未定义错误
       （emit 被 has_error 阻断）。 */
    if (check_is_discard_name(sema, stmt_var_node_get_name(stmt))) {
      clux_context_diag(sema->ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(stmt),
                        "'_' is reserved for discarding values and "
                        "cannot be declared");
    }
    if (bound && !clux_type_is_trivial(bound)) {
      allocator_t *diag_alloc = clux_context_get_allocator(sema->ctx);
      char *diag_name = check_name_of(diag_alloc, stmt_var_node_get_name(stmt));
      clux_context_diag(sema->ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(stmt),
                        "module-level variable '%s' has a non-trivial type "
                        "(RAII); use a local variable or #dispose",
                        diag_name ? diag_name : "?");
      allocator_free(diag_alloc, (void **)&diag_name);
    }
    check_define_value_name(sema, stmt_var_node_get_name(stmt), bound, 0);
    return;
  }
  case CLUX_NODE_STMT_FUNC: {
    node_t *decl = stmt_func_node_get_func_decl(stmt);
    node_t *name = decl ? func_decl_node_get_name(decl) : NULL;
    /* US202612170002 T2.1：普通 func（含泛型模板）形参表拒孤立 `...`
       ——匿名变参仅 extern cfunc 尾位合法。 */
    if (decl) {
      check_variadic_params(sema, func_decl_node_get_params(decl), 0);
    }
    if (decl && func_decl_node_get_generics(decl)) {
      check_define_template(sema, name, decl, 1);
    } else if (decl) {
      /* 非泛型函数：静默构建签名登记——函数名携带类型后，函数体与跨
         函数调用可签名交验（P8）。P15（§8.12）：装饰器链式包装签名
         （exec 落地后名字即包装值），define 前求值与 exec 同序；失败
         回退原签名登记防级联。 */
      clux_type_t *signature = check_func_signature(sema, decl, 0);
      clux_type_t *bound = signature;
      clux_type_t *subject = signature;
      for (size_t didx = 0; didx < stmt_func_node_get_decorator_count(stmt);
           didx++) {
        subject = check_decorator(
            sema, stmt_func_node_get_decorator(stmt, didx), subject);
        if (subject) {
          bound = subject;
        }
      }
      check_define_value_name(sema, name, bound, 0);
    } else {
      check_define_value_name(sema, name, NULL, 0);
    }
    return;
  }
  case CLUX_NODE_STMT_TYPE: {
    node_t *name = stmt_type_node_get_name(stmt);
    if (stmt_type_node_get_generics(stmt)) {
      check_define_template(sema, name, stmt, 0);
    } else {
      clux_type_t *type =
          check_type_eval(sema, stmt_type_node_get_value(stmt), 0);
      /* §8.13 P16：类型位置装饰器 eval-only（func 交验留 exec 运行期
         报告），define 前求值以对齐 exec 拦截语义。 */
      for (size_t didx = 0; didx < stmt_type_node_get_decorator_count(stmt);
           didx++) {
        check_decorator(sema, stmt_type_node_get_decorator(stmt, didx), NULL);
      }
      check_define_type_name(sema, name, type, 0);
    }
    return;
  }
  case CLUX_NODE_STMT_STRUCT: {
    node_t *decl = stmt_struct_node_get_struct_decl(stmt);
    node_t *name = decl ? struct_decl_node_get_name(decl) : NULL;
    if (decl && struct_decl_node_get_generics(decl)) {
      check_define_template(sema, name, stmt, 0);
    } else {
      clux_type_t *type = check_build_struct(sema, stmt);
      /* §8.12 P15：顶层装饰器在 define 前求值（类型语句 eval-only，对齐
         exec P14 三段式的拦截语义）；attr 成员装饰器就地链式检查。 */
      for (size_t didx = 0; didx < stmt_struct_node_get_decorator_count(stmt);
           didx++) {
        check_decorator(sema, stmt_struct_node_get_decorator(stmt, didx), NULL);
      }
      check_define_type_name(sema, name, type, 0);
    }
    return;
  }
  case CLUX_NODE_STMT_CLASS: {
    /* #411 class 登记通道：泛型走模板；非泛型带体走 build（字段壳 +
       define）→ install 方法（含 ②d 合成四钩子，__init__ 进方法表供
       位置构造签名交验）；无体前向声明降级占位（随后续批次）。装饰器
       eval-only（与 struct 侧同构）。 */
    node_t *decl = stmt_class_node_get_class_decl(stmt);
    node_t *name = decl ? class_decl_node_get_name(decl) : NULL;
    if (decl && class_decl_node_get_generics(decl)) {
      check_define_template(sema, name, stmt, 0);
    } else {
      clux_type_t *type = check_build_class(sema, stmt);
      for (size_t didx = 0; didx < stmt_class_node_get_decorator_count(stmt);
           didx++) {
        check_decorator(sema, stmt_class_node_get_decorator(stmt, didx), NULL);
      }
      check_define_type_name(sema, name, type, 0);
      /* 类型名 define 后安装方法名单（签名可解析 class 自身）。 */
      check_class_install_methods(sema, stmt, type);
      /* #412 可见性：pub 名单安装（空名单也置位，private 判定生效）。 */
      check_class_install_visibility(sema, stmt, type);
    }
    return;
  }
  case CLUX_NODE_STMT_ENUM: {
    node_t *decl = stmt_enum_node_get_enum_decl(stmt);
    node_t *name = decl ? enum_decl_node_get_name(decl) : NULL;
    for (size_t didx = 0; didx < stmt_enum_node_get_decorator_count(stmt);
         didx++) {
      check_decorator(sema, stmt_enum_node_get_decorator(stmt, didx), NULL);
    }
    check_define_type_name(sema, name, check_build_enum(sema, stmt), 0);
    return;
  }
  case CLUX_NODE_STMT_UNION: {
    node_t *decl = stmt_union_node_get_union_decl(stmt);
    node_t *name = decl ? union_node_get_name(decl) : NULL;
    if (decl && union_node_get_generics(decl)) {
      check_define_template(sema, name, stmt, 0);
    } else {
      for (size_t didx = 0; didx < stmt_union_node_get_decorator_count(stmt);
           didx++) {
        check_decorator(sema, stmt_union_node_get_decorator(stmt, didx), NULL);
      }
      check_define_type_name(sema, name, check_build_union(sema, stmt), 0);
    }
    return;
  }
  case CLUX_NODE_STMT_BITFIELD: {
    node_t *decl = stmt_bitfield_node_get_bitfield_decl(stmt);
    node_t *name = decl ? bitfield_decl_node_get_name(decl) : NULL;
    for (size_t didx = 0; didx < stmt_bitfield_node_get_decorator_count(stmt);
         didx++) {
      check_decorator(sema, stmt_bitfield_node_get_decorator(stmt, didx), NULL);
    }
    check_define_type_name(sema, name, check_build_bitfield(sema, stmt), 0);
    return;
  }
  case CLUX_NODE_STMT_INTERFACE: {
    /* §8.9 P12：真实构建后登记——约束表达式经 check_type_eval 可解析出
       interface 类型（结构判定/派生判定的输入）。构建失败降级占位。
       §8.14 P17：泛型定义登记模板值（与 struct/union 同构），实例体
       （物化后 GENERICS 已摘除非泛型）走真实构建；约束/类型位置的
       IWriter[W] 实例使用点经 check_type_eval 的 SUBSCRIPT 通道解析。 */
    node_t *decl = stmt_interface_node_get_interface_decl(stmt);
    node_t *name = decl ? interface_decl_node_get_name(decl) : NULL;
    if (decl && interface_decl_node_get_generics(decl)) {
      check_define_template(sema, name, stmt, 0);
    } else {
      for (size_t didx = 0;
           didx < stmt_interface_node_get_decorator_count(stmt);
           didx++) {
        check_decorator(
            sema, stmt_interface_node_get_decorator(stmt, didx), NULL);
      }
      check_define_type_name(sema, name, check_build_interface(sema, stmt), 0);
    }
    return;
  }
  case CLUX_NODE_STMT_EXTERN_CFUNC: {
    /* §4.17.6 FFI 禁令（2026-12-05 裁决，#424）：cfunc 形参与返回类型
       拒绝非平凡——判定统一走 #408 trivial 正交字段（与 cunion 域门禁
       同一谓词，非平凡 ⊇ 需析构）。指针恒平凡（*T、*void 借用通道）。
       预扫描通道（report=0）：类型可解析才判，照常登记。 */
    node_t *params = stmt_extern_cfunc_node_get_params(stmt);
    /* US202612170002 T2.1：孤立 `...` 仅尾位合法（cfunc 尾位放行，
       调用点签名交验按 T2.2 分流）。 */
    check_variadic_params(sema, params, 1);
    size_t count = params ? func_params_node_get_param_count(params) : 0;
    /* US202612170002 T2.2：定参类型收集（孤立 `...` 跳过——它编码进
       variadic 类型属性而非定参位）。VLA 恒 +1 防 count==0 零长 UB。 */
    clux_type_t *ptypes[count + 1];
    size_t fixed = 0;
    int has_anon_rest = 0;
    int fixed_ok = 1;
    for (size_t pidx = 0; pidx < count; pidx++) {
      node_t *param = func_params_node_get_param(params, pidx);
      if (param && node_get_kind(param) == CLUX_NODE_EXPR_REST &&
          !rest_node_get_expr(param)) {
        has_anon_rest = 1; /* 孤立 `...`（尾位合法性已由上方诊断） */
        continue;
      }
      node_t *ptype = param ? func_param_node_get_type(param) : NULL;
      clux_type_t *type = ptype ? check_type_eval(sema, ptype, 0) : NULL;
      if (!type) {
        fixed_ok = 0;
      } else if (!clux_type_is_trivial(type)) {
        const char *tname = clux_type_get_name(type);
        if (!tname) {
          tname = "<unknown>";
        }
        clux_context_diag(sema->ctx,
                          CLUX_DIAG_ERROR,
                          node_get_location(param),
                          "FFI boundary rejects non-trivial type '%s': "
                          "C ABI cannot move clux objects; pass '*%s' "
                          "or use the '*void' channel instead",
                          tname,
                          tname);
      }
      ptypes[fixed++] = type;
    }
    node_t *rnode = stmt_extern_cfunc_node_get_return(stmt);
    clux_type_t *rtype = rnode ? check_type_eval(sema, rnode, 0) : NULL;
    check_out_position_gate(sema, rnode, rtype);
    if (rtype && !clux_type_is_trivial(rtype)) {
      const char *tname = clux_type_get_name(rtype);
      if (!tname) {
        tname = "<unknown>";
      }
      clux_context_diag(sema->ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(rnode),
                        "FFI boundary rejects non-trivial type '%s': "
                        "C ABI cannot move clux objects; pass '*%s' "
                        "or use the '*void' channel instead",
                        tname,
                        tname);
    }
    /* US202612170002 T2.2：cname/全部定参类型/rtype 就绪时登记真实 FUNC
       类型（调用点经 check_call_value 签名交验）；孤立 `...` 走 variadic
       构造。任一不就绪降级 ERROR 占位（保持旧行为）。 */
    clux_type_t *ftype = NULL;
    if (fixed_ok && rtype) {
      allocator_t *alloc = clux_context_get_allocator(sema->ctx);
      char *cname =
          check_name_of(alloc, stmt_extern_cfunc_node_get_name(stmt));
      if (cname) {
        ftype = has_anon_rest
                    ? clux_context_create_variadic_func_type(
                          sema->ctx, cname, ptypes, fixed, rtype)
                    : clux_context_create_func_type(
                          sema->ctx, cname, NULL, 0, ptypes, fixed, rtype);
        allocator_free(alloc, (void **)&cname);
      }
    }
    check_define_value_name(
        sema, stmt_extern_cfunc_node_get_name(stmt), ftype, 0);
    return;
  }
  case CLUX_NODE_STMT_EXTERN_VAR: {
    /* §4.17.6 FFI 禁令同判（#424 统一 trivial）：extern 变量类型拒绝
       非平凡。 */
    node_t *tnode = stmt_extern_var_node_get_type(stmt);
    clux_type_t *type = tnode ? check_type_eval(sema, tnode, 0) : NULL;
    check_out_position_gate(sema, tnode, type);
    if (type && !clux_type_is_trivial(type)) {
      const char *tname = clux_type_get_name(type);
      if (!tname) {
        tname = "<unknown>";
      }
      clux_context_diag(sema->ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(tnode),
                        "FFI boundary rejects non-trivial type '%s': "
                        "C ABI cannot move clux objects; pass '*%s' "
                        "or use the '*void' channel instead",
                        tname,
                        tname);
    }
    check_define_value_name(sema, stmt_extern_var_node_get_name(stmt), NULL, 0);
    return;
  }
  case CLUX_NODE_STMT_COMPTIME_IF:
    /* 槽布局与 STMT_IF 相同：THEN/ELSE 为块，体内声明照常注册。 */
    check_module_register_list(sema, node_get_child(stmt, 2));
    check_module_register_list(sema, node_get_child(stmt, 3));
    return;
  case CLUX_NODE_STMT_COMPTIME_FOREACH:
    /* 槽布局与 STMT_FOREACH 相同：BODY 为块。 */
    check_module_register_list(sema, node_get_child(stmt, 4));
    return;
  default:
    return; /* import/reexport/extern_lib/test/表达式语句不登记 */
  }
}

/* ---- §8.12 P15：装饰器检查通道 ---- */

/* 单装饰器静态检查（与 exec_apply_decorator 协议对齐，§9.1/§9.6）：
   - 表达式缺失：报 "decorator requires an expression"（与 exec 逐字
     一致——parser 容错产出的残缺节点 walk 通道不覆盖）。
   - 求值真 error：转 diag 后返回 NULL（后续装饰器降级 eval-only）。
   - 求值为 func 且 subject 可演算：以 subject 的 shadow 为唯一实参走
     check_call_value 签名交验（个数/实参类型，消息与运行期 invoke
     一致），通过返回包装后类型（供后续装饰器链与名字登记消费）。
   - 其余（编译期标记/模板/不可演算/subject 未知）：假定透传，原样
     返回（§9.1 标记类；类型装饰器不改写类型本体 §9.6；模板装饰器
     随实例化通道逐实例检查）。 */
clux_type_t *
check_decorator(clux_sema_t *sema, node_t *decorator, clux_type_t *subject) {
  if (!decorator) {
    return subject;
  }
  node_t *expr = decorator_node_get_expr(decorator);
  if (!expr) {
    clux_context_diag(sema->ctx,
                      CLUX_DIAG_ERROR,
                      node_get_location(decorator),
                      "decorator requires an expression");
    return NULL;
  }
  clux_value_t *wrapper = check_expr(sema, expr);
  if (check_is_real_error(wrapper)) {
    check_error_diag(sema, expr, wrapper);
    return NULL;
  }
  if (!wrapper || check_is_opaque_value(wrapper) ||
      clux_type_kind_unwrap(clux_value_get_type(wrapper)) != CLUX_TYPE_FUNC) {
    return subject; /* 标记透传 / 模板实例通道 / 不可演算降级 */
  }
  if (!subject) {
    return subject; /* 被装饰物类型不可演算：签名交验降级 */
  }
  clux_value_t *argv[1] = {
      clux_context_create_shadow_value(sema->ctx, subject)};
  clux_value_t *result = check_call_value(sema, expr, wrapper, argv, 1);
  return result ? clux_value_get_type(result) : NULL;
}

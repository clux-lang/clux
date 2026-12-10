/* raii_lifecycle.c（T2.3-c，表位 13，US202612090001 §2.7.4）：生命
   周期退化单趟（PASS_REBUILD，LIFECYCLE 裸克隆）——lc 四槽退化
   （var/args/ret/fields：初始化 = 目标位构造，§3.15.5）、#dispose
   脱糖、鸭子 assign 改写。克隆骨架 raii_clone 由 raii_hoist.c 提供
   （共享三趟，经 env->phase 分流：LIFECYCLE 走 lifecycle_desugar_dispose
   且 lift_guard 恒开）。

   R1（§2.7.4）：lifecycle 消费 ANON_FIELDS 整槽后，anon 趟合成的
   尾部空壳 struct nonamed$N 在输出树按名回溯删除（anon struct 尚
   未注册 scope，raii_type_eval 查名不到——lc 前缀判定按 nonamed$
   叶文本识别匿名源）。

   幂等性：退化后 VALUE/实参/字段值槽是 '$' 前缀合成名或 undefined
   （可退化形态消失），#dispose 脱糖产物树上无残留，复跑天然幂等。 */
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
#include "parser/node_stmt_expr.h"
#include "parser/node_stmt_return.h"
#include "parser/node_stmt_struct.h"
#include "parser/node_stmt_var.h"
#include "parser/node_struct_decl.h"
#include "parser/node_subscript.h"
#include "parser/node_switch_branch.h"
#include "parser/node_ternary.h"
#include "parser/node_tuple.h"
#include "sema/fixpoint.h"

/* ---- #dispose 脱糖（CLUX_NODE_EXPR_BUILTIN "dispose"，closure 协议）----
   raii_clone 在 LIFECYCLE 相遇 EXPR_BUILTIN(#dispose) 时调用——
   #dispose x / #dispose(x) → $dispose$T(x.&) 调用语句；desugar
   谓词假（非 #dispose）返回裸实参克隆。 */
/* #dispose 判定：builtin 名 "dispose" 且实参恰 1。 */
int raii_is_dispose_builtin(node_t *node) {
  node_t *name = builtin_node_get_name(node);
  return name && location_is(node_get_location(name), "dispose") &&
         builtin_node_get_arg_count(node) == 1;
}

/* #dispose(arg) → $dispose$T(arg) / $dispose$T(arg.&) / 裸实参：
   裸名字实参查 binds（回退 scope 值类型），非裸叶实参（T10b）经
   类型重放器——PTR 取基类型直传（谓词命中才展开）、disposable 自动
   .&；谓词假 / 类型不可解析返回裸实参克隆（不留 exec 无法执行的
   builtin）。成功返回替换表达式；失败返回 NULL。 */
node_t *lifecycle_desugar_dispose(raii_env_t *env, node_t *src) {
  node_t *arg = builtin_node_get_arg(src, 0);
  if (!arg) {
    return NULL;
  }
  clux_type_t *type = raii_expr_type(env, arg);
  int is_ptr = type && clux_type_kind_unwrap(type) == CLUX_TYPE_PTR;
  clux_type_t *target = is_ptr ? clux_type_get_ptr_base(type) : type;
  const location_t *loc = node_get_location(src);
  if (!target || !raii_type_needs_dispose(env, target)) {
    return raii_clone(env, arg);
  }
  const char *callee = raii_dispose_register(env, target, loc);
  if (!callee) {
    return raii_clone(env, arg);
  }
  node_t *callee_node = raii_ident(env, callee, loc);
  node_t *arg_clone = raii_clone(env, arg);
  if (!callee_node || !arg_clone) {
    return NULL;
  }
  node_t *final_arg =
      is_ptr ? arg_clone : raii_wrap_postfix(env, arg_clone, ".&");
  if (!final_arg) {
    return NULL;
  }
  node_t *call = create_call_node(env->facade);
  if (!call) {
    return NULL;
  }
  raii_synth_loc(call, loc);
  call_node_set_callee(call, callee_node);
  call_node_add_arg(call, final_arg);
  return call;
}

/* 构造源退化形态判定（#402 三槽共用，§3.15.5 裁决二——构造源与名字源
   同退化）：value 是构造表达式且目标 type 是 struct/class →
   - form 3：同型具名构造（TYPE 槽 == type）+ 指针 self __init__ →
     到位 unpack（与 var 槽 LIFECYCLE_INIT 同款，显式类型化 .T{...} 仅
     __init__ 一次）；
   - form 4：匿名构造（TYPE 槽 NULL）+ 指针 self __init_copy__ →
     三连（与 var 槽 LIFECYCLE_ANON_COPY 同款，§5.16.5-6）。
   异型具名构造（base != type）不命中——上行转换属批F-4。 */
static int
lifecycle_construct_form(raii_env_t *env, node_t *value, clux_type_t *type) {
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
  /* T2.3-c：lifecycle 输入 TYPE 恒非空（anon 趟已回填 nonamed$N），匿名
     源按前缀识别（nonamed$ 未注册 scope，raii_type_eval 查名不到）。 */
  if (!type_slot || raii_leaf_prefix(type_slot, "nonamed$")) {
    /* 匿名构造源只需 __init_copy__（三连复制步）——不前置 __init__
       门禁：到位构造（form 3）才要求指针 self __init__（#413）。 */
    raii_hook_t *copy_hook = raii_find_hook(env, struct_name, "__init_copy__");
    return copy_hook && copy_hook->self_ptr ? 4 : 0;
  }
  raii_hook_t *hook = raii_find_hook(env, struct_name, "__init__");
  if (!hook || !hook->self_ptr) {
    return 0;
  }
  clux_type_t *base = raii_type_eval(env, type_slot);
  return base == type ? 3 : 0;
}

/* #444 批次2：非平凡字段源形态判定——名字叶（用户名 / 克隆期提升后
   的 $tmp 叶）或可提升临时根（CALL/具名 CONSTRUCT 且 disposable，克隆
   期由 lift 换成 $tmp 名字叶），类型严格等于字段类型（非平凡只在
   具体字段上——严格相等，鸭子构造不进字段转交面）。 */
static int
lifecycle_field_src_ok(raii_env_t *env, node_t *elem, clux_type_t *ftype) {
  if (!elem || !ftype) {
    return 0;
  }
  if (raii_is_name_form(elem)) {
    return raii_expr_type(env, elem) == ftype;
  }
  return hoist_is_root(env, elem) && raii_expr_type(env, elem) == ftype;
}

/* #444 批次2：ANON_FIELDS 资格谓词（调用点已保证 TYPE 槽 NULL + 宿主
   struct）：元素数 == 字段数且全位置（拒 CONSTRUCT_FIELD 具名与
   REST 展开）；class 字段须指针 self __init_copy__ 且源形态合格、
   非平凡 struct 字段须源形态合格（$copy$F 两参取址）；平凡字段排除
   匿名构造源（TYPE 槽 NULL 的 CONSTRUCT——整槽消费后 nonamed 空壳
   不可执行）。零元素不命中（保守直通既有行为）。 */
static int
lifecycle_anon_fields_ok(raii_env_t *env, node_t *value, clux_type_t *type) {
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
      raii_hook_t *hook =
          raii_find_hook(env, clux_type_get_name(field->type), "__init_copy__");
      if (!hook || !hook->self_ptr ||
          !lifecycle_field_src_ok(env, elem, field->type)) {
        return 0;
      }
      continue;
    }
    if (raii_type_needs_life(env, field->type, RAII_LIFE_COPY) &&
        !lifecycle_field_src_ok(env, elem, field->type)) {
      return 0;
    }
    if (node_get_kind(elem) == CLUX_NODE_EXPR_CONSTRUCT) {
      node_t *elem_type = node_get_child(elem, CLUX_EXPR_CONSTRUCT_TYPE);
      if (!elem_type || raii_leaf_prefix(elem_type, "nonamed$")) {
        return 0; /* 平凡字段不吃匿名构造源 */
      }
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
static int lifecycle_emit_field_stmt(raii_env_t *env,
                                     vec_t *posts,
                                     const char *self_name,
                                     const clux_struct_field_t *field,
                                     node_t *elem,
                                     const location_t *loc) {
  clux_type_kind_t fkind = clux_type_kind_unwrap(field->type);
  raii_hook_t *hook = fkind == CLUX_TYPE_CLASS
                          ? raii_find_hook(env,
                                           clux_type_get_name(field->type),
                                           "__init_copy__")
                          : NULL;
  node_t *wrap;
  if (hook) {
    node_t *callee = raii_ident(env, hook->id_name, loc);
    node_t *l =
        callee ? raii_member_access(env, self_name, field->name, loc) : NULL;
    node_t *call = l ? create_call_node(env->facade) : NULL;
    if (!call) {
      return 0;
    }
    raii_synth_loc(call, loc);
    call_node_set_callee(call, callee);
    if (hook->self_ptr) {
      l = raii_wrap_postfix(env, l, ".&");
    }
    if (l && hook->src_ptr) {
      elem = raii_wrap_postfix(env, elem, ".&");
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
    raii_synth_loc(wrap, loc);
    stmt_expr_node_set_expr(wrap, call);
  } else if (fkind == CLUX_TYPE_STRUCT &&
             raii_type_needs_life(env, field->type, RAII_LIFE_COPY)) {
    const char *fcallee =
        raii_life_register(env, field->type, loc, RAII_LIFE_COPY);
    node_t *callee_node = fcallee ? raii_ident(env, fcallee, loc) : NULL;
    node_t *l = callee_node
                    ? raii_member_access(env, self_name, field->name, loc)
                    : NULL;
    node_t *l_addr = l ? raii_wrap_postfix(env, l, ".&") : NULL;
    node_t *r_addr = l_addr ? raii_wrap_postfix(env, elem, ".&") : NULL;
    node_t *call = r_addr ? create_call_node(env->facade) : NULL;
    if (!call) {
      return 0;
    }
    raii_synth_loc(call, loc);
    call_node_set_callee(call, callee_node);
    call_node_add_arg(call, l_addr);
    call_node_add_arg(call, r_addr);
    wrap = create_stmt_expr_node(env->facade);
    if (!wrap) {
      return 0;
    }
    raii_synth_loc(wrap, loc);
    stmt_expr_node_set_expr(wrap, call);
  } else {
    /* 平凡字段直赋（raii_synth_copy_assign 同构）。 */
    node_t *l = raii_member_access(env, self_name, field->name, loc);
    node_t *sym = l ? raii_symbol(env, "=", loc) : NULL;
    node_t *assign = sym ? create_assign_node(env->facade) : NULL;
    if (!assign) {
      return 0;
    }
    raii_synth_loc(assign, loc);
    assign_node_set_left(assign, l);
    assign_node_set_symbol(assign, sym);
    assign_node_set_value(assign, elem);
    wrap = create_stmt_expr_node(env->facade);
    if (!wrap) {
      return 0;
    }
    raii_synth_loc(wrap, loc);
    stmt_expr_node_set_expr(wrap, assign);
  }
  return vec_push(posts, wrap) ? 1 : 0;
}

/* 退化规划：STMT_VAR 定义槽形态 → 退化方案（LIFECYCLE_NONE = 不退化）。 */
void lifecycle_plan(raii_env_t *env, node_t *stmt, lifecycle_plan_t *plan) {
  plan->kind = LIFECYCLE_NONE;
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
  char *stmt_text = raii_leaf_text(env, stmt_var_node_get_name(stmt));
  int synth_named = stmt_text && stmt_text[0] == '$';
  if (stmt_text) {
    allocator_free(env->channel, (void **)&stmt_text);
  }
  if (synth_named) {
    return;
  }
  clux_type_t *type = raii_type_eval(env, stmt_var_node_get_type(stmt));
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
    /* T2.3-c：nonamed$ 前缀叶 = anon 趟回填的匿名源，走匿名分支
       （raii_type_eval 查名不到，不进同型判定）。 */
    if (type_slot && !raii_leaf_prefix(type_slot, "nonamed$")) {
      /* 同型构造：构造 base 类型 == 目标类型（引擎类型指针相等）。 */
      clux_type_t *base = raii_type_eval(env, type_slot);
      if (base != type) {
        return;
      }
      raii_hook_t *hook = raii_find_hook(env, struct_name, "__init__");
      if (hook && hook->self_ptr) {
        plan->kind = LIFECYCLE_INIT;
        plan->hook = hook;
      }
      return;
    }
    /* 匿名构造源（TYPE 槽 NULL，克隆期回填 nonamed$N）+ 指针 self
       __init_copy__ → 三连退化（#413 §5.16.5-6：临时物化 → 复制到
       目标位 → 临时析构；param_type = 三连目标类型）。无
       __init_copy__ 不退化——检查通道报错。异型构造源（有 TYPE 槽
       且 base != type）已在上面 return，不进三连（批F-4 上行裁决）。 */
    raii_hook_t *hook = raii_find_hook(env, struct_name, "__init_copy__");
    if (hook && hook->self_ptr) {
      plan->kind = LIFECYCLE_ANON_COPY;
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
        lifecycle_anon_fields_ok(env, value, type)) {
      plan->kind = LIFECYCLE_ANON_FIELDS;
      plan->param_type = type;
      plan->anon = anon_find(env, value);
    }
    return;
  }
  if (raii_is_name_form(value)) {
    /* 源值类型可重放（binds/scope 查无名 → 保守不退化）。 */
    clux_type_t *src = raii_expr_type(env, value);
    if (src == type) {
      raii_hook_t *hook = raii_find_hook(env, struct_name, "__init_copy__");
      if (hook && hook->self_ptr) {
        plan->kind = LIFECYCLE_COPY;
        plan->hook = hook;
      } else if (clux_type_kind_unwrap(type) == CLUX_TYPE_STRUCT &&
                 raii_type_needs_life(env, type, RAII_LIFE_COPY)) {
        /* 无 __init_copy__ 钩子的非平凡 struct → $copy$T 合成体
           （#438 裁决①）：class 一律有钩子（#410 默认合成），struct
           含非平凡成分时合成调用；平凡 struct 不退化（memcpy 即
           语义）。 */
        plan->kind = LIFECYCLE_SYNTH_COPY;
        plan->param_type = type;
      }
      return;
    }
    /* 隐式构造（§3.15.5 矩阵：已有值 x: U）→ 到位构造，源直传。 */
    raii_hook_t *hook = raii_implicit_init_hook(env, struct_name, src);
    if (hook) {
      plan->kind = LIFECYCLE_INIT_SINGLE;
      plan->hook = hook;
    }
  }
}

/* 退化发射：VALUE 克隆体拆作钩子实参、VALUE 槽换 undefined，钩子
   调用语句追加 var 之后。lifted 临时（构造字段内嵌套临时根）已由
   武装克隆捕获、经调用方提升到 var 前，其析构由调用方追加调用后。
   失败返回 0。 */

/* var <name>: <type> = <value|undefined>; 发射（目标位/中转 var 样板，
   #402 form 3/4 三槽共用）。value NULL 时合成 undefined 字面量。失败
   返回 0。 */
static int lifecycle_emit_var(raii_env_t *env,
                              node_t *out,
                              const char *name,
                              clux_type_t *type,
                              node_t *value,
                              const location_t *loc) {
  node_t *var = create_stmt_var_node(env->facade);
  node_t *kw = var ? raii_symbol(env, "var", loc) : NULL;
  node_t *nm = kw ? raii_ident(env, name, loc) : NULL;
  node_t *tn = nm ? raii_render_type(env, type, loc) : NULL;
  node_t *val = tn ? value : NULL;
  if (!val) {
    val = tn ? create_literal_undefined_node(env->facade) : NULL;
    if (val && !raii_set_text_loc(env, val, "undefined", loc)) {
      val = NULL;
    }
  }
  if (!var || !kw || !nm || !tn || !val) {
    return 0;
  }
  raii_synth_loc(var, loc);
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
static node_t *lifecycle_hook_call_stmt(raii_env_t *env,
                                        raii_hook_t *hook,
                                        const char *self_name,
                                        const location_t *loc,
                                        node_t *src,
                                        node_t *unpack) {
  node_t *callee = raii_ident(env, hook->id_name, loc);
  node_t *self_base = callee ? raii_ident(env, self_name, loc) : NULL;
  node_t *self_arg = self_base ? raii_wrap_postfix(env, self_base, ".&") : NULL;
  node_t *call = self_arg ? create_call_node(env->facade) : NULL;
  if (!call) {
    return NULL;
  }
  raii_synth_loc(call, loc);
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
    node_t *src_arg = hook->src_ptr ? raii_wrap_postfix(env, src, ".&") : src;
    if (!src_arg) {
      return NULL;
    }
    call_node_add_arg(call, src_arg);
  }
  node_t *wrap = create_stmt_expr_node(env->facade);
  if (!wrap) {
    return NULL;
  }
  raii_synth_loc(wrap, loc);
  stmt_expr_node_set_expr(wrap, call);
  return wrap;
}

/* 合成 var 的 binds 登记 + disposable unwind ref 入栈（活到块尾，#402
   form 3/4 三槽共用；登记序决定逆序析构次序）。失败返回 0（ref 留由
   调用方 goto done 统一截断释放）。 */
static int lifecycle_bind_unwind(raii_env_t *env,
                                 const char *name,
                                 clux_type_t *type,
                                 const location_t *loc) {
  if (!raii_bind_push(env, name, type)) {
    return 0;
  }
  if (!raii_type_needs_dispose(env, type)) {
    return 1;
  }
  raii_ref_t *ref = allocator_alloc(env->channel, sizeof(raii_ref_t));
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
  ref->callee = raii_dispose_register(env, type, loc);
  if (!ref->callee || !vec_push(env->stack, ref)) {
    allocator_free(env->channel, (void **)&ref->name);
    allocator_free(env->channel, (void **)&ref);
    return 0;
  }
  return 1;
}

int lifecycle_emit(raii_env_t *env,
                   node_t *out,
                   node_t *clone,
                   const lifecycle_plan_t *plan,
                   vec_t *posts) {
  const location_t *loc = node_get_location(clone);
  node_t *cval = stmt_var_node_get_value(clone);
  char *var_text = raii_leaf_text(env, stmt_var_node_get_name(clone));
  node_t *undef = create_literal_undefined_node(env->facade);
  if (!var_text || !undef || !raii_set_text_loc(env, undef, "undefined", loc)) {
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
  if (plan->kind == LIFECYCLE_ANON_FIELDS) {
    size_t count = construct_node_get_elem_count(cval);
    int ok = count == clux_struct_field_count(plan->param_type);
    for (size_t idx = 0; ok && idx < count; idx++) {
      node_t *elem = construct_node_get_elem(cval, idx);
      const clux_struct_field_t *field =
          clux_struct_get_field(plan->param_type, idx);
      ok = field &&
           lifecycle_emit_field_stmt(env, posts, var_text, field, elem, loc);
    }
    stmt_var_node_set_value(clone, undef);
    allocator_free(env->channel, (void **)&var_text);
    return ok ? 1 : 0;
  }
  node_t *self_base = raii_ident(env, var_text, loc);
  node_t *self_arg = self_base ? raii_wrap_postfix(env, self_base, ".&") : NULL;
  /* SYNTH_COPY callee 现算（$copy$ 登记在克隆后首次命中点，与合成
     循环共享幂等去重）；其余 kind 走钩子 $f$N id。 */
  const char *callee_name =
      plan->kind == LIFECYCLE_SYNTH_COPY
          ? raii_life_register(env, plan->param_type, loc, RAII_LIFE_COPY)
          : plan->hook->id_name;
  node_t *callee = callee_name ? raii_ident(env, callee_name, loc) : NULL;
  allocator_free(env->channel, (void **)&var_text);
  if (!self_arg || !callee) {
    return 0;
  }
  node_t *call = create_call_node(env->facade);
  if (!call) {
    return 0;
  }
  raii_synth_loc(call, loc);
  call_node_set_callee(call, callee);
  call_node_add_arg(call, self_arg);
  if (plan->kind == LIFECYCLE_ANON_COPY) {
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
    node_t *tkw = tvar ? raii_symbol(env, "var", loc) : NULL;
    node_t *tname = tkw ? raii_ident(env, buf, loc) : NULL;
    node_t *ttype = tname ? raii_render_type(env, plan->param_type, loc) : NULL;
    if (!tvar || !tkw || !tname || !ttype) {
      return 0;
    }
    raii_synth_loc(tvar, loc);
    stmt_var_node_set_keyword(tvar, tkw);
    stmt_var_node_set_name(tvar, tname);
    stmt_var_node_set_type(tvar, ttype);
    stmt_var_node_set_value(tvar, cval); /* 构造移动（arena 所有权） */
    stmt_var_node_set_export(tvar, NULL);
    stmt_var_node_set_comptime(tvar, NULL);
    node_add_child(out, tvar);
    node_t *src_ref = raii_ident(env, buf, loc);
    node_t *src_arg = src_ref && plan->hook->src_ptr
                          ? raii_wrap_postfix(env, src_ref, ".&")
                          : src_ref;
    if (!src_arg) {
      return 0;
    }
    call_node_add_arg(call, src_arg);
    if (!raii_bind_push(env, buf, plan->param_type)) {
      return 0;
    }
    if (raii_type_needs_dispose(env, plan->param_type)) {
      raii_ref_t *ref = allocator_alloc(env->channel, sizeof(raii_ref_t));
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
      ref->callee = raii_dispose_register(env, plan->param_type, loc);
      if (!ref->callee || !vec_push(env->stack, ref)) {
        allocator_free(env->channel, (void **)&ref->name);
        allocator_free(env->channel, (void **)&ref);
        return 0;
      }
    }
  } else if (plan->kind == LIFECYCLE_INIT) {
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
    int src_ptr = plan->kind == LIFECYCLE_SYNTH_COPY || plan->hook->src_ptr;
    node_t *src_arg = src_ptr ? raii_wrap_postfix(env, cval, ".&") : cval;
    if (!src_arg) {
      return 0;
    }
    call_node_add_arg(call, src_arg);
  }
  node_t *wrap = create_stmt_expr_node(env->facade);
  if (!wrap) {
    return 0;
  }
  raii_synth_loc(wrap, loc);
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

void lifecycle_args_plan_free(raii_env_t *env, lifecycle_args_plan_t *plan) {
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
   裁决二，lifecycle_construct_form——匿名构造源不可提升（TYPE 槽 NULL
   → raii_expr_type NULL → 非临时根），form 3 具名构造可被提升为
   $tmpM 叶）。实参与形参下标天然对齐：闭包形态声明含 $env（param 0）
   与 call 实参 0（env 借用）一一对应，直调形态无 env 亦对齐——不做
   偏移扣减。 */
static int lifecycle_arg_hit_check(raii_env_t *env,
                                   node_t *call,
                                   raii_func_t *fn,
                                   size_t arg_idx) {
  node_t *arg = call_node_get_arg(call, arg_idx);
  if (!arg) {
    return 0;
  }
  node_t *param = func_params_node_get_param(fn->params, arg_idx);
  node_t *ptype = param ? func_param_node_get_type(param) : NULL;
  clux_type_t *type = ptype ? raii_type_eval(env, ptype) : NULL;
  if (!type || (clux_type_kind_unwrap(type) != CLUX_TYPE_STRUCT &&
                clux_type_kind_unwrap(type) != CLUX_TYPE_CLASS)) {
    return 0;
  }
  if (!raii_is_name_form(arg)) {
    /* 构造源（#402 form 3/4，裁决二：实参槽同退化）。 */
    return lifecycle_construct_form(env, arg, type);
  }
  char *text = raii_leaf_text(env, arg);
  int user_named = text && text[0] != '$';
  if (text) {
    allocator_free(env->channel, (void **)&text);
  }
  if (!user_named) {
    return 0; /* 合成名豁免（含退化产物复跑幂等） */
  }
  const char *struct_name = clux_type_get_name(type);
  clux_type_t *src = raii_expr_type(env, arg);
  if (src == type) {
    raii_hook_t *hook =
        struct_name ? raii_find_hook(env, struct_name, "__init_copy__") : NULL;
    return hook && hook->self_ptr ? 1 : 0;
  }
  return raii_implicit_init_hook(env, struct_name, src) ? 2 : 0;
}

/* 嵌套调用递归扫描（#403 外部铺平）：h(g(.Res{ n })) 中 h 与 g 的实参
   地位相当——对 EXPR_CALL 实参递归下钻，命中携带外→内实参下标路径
   path[0..depth)。count_only = 1 只计数（plan->count 兼作计数器）；
   否则按同一遍历序写入 hits[plan->count] 一次性填充。返回 0 = 命中
   条目填充失败（防御：判定与填充应一致 / param1 求值失败）。 */
static int lifecycle_args_scan_call(raii_env_t *env,
                                    node_t *call,
                                    lifecycle_args_plan_t *plan,
                                    const size_t *path,
                                    size_t depth,
                                    int count_only) {
  node_t *callee = call_node_get_callee(call);
  char *text = NULL;
  size_t arg_base = 0;
  if (raii_is_name_form(callee)) {
    text = raii_leaf_text(env, callee);
  } else if (callee && node_get_kind(callee) == CLUX_NODE_EXPR_BINARY) {
    node_t *left = binary_node_get_left(callee);
    node_t *right = binary_node_get_right(callee);
    if (raii_is_name_form(left) && right && raii_is_name_form(right) &&
        location_is(node_get_location(right), "$callee")) {
      text = raii_leaf_text(env, left);
      arg_base =
          1; /* 闭包实例调用：实参 0 为 env 借用（形参 0 同为 $env，下标对齐） */
    }
  }
  if (text && strncmp(text, "$defer$", 7) == 0) {
    /* desugar defer 退出点协议调用（本 pass 整体摘除对象）：不退化。 */
    allocator_free(env->channel, (void **)&text);
    return 1;
  }
  raii_func_t *fn = text ? raii_func_find(env, text) : NULL;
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
  size_t sub_path[LIFECYCLE_NEST_MAX];
  for (size_t d = 0; d < depth; d++) {
    sub_path[d] = path[d];
  }
  for (size_t idx = arg_base; idx < limit; idx++) {
    int form = lifecycle_arg_hit_check(env, call, fn, idx);
    if (form != 0) {
      /* 命中条目填充（#403 一次性完成，消除旧两轮复查）。按命中形态
         填对应钩子：1/4 = __init_copy__（同型 copy / 匿名构造源三连）
         ，2/3 = __init__（异型隐式构造 / 具名构造到位，源直传）。
         form 4 三连目标类型 = 形参类型自身（#413 §5.16.5-6）。 */
      node_t *param = func_params_node_get_param(fn->params, idx);
      node_t *ptype = param ? func_param_node_get_type(param) : NULL;
      clux_type_t *type = ptype ? raii_type_eval(env, ptype) : NULL;
      raii_hook_t *hook =
          type && clux_type_get_name(type)
              ? raii_find_hook(env,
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
        lifecycle_arg_hit_t *hit = &plan->hits[plan->count];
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
       期（克隆前原位树）直接下探；深度上限 LIFECYCLE_NEST_MAX 防御。 */
    node_t *arg = call_node_get_arg(call, idx);
    if (arg && node_get_kind(arg) == CLUX_NODE_EXPR_CALL &&
        depth < LIFECYCLE_NEST_MAX) {
      sub_path[depth] = idx;
      if (!lifecycle_args_scan_call(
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
void lifecycle_args_plan_call(raii_env_t *env,
                              node_t *call,
                              lifecycle_args_plan_t *plan) {
  plan->hits = NULL;
  plan->count = 0;
  if (!call || node_get_kind(call) != CLUX_NODE_EXPR_CALL) {
    return;
  }
  if (!lifecycle_args_scan_call(env, call, plan, NULL, 0, 1)) {
    plan->count = 0; /* 计数轮失败：保守不退化 */
    return;
  }
  if (plan->count == 0) {
    return;
  }
  plan->hits =
      allocator_alloc(env->channel, plan->count * sizeof(lifecycle_arg_hit_t));
  if (!plan->hits) {
    plan->count = 0;
    return;
  }
  size_t total = plan->count;
  plan->count = 0;
  if (!lifecycle_args_scan_call(env, call, plan, NULL, 0, 0) ||
      plan->count != total) {
    lifecycle_args_plan_free(env, plan); /* 判定与填充应一致，防御 */
  }
}

/* 退化规划（args 槽包装，#404 拆分）：STMT_EXPR(EXPR_CALL) → 调用根
   规划。 */
void lifecycle_args_plan(raii_env_t *env,
                         node_t *stmt,
                         lifecycle_args_plan_t *plan) {
  if (!stmt || node_get_kind(stmt) != CLUX_NODE_STMT_EXPR) {
    plan->hits = NULL;
    plan->count = 0;
    return;
  }
  lifecycle_args_plan_call(env, stmt_expr_node_get_expr(stmt), plan);
}

/* 构造源命中（#402 form 3/4）完整发射（pre Case I / post 原位共用）：
   form 3 → var $t1: T = undefined + T::__init__($t1.&, <构造元素移入>) +
   实参换 $t1（显式类型化到位构造，仅 __init__ 一次）；
   form 4 → var $t1: T = <构造移入>（临时物化）+ var $t2: T = undefined
   （目标位）+ T::__init_copy__($t2.&, $t1[.&]) + 实参换 $t2——匿名源
   三连（#413 §5.16.5-6：物化 → 复制 → 临时 unwind 析构）。
   $t 系 binds + disposable unwind 活到块尾（与 form 1/2 同款）。
   失败返回 0（已入栈 ref 留由调用方 goto done 统一截断释放）。 */
static int lifecycle_args_emit_construct_hit(raii_env_t *env,
                                             node_t *out,
                                             node_t *call,
                                             lifecycle_arg_hit_t *hit) {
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
    if (!lifecycle_emit_var(env, out, t1, hit->param_type, arg, loc)) {
      return 0;
    }
    /* var $t2: T = undefined;（形参目标位） */
    if (!lifecycle_emit_var(env, out, t2, hit->type, NULL, loc)) {
      return 0;
    }
    node_t *t1_ref = raii_ident(env, t1, loc);
    node_t *init_stmt =
        t1_ref ? lifecycle_hook_call_stmt(env, hit->hook, t2, loc, t1_ref, NULL)
               : NULL;
    if (!init_stmt) {
      return 0;
    }
    node_add_child(out, init_stmt);
    node_t *tmp_ref = raii_ident(env, t2, loc);
    if (!tmp_ref) {
      return 0;
    }
    node_set_child(call, CLUX_EXPR_CALL_FIRST_ARG + hit->arg_idx, tmp_ref);
    return lifecycle_bind_unwind(env, t1, hit->param_type, loc) &&
           lifecycle_bind_unwind(env, t2, hit->type, loc);
  }
  char t1[32];
  int w1 = snprintf(t1, sizeof(t1), "$tmp$init$%zu", env->init_counter);
  if (w1 <= 0 || (size_t)w1 >= sizeof(t1)) {
    return 0;
  }
  env->init_counter++;
  /* form 3：var $t1: T = undefined; + T::__init__($t1.&, <构造元素>) */
  if (!lifecycle_emit_var(env, out, t1, hit->type, NULL, loc)) {
    return 0;
  }
  node_t *init_stmt =
      lifecycle_hook_call_stmt(env, hit->hook, t1, loc, NULL, arg);
  if (!init_stmt) {
    return 0;
  }
  node_add_child(out, init_stmt);
  node_t *tmp_ref = raii_ident(env, t1, loc);
  if (!tmp_ref) {
    return 0;
  }
  node_set_child(call, CLUX_EXPR_CALL_FIRST_ARG + hit->arg_idx, tmp_ref);
  return lifecycle_bind_unwind(env, t1, hit->type, loc);
}

/* 嵌套命中定位（#403 发射期）：plan 在克隆前的原始语句上运行，发射须
   在克隆树上重放外→内实参下标路径 path[0..depth)。每跳实参为原位
   EXPR_CALL 直下；为名字叶则经 lift 条目（value 为调用克隆体）间接
   抵达并置 *via_lift = 1。找不到返回 NULL（防御失败）。 */
static node_t *lifecycle_args_locate_call(raii_env_t *env,
                                          node_t *call,
                                          lifecycle_arg_hit_t *hit,
                                          size_t lift_base,
                                          int *via_lift) {
  node_t *cur = call;
  for (size_t d = 0; d < hit->depth; d++) {
    node_t *arg = call_node_get_arg(cur, hit->path[d]);
    if (arg && node_get_kind(arg) == CLUX_NODE_EXPR_CALL) {
      cur = arg;
      continue;
    }
    if (!arg || !raii_is_name_form(arg)) {
      return NULL;
    }
    node_t *found = NULL;
    char *text = raii_leaf_text(env, arg);
    if (text) {
      for (size_t l = vec_get_size(env->lift_temps); l > lift_base; l--) {
        hoist_temp_t *entry = (hoist_temp_t *)vec_get(env->lift_temps, l - 1);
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
node_t *lifecycle_args_locate_stmt_expr(raii_env_t *env,
                                        node_t *clone,
                                        size_t lift_base,
                                        int *lifted_call) {
  node_t *expr = stmt_expr_node_get_expr(clone);
  *lifted_call = 0;
  if (expr && node_get_kind(expr) == CLUX_NODE_EXPR_CALL) {
    return expr;
  }
  if (!expr || !raii_is_name_form(expr)) {
    return NULL;
  }
  char *text = raii_leaf_text(env, expr);
  node_t *call = NULL;
  if (text) {
    for (size_t idx = vec_get_size(env->lift_temps); idx > lift_base; idx--) {
      hoist_temp_t *entry = (hoist_temp_t *)vec_get(env->lift_temps, idx - 1);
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
int lifecycle_args_emit_pre(raii_env_t *env,
                            node_t *out,
                            node_t *stmt_clone,
                            node_t *call,
                            int root_lifted,
                            lifecycle_args_plan_t *plan,
                            size_t lift_base) {
  if (!call || call_node_get_arg_count(call) <= 0) {
    return 0;
  }
  int lifted_call = root_lifted;
  const location_t *loc = node_get_location(stmt_clone);
  for (size_t idx = 0; idx < plan->count; idx++) {
    lifecycle_arg_hit_t *hit = &plan->hits[idx];
    /* 嵌套命中（#403）：按路径在克隆树上重定位内层调用克隆体；任一跳
       经提升条目（或外层根被提升）时 $tmp 声明须先于提升 var——前段
       完整发射（emit_post 按 emitted 跳过）。 */
    node_t *hcall = call;
    int via_lift = lifted_call;
    if (hit->depth > 0) {
      hcall = lifecycle_args_locate_call(env, call, hit, lift_base, &via_lift);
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
        if (!lifecycle_args_emit_construct_hit(env, out, hcall, hit)) {
          return 0;
        }
        hit->emitted = 1;
        continue;
      }
      if (!arg || !raii_is_name_form(arg) || hit->form != 3) {
        return 0; /* form 4 匿名构造不可提升——防御失败 */
      }
      char *text = raii_leaf_text(env, arg);
      hoist_temp_t *entry = NULL;
      if (text) {
        for (size_t l = vec_get_size(env->lift_temps); l > lift_base; l--) {
          hoist_temp_t *cand = (hoist_temp_t *)vec_get(env->lift_temps, l - 1);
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
      if (!undef || !raii_set_text_loc(env, undef, "undefined", loc)) {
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
    node_t *kw = var ? raii_symbol(env, "var", loc) : NULL;
    node_t *name = kw ? raii_ident(env, buf, loc) : NULL;
    node_t *type_node = name ? raii_render_type(env, hit->type, loc) : NULL;
    node_t *undef =
        type_node ? create_literal_undefined_node(env->facade) : NULL;
    if (!var || !kw || !name || !type_node || !undef ||
        !raii_set_text_loc(env, undef, "undefined", loc)) {
      return 0;
    }
    raii_synth_loc(var, loc);
    stmt_var_node_set_keyword(var, kw);
    stmt_var_node_set_name(var, name);
    stmt_var_node_set_type(var, type_node);
    stmt_var_node_set_value(var, undef);
    stmt_var_node_set_export(var, NULL);
    stmt_var_node_set_comptime(var, NULL);
    node_add_child(out, var);
    /* T::<生命周期钩子>($tmp.&, <原实参>[.&])（原实参自克隆树移入）：
       __init_copy__ 时 src 按 .& 包裹；单参 __init__（隐式构造）直传。 */
    node_t *callee = raii_ident(env, hit->hook->id_name, loc);
    node_t *self_base = callee ? raii_ident(env, buf, loc) : NULL;
    node_t *self_arg =
        self_base ? raii_wrap_postfix(env, self_base, ".&") : NULL;
    node_t *src = self_arg ? call_node_get_arg(hcall, hit->arg_idx) : NULL;
    node_t *src_arg =
        src ? (hit->hook->src_ptr ? raii_wrap_postfix(env, src, ".&") : src)
            : NULL;
    node_t *hook_call = src_arg ? create_call_node(env->facade) : NULL;
    if (!hook_call) {
      return 0;
    }
    raii_synth_loc(hook_call, loc);
    call_node_set_callee(hook_call, callee);
    call_node_add_arg(hook_call, self_arg);
    call_node_add_arg(hook_call, src_arg);
    node_t *wrap = create_stmt_expr_node(env->facade);
    if (!wrap) {
      return 0;
    }
    raii_synth_loc(wrap, loc);
    stmt_expr_node_set_expr(wrap, hook_call);
    node_add_child(out, wrap);
    /* 调用实参替换为 $tmp 名字叶（原实参已移入钩子调用；嵌套命中在内
       层调用克隆体上替换，#403） */
    node_t *tmp_ref = raii_ident(env, buf, loc);
    if (!tmp_ref) {
      return 0;
    }
    node_set_child(hcall, CLUX_EXPR_CALL_FIRST_ARG + hit->arg_idx, tmp_ref);
    /* $tmp 活到块尾：binds 登记 + disposable 时 unwind ref 入栈（登记
       序在源 var 之后 → 逆序先析构）。 */
    if (!raii_bind_push(env, buf, hit->type)) {
      return 0;
    }
    if (raii_type_needs_dispose(env, hit->type)) {
      raii_ref_t *ref = allocator_alloc(env->channel, sizeof(raii_ref_t));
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
      ref->callee = raii_dispose_register(env, hit->type, loc);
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
int lifecycle_args_emit_post(raii_env_t *env,
                             node_t *out,
                             lifecycle_args_plan_t *plan,
                             node_t *call,
                             size_t lift_base) {
  if (!call) {
    return 1;
  }
  for (size_t idx = 0; idx < plan->count; idx++) {
    lifecycle_arg_hit_t *hit = &plan->hits[idx];
    if (hit->form < 3 || hit->emitted) {
      continue; /* form 1/2 与前段完整发射的命中已在前段完成 */
    }
    if (hit->lift_entry) {
      node_t *init_stmt = lifecycle_hook_call_stmt(env,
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
        hit->depth ? lifecycle_args_locate_call(env, call, hit, lift_base, NULL)
                   : call;
    if (!hcall || !lifecycle_args_emit_construct_hit(env, out, hcall, hit)) {
      return 0;
    }
  }
  return 1;
}

/* #444 批次2：ANON_FIELDS 道提升 var 发射——class 构造根不走 VALUE
   形态（var t: C = .C{...} 绕过构造钩子，违批F-3 统一钩子协议），改
   var t: C = undefined; $f$N(t.&, <构造元素...>)（unpack 到位，元素经
   钩子实参移入）；其余条目（CALL 源 / struct 构造根）走原 value 形态
   （hoist_emit_vars 同款）。失败返回 0。T2.3-c 拆三趟：定义随
   lifecycle_hook_call_stmt 归 raii_lifecycle.c，供 raii_hoist.c 提升发射
   调用（sema_internal.h 原型）。 */
int hoist_emit_vars_lc(raii_env_t *env, node_t *block, size_t base) {
  for (size_t idx = base; idx < vec_get_size(env->lift_temps); idx++) {
    hoist_temp_t *entry = (hoist_temp_t *)vec_get(env->lift_temps, idx);
    raii_hook_t *ihook =
        entry->type && entry->value &&
                clux_type_kind_unwrap(entry->type) == CLUX_TYPE_CLASS
            ? raii_find_hook(env, clux_type_get_name(entry->type), "__init__")
            : NULL;
    if (ihook && ihook->self_ptr &&
        node_get_kind(entry->value) == CLUX_NODE_EXPR_CONSTRUCT) {
      node_t *var = create_stmt_var_node(env->facade);
      node_t *kw = var ? raii_symbol(env, "var", entry->loc) : NULL;
      node_t *name = kw ? raii_ident(env, entry->name, entry->loc) : NULL;
      node_t *tn = name ? raii_render_type(env, entry->type, entry->loc) : NULL;
      node_t *undef = tn ? create_literal_undefined_node(env->facade) : NULL;
      if (!var || !kw || !name || !tn || !undef ||
          !raii_set_text_loc(env, undef, "undefined", entry->loc)) {
        return 0;
      }
      raii_synth_loc(var, entry->loc);
      stmt_var_node_set_keyword(var, kw);
      stmt_var_node_set_name(var, name);
      stmt_var_node_set_type(var, tn);
      stmt_var_node_set_value(var, undef);
      stmt_var_node_set_export(var, NULL);
      stmt_var_node_set_comptime(var, NULL);
      node_add_child(block, var);
      node_t *call_stmt = lifecycle_hook_call_stmt(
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
    node_t *kw = var ? raii_symbol(env, "var", entry->loc) : NULL;
    node_t *name = kw ? raii_ident(env, entry->name, entry->loc) : NULL;
    if (!var || !kw || !name || !entry->type_node || !entry->value) {
      return 0;
    }
    raii_synth_loc(var, entry->loc);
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
/* 退化规划（纯查询）：STMT_RETURN 值为用户名字叶或构造表达式 + 当前
   函数 RETURN 槽类型为 struct T。命中形态与实参槽同款（§3.15.5）：
   名字源同型 → T 的 __init_copy__；异型 → 单参 __init__ 隐式构造；
   构造源（#402 form 3/4）→ 到位 unpack / $tmp:U 中转。cur_ret_expr 由
   raii_clone 函数边界配对维护。 */
void lifecycle_ret_plan(raii_env_t *env,
                        node_t *stmt,
                        lifecycle_ret_plan_t *plan) {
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
  if (!raii_is_name_form(value)) {
    /* 构造源（#402 form 3/4，裁决二：三槽同退化）。 */
    clux_type_t *ctype =
        env->cur_ret_expr ? raii_type_eval(env, env->cur_ret_expr) : NULL;
    int form = lifecycle_construct_form(env, value, ctype);
    if (form == 0) {
      return;
    }
    const char *struct_name = clux_type_get_name(ctype);
    raii_hook_t *hook =
        struct_name ? raii_find_hook(env,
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
  char *text = raii_leaf_text(env, value);
  int user_named = text && text[0] != '$';
  if (text) {
    allocator_free(env->channel, (void **)&text);
  }
  if (!user_named) {
    return; /* 合成名豁免（含退化产物复跑幂等） */
  }
  clux_type_t *type =
      env->cur_ret_expr ? raii_type_eval(env, env->cur_ret_expr) : NULL;
  if (!type || (clux_type_kind_unwrap(type) != CLUX_TYPE_STRUCT &&
                clux_type_kind_unwrap(type) != CLUX_TYPE_CLASS)) {
    return;
  }
  const char *struct_name = clux_type_get_name(type);
  clux_type_t *src = raii_expr_type(env, value);
  if (src == type) {
    raii_hook_t *hook =
        struct_name ? raii_find_hook(env, struct_name, "__init_copy__") : NULL;
    if (hook && hook->self_ptr) {
      plan->type = type;
      plan->hook = hook;
    }
    return;
  }
  raii_hook_t *init = raii_implicit_init_hook(env, struct_name, src);
  if (init) {
    plan->type = type;
    plan->hook = init;
  }
}

/* 退化发射：$tmp$init$N var + __init_copy__ 调用进 out（先于 unwind
   展开），return 克隆体 VALUE 自树移入钩子实参、VALUE 槽换 $tmp
   名字叶。失败返回 0。 */
int lifecycle_ret_emit(raii_env_t *env,
                       node_t *out,
                       node_t *ret_clone,
                       const lifecycle_ret_plan_t *plan) {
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
      if (!lifecycle_emit_var(env, out, t1, plan->param_type, src, loc) ||
          !lifecycle_bind_unwind(env, t1, plan->param_type, loc)) {
        return 0;
      }
      /* var $t2: T = undefined;（返回值目标位，不登记） */
      if (!lifecycle_emit_var(env, out, t2, plan->type, NULL, loc)) {
        return 0;
      }
      node_t *t1_ref = raii_ident(env, t1, loc);
      node_t *init_stmt =
          t1_ref
              ? lifecycle_hook_call_stmt(env, plan->hook, t2, loc, t1_ref, NULL)
              : NULL;
      if (!init_stmt) {
        return 0;
      }
      node_add_child(out, init_stmt);
      value_ref = raii_ident(env, t2, loc);
    } else {
      char t1[32];
      int w1 = snprintf(t1, sizeof(t1), "$tmp$init$%zu", env->init_counter);
      if (w1 <= 0 || (size_t)w1 >= sizeof(t1)) {
        return 0;
      }
      env->init_counter++;
      /* form 3：var $t1: T = undefined; + T::__init__($t1.&, <元素>) */
      if (!lifecycle_emit_var(env, out, t1, plan->type, NULL, loc)) {
        return 0;
      }
      node_t *init_stmt =
          lifecycle_hook_call_stmt(env, plan->hook, t1, loc, NULL, src);
      if (!init_stmt) {
        return 0;
      }
      node_add_child(out, init_stmt);
      value_ref = raii_ident(env, t1, loc);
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
  node_t *kw = var ? raii_symbol(env, "var", loc) : NULL;
  node_t *name = kw ? raii_ident(env, buf, loc) : NULL;
  node_t *type_node = name ? raii_render_type(env, plan->type, loc) : NULL;
  node_t *undef = type_node ? create_literal_undefined_node(env->facade) : NULL;
  if (!var || !kw || !name || !type_node || !undef ||
      !raii_set_text_loc(env, undef, "undefined", loc)) {
    return 0;
  }
  raii_synth_loc(var, loc);
  stmt_var_node_set_keyword(var, kw);
  stmt_var_node_set_name(var, name);
  stmt_var_node_set_type(var, type_node);
  stmt_var_node_set_value(var, undef);
  stmt_var_node_set_export(var, NULL);
  stmt_var_node_set_comptime(var, NULL);
  node_add_child(out, var);
  /* T::__init_copy__($tmp.&, <源值>[.&])（源值自 return 克隆树移入） */
  node_t *callee = raii_ident(env, plan->hook->id_name, loc);
  node_t *self_base = callee ? raii_ident(env, buf, loc) : NULL;
  node_t *self_arg = self_base ? raii_wrap_postfix(env, self_base, ".&") : NULL;
  node_t *src_arg =
      self_arg ? (plan->hook->src_ptr ? raii_wrap_postfix(env, src, ".&") : src)
               : NULL;
  node_t *hook_call = src_arg ? create_call_node(env->facade) : NULL;
  if (!hook_call) {
    return 0;
  }
  raii_synth_loc(hook_call, loc);
  call_node_set_callee(hook_call, callee);
  call_node_add_arg(hook_call, self_arg);
  call_node_add_arg(hook_call, src_arg);
  node_t *wrap = create_stmt_expr_node(env->facade);
  if (!wrap) {
    return 0;
  }
  raii_synth_loc(wrap, loc);
  stmt_expr_node_set_expr(wrap, hook_call);
  node_add_child(out, wrap);
  /* return 槽换 $tmp 名字叶（原值已移入钩子调用） */
  node_t *tmp_ref = raii_ident(env, buf, loc);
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
   范围）；整体退化（LIFECYCLE_INIT/COPY）命中时不再检查字段。$tmp 活
   到块尾（binds_push + disposable 时 unwind 登记）。单遍封口：退化
   后字段值是 '$' 前缀合成名（plan 豁免），复跑天然幂等。 */

void lifecycle_fields_plan_free(raii_env_t *env,
                                lifecycle_fields_plan_t *plan) {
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
lifecycle_field_hit_check(raii_env_t *env, clux_type_t *base, node_t *elem) {
  if (!elem || node_get_kind(elem) != CLUX_NODE_EXPR_CONSTRUCT_FIELD) {
    return 0;
  }
  node_t *value = construct_field_node_get_value(elem);
  if (!value) {
    return 0;
  }
  node_t *fname = construct_field_node_get_name(elem);
  char *fname_text = fname ? raii_leaf_text(env, fname) : NULL;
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
  if (!raii_is_name_form(value)) {
    /* 构造源（#402 form 3/4，裁决二：字段槽同退化）。 */
    return lifecycle_construct_form(env, value, field_type);
  }
  char *text = raii_leaf_text(env, value);
  int user_named = text && text[0] != '$';
  if (text) {
    allocator_free(env->channel, (void **)&text);
  }
  if (!user_named) {
    return 0; /* 合成名豁免（含退化产物复跑幂等） */
  }
  const char *struct_name = clux_type_get_name(field_type);
  clux_type_t *src = raii_expr_type(env, value);
  if (src == field_type) {
    raii_hook_t *hook =
        struct_name ? raii_find_hook(env, struct_name, "__init_copy__") : NULL;
    return hook && hook->self_ptr ? 1 : 0;
  }
  return raii_implicit_init_hook(env, struct_name, src) ? 2 : 0;
}

/* 退化规划：STMT_VAR VALUE 为带 TYPE 槽的同型构造（base == var
   类型）→ 逐构造元素命中集合（count 0 = 不退化；分配失败按不退化
   保守直通）。 */
void lifecycle_fields_plan(raii_env_t *env,
                           node_t *stmt,
                           lifecycle_fields_plan_t *plan) {
  plan->hits = NULL;
  plan->count = 0;
  node_t *value = stmt ? stmt_var_node_get_value(stmt) : NULL;
  if (!value || node_get_kind(value) != CLUX_NODE_EXPR_CONSTRUCT ||
      !node_get_child(value, CLUX_EXPR_CONSTRUCT_TYPE)) {
    return;
  }
  clux_type_t *var_type = raii_type_eval(env, stmt_var_node_get_type(stmt));
  clux_type_t *base =
      raii_type_eval(env, node_get_child(value, CLUX_EXPR_CONSTRUCT_TYPE));
  if (!var_type || base != var_type ||
      (clux_type_kind_unwrap(base) != CLUX_TYPE_STRUCT &&
       clux_type_kind_unwrap(base) != CLUX_TYPE_CLASS)) {
    return;
  }
  size_t elem_count = construct_node_get_elem_count(value);
  size_t hits = 0;
  for (size_t idx = 0; idx < elem_count; idx++) {
    if (lifecycle_field_hit_check(
            env, base, construct_node_get_elem(value, idx))) {
      hits++;
    }
  }
  if (hits == 0) {
    return;
  }
  plan->hits =
      allocator_alloc(env->channel, hits * sizeof(lifecycle_field_hit_t));
  if (!plan->hits) {
    return;
  }
  for (size_t idx = 0; idx < elem_count; idx++) {
    node_t *elem = construct_node_get_elem(value, idx);
    int form = lifecycle_field_hit_check(env, base, elem);
    if (form == 0) {
      continue;
    }
    /* 命中条目的 type/hook 复查填充（判定纯查询，两轮一致）。 */
    node_t *fname = construct_field_node_get_name(elem);
    char *fname_text = fname ? raii_leaf_text(env, fname) : NULL;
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
            ? raii_find_hook(env,
                             clux_type_get_name(plan->hits[plan->count].type),
                             (form == 1 || form == 4) ? "__init_copy__"
                                                      : "__init__")
            : NULL;
    if (!plan->hits[plan->count].type || !plan->hits[plan->count].hook) {
      lifecycle_fields_plan_free(env, plan); /* 判定与填充应一致，防御 */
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
int lifecycle_fields_consume(raii_env_t *env,
                             node_t *clone,
                             lifecycle_fields_plan_t *plan,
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
    lifecycle_field_hit_t *hit = &plan->hits[idx];
    if (hit->form < 3 || hit->lift_entry) {
      continue;
    }
    node_t *elem = construct_node_get_elem(cval, hit->elem_idx);
    node_t *value = elem ? construct_field_node_get_value(elem) : NULL;
    if (!value || !raii_is_name_form(value) || hit->form != 3) {
      continue; /* 原位构造留给 fields_emit；form 4 匿名不可提升 */
    }
    char *text = raii_leaf_text(env, value);
    hoist_temp_t *entry = NULL;
    if (text) {
      for (size_t l = vec_get_size(env->lift_temps); l > lift_base; l--) {
        hoist_temp_t *cand = (hoist_temp_t *)vec_get(env->lift_temps, l - 1);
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
    if (!undef || !raii_set_text_loc(env, undef, "undefined", loc)) {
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
int lifecycle_fields_emit(raii_env_t *env,
                          node_t *out,
                          node_t *clone,
                          lifecycle_fields_plan_t *plan) {
  node_t *cval = stmt_var_node_get_value(clone);
  if (!cval) {
    return 0;
  }
  const location_t *loc = node_get_location(clone);
  for (size_t idx = 0; idx < plan->count; idx++) {
    lifecycle_field_hit_t *hit = &plan->hits[idx];
    node_t *elem = construct_node_get_elem(cval, hit->elem_idx);
    node_t *src = elem ? construct_field_node_get_value(elem) : NULL;
    if (!src) {
      return 0;
    }
    if (hit->lift_entry) {
      /* Case II（#402）：init 调用引用提升 var（lift vars 已在 emit 前
          发射），析构归 lift 通道——无 binds/unwind/替换，字段值已是
          $tmpM 名字叶。 */
      node_t *init_stmt = lifecycle_hook_call_stmt(env,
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
        if (!lifecycle_emit_var(env, out, t1, hit->param_type, src, loc) ||
            !lifecycle_bind_unwind(env, t1, hit->param_type, loc)) {
          return 0;
        }
        if (!lifecycle_emit_var(env, out, t2, hit->type, NULL, loc)) {
          return 0;
        }
        node_t *t1_ref = raii_ident(env, t1, loc);
        node_t *init_stmt = t1_ref ? lifecycle_hook_call_stmt(
                                         env, hit->hook, t2, loc, t1_ref, NULL)
                                   : NULL;
        if (!init_stmt) {
          return 0;
        }
        node_add_child(out, init_stmt);
        node_t *t2_ref = raii_ident(env, t2, loc);
        if (!t2_ref) {
          return 0;
        }
        construct_field_node_set_value(elem, t2_ref);
        if (!lifecycle_bind_unwind(env, t2, hit->type, loc)) {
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
      if (!lifecycle_emit_var(env, out, t1, hit->type, NULL, loc) ||
          !lifecycle_bind_unwind(env, t1, hit->type, loc)) {
        return 0;
      }
      node_t *init_stmt =
          lifecycle_hook_call_stmt(env, hit->hook, t1, loc, NULL, src);
      if (!init_stmt) {
        return 0;
      }
      node_add_child(out, init_stmt);
      node_t *t1_ref = raii_ident(env, t1, loc);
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
    node_t *kw = var ? raii_symbol(env, "var", loc) : NULL;
    node_t *name = kw ? raii_ident(env, buf, loc) : NULL;
    node_t *type_node = name ? raii_render_type(env, hit->type, loc) : NULL;
    node_t *undef =
        type_node ? create_literal_undefined_node(env->facade) : NULL;
    if (!var || !kw || !name || !type_node || !undef ||
        !raii_set_text_loc(env, undef, "undefined", loc)) {
      return 0;
    }
    raii_synth_loc(var, loc);
    stmt_var_node_set_keyword(var, kw);
    stmt_var_node_set_name(var, name);
    stmt_var_node_set_type(var, type_node);
    stmt_var_node_set_value(var, undef);
    stmt_var_node_set_export(var, NULL);
    stmt_var_node_set_comptime(var, NULL);
    node_add_child(out, var);
    /* U::__init_copy__($tmp.&, <字段值>[.&])（字段值自构造克隆树移入） */
    node_t *callee = raii_ident(env, hit->hook->id_name, loc);
    node_t *self_base = callee ? raii_ident(env, buf, loc) : NULL;
    node_t *self_arg =
        self_base ? raii_wrap_postfix(env, self_base, ".&") : NULL;
    node_t *src_arg =
        self_arg
            ? (hit->hook->src_ptr ? raii_wrap_postfix(env, src, ".&") : src)
            : NULL;
    node_t *hook_call = src_arg ? create_call_node(env->facade) : NULL;
    if (!hook_call) {
      return 0;
    }
    raii_synth_loc(hook_call, loc);
    call_node_set_callee(hook_call, callee);
    call_node_add_arg(hook_call, self_arg);
    call_node_add_arg(hook_call, src_arg);
    node_t *wrap = create_stmt_expr_node(env->facade);
    if (!wrap) {
      return 0;
    }
    raii_synth_loc(wrap, loc);
    stmt_expr_node_set_expr(wrap, hook_call);
    node_add_child(out, wrap);
    /* 字段值替换为 $tmp 名字叶（原值已移入钩子调用） */
    node_t *tmp_ref = raii_ident(env, buf, loc);
    if (!tmp_ref) {
      return 0;
    }
    construct_field_node_set_value(elem, tmp_ref);
    /* $tmp 活到块尾：binds 登记 + disposable 时 unwind ref 入栈（登记
       序在源 var 之前 → 逆序后析构）。 */
    if (!raii_bind_push(env, buf, hit->type)) {
      return 0;
    }
    if (raii_type_needs_dispose(env, hit->type)) {
      raii_ref_t *ref = allocator_alloc(env->channel, sizeof(raii_ref_t));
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
      ref->callee = raii_dispose_register(env, hit->type, loc);
      if (!ref->callee || !vec_push(env->stack, ref)) {
        allocator_free(env->channel, (void **)&ref->name);
        allocator_free(env->channel, (void **)&ref);
        return 0;
      }
    }
  }
  return 1;
}

/* 鸭子判等（engine safe_cast 谓词的 raii 同构，#444 批次1）：两侧
   unwrap 后均 STRUCT、字段数相等、声明序逐字段名与类型 equal。互赋
   改写的跨型放行门槛——非平凡只要求具体字段严格相等，宿主类型名
   可不同。 */
static int lifecycle_types_duck_equal(clux_type_t *dst, clux_type_t *src) {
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
   原赋值的 DFA 置位语义由 flowcheck 的 flowcheck_out_call_guard 按 callee 签名
   类型驱动承接（US202612080001 批E-1：$assign$ 按名豁免特判已删除）。
   kind 换 EXPR_CALL 单遍封口（复跑不再命中）；不命中保守直通
   （返回 0）。返回 1 = 已改写，-1 = 分配失败。 */
int lifecycle_assign_rewrite(raii_env_t *env, node_t *out, node_t *stmt) {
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
  if (!raii_is_name_form(left) || !raii_is_name_form(right)) {
    return 0;
  }
  clux_type_t *type = raii_expr_type(env, left);
  clux_type_t *src_type = raii_expr_type(env, right);
  if (!type || clux_type_kind_unwrap(type) != CLUX_TYPE_STRUCT ||
      !raii_type_needs_life(env, type, RAII_LIFE_ASSIGN)) {
    return 0;
  }
  clux_type_t *cross_src = NULL;
  if (type != src_type) {
    /* 异名：右侧须 STRUCT 且鸭子判等（字段名/类型严格一致），否则
       保守直通交 exec 层 memcpy 鸭子通道既有行为。 */
    if (!src_type || clux_type_kind_unwrap(src_type) != CLUX_TYPE_STRUCT ||
        !lifecycle_types_duck_equal(type, src_type)) {
      return 0;
    }
    cross_src = src_type;
  }
  const location_t *loc = node_get_location(stmt);
  char *left_text = raii_leaf_text(env, left);
  char *right_text = left_text ? raii_leaf_text(env, right) : NULL;
  const char *callee =
      right_text
          ? raii_life_register2(env, type, cross_src, loc, RAII_LIFE_ASSIGN)
          : NULL;
  node_t *callee_node = callee ? raii_ident(env, callee, loc) : NULL;
  node_t *left_base = callee_node ? raii_ident(env, left_text, loc) : NULL;
  node_t *left_arg = left_base ? raii_wrap_postfix(env, left_base, ".&") : NULL;
  node_t *right_base = left_arg ? raii_ident(env, right_text, loc) : NULL;
  node_t *right_arg =
      right_base ? raii_wrap_postfix(env, right_base, ".&") : NULL;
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
  raii_synth_loc(call, loc);
  call_node_set_callee(call, callee_node);
  call_node_add_arg(call, left_arg);
  call_node_add_arg(call, right_arg);
  raii_synth_loc(wrap, loc);
  stmt_expr_node_set_expr(wrap, call);
  node_add_child(out, wrap);
  return 1;
}

/* ---- 驱动器（表位 13，PASS_REBUILD：LIFECYCLE 裸克隆单趟） ---- */

/* R1（§2.7.4）：lifecycle 消费 ANON_FIELDS 整槽后，输出树按名回溯删除
   anon 趟合成的尾部空壳 struct nonamed$N（节点归 work arena 批量回收，
   vec_erase 不释放）。名字叶 loc 文本即 anon->name（挂载文本跨 pass
   存活，location_is 直比）。 */
static void lifecycle_drop_consumed_shells(raii_env_t *env, node_t *out) {
  for (size_t a = 0; a < vec_get_size(env->anons); a++) {
    anon_entry_t *anon = (anon_entry_t *)vec_get(env->anons, a);
    if (!anon->consumed) {
      continue;
    }
    vec_t *children = node_get_children(out);
    for (size_t idx = 0; idx < vec_get_size(children); idx++) {
      node_t *child = (node_t *)vec_get(children, idx);
      if (!child || node_get_kind(child) != CLUX_NODE_STMT_STRUCT) {
        continue;
      }
      node_t *decl = stmt_struct_node_get_struct_decl(child);
      node_t *name = decl ? struct_decl_node_get_name(decl) : NULL;
      if (!name || !location_is(node_get_location(name), anon->name)) {
        continue;
      }
      vec_erase(children, idx);
      idx--;
      break;
    }
  }
}

/* lifecycle 趟 unwind 统一栈只写不读（$tmp ref 供 hoist 趟重扫重建），
   收尾按 hoist_stack_truncate 同构清尾。 */
static void lifecycle_stack_clear(raii_env_t *env) {
  while (vec_get_size(env->stack) > 0) {
    raii_ref_t *ref =
        (raii_ref_t *)vec_erase(env->stack, vec_get_size(env->stack) - 1);
    if (ref) {
      allocator_free(env->channel, (void **)&ref->name);
      allocator_free(env->channel, (void **)&ref);
    }
  }
}

node_t *pass_lifecycle(pipe_ctx_t *ctx, node_t *tree_in) {
  if (!ctx || !ctx->arena || !ctx->engine || !ctx->sema || !tree_in) {
    return NULL;
  }
  raii_env_t env;
  memset(&env, 0, sizeof(env));
  env.ctx = ctx;
  env.facade = pass_arena_facade(ctx->arena);
  env.channel = clux_context_get_allocator(ctx->engine);
  env.sema = ctx->sema;
  env.fp = &ctx->sema->fixpoint;
  env.phase = RAII_PHASE_LIFECYCLE;
  env.init_counter = 0;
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
  if (!env.hooks || !env.anons || !env.stack || !env.binds || !env.disposes ||
      !env.copies || !env.assigns || !env.known || !env.funcs ||
      !env.lift_temps) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return NULL;
  }
  node_t *out = NULL;
  if (raii_scan_hooks(&env, tree_in) != 0 ||
      raii_scan_known(&env, tree_in) != 0 ||
      raii_scan_funcs(&env, tree_in) != 0 || anon_scan(&env, tree_in) != 0) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    out = NULL;
  } else {
    out = raii_clone(&env, tree_in);
  }
  if (out) {
    lifecycle_drop_consumed_shells(&env, out);
  }
  /* scratch 清理（三表仅作 callee 名生成通道——条目不合成；hoist 趟
     经三表重发现预扫在自身输入上重建登记面）。 */
  lifecycle_stack_clear(&env);
  raii_binds_truncate(&env, 0);
  while (vec_get_size(env.funcs) > 0) {
    raii_func_t *fn =
        (raii_func_t *)vec_erase(env.funcs, vec_get_size(env.funcs) - 1);
    if (fn) {
      allocator_free(env.channel, (void **)&fn->id_text);
      allocator_free(env.channel, (void **)&fn);
    }
  }
  while (vec_get_size(env.hooks) > 0) {
    raii_hook_t *hook =
        (raii_hook_t *)vec_erase(env.hooks, vec_get_size(env.hooks) - 1);
    if (hook) {
      allocator_free(env.channel, (void **)&hook->struct_name);
      allocator_free(env.channel, (void **)&hook->method);
      allocator_free(env.channel, (void **)&hook->id_name);
      allocator_free(env.channel, (void **)&hook);
    }
  }
  while (vec_get_size(env.anons) > 0) {
    anon_entry_t *anon =
        (anon_entry_t *)vec_erase(env.anons, vec_get_size(env.anons) - 1);
    if (anon) {
      allocator_free(env.channel, (void **)&anon->name);
      allocator_free(env.channel, (void **)&anon);
    }
  }
  while (vec_get_size(env.disposes) > 0) {
    /* callee 是 mount_arena 借用，不释放；条目本体归 channel。 */
    raii_dispose_entry_t *entry = (raii_dispose_entry_t *)vec_erase(
        env.disposes, vec_get_size(env.disposes) - 1);
    if (entry) {
      allocator_free(env.channel, (void **)&entry);
    }
  }
  while (vec_get_size(env.copies) > 0) {
    raii_dispose_entry_t *entry = (raii_dispose_entry_t *)vec_erase(
        env.copies, vec_get_size(env.copies) - 1);
    if (entry) {
      allocator_free(env.channel, (void **)&entry);
    }
  }
  while (vec_get_size(env.assigns) > 0) {
    raii_dispose_entry_t *entry = (raii_dispose_entry_t *)vec_erase(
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

/* raii raii hoist（US202612090001 T2.3-c 三趟表位 14，PASS_REBUILD，delta-
   design §2.7.4）：RAII 收口后半——lift 临时提升 / unwind 统一栈 /
   退出点展开 / 循环降维 / $dispose|$copy|$assign 三表合成收尾。输入是
   lifecycle 趟产物（$tmp$init$N 已物化、#dispose 已脱糖、鸭子 assign 已
   改写、匿名 TYPE 槽已回填），克隆骨架 raii_clone/块通道由本文件持有并经
   phase 字段供 lifecycle 趟（LIFECYCLE 裸克隆）共享复用。
   - 三表重发现（T2.3-c）：lifecycle 趟发射的 $dispose$T / $copy$T /
     $assign$D$S 调用在旧单趟与登记同点完成，拆趟后 hoist 对输入树逐语
     句位先序下钻预扫（跳过 STMT_BLOCK/STMT_FUNC/EXPR_FUNC_DECL——深层
     块由块通道递归各自预扫）重放实参类型经 raii_life_register* 补登记
     （register_impl 按引擎类型指针幂等去重，重放指针与发射点一致，重
     复登记零副作用）；hoist 自身发射的 unwind/exit 展开调用在发射点登
     记，不经预扫；类型重放失败防御跳过；
   - ret_exempt（R2）：驱动器入口全树预扫 STMT_RETURN 值恰为 $ 前缀名
     字叶（lifecycle 退化产物 return $tmp$init$N，所有权随 return 流
     出）→ 名字文本入 env->ret_exempt；var 通道登记局部 disposable 时
     命中即跳过 unwind ref（binds 保留供类型重放）。
   lift 提升/$ret 物化/循环降维/unwind 双水位语义同旧单趟（§4.17），详
   docs/sema-design.md 与原 raii 组旧单趟 职责段（anon/lifecycle
   已随拆层迁出至 raii_anon.c/raii_lifecycle.c）。模块级（top_level）
   var 不做 dispose 登记、无块尾 unwind；合成文本经 raii_text_node 投
   sema->mount_arena，瞬态 scratch 走 engine 主 allocator，块边界截
   断/收尾释放。 */
#include "sema/pass_ctx.h"
#include "sema/sema_internal.h"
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
#include "parser/node_stmt_do_while.h"
#include "parser/node_stmt_expr.h"
#include "parser/node_stmt_for.h"
#include "parser/node_stmt_func.h"
#include "parser/node_stmt_if.h"
#include "parser/node_stmt_jump.h"
#include "parser/node_stmt_return.h"
#include "parser/node_stmt_switch.h"
#include "parser/node_stmt_var.h"
#include "parser/node_stmt_while.h"
#include "parser/node_struct_decl.h"
#include "parser/node_stmt_struct.h"
#include "parser/node_struct_member.h"
#include "parser/node_subscript.h"
#include "parser/node_switch_branch.h"
#include "parser/node_ternary.h"
#include "parser/node_tuple.h"
#include "sema/fixpoint.h"

/* ---- unwind 统一栈 ---- */

/* defer 重发：$defer$N.$callee($defer$N.&);——callee 为二元 "."，
   left=var 名叶，right=$callee；实参为后缀 .&（closure 协议形态）。 */
static node_t *hoist_emit_defer_call(raii_env_t *env, const raii_ref_t *ref) {
  node_t *name = raii_ident(env, ref->name, ref->loc);
  node_t *field = raii_ident(env, "$callee", ref->loc);
  if (!name || !field) {
    return NULL;
  }
  node_t *callee = raii_binary(env, ".", name, field, ref->loc);
  if (!callee) {
    return NULL;
  }
  node_t *arg_base = raii_ident(env, ref->name, ref->loc);
  if (!arg_base) {
    return NULL;
  }
  node_t *arg = raii_wrap_postfix(env, arg_base, ".&");
  if (!arg) {
    return NULL;
  }
  node_t *call = create_call_node(env->facade);
  if (!call) {
    return NULL;
  }
  raii_synth_loc(call, ref->loc);
  call_node_set_callee(call, callee);
  call_node_add_arg(call, arg);
  node_t *wrap = create_stmt_expr_node(env->facade);
  if (!wrap) {
    return NULL;
  }
  raii_synth_loc(wrap, ref->loc);
  stmt_expr_node_set_expr(wrap, call);
  return wrap;
}

/* dispose 重发：$dispose$T(varname.&);。 */
static node_t *hoist_emit_dispose_call(raii_env_t *env, const raii_ref_t *ref) {
  node_t *callee = raii_ident(env, ref->callee, ref->loc);
  node_t *target = raii_ident(env, ref->name, ref->loc);
  if (!callee || !target) {
    return NULL;
  }
  return raii_call_stmt_of(env, callee, target, 1, ref->loc);
}

/* unwind 展开：栈顶到 bottom 逆序（登记序即执行逆序；defer 与
   dispose 同栈交错，defer 先声明→析构先执行后 defer 调用）。 */
static int hoist_emit_unwind(raii_env_t *env, node_t *into, size_t bottom) {
  for (size_t idx = vec_get_size(env->stack); idx > bottom; idx--) {
    raii_ref_t *ref = (raii_ref_t *)vec_get(env->stack, idx - 1);
    node_t *stmt = ref->is_defer ? hoist_emit_defer_call(env, ref)
                                 : hoist_emit_dispose_call(env, ref);
    if (!stmt) {
      return 0;
    }
    node_add_child(into, stmt);
  }
  return 1;
}

static void hoist_stack_truncate(raii_env_t *env, size_t base) {
  while (vec_get_size(env->stack) > base) {
    raii_ref_t *ref =
        (raii_ref_t *)vec_erase(env->stack, vec_get_size(env->stack) - 1);
    if (ref) {
      allocator_free(env->channel, (void **)&ref->name);
      allocator_free(env->channel, (void **)&ref);
    }
  }
}
node_t *raii_clone(raii_env_t *env, node_t *src);
static int hoist_process_stmt_children(raii_env_t *env,
                                       vec_t *src_children,
                                       node_t *out,
                                       int top_level);

static int hoist_is_exit_point(node_t *node) {
  node_kind_t kind = node_get_kind(node);
  return kind == CLUX_NODE_STMT_RETURN || kind == CLUX_NODE_STMT_BREAK ||
         kind == CLUX_NODE_STMT_CONTINUE;
}
/* ---- lift 临时提升（T10b，§4.17 P3，lift.c 同构平移） ---- */

/* 临时根判定：CALL/CONSTRUCT 且重放类型 disposable。 */
int hoist_is_root(raii_env_t *env, node_t *node) {
  if (!node) {
    return 0;
  }
  node_kind_t kind = node_get_kind(node);
  if (kind != CLUX_NODE_EXPR_CALL && kind != CLUX_NODE_EXPR_CONSTRUCT) {
    return 0;
  }
  return raii_type_needs_dispose(env, raii_expr_type(env, node));
}

/* 惰性父（&&/||/?:）：子表达式条件求值，提升即提前求值破坏短路——
   克隆期整棵解除武装，扫描期同构跳过。 */
static int hoist_is_lazy_parent(node_t *node) {
  if (!node) {
    return 0;
  }
  if (node_get_kind(node) == CLUX_NODE_EXPR_TERNARY) {
    return 1;
  }
  if (node_get_kind(node) != CLUX_NODE_EXPR_BINARY) {
    return 0;
  }
  node_t *symbol = binary_node_get_symbol(node);
  return raii_is_name_form(symbol) &&
         (location_is(node_get_location(symbol), "&&") ||
          location_is(node_get_location(symbol), "||"));
}

/* $dispose$T(...) 调用（LIFECYCLE 趟脱糖产物，hoist 输入形态）：
   #dispose 语义即析构，实参直连克隆不捕获——提升实参再登记析构会是
   双重 dispose。旧单趟中 EXPR_BUILTIN#dispose 经 lifecycle_desugar_dispose
   入口裸克隆绕过 lift guard；拆趟后抑制键迁移为 callee 名叶 $dispose$
   前缀（$ 前缀保留合成名，文本匹配安全），克隆/扫描两通道镜像抑制。 */
static int hoist_is_dispose_call(node_t *node) {
  if (!node || node_get_kind(node) != CLUX_NODE_EXPR_CALL) {
    return 0;
  }
  node_t *callee = call_node_get_callee(node);
  return callee && raii_is_name_form(callee) &&
         raii_leaf_prefix(callee, "$dispose$");
}

/* $tmp$init$ 物化对消费语句（LIFECYCLE 退化产物，§3.15.5）：STMT_EXPR
   包裹 CALL 且首实参为 `$tmp$init$N.&` 取址（verify scan_lifecycle
   邻接形态的后半，多实参钩子调用允许其余实参携带裸构造——按值拷入
   callee 形参、由 callee 块尾 unwind 析构兜底，LIFECYCLE 源头对命
   中源内嵌套构造豁免不二次退化，旧单趟终态即内联存活）。HOIST 捕
   获改写会在物化对之间插语句打断邻接契约，保守直通。 */
static int hoist_is_tmp_init_consumer(node_t *stmt) {
  if (!stmt || node_get_kind(stmt) != CLUX_NODE_STMT_EXPR) {
    return 0;
  }
  node_t *call = stmt_expr_node_get_expr(stmt);
  if (!call || node_get_kind(call) != CLUX_NODE_EXPR_CALL ||
      call_node_get_arg_count(call) == 0) {
    return 0;
  }
  node_t *self_arg = call_node_get_arg(call, 0);
  if (!self_arg || node_get_kind(self_arg) != CLUX_NODE_EXPR_BINARY) {
    return 0;
  }
  node_t *symbol = binary_node_get_symbol(self_arg);
  if (!symbol || !location_is(node_get_location(symbol), ".&")) {
    return 0;
  }
  node_t *lhs = binary_node_get_left(self_arg);
  return lhs && raii_is_name_form(lhs) && raii_leaf_prefix(lhs, "$tmp$init$");
}

/* 子树根扫描（loop_applies 判定）：与捕获规则镜像——惰性上下文、
   函数定义子树、#dispose 实参（直连克隆不捕获；旧形态 builtin 与新
   形态脱糖调用双键）跳过。 */
static int hoist_subtree_has_root(raii_env_t *env, node_t *node) {
  if (!node) {
    return 0;
  }
  node_kind_t kind = node_get_kind(node);
  if (kind == CLUX_NODE_EXPR_FUNC_DECL || kind == CLUX_NODE_STMT_FUNC) {
    return 0;
  }
  if (hoist_is_lazy_parent(node)) {
    return 0;
  }
  if (kind == CLUX_NODE_EXPR_BUILTIN && raii_is_dispose_builtin(node)) {
    return 0;
  }
  if (hoist_is_dispose_call(node)) {
    return 0;
  }
  if (hoist_is_root(env, node)) {
    return 1;
  }
  vec_t *children = node_get_children(node);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    if (hoist_subtree_has_root(env, (node_t *)vec_get(children, idx))) {
      return 1;
    }
  }
  return 0;
}

/* 捕获：临时根克隆体登记 $tmp$N（lift_counter 取号）+ 预渲染类型表
   达式 + $dispose$T callee——渲染即验证，失败返回 NULL（调用方原样
   保留克隆体=pre-P3 行为，泄漏保守正确）；成功返回 $tmp$N 替身叶。 */
static node_t *
hoist_capture(raii_env_t *env, clux_type_t *type, node_t *cloned) {
  if (!type || !cloned) {
    return NULL;
  }
  const location_t *loc = node_get_location(cloned);
  char buf[32];
  int written = snprintf(buf, sizeof(buf), "$tmp$%zu", env->lift_counter);
  if (written <= 0 || (size_t)written >= sizeof(buf)) {
    return NULL;
  }
  const char *callee = raii_dispose_register(env, type, loc);
  node_t *type_node = raii_render_type(env, type, loc);
  if (!callee || !type_node) {
    return NULL;
  }
  hoist_temp_t *entry = allocator_alloc(env->channel, sizeof(hoist_temp_t));
  if (!entry) {
    return NULL;
  }
  entry->name = allocator_alloc(env->channel, (size_t)written + 1);
  if (!entry->name) {
    allocator_free(env->channel, (void **)&entry);
    return NULL;
  }
  memcpy(entry->name, buf, (size_t)written + 1);
  entry->type_node = type_node;
  entry->callee = callee;
  entry->loc = loc;
  entry->value = cloned;
  entry->type = type;
  if (!vec_push(env->lift_temps, entry)) {
    allocator_free(env->channel, (void **)&entry->name);
    allocator_free(env->channel, (void **)&entry);
    return NULL;
  }
  env->lift_counter++;
  return raii_ident(env, entry->name, loc);
}

/* var $tmp$N: T = <init> 逐条提升（TYPE 预渲染不经回填）；成功后
   type_node/value 置 NULL 标记所有权已移入提升 var。失败返回 0。
   T2.3-c 拆层后统一转发 hoist_emit_vars_lc（raii_lifecycle.c）：
   hoist 趱成为捕获主体，class CONSTRUCT 条目须走 undefined + __init__
   到位物化（批F-3 统一钩子协议——VALUE 形态 var t: C = .C{...}
   绕过构造钩子被禁止），其余条目（CALL 源/struct 构造根）value
   形态不变。 */
static int hoist_emit_vars(raii_env_t *env, node_t *block, size_t base) {
  return hoist_emit_vars_lc(env, block, base);
}

/* $dispose$T($tmp.&) 逆序追加（捕获序 LIFO：后捕获的临时先析构；
   .& 与 var 出口析构同形态）。失败返回 0。 */
static int hoist_emit_disposes(raii_env_t *env, node_t *block, size_t base) {
  for (size_t idx = vec_get_size(env->lift_temps); idx > base; idx--) {
    hoist_temp_t *entry = (hoist_temp_t *)vec_get(env->lift_temps, idx - 1);
    node_t *callee = raii_ident(env, entry->callee, entry->loc);
    node_t *target = callee ? raii_ident(env, entry->name, entry->loc) : NULL;
    node_t *stmt =
        target ? raii_call_stmt_of(env, callee, target, 1, entry->loc) : NULL;
    if (!stmt) {
      return 0;
    }
    node_add_child(block, stmt);
  }
  return 1;
}

/* 释放 pending 条目（flush 后 / 失败残留统一清理）。 */
static void hoist_drain(raii_env_t *env, size_t base) {
  while (vec_get_size(env->lift_temps) > base) {
    hoist_temp_t *entry = (hoist_temp_t *)vec_erase(
        env->lift_temps, vec_get_size(env->lift_temps) - 1);
    if (entry) {
      allocator_free(env->channel, (void **)&entry->name);
      allocator_free(env->channel, (void **)&entry);
    }
  }
}

/* return 值子树引用判定（$ret 物化条件之二）：子树内任一名字叶命中
   func_mark..栈顶区间 dispose 条目名（保守文本匹配——内层同名遮蔽的
   误判只导致多余物化，copy 语义等价）。跳过嵌套函数体。 */
static int hoist_unwind_value_refs(raii_env_t *env, node_t *node) {
  if (!node) {
    return 0;
  }
  node_kind_t kind = node_get_kind(node);
  if (kind == CLUX_NODE_EXPR_FUNC_DECL || kind == CLUX_NODE_STMT_FUNC) {
    return 0;
  }
  if (kind == CLUX_NODE_LITERAL_IDENTIFIER &&
      vec_get_size(env->stack) > env->func_mark) {
    for (size_t idx = vec_get_size(env->stack); idx > env->func_mark; idx--) {
      raii_ref_t *ref = (raii_ref_t *)vec_get(env->stack, idx - 1);
      if (!ref->is_defer && ref->name &&
          location_is(node_get_location(node), ref->name)) {
        return 1;
      }
    }
    return 0;
  }
  vec_t *children = node_get_children(node);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    if (hoist_unwind_value_refs(env, (node_t *)vec_get(children, idx))) {
      return 1;
    }
  }
  return 0;
}

static int hoist_unwind_return_captures(raii_env_t *env, node_t *ret_src) {
  if (vec_get_size(env->stack) <= env->func_mark) {
    return 0;
  }
  return hoist_unwind_value_refs(env, stmt_return_node_get_value(ret_src));
}

/* unwind 条目类型反查：栈顶向下首命中名（内层遮蔽优先，与 scope
   语义对齐）——return 值根重放缺失时的物化类型回退。 */
static clux_type_t *hoist_unwind_lookup_type(raii_env_t *env, node_t *value) {
  if (!value || node_get_kind(value) != CLUX_NODE_LITERAL_IDENTIFIER) {
    return NULL;
  }
  for (size_t idx = vec_get_size(env->stack); idx > env->func_mark; idx--) {
    raii_ref_t *ref = (raii_ref_t *)vec_get(env->stack, idx - 1);
    if (!ref->is_defer && ref->type && ref->name &&
        location_is(node_get_location(value), ref->name)) {
      return ref->type;
    }
  }
  return NULL;
}

/* $ret 物化（§4.17.3）：return 克隆体值摘出 → var $ret$N: T = <expr>
   （匿名值 move 具名化）→ return 槽改指 $ret$N（$ret 不析构，所有权
   流出）。类型取值根重放，缺失退 unwind 条目登记类型，皆无返回 0
   （调用方跳过析构保语义——泄漏保守正确）。 */
static int hoist_materialize_return(raii_env_t *env,
                                    node_t *block,
                                    node_t *src_ret,
                                    node_t *ret_clone) {
  node_t *src_value = stmt_return_node_get_value(src_ret);
  node_t *value_clone = stmt_return_node_get_value(ret_clone);
  if (!src_value || !value_clone) {
    return 0;
  }
  clux_type_t *type = raii_expr_type(env, src_value);
  if (!type) {
    type = hoist_unwind_lookup_type(env, src_value);
  }
  if (!type) {
    return 0;
  }
  const location_t *loc = node_get_location(src_ret);
  char buf[32];
  int written = snprintf(buf, sizeof(buf), "$ret$%zu", env->lift_counter);
  if (written <= 0 || (size_t)written >= sizeof(buf)) {
    return 0;
  }
  node_t *type_node = raii_render_type(env, type, loc);
  node_t *var = type_node ? create_stmt_var_node(env->facade) : NULL;
  node_t *kw = var ? raii_symbol(env, "var", loc) : NULL;
  node_t *name = kw ? raii_ident(env, buf, loc) : NULL;
  if (!var || !kw || !name) {
    return 0;
  }
  raii_synth_loc(var, loc);
  stmt_var_node_set_keyword(var, kw);
  stmt_var_node_set_name(var, name);
  stmt_var_node_set_type(var, type_node);
  stmt_var_node_set_value(var, value_clone);
  stmt_var_node_set_export(var, NULL);
  stmt_var_node_set_comptime(var, NULL);
  node_add_child(block, var);
  env->lift_counter++;
  node_t *ret_ref = raii_ident(env, buf, loc);
  if (!ret_ref) {
    return 0;
  }
  node_set_child(ret_clone, CLUX_STMT_RETURN_VALUE, ret_ref);
  return 1;
}

/* 语句槽武装白名单：表达式槽可能含临时根的语句形态（return/var 已
   由专属分支接管，foreach 为 desugar 降维前防御保留）。 */
static int hoist_slot_applies(node_t *stmt) {
  if (!stmt) {
    return 0;
  }
  switch (node_get_kind(stmt)) {
  case CLUX_NODE_STMT_EXPR:
  case CLUX_NODE_STMT_IF:
  case CLUX_NODE_STMT_SWITCH:
  case CLUX_NODE_STMT_ASSERT:
  case CLUX_NODE_STMT_RETURN:
  case CLUX_NODE_STMT_VAR:
  case CLUX_NODE_STMT_FOREACH:
    return 1;
  default:
    return 0;
  }
}

/* ---- 循环降维（§4.17 P3 零 flag 方案） ---- */

/* cond gate 块：{ [vars]; if (cond') {} else { [析构] break; } [析构]; }
   ——空 then 块；假臂先析构再 break，真臂尾析构，两分支互斥。cond
   武装克隆（捕获临时的 var 与析构全落 gate 块内，每轮随块重建作用
   域，求值次数与原语义一致）。失败返回 NULL。 */
static node_t *hoist_cond_gate(raii_env_t *env, node_t *cond_src) {
  const location_t *loc = node_get_location(cond_src);
  node_t *gate = create_stmt_block_node(env->facade);
  if (!gate) {
    return NULL;
  }
  raii_synth_loc(gate, loc);
  size_t base = vec_get_size(env->lift_temps);
  int saved_active = env->lift_active;
  int saved_skip = env->lift_skip_top;
  env->lift_active = 1;
  env->lift_skip_top = 0;
  node_t *cond_clone = raii_clone(env, cond_src);
  env->lift_active = saved_active;
  env->lift_skip_top = saved_skip;
  if (!cond_clone) {
    return NULL;
  }
  int captured = vec_get_size(env->lift_temps) > base;
  if (captured && !hoist_emit_vars(env, gate, base)) {
    return NULL;
  }
  node_t *then_block = create_stmt_block_node(env->facade);
  node_t *else_block = create_stmt_block_node(env->facade);
  if (!then_block || !else_block) {
    return NULL;
  }
  raii_synth_loc(then_block, loc);
  raii_synth_loc(else_block, loc);
  if (captured && !hoist_emit_disposes(env, else_block, base)) {
    return NULL;
  }
  node_t *brk = create_stmt_break_node(env->facade);
  if (!brk) {
    return NULL;
  }
  raii_synth_loc(brk, loc);
  node_add_child(else_block, brk);
  node_t *if_stmt = create_stmt_if_node(env->facade);
  if (!if_stmt) {
    return NULL;
  }
  raii_synth_loc(if_stmt, loc);
  stmt_if_node_set_condition(if_stmt, cond_clone);
  stmt_if_node_set_then(if_stmt, then_block);
  stmt_if_node_set_else(if_stmt, else_block);
  node_add_child(gate, if_stmt);
  if (captured) {
    if (!hoist_emit_disposes(env, gate, base)) {
      return NULL;
    }
    hoist_drain(env, base);
  }
  return gate;
}

/* update gate 块（for UPDATE 槽，STMT_BLOCK 形态）：{ [vars];
   <update>'; [析构]; }——无 break（退出由 body 首的 cond gate 决定），
   continue 经 for 出口协议先走 update 再走 cond，与原语义对齐。 */
static node_t *hoist_update_gate(raii_env_t *env, node_t *update_src) {
  const location_t *loc = node_get_location(update_src);
  node_t *gate = create_stmt_block_node(env->facade);
  if (!gate) {
    return NULL;
  }
  raii_synth_loc(gate, loc);
  size_t base = vec_get_size(env->lift_temps);
  int saved_active = env->lift_active;
  int saved_skip = env->lift_skip_top;
  env->lift_active = 1;
  env->lift_skip_top = 0;
  node_t *update_clone = raii_clone(env, update_src);
  env->lift_active = saved_active;
  env->lift_skip_top = saved_skip;
  if (!update_clone) {
    return NULL;
  }
  int captured = vec_get_size(env->lift_temps) > base;
  if (captured && !hoist_emit_vars(env, gate, base)) {
    return NULL;
  }
  node_t *wrap = create_stmt_expr_node(env->facade);
  if (!wrap) {
    return NULL;
  }
  raii_synth_loc(wrap, loc);
  stmt_expr_node_set_expr(wrap, update_clone);
  node_add_child(gate, wrap);
  if (captured) {
    if (!hoist_emit_disposes(env, gate, base)) {
      return NULL;
    }
    hoist_drain(env, base);
  }
  return gate;
}

/* 循环降维判定：while/do-while 查 cond，for 查 init/cond/update 三
   槽（输入树上判定）。 */
static int hoist_loop_applies(raii_env_t *env, node_t *stmt) {
  node_kind_t kind = node_get_kind(stmt);
  if (kind == CLUX_NODE_STMT_WHILE || kind == CLUX_NODE_STMT_DO_WHILE) {
    node_t *cond = kind == CLUX_NODE_STMT_WHILE
                       ? stmt_while_node_get_condition(stmt)
                       : stmt_do_while_node_get_condition(stmt);
    return hoist_subtree_has_root(env, cond);
  }
  if (kind == CLUX_NODE_STMT_FOR) {
    return hoist_subtree_has_root(env, stmt_for_node_get_init(stmt)) ||
           hoist_subtree_has_root(env, stmt_for_node_get_condition(stmt)) ||
           hoist_subtree_has_root(env, stmt_for_node_get_update(stmt));
  }
  return 0;
}

/* 直接层退出点收集（do-while 前插 gate 共用）：break/continue signal
   在循环边界被 exec 消费、跳过块尾语句——纯块尾追加对该形态漏求值。
   continue_only=1 时只收 CONTINUE。 */
typedef struct {
  node_t *parent;
  size_t idx;
} hoist_exit_hit_t;

static void hoist_collect_exit_hits(raii_env_t *env,
                                    node_t *block,
                                    vec_t *hits,
                                    int continue_only) {
  if (!block) {
    return;
  }
  vec_t *kids = node_get_children(block);
  size_t count = vec_get_size(kids);
  for (size_t idx = 0; idx < count; idx++) {
    node_t *child = (node_t *)vec_get(kids, idx);
    if (!child) {
      continue;
    }
    switch (node_get_kind(child)) {
    case CLUX_NODE_STMT_CONTINUE:
    case CLUX_NODE_STMT_BREAK: {
      if (continue_only && node_get_kind(child) != CLUX_NODE_STMT_CONTINUE) {
        break;
      }
      hoist_exit_hit_t *hit =
          allocator_alloc(env->channel, sizeof(hoist_exit_hit_t));
      if (hit) {
        hit->parent = block;
        hit->idx = idx;
        (void)vec_push(hits, hit);
      }
      break;
    }
    case CLUX_NODE_STMT_BLOCK:
      hoist_collect_exit_hits(env, child, hits, continue_only);
      break;
    case CLUX_NODE_STMT_IF:
      hoist_collect_exit_hits(
          env, stmt_if_node_get_then(child), hits, continue_only);
      hoist_collect_exit_hits(
          env, stmt_if_node_get_else(child), hits, continue_only);
      break;
    case CLUX_NODE_STMT_SWITCH: {
      node_t *branches = stmt_switch_node_get_body(child);
      vec_t *brs = branches ? node_get_children(branches) : NULL;
      for (size_t b = 0; brs && b < vec_get_size(brs); b++) {
        hoist_collect_exit_hits(
            env,
            switch_branch_node_get_body((node_t *)vec_get(brs, b)),
            hits,
            continue_only);
      }
      break;
    }
    default:
      break;
    }
  }
}

/* while (C) B → for(;;) { gate(C); B'; }（B' 保持源块嵌套，break/
   continue 仍绑最近循环=for）。降维体是手工构造不经循环节点通道，
   body 克隆前手动设 loop_mark 水位（体内退出点 unwind 底）。 */
static int hoist_lower_while(raii_env_t *env, node_t *src, node_t *block_out) {
  const location_t *loc = node_get_location(src);
  node_t *gate = hoist_cond_gate(env, stmt_while_node_get_condition(src));
  if (!gate) {
    return 0;
  }
  size_t saved_loop_mark = env->loop_mark;
  env->loop_mark = vec_get_size(env->stack);
  node_t *body_clone = raii_clone(env, stmt_while_node_get_body(src));
  env->loop_mark = saved_loop_mark;
  if (!body_clone) {
    return 0;
  }
  node_t *for_body = create_stmt_block_node(env->facade);
  if (!for_body) {
    return 0;
  }
  raii_synth_loc(for_body, loc);
  node_add_child(for_body, gate);
  node_add_child(for_body, body_clone);
  node_t *loop = create_stmt_for_node(env->facade);
  if (!loop) {
    return 0;
  }
  raii_synth_loc(loop, loc);
  stmt_for_node_set_init(loop, NULL);
  stmt_for_node_set_condition(loop, NULL); /* NULL=恒真（gate 接管 cond） */
  stmt_for_node_set_update(loop, NULL);
  stmt_for_node_set_body(loop, for_body);
  node_add_child(block_out, loop);
  return 1;
}

/* do B while (C) → for(;;) { B'; gate(C); }——gate 放 body 尾；体内
   直接层 continue 前同构前插独立 gate（原语义 continue 会再求值一次
   cond：假→gate 内析构后 break 正确终止，真→回块顶正确继续；每次
   gate 独立克隆、独立 $tmp 编号、独立块作用域）。break 无需前插
   （跳出循环不再求值 cond）。gate 不能放 UPDATE 槽（exec for-update
   不消费 break 信号会被吞掉导致死循环）。 */
static int
hoist_lower_do_while(raii_env_t *env, node_t *src, node_t *block_out) {
  const location_t *loc = node_get_location(src);
  node_t *cond_src = stmt_do_while_node_get_condition(src);
  size_t saved_loop_mark = env->loop_mark;
  env->loop_mark = vec_get_size(env->stack);
  node_t *body_clone = raii_clone(env, stmt_do_while_node_get_body(src));
  env->loop_mark = saved_loop_mark;
  if (!body_clone) {
    return 0;
  }
  vec_t *hits = create_vec(env->channel);
  int ok = hits != NULL;
  if (ok) {
    hoist_collect_exit_hits(env, body_clone, hits, 1);
  }
  /* 逆序前插：后端 hit 先处理，vec_insert 才不改变未处理 hit 的下标。 */
  for (size_t h = vec_get_size(hits); ok && h > 0; h--) {
    hoist_exit_hit_t *hit = (hoist_exit_hit_t *)vec_get(hits, h - 1);
    node_t *cont_gate = hit ? hoist_cond_gate(env, cond_src) : NULL;
    if (!cont_gate) {
      ok = 0;
      break;
    }
    node_set_parent(cont_gate, hit->parent);
    vec_insert(node_get_children(hit->parent), hit->idx, cont_gate);
    /* hit 仍留在 hits 中，由下方清尾循环统一 erase+free（此处先
       free 会对同一指针双重释放）。 */
  }
  while (vec_get_size(hits) > 0) {
    hoist_exit_hit_t *hit =
        (hoist_exit_hit_t *)vec_erase(hits, vec_get_size(hits) - 1);
    if (hit) {
      allocator_free(env->channel, (void **)&hit);
    }
  }
  delete_vec(&hits);
  node_t *gate = ok ? hoist_cond_gate(env, cond_src) : NULL;
  if (!gate) {
    return 0;
  }
  node_t *for_body = create_stmt_block_node(env->facade);
  if (!for_body) {
    return 0;
  }
  raii_synth_loc(for_body, loc);
  node_add_child(for_body, body_clone);
  node_add_child(for_body, gate);
  node_t *loop = create_stmt_for_node(env->facade);
  if (!loop) {
    return 0;
  }
  raii_synth_loc(loop, loc);
  stmt_for_node_set_init(loop, NULL);
  stmt_for_node_set_condition(loop, NULL);
  stmt_for_node_set_update(loop, NULL);
  stmt_for_node_set_body(loop, for_body);
  node_add_child(block_out, loop);
  return 1;
}

/* for (I; C; U) B 降低策略（分段处置）：
   - I 含根：临时物化到循环外（var 提到 for 前、析构接 for 后——
     $tmp 引用只在 init 槽，延后释放安全；var 形态 skip_top 直通）；
   - C 含根：gate 入 body 首，COND 槽置空（NULL=恒真）；
   - U 含根：gate 块入 UPDATE 槽；
   - 无根段位保持原槽原样克隆。 */
static int hoist_lower_for(raii_env_t *env, node_t *src, node_t *block_out) {
  const location_t *loc = node_get_location(src);
  /* init：var 形态顶层直通（bind 免 __init_copy__ 二次拷贝），表达式
     形态照常捕获。 */
  node_t *init_src = stmt_for_node_get_init(src);
  size_t init_base = vec_get_size(env->lift_temps);
  node_t *init_clone = NULL;
  if (init_src) {
    int saved_active = env->lift_active;
    int saved_skip = env->lift_skip_top;
    env->lift_active = 1;
    env->lift_skip_top = node_get_kind(init_src) == CLUX_NODE_STMT_VAR ? 1 : 0;
    init_clone = raii_clone(env, init_src);
    env->lift_active = saved_active;
    env->lift_skip_top = saved_skip;
    if (!init_clone) {
      return 0;
    }
  }
  node_t *cond_src = stmt_for_node_get_condition(src);
  node_t *cond_gate = NULL;
  node_t *cond_clone = NULL;
  if (cond_src && hoist_subtree_has_root(env, cond_src)) {
    cond_gate = hoist_cond_gate(env, cond_src);
    if (!cond_gate) {
      return 0;
    }
  } else if (cond_src) {
    cond_clone = raii_clone(env, cond_src);
    if (!cond_clone) {
      return 0;
    }
  }
  node_t *update_src = stmt_for_node_get_update(src);
  node_t *update_gate = NULL;
  node_t *update_clone = NULL;
  if (update_src && hoist_subtree_has_root(env, update_src)) {
    update_gate = hoist_update_gate(env, update_src);
    if (!update_gate) {
      return 0;
    }
  } else if (update_src) {
    update_clone = raii_clone(env, update_src);
    if (!update_clone) {
      return 0;
    }
  }
  size_t saved_loop_mark = env->loop_mark;
  env->loop_mark = vec_get_size(env->stack);
  node_t *body_clone = raii_clone(env, stmt_for_node_get_body(src));
  env->loop_mark = saved_loop_mark;
  if (!body_clone) {
    return 0;
  }
  node_t *for_body = create_stmt_block_node(env->facade);
  if (!for_body) {
    return 0;
  }
  raii_synth_loc(for_body, loc);
  if (cond_gate) {
    node_add_child(for_body, cond_gate);
  }
  node_add_child(for_body, body_clone);
  node_t *loop = create_stmt_for_node(env->facade);
  if (!loop) {
    return 0;
  }
  raii_synth_loc(loop, loc);
  stmt_for_node_set_init(loop, init_clone);
  stmt_for_node_set_condition(loop, cond_clone);
  stmt_for_node_set_update(loop, update_gate ? update_gate : update_clone);
  stmt_for_node_set_body(loop, for_body);
  int init_captured = vec_get_size(env->lift_temps) > init_base;
  if (init_captured && !hoist_emit_vars(env, block_out, init_base)) {
    return 0;
  }
  node_add_child(block_out, loop);
  if (init_captured) {
    if (!hoist_emit_disposes(env, block_out, init_base)) {
      return 0;
    }
    hoist_drain(env, init_base);
  }
  return 1;
}

static int hoist_lower_loop(raii_env_t *env, node_t *src, node_t *block_out) {
  node_kind_t kind = node_get_kind(src);
  if (kind == CLUX_NODE_STMT_WHILE) {
    return hoist_lower_while(env, src, block_out);
  }
  if (kind == CLUX_NODE_STMT_DO_WHILE) {
    return hoist_lower_do_while(env, src, block_out);
  }
  if (kind == CLUX_NODE_STMT_FOR) {
    return hoist_lower_for(env, src, block_out);
  }
  return 0;
}

/* §4.17 P3 临时值捕获 guard：武装上下文（lift_active）命中 disposable
   临时根 → 先克隆（子树解除武装：嵌套临时不捕获，防 $tmpN 初始化引
   用后捕获的 $tmpM 的 use-before-declare）再捕获为 $tmp$N 替身；捕获
   失败（类型不可渲染/分配失败）原样保留克隆体（pre-P3 行为）。非武
   装上下文与命中失败退化为通用克隆。 */
static node_t *hoist_guard(raii_env_t *env, node_t *src) {
  /* 捕获单点门（T2.3-c）：LIFECYCLE 趟恒裸克隆（提升归 HOIST 趟）。 */
  if (env->phase != RAII_PHASE_HOIST || !env->lift_active ||
      !hoist_is_root(env, src)) {
    return raii_clone(env, src);
  }
  clux_type_t *type = raii_expr_type(env, src);
  int saved_active = env->lift_active;
  env->lift_active = 0;
  node_t *cloned = raii_clone(env, src);
  env->lift_active = saved_active;
  if (!cloned) {
    return NULL;
  }
  node_t *subst = type ? hoist_capture(env, type, cloned) : NULL;
  return subst ? subst : cloned;
}

/* ---- 克隆主体 ---- */

node_t *raii_clone(raii_env_t *env, node_t *src) {
  if (!src) {
    return NULL;
  }
  node_kind_t kind = node_get_kind(src);
  /* #dispose 脱糖（表达式槽整体替换；非 dispose builtin 走通用克隆）。
     phase 门（T2.3-c）：归 LIFECYCLE 趟——HOIST 输入已零 #dispose 残
     留，走通用克隆。 */
  if (env->phase == RAII_PHASE_LIFECYCLE && kind == CLUX_NODE_EXPR_BUILTIN &&
      raii_is_dispose_builtin(src)) {
    return lifecycle_desugar_dispose(env, src);
  }
  size_t saved_loop_mark = env->loop_mark;
  size_t saved_func_mark = env->func_mark;
  node_t *saved_ret_expr = env->cur_ret_expr;
  size_t binds_base = vec_get_size(env->binds);
  if (kind == CLUX_NODE_STMT_FOR || kind == CLUX_NODE_STMT_WHILE ||
      kind == CLUX_NODE_STMT_DO_WHILE) {
    env->loop_mark = vec_get_size(env->stack);
  } else if (kind == CLUX_NODE_STMT_FUNC ||
             (kind == CLUX_NODE_EXPR_FUNC_DECL &&
              (!node_get_parent(src) ||
               node_get_kind(node_get_parent(src)) != CLUX_NODE_STMT_FUNC))) {
    /* 函数边界水位：体内 return/break/continue unwind 不越出；形参
       名字→类型入 binds（#dispose 形参实参查名面；形参不自动析构，
       与旧管线一致）。STMT_FUNC 包装层统一处理（EXPR_FUNC_DECL 与
       函数表达式共用 kind，父级 STMT_FUNC 时跳过防双登记）。 */
    env->func_mark = vec_get_size(env->stack);
    env->loop_mark = env->func_mark;
    node_t *decl =
        kind == CLUX_NODE_STMT_FUNC ? stmt_func_node_get_func_decl(src) : src;
    env->cur_ret_expr = decl ? func_decl_node_get_return(decl) : NULL;
    node_t *params = decl ? func_decl_node_get_params(decl) : NULL;
    size_t count = params ? func_params_node_get_param_count(params) : 0;
    for (size_t idx = 0; idx < count; idx++) {
      node_t *param = func_params_node_get_param(params, idx);
      node_t *name = param ? func_param_node_get_name(param) : NULL;
      if (!raii_is_name_form(name)) {
        continue;
      }
      char *text = raii_leaf_text(env, name);
      clux_type_t *type = raii_type_eval(env, func_param_node_get_type(param));
      int ok = text ? raii_bind_push(env, text, type) : 1;
      if (text) {
        allocator_free(env->channel, (void **)&text);
      }
      if (!ok) {
        env->loop_mark = saved_loop_mark;
        env->func_mark = saved_func_mark;
        env->cur_ret_expr = saved_ret_expr;
        return NULL;
      }
    }
  }
  node_t *out = create_node(env->facade, kind);
  if (!out) {
    env->loop_mark = saved_loop_mark;
    env->func_mark = saved_func_mark;
    env->cur_ret_expr = saved_ret_expr;
    return NULL;
  }
  node_set_location(out, node_get_location(src));
  int ok = 1;
  if (kind == CLUX_NODE_PROGRAM) {
    ok = hoist_process_stmt_children(env, node_get_children(src), out, 1);
  } else if (kind == CLUX_NODE_STMT_BLOCK) {
    ok = hoist_process_stmt_children(env, node_get_children(src), out, 0);
  } else {
    /* §4.17 P3 槽位克隆通道（children 级 guard dispatch，clone.c 同构）：
       武装上下文下——惰性父（&&/||/?:）整棵解除（提升即提前求值破坏
       短路）；$dispose$ 调用整棵解除（实参直连克隆不捕获——析构语义
       下提升即双重 dispose，镜像旧单趟 desugar 入口裸克隆绕过 guard）；
       skip_top 命中 VAR/RETURN 帧 VALUE 槽时顶层直通（bypass guard 后
       立即复位，嵌套子树照常捕获）；函数定义子树（形参/捕获默认值在
       调用点求值，非本槽求值位）解除；其余子节点经 lift guard（临时
       根捕获为 $tmp$N 替身）。 */
    vec_t *children = node_get_children(src);
    int saved_lift_active = env->lift_active;
    if (env->lift_active &&
        (hoist_is_lazy_parent(src) || hoist_is_dispose_call(src))) {
      env->lift_active = 0;
    }
    for (size_t idx = 0; ok && idx < vec_get_size(children); idx++) {
      node_t *child = (node_t *)vec_get(children, idx);
      if (!child) {
        node_add_child(out, NULL); /* NULL 槽保留下标（同 desugar 协议） */
        continue;
      }
      if (env->lift_active && env->lift_skip_top &&
          ((kind == CLUX_NODE_STMT_VAR && idx == (size_t)CLUX_STMT_VAR_VALUE) ||
           (kind == CLUX_NODE_STMT_RETURN &&
            idx == (size_t)CLUX_STMT_RETURN_VALUE))) {
        env->lift_skip_top = 0;
        node_t *clone = raii_clone(env, child);
        if (!clone) {
          ok = 0;
          continue;
        }
        node_add_child(out, clone);
        continue;
      }
      if (env->lift_active &&
          (node_get_kind(child) == CLUX_NODE_EXPR_FUNC_DECL ||
           node_get_kind(child) == CLUX_NODE_STMT_FUNC)) {
        int fn_saved_active = env->lift_active;
        env->lift_active = 0;
        node_t *clone = raii_clone(env, child);
        env->lift_active = fn_saved_active;
        if (!clone) {
          ok = 0;
          continue;
        }
        node_add_child(out, clone);
        continue;
      }
      node_t *clone = hoist_guard(env, child);
      if (!clone) {
        ok = 0;
        continue;
      }
      node_add_child(out, clone);
    }
    env->lift_active = saved_lift_active;
  }
  raii_binds_truncate(env, binds_base);
  env->loop_mark = saved_loop_mark;
  env->func_mark = saved_func_mark;
  env->cur_ret_expr = saved_ret_expr;
  return ok ? out : NULL;
}
/* ---- 块通道：defer/dipose 登记 / 调用摘除 / 退出点展开 / 块尾 ---- */

/* desugar 已插 defer 退出点调用识别：STMT_EXPR(EXPR_CALL(callee=binary
   "."，left 叶 $defer$ 前缀，right 叶 "$callee"))——识别即整体摘除，
   展开点由 unwind 统一重发（与 dispose 交错 LIFO）。用户闭包调用
   left 非 $defer$ 前缀不受影响。 */
static int hoist_is_defer_exit_call(node_t *stmt) {
  if (!stmt || node_get_kind(stmt) != CLUX_NODE_STMT_EXPR) {
    return 0;
  }
  node_t *call = stmt_expr_node_get_expr(stmt);
  if (!call || node_get_kind(call) != CLUX_NODE_EXPR_CALL) {
    return 0;
  }
  node_t *callee = call_node_get_callee(call);
  if (!callee || node_get_kind(callee) != CLUX_NODE_EXPR_BINARY) {
    return 0;
  }
  node_t *left = binary_node_get_left(callee);
  node_t *right = binary_node_get_right(callee);
  return raii_leaf_prefix(left, "$defer$") && right &&
         raii_is_name_form(right) &&
         location_is(node_get_location(right), "$callee");
}

/* ---- T2.3-c hoist 前置：ret_exempt 与三表重发现 ---- */

/* ret_exempt 命中判定（R2，字符串全等）。 */
static int hoist_ret_exempt_hit(raii_env_t *env, const char *name) {
  for (size_t idx = 0; idx < vec_get_size(env->ret_exempt); idx++) {
    if (strcmp((const char *)vec_get(env->ret_exempt, idx), name) == 0) {
      return 1;
    }
  }
  return 0;
}

/* ret_exempt 预扫（先序全树）：STMT_RETURN 值恰为 $ 前缀名字叶（
   lifecycle 退化产物）→ 名字文本复制入表。失败返回 -1。 */
static int hoist_ret_exempt_scan(raii_env_t *env, node_t *node) {
  if (!node) {
    return 0;
  }
  if (node_get_kind(node) == CLUX_NODE_STMT_RETURN) {
    node_t *value = stmt_return_node_get_value(node);
    if (value && raii_is_name_form(value) && raii_leaf_prefix(value, "$")) {
      char *text = raii_leaf_text(env, value);
      if (!text) {
        return -1;
      }
      if (!vec_push(env->ret_exempt, text)) {
        allocator_free(env->channel, (void **)&text);
        return -1;
      }
    }
  }
  vec_t *children = node_get_children(node);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    if (hoist_ret_exempt_scan(env, (node_t *)vec_get(children, idx)) != 0) {
      return -1;
    }
  }
  return 0;
}

/* 三表重发现实参类型重放：PTR 解基类型直传，其余原样。失败 NULL。 */
static clux_type_t *raii_life_replay_type(raii_env_t *env, node_t *arg) {
  clux_type_t *type = raii_expr_type(env, arg);
  if (!type) {
    return NULL;
  }
  if (clux_type_kind_unwrap(type) == CLUX_TYPE_PTR) {
    return clux_type_get_ptr_base(type);
  }
  return type;
}

/* 三表重发现预扫（块通道逐语句位）：$ 前缀合成 callee 的生命周期调用
   补登记——$dispose$T / $copy$T 单实参按 mode 登记；$assign$D$S 双实
   参 register2（同型退化 register、跨型经 impl 登记 mangle2）。深层
   STMT_BLOCK/STMT_FUNC/EXPR_FUNC_DECL 不下钻（递归通道各自预扫）；类
   型重放失败防御跳过。 */
static void raii_life_rediscover(raii_env_t *env, node_t *node) {
  if (!node) {
    return;
  }
  node_kind_t kind = node_get_kind(node);
  if (kind == CLUX_NODE_STMT_BLOCK || kind == CLUX_NODE_STMT_FUNC ||
      kind == CLUX_NODE_EXPR_FUNC_DECL) {
    return;
  }
  if (kind == CLUX_NODE_EXPR_CALL) {
    node_t *callee = call_node_get_callee(node);
    if (callee && raii_is_name_form(callee)) {
      raii_life_mode_t mode =
          raii_leaf_prefix(callee, "$dispose$")
              ? RAII_LIFE_DISPOSE
              : (raii_leaf_prefix(callee, "$copy$") ? RAII_LIFE_COPY
                                                    : RAII_LIFE_ASSIGN);
      if (mode != RAII_LIFE_ASSIGN) {
        node_t *arg = call_node_get_arg(node, 0);
        clux_type_t *type = arg ? raii_life_replay_type(env, arg) : NULL;
        if (type) {
          raii_life_register(env, type, node_get_location(node), mode);
        }
      } else if (raii_leaf_prefix(callee, "$assign$")) {
        node_t *dst = call_node_get_arg(node, 0);
        node_t *src = call_node_get_arg(node, 1);
        clux_type_t *dst_type = dst ? raii_life_replay_type(env, dst) : NULL;
        clux_type_t *src_type = src ? raii_life_replay_type(env, src) : NULL;
        if (dst_type) {
          raii_life_register2(env,
                              dst_type,
                              src_type,
                              node_get_location(node),
                              RAII_LIFE_ASSIGN);
        }
      }
    }
  }
  vec_t *children = node_get_children(node);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    raii_life_rediscover(env, (node_t *)vec_get(children, idx));
  }
}

/* ---- $tmp$init$ 延迟登记（T2.3-c 拆趟行为保持，HOIST-only） ---- */

/* 值子树单名引用判定：子树内任一名字叶文本等于 name（跳过嵌套函数
   体）。$tmp$init$ 消费者 var 识别用。 */
static int hoist_value_refs_name(node_t *node, const char *name) {
  if (!node || !name) {
    return 0;
  }
  node_kind_t kind = node_get_kind(node);
  if (kind == CLUX_NODE_EXPR_FUNC_DECL || kind == CLUX_NODE_STMT_FUNC) {
    return 0;
  }
  if (kind == CLUX_NODE_LITERAL_IDENTIFIER) {
    return location_is(node_get_location(node), name);
  }
  vec_t *children = node_get_children(node);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    if (hoist_value_refs_name((node_t *)vec_get(children, idx), name)) {
      return 1;
    }
  }
  return 0;
}

/* pending 全量归栈（FIFO 保序）。失败返回 0。 */
static int hoist_pending_flush(raii_env_t *env, vec_t *pending) {
  while (vec_get_size(pending) > 0) {
    raii_ref_t *ref = (raii_ref_t *)vec_erase(pending, 0);
    if (!vec_push(env->stack, ref)) {
      allocator_free(env->channel, (void **)&ref->name);
      allocator_free(env->channel, (void **)&ref);
      return 0;
    }
  }
  return 1;
}

/* pending 分区归栈（var 消费者识别）：值子树未引用的条目先于本 var
   归栈（其消费语句已处理完，旧单趟在消费点登记）；引用条目（本 var
   为退化宿主——字段退化/var 初值调用退化产物）滞留队首，待本 var 自
   身 ref 归栈后由 hoist_pending_flush 补齐（镜像旧序：宿主 ref 先、退化
   tmp ref 后）。组内 FIFO 保序。失败返回 0。 */
static int
hoist_pending_partition(raii_env_t *env, vec_t *pending, node_t *value) {
  size_t count = vec_get_size(pending);
  size_t keep = 0;
  for (size_t idx = 0; idx < count; idx++) {
    raii_ref_t *ref = (raii_ref_t *)vec_get(pending, idx);
    if (ref->name && hoist_value_refs_name(value, ref->name)) {
      vec_set(pending, keep, ref);
      keep++;
      continue;
    }
    if (!vec_push(env->stack, ref)) {
      allocator_free(env->channel, (void **)&ref->name);
      allocator_free(env->channel, (void **)&ref);
      return 0;
    }
  }
  while (vec_get_size(pending) > keep) {
    (void)vec_erase(pending, vec_get_size(pending) - 1);
  }
  return 1;
}

/* pending 残留释放（失败/块尾截断路径）。 */
static void hoist_pending_free(raii_env_t *env, vec_t *pending) {
  while (vec_get_size(pending) > 0) {
    raii_ref_t *ref =
        (raii_ref_t *)vec_erase(pending, vec_get_size(pending) - 1);
    if (ref) {
      allocator_free(env->channel, (void **)&ref->name);
      allocator_free(env->channel, (void **)&ref);
    }
  }
}

/* 块通道（STMT_BLOCK / PROGRAM 共用）：base/binds_base = 入口水位。
   双 phase 共享（T2.3-c）：LIFECYCLE 走 lc 退化分支（var/fields/
   args/assign/ret，裸克隆，$tmp var 语句发射到块内）；HOIST 走登记
   与提升分支（defer 摘除/ref 登记/binds/lift 武装/循环降维/exit 展开
   /块尾 unwind + 逐语句位三表重发现）。binds 名字栈两相都维护（类
   型重放依赖）。
   - 块是槽武装的唯一权威（clone.c 同构）：进入即解除继承的武装
     （臂块/闭包体等表达式上下文内嵌块不自外层继承捕获权——armed
     上下文里臂未走分支语句的临时若气泡到外层槽，会在分支条件求值
     前构造，破坏条件求值语义），逐子语句由槽驱动重臂，退出恢复；
   - defer 调用摘除：识别 desugar 已插调用，语句整体跳过（unwind 重发）；
   - STMT_VAR：defer 条目（名字叶 $defer$ 前缀）→ push defer ref；
     否则 TYPE 槽求值入 binds，模块级外 disposable → push dispose
     ref + 合成函数登记；非 defer 非模块级 var 值槽武装克隆
     （skip_top 直通顶层单一临时根，嵌套临时提升到语句前、析构
     追加语句后）；
   - RETURN/BREAK/CONTINUE → 武装克隆（return skip_top 直通）→
     [vars] → $ret 物化（return 且捕获非空或值引用 unwind 区间
     绑定）→ [$tmp 析构] → unwind（return 到函数边界、break/
     continue 到循环边界）→ 退出点克隆入块；
   - 循环降维（零 flag）：cond/update（for 另含 init）含临时根的
     循环降为 for(;;) + 段内 gate；
   - 语句槽驱动（EXPR/IF/SWITCH/ASSERT/FOREACH）：armed 克隆，
     捕获非空时 vars 提升/析构包裹语句；
   - 块尾（模块级外）末段可达则逆序展开 base 以上登记项；
   - 截断两栈回水位并释放条目。
   成功返回 1；分配失败返回 0。top_level：模块级 var 不登记
   dispose、不武装 lift、无块尾 unwind（模块级 disposable var 由
   检查期拒绝）。 */
static int hoist_process_stmt_children(raii_env_t *env,
                                       vec_t *src_children,
                                       node_t *out,
                                       int top_level) {
  size_t base = vec_get_size(env->stack);
  size_t binds_base = vec_get_size(env->binds);
  size_t count = vec_get_size(src_children);
  int ends_in_exit = 0;
  int saved_lift_active = env->lift_active;
  int result = 1;
  int hoist = env->phase == RAII_PHASE_HOIST;
  env->lift_active = 0;
  /* $tmp$init$ 延迟登记队列（T2.3-c 行为保持，本块局部）：旧单趟中
     退化 tmp 的 unwind ref 在消费语句处理点登记（宿主 var 自身 ref
     之后）；拆趟后 tmp var 语句文本序先于消费语句，按文本序登记会
     反转析构序。队列只在 HOIST 趟入队（见 STMT_VAR 分支），块尾/
     退出点/后续 var 分区保证全量归栈。 */
  vec_t *pending = create_vec(env->channel);
  if (!pending) {
    return 0;
  }
  for (size_t idx = 0; idx < count; idx++) {
    node_t *child = (node_t *)vec_get(src_children, idx);
    if (!child) {
      node_add_child(out, NULL); /* NULL 槽保留下标（同 desugar 协议） */
      continue;
    }
    if (hoist && hoist_is_defer_exit_call(child)) {
      continue; /* 摘除：展开点统一重发 */
    }
    /* 三表重发现（T2.3-c，HOIST-only）：每语句位下钻预扫（深层块由
       递归通道各自预扫，跳过点在 raii_life_rediscover 内）。 */
    if (hoist) {
      raii_life_rediscover(env, child);
    }
    node_kind_t kind = node_get_kind(child);
    if (kind == CLUX_NODE_STMT_VAR) {
      node_t *name = stmt_var_node_get_name(child);
      int is_defer = raii_leaf_prefix(name, "$defer$");
      int is_tmp_init = hoist && !is_defer && !top_level &&
                        raii_leaf_prefix(name, "$tmp$init$");
      raii_ref_t *ref = NULL;
      if (hoist && is_defer) {
        /* defer 条目（HOIST-only）：closure 产物原位 var $defer$N: $closure$M。
           LIFECYCLE 趟 defer 语句下落到局部分支仅维护 binds。 */
        ref = allocator_alloc(env->channel, sizeof(raii_ref_t));
        if (ref) {
          ref->is_defer = 1;
          ref->type = NULL;
          ref->loc = node_get_location(child);
          ref->callee = NULL;
          ref->name = raii_leaf_text(env, name);
        }
        if (!ref || !ref->name) {
          if (ref) {
            allocator_free(env->channel, (void **)&ref);
          }
          result = 0;
          goto done;
        }
      } else if (!top_level) {
        /* disposable 局部 var：TYPE 槽树上求值（克隆链后类型锚点已
           失效，只能走 TYPE 槽 → engine scope）。 */
        char *text = raii_leaf_text(env, name);
        clux_type_t *type = raii_type_eval(env, stmt_var_node_get_type(child));
        int ok = text ? raii_bind_push(env, text, type) : 1;
        if (ok && hoist && text && type && raii_type_needs_dispose(env, type) &&
            !hoist_ret_exempt_hit(env, text)) {
          ref = allocator_alloc(env->channel, sizeof(raii_ref_t));
          if (ref) {
            ref->is_defer = 0;
            ref->type = type;
            ref->loc = node_get_location(child);
            ref->name = allocator_alloc(env->channel, strlen(text) + 1);
            if (ref->name) {
              memcpy(ref->name, text, strlen(text) + 1);
            }
            ref->callee =
                ref->name ? raii_dispose_register(env, type, ref->loc) : NULL;
            if (!ref->name || !ref->callee) {
              allocator_free(env->channel, (void **)&ref->name);
              allocator_free(env->channel, (void **)&ref);
              ref = NULL;
            }
          }
          if (!ref) {
            ok = 0;
          }
        }
        if (text) {
          allocator_free(env->channel, (void **)&text);
        }
        if (!ok) {
          result = 0;
          goto done;
        }
      } else {
        /* 模块级 var：binds 登记（#dispose 模块级边缘），不登记
           dispose、不 unwind。 */
        char *text = raii_leaf_text(env, name);
        clux_type_t *type = raii_type_eval(env, stmt_var_node_get_type(child));
        int ok = text ? raii_bind_push(env, text, type) : 1;
        if (text) {
          allocator_free(env->channel, (void **)&text);
        }
        if (!ok) {
          result = 0;
          goto done;
        }
      }
      /* pending 消费者分区（非 tmp-init 的 var 且队列非空）：defer 非
         宿主恒先行 flush；普通 var 按值子树引用分区——未引用条目先行
         入栈，引用条目（本 var 为退化宿主）滞留待自身 ref 归栈后补
         齐（镜像旧单趟宿主 ref 先、退化 tmp ref 后的登记序）。 */
      if (!is_tmp_init && vec_get_size(pending) > 0) {
        if (is_defer) {
          if (!hoist_pending_flush(env, pending)) {
            result = 0;
            goto done;
          }
        } else if (!hoist_pending_partition(
                       env, pending, stmt_var_node_get_value(child))) {
          result = 0;
          goto done;
        }
      }
      if (ref) {
        if (is_tmp_init) {
          /* 延迟归队：消费语句处理点再入栈（见上方分区）。 */
          if (!vec_push(pending, ref)) {
            allocator_free(env->channel, (void **)&ref->name);
            allocator_free(env->channel, (void **)&ref);
            result = 0;
            goto done;
          }
        } else {
          if (!vec_push(env->stack, ref)) {
            allocator_free(env->channel, (void **)&ref->name);
            allocator_free(env->channel, (void **)&ref);
            result = 0;
            goto done;
          }
          if (vec_get_size(pending) > 0 && !hoist_pending_flush(env, pending)) {
            result = 0;
            goto done;
          }
        }
      }
      /* 生命周期退化（非 defer 非模块级，§3.15.5 var 定义槽）：到
         位构造/复制构造两路径改写（VALUE → undefined + 钩子调用）；
         lifted 临时（构造字段内嵌套临时根）提升 var 前、析构追加
         钩子调用后（临时值已被钩子实参消费）。 */
      lifecycle_plan_t lc;
      if (!hoist && !top_level && !is_defer) {
        lifecycle_plan(env, child, &lc);
      } else {
        lc.kind = LIFECYCLE_NONE;
      }
      if (lc.kind != LIFECYCLE_NONE) {
        size_t lift_base = vec_get_size(env->lift_temps);
        int saved_active = env->lift_active;
        int saved_skip = env->lift_skip_top;
        env->lift_active = 1;
        env->lift_skip_top = 1; /* VALUE 顶层直通：构造根不捕获 */
        node_t *clone = raii_clone(env, child);
        env->lift_active = saved_active;
        env->lift_skip_top = saved_skip;
        if (!clone) {
          result = 0; /* ref 已归栈，驱动器收尾统一兜底 */
          goto done;
        }
        /* #444 批次2：class 构造临时须经 __init__ 到位物化（不走 VALUE
           形态绕过钩子）。T2.3-c 后 hoist_emit_vars 统一转发 _lc，
           ANON_FIELDS 三元合并。 */
        if (vec_get_size(env->lift_temps) > lift_base &&
            !hoist_emit_vars_lc(env, out, lift_base)) {
          result = 0;
          goto done;
        }
        vec_t *lc_posts = create_vec(env->channel);
        if (!lc_posts || !lifecycle_emit(env, out, clone, &lc, lc_posts)) {
          delete_vec(&lc_posts);
          result = 0;
          goto done;
        }
        if (lc.anon) {
          /* 整槽逐字段退化消费（#444 批次2）：收尾跳过空壳 nonamed$N
             合成。反查未命中（防御）不标记——仍退化但不跳合成。 */
          lc.anon->consumed = 1;
        }
        node_add_child(out, clone);
        for (size_t pidx = 0; pidx < vec_get_size(lc_posts); pidx++) {
          node_add_child(out, (node_t *)vec_get(lc_posts, pidx));
        }
        delete_vec(&lc_posts);
        if (vec_get_size(env->lift_temps) > lift_base) {
          if (!hoist_emit_disposes(env, out, lift_base)) {
            result = 0;
            goto done;
          }
          hoist_drain(env, lift_base);
        }
        continue;
      }
      /* 字段构造槽退化（§3.15.5）：整体退化未命中时，同型构造内可
         退化字段值 → $tmp$init$N 复制构造（var 语句前）+ 字段值替换
         为 $tmp 名字叶；$tmp 析构经 unwind 登记活到块尾。规划零命中
         （含分配失败）保守直通下落。 */
      lifecycle_fields_plan_t fplan;
      if (!hoist && lc.kind == LIFECYCLE_NONE && !top_level && !is_defer) {
        lifecycle_fields_plan(env, child, &fplan);
      } else {
        fplan.hits = NULL;
        fplan.count = 0;
      }
      if (fplan.count > 0) {
        size_t lift_base = vec_get_size(env->lift_temps);
        int saved_active = env->lift_active;
        int saved_skip = env->lift_skip_top;
        env->lift_active = 1;
        env->lift_skip_top = 1; /* VALUE 顶层直通：构造根不捕获 */
        node_t *clone = raii_clone(env, child);
        env->lift_active = saved_active;
        env->lift_skip_top = saved_skip;
        int ok = clone != NULL;
        /* 构造源消费预处理（#402 Case II）：须在 lift vars 移交前把
           提升条目 value 换成目标位 var。 */
        if (ok && !lifecycle_fields_consume(env, clone, &fplan, lift_base)) {
          ok = 0;
        }
        if (ok && vec_get_size(env->lift_temps) > lift_base &&
            !hoist_emit_vars(env, out, lift_base)) {
          ok = 0;
        }
        if (ok && !lifecycle_fields_emit(env, out, clone, &fplan)) {
          ok = 0;
        }
        if (ok) {
          node_add_child(out, clone);
        }
        if (ok && vec_get_size(env->lift_temps) > lift_base) {
          if (!hoist_emit_disposes(env, out, lift_base)) {
            ok = 0;
          }
          hoist_drain(env, lift_base);
        }
        lifecycle_fields_plan_free(env, &fplan);
        if (!ok) {
          result = 0; /* $tmp ref 已归栈，goto done 统一截断释放 */
          goto done;
        }
        continue;
      }
      lifecycle_fields_plan_free(env, &fplan);
      /* var 初值槽嵌套调用退化（#404，#403 协议扩展）：VALUE 根是
         CALL 时不套钩子——目标位由调用返回值直接填充（NRVO），只退化
         实参深处的命中源（form 1/2 名字源 + form 3/4 构造源 + 嵌套
         递归）。产物序：pre（$tmp 声明先于提升 var，Case II 消费在
         移交前）→ lift vars → post → var 语句本体 → lift disposes。 */
      if (!hoist && !top_level && !is_defer) {
        node_t *init_call = stmt_var_node_get_value(child);
        if (init_call && node_get_kind(init_call) == CLUX_NODE_EXPR_CALL) {
          lifecycle_args_plan_t aplan;
          lifecycle_args_plan_call(env, init_call, &aplan);
          if (aplan.count > 0) {
            size_t lift_base = vec_get_size(env->lift_temps);
            int saved_active = env->lift_active;
            int saved_skip = env->lift_skip_top;
            env->lift_active = 1;
            env->lift_skip_top = 1; /* VALUE 顶层调用根直通不提升 */
            node_t *clone = raii_clone(env, child);
            env->lift_active = saved_active;
            env->lift_skip_top = saved_skip;
            int ok = clone != NULL;
            node_t *call_clone = NULL;
            if (ok) {
              call_clone = stmt_var_node_get_value(clone);
              if (!call_clone ||
                  node_get_kind(call_clone) != CLUX_NODE_EXPR_CALL) {
                ok = 0; /* skip_top=1 保证根原位——防御失败 */
              }
            }
            if (ok && !lifecycle_args_emit_pre(
                          env, out, clone, call_clone, 0, &aplan, lift_base)) {
              ok = 0;
            }
            if (ok && vec_get_size(env->lift_temps) > lift_base &&
                !hoist_emit_vars(env, out, lift_base)) {
              ok = 0;
            }
            if (ok && !lifecycle_args_emit_post(
                          env, out, &aplan, call_clone, lift_base)) {
              ok = 0;
            }
            if (ok) {
              node_add_child(out, clone);
            }
            if (ok && vec_get_size(env->lift_temps) > lift_base) {
              if (!hoist_emit_disposes(env, out, lift_base)) {
                ok = 0;
              }
              hoist_drain(env, lift_base);
            }
            lifecycle_args_plan_free(env, &aplan);
            if (!ok) {
              result = 0; /* $tmp ref 已归栈，goto done 统一截断释放 */
              goto done;
            }
            continue;
          }
          lifecycle_args_plan_free(env, &aplan);
        }
      }
      /* 值槽武装克隆（非 defer 非模块级）：skip_top 直通顶层单一
         临时根（var 直接 bind 免二次拷贝）；嵌套临时 $tmp 提升
         到本语句前、析构追加到本语句后。 */
      if (hoist && !top_level && !is_defer) {
        size_t lift_base = vec_get_size(env->lift_temps);
        int saved_active = env->lift_active;
        int saved_skip = env->lift_skip_top;
        env->lift_active = 1;
        env->lift_skip_top = 1;
        node_t *clone = raii_clone(env, child);
        env->lift_active = saved_active;
        env->lift_skip_top = saved_skip;
        if (!clone) {
          result = 0; /* ref 已归栈，驱动器收尾 hoist_drain 兜底 */
          goto done;
        }
        if (vec_get_size(env->lift_temps) > lift_base) {
          if (!hoist_emit_vars(env, out, lift_base)) {
            result = 0;
            goto done;
          }
          node_add_child(out, clone);
          if (!hoist_emit_disposes(env, out, lift_base)) {
            result = 0;
            goto done;
          }
          hoist_drain(env, lift_base);
        } else {
          node_add_child(out, clone);
        }
        continue;
      }
      node_t *clone = raii_clone(env, child);
      if (!clone) {
        result = 0; /* ref 已归栈，驱动器收尾 hoist_stack_truncate 统一释放 */
        goto done;
      }
      node_add_child(out, clone);
      continue;
    }
    /* 实参传递退化（§3.15.5）：STMT_EXPR(EXPR_CALL) 命中可退化实参
       → 武装克隆（表达式语句无顶层直通），语句前插 $tmp$init$N var +
       __init_copy__ 调用、克隆实参替换为 $tmp 名字叶；$tmp 析构经
       unwind 登记活到块尾。规划零命中（含分配失败）保守直通下落。 */
    if (!hoist && !top_level && kind == CLUX_NODE_STMT_EXPR) {
      lifecycle_args_plan_t plan;
      lifecycle_args_plan(env, child, &plan);
      if (plan.count > 0) {
        size_t lift_base = vec_get_size(env->lift_temps);
        int saved_active = env->lift_active;
        int saved_skip = env->lift_skip_top;
        env->lift_active = 1;
        env->lift_skip_top = 0;
        node_t *clone = raii_clone(env, child);
        env->lift_active = saved_active;
        env->lift_skip_top = saved_skip;
        int ok = clone != NULL;
        /* 双段发射（#402）：pre 段完成名字源退化（form 1/2）与调用根
           被提升时（Case I）的构造源完整退化（$tmp 须先于提升 var 声
           明，替换在移交前完成）；构造源后段（post）的提升目标位 var /
           元素引用的提升叶须在 lift vars 之后、调用语句之前发射。 */
        node_t *call_clone = NULL;
        int from_lift = 0;
        if (ok) {
          call_clone = lifecycle_args_locate_stmt_expr(
              env, clone, lift_base, &from_lift);
          if (!call_clone) {
            ok = 0;
          }
        }
        if (ok &&
            !lifecycle_args_emit_pre(
                env, out, clone, call_clone, from_lift, &plan, lift_base)) {
          ok = 0;
        }
        if (ok && vec_get_size(env->lift_temps) > lift_base &&
            !hoist_emit_vars(env, out, lift_base)) {
          ok = 0;
        }
        /* 构造源后段发射（#402/#403）：Case II 提升消费的 init 调用与
           原位构造退化引用 lift vars 声明的叶，须在调用语句之前；嵌套
           命中按路径在本语句 lift 段内重定位。 */
        if (ok &&
            !lifecycle_args_emit_post(env, out, &plan, call_clone, lift_base)) {
          ok = 0;
        }
        if (ok) {
          node_add_child(out, clone);
        }
        if (ok && vec_get_size(env->lift_temps) > lift_base) {
          if (!hoist_emit_disposes(env, out, lift_base)) {
            ok = 0;
          }
          hoist_drain(env, lift_base);
        }
        lifecycle_args_plan_free(env, &plan);
        if (!ok) {
          result = 0; /* $tmp ref 已归栈，goto done 统一截断释放 */
          goto done;
        }
        continue;
      }
      lifecycle_args_plan_free(env, &plan);
    }
    /* 赋值槽改写（#438 裁决②）：实参退化未接手的 STMT_EXPR 顶层
       纯 '='（命中即改写，不命中保守直通下落）。 */
    if (!hoist && !top_level && kind == CLUX_NODE_STMT_EXPR) {
      int rewritten = lifecycle_assign_rewrite(env, out, child);
      if (rewritten < 0) {
        result = 0;
        goto done;
      }
      if (rewritten > 0) {
        continue;
      }
    }
    if (hoist_is_exit_point(child)) {
      /* pending 先行归栈：退出点 unwind 展开须涵盖 $tmp$init$（旧单趟
       在消费语句处理点登记后随 unwind 析构）。 */
      if (vec_get_size(pending) > 0 && !hoist_pending_flush(env, pending)) {
        result = 0;
        goto done;
      }
      ends_in_exit = 1;
      int is_return = node_get_kind(child) == CLUX_NODE_STMT_RETURN;
      size_t bottom = is_return ? env->func_mark : env->loop_mark;
      size_t lift_base = vec_get_size(env->lift_temps);
      /* return 值槽嵌套调用退化规划（#404，#403 协议扩展；LIFECYCLE-only）：
         克隆前在原始返回值调用根上扫描——调用结果直接经 return 流出（不
         套钩子），仅退化实参深处命中源。HOIST 趟退化产物已就位：$tmp 引
         用经捕获扫描触发物化（own 所有权随 return 流出的 $tmp 名字叶由
         ret_exempt 豁免 unwind 登记）。 */
      lifecycle_args_plan_t aplan;
      int has_aplan = 0;
      if (!hoist && is_return) {
        node_t *ret_call = stmt_return_node_get_value(child);
        if (ret_call && node_get_kind(ret_call) == CLUX_NODE_EXPR_CALL) {
          lifecycle_args_plan_call(env, ret_call, &aplan);
          has_aplan = aplan.count > 0;
        }
      }
      if (!has_aplan) {
        aplan.hits = NULL;
        aplan.count = 0;
      }
      node_t *exit_clone = NULL;
      if (hoist) {
        int saved_active = env->lift_active;
        int saved_skip = env->lift_skip_top;
        env->lift_active = 1;
        env->lift_skip_top = is_return ? 1 : 0;
        exit_clone = raii_clone(env, child);
        env->lift_active = saved_active;
        env->lift_skip_top = saved_skip;
      } else {
        exit_clone = raii_clone(env, child); /* LIFECYCLE 裸克隆 */
      }
      if (!exit_clone) {
        lifecycle_args_plan_free(env, &aplan);
        result = 0;
        goto done;
      }
      /* #404 pre 段：$tmp 声明先于提升 var；Case II 消费在移交前。
         skip_top=1 保证调用根在 return 克隆体 VALUE 槽原位。 */
      node_t *ret_call_clone = NULL;
      if (has_aplan) {
        ret_call_clone = stmt_return_node_get_value(exit_clone);
        if (!ret_call_clone ||
            node_get_kind(ret_call_clone) != CLUX_NODE_EXPR_CALL) {
          lifecycle_args_plan_free(env, &aplan);
          result = 0; /* skip_top=1 保证根原位——防御失败 */
          goto done;
        }
        if (!lifecycle_args_emit_pre(
                env, out, exit_clone, ret_call_clone, 0, &aplan, lift_base)) {
          lifecycle_args_plan_free(env, &aplan);
          result = 0; /* $tmp ref 已归栈，goto done 统一截断释放 */
          goto done;
        }
      }
      int lifted = vec_get_size(env->lift_temps) > lift_base;
      if (lifted && !hoist_emit_vars(env, out, lift_base)) {
        lifecycle_args_plan_free(env, &aplan);
        result = 0;
        goto done;
      }
      /* #404 post 段：Case II 提升消费的 init 调用与原位构造退化
         （先于 $ret 物化对调用值的求值）。 */
      if (has_aplan && !lifecycle_args_emit_post(
                           env, out, &aplan, ret_call_clone, lift_base)) {
        lifecycle_args_plan_free(env, &aplan);
        result = 0;
        goto done;
      }
      /* return 槽退化（§3.15.5：返回值 = 调用方隐藏目标位）：退化
         优先于 $ret 物化——钩子调用在 unwind 前完成拷贝（即物化），
         $tmp 所有权随 return 流出不登记 unwind。 */
      lifecycle_ret_plan_t rplan;
      if (!hoist && is_return) {
        lifecycle_ret_plan(env, child, &rplan);
      } else {
        rplan.type = NULL;
        rplan.hook = NULL;
        rplan.form = 0;
        rplan.param_type = NULL;
      }
      if (rplan.hook) {
        if (!lifecycle_ret_emit(env, out, exit_clone, &rplan)) {
          result = 0;
          goto done;
        }
      }
      /* $ret 物化（HOIST-only）：捕获非空（lifted），或 return 值子树
         引用本次 unwind 将展开的区间内待析构绑定（纯 identifier 引用如
         return g;，及 LIFECYCLE 退化产物 return 值实参引用 $tmp）——
         析构前插先于表达式求值，须先物化拷贝再析构再 return。保守文本
         扫描：内层同名遮蔽的误判只导致多余物化（copy 语义等价）。物化
         失败（类型不可得）跳过 $tmp 析构——泄漏保守正确（pre-P3 行为）。
         LIFECYCLE 趟无 unwind 展开，不物化（退化产物 return $name 叶由
         驱动器 ret_exempt 通道在 HOIST 趟豁免）。 */
      int materialized = 0;
      if (hoist && is_return &&
          (lifted || hoist_unwind_return_captures(env, child))) {
        materialized = hoist_materialize_return(env, out, child, exit_clone);
      }
      if (lifted && materialized && !hoist_emit_disposes(env, out, lift_base)) {
        lifecycle_args_plan_free(env, &aplan);
        result = 0;
        goto done;
      }
      if (hoist && !hoist_emit_unwind(env, out, bottom)) {
        lifecycle_args_plan_free(env, &aplan);
        result = 0;
        goto done;
      }
      node_add_child(out, exit_clone);
      if (lifted) {
        hoist_drain(env, lift_base);
      }
      lifecycle_args_plan_free(env, &aplan);
      continue;
    }
    /* 循环降维（零 flag 方案）：cond/update（for 另含 init）含临时根
       的循环统一降为 for(;;) + 段内 gate 块，降维体自持武装（gate 内
       临时每轮声明每轮析构）。 */
    if (hoist && !top_level && hoist_loop_applies(env, child)) {
      if (!hoist_lower_loop(env, child, out)) {
        result = 0;
        goto done;
      }
      continue;
    }
    /* $tmp$init$ 物化对消费语句（HOIST-only）：LIFECYCLE 退化产物
       保守直通（裸克隆不捕获）——实参析构由退化编排兜底（裸构造实
       参经 callee 形参、$tmp$init$ 经 pending 归栈），捕获发射会在
       物化对之间插语句打断 verify scan_lifecycle 邻接。 */
    if (hoist && !top_level && hoist_is_tmp_init_consumer(child)) {
      node_t *clone = raii_clone(env, child);
      if (!clone) {
        result = 0;
        goto done;
      }
      node_add_child(out, clone);
      continue;
    }
    /* 语句槽驱动：armed 克隆——捕获的临时 var 提升到语句前、
       $dispose 逆序追加语句后。foreach 槽 skip_top 置位（iterable
       由 desugar 脱糖直连 $iter）；var/return 槽已由上方专属分支接管。 */
    if (hoist && !top_level && hoist_slot_applies(child)) {
      size_t lift_base = vec_get_size(env->lift_temps);
      int saved_active = env->lift_active;
      int saved_skip = env->lift_skip_top;
      env->lift_active = 1;
      env->lift_skip_top =
          node_get_kind(child) == CLUX_NODE_STMT_FOREACH ? 1 : 0;
      node_t *slot_clone = raii_clone(env, child);
      env->lift_active = saved_active;
      env->lift_skip_top = saved_skip;
      if (!slot_clone) {
        result = 0;
        goto done;
      }
      if (vec_get_size(env->lift_temps) > lift_base) {
        if (!hoist_emit_vars(env, out, lift_base)) {
          result = 0;
          goto done;
        }
        node_add_child(out, slot_clone);
        if (!hoist_emit_disposes(env, out, lift_base)) {
          result = 0;
          goto done;
        }
        hoist_drain(env, lift_base);
      } else {
        node_add_child(out, slot_clone);
      }
      continue;
    }
    node_t *clone = raii_clone(env, child);
    if (!clone) {
      result = 0;
      goto done;
    }
    node_add_child(out, clone);
  }
  if (hoist && !top_level && !ends_in_exit &&
      ((vec_get_size(pending) > 0 && !hoist_pending_flush(env, pending)) ||
       !hoist_emit_unwind(env, out, base))) {
    result = 0;
  }
done:
  hoist_pending_free(env, pending);
  delete_vec(&pending);
  hoist_stack_truncate(env, base);
  raii_binds_truncate(env, binds_base);
  env->lift_active = saved_lift_active;
  return result;
}

/* ---- 驱动器（表位 14，PASS_REBUILD：HOIST 武装克隆单趟） ---- */

/* T2.2 登记收尾扫描（US202612180001 delta-design §2.4 D4 anon/lifecycle
   行+风险表"归一期改写点漏登记"）：post-typecheck 各改写层（desugar/
   closure/lift/method/lifecycle/hoist 本身）发射的 $ 前缀合成 callee
   调用边不经 check_lookup_value（彼层 typecheck 已跑完）——本趟收尾
   对输出树做一次带函数上下文的全树扫描补登记（$dispose$/$copy$/
   $assign$/$defer$N/$callee/全局化 $f$N 全覆盖；typecheck 期已按树上
   $f$N 名叶登记的边幂等去重）。referrer=包含函数名叶文本（post-mount
   $f$N），模块级合成调用为 NULL（活根候选——模块级 var init 的 dispose
   引用即活根）。anon 趟合成物是 struct 类型（prune 不剪类型）零接线。
   登记失败静默（表通道 OOM panic，防御路径不失败管线）。 */
static void hoist_use_scan(raii_env_t *env, node_t *node, const char *fn) {
  if (!node || !env->ctx || !env->ctx->uses) {
    return;
  }
  node_kind_t kind = node_get_kind(node);
  const char *child_fn = fn;
  if (kind == CLUX_NODE_EXPR_CALL) {
    node_t *callee = node_get_child(node, CLUX_EXPR_CALL_CALLEE);
    if (callee && raii_leaf_prefix(callee, "$")) {
      char *text = raii_leaf_text(env, callee);
      if (text) {
        (void)use_mark_use(env->ctx->uses, fn, text);
        allocator_free(env->channel, (void **)&text);
      }
    } else if (callee && node_get_kind(callee) == CLUX_NODE_EXPR_BINARY) {
      /* T3.2 缺口修复：退化合成调用形态 base.$callee(...)/
         base.$assign$(...)——callee 非直叶而经 binary "." 成员访问
         （closure 退化后 $defer$N 调用即此形态，check 层 DFA 命中同名
         闭包 var 短路不登记）。消费实体按 base 名叶登记：$ 前缀限定
         合成面（用户名解析边归 check_lookup_value），base 与被调
         $defer$N 函数实体同名同键，var/func 一并保活。 */
      node_t *base = node_get_child(callee, CLUX_EXPR_BINARY_LEFT);
      if (base && raii_leaf_prefix(base, "$")) {
        char *text = raii_leaf_text(env, base);
        if (text) {
          (void)use_mark_use(env->ctx->uses, fn, text);
          allocator_free(env->channel, (void **)&text);
        }
      }
    }
  } else if (kind == CLUX_NODE_STMT_FUNC) {
    node_t *decl = stmt_func_node_get_func_decl(node);
    node_t *name = decl ? func_decl_node_get_name(decl) : NULL;
    if (name) {
      child_fn = raii_leaf_text(env, name); /* NULL 失败保守降级外层 */
    }
  }
  vec_t *children = node_get_children(node);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    hoist_use_scan(env, (node_t *)vec_get(children, idx), child_fn);
  }
  if (child_fn != fn && child_fn) {
    allocator_free(env->channel, (void **)&child_fn);
  }
}

/* hoist 趟（T2.3-c）：输入为 lifecycle 趟产物（#dispose 已脱糖为
   $dispose$ 调用、lc/assign 退化已发射）。驱动器先做 R2 ret_exempt
   全树预扫（return 值恰为 $ 名字叶——lifecycle 退化产物，own 所有权
   随 return 流出，var 通道跳过其 unwind ref 登记），再 raii_clone 全树
   武装克隆（块通道 phase=HOIST 侧：defer 摘除/ref 登记/binds/lift
   武装/循环降维/exit 展开/块尾 unwind + 逐语句位三表重发现）。收尾
   三表合成（disposes 登记序 + copies/assigns 两趟）追加 PROGRAM 末尾
   （anon 空壳合成归表位 12，本趟不再合成）。 */
node_t *pass_hoist(pipe_ctx_t *ctx, node_t *tree_in) {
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
  env.phase = RAII_PHASE_HOIST;
  env.lift_counter = 0;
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
  env.ret_exempt = create_vec(env.channel);
  if (!env.hooks || !env.anons || !env.stack || !env.binds || !env.disposes ||
      !env.copies || !env.assigns || !env.known || !env.funcs ||
      !env.lift_temps || !env.ret_exempt) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return NULL;
  }
  node_t *out = NULL;
  if (raii_scan_hooks(&env, tree_in) != 0 ||
      raii_scan_known(&env, tree_in) != 0 ||
      raii_scan_funcs(&env, tree_in) != 0 || anon_scan(&env, tree_in) != 0 ||
      hoist_ret_exempt_scan(&env, tree_in) != 0) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    out = NULL;
  } else {
    out = raii_clone(&env, tree_in);
  }
  if (out) {
    /* 三表合成收尾：dispose 函数（登记序）追加输出 PROGRAM 末尾。 */
    for (size_t idx = 0; idx < vec_get_size(env.disposes); idx++) {
      raii_dispose_entry_t *entry =
          (raii_dispose_entry_t *)vec_get(env.disposes, idx);
      node_t *synth = raii_synth_dispose(&env, entry);
      if (!synth) {
        out = NULL;
        break;
      }
      program_node_add_stmt(out, synth);
    }
  }
  if (out) {
    /* copy/assign 合成循环（登记序，dispose 之后）。 */
    for (size_t pass = 0; pass < 2; pass++) {
      vec_t *table = pass == 0 ? env.copies : env.assigns;
      raii_life_mode_t mode = pass == 0 ? RAII_LIFE_COPY : RAII_LIFE_ASSIGN;
      for (size_t idx = 0; idx < vec_get_size(table); idx++) {
        raii_dispose_entry_t *entry =
            (raii_dispose_entry_t *)vec_get(table, idx);
        node_t *synth = raii_synth_copy_assign(&env, entry, mode);
        if (!synth) {
          out = NULL;
          break;
        }
        program_node_add_stmt(out, synth);
      }
      if (!out) {
        break;
      }
    }
  }
  if (out) {
    /* T2.2 登记收尾（hoist_use_scan 注释）：输出树全量补登记
       post-typecheck 改写层的 $ 前缀合成 callee 调用边。 */
    hoist_use_scan(&env, out, NULL);
  }
  /* scratch 清理（结构体/文本均归 channel；mount_arena 文本不释放——
     树上 loc 引用随 sema 销毁批量释放）。 */
  hoist_stack_truncate(&env, 0);
  raii_binds_truncate(&env, 0);
  hoist_drain(&env, 0);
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
  while (vec_get_size(env.ret_exempt) > 0) {
    char *text =
        (char *)vec_erase(env.ret_exempt, vec_get_size(env.ret_exempt) - 1);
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
  delete_vec(&env.ret_exempt);
  if (!out) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return NULL;
  }
  return out;
}

#include "sema/pass_ctx.h"
#include "sema/sema.h"
#include "sema/sema_internal.h"
#include "core/location.h"
#include "core/vec.h"
#include "engine/context.h"
#include "engine/diag.h"
#include "engine/type.h"
#include "parser/node.h"
#include "parser/node_assign.h"
#include "parser/node_builtin.h"
#include "parser/node_binary.h"
#include "parser/node_call.h"
#include "parser/node_func_decl.h"
#include "parser/node_func_param.h"
#include "parser/node_stmt_block.h"
#include "parser/node_stmt_defer.h"
#include "parser/node_stmt_expr.h"
#include "parser/node_stmt_for.h"
#include "parser/node_stmt_foreach.h"
#include "parser/node_stmt_func.h"
#include "parser/node_stmt_return.h"
#include "parser/node_stmt_var.h"
#include "parser/node_subscript.h"
#include <string.h>

/* desugar 控制流脱糖（delta-design 2.3 / delta-spec 6.7，T6 实装）：
   - defer → 普通局部函数 func |captures| $defer$N(): void { body }
     原位声明（loc 继承 defer 语句 + synthetic 标记），登记进 scope
     defer 栈；退出点（return/break/continue）与块尾按 LIFO 展开
     `$defer$N();` 调用——单 vec 栈 + 双水位（函数边界/循环边界）+
     块级 base 水位，等价于设计的"一帧 scope 一栈两层循环"展开；
   - foreach → 索引 for：iterable 提升隐藏 var $iter（求值一次，类型
     从 typecheck 类型锚点渲染）+ var $i: i32 = 0i32 + for 循环，
     var/裸名两形态（var 每轮重定义迭代变量、裸名每轮赋值）。
   RAII dispose/lift 归 raii，本 pass 不做。产物树经 ctx->arena 门面
   分配；输入固化树归 语义期 arena（free no-op，不逐节点销毁）。 */

/* defer 登记条目：name 借用 pass arena 文本（pass_synth_name 产物），
   loc 借用输入树；结构体本体走主 channel（瞬态，块边界截断时释放）。 */
typedef struct desugar_defer_ref_s {
  const char *name;
  const location_t *loc;
} desugar_defer_ref_t;

typedef struct desugar_env_s {
  pipe_ctx_t *ctx;
  allocator_t *facade;  /* pass_arena_facade：产物树分配通道 */
  allocator_t *channel; /* 主 allocator：瞬态栈与登记条目 */
  vec_t *stack;         /* desugar_defer_ref_t*，登记序即执行逆序 */
  size_t func_mark;     /* 函数边界水位（return unwind 底） */
  size_t loop_mark;     /* 循环边界水位（break/continue unwind 底） */
} desugar_env_t;

/* 合成文本叶子：文本复制进本 pass arena（跨 pass 边界存活），loc 就近
   借用户源码区间（line/col 透传诊断）+ synthetic 标记（豁免 $ 保留
   检查，T4/T5 先例）。arena 分配失败返回 NULL。 */
static node_t *desugar_text_node(desugar_env_t *env,
                                 node_kind_t kind,
                                 const char *text,
                                 const location_t *ref) {
  size_t len = strlen(text);
  /* 文本投 sema mount_arena：树上 loc offset 是文本指针，pass arena
     在链交替中被销毁，挂载文本须跨 pass 存活至输出期（sema_ident_leaf
     同款通道协议；ctx->sema 缺席时兜底本 pass arena）。 */
  pass_arena_t *text_arena = (env->ctx->sema && env->ctx->sema->mount_arena)
                                 ? env->ctx->sema->mount_arena
                                 : env->ctx->arena;
  char *owned = (char *)pass_arena_alloc(text_arena, len + 1);
  if (!owned) {
    return NULL;
  }
  memcpy(owned, text, len + 1);
  node_t *node = create_node(env->facade, kind);
  if (!node) {
    return NULL;
  }
  location_t loc = *ref;
  loc.begin.offset = owned;
  loc.end.offset = owned + len;
  location_mark_synthetic(&loc);
  node_set_location(node, &loc);
  return node;
}

static node_t *
desugar_ident(desugar_env_t *env, const char *name, const location_t *ref) {
  return desugar_text_node(env, CLUX_NODE_LITERAL_IDENTIFIER, name, ref);
}

static node_t *
desugar_symbol(desugar_env_t *env, const char *text, const location_t *ref) {
  return desugar_text_node(env, CLUX_NODE_SYMBOL, text, ref);
}

/* 合成 loc：拷贝用户 loc（line/col 透传）+ synthetic 标记。 */
static void desugar_synth_loc(node_t *node, const location_t *ref) {
  location_t loc = *ref;
  location_mark_synthetic(&loc);
  node_set_location(node, &loc);
}

/* 类型名可渲染判定（clone.c 同款语义）：func 类型签名无名字形态，
   返回 NULL 由调用方留空不强填。 */
static const char *desugar_type_render_name(clux_type_t *type) {
  if (!type || clux_type_get_kind(type) == CLUX_TYPE_FUNC) {
    return NULL;
  }
  const char *name = clux_type_get_name(type);
  return name && name[0] ? name : NULL;
}

static node_t *desugar_clone(desugar_env_t *env, node_t *src);
static int desugar_process_stmt_children(desugar_env_t *env,
                                         vec_t *src_children,
                                         node_t *out);

/* ---- defer 脱糖 ---- */

/* 退出点调用 `$defer$N();`——STMT_EXPR(EXPR_CALL(callee))。 */
static node_t *desugar_defer_call(desugar_env_t *env,
                                  const desugar_defer_ref_t *ref) {
  node_t *call = create_call_node(env->facade);
  if (!call) {
    return NULL;
  }
  desugar_synth_loc(call, ref->loc);
  node_t *callee = desugar_ident(env, ref->name, ref->loc);
  if (!callee) {
    return NULL;
  }
  call_node_set_callee(call, callee);
  node_t *wrap = create_stmt_expr_node(env->facade);
  if (!wrap) {
    return NULL;
  }
  desugar_synth_loc(wrap, ref->loc);
  stmt_expr_node_set_expr(wrap, call);
  return wrap;
}

/* unwind 展开：栈顶到 bottom 逆序插入调用语句；失败返回 0。 */
static int
desugar_emit_unwind(desugar_env_t *env, node_t *into, size_t bottom) {
  for (size_t idx = vec_get_size(env->stack); idx > bottom; idx--) {
    desugar_defer_ref_t *ref =
        (desugar_defer_ref_t *)vec_get(env->stack, idx - 1);
    node_t *call = desugar_defer_call(env, ref);
    if (!call) {
      return 0;
    }
    node_add_child(into, call);
  }
  return 1;
}

/* defer → func |captures| $defer$N(): void { body };——具名局部函数
   （闭包与函数同一概念，closure 统一退化；区别于旧闭包 var 形态）。
   成功返回 STMT_FUNC 并经 out_ref 回填登记条目；失败返回 NULL。 */
static node_t *desugar_synth_defer(desugar_env_t *env,
                                   node_t *src,
                                   desugar_defer_ref_t *out_ref) {
  const location_t *loc = node_get_location(src);
  char *name = pass_synth_name(env->ctx, "$defer");
  if (!name) {
    return NULL;
  }
  out_ref->name = name;
  out_ref->loc = loc;
  node_t *decl = create_func_decl_node(env->facade);
  if (!decl) {
    return NULL;
  }
  desugar_synth_loc(decl, loc);
  node_t *keyword = desugar_symbol(env, "func", loc);
  if (!keyword) {
    return NULL;
  }
  func_decl_node_set_keyword(decl, keyword);
  node_t *name_node = desugar_ident(env, name, loc);
  if (!name_node) {
    return NULL;
  }
  func_decl_node_set_name(decl, name_node);
  func_decl_node_set_generics(decl, NULL); /* 实例体非泛型 */
  node_t *captures =
      desugar_clone(env, stmt_defer_node_get_captures(src)); /* NULL 直通 */
  if (stmt_defer_node_get_captures(src) && !captures) {
    return NULL;
  }
  func_decl_node_set_captures(decl, captures);
  node_t *params = create_func_params_node(env->facade);
  if (!params) {
    return NULL;
  }
  func_decl_node_set_params(decl, params);
  node_t *ret = desugar_ident(env, "void", loc);
  if (!ret) {
    return NULL;
  }
  func_decl_node_set_return(decl, ret);
  /* 函数体边界水位：defer 体内 return/break/continue 不越出。 */
  size_t saved_func_mark = env->func_mark;
  size_t saved_loop_mark = env->loop_mark;
  env->func_mark = vec_get_size(env->stack);
  env->loop_mark = env->func_mark;
  node_t *body = desugar_clone(env, stmt_defer_node_get_body(src));
  env->func_mark = saved_func_mark;
  env->loop_mark = saved_loop_mark;
  if (stmt_defer_node_get_body(src) && !body) {
    return NULL;
  }
  func_decl_node_set_body(decl, body);
  /* D4 #4（US202612180001）：defer 合成体在 install 段 sweep 之后产树
    （表位 8 晚于段层），orig/keep 均须本点显式打标。 */
  if (sema_marker_attach_orig_name(env->facade, decl) != 0 ||
      sema_marker_mark_keep(env->facade, decl) != 0) {
    return NULL;
  }
  node_t *stmt = create_stmt_func_node(env->facade);
  if (!stmt) {
    return NULL;
  }
  desugar_synth_loc(stmt, loc);
  stmt_func_node_set_func_decl(stmt, decl);
  stmt_func_node_set_export(stmt, NULL);
  stmt_func_node_set_comptime(stmt, NULL);
  return stmt;
}

/* ---- foreach 脱糖 ---- */

static node_t *desugar_foreach_binary(desugar_env_t *env,
                                      const char *op,
                                      node_t *left,
                                      node_t *right,
                                      const location_t *ref) {
  node_t *binary = create_binary_node(env->facade);
  if (!binary) {
    return NULL;
  }
  desugar_synth_loc(binary, ref);
  node_t *sym = desugar_symbol(env, op, ref);
  if (!sym) {
    return NULL;
  }
  binary_node_set_left(binary, left);
  binary_node_set_symbol(binary, sym);
  binary_node_set_right(binary, right);
  return binary;
}

/* var $iter: T? = <iterable>; var $i: i32 = 0i32;
   for (; $i < #len($iter); $i = $i + 1) { 首句; <body> } }
   —— 外包 STMT_BLOCK（$iter/$i 作用域圈定），iterable 求值一次。 */
static node_t *desugar_desugar_foreach(desugar_env_t *env, node_t *src) {
  const location_t *loc = node_get_location(src);
  node_t *iter_src = stmt_foreach_node_get_iterable(src);
  /* var $iter: T? = <iterable>;（TYPE 从 iterable 锚点渲染，不可名
     则留空交后续推断——合成 var 无原树锚点，typecheck 字面量回填对
     符号引用值推不出来，故尽力显式化）。 */
  node_t *iter_var = create_stmt_var_node(env->facade);
  if (!iter_var) {
    return NULL;
  }
  desugar_synth_loc(iter_var, loc);
  node_t *var_kw = desugar_symbol(env, "var", loc);
  if (!var_kw) {
    return NULL;
  }
  stmt_var_node_set_keyword(iter_var, var_kw);
  node_t *iter_name = desugar_ident(env, "$iter", loc);
  if (!iter_name) {
    return NULL;
  }
  stmt_var_node_set_name(iter_var, iter_name);
  node_t *iter_type = NULL;
  if (env->ctx->sema) {
    const char *type_name =
        desugar_type_render_name(sema_get_node_type(env->ctx->sema, iter_src));
    if (type_name) {
      iter_type = desugar_ident(env, type_name, loc);
      if (!iter_type) {
        return NULL;
      }
    }
  }
  stmt_var_node_set_type(iter_var, iter_type);
  node_t *iter_value = desugar_clone(env, iter_src);
  if (iter_src && !iter_value) {
    return NULL;
  }
  stmt_var_node_set_value(iter_var, iter_value);
  stmt_var_node_set_export(iter_var, NULL);
  stmt_var_node_set_comptime(iter_var, NULL);
  node_t *len_iter = desugar_ident(env, "$iter", loc);
  if (!len_iter) {
    return NULL;
  }
  node_t *idx_iter = desugar_ident(env, "$iter", loc);
  if (!idx_iter) {
    return NULL;
  }
  /* var $i: i32 = 0i32;（旧 fixup 回填形态直接显式化） */
  node_t *idx_var = create_stmt_var_node(env->facade);
  if (!idx_var) {
    return NULL;
  }
  desugar_synth_loc(idx_var, loc);
  node_t *idx_kw = desugar_symbol(env, "var", loc);
  if (!idx_kw) {
    return NULL;
  }
  stmt_var_node_set_keyword(idx_var, idx_kw);
  node_t *idx_name = desugar_ident(env, "$i", loc);
  if (!idx_name) {
    return NULL;
  }
  stmt_var_node_set_name(idx_var, idx_name);
  node_t *idx_type = desugar_ident(env, "i32", loc);
  if (!idx_type) {
    return NULL;
  }
  stmt_var_node_set_type(idx_var, idx_type);
  node_t *idx_value =
      desugar_text_node(env, CLUX_NODE_LITERAL_NUMERIC, "0i32", loc);
  if (!idx_value) {
    return NULL;
  }
  stmt_var_node_set_value(idx_var, idx_value);
  stmt_var_node_set_export(idx_var, NULL);
  stmt_var_node_set_comptime(idx_var, NULL);
  /* for 条件：$i < #len($iter) */
  node_t *len = create_builtin_node(env->facade);
  if (!len) {
    return NULL;
  }
  desugar_synth_loc(len, loc);
  node_t *len_name = desugar_symbol(env, "len", loc);
  if (!len_name) {
    return NULL;
  }
  builtin_node_set_name(len, len_name);
  builtin_node_add_arg(len, len_iter);
  node_t *cond_left = desugar_ident(env, "$i", loc);
  if (!cond_left) {
    return NULL;
  }
  node_t *cond = desugar_foreach_binary(env, "<", cond_left, len, loc);
  if (!cond) {
    return NULL;
  }
  /* for 步进：$i = $i + 1 */
  node_t *step = create_assign_node(env->facade);
  if (!step) {
    return NULL;
  }
  desugar_synth_loc(step, loc);
  node_t *step_left = desugar_ident(env, "$i", loc);
  if (!step_left) {
    return NULL;
  }
  node_t *step_sym = desugar_symbol(env, "=", loc);
  if (!step_sym) {
    return NULL;
  }
  node_t *plus_left = desugar_ident(env, "$i", loc);
  if (!plus_left) {
    return NULL;
  }
  node_t *plus_right =
      desugar_text_node(env, CLUX_NODE_LITERAL_NUMERIC, "1", loc);
  if (!plus_right) {
    return NULL;
  }
  node_t *plus = desugar_foreach_binary(env, "+", plus_left, plus_right, loc);
  if (!plus) {
    return NULL;
  }
  assign_node_set_left(step, step_left);
  assign_node_set_symbol(step, step_sym);
  assign_node_set_value(step, plus);
  /* 循环体首句：var 形态 var name[:T]? = $iter[$i]；裸名形态
     name = $iter[$i]（每轮给既有绑定赋值，语句位包 STMT_EXPR）。 */
  node_t *body_block = create_stmt_block_node(env->facade);
  if (!body_block) {
    return NULL;
  }
  desugar_synth_loc(body_block, loc);
  node_t *index = create_subscript_node(env->facade);
  if (!index) {
    return NULL;
  }
  desugar_synth_loc(index, loc);
  node_t *index_arg = desugar_ident(env, "$i", loc);
  if (!index_arg) {
    return NULL;
  }
  subscript_node_set_base(index, idx_iter);
  subscript_node_add_arg(index, index_arg);
  node_t *name_src = stmt_foreach_node_get_name(src);
  const location_t *name_loc = name_src ? node_get_location(name_src) : loc;
  if (stmt_foreach_node_get_keyword(src)) {
    node_t *item_var = create_stmt_var_node(env->facade);
    if (!item_var) {
      return NULL;
    }
    desugar_synth_loc(item_var, name_loc);
    node_t *item_kw = desugar_symbol(env, "var", loc);
    if (!item_kw) {
      return NULL;
    }
    stmt_var_node_set_keyword(item_var, item_kw);
    node_t *item_name = desugar_clone(env, name_src);
    if (!item_name) {
      return NULL;
    }
    stmt_var_node_set_name(item_var, item_name);
    node_t *item_type = desugar_clone(env, stmt_foreach_node_get_type(src));
    if (stmt_foreach_node_get_type(src) && !item_type) {
      return NULL;
    }
    if (!item_type && env->ctx->sema) {
      const char *type_name = desugar_type_render_name(
          sema_get_node_type(env->ctx->sema, name_src));
      if (type_name) {
        item_type = desugar_ident(env, type_name, loc);
        if (!item_type) {
          return NULL;
        }
      }
    }
    stmt_var_node_set_type(item_var, item_type);
    stmt_var_node_set_value(item_var, index);
    stmt_var_node_set_export(item_var, NULL);
    stmt_var_node_set_comptime(item_var, NULL);
    node_add_child(body_block, item_var);
  } else {
    node_t *item_assign = create_assign_node(env->facade);
    if (!item_assign) {
      return NULL;
    }
    desugar_synth_loc(item_assign, name_loc);
    node_t *assign_left = desugar_clone(env, name_src);
    if (!assign_left) {
      return NULL;
    }
    node_t *assign_sym = desugar_symbol(env, "=", loc);
    if (!assign_sym) {
      return NULL;
    }
    assign_node_set_left(item_assign, assign_left);
    assign_node_set_symbol(item_assign, assign_sym);
    assign_node_set_value(item_assign, index);
    node_t *item_stmt = create_stmt_expr_node(env->facade);
    if (!item_stmt) {
      return NULL;
    }
    desugar_synth_loc(item_stmt, name_loc);
    stmt_expr_node_set_expr(item_stmt, item_assign);
    node_add_child(body_block, item_stmt);
  }
  /* 体克隆期循环体边界水位：体内 break/continue unwind 到体首，
     不穿外层。 */
  /* 体语句经块通道直接拼入 body_block（不再包一层块：desugar_clone 对
     STMT_BLOCK 会另建块整体挂入，多一层无意义嵌套）。 */
  size_t saved_loop_mark = env->loop_mark;
  env->loop_mark = vec_get_size(env->stack);
  node_t *body_src = stmt_foreach_node_get_body(src);
  int body_ok = 1;
  if (body_src) {
    body_ok = desugar_process_stmt_children(
        env, node_get_children(body_src), body_block);
  }
  env->loop_mark = saved_loop_mark;
  if (!body_ok) {
    return NULL;
  }
  /* for 槽序 INIT/CONDITION/UPDATE/BODY（$i 在块首声明，INIT 空）。 */
  node_t *loop = create_stmt_for_node(env->facade);
  if (!loop) {
    return NULL;
  }
  desugar_synth_loc(loop, loc);
  stmt_for_node_set_init(loop, NULL);
  stmt_for_node_set_condition(loop, cond);
  stmt_for_node_set_update(loop, step);
  stmt_for_node_set_body(loop, body_block);
  /* 外层块：{ var $iter; var $i; for (...) {...} } */
  node_t *block = create_stmt_block_node(env->facade);
  if (!block) {
    return NULL;
  }
  desugar_synth_loc(block, loc);
  node_add_child(block, iter_var);
  node_add_child(block, idx_var);
  node_add_child(block, loop);
  return block;
}

/* ---- 块通道：defer 登记 / foreach 脱糖 / 退出点展开 / 块尾展开 ---- */

static int desugar_is_exit_point(node_t *node) {
  node_kind_t kind = node_get_kind(node);
  return kind == CLUX_NODE_STMT_RETURN || kind == CLUX_NODE_STMT_BREAK ||
         kind == CLUX_NODE_STMT_CONTINUE;
}

/* 语句列表通道（STMT_BLOCK / PROGRAM 共用）：base = 入口栈水位；
   直接子级 DEFER → 合成 func 原位声明 + push；FOREACH → 脱糖块拼接；
   RETURN/BREAK/CONTINUE → 先 unwind（return 到函数边界、
   break/continue 到循环边界）再克隆语句并置 ends_in_exit；块尾若
   末段可达则逆序展开 base 以上登记项；截断栈回 base 并释放条目。
   成功返回 1；分配失败返回 0（半成品归 arena，调用方按失败处理）。 */
static int desugar_process_stmt_children(desugar_env_t *env,
                                         vec_t *src_children,
                                         node_t *out) {
  size_t base = vec_get_size(env->stack);
  size_t count = vec_get_size(src_children);
  int ends_in_exit = 0;
  for (size_t idx = 0; idx < count; idx++) {
    node_t *child = (node_t *)vec_get(src_children, idx);
    if (!child) {
      node_add_child(out, NULL); /* NULL 槽保留下标（同 clone.c 协议） */
      continue;
    }
    node_kind_t kind = node_get_kind(child);
    if (kind == CLUX_NODE_STMT_DEFER) {
      desugar_defer_ref_t *ref =
          (desugar_defer_ref_t *)allocator_alloc(env->channel, sizeof(*ref));
      if (!ref) {
        return 0;
      }
      node_t *synth = desugar_synth_defer(env, child, ref);
      if (!synth) {
        allocator_free(env->channel, (void **)&ref);
        return 0;
      }
      node_add_child(out, synth);
      vec_push(env->stack, ref);
      continue;
    }
    if (kind == CLUX_NODE_STMT_FOREACH) {
      node_t *desugared = desugar_desugar_foreach(env, child);
      if (!desugared) {
        return 0;
      }
      node_add_child(out, desugared);
      continue;
    }
    if (desugar_is_exit_point(child)) {
      ends_in_exit = 1;
      size_t bottom =
          kind == CLUX_NODE_STMT_RETURN ? env->func_mark : env->loop_mark;
      if (!desugar_emit_unwind(env, out, bottom)) {
        return 0;
      }
      node_t *exit_clone = desugar_clone(env, child);
      if (!exit_clone) {
        return 0;
      }
      node_add_child(out, exit_clone);
      continue;
    }
    node_t *clone = desugar_clone(env, child);
    if (!clone) {
      return 0;
    }
    node_add_child(out, clone);
  }
  /* 块尾正常退出：末语句已是退出点则不可达，不补调用。 */
  if (!ends_in_exit && !desugar_emit_unwind(env, out, base)) {
    return 0;
  }
  /* 截断回块级水位并释放条目（name 借用 arena、loc 借用输入树，
     条目本体归本通道）。深 return 借用的途中登记项由其所属块截断。 */
  while (vec_get_size(env->stack) > base) {
    desugar_defer_ref_t *ref = (desugar_defer_ref_t *)vec_erase(
        env->stack, vec_get_size(env->stack) - 1);
    allocator_free(env->channel, (void **)&ref);
  }
  return 1;
}

/* ---- 通用克隆 + 变换分派 ---- */

/* 分派：PROGRAM/STMT_BLOCK 走块通道；循环节点设循环边界水位；
   函数定义节点设函数边界=循环边界（体内 return/break/continue 不越
   出）；switch 不是循环边界（沿用现行语义，体内 break unwind 到
   外层水位）。 */
static node_t *desugar_clone(desugar_env_t *env, node_t *src) {
  if (!src) {
    return NULL;
  }
  node_kind_t kind = node_get_kind(src);
  size_t saved_loop_mark = env->loop_mark;
  size_t saved_func_mark = env->func_mark;
  if (kind == CLUX_NODE_STMT_FOR || kind == CLUX_NODE_STMT_WHILE ||
      kind == CLUX_NODE_STMT_DO_WHILE) {
    env->loop_mark = vec_get_size(env->stack);
  } else if (kind == CLUX_NODE_EXPR_FUNC_DECL || kind == CLUX_NODE_STMT_FUNC) {
    env->func_mark = vec_get_size(env->stack);
    env->loop_mark = env->func_mark;
  }
  node_t *out = create_node(env->facade, kind);
  if (!out) {
    env->loop_mark = saved_loop_mark;
    env->func_mark = saved_func_mark;
    return NULL;
  }
  node_set_location(out, node_get_location(src));
  int ok = 1;
  if (kind == CLUX_NODE_PROGRAM || kind == CLUX_NODE_STMT_BLOCK) {
    ok = desugar_process_stmt_children(env, node_get_children(src), out);
  } else {
    vec_t *children = node_get_children(src);
    for (size_t idx = 0; ok && idx < vec_get_size(children); idx++) {
      node_t *child = (node_t *)vec_get(children, idx);
      if (!child) {
        node_add_child(out, NULL); /* NULL 槽保留下标（同 clone.c 协议） */
        continue;
      }
      node_t *clone = desugar_clone(env, child);
      if (!clone) {
        ok = 0;
        continue;
      }
      node_add_child(out, clone);
    }
  }
  env->loop_mark = saved_loop_mark;
  env->func_mark = saved_func_mark;
  return ok ? out : NULL;
}

node_t *pass_desugar(pipe_ctx_t *ctx, node_t *tree_in) {
  if (!ctx || !ctx->arena || !ctx->engine) {
    return NULL;
  }
  desugar_env_t env;
  env.ctx = ctx;
  env.facade = pass_arena_facade(ctx->arena);
  env.channel = clux_context_get_allocator(ctx->engine);
  env.func_mark = 0;
  env.loop_mark = 0;
  if (!env.facade || !env.channel) {
    return NULL;
  }
  env.stack = create_vec(env.channel);
  if (!env.stack) {
    return NULL;
  }
  node_t *out = desugar_clone(&env, tree_in);
  delete_vec(&env.stack);
  if (!out) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return NULL;
  }
  return out;
}

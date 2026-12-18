#include "sema/pass_ctx.h"
#include "sema/pipeline.h"
#include "sema/sema_internal.h"
#include "engine/diag.h"
#include "parser/node.h"

#include <string.h>

#include "parser/node_assign.h"
#include "parser/node_func_decl.h"
#include "parser/node_func_param.h"
#include "parser/node_stmt_expr.h"
#include "parser/node_stmt_func.h"
#include "parser/node_stmt_var.h"
#include "parser/node_symbol.h"

/* unused 检查层（US202612180001 delta-design §2.3 D3，表位 17，检查期
   收尾，PASS_IN_PLACE）：读引用登记表（ctx->uses，T1.1 基建 + T2.2 七层
   接线）——use_registry_finalize 算活根可达闭包（幂等，probe seam 内
   已 finalize 时零漂移）后单遍源码序遍历顶层：
   1. 死闭包按源码序报根 warning（实体名 + 引导动作，不阻断编译——纯
      WARNING 不计 has_error，退出码与产物不受影响；级联吸收与死环
      首根抑制由 registry 查询面承担，本层零重复报）；
   2. 可达函数未读形参 warning + 体内首插 `_ = <param>;` discard 语句
      （#368 丢弃绑定通道：left '_' 叶 + '=' symbol + 形参名叶，输出期
      po_is_discard_assign 转写 STMT_DISCARD——cbe 渲染 `(void)(e);`）；
   3. 手写/合成判别（delta-design D4）：fixpoint 按 id 命中且 key 不含
      '$' = 手写（mount 挂 $f$N、键为结构化路径键）+ 壳 loc 非
      synthetic；fixpoint miss（未挂载壳/泛型 check 早退原名/hoist 后
      新 $-名）、key 含 '$' 或壳 loc synthetic（classhook 四钩子/
      defer func/闭包退化物——钩子提升后 key 为结构化路径键不含 '$'，
      key 判别漏判，synthetic 壳是本源判据）= 合成——死根静默、形参
      不报不插；
   4. 死函数形参不报不插；泛型函数 check 期早退未登记形参，整体跳过
      形参面防全形参误判误插（已知保守缺口：未使用泛型函数静默不报）；
   5. 形参序保形：inserted 游标从 0 递增，多形参 discard 按形参序占位
      函数体首部。
   键协议（D2）：post-mount 顶层手写函数名叶文本 = $f$N（含 $）；var
   原名即键；形参键 = 函数 id + 形参名。叶文本无 NUL 终止，经
   location_get 复制到本 pass arena 门面（free no-op，随包批回收）。
   带错免检（delta-design §2.7 D7）：入口查 clux_context_diag_has_error
   ——上游任一层产出 ERROR 后本层 identity 直通（错误态下 warning 是
   二次噪声）。 */

/* T2.2 白盒查询 seam（pipeline.h 注记）：生产恒 NULL。 */
static unused_use_probe_t g_use_probe = NULL;
static void *g_use_probe_user = NULL;

void pass_unused_set_probe(unused_use_probe_t probe, void *user) {
  g_use_probe = probe;
  g_use_probe_user = user;
}

/* SYMBOL 叶（mnt_symbol_leaf 同款通道协议，本层本地版）：文本进 sema
   mount_arena（树上 loc 借用跨 pass 存活）+ synthetic loc，节点经
   channel。返回 NULL = 分配失败。 */
static node_t *u_symbol_leaf(pipe_ctx_t *ctx,
                             allocator_t *channel,
                             const char *text,
                             const location_t *ref) {
  if (!ctx || !channel || !text || !ref) {
    return NULL;
  }
  pass_arena_t *text_arena =
      (ctx->sema && ctx->sema->mount_arena) ? ctx->sema->mount_arena : ctx->arena;
  size_t len = strlen(text);
  char *owned = pass_arena_alloc(text_arena, len + 1);
  node_t *node = owned ? create_symbol_node(channel) : NULL;
  if (!owned || !node) {
    if (node) {
      delete_node(&node);
    }
    return NULL;
  }
  memcpy(owned, text, len + 1);
  location_t loc = *ref;
  loc.begin.offset = owned;
  loc.end.offset = owned + len;
  location_mark_synthetic(&loc);
  node_set_location(node, &loc);
  return node;
}

/* 函数展示名（输出期 $f$ 消解同构）：display 已定夺用 display，未定夺
   回退 key 尾段（最后一个 "." 之后——模块级键即原名）。 */
static const char *u_func_display(const sema_fixpoint_func_t *fn) {
  const char *display = fn->display;
  if (!display && fn->key) {
    const char *dot = strrchr(fn->key, '.');
    display = dot ? dot + 1 : fn->key;
  }
  return display;
}

/* 未读形参 discard 首插（delta-design §4.2）：
   STMT_EXPR(EXPR_ASSIGN('_' '=' <param>)) 经 vec_insert 插函数体首部
   inserted 位（inserted 由调用方递增保形参序）。返回 0 成功，-1 分配
   失败（部分构造节点逐个回收）。 */
static int u_insert_discard(pipe_ctx_t *ctx,
                            allocator_t *channel,
                            node_t *body,
                            size_t inserted,
                            const char *param,
                            const location_t *ref) {
  node_t *left = sema_ident_leaf(ctx, channel, "_", ref);
  node_t *symbol = left ? u_symbol_leaf(ctx, channel, "=", ref) : NULL;
  node_t *value = symbol ? sema_ident_leaf(ctx, channel, param, ref) : NULL;
  node_t *assign = value ? create_assign_node(channel) : NULL;
  node_t *wrap = assign ? create_stmt_expr_node(channel) : NULL;
  if (!wrap) {
    if (assign) {
      delete_node(&assign);
    }
    if (value) {
      delete_node(&value);
    }
    if (symbol) {
      delete_node(&symbol);
    }
    if (left) {
      delete_node(&left);
    }
    return -1;
  }
  assign_node_set_left(assign, left);
  assign_node_set_symbol(assign, symbol);
  assign_node_set_value(assign, value);
  node_set_location(assign, ref);
  stmt_expr_node_set_expr(wrap, assign);
  node_set_location(wrap, ref);
  vec_insert(node_get_children(body), inserted, wrap);
  node_set_parent(wrap, body);
  return 0;
}

/* 顶层 var 面：死根恰一条 warning + 引导 note（rule 3/4）。 */
static int u_visit_var(clux_context_t *engine,
                       use_registry_t *uses,
                       allocator_t *scratch,
                       node_t *stmt) {
  node_t *name = stmt_var_node_get_name(stmt);
  if (!name) {
    return 0;
  }
  char *id = location_get(node_get_location(name), scratch);
  if (!id) {
    return -1;
  }
  /* $ 合成名（mount 挂载 var $f$N/hoist 提升物）= 合成面静默——函数死
     根经 STMT_FUNC 面单点报，挂载 var 不重复报（D4 判别 var 侧）。 */
  if (strchr(id, '$') != NULL) {
    return 0;
  }
  if (use_query_dead_root(uses, id)) {
    const location_t *loc = node_get_location(stmt);
    clux_context_diag(engine, CLUX_DIAG_WARNING, loc, "variable '%s' is never used", id);
    clux_context_diag(engine,
                      CLUX_DIAG_NOTE,
                      loc,
                      "remove it, or reference it explicitly to keep it");
  }
  return 0;
}

/* 顶层函数面：死根报根（手写才可见）→ 可达后逐形参未读检查（discard
   首插 + 手写 warning）。返回 0 成功，-1 分配失败。 */
static int u_visit_func(clux_context_t *engine,
                        use_registry_t *uses,
                        allocator_t *scratch,
                        pipe_ctx_t *ctx,
                        node_t *stmt) {
  node_t *decl = stmt_func_node_get_func_decl(stmt);
  if (!decl) {
    return 0;
  }
  node_t *name = func_decl_node_get_name(decl);
  if (!name) {
    return 0;
  }
  char *id = location_get(node_get_location(name), scratch);
  if (!id) {
    return -1;
  }
  sema_fixpoint_func_t *fn =
      sema_fixpoint_find_func(&ctx->sema->fixpoint, id);
  int handwritten = fn && fn->key && strchr(fn->key, '$') == NULL;
  /* D4 补判：壳 loc synthetic = 编译器合成体（classhook 四钩子经
     synth_loc 合成、defer func/闭包退化物同理——钩子提升后 fixpoint
     key 为结构化路径键不含 '$'，key 判别漏判；classdown 纯克隆保
     loc，synthetic 位跨层稳定；sema_ident_leaf 恒 synthetic，名叶
     不可作判据）。合成面整体静默：不报不插（插 discard 改写合成体
     产物，破坏 conformance「已使用实体产物逐字节不变」断言）。 */
  if (location_is_synthetic(node_get_location(stmt))) {
    handwritten = 0;
  }
  /* 死根面：报根已由 registry 级联抑制（死下游/环内非首不在查询面），
     手写才可见；死函数形参不报不插（rule 4 三态）。 */
  if (use_query_dead_root(uses, id)) {
    if (handwritten) {
      const location_t *loc = node_get_location(stmt);
      clux_context_diag(engine,
                        CLUX_DIAG_WARNING,
                        loc,
                        "function '%s' is never used",
                        u_func_display(fn));
      clux_context_diag(engine,
                        CLUX_DIAG_NOTE,
                        loc,
                        "remove it, or reference it explicitly to keep it");
    }
    return 0;
  }
  /* 形参面只对可达函数生效；泛型函数 check 期早退未登记形参——跳过
     防全形参误判误插。 */
  if (!use_query_reachable(uses, id)) {
    return 0;
  }
  /* 豁免面形参面整体跳过（rule 6 警告双豁免的组成部分）：magic 钩子
     接收者 self/main 入口参数/pub API 形参是派发与协议面——未读是
     契约常态而非代码气味；且豁免实体属规则 7「已使用实体（含豁免面）
     产物逐字节不变」口径，插 discard 即改写豁免体产物违约。 */
  if (use_query_exempt(uses, id)) {
    return 0;
  }
  if (func_decl_node_get_generics(decl)) {
    return 0;
  }
  /* 形参面仅手写函数：合成体形参是 ABI 协议面（self/o/$env），未读
     是编译器契约常态而非代码气味——不报不插（D6 规则 6 收敛：合成
     静默；插 discard 改写合成体产物破坏逐字节不变断言）。 */
  if (!handwritten) {
    return 0;
  }
  node_t *params = func_decl_node_get_params(decl);
  node_t *body = func_decl_node_get_body(decl);
  if (!params || !body) {
    return 0;
  }
  size_t inserted = 0;
  size_t count = func_params_node_get_param_count(params);
  for (size_t idx = 0; idx < count; idx++) {
    node_t *param = func_params_node_get_param(params, idx);
    if (!param || node_get_kind(param) != CLUX_NODE_FUNC_PARAM) {
      continue; /* rest 形参等非 FUNC_PARAM 槽位过滤 */
    }
    node_t *pname = func_param_node_get_name(param);
    if (!pname) {
      continue; /* 函数类型裸形态无 NAME（防御路径） */
    }
    char *ptext = location_get(node_get_location(pname), scratch);
    if (!ptext) {
      return -1;
    }
    /* $ 合成形参（env ABI 首参 $env 等 mount 期插入物）静默跳过——
       不报不插（源码形参才有 warning/discard 面）。 */
    if (strchr(ptext, '$') != NULL) {
      continue;
    }
    if (use_query_param_read(uses, id, ptext)) {
      continue;
    }
    const location_t *ref = node_get_location(pname);
    if (u_insert_discard(ctx, scratch, body, inserted, ptext, ref) != 0) {
      return -1;
    }
    inserted++;
    if (handwritten) {
      clux_context_diag(engine,
                        CLUX_DIAG_WARNING,
                        ref,
                        "parameter '%s' of function '%s' is never read",
                        ptext,
                        u_func_display(fn));
      clux_context_diag(engine,
                        CLUX_DIAG_NOTE,
                        ref,
                        "discard inserted: `_ = %s;` at the top of the body",
                        ptext);
    }
  }
  return 0;
}

node_t *pass_unused(pipe_ctx_t *ctx, node_t *tree_in) {
  if (!ctx || !ctx->arena || !ctx->engine || !tree_in) {
    return NULL;
  }
  /* T2.2 白盒查询 seam：登记接线断言通道（pipeline.h 注记）——带错
     免检分支之前回调，使带错态登记面同样可观测。生产恒 NULL 零开销。 */
  if (g_use_probe) {
    g_use_probe(ctx->uses, g_use_probe_user);
  }
  /* 带错免检放行（检查期收尾：上游诊断残留不放大为二次噪声；输出门
     sema_has_error 拦截产物）。 */
  if (clux_context_diag_has_error(ctx->engine)) {
    return tree_in;
  }
  if (node_get_kind(tree_in) != CLUX_NODE_PROGRAM) {
    clux_context_diag(ctx->engine,
                      CLUX_DIAG_ERROR,
                      node_get_location(tree_in),
                      "unused requires a program node");
    return NULL;
  }
  use_registry_t *uses = ctx->uses;
  if (!uses || !ctx->sema) {
    /* 登记表缺席（单测直调/嵌入场景）——无面可查，identity 直通。 */
    return tree_in;
  }
  if (use_registry_finalize(uses) != 0) {
    clux_context_diag(ctx->engine,
                      CLUX_DIAG_ERROR,
                      NULL,
                      "internal error: use registry finalize failed");
    return NULL;
  }
  allocator_t *scratch = pass_arena_facade(ctx->arena);
  if (!scratch) {
    clux_context_diag(ctx->engine, CLUX_DIAG_ERROR, NULL, "unused pass out of memory");
    return NULL;
  }
  /* 单遍源码序遍历顶层：报根序 = 源码序（登记序代理，rule 5）。 */
  vec_t *children = node_get_children(tree_in);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    node_t *child = (node_t *)vec_get(children, idx);
    if (!child) {
      continue;
    }
    int rc = 0;
    if (node_get_kind(child) == CLUX_NODE_STMT_FUNC) {
      rc = u_visit_func(ctx->engine, uses, scratch, ctx, child);
    } else if (node_get_kind(child) == CLUX_NODE_STMT_VAR) {
      rc = u_visit_var(ctx->engine, uses, scratch, child);
    }
    if (rc != 0) {
      clux_context_diag(ctx->engine, CLUX_DIAG_ERROR, NULL, "unused pass out of memory");
      return NULL;
    }
  }
  return tree_in;
}

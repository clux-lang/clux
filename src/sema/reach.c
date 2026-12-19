/* reach 层——终态可达性分析（US202612180001 delta-design D5，表位 18，
   liveness 组，PASS_IN_PLACE）：classdown 之后、output 之前的终态树
   （类 C 形态：无 comptime/class/magic 派发/闭包退化物）上函数可达性
   分析——两遍扫树（Pass1 收实体：有体 FUNC_DECL，键=NAME 叶文本即
   $f$N id；Pass2 建边：owner<0 的名形叶引用直作种子、owner>=0 推
   引用边）→ roots = keep 标记 + 模块级种子 → worklist BFS 传播
   reachable → 不可达集合级联抑制（死子图入度 0 报根 + 纯环源码序取
   首）→ 报根发英文 WARNING（orig 名）+ NOTE（keep 引导）并登记
   sema->unused_funcs；报根同步落 UNUSED 槽标注（D5 第 5 步——节点
   承载随 pass_output 克隆，cbe 渲染 attribute 用）；不剪枝（树结构
   零变化，D6 裁决）。

   级联抑制两阶段：state（0 none/1 reported/2 suppressed）+ indeg（死
   子图入度，自环不计——死自递归仍算根）。Phase A：indeg==0 的死节点
   调 reach_report_closure（根标 reported + BFS 死内部边标 suppressed）；
   Phase B：剩余 state==none 的死节点单次正向遍历报根闭包。满足「A 仅
   被死 B 引用只报 B」「死互递归按源码序取根」。

   带错免检门（D8）：入口查 clux_context_diag_has_error——命中即
   identity 直通（错树引用链不完整，可达性不可判，免检避免噪音诊断，
   同时不产生 WARNING/NOTE）。has_error 只数 ERROR 级（WARNING 天然
   不触发本门，D7 阻断语义）。 */
#include "engine/context.h"
#include "parser/node.h"
#include "parser/node_func_decl.h"
#include "parser/node_stmt_var.h"
#include "sema/pipeline.h"
#include "sema/sema_internal.h"
#include <string.h>

/* 报根三态（级联抑制）。 */
#define REACH_STATE_NONE 0
#define REACH_STATE_REPORTED 1
#define REACH_STATE_SUPPRESSED 2

typedef struct {
  node_t *decl;  /* 有体 FUNC_DECL 本体（终态树借用）。 */
  char *name;    /* NAME 叶文本（env channel 持有）——键 = $f$N id。 */
  vec_t *edges;  /* int 装箱：引用者 → 被引用函数下标。 */
  int keep;      /* ANNOTATION_KEEP 槽 presence（D4 打标/用户标记）。 */
  int reachable; /* BFS 传播结果（种子含 keep + 模块级引用）。 */
} reach_func_t;

typedef struct {
  allocator_t *channel; /* env 侧分配通道（借用 engine allocator）。 */
  vec_t *funcs;         /* reach_func_t*，源码序。 */
} reach_env_t;

/* 名形叶：零孩子叶子且 kind ∈ {SYMBOL, LITERAL_IDENTIFIER}
   （raii_is_name_form 同构，reach 侧本地副本——该函数 static 于
   raii_service.c 不可借）。 */
static int reach_is_name_leaf(node_t *node) {
  if (!node) {
    return 0;
  }
  node_kind_t kind = node_get_kind(node);
  if (kind != CLUX_NODE_SYMBOL && kind != CLUX_NODE_LITERAL_IDENTIFIER) {
    return 0;
  }
  return vec_get_size(node_get_children(node)) == 0;
}

/* Pass1：全树收实体（有体 FUNC_DECL；NAME 缺失的匿名函数无名键，
   引用体系不可建亦不可报，跳过）。返回 0 成功 / -1 分配失败。 */
static int reach_collect(reach_env_t *env, node_t *node) {
  if (!node) {
    return 0;
  }
  if (node_get_kind(node) == CLUX_NODE_EXPR_FUNC_DECL &&
      func_decl_node_get_body(node)) {
    node_t *name_leaf = func_decl_node_get_name(node);
    if (name_leaf) {
      reach_func_t *f =
          (reach_func_t *)allocator_alloc(env->channel, sizeof(*f));
      if (!f) {
        return -1;
      }
      f->decl = node;
      f->name = location_get(node_get_location(name_leaf), env->channel);
      f->edges = create_vec(env->channel);
      if (!f->name || !f->edges) {
        allocator_free(env->channel, (void **)&f->name);
        delete_vec(&f->edges);
        allocator_free(env->channel, (void **)&f);
        return -1;
      }
      f->keep = func_decl_node_get_annotation_keep(node) ? 1 : 0;
      f->reachable = 0;
      vec_push(env->funcs, f);
    }
  }
  vec_t *children = node_get_children(node);
  for (size_t i = 0; i < vec_get_size(children); i++) {
    if (reach_collect(env, (node_t *)vec_get(children, i)) != 0) {
      return -1;
    }
  }
  return 0;
}

/* 名表查下标（首个精确匹配；$f$N id 唯一，源码名不进引用体系）。 */
static int reach_lookup(reach_env_t *env, const char *text) {
  for (size_t i = 0; i < vec_get_size(env->funcs); i++) {
    reach_func_t *f = (reach_func_t *)vec_get(env->funcs, i);
    if (strcmp(f->name, text) == 0) {
      return (int)i;
    }
  }
  return -1;
}

/* 有体 FUNC_DECL 的实体下标（collect 与 scan 同树指针稳定）。 */
static int reach_index_of(reach_env_t *env, node_t *decl) {
  for (size_t i = 0; i < vec_get_size(env->funcs); i++) {
    reach_func_t *f = (reach_func_t *)vec_get(env->funcs, i);
    if (f->decl == decl) {
      return (int)i;
    }
  }
  return -1;
}

/* Pass2：建边/种子。owner<0 = 函数体外（模块语句/test 块上下文）——
   名形叶命中名表时目标直接 reachable（模块级引用必经上下文）；否则
   推 owner→target 边。有体 FUNC_DECL 切 owner；无体前向声明壳整体
   跳过（壳 NAME 叶不建边不产种子）。
   suppress：闭包退化挂载 var 的自挂载名抑制（非 NULL 时同名名形叶
   不参与引用体系）。closure 层合成 `var $f$N: $closure$N =
   .$closure$N{$callee=$f$N}`——var 名与 $callee 值共用同一 id 叶
   （closure 名叶复用协议），是容器自挂载而非用户引用；不做抑制时
   二者在模块级命中名表把 $f$N 无条件保活，warning 面归零。仅当 var
   名命中函数表才启用（用户变量名为 $ 系合成名域外，不受影响）。
   返回 0 成功 / -1 分配失败。 */
static int reach_scan_impl(reach_env_t *env,
                           node_t *node,
                           int owner,
                           const char *suppress) {
  if (!node) {
    return 0;
  }
  if (node_get_kind(node) == CLUX_NODE_EXPR_FUNC_DECL) {
    if (!func_decl_node_get_body(node)) {
      return 0; /* 无体前向声明壳：整体跳过。 */
    }
    owner = reach_index_of(env, node); /* 找不到（防御）维持 -1 语义。 */
    vec_t *children = node_get_children(node);
    for (size_t i = 0; i < vec_get_size(children); i++) {
      /* 跳过 NAME（防自环/假种子）、ANNOTATION_KEEP、ORIG_NAME、UNUSED
       四槽：前者为名形叶会命中自身，后三者为标记承载不参与引用体系
       （UNUSED 轮重入防御——上一轮落的标记不建边不产种子）。 */
      if (i == (size_t)CLUX_EXPR_FUNC_DECL_NAME ||
          i == (size_t)CLUX_EXPR_FUNC_DECL_ANNOTATION_KEEP ||
          i == (size_t)CLUX_EXPR_FUNC_DECL_ORIG_NAME ||
          i == (size_t)CLUX_EXPR_FUNC_DECL_UNUSED) {
        continue;
      }
      if (reach_scan_impl(
              env, (node_t *)vec_get(children, i), owner, suppress) != 0) {
        return -1;
      }
    }
    return 0;
  }
  if (node_get_kind(node) == CLUX_NODE_STMT_VAR) {
    /* 退化挂载 var：var 名命中函数表时启用同名抑制——var 名与
       $callee 值共用 id 叶（closure 名叶复用协议），子树内同名名形
       叶是容器自挂载不是引用。嵌套条目（cap 值内层 var）名不同则
       替换、未命中继承外层，外层抑制不因内层 var 失效。 */
    node_t *var_name = stmt_var_node_get_name(node);
    char *var_text = NULL;
    const char *child_suppress = suppress;
    if (var_name && reach_is_name_leaf(var_name)) {
      var_text = location_get(node_get_location(var_name), env->channel);
      if (!var_text) {
        return -1;
      }
      if (reach_lookup(env, var_text) >= 0) {
        child_suppress = var_text;
      }
    }
    int rc = 0;
    vec_t *children = node_get_children(node);
    for (size_t i = 0; i < vec_get_size(children) && rc == 0; i++) {
      rc = reach_scan_impl(
          env, (node_t *)vec_get(children, i), owner, child_suppress);
    }
    allocator_free(env->channel, (void **)&var_text);
    return rc;
  }
  if (reach_is_name_leaf(node)) {
    char *text = location_get(node_get_location(node), env->channel);
    if (!text) {
      return -1;
    }
    int target = reach_lookup(env, text);
    if (target >= 0 && !(suppress && strcmp(text, suppress) == 0)) {
      if (owner < 0) {
        ((reach_func_t *)vec_get(env->funcs, (size_t)target))->reachable = 1;
      } else {
        reach_func_t *f = (reach_func_t *)vec_get(env->funcs, (size_t)owner);
        vec_push(f->edges, (void *)(size_t)target);
      }
    }
    allocator_free(env->channel, (void **)&text);
  }
  vec_t *children = node_get_children(node);
  for (size_t i = 0; i < vec_get_size(children); i++) {
    if (reach_scan_impl(env, (node_t *)vec_get(children, i), owner, suppress) !=
        0) {
      return -1;
    }
  }
  return 0;
}

/* reach_scan 外壳：模块级入口（owner=-1，无抑制）。 */
static int reach_scan(reach_env_t *env, node_t *node) {
  return reach_scan_impl(env, node, -1, NULL);
}

/* BFS 传播：keep 标记置种子 → worklist 沿 edges 传播 reachable。
   返回 0 成功 / -1 分配失败。 */
static int reach_propagate(reach_env_t *env) {
  size_t count = vec_get_size(env->funcs);
  for (size_t i = 0; i < count; i++) {
    reach_func_t *f = (reach_func_t *)vec_get(env->funcs, i);
    if (f->keep) {
      f->reachable = 1;
    }
  }
  vec_t *work = create_vec(env->channel);
  if (!work) {
    return -1;
  }
  for (size_t i = 0; i < count; i++) {
    reach_func_t *f = (reach_func_t *)vec_get(env->funcs, i);
    if (f->reachable) {
      vec_push(work, (void *)(size_t)i);
    }
  }
  while (vec_get_size(work) > 0) {
    /* vec_pop 返回新 size（容器下标）非元素——先取尾元素再弹。 */
    size_t cur = (size_t)vec_get(work, vec_get_size(work) - 1);
    (void)vec_pop(work);
    reach_func_t *f = (reach_func_t *)vec_get(env->funcs, cur);
    for (size_t e = 0; e < vec_get_size(f->edges); e++) {
      size_t target = (size_t)vec_get(f->edges, e);
      reach_func_t *t = (reach_func_t *)vec_get(env->funcs, target);
      if (!t->reachable) {
        t->reachable = 1;
        vec_push(work, (void *)target);
      }
    }
  }
  delete_vec(&work);
  return 0;
}

/* 根闭包标记：root 标 reported，BFS 沿死内部边标 suppressed
   （死节点的可达邻居天然 reachable，不入本闭包）。 */
static void
reach_report_closure(reach_env_t *env, int *state, vec_t *work, size_t root) {
  state[root] = REACH_STATE_REPORTED;
  vec_push(work, (void *)root);
  while (vec_get_size(work) > 0) {
    /* vec_pop 返回新 size（容器下标）非元素——先取尾元素再弹。 */
    size_t cur = (size_t)vec_get(work, vec_get_size(work) - 1);
    (void)vec_pop(work);
    reach_func_t *f = (reach_func_t *)vec_get(env->funcs, cur);
    for (size_t e = 0; e < vec_get_size(f->edges); e++) {
      size_t target = (size_t)vec_get(f->edges, e);
      reach_func_t *t = (reach_func_t *)vec_get(env->funcs, target);
      if (!t->reachable && state[target] == REACH_STATE_NONE) {
        state[target] = REACH_STATE_SUPPRESSED;
        vec_push(work, (void *)target);
      }
    }
  }
}

/* orig 名文本（channel 持有，调用方释放）：ORIG_NAME LITERAL_STRING
   loc 文本（用户标记含引号剥首尾；install/合成点自动附着为裸文本直接
   用），缺失防御回退 mangled 名拷贝。 */
static char *reach_orig_text(reach_env_t *env, reach_func_t *f) {
  node_t *orig = func_decl_node_get_orig_name(f->decl);
  if (orig) {
    char *text = location_get(node_get_location(orig), env->channel);
    if (text) {
      size_t len = strlen(text);
      if (len >= 2 && text[0] == '"' && text[len - 1] == '"') {
        memmove(text, text + 1, len - 2);
        text[len - 2] = '\0';
      }
      return text;
    }
  }
  char *copy = (char *)allocator_alloc(env->channel, strlen(f->name) + 1);
  return copy ? strcpy(copy, f->name) : NULL;
}

/* 报告阶段：级联抑制两阶段 + 收集序（=源码序）报根发双诊断
   （WARNING orig 名 + NOTE keep 引导）+ 登记 sema->unused_funcs。
   返回 0 成功 / -1 分配失败（分配失败免检直通，诊断不阻断产物）。 */
static int reach_report(pipe_ctx_t *ctx, reach_env_t *env) {
  size_t count = vec_get_size(env->funcs);
  if (count == 0) {
    return 0;
  }
  allocator_t *channel = env->channel;
  /* D5 标注分配通道：marker 挂终态树，生命周期须随树承载 arena（本层
     IN_PLACE：ctx->arena 即 final 树的块表 arena，sema_destroy 批释放）。
     经 arena 门面分配登记进块表——直走 engine channel 会绕过登记，挂
     在树上的 marker 成无主块（LSan 泄漏；门面协议与 lift/method 等
     IN_PLACE 同款，pipeline.c pass_arena_facade）。 */
  allocator_t *marker_channel = pass_arena_facade(ctx->arena);
  if (!marker_channel) {
    return -1;
  }
  int *state = (int *)allocator_alloc(channel, count * sizeof(int));
  int *indeg = (int *)allocator_alloc(channel, count * sizeof(int));
  vec_t *work = create_vec(channel);
  if (!state || !indeg || !work) {
    allocator_free(channel, (void **)&state);
    allocator_free(channel, (void **)&indeg);
    delete_vec(&work);
    return -1;
  }
  for (size_t i = 0; i < count; i++) {
    state[i] = REACH_STATE_NONE;
    indeg[i] = 0;
  }
  /* 死子图入度（自环不计——死自递归仍算根）。 */
  for (size_t i = 0; i < count; i++) {
    reach_func_t *f = (reach_func_t *)vec_get(env->funcs, i);
    if (f->reachable) {
      continue;
    }
    for (size_t e = 0; e < vec_get_size(f->edges); e++) {
      size_t target = (size_t)vec_get(f->edges, e);
      reach_func_t *t = (reach_func_t *)vec_get(env->funcs, target);
      if (!t->reachable && target != i) {
        indeg[target]++;
      }
    }
  }
  /* Phase A：死子图入度 0 者报根闭包。 */
  for (size_t i = 0; i < count; i++) {
    reach_func_t *f = (reach_func_t *)vec_get(env->funcs, i);
    if (!f->reachable && state[i] == REACH_STATE_NONE && indeg[i] == 0) {
      reach_report_closure(env, state, work, i);
    }
  }
  /* Phase B：剩余纯环节点单次正向遍历报根闭包（源码序取首）。 */
  for (size_t i = 0; i < count; i++) {
    reach_func_t *f = (reach_func_t *)vec_get(env->funcs, i);
    if (!f->reachable && state[i] == REACH_STATE_NONE) {
      reach_report_closure(env, state, work, i);
    }
  }
  delete_vec(&work);
  /* 收集序遍历报根：WARNING + NOTE + 登记。 */
  for (size_t i = 0; i < count; i++) {
    if (state[i] != REACH_STATE_REPORTED) {
      continue;
    }
    reach_func_t *f = (reach_func_t *)vec_get(env->funcs, i);
    char *orig = reach_orig_text(env, f);
    if (!orig) {
      allocator_free(channel, (void **)&state);
      allocator_free(channel, (void **)&indeg);
      return -1;
    }
    const location_t *loc = node_get_location(f->decl);
    clux_context_diag(ctx->engine,
                      CLUX_DIAG_WARNING,
                      loc,
                      "function '%s' is never used",
                      orig);
    clux_context_diag(ctx->engine,
                      CLUX_DIAG_NOTE,
                      loc,
                      "remove it, or keep it explicitly with [[#keep()]]");
    allocator_free(channel, (void **)&orig);
    /* D5 第 5 步：报根落 unused 标注（节点承载，随 pass_output 克隆进
       program_t 供 cbe 渲染 __attribute__((unused))）。分配走 marker_
       channel（承载 arena 门面）——marker 与树同批释放。 */
    if (sema_marker_mark_unused(marker_channel, f->decl) != 0) {
      allocator_free(channel, (void **)&state);
      allocator_free(channel, (void **)&indeg);
      return -1;
    }
    vec_push(ctx->sema->unused_funcs, f->decl);
  }
  allocator_free(channel, (void **)&state);
  allocator_free(channel, (void **)&indeg);
  return 0;
}

/* env 释放：先逐条 free（name 字符串/edges 壳），再释条目本体——
   两段式防边遍历边释放。decl 为终态树借用，不释放。 */
static void reach_env_destroy(reach_env_t *env) {
  for (size_t i = 0; i < vec_get_size(env->funcs); i++) {
    reach_func_t *f = (reach_func_t *)vec_get(env->funcs, i);
    allocator_free(env->channel, (void **)&f->name);
    delete_vec(&f->edges);
  }
  for (size_t i = 0; i < vec_get_size(env->funcs); i++) {
    reach_func_t *f = (reach_func_t *)vec_get(env->funcs, i);
    allocator_free(env->channel, (void **)&f);
  }
  delete_vec(&env->funcs);
}

node_t *pass_reach(pipe_ctx_t *ctx, node_t *tree_in) {
  if (!ctx || !tree_in) {
    return tree_in;
  }
  /* D8 带错免检门：ERROR 级诊断已存在时 identity 直通——不报
     WARNING、不落标注；has_error 只数 ERROR 级（WARNING 天然不触发
     本门，D7 阻断语义）。 */
  if (clux_context_diag_has_error(ctx->engine)) {
    return tree_in;
  }
  reach_env_t env;
  env.channel = clux_context_get_allocator(ctx->engine);
  env.funcs = create_vec(env.channel);
  if (!env.funcs) {
    return tree_in; /* 分析为尽力而为：基建失败免检直通。 */
  }
  /* 报根表轮入口重建（sema_clear_type_results 管线入口清空双保险）。 */
  size_t unused_size = vec_get_size(ctx->sema->unused_funcs);
  while (unused_size > 0) {
    (void)vec_erase(ctx->sema->unused_funcs, unused_size - 1);
    unused_size--;
  }
  /* 四步：收实体 → 建边/种子 → BFS 传播 → 报告；任一步分配失败走
     免检直通（已发诊断保留，不阻断产物）。 */
  if (reach_collect(&env, tree_in) != 0) {
    reach_env_destroy(&env);
    return tree_in;
  }
  if (reach_scan(&env, tree_in) != 0 || reach_propagate(&env) != 0) {
    reach_env_destroy(&env);
    return tree_in;
  }
  if (reach_report(ctx, &env) != 0) {
    reach_env_destroy(&env);
    return tree_in;
  }
  reach_env_destroy(&env);
  return tree_in; /* IN_PLACE：只读分析，树结构零变化（D6）。 */
}

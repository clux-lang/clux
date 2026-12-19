#include "sema/pass_ctx.h"
#include "sema/sema.h"
#include "sema/sema_internal.h"
#include "core/location.h"
#include "core/vec.h"
#include "engine/context.h"
#include "engine/diag.h"
#include "parser/node.h"
#include "parser/node_binary.h"
#include "parser/node_call.h"
#include "parser/node_construct.h"
#include "parser/node_construct_field.h"
#include "parser/node_field.h"
#include "parser/node_func_capture.h"
#include "parser/node_func_decl.h"
#include "parser/node_func_param.h"
#include "parser/node_func_type.h"
#include "parser/node_literal.h"
#include "parser/node_program.h"
#include "parser/node_stmt_block.h"
#include "parser/node_stmt_func.h"
#include "parser/node_stmt_struct.h"
#include "parser/node_stmt_var.h"
#include "parser/node_struct_decl.h"
#include "parser/node_struct_member.h"
#include <string.h>

/* closure 闭包退化（US202611280001 delta-spec 6.7 / delta-design 2.3/2.11，
   T7 实装）：$closure 协议吸收为不动点 id 体系形态（5.15 规则 4）——
   - 达标 STMT_FUNC（无 export/comptime/装饰器、keyword "func"、具名
     id 叶、无泛型、形参全带类型、有体）= 退化条目：函数对象孤立移动，
     表内形态消亡，原位换 var 构造；
   - 名叶复用协议：var 名叶/callee 定义名叶/调用点 receiver 名叶/
     构造 $callee 字段值一律复用定义名叶 loc（文本 = $f$N/$defer$N
     synthetic id，零新文本分配、零改写、天然幂等）；cap 名叶同理
     复用捕获参数名叶 loc。var 与 callee 共用同一 id 叶是设计本意
     （树层面 id 唯一），输出期展示名消歧（遮罩 mangling）归
     pass_output；
   - 目标形态三件套：原位 `var <id叶>: $closure$N = .$closure$N
     {.$callee=<id叶>, .<cap>=...}`；struct $closure$N（$callee 字段
     + 捕获字段）与 func <id叶>($env: *$closure$N, 原形参) 两件追加
     PROGRAM 末尾（struct 先全输出、callee 后全输出，条目序）；
   - 调用点：自递归 `$env.$callee($env, args)`；普通 `X.$callee(X.&,
     args)`（.& postfix、* prefix）；可见性按条目 def_ctx 链结构化
     判定（替代旧 Scan/敏感名/per-site 表）；
   - 捕获引用改写 `$env.<cap>`（via_env 跨层命中构造点 $env 快照）；
     裸捕获（无 TYPE 槽）显式报错（F 项：类型锚点回填通道未实现）。
   defer func（desugar 产物 $defer$N 名）按统一协议退化。函数表达式
   （EXPR_FUNC_DECL）不退化（旧通道同）。产物树经 ctx->arena 门面
   分配，输出树上 loc 引用的合成文本经 mount_arena 跨 pass 存活。 */

typedef struct closure_cap_s {
  node_t *name_leaf;   /* 借用：捕获名叶（loc 复用源） */
  const char *name;    /* 名叶文本拷贝（pass arena，pass 存续期持有） */
  node_t *type_src;    /* 借用：TYPE 槽（deep 克隆源） */
  node_t *default_src; /* 借用：DEFAULT 槽（值克隆源，可 NULL） */
  int via_env;         /* 命中祖先条目 cap 表 → 构造字段值 $env.<cap> */
} closure_cap_t;

typedef struct closure_entry_s {
  node_t *stmt;         /* 输入树 STMT_FUNC（查表键，指针即真相） */
  node_t *decl;         /* 借用：FUNC_DECL */
  node_t *name_leaf;    /* 定义名叶（loc 复用源，文本 = $f$N/$defer$N） */
  const char *name;     /* 名叶文本拷贝 */
  const char *env_name; /* "$closure$N"（pass_synth_name，closure 独立计数） */
  vec_t *caps;          /* closure_cap_t*（pass arena 持有，随 arena 生灭） */
  struct closure_entry_s *def_ctx; /* 最近包裹条目（NULL = 模块路径） */
  node_t *def_fn;                  /* 定义点最内层非条目函数 stmt（可 NULL） */
} closure_entry_t;

typedef struct closure_env_s {
  pipe_ctx_t *ctx;
  allocator_t *facade;        /* pass_arena_facade：产物树分配通道 */
  allocator_t *channel;       /* 主 allocator：loc 文本等瞬态 */
  vec_t *entries;             /* closure_entry_t*，先序登记序 = 条目序 */
  closure_entry_t *cur_entry; /* 当前 cap 改写条目（跨非条目函数体持续） */
  node_t *cur_fn;             /* 当前最内层函数 stmt（自递归/同域判定） */
  int bailed;                 /* 语义 diag 已上报（免除 OOM 兜底） */
} closure_env_t;

/* ---- 通用叶子/文本辅助（desugar/语义期 同款通道协议） ---- */

static int closure_leaf_is(node_t *node) {
  return node && node_get_kind(node) == CLUX_NODE_LITERAL_IDENTIFIER &&
         vec_get_size(node_get_children(node)) == 0;
}

/* 名叶 loc 文本（channel 分配，即取即用即释）。 */
static char *closure_leaf_text(closure_env_t *env, node_t *leaf) {
  return location_get(node_get_location(leaf), env->channel);
}

static void closure_text_free(closure_env_t *env, char **text) {
  allocator_free(env->channel, (void **)text);
}

/* 文本深拷进本 pass arena（条目/捕获名跨整个 pass 存续）。 */
static const char *closure_save_text(closure_env_t *env, const char *text) {
  size_t len = strlen(text);
  char *owned = (char *)pass_arena_alloc(env->ctx->arena, len + 1);
  if (!owned) {
    return NULL;
  }
  memcpy(owned, text, len + 1);
  return owned;
}

/* 合成文本节点：文本投 sema mount_arena（兜底本 pass arena）——树上
   loc offset 指向的文本须跨 pass 存活至输出期（pass arena 在链交替
   中被销毁，sema_ident_leaf/desugar_text_node 同款协议）+ synthetic 标记。 */
static node_t *closure_text_node(closure_env_t *env,
                                 node_kind_t kind,
                                 const char *text,
                                 const location_t *ref) {
  size_t len = strlen(text);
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
closure_ident(closure_env_t *env, const char *text, const location_t *ref) {
  return closure_text_node(env, CLUX_NODE_LITERAL_IDENTIFIER, text, ref);
}

static node_t *
closure_symbol(closure_env_t *env, const char *text, const location_t *ref) {
  return closure_text_node(env, CLUX_NODE_SYMBOL, text, ref);
}

/* 名叶复用：新节点 + 复用源叶 loc（零新文本分配，id 协议本意）。 */
static node_t *closure_leaf_reuse(closure_env_t *env, node_t *src_leaf) {
  node_t *out = create_node(env->facade, CLUX_NODE_LITERAL_IDENTIFIER);
  if (!out) {
    return NULL;
  }
  node_set_location(out, node_get_location(src_leaf));
  return out;
}

static node_t *closure_binary(closure_env_t *env,
                              node_t *left,
                              const char *op,
                              node_t *right,
                              const location_t *loc) {
  node_t *binary = create_binary_node(env->facade);
  if (!binary) {
    return NULL;
  }
  node_set_location(binary, loc);
  binary_node_set_left(binary, left);
  binary_node_set_symbol(binary, closure_symbol(env, op, loc));
  binary_node_set_right(binary, right);
  return binary;
}

/* $env.<field> member 合成（批 28，批 31 改造）：$env 形参恒为
   *$closure$N 指针（env struct 指针），member 访问的 C 语义是 ->。
   批 31 起 $ptr TYPE 槽回填协议切换为 PTR_MEMBER 专用节点（SYMBOL
   恒 "."，`->` 渲染判别由 kind 承载）。field 叶所有权移交（调用方
   造好传入）。 */
static node_t *closure_env_member(closure_env_t *env,
                                  node_t *field_leaf,
                                  const location_t *loc) {
  node_t *member = create_ptr_member_node(env->facade);
  if (!member) {
    return NULL;
  }
  node_set_location(member, loc);
  binary_node_set_left(member, closure_ident(env, "$env", loc));
  binary_node_set_symbol(member, closure_symbol(env, ".", loc));
  binary_node_set_right(member, field_leaf);
  return member;
}

/* 前缀一元形态（类型位置 *T）：LEFT 缺失，SYMBOL + RIGHT。 */
static node_t *closure_prefix(closure_env_t *env,
                              const char *op,
                              node_t *operand,
                              const location_t *loc) {
  node_t *prefix = create_binary_node(env->facade);
  if (!prefix) {
    return NULL;
  }
  node_set_location(prefix, loc);
  binary_node_set_symbol(prefix, closure_symbol(env, op, loc));
  binary_node_set_right(prefix, operand);
  return prefix;
}

/* 后缀一元形态（X.&）：LEFT + SYMBOL，RIGHT 缺失。 */
static node_t *closure_postfix(closure_env_t *env,
                               node_t *operand,
                               const char *op,
                               const location_t *loc) {
  node_t *postfix = create_binary_node(env->facade);
  if (!postfix) {
    return NULL;
  }
  node_set_location(postfix, node_get_location(operand));
  binary_node_set_left(postfix, operand);
  binary_node_set_symbol(postfix, closure_symbol(env, op, loc));
  return postfix;
}

/* ---- 纯结构克隆（类型/头部槽位：零语义改写） ---- */

static node_t *closure_deep(closure_env_t *env, node_t *src) {
  if (!src) {
    return NULL;
  }
  node_t *out = create_node(env->facade, node_get_kind(src));
  if (!out) {
    return NULL;
  }
  node_set_location(out, node_get_location(src));
  vec_t *children = node_get_children(src);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    node_t *child = (node_t *)vec_get(children, idx);
    if (!child) {
      node_add_child(out, NULL); /* NULL 槽保留下标（clone.c 协议） */
      continue;
    }
    node_t *clone = closure_deep(env, child);
    if (!clone) {
      return NULL;
    }
    node_add_child(out, clone);
  }
  return out;
}

/* ---- 收集期：资格判定 + 条目登记 ---- */

/* 形态谓词（closure_shape_decl 移植）：STMT_FUNC、无 EXPORT/COMPTIME/
   装饰器、keyword "func"（非 cfunc）、NAME 为名字叶、无泛型、形参全带
   类型、有体（无体前向声明壳不退化——挂载器未挂 id，名字不匹配）。 */
static int closure_shape_ok(closure_env_t *env, node_t *stmt) {
  if (!stmt || node_get_kind(stmt) != CLUX_NODE_STMT_FUNC) {
    return 0;
  }
  if (stmt_func_node_get_export(stmt) || stmt_func_node_get_comptime(stmt) ||
      stmt_func_node_get_decorator_count(stmt) > 0) {
    return 0;
  }
  node_t *decl = stmt_func_node_get_func_decl(stmt);
  if (!decl) {
    return 0;
  }
  node_t *keyword = func_decl_node_get_keyword(decl);
  char *kw = keyword ? closure_leaf_text(env, keyword) : NULL;
  int is_func = kw && strcmp(kw, "func") == 0;
  closure_text_free(env, &kw);
  if (!is_func || !closure_leaf_is(func_decl_node_get_name(decl)) ||
      func_decl_node_get_generics(decl) || !func_decl_node_get_body(decl)) {
    return 0;
  }
  node_t *params = func_decl_node_get_params(decl);
  if (params) {
    vec_t *children = node_get_children(params);
    for (size_t idx = 0; idx < vec_get_size(children); idx++) {
      node_t *param = (node_t *)vec_get(children, idx);
      if (!param || node_get_kind(param) != CLUX_NODE_FUNC_PARAM ||
          !func_param_node_get_type(param)) {
        return 0;
      }
    }
  }
  return 1;
}

static closure_cap_t *closure_cap_find(vec_t *caps, const char *name) {
  for (size_t idx = 0; idx < vec_get_size(caps); idx++) {
    closure_cap_t *cap = (closure_cap_t *)vec_get(caps, idx);
    if (cap && strcmp(cap->name, name) == 0) {
      return cap;
    }
  }
  return NULL;
}

static closure_entry_t *closure_find_by_stmt(closure_env_t *env, node_t *stmt) {
  for (size_t idx = 0; idx < vec_get_size(env->entries); idx++) {
    closure_entry_t *entry = (closure_entry_t *)vec_get(env->entries, idx);
    if (entry && entry->stmt == stmt) {
      return entry;
    }
  }
  return NULL;
}

static closure_entry_t *closure_find_by_name(closure_env_t *env,
                                             const char *text) {
  for (size_t idx = 0; idx < vec_get_size(env->entries); idx++) {
    closure_entry_t *entry = (closure_entry_t *)vec_get(env->entries, idx);
    if (entry && strcmp(entry->name, text) == 0) {
      return entry;
    }
  }
  return NULL;
}

/* 条目登记：捕获提取（FUNC_CAPTURES 的唯一 FUNC_PARAMS 子节点）+
   via_env 分类（条目链由内向外查祖先条目 cap 表）。返回 1=登记，
   0=形态不合法不退化，-1=失败（裸捕获已报错 / OOM）。 */
static int
closure_register_entry(closure_env_t *env, node_t *stmt, node_t *decl) {
  vec_t *caps = create_vec(env->facade); /* pass arena 持有，随 arena 生灭 */
  if (!caps) {
    return -1;
  }
  node_t *captures = func_decl_node_get_captures(decl);
  if (captures) {
    size_t count = func_captures_node_get_capture_count(captures);
    if (count != 1) {
      return 0; /* 奇形捕获表：整条目不退化 */
    }
    node_t *params = func_captures_node_get_capture(captures, 0);
    if (!params || node_get_kind(params) != CLUX_NODE_FUNC_PARAMS) {
      return 0;
    }
    vec_t *children = node_get_children(params);
    for (size_t idx = 0; idx < vec_get_size(children); idx++) {
      node_t *param = (node_t *)vec_get(children, idx);
      if (!param || node_get_kind(param) != CLUX_NODE_FUNC_PARAM ||
          !closure_leaf_is(func_param_node_get_name(param))) {
        return 0;
      }
      node_t *name_leaf = func_param_node_get_name(param);
      node_t *type_src = func_param_node_get_type(param);
      if (!type_src) {
        /* 裸捕获：type_results 不含 desugar 产物树锚点，closure 拿不到类型——
           显式报错（SDD F 项：类型锚点回填通道推迟）。 */
        clux_context_diag(env->ctx->engine,
                          CLUX_DIAG_ERROR,
                          node_get_location(name_leaf),
                          "bare closure capture requires a type annotation");
        env->bailed = 1;
        return -1;
      }
      char *text = closure_leaf_text(env, name_leaf);
      if (!text) {
        return -1;
      }
      const char *name = closure_save_text(env, text);
      closure_text_free(env, &text);
      if (!name) {
        return -1;
      }
      closure_cap_t *cap = (closure_cap_t *)pass_arena_alloc(
          env->ctx->arena, sizeof(closure_cap_t));
      if (!cap) {
        return -1;
      }
      cap->name_leaf = name_leaf;
      cap->name = name;
      cap->type_src = type_src;
      cap->default_src = func_param_node_get_default(param);
      cap->via_env = 0;
      if (!vec_push(caps, cap)) {
        return -1;
      }
    }
  }
  node_t *name_leaf = func_decl_node_get_name(decl);
  char *text = closure_leaf_text(env, name_leaf);
  if (!text) {
    return -1;
  }
  const char *name = closure_save_text(env, text);
  closure_text_free(env, &text);
  if (!name) {
    return -1;
  }
  const char *env_name = pass_synth_name(env->ctx, "$closure");
  if (!env_name) {
    return -1;
  }
  closure_entry_t *entry = (closure_entry_t *)pass_arena_alloc(
      env->ctx->arena, sizeof(closure_entry_t));
  if (!entry) {
    return -1;
  }
  entry->stmt = stmt;
  entry->decl = decl;
  entry->name_leaf = name_leaf;
  entry->name = name;
  entry->env_name = env_name;
  entry->caps = caps;
  entry->def_ctx = env->cur_entry;
  entry->def_fn = env->cur_fn;
  /* via_env：cap 名在祖先条目 cap 表命中 → 构造字段值走 $env.<cap>
     （词法合法性保证中间链已捕获；非条目函数体不传播 cap 上下文）。 */
  for (size_t idx = 0; idx < vec_get_size(caps); idx++) {
    closure_cap_t *cap = (closure_cap_t *)vec_get(caps, idx);
    for (closure_entry_t *e = env->cur_entry; e && cap && !cap->via_env;
         e = e->def_ctx) {
      if (closure_cap_find(e->caps, cap->name)) {
        cap->via_env = 1;
      }
    }
  }
  if (!vec_push(env->entries, entry)) {
    return -1;
  }
  return 1;
}

static int closure_collect(closure_env_t *env, node_t *node, node_t *parent);

static int closure_collect_children(closure_env_t *env, node_t *node) {
  vec_t *children = node_get_children(node);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    node_t *child = (node_t *)vec_get(children, idx);
    if (!child) {
      continue;
    }
    if (!closure_collect(env, child, node)) {
      return 0;
    }
  }
  return 1;
}

/* 收集期：输入树先序 DFS。条目体内递归（cur_entry=条目）、非条目
   函数体递归（cur_fn=stmt）、struct 方法（STRUCT_MEMBERS 直接子级）
   不条目化但体内照常（F-12）、EXPR_FUNC_DECL 子树整体跳过（函数
   表达式不退化，旧通道同）。 */
static int closure_collect(closure_env_t *env, node_t *node, node_t *parent) {
  if (!node) {
    return 1;
  }
  node_kind_t kind = node_get_kind(node);
  /* FUNC_DECL 与函数表达式共用 EXPR_FUNC_DECL kind：parent 为
     STMT_FUNC 时是声明本体，须下探（嵌套条目登记靠此路径）；其余
     （表达式位置）为真函数表达式，子树整体跳过不退化。 */
  if (kind == CLUX_NODE_EXPR_FUNC_DECL) {
    if (parent && node_get_kind(parent) == CLUX_NODE_STMT_FUNC) {
      return closure_collect_children(env, node);
    }
    return 1;
  }
  if (kind == CLUX_NODE_STMT_FUNC) {
    int registered = 0;
    /* struct/class 宿主方法不条目化（批 3 class 补豁免）：struct 方法
       经 STRUCT_MEMBERS 直挂、class 方法经 CLASS_MEMBER 包装挂——均由
       method 全局化搬运到模块级并挂 $f$N id，此处条目化会合成裸名 callee
       并提升顶层，同名钩子跨类必撞（flowcheck dup）。豁免者以 cur_fn
       语境体内照常递归收集闭包。 */
    node_kind_t pk = parent ? node_get_kind(parent) : CLUX_NODE_PROGRAM;
    if (pk != CLUX_NODE_STRUCT_MEMBERS && pk != CLUX_NODE_CLASS_MEMBER) {
      if (closure_shape_ok(env, node)) {
        node_t *decl = stmt_func_node_get_func_decl(node);
        int rc = closure_register_entry(env, node, decl);
        if (rc < 0) {
          return 0;
        }
        registered = rc;
      }
    }
    closure_entry_t *saved_entry = env->cur_entry;
    node_t *saved_fn = env->cur_fn;
    if (registered) {
      env->cur_entry = closure_find_by_stmt(env, node);
      env->cur_fn = NULL;
    } else {
      env->cur_fn = node; /* 非条目函数（含 struct 方法）体内语境 */
    }
    int ok = closure_collect_children(env, node);
    env->cur_entry = saved_entry;
    env->cur_fn = saved_fn;
    return ok;
  }
  return closure_collect_children(env, node);
}

/* ---- 可见性（结构化判定，替代旧 Scan/越界扫描） ---- */

/* 调用点可见：模块级条目（def_ctx/def_fn 双 NULL）恒可见；cur_fn 语境
   内嵌套块条目/自递归按函数指针判；条目链上由 def_ctx 逐级上溯。 */
static int closure_visible(closure_env_t *env, closure_entry_t *g) {
  if (!g->def_ctx && !g->def_fn) {
    return 1;
  }
  if (env->cur_fn && (g->stmt == env->cur_fn || g->def_fn == env->cur_fn)) {
    return 1;
  }
  for (closure_entry_t *e = env->cur_entry; e; e = e->def_ctx) {
    if (g == e || g->def_ctx == e) {
      return 1;
    }
  }
  return 0;
}

/* ---- 值语境克隆（主分派） ---- */

static node_t *closure_value(closure_env_t *env, node_t *src);

/* 非条目函数（含 struct 方法）：头部槽 deep + 体值语境递归
   （cur_fn=stmt，cur_entry 保持——体内捕获引用照常改写）。 */
static node_t *closure_plain_func(closure_env_t *env, node_t *src) {
  node_t *src_decl = stmt_func_node_get_func_decl(src);
  if (!src_decl) {
    return closure_deep(env, src);
  }
  node_t *decl = create_func_decl_node(env->facade);
  if (!decl) {
    return NULL;
  }
  node_set_location(decl, node_get_location(src_decl));
  func_decl_node_set_keyword(
      decl, closure_deep(env, func_decl_node_get_keyword(src_decl)));
  func_decl_node_set_name(decl,
                          closure_deep(env, func_decl_node_get_name(src_decl)));
  func_decl_node_set_generics(
      decl, closure_deep(env, func_decl_node_get_generics(src_decl)));
  func_decl_node_set_captures(
      decl, closure_deep(env, func_decl_node_get_captures(src_decl)));
  func_decl_node_set_params(
      decl, closure_deep(env, func_decl_node_get_params(src_decl)));
  func_decl_node_set_return(
      decl, closure_deep(env, func_decl_node_get_return(src_decl)));
  /* US202612180001 标记槽传播（delta-design §1.3 约束 2）：
     KEEP/ORIG_NAME 与头部槽一并 deep 复制，禁止克隆丢标。 */
  node_t *src_keep = func_decl_node_get_annotation_keep(src_decl);
  func_decl_node_set_annotation_keep(
      decl, src_keep ? closure_deep(env, src_keep) : NULL);
  node_t *src_orig = func_decl_node_get_orig_name(src_decl);
  func_decl_node_set_orig_name(decl,
                               src_orig ? closure_deep(env, src_orig) : NULL);
  node_t *saved_fn = env->cur_fn;
  env->cur_fn = src;
  node_t *body = closure_value(env, func_decl_node_get_body(src_decl));
  env->cur_fn = saved_fn;
  if (func_decl_node_get_body(src_decl) && !body) {
    return NULL;
  }
  func_decl_node_set_body(decl, body);
  node_t *out = create_stmt_func_node(env->facade);
  if (!out) {
    return NULL;
  }
  node_set_location(out, node_get_location(src));
  stmt_func_node_set_func_decl(out, decl);
  stmt_func_node_set_export(out,
                            closure_deep(env, stmt_func_node_get_export(src)));
  stmt_func_node_set_comptime(
      out, closure_deep(env, stmt_func_node_get_comptime(src)));
  for (size_t idx = 0; idx < stmt_func_node_get_decorator_count(src); idx++) {
    node_t *decor = closure_deep(env, stmt_func_node_get_decorator(src, idx));
    if (!decor) {
      return NULL;
    }
    stmt_func_node_add_decorator(out, decor);
  }
  return out;
}

/* 原位 var 构造（孤立移动的树侧形态）：var <id叶>: $closure$N =
   .$closure$N{.$callee=<id叶>, .<cap>=...}。cap 值三路：via_env（容器
   来源 $env.<cap>）/ 标注默认值（构造点求值，值语境复刻——当前
   cur_entry 即容器条目）/ 名叶快照（loc 复用零分配）。 */
static node_t *closure_var_stmt(closure_env_t *env, closure_entry_t *entry) {
  const location_t *loc = node_get_location(entry->stmt);
  node_t *construct = create_construct_node(env->facade);
  if (!construct) {
    return NULL;
  }
  node_set_location(construct, loc);
  construct_node_set_type(construct, closure_ident(env, entry->env_name, loc));
  node_t *callee_field = create_construct_field_node(env->facade);
  if (!callee_field) {
    return NULL;
  }
  node_set_location(callee_field, loc);
  construct_field_node_set_name(callee_field,
                                closure_ident(env, "$callee", loc));
  construct_field_node_set_value(callee_field,
                                 closure_leaf_reuse(env, entry->name_leaf));
  construct_node_add_elem(construct, callee_field);
  for (size_t idx = 0; idx < vec_get_size(entry->caps); idx++) {
    closure_cap_t *cap = (closure_cap_t *)vec_get(entry->caps, idx);
    if (!cap) {
      continue;
    }
    node_t *field = create_construct_field_node(env->facade);
    if (!field) {
      return NULL;
    }
    node_set_location(field, loc);
    construct_field_node_set_name(field,
                                  closure_leaf_reuse(env, cap->name_leaf));
    node_t *value = NULL;
    if (cap->default_src) {
      value = closure_value(env, cap->default_src);
    } else if (cap->via_env) {
      value =
          closure_env_member(env, closure_leaf_reuse(env, cap->name_leaf), loc);
    } else {
      value = closure_leaf_reuse(env, cap->name_leaf);
    }
    construct_field_node_set_value(field, value);
    construct_node_add_elem(construct, field);
  }
  node_t *var = create_stmt_var_node(env->facade);
  if (!var) {
    return NULL;
  }
  node_set_location(var, loc);
  stmt_var_node_set_keyword(var, closure_symbol(env, "var", loc));
  stmt_var_node_set_name(var, closure_leaf_reuse(env, entry->name_leaf));
  stmt_var_node_set_type(var, closure_ident(env, entry->env_name, loc));
  stmt_var_node_set_value(var, construct);
  stmt_var_node_set_export(var, NULL);
  stmt_var_node_set_comptime(var, NULL);
  return var;
}

/* 调用点改写：自递归 $env.$callee($env, args)；条目命中 X.$callee(X.&,
   args)（不可见 bail 越界）；未命中走一般值克隆（cap 改写通道）。
   条目名（$ 系 id）与 cap 名（用户名）文本域不相交，次序天然无歧义。 */
static node_t *closure_value_call(closure_env_t *env, node_t *src) {
  node_t *callee = call_node_get_callee(src);
  closure_entry_t *hit = NULL;
  int self = 0;
  if (closure_leaf_is(callee)) {
    char *text = closure_leaf_text(env, callee);
    if (!text) {
      return NULL;
    }
    if (env->cur_entry && strcmp(text, env->cur_entry->name) == 0) {
      self = 1;
    } else {
      hit = closure_find_by_name(env, text);
    }
    closure_text_free(env, &text);
  }
  const location_t *loc = node_get_location(src);
  node_t *call = create_call_node(env->facade);
  if (!call) {
    return NULL;
  }
  node_set_location(call, loc);
  if (self) {
    /* $env 已是 *$closure$N 指针，直传不取址。 */
    call_node_set_callee(
        call, closure_env_member(env, closure_ident(env, "$callee", loc), loc));
    call_node_add_arg(call, closure_ident(env, "$env", loc));
  } else if (hit) {
    if (!closure_visible(env, hit)) {
      clux_context_diag(env->ctx->engine,
                        CLUX_DIAG_ERROR,
                        loc,
                        "closure referenced outside its defining block");
      env->bailed = 1;
      return NULL;
    }
    call_node_set_callee(call,
                         closure_binary(env,
                                        closure_leaf_reuse(env, hit->name_leaf),
                                        ".",
                                        closure_ident(env, "$callee", loc),
                                        loc));
    call_node_add_arg(
        call,
        closure_postfix(
            env, closure_leaf_reuse(env, hit->name_leaf), ".&", loc));
  } else {
    node_t *callee_out = closure_value(env, callee);
    if (callee && !callee_out) {
      return NULL;
    }
    call_node_set_callee(call, callee_out);
  }
  size_t count = call_node_get_arg_count(src);
  for (size_t idx = 0; idx < count; idx++) {
    node_t *arg = closure_value(env, call_node_get_arg(src, idx));
    if (!arg) {
      return NULL;
    }
    call_node_add_arg(call, arg);
  }
  return call;
}

/* 值位 ident 叶：cur_entry cap 命中 → $env.<cap>（cap 名叶复用捕获
   参数名叶 loc）。 */
static node_t *closure_value_ident(closure_env_t *env, node_t *src) {
  if (!env->cur_entry) {
    return closure_deep(env, src);
  }
  char *text = closure_leaf_text(env, src);
  if (!text) {
    return NULL;
  }
  closure_cap_t *cap = closure_cap_find(env->cur_entry->caps, text);
  closure_text_free(env, &text);
  if (!cap) {
    return closure_deep(env, src);
  }
  return closure_env_member(
      env, closure_leaf_reuse(env, cap->name_leaf), node_get_location(src));
}

static node_t *closure_value_var(closure_env_t *env, node_t *src) {
  node_t *out = create_stmt_var_node(env->facade);
  if (!out) {
    return NULL;
  }
  node_set_location(out, node_get_location(src));
  stmt_var_node_set_keyword(out,
                            closure_deep(env, stmt_var_node_get_keyword(src)));
  stmt_var_node_set_name(out, closure_deep(env, stmt_var_node_get_name(src)));
  stmt_var_node_set_type(out, closure_deep(env, stmt_var_node_get_type(src)));
  node_t *value = closure_value(env, stmt_var_node_get_value(src));
  if (stmt_var_node_get_value(src) && !value) {
    return NULL;
  }
  stmt_var_node_set_value(out, value);
  stmt_var_node_set_export(out,
                           closure_deep(env, stmt_var_node_get_export(src)));
  stmt_var_node_set_comptime(
      out, closure_deep(env, stmt_var_node_get_comptime(src)));
  for (size_t idx = 0; idx < stmt_var_node_get_decorator_count(src); idx++) {
    node_t *decor = closure_deep(env, stmt_var_node_get_decorator(src, idx));
    if (!decor) {
      return NULL;
    }
    stmt_var_node_add_decorator(out, decor);
  }
  return out;
}

static node_t *closure_value_construct(closure_env_t *env, node_t *src) {
  node_t *out = create_construct_node(env->facade);
  if (!out) {
    return NULL;
  }
  node_set_location(out, node_get_location(src));
  construct_node_set_type(out, closure_deep(env, construct_node_get_type(src)));
  size_t count = construct_node_get_elem_count(src);
  for (size_t idx = 0; idx < count; idx++) {
    node_t *elem = construct_node_get_elem(src, idx);
    if (elem && node_get_kind(elem) == CLUX_NODE_EXPR_CONSTRUCT_FIELD) {
      node_t *field = create_construct_field_node(env->facade);
      if (!field) {
        return NULL;
      }
      node_set_location(field, node_get_location(elem));
      construct_field_node_set_name(
          field, closure_deep(env, construct_field_node_get_name(elem)));
      node_t *value = closure_value(env, construct_field_node_get_value(elem));
      if (construct_field_node_get_value(elem) && !value) {
        return NULL;
      }
      construct_field_node_set_value(field, value);
      construct_node_add_elem(out, field);
    } else {
      node_t *clone = closure_value(env, elem);
      if (elem && !clone) {
        return NULL;
      }
      construct_node_add_elem(out, clone);
    }
  }
  return out;
}

static node_t *closure_value_field(closure_env_t *env, node_t *src) {
  node_t *out = create_field_node(env->facade);
  if (!out) {
    return NULL;
  }
  node_set_location(out, node_get_location(src));
  field_node_set_name(out, closure_deep(env, field_node_get_name(src)));
  field_node_set_type(out, closure_deep(env, field_node_get_type(src)));
  for (size_t idx = 0; idx < field_node_get_decorator_count(src); idx++) {
    node_t *decor = closure_deep(env, field_node_get_decorator(src, idx));
    if (!decor) {
      return NULL;
    }
    field_node_add_decorator(out, decor);
  }
  return out;
}

static node_t *closure_value_param(closure_env_t *env, node_t *src) {
  node_t *out = create_func_param_node(env->facade);
  if (!out) {
    return NULL;
  }
  node_set_location(out, node_get_location(src));
  func_param_node_set_name(out,
                           closure_deep(env, func_param_node_get_name(src)));
  func_param_node_set_type(out,
                           closure_deep(env, func_param_node_get_type(src)));
  node_t *def = closure_value(env, func_param_node_get_default(src));
  if (func_param_node_get_default(src) && !def) {
    return NULL;
  }
  func_param_node_set_default(out, def);
  return out;
}

static node_t *closure_value_binary(closure_env_t *env, node_t *src) {
  node_t *symbol = binary_node_get_symbol(src);
  char *op = symbol ? closure_leaf_text(env, symbol) : NULL;
  int is_dot = op && strcmp(op, ".") == 0;
  if (op) {
    closure_text_free(env, &op);
  }
  node_t *left = closure_value(env, binary_node_get_left(src));
  if (binary_node_get_left(src) && !left) {
    return NULL;
  }
  node_t *symbol_out = closure_deep(env, binary_node_get_symbol(src));
  if (binary_node_get_symbol(src) && !symbol_out) {
    return NULL;
  }
  node_t *right_src = binary_node_get_right(src);
  node_t *right = NULL;
  if (is_dot && closure_leaf_is(right_src)) {
    right = closure_deep(env, right_src); /* 成员名不走 cap 改写 */
  } else {
    right = closure_value(env, right_src);
  }
  if (right_src && !right) {
    return NULL;
  }
  /* 批 28：TYPE 槽（mount 挂载的 $ptr 判别叶等）随克隆携带——closure
     重建 binary 不得丢槽（deep 通道：判别叶非值语境，无 cap 改写）。 */
  node_t *type_src = binary_node_get_type(src);
  node_t *type_out = type_src ? closure_deep(env, type_src) : NULL;
  if (type_src && !type_out) {
    return NULL;
  }
  node_t *out = create_binary_node(env->facade);
  if (!out) {
    return NULL;
  }
  node_set_location(out, node_get_location(src));
  binary_node_set_left(out, left);
  binary_node_set_symbol(out, symbol_out);
  binary_node_set_right(out, right);
  binary_node_set_type(out, type_out);
  return out;
}

/* struct 语句：成员表内 STMT_FUNC = 方法（不条目化，F-12），头部 deep
   + 体值语境递归；其余成员（FIELD/EMBED）deep。 */
static node_t *closure_value_struct(closure_env_t *env, node_t *src) {
  node_t *src_decl = stmt_struct_node_get_struct_decl(src);
  if (!src_decl) {
    return closure_deep(env, src);
  }
  node_t *decl = create_struct_decl_node(env->facade);
  if (!decl) {
    return NULL;
  }
  node_set_location(decl, node_get_location(src_decl));
  struct_decl_node_set_keyword(
      decl, closure_deep(env, struct_decl_node_get_keyword(src_decl)));
  struct_decl_node_set_name(
      decl, closure_deep(env, struct_decl_node_get_name(src_decl)));
  struct_decl_node_set_generics(
      decl, closure_deep(env, struct_decl_node_get_generics(src_decl)));
  struct_decl_node_set_implements(
      decl, closure_deep(env, struct_decl_node_get_implements(src_decl)));
  node_t *members_src = struct_decl_node_get_body(src_decl);
  node_t *members = NULL;
  if (members_src) {
    members = create_struct_members_node(env->facade);
    if (!members) {
      return NULL;
    }
    node_set_location(members, node_get_location(members_src));
    size_t count = struct_members_node_get_member_count(members_src);
    for (size_t idx = 0; idx < count; idx++) {
      node_t *member = struct_members_node_get_member(members_src, idx);
      node_t *clone = NULL;
      if (member && node_get_kind(member) == CLUX_NODE_STMT_FUNC) {
        clone = closure_plain_func(env, member);
      } else {
        clone = closure_deep(env, member);
      }
      if (member && !clone) {
        return NULL;
      }
      struct_members_node_add_member(members, clone);
    }
  }
  struct_decl_node_set_body(decl, members);
  node_t *out = create_stmt_struct_node(env->facade);
  if (!out) {
    return NULL;
  }
  node_set_location(out, node_get_location(src));
  stmt_struct_node_set_struct_decl(out, decl);
  stmt_struct_node_set_export(
      out, closure_deep(env, stmt_struct_node_get_export(src)));
  for (size_t idx = 0; idx < stmt_struct_node_get_decorator_count(src); idx++) {
    node_t *decor = closure_deep(env, stmt_struct_node_get_decorator(src, idx));
    if (!decor) {
      return NULL;
    }
    stmt_struct_node_add_decorator(out, decor);
  }
  return out;
}

/* PTR_MEMBER 克隆（批 31）：left 走 value 通道（cap 改写照常），成员名
   右侧叶走 deep 通道不改写（binary "."is_dot 同规）；SYMBOL 恒 "."；
   TYPE 槽协议已弃用（恒 NULL）不携带。 */
static node_t *closure_value_ptr_member(closure_env_t *env, node_t *src) {
  node_t *left = closure_value(env, binary_node_get_left(src));
  if (binary_node_get_left(src) && !left) {
    return NULL;
  }
  node_t *symbol_out = closure_deep(env, binary_node_get_symbol(src));
  if (binary_node_get_symbol(src) && !symbol_out) {
    return NULL;
  }
  node_t *right_src = binary_node_get_right(src);
  node_t *right = NULL;
  if (closure_leaf_is(right_src)) {
    right = closure_deep(env, right_src); /* 成员名不走 cap 改写 */
  } else {
    right = closure_value(env, right_src);
  }
  if (right_src && !right) {
    return NULL;
  }
  node_t *out = create_ptr_member_node(env->facade);
  if (!out) {
    return NULL;
  }
  node_set_location(out, node_get_location(src));
  binary_node_set_left(out, left);
  binary_node_set_symbol(out, symbol_out);
  binary_node_set_right(out, right);
  return out;
}

static node_t *closure_value(closure_env_t *env, node_t *src) {
  if (!src) {
    return NULL;
  }
  switch (node_get_kind(src)) {
  case CLUX_NODE_STMT_FUNC: {
    closure_entry_t *entry = closure_find_by_stmt(env, src);
    if (entry) {
      return closure_var_stmt(env, entry); /* 原位换 var 构造（孤立移动） */
    }
    return closure_plain_func(env, src);
  }
  case CLUX_NODE_EXPR_FUNC_DECL:
    return closure_deep(env, src); /* 函数表达式不退化（旧通道同） */
  case CLUX_NODE_EXPR_CALL:
    return closure_value_call(env, src);
  case CLUX_NODE_STMT_VAR:
    return closure_value_var(env, src);
  case CLUX_NODE_EXPR_CONSTRUCT:
    return closure_value_construct(env, src);
  case CLUX_NODE_FIELD:
    return closure_value_field(env, src);
  case CLUX_NODE_FUNC_PARAM:
    return closure_value_param(env, src);
  case CLUX_NODE_EXPR_BINARY:
    return closure_value_binary(env, src);
  case CLUX_NODE_EXPR_PTR_MEMBER:
    return closure_value_ptr_member(env, src);
  case CLUX_NODE_LITERAL_IDENTIFIER:
    return closure_value_ident(env, src);
  case CLUX_NODE_STMT_STRUCT:
    return closure_value_struct(env, src);
  default: {
    node_t *out = create_node(env->facade, node_get_kind(src));
    if (!out) {
      return NULL;
    }
    node_set_location(out, node_get_location(src));
    vec_t *children = node_get_children(src);
    for (size_t idx = 0; idx < vec_get_size(children); idx++) {
      node_t *child = (node_t *)vec_get(children, idx);
      if (!child) {
        node_add_child(out, NULL); /* NULL 槽保留下标 */
        continue;
      }
      node_t *clone = closure_value(env, child);
      if (!clone) {
        return NULL;
      }
      node_add_child(out, clone);
    }
    return out;
  }
  }
}

/* ---- 尾部产品（struct 先行 / callee 后随，条目序） ---- */

/* func(*$closure$N, 形参类型...) -> ret：$callee 字段类型（形参用裸类型
   形态，env 首参经前缀一元 * 包裹，无参名——旧 emit 协议形态）。 */
static node_t *closure_callee_field_type(closure_env_t *env,
                                         closure_entry_t *entry) {
  const location_t *loc = node_get_location(entry->stmt);
  node_t *type = create_func_type_node(env->facade);
  if (!type) {
    return NULL;
  }
  node_set_location(type, loc);
  func_type_node_set_captures(type, NULL);
  node_t *params = create_func_params_node(env->facade);
  if (!params) {
    return NULL;
  }
  node_t *env_param = create_func_param_node(env->facade);
  if (!env_param) {
    return NULL;
  }
  node_set_location(env_param, loc);
  func_param_node_set_type(
      env_param,
      closure_prefix(env, "*", closure_ident(env, entry->env_name, loc), loc));
  func_params_node_add_param(params, env_param);
  node_t *src_params = func_decl_node_get_params(entry->decl);
  if (src_params) {
    vec_t *children = node_get_children(src_params);
    for (size_t idx = 0; idx < vec_get_size(children); idx++) {
      node_t *src_param = (node_t *)vec_get(children, idx);
      if (!src_param || node_get_kind(src_param) != CLUX_NODE_FUNC_PARAM) {
        continue;
      }
      node_t *param = create_func_param_node(env->facade);
      if (!param) {
        return NULL;
      }
      node_set_location(param, node_get_location(src_param));
      func_param_node_set_type(
          param, closure_deep(env, func_param_node_get_type(src_param)));
      func_params_node_add_param(params, param);
    }
  }
  func_type_node_set_params(type, params);
  node_t *src_return = func_decl_node_get_return(entry->decl);
  func_type_node_set_return(type,
                            src_return ? closure_deep(env, src_return)
                                       : closure_ident(env, "void", loc));
  return type;
}

/* struct $closure$N { $callee: <callee_field_type>; <cap>: T; } */
static node_t *closure_struct_synth(closure_env_t *env,
                                    closure_entry_t *entry) {
  const location_t *loc = node_get_location(entry->stmt);
  node_t *members = create_struct_members_node(env->facade);
  if (!members) {
    return NULL;
  }
  node_set_location(members, loc);
  node_t *callee_field = create_field_node(env->facade);
  if (!callee_field) {
    return NULL;
  }
  node_set_location(callee_field, loc);
  field_node_set_name(callee_field, closure_ident(env, "$callee", loc));
  field_node_set_type(callee_field, closure_callee_field_type(env, entry));
  struct_members_node_add_member(members, callee_field);
  for (size_t idx = 0; idx < vec_get_size(entry->caps); idx++) {
    closure_cap_t *cap = (closure_cap_t *)vec_get(entry->caps, idx);
    if (!cap) {
      continue;
    }
    node_t *field = create_field_node(env->facade);
    if (!field) {
      return NULL;
    }
    node_set_location(field, loc);
    field_node_set_name(field, closure_leaf_reuse(env, cap->name_leaf));
    field_node_set_type(field, closure_deep(env, cap->type_src));
    struct_members_node_add_member(members, field);
  }
  node_t *decl = create_struct_decl_node(env->facade);
  if (!decl) {
    return NULL;
  }
  node_set_location(decl, loc);
  struct_decl_node_set_keyword(decl, closure_symbol(env, "struct", loc));
  struct_decl_node_set_name(decl, closure_ident(env, entry->env_name, loc));
  struct_decl_node_set_generics(decl, NULL);
  struct_decl_node_set_implements(decl, NULL);
  struct_decl_node_set_body(decl, members);
  node_t *stmt = create_stmt_struct_node(env->facade);
  if (!stmt) {
    return NULL;
  }
  node_set_location(stmt, loc);
  stmt_struct_node_set_struct_decl(stmt, decl);
  stmt_struct_node_set_export(stmt, NULL);
  return stmt;
}

/* func <id叶>($env: *$closure$N, 原形参) { 体 }：体值语境克隆（cur_entry
   = 条目——体内 cap 改写/自递归/嵌套条目替换照常）。 */
static node_t *closure_callee_synth(closure_env_t *env,
                                    closure_entry_t *entry) {
  const location_t *loc = node_get_location(entry->stmt);
  node_t *fn = create_func_decl_node(env->facade);
  if (!fn) {
    return NULL;
  }
  node_set_location(fn, loc);
  func_decl_node_set_keyword(fn, closure_symbol(env, "func", loc));
  func_decl_node_set_name(fn, closure_leaf_reuse(env, entry->name_leaf));
  func_decl_node_set_generics(fn, NULL);
  func_decl_node_set_captures(fn, NULL);
  node_t *params = create_func_params_node(env->facade);
  if (!params) {
    return NULL;
  }
  node_t *env_param = create_func_param_node(env->facade);
  if (!env_param) {
    return NULL;
  }
  node_set_location(env_param, loc);
  func_param_node_set_name(env_param, closure_ident(env, "$env", loc));
  func_param_node_set_type(
      env_param,
      closure_prefix(env, "*", closure_ident(env, entry->env_name, loc), loc));
  func_params_node_add_param(params, env_param);
  node_t *src_params = func_decl_node_get_params(entry->decl);
  if (src_params) {
    vec_t *children = node_get_children(src_params);
    for (size_t idx = 0; idx < vec_get_size(children); idx++) {
      node_t *src_param = (node_t *)vec_get(children, idx);
      if (!src_param) {
        continue;
      }
      node_t *clone = closure_deep(env, src_param);
      if (!clone) {
        return NULL;
      }
      func_params_node_add_param(params, clone);
    }
  }
  func_decl_node_set_params(fn, params);
  func_decl_node_set_return(
      fn, closure_deep(env, func_decl_node_get_return(entry->decl)));
  /* US202612180001 标记槽传播（delta-design §1.3 约束 2）：条目退化
     产物承接源声明的 KEEP/ORIG_NAME（orig 已在 install 段自动附着，
     退化不丢名——lift 后名叶换 $f$N 内部 id 而 orig 留源码名）。 */
  node_t *entry_keep = func_decl_node_get_annotation_keep(entry->decl);
  func_decl_node_set_annotation_keep(
      fn, entry_keep ? closure_deep(env, entry_keep) : NULL);
  node_t *entry_orig = func_decl_node_get_orig_name(entry->decl);
  func_decl_node_set_orig_name(
      fn, entry_orig ? closure_deep(env, entry_orig) : NULL);
  closure_entry_t *saved_entry = env->cur_entry;
  node_t *saved_fn = env->cur_fn;
  env->cur_entry = entry;
  env->cur_fn = entry->stmt;
  node_t *body = closure_value(env, func_decl_node_get_body(entry->decl));
  env->cur_entry = saved_entry;
  env->cur_fn = saved_fn;
  if (func_decl_node_get_body(entry->decl) && !body) {
    return NULL;
  }
  func_decl_node_set_body(fn, body);
  /* orig 兜底（install 段已附，正常继承即命中，此处仅防御缺名形态）。
     KEEP 不补打（T2.3 修正）：条目退化镜像 = 手写函数在终态树的唯一
     形态——豁免随源声明继承（用户 [[#keep()]] / export / main 自动打
     标），reach 按真实引用判定；恒补打会把全部无 export 手写函数
     保活成 root，warning 面归零。真合成物（defer/lifecycle/classhook）
     豁免归各自合成点显式打标（delta-design D4 #3/#4/#5）。 */
  if (!func_decl_node_get_orig_name(fn) &&
      sema_marker_attach_orig_name(env->facade, fn) != 0) {
    return NULL;
  }
  node_t *stmt = create_stmt_func_node(env->facade);
  if (!stmt) {
    return NULL;
  }
  node_set_location(stmt, loc);
  stmt_func_node_set_func_decl(stmt, fn);
  stmt_func_node_set_export(stmt, NULL);
  stmt_func_node_set_comptime(stmt, NULL);
  return stmt;
}

/* ---- 入口 ---- */

node_t *pass_closure(pipe_ctx_t *ctx, node_t *tree_in) {
  if (!ctx || !ctx->arena || !ctx->engine || !tree_in) {
    return NULL;
  }
  closure_env_t env;
  env.ctx = ctx;
  env.facade = pass_arena_facade(ctx->arena);
  env.channel = clux_context_get_allocator(ctx->engine);
  env.cur_entry = NULL;
  env.cur_fn = NULL;
  env.bailed = 0;
  if (!env.facade || !env.channel) {
    return NULL;
  }
  env.entries = create_vec(env.channel);
  if (!env.entries) {
    return NULL;
  }
  if (!closure_collect(&env, tree_in, NULL)) {
    delete_vec(&env.entries);
    if (!env.bailed) {
      clux_context_diag(
          ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    }
    return NULL;
  }
  if (vec_get_size(env.entries) == 0) {
    delete_vec(&env.entries);
    return tree_in; /* 无条目：identity（arena 链走销毁 next 路径） */
  }
  /* 尾部产品：全部 struct（条目序）先建，后全部 callee——callee 体
     克隆期嵌套条目的原位 var 替换经查表照常发生。 */
  int ok = 1;
  vec_t *structs = create_vec(env.channel);
  vec_t *callees = create_vec(env.channel);
  if (!structs || !callees) {
    ok = 0;
  }
  for (size_t idx = 0; ok && idx < vec_get_size(env.entries); idx++) {
    closure_entry_t *entry = (closure_entry_t *)vec_get(env.entries, idx);
    node_t *product = entry ? closure_struct_synth(&env, entry) : NULL;
    if (!product || !vec_push(structs, product)) {
      ok = 0;
    }
  }
  for (size_t idx = 0; ok && idx < vec_get_size(env.entries); idx++) {
    closure_entry_t *entry = (closure_entry_t *)vec_get(env.entries, idx);
    node_t *product = entry ? closure_callee_synth(&env, entry) : NULL;
    if (!product || !vec_push(callees, product)) {
      ok = 0;
    }
  }
  node_t *out = ok ? closure_value(&env, tree_in) : NULL;
  if (out && node_get_kind(out) == CLUX_NODE_PROGRAM) {
    for (size_t idx = 0; idx < vec_get_size(structs); idx++) {
      program_node_add_stmt(out, (node_t *)vec_get(structs, idx));
    }
    for (size_t idx = 0; idx < vec_get_size(callees); idx++) {
      program_node_add_stmt(out, (node_t *)vec_get(callees, idx));
    }
  } else {
    out = NULL; /* 根形态异常按失败上交 verify/runner */
  }
  delete_vec(&structs);
  delete_vec(&callees);
  delete_vec(&env.entries);
  if (!out && !env.bailed) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
  }
  return out;
}

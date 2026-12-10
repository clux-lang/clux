#include "sema/pass_ctx.h"
#include "sema/pipeline.h"
#include "sema/sema.h"
#include "sema/sema_internal.h"
#include "core/location.h"
#include "engine/diag.h"
#include "parser/node.h"
#include "parser/node_binary.h"
#include "parser/node_builtin.h"
#include <string.h>

/* OUT/#out 编译期标注擦除趟（US202612080001 E-0，delta-design §2.6
   裁决）：out 修饰与 #out 是纯检查期标注——DFA（flowcheck）之后、输出
   之前整树擦除，检查后产物零 OUT/零 #out 残留（运行期零变化硬约束
   的编译期延伸）。擦除映射在 AST 层全收敛于两形态：
   1. 类型表达式 out 前缀节点（read_out 产物形态：BINARY + LEFT
      NULL + SYMBOL 'out' + RIGHT 操作数）→ 剥除，槽位由擦除后的
      操作数顶替——涵盖 var 声明 out T（OUT(T)→T）、*out T
      （PTR(OUT(T))→PTR(T)）、out *T（OUT(PTR(T))→PTR(T)）全形态
      （OUT 只经该节点进树，无需类型层反查）；
   2. #out(a) 内建（EXPR_BUILTIN + NAME 'out' + 单实参）→ 后缀
      a.&（BINARY：LEFT=实参、SYMBOL '.&'、RIGHT 缺失——closure_postfix
      同款形态）。#out 与 .& 运行期同构，双轨合法性（delta-spec
      5.17 场景 2）的形式化根基即本趟的擦除同构。
   其余节点纯克隆（closure_deep 协议：同 kind + 逐槽递归，NULL 槽保留
   下标——槽位结构即语义，克隆不改写）。带错免检放行（同 flowcheck：
   检查期错误免级联二次报错，输出门 sema_has_error 拦截产物）。 */

typedef struct {
  pipe_ctx_t *ctx;
  allocator_t *facade;
} eo_env_t;

/* out 前缀符号判定（expr_type.c sym_is_out 同款：符号语义由 loc
   指向的源码文本决定，按区间长度 + 文本比较——up_sym_is 模式）。 */
static int eo_sym_is_out(node_t *symbol) {
  if (!symbol) {
    return 0;
  }
  const location_t *loc = node_get_location(symbol);
  if (!loc || !loc->begin.offset || !loc->end.offset ||
      loc->end.offset < loc->begin.offset) {
    return 0;
  }
  size_t len = (size_t)(loc->end.offset - loc->begin.offset);
  return len == 3 && memcmp(loc->begin.offset, "out", 3) == 0;
}

static int eo_is_out_prefix(node_t *expr) {
  return expr && node_get_kind(expr) == CLUX_NODE_EXPR_BINARY &&
         binary_node_get_left(expr) == NULL &&
         eo_sym_is_out(binary_node_get_symbol(expr));
}

/* #out(a)（5.17.1 规则 12）：NAME 叶文本 'out' + 单实参（parser 沿
   #take/#len 协议产 EXPR_BUILTIN；location_is 判定与 flowcheck/builtin.c
   消费端一致）。 */
static int eo_is_out_builtin(node_t *node) {
  return node && node_get_kind(node) == CLUX_NODE_EXPR_BUILTIN &&
         builtin_node_get_arg_count(node) == 1 &&
         location_is(node_get_location(builtin_node_get_name(node)), "out");
}

/* 合成文本叶：文本投 sema mount_arena（兜底本 pass arena）——树上
   loc 偏移指向的文本须跨 pass 存活至输出期（closure_text_node 同款协议）
   + synthetic 标记。 */
static node_t *
eo_text_leaf(eo_env_t *env, const char *text, const location_t *ref) {
  size_t len = strlen(text);
  pass_arena_t *text_arena = (env->ctx->sema && env->ctx->sema->mount_arena)
                                 ? env->ctx->sema->mount_arena
                                 : env->ctx->arena;
  char *owned = (char *)pass_arena_alloc(text_arena, len + 1);
  if (!owned) {
    return NULL;
  }
  memcpy(owned, text, len + 1);
  node_t *node = create_node(env->facade, CLUX_NODE_SYMBOL);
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

static node_t *eo_erase(eo_env_t *env, node_t *src) {
  if (!src) {
    return NULL;
  }
  /* 映射 1：out 前缀剥除——操作数顶替槽位（嵌套 out 前缀链经递归
     自然收敛；叠加形态 out out T 已被 parser 拒绝，防御性递归无害）。 */
  if (eo_is_out_prefix(src)) {
    return eo_erase(env, binary_node_get_right(src));
  }
  /* 映射 2：#out(a) → a.&——实参保持原形态（名字叶/成员访问均可作
     后缀基座），loc 取实参（closure_postfix 同款：范围以基座为准）。 */
  if (eo_is_out_builtin(src)) {
    node_t *arg = eo_erase(env, builtin_node_get_arg(src, 0));
    if (!arg) {
      return NULL;
    }
    node_t *postfix = create_binary_node(env->facade);
    if (!postfix) {
      return NULL;
    }
    node_set_location(postfix, node_get_location(arg));
    binary_node_set_left(postfix, arg);
    binary_node_set_symbol(postfix,
                           eo_text_leaf(env, ".&", node_get_location(src)));
    if (!binary_node_get_symbol(postfix)) {
      return NULL;
    }
    return postfix;
  }
  /* 纯克隆：同 kind + loc + 逐槽递归，NULL 槽保留下标。 */
  node_t *out = create_node(env->facade, node_get_kind(src));
  if (!out) {
    return NULL;
  }
  node_set_location(out, node_get_location(src));
  vec_t *children = node_get_children(src);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    node_t *child = (node_t *)vec_get(children, idx);
    if (!child) {
      node_add_child(out, NULL);
      continue;
    }
    node_t *clone = eo_erase(env, child);
    if (!clone) {
      return NULL;
    }
    node_add_child(out, clone);
  }
  return out;
}

node_t *pass_erase_out(pipe_ctx_t *ctx, node_t *tree_in) {
  if (!ctx || !ctx->arena || !ctx->engine || !tree_in) {
    return NULL;
  }
  /* 带错免检放行（同 flowcheck：上游诊断残留不放大为二次噪声；输出门
     sema_has_error 拦截产物）。 */
  if (clux_context_diag_has_error(ctx->engine)) {
    return tree_in;
  }
  if (node_get_kind(tree_in) != CLUX_NODE_PROGRAM) {
    clux_context_diag(ctx->engine,
                      CLUX_DIAG_ERROR,
                      node_get_location(tree_in),
                      "erase_out requires a program node");
    return NULL;
  }
  eo_env_t env;
  env.ctx = ctx;
  env.facade = pass_arena_facade(ctx->arena);
  if (!env.facade) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return NULL;
  }
  node_t *out = eo_erase(&env, tree_in);
  if (!out) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return NULL;
  }
  return out;
}

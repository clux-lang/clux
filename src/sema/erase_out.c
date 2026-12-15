#include "sema/pass_ctx.h"
#include "sema/pipeline.h"
#include "sema/sema.h"
#include "sema/sema_internal.h"
#include "core/location.h"
#include "engine/diag.h"
#include "parser/node.h"
#include "parser/node_binary.h"
#include "parser/node_stmt_expr.h"
#include <string.h>

/* OUT 编译期标注擦除趟（US202612080001 E-0 → US202612150001 M1-2
   收窄）：out 修饰是纯检查期标注——DFA（flowcheck）之后、输出之前
   整树擦除，检查后产物零 out 残留（运行期零变化硬约束的编译期延伸）。
   擦除映射在 AST 层收敛于一形态：
   1. 类型表达式 out 前缀节点（read_out 产物形态：BINARY + LEFT
      NULL + SYMBOL 'out' + RIGHT 操作数）→ 剥除，槽位由擦除后的
      操作数顶替——涵盖 var 声明 out T（OUT(T)→T）、*out T
      （PTR(OUT(T))→PTR(T)）全形态（out 只经该节点进树，无需类型层
      反查）。
   #out 内建已删除（US202612150001 R3）：原 #out(a)→a.& 映射随内建
   消失，语法节点不复存在（无映射）。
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

/* M3-1 死析构剪除（US202612150001 规则 13）：flowcheck（15, IN_PLACE）
   已把目标全路径从未初始化的 hoist 块尾 dispose 调用 CALL 节点记入
   sema->dead_disposes；本层（16, REBUILD）克隆 STMT_BLOCK 时对每个
   STMT_EXPR 子语句取其 expr 指针与表做指针比对，命中即跳过——
   `var x: T = undefined;` 从未赋值离场不析构。语句列表位置无关语义，
   剪除子语句安全；两 pass 之间无其他 pass，节点指针稳定有效。 */
static int eo_is_dead_dispose(eo_env_t *env, node_t *expr) {
  if (!expr) {
    return 0;
  }
  vec_t *dead = env->ctx->sema->dead_disposes;
  size_t size = vec_get_size(dead);
  for (size_t idx = 0; idx < size; idx++) {
    if ((node_t *)vec_get(dead, idx) == expr) {
      return 1;
    }
  }
  return 0;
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
    /* M3-1 规则 13：死析构子语句剪除（仅 STMT_BLOCK 内的 STMT_EXPR，
       其余结构槽位即语义，不走此过滤）。 */
    if (node_get_kind(src) == CLUX_NODE_STMT_BLOCK &&
        node_get_kind(child) == CLUX_NODE_STMT_EXPR &&
        eo_is_dead_dispose(env, stmt_expr_node_get_expr(child))) {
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

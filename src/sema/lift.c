/* lift lift（US202611280001 T8，delta-design 2.10/2.11、delta-spec
   5.12/5.15/6.7）：局部提升 + mangling——纯代码生成形态变换（emit
   产物 C 形态要求模块级无嵌套声明）。可见性语义已被 L 批废除（名字
   解析在语义期 按源码序定型），本 pass 不再影响解析，只搬
   形态：
   - 提升：函数体内（含模块级 struct 方法体）的类型声明（struct/
     union/enum/bitfield/interface/type）与残留 STMT_FUNC（closure shape
     外：形参缺类型/泛型/export/comptime/装饰器/无体等）孤立移动到
     PROGRAM children 末尾（先序，追加在 closure 产品之后）；struct 方法
     （STRUCT_MEMBERS 直接子级）归 method，本 pass 不动；
   - mangling：提升项用户名与模块级既有名或先前提升项撞名时，定夺
     fixpoint 表展示名 `原名$N`（pass_synth_name，lift 独立计数域，
     delta-design 2.6）；树上 id 叶零改写、调用点零改写（5.15 规则
     5：提升是孤立移动，只改表内 display_name）；原名自 $f$N id 叶
     经 fixpoint 结构化路径键尾段反解（挂载期 name 叶已换成 id 叶，
     原文本不在树上）；
   - 表外条目（mount 未登记的类型、未挂载的函数）display 无处定夺，
     展示名与原名天然一致，精确消歧与输出期 var/callee 同 id 消歧
     一并归 T11 收口；类型按 id+出现序（nth）定夺是 best-effort
     （登记序 = 兜底使用序，与提升声明序在多次登记场景可能错位）。
   原地变换（out == tree_in）：树仍归上游 arena，runner 走 identity
   移交路径；本 pass arena 仅承载收集 scratch（vec/条目），随 return
   后 runner 销毁批量释放。 */
#include "sema/pass_ctx.h"

#include <string.h>

#include "parser/node.h"
#include "parser/node_bitfield_decl.h"
#include "parser/node_enum_decl.h"
#include "parser/node_func_decl.h"
#include "parser/node_interface_decl.h"
#include "parser/node_program.h"
#include "parser/node_stmt_bitfield.h"
#include "parser/node_stmt_enum.h"
#include "parser/node_stmt_func.h"
#include "parser/node_stmt_interface.h"
#include "parser/node_stmt_struct.h"
#include "parser/node_stmt_type.h"
#include "parser/node_stmt_union.h"
#include "parser/node_stmt_var.h"
#include "parser/node_struct_decl.h"
#include "parser/node_union.h"
#include "sema/fixpoint.h"
#include "sema/sema_internal.h"

typedef struct {
  node_t *stmt; /* 被提升声明（STMT_FUNC/类型声明语句） */
  vec_t *owner; /* 摘除容器：原父节点 children vec */
  size_t idx;   /* 在 owner 中的下标（先序收集升序，倒序 erase） */
} lift_item_t;

typedef struct {
  pipe_ctx_t *ctx;
  allocator_t *facade;  /* pass arena 门面：items vec 持有 */
  allocator_t *channel; /* engine allocator：名字叶临时文本 */
  sema_fixpoint_t *fp;
  vec_t *items; /* lift_item_t*（先序） */
} lift_env_t;

static int lift_is_name_form(node_t *node) {
  return node && vec_get_size(node_get_children(node)) == 0 &&
         (node_get_kind(node) == CLUX_NODE_SYMBOL ||
          node_get_kind(node) == CLUX_NODE_LITERAL_IDENTIFIER);
}

static char *lift_leaf_text(lift_env_t *env, node_t *leaf) {
  return location_get(node_get_location(leaf), env->channel);
}

static void lift_text_free(lift_env_t *env, char **text) {
  allocator_free(env->channel, (void **)text);
}

/* 六种局部类型声明（verify 契约与收集器共用判定）。 */
static int lift_is_type_decl(node_kind_t kind) {
  return kind == CLUX_NODE_STMT_STRUCT || kind == CLUX_NODE_STMT_UNION ||
         kind == CLUX_NODE_STMT_ENUM || kind == CLUX_NODE_STMT_BITFIELD ||
         kind == CLUX_NODE_STMT_INTERFACE || kind == CLUX_NODE_STMT_TYPE;
}

/* 声明语句 → 声明名节点（模块级名收集、提升项定夺共用）。 */
static node_t *lift_stmt_name_node(node_t *stmt) {
  switch (node_get_kind(stmt)) {
  case CLUX_NODE_STMT_TYPE:
    return stmt_type_node_get_name(stmt);
  case CLUX_NODE_STMT_FUNC: {
    node_t *decl = stmt_func_node_get_func_decl(stmt);
    return decl ? func_decl_node_get_name(decl) : NULL;
  }
  case CLUX_NODE_STMT_STRUCT: {
    node_t *decl = stmt_struct_node_get_struct_decl(stmt);
    return decl ? struct_decl_node_get_name(decl) : NULL;
  }
  case CLUX_NODE_STMT_UNION: {
    node_t *decl = stmt_union_node_get_union_decl(stmt);
    return decl ? union_node_get_name(decl) : NULL;
  }
  case CLUX_NODE_STMT_ENUM: {
    node_t *decl = stmt_enum_node_get_enum_decl(stmt);
    return decl ? enum_decl_node_get_name(decl) : NULL;
  }
  case CLUX_NODE_STMT_BITFIELD: {
    node_t *decl = stmt_bitfield_node_get_bitfield_decl(stmt);
    return decl ? bitfield_decl_node_get_name(decl) : NULL;
  }
  case CLUX_NODE_STMT_INTERFACE: {
    node_t *decl = stmt_interface_node_get_interface_decl(stmt);
    return decl ? interface_decl_node_get_name(decl) : NULL;
  }
  default:
    return NULL;
  }
}

static int lift_collect(
    lift_env_t *env, node_t *node, node_t *parent, size_t idx, int in_func) {
  if (!node) {
    return 0;
  }
  node_kind_t kind = node_get_kind(node);
  int lifted = 0;
  if (in_func && (kind == CLUX_NODE_STMT_FUNC || lift_is_type_decl(kind))) {
    lift_item_t *item = pass_arena_alloc(env->ctx->arena, sizeof(lift_item_t));
    if (!item) {
      return -1;
    }
    item->stmt = node;
    item->owner = node_get_children(parent);
    item->idx = idx;
    if (!vec_push(env->items, item)) {
      return -1;
    }
    lifted = 1;
  }
  if (lifted && lift_is_type_decl(kind)) {
    return 0; /* 类型声明整体孤立移动：体内（字段/方法）随之走，不内扫 */
  }
  /* STMT_FUNC 提升后仍递归：体内嵌套声明独立收集（各自摘挂）。模块级
     声明照常递归——方法体内（in_func=1）的局部声明也在提升面。 */
  int child_in_func = in_func || kind == CLUX_NODE_STMT_FUNC;
  vec_t *children = node_get_children(node);
  for (size_t c = 0; c < vec_get_size(children); c++) {
    if (lift_collect(
            env, (node_t *)vec_get(children, c), node, c, child_in_func) != 0) {
      return -1;
    }
  }
  return 0;
}

static int lift_name_in_use(vec_t *used, const char *name) {
  for (size_t idx = 0; idx < vec_get_size(used); idx++) {
    if (strcmp((const char *)vec_get(used, idx), name) == 0) {
      return 1;
    }
  }
  return 0;
}

/* 模块级既有名收集（提升项 mangling 的冲突域基线，须在摘除/追加前
   调用——只含原有模块级名）：用户源码名（$ 合成名/内部 id 不占用户
   域；var 名亦占 C 全局命名空间）。文本入 pass arena（used 表生命
   周期 = 本 pass）。 */
static int
lift_collect_module_names(lift_env_t *env, node_t *program, vec_t *used) {
  vec_t *children = node_get_children(program);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    node_t *stmt = (node_t *)vec_get(children, idx);
    if (!stmt) {
      continue;
    }
    node_t *name = node_get_kind(stmt) == CLUX_NODE_STMT_VAR
                       ? stmt_var_node_get_name(stmt)
                       : lift_stmt_name_node(stmt);
    if (!name || !lift_is_name_form(name)) {
      continue;
    }
    char *text = lift_leaf_text(env, name);
    if (!text) {
      return -1;
    }
    /* 挂载函数名叶是 $f$N 内部 id：经结构化键尾段反解用户原名（lift 提
       升项与模块级函数同名冲突的判定面）。其余合成名不占用户域。 */
    char *origin = text;
    if (strchr(text, '$') != NULL) {
      sema_fixpoint_func_t *entry = sema_fixpoint_find_func(env->fp, text);
      const char *dot = entry ? strrchr(entry->key, '.') : NULL;
      const char *tail = dot ? dot + 1 : (entry ? entry->key : NULL);
      if (tail && strchr(tail, '$') == NULL) {
        origin = pass_arena_alloc(env->ctx->arena, strlen(tail) + 1);
        if (origin) {
          strcpy(origin, tail);
        }
      }
    }
    if (origin && strchr(origin, '$') == NULL &&
        !lift_name_in_use(used, origin)) {
      size_t len = strlen(origin);
      char *owned = pass_arena_alloc(env->ctx->arena, len + 1);
      if (!owned) {
        lift_text_free(env, &text);
        return -1;
      }
      memcpy(owned, origin, len + 1);
      if (!vec_push(used, owned)) {
        lift_text_free(env, &text);
        return -1;
      }
    }
    lift_text_free(env, &text);
  }
  return 0;
}

/* 提升项展示名定夺：冲突项写 fixpoint 表（树上零改写）。
   - 函数：$f$N id 叶直接以叶文本定夺（id 唯一）；未挂载函数（叶文本
     为原文，无表条目）无处定夺——展示名与原名一致，归 T11；
   - 类型：id = 原名，同名多条目按出现序（nth）定夺（best-effort）。
   used 逐项追加（冲突者追加 mangled 名），供后续项冲突判定。 */
static int lift_decide_displays(lift_env_t *env, vec_t *used) {
  for (size_t idx = 0; idx < vec_get_size(env->items); idx++) {
    lift_item_t *item = (lift_item_t *)vec_get(env->items, idx);
    node_t *name = lift_stmt_name_node(item->stmt);
    if (!name || !lift_is_name_form(name)) {
      continue; /* 无名声明：无可消歧面 */
    }
    char *leaf = lift_leaf_text(env, name);
    if (!leaf) {
      return -1;
    }
    const char *final_name = NULL;
    int is_func = node_get_kind(item->stmt) == CLUX_NODE_STMT_FUNC;
    if (strchr(leaf, '$') != NULL) {
      /* 合成名/内部 id：$f$N 经结构化键尾段反解原名；其余合成名
         （$defer$N 等）不占用户域、展示名自明，跳过。 */
      sema_fixpoint_func_t *entry = sema_fixpoint_find_func(env->fp, leaf);
      const char *dot = entry ? strrchr(entry->key, '.') : NULL;
      const char *origin = dot ? dot + 1 : (entry ? entry->key : NULL);
      if (!origin) {
        lift_text_free(env, &leaf);
        continue;
      }
      char *owned = pass_arena_alloc(env->ctx->arena, strlen(origin) + 1);
      if (!owned) {
        lift_text_free(env, &leaf);
        return -1;
      }
      strcpy(owned, origin);
      if (lift_name_in_use(used, owned)) {
        char *mangled = pass_synth_name(env->ctx, owned);
        if (!mangled || sema_fixpoint_set_display(env->fp, leaf, mangled)) {
          /* 表外定夺失败：展示名回退原名语义，消歧归 T11。 */
        }
        final_name = mangled ? mangled : owned;
      } else {
        final_name = owned;
      }
    } else {
      /* 用户原文：函数未挂载（无表条目）时定夺落空即回退原名语义；
         类型按 id+同名出现序定夺（计数含已处理提升项）。 */
      if (lift_name_in_use(used, leaf)) {
        char *mangled = pass_synth_name(env->ctx, leaf);
        int settled = 0;
        if (is_func) {
          settled = sema_fixpoint_set_display(env->fp, leaf, mangled) == 0;
        } else {
          size_t nth = 0;
          for (size_t p = 0; p < idx; p++) {
            lift_item_t *prev = (lift_item_t *)vec_get(env->items, p);
            node_t *prev_name = lift_stmt_name_node(prev->stmt);
            if (prev_name && lift_is_name_form(prev_name)) {
              char *prev_text = lift_leaf_text(env, prev_name);
              if (prev_text) {
                int same = strcmp(prev_text, leaf) == 0;
                lift_text_free(env, &prev_text);
                if (same) {
                  nth++;
                }
              }
            }
          }
          settled = sema_fixpoint_set_type_display_nth(
                        env->fp, leaf, nth, mangled) == 0;
        }
        (void)settled; /* 表外条目：定夺落空，消歧归 T11 */
        final_name = mangled ? mangled : leaf;
      } else {
        final_name = leaf;
      }
    }
    if (final_name && !lift_name_in_use(used, final_name)) {
      size_t len = strlen(final_name);
      char *owned = pass_arena_alloc(env->ctx->arena, len + 1);
      if (!owned) {
        lift_text_free(env, &leaf);
        return -1;
      }
      memcpy(owned, final_name, len + 1);
      if (!vec_push(used, owned)) {
        lift_text_free(env, &leaf);
        return -1;
      }
    }
    lift_text_free(env, &leaf);
  }
  return 0;
}

node_t *pass_lift(pipe_ctx_t *ctx, node_t *tree_in) {
  if (!ctx || !ctx->arena || !ctx->engine || !ctx->sema || !tree_in) {
    return NULL;
  }
  lift_env_t env;
  env.ctx = ctx;
  env.facade = pass_arena_facade(ctx->arena);
  env.channel = clux_context_get_allocator(ctx->engine);
  env.fp = &ctx->sema->fixpoint;
  if (!env.facade || !env.channel) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return NULL;
  }
  env.items = create_vec(env.facade);
  if (!env.items) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return NULL;
  }
  /* 收集（先序）：PROGRAM children 视作模块级（in_func=0），函数体与
     方法体切换 in_func=1；收集项记 owner+idx，先序内同 owner idx 升序
     → 全表倒序 erase 天然按下标降序，无位移错位。 */
  vec_t *prog = node_get_children(tree_in);
  for (size_t idx = 0; idx < vec_get_size(prog); idx++) {
    if (lift_collect(&env, (node_t *)vec_get(prog, idx), tree_in, idx, 0) !=
        0) {
      clux_context_diag(
          ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
      return NULL;
    }
  }
  if (vec_get_size(env.items) == 0) {
    return tree_in; /* 无提升面：identity */
  }
  /* mangling 冲突域基线：模块级既有用户名（须在摘除/追加前收集——
     追加后 PROGRAM 尾已含提升项自身，会把同名首项误判冲突）。
     冲突域 = 模块级既有用户名 + 先前提升项最终名；冲突者定夺
     display `原名$N`（lift 独立计数域），树上零改写。 */
  vec_t *used = create_vec(env.facade);
  if (!used || lift_collect_module_names(&env, tree_in, used) != 0) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return NULL;
  }
  /* 孤立移动：倒序摘除（先序内同 owner idx 升序 → 全表倒序即下标
     降序，无位移错位），先序追加 PROGRAM 末尾（紧随 closure 产品之后，
     确定性序）。parent 由 node_add_child 重挂。 */
  for (size_t idx = vec_get_size(env.items); idx-- > 0;) {
    lift_item_t *item = (lift_item_t *)vec_get(env.items, idx);
    vec_erase(item->owner, item->idx);
  }
  for (size_t idx = 0; idx < vec_get_size(env.items); idx++) {
    lift_item_t *item = (lift_item_t *)vec_get(env.items, idx);
    program_node_add_stmt(tree_in, item->stmt);
  }
  if (lift_decide_displays(&env, used) != 0) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return NULL;
  }
  return tree_in;
}

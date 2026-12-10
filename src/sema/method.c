/* method method（US202611280001 T9，delta-design 2.1/2.11、delta-spec
   5.15/6.7）：struct/class 方法全局化——纯搬运。成员方法调用的解析
   固化已前移至语义期收尾挂载器（T9 路线 A：mount 期 typecheck 类型表
   对原树有效，s.m(args) 固化为 方法$fid(receiver, args)；克隆链交替
   后 method 输入的类型锚点全失效，本 pass 无语境可判），本 pass 只搬形
   态：
   - 搬运：STMT_STRUCT 的 STRUCT_MEMBERS 直接子级 STMT_FUNC、
     STMT_CLASS 的 CLASS_MEMBER 包装内 STMT_FUNC（批 3：class 退化
     为 struct+方法，2026-12-07 裁决——连壳摘除，装饰器/PUB 随壳丢
     弃，id 已挂 $f$N 承载唯一性）摘除、先序追加 PROGRAM children
     末尾（lift 提升产品之后）；装饰器随 STMT_FUNC 整体走；lift 之后
     模块级已无局部 struct/class，顶层扫描即全覆盖（方法体内的方
     法体闭包/局部声明归 closure/lift 已处理形态）；
   - display 定夺：方法全局化后与模块级自由函数同域，展示名带类型
     限定 `S$m`（中缀 $，名字合成三分法）——挂在 fixpoint 条目
     （树上 $f$N id 叶零改写）；与模块级既有用户名（含 lift 提升项
     最终名）撞名时走 pass_synth_name（method 独立计数域）mangling；
     未挂载方法（无表条目：无体壳/表外合成名）无处定夺，展示名与
     原名语义一致，精确消歧归 T11 输出期收口。
   方法挂载键已带类型限定（mount 帧 prefix=类型名，"S.m"/"C.m"），
   跨类型同名方法天然不同 id/条目。原地变换（out == tree_in）：树仍
   归上游 arena，runner 走 identity 移交路径；本 pass arena 仅承载
   收集 scratch。 */
#include "sema/pass_ctx.h"

#include <stdio.h>
#include <string.h>

#include "parser/node_bitfield_decl.h"
#include "parser/node_class_decl.h"
#include "parser/node_class_member.h"
#include "parser/node_enum_decl.h"
#include "parser/node_func_decl.h"
#include "parser/node_interface_decl.h"
#include "parser/node_program.h"
#include "parser/node_stmt_bitfield.h"
#include "parser/node_stmt_enum.h"
#include "parser/node_stmt_class.h"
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
  node_t *stmt; /* 被搬运方法（STMT_FUNC；class 情形经 CLASS_MEMBER 解壳） */
  vec_t *owner; /* 摘除容器：STRUCT_MEMBERS / CLASS_MEMBERS children vec */
  size_t idx; /* 摘除槽在 owner 中的下标（struct=STMT_FUNC 位；class=包装位） */
} method_item_t;

typedef struct {
  pipe_ctx_t *ctx;
  allocator_t *facade;  /* pass arena 门面：items vec 持有 */
  allocator_t *channel; /* engine allocator：名字叶临时文本 */
  sema_fixpoint_t *fp;
  vec_t *items; /* method_item_t*（先序：struct 声明序 → 成员序） */
} method_env_t;

static char *method_leaf_text(method_env_t *env, node_t *leaf) {
  return location_get(node_get_location(leaf), env->channel);
}

static void method_text_free(method_env_t *env, char **text) {
  allocator_free(env->channel, (void **)text);
}

/* 名字形态：无孩子 SYMBOL / LITERAL_IDENTIFIER 叶。 */
static int method_is_name_form(node_t *node) {
  return node && vec_get_size(node_get_children(node)) == 0 &&
         (node_get_kind(node) == CLUX_NODE_SYMBOL ||
          node_get_kind(node) == CLUX_NODE_LITERAL_IDENTIFIER);
}

static int method_name_in_use(vec_t *used, const char *name) {
  for (size_t idx = 0; idx < vec_get_size(used); idx++) {
    if (strcmp((const char *)vec_get(used, idx), name) == 0) {
      return 1;
    }
  }
  return 0;
}

/* 语句 → 声明名节点（模块级名收集、display 定夺共用）。 */
static node_t *method_stmt_name_node(node_t *stmt) {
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

/* 模块级既有名收集（display mangling 冲突域基线，须在摘除/追加前调
   用；lift lift_collect_module_names 同款语义）：用户源码名（$ 合成名/
   内部 id 不占用户域；var 名占 C 全局命名空间）。$f$N id 叶经结构
   化键尾段反解用户原名。文本入 pass arena。 */
static int
method_collect_module_names(method_env_t *env, node_t *program, vec_t *used) {
  for (size_t idx = 0; idx < vec_get_size(node_get_children(program)); idx++) {
    node_t *stmt = (node_t *)vec_get(node_get_children(program), idx);
    if (!stmt) {
      continue;
    }
    node_t *name = node_get_kind(stmt) == CLUX_NODE_STMT_VAR
                       ? stmt_var_node_get_name(stmt)
                       : method_stmt_name_node(stmt);
    if (!name || !method_is_name_form(name)) {
      continue;
    }
    char *text = method_leaf_text(env, name);
    if (!text) {
      return -1;
    }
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
        !method_name_in_use(used, origin)) {
      size_t len = strlen(origin);
      char *owned = pass_arena_alloc(env->ctx->arena, len + 1);
      if (!owned) {
        method_text_free(env, &text);
        return -1;
      }
      memcpy(owned, origin, len + 1);
      if (!vec_push(used, owned)) {
        method_text_free(env, &text);
        return -1;
      }
    }
    method_text_free(env, &text);
  }
  return 0;
}

/* 方法 display 定夺：结构化键 "S.m"（可能多层，方法段 = 末段）→
   展示名 `S$m`（类型限定 + 中缀 $）；撞 used 走 method 独立计数域
   mangling（`S$m$N`）。无 '$' / 表无条目 / 键无 '.'（不可达，防御）
   均跳过——展示名与原名语义一致，归 T11。used 逐项追加。 */
static int method_decide_displays(method_env_t *env, vec_t *used) {
  for (size_t idx = 0; idx < vec_get_size(env->items); idx++) {
    method_item_t *item = (method_item_t *)vec_get(env->items, idx);
    node_t *decl = stmt_func_node_get_func_decl(item->stmt);
    node_t *name = decl ? func_decl_node_get_name(decl) : NULL;
    if (!name || !method_is_name_form(name)) {
      continue;
    }
    char *leaf = method_leaf_text(env, name);
    if (!leaf) {
      return -1;
    }
    sema_fixpoint_func_t *entry = strchr(leaf, '$') != NULL
                                      ? sema_fixpoint_find_func(env->fp, leaf)
                                      : NULL;
    if (!entry || !strchr(entry->key, '.')) {
      method_text_free(env, &leaf);
      continue; /* 未挂载方法：定夺落空，消歧归 T11 */
    }
    const char *dot = strrchr(entry->key, '.');
    size_t head_len = (size_t)(dot - entry->key);
    const char *tail = dot + 1;
    if (!head_len || !*tail) {
      method_text_free(env, &leaf);
      continue;
    }
    size_t base_len = head_len + 1 + strlen(tail);
    char *base = pass_arena_alloc(env->ctx->arena, base_len + 1);
    if (!base) {
      method_text_free(env, &leaf);
      return -1;
    }
    snprintf(base, base_len + 1, "%.*s$%s", (int)head_len, entry->key, tail);
    const char *final_name = base;
    if (method_name_in_use(used, base)) {
      char *mangled = pass_synth_name(env->ctx, base);
      if (mangled && sema_fixpoint_set_display(env->fp, leaf, mangled) == 0) {
        final_name = mangled;
      }
    } else {
      (void)sema_fixpoint_set_display(env->fp, leaf, base);
    }
    if (!method_name_in_use(used, final_name)) {
      size_t len = strlen(final_name);
      char *owned = pass_arena_alloc(env->ctx->arena, len + 1);
      if (!owned) {
        method_text_free(env, &leaf);
        return -1;
      }
      memcpy(owned, final_name, len + 1);
      if (!vec_push(used, owned)) {
        method_text_free(env, &leaf);
        return -1;
      }
    }
    method_text_free(env, &leaf);
  }
  return 0;
}

node_t *pass_method(pipe_ctx_t *ctx, node_t *tree_in) {
  if (!ctx || !ctx->arena || !ctx->engine || !ctx->sema || !tree_in) {
    return NULL;
  }
  method_env_t env;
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
  /* 收集（先序）：PROGRAM 直系 STMT_STRUCT 的 STRUCT_MEMBERS 直接子
     级 STMT_FUNC、STMT_CLASS 的 CLASS_MEMBER 包装内 STMT_FUNC（批 3：
     class 解壳——item->stmt=内层方法，摘除槽=包装位）；装饰器/泛型/
     无体壳一并搬运（纯形态变换，class 的 pub/包装装饰器随壳丢弃）；
     记 owner+idx，同 owner idx 升序 → 全表倒序 erase 无位移错位。
     lift 已把局部 struct/class 提升到模块级，顶层扫描即全覆盖。 */
  for (size_t s = 0; s < vec_get_size(node_get_children(tree_in)); s++) {
    node_t *stmt = (node_t *)vec_get(node_get_children(tree_in), s);
    if (!stmt) {
      continue;
    }
    node_t *decl = NULL;
    vec_t *members = NULL;
    int wraps = 0;
    switch (node_get_kind(stmt)) {
    case CLUX_NODE_STMT_STRUCT:
      decl = stmt_struct_node_get_struct_decl(stmt);
      wraps = 0;
      break;
    case CLUX_NODE_STMT_CLASS:
      decl = stmt_class_node_get_class_decl(stmt);
      wraps = 1;
      break;
    default:
      continue;
    }
    node_t *body = wraps ? (decl ? class_decl_node_get_body(decl) : NULL)
                         : (decl ? struct_decl_node_get_body(decl) : NULL);
    members = body ? node_get_children(body) : NULL;
    for (size_t idx = 0; members && idx < vec_get_size(members); idx++) {
      node_t *slot = (node_t *)vec_get(members, idx);
      if (!slot) {
        continue;
      }
      node_t *member = slot;
      if (wraps) {
        if (node_get_kind(slot) != CLUX_NODE_CLASS_MEMBER) {
          continue;
        }
        member = class_member_node_get_member(slot);
      }
      if (!member || node_get_kind(member) != CLUX_NODE_STMT_FUNC) {
        continue;
      }
      /* 导出传递性（cbe M2-3 D5）：宿主 struct/class export 槽非空则
         继承到搬出的 STMT_FUNC——方法 parent 变 PROGRAM 后 cbe 无从
         回查宿主，传递须在搬运点落槽。共享 SYMBOL 节点安全：槽位
         覆盖式赋值仅设 parent 指针，树归 arena 整体销毁。 */
      node_t *host_export = wraps ? stmt_class_node_get_export(stmt)
                                  : stmt_struct_node_get_export(stmt);
      if (host_export) {
        stmt_func_node_set_export(member, host_export);
      }
      method_item_t *item = pass_arena_alloc(ctx->arena, sizeof(method_item_t));
      if (!item) {
        clux_context_diag(
            ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
        return NULL;
      }
      item->stmt = member;
      item->owner = members;
      item->idx = idx;
      if (!vec_push(env.items, item)) {
        clux_context_diag(
            ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
        return NULL;
      }
    }
  }
  if (vec_get_size(env.items) == 0) {
    return tree_in; /* 无方法面：identity */
  }
  /* mangling 冲突域基线：模块级既有用户名（须在摘除/追加前收集，
     lift 同理）。冲突域 = 模块级既有用户名 + 先前方法最终名。 */
  vec_t *used = create_vec(env.facade);
  if (!used || method_collect_module_names(&env, tree_in, used) != 0) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return NULL;
  }
  /* 孤立移动：倒序摘除 + 先序追加 PROGRAM 末尾（确定性序，紧随 lift
     提升产品之后）。parent 由 program_node_add_stmt 重挂。 */
  for (size_t idx = vec_get_size(env.items); idx-- > 0;) {
    method_item_t *item = (method_item_t *)vec_get(env.items, idx);
    vec_erase(item->owner, item->idx);
  }
  for (size_t idx = 0; idx < vec_get_size(env.items); idx++) {
    method_item_t *item = (method_item_t *)vec_get(env.items, idx);
    program_node_add_stmt(tree_in, item->stmt);
  }
  if (method_decide_displays(&env, used) != 0) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return NULL;
  }
  return tree_in;
}

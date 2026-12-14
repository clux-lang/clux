#include "sema/pass_ctx.h"
#include "sema/pipeline.h"
#include "sema/sema.h"
#include "sema/sema_internal.h"
#include "core/location.h"
#include "engine/diag.h"
#include "parser/node.h"
#include "parser/node_class_decl.h"
#include "parser/node_class_member.h"
#include "parser/node_struct_decl.h"
#include "parser/node_struct_member.h"
#include "parser/node_stmt_class.h"
#include "parser/node_stmt_struct.h"
#include <string.h>

/* class 退化转写趟（#547 class 纯化单批，2026-12-14 裁决链）：class
   是纯 sema 侧概念——本趟前 N4 已把方法搬离（method 出口 STRUCT_MEMBERS
   内无 STMT_FUNC）、classflat 已把成员平铺，树上 class 形态只剩"壳"：
   ①STMT_CLASS{EXPR_CLASS_DECL} 语句壳（kind + DECL 六槽布局差）；②
   CLASS_MEMBERS/CLASS_MEMBER 成员包装（pub 元数据随壳丢弃——cbe 无
   字段级可见性消费，可见性在类型级 export）。本趟固化后（AST 固化/
   comptime/泛型实例化/exec-1 CTFE 全部结束）做机械性语法糖转写：
   STMT_CLASS → STMT_STRUCT 逐槽重建（EXTENDS 槽位移使五/六槽布局不可
   只改 kind，访问器按 vec 下标取槽）、BODY 重建 STRUCT_MEMBERS 逐成员
   解壳（仅 FIELD 应存活，N4 后残留即 internal error）、KEYWORD 合成
   "struct" 文本叶。转写后 cbe 消费面零 class 可见（engine
   CLUX_TYPE_CLASS/vtable/三表永续保留供 exec-1 求值，批 D 撤销裁决）。
   其余节点纯克隆（erase_out 同款协议：同 kind + loc + 逐槽递归，NULL
   槽保留下标）。带错免检放行（同 flowcheck：输出门 sema_has_error
   拦截产物）。泛型 class 模板原式照转（转写后为 STMT_STRUCT 形态，
   cbe 双层跳过判据同构——tr_is_generic_type_decl 不依赖壳 kind）。 */

typedef struct {
  pipe_ctx_t *ctx;
  allocator_t *facade;
} cd_env_t;

/* 合成文本叶：文本投 sema mount_arena（兜底本 pass arena）——树上
   loc 偏移指向的文本须跨 pass 存活至输出期（eo_text_leaf 同款协议）
   + synthetic 标记。 */
static node_t *
cd_text_leaf(cd_env_t *env, const char *text, const location_t *ref) {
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

static node_t *cd_erase(cd_env_t *env, node_t *src);

/* CLASS_MEMBERS 重建：逐成员解壳 CLASS_MEMBER（pub 元数据随壳丢弃），
   FIELD 与 STRUCT_EMBED 放行——N4（method 趟表位 11）已把 STMT_METHOD
   连壳摘除；`...T;` 嵌入成员 AST 原样保留至输出（exec 按类型求值展开，
   struct 宿主同款存活面），转写后与 struct 宿主同构。残留其他 kind 即
   管线违约，报 internal error 不静默丢弃。失败返回 NULL。 */
static node_t *cd_body(cd_env_t *env, node_t *members_src) {
  node_t *members = create_struct_members_node(env->facade);
  if (!members) {
    return NULL;
  }
  node_set_location(members, node_get_location(members_src));
  vec_t *children = node_get_children(members_src);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    node_t *wrap = (node_t *)vec_get(children, idx);
    if (!wrap || node_get_kind(wrap) != CLUX_NODE_CLASS_MEMBER) {
      clux_context_diag(env->ctx->engine,
                        CLUX_DIAG_ERROR,
                        wrap ? node_get_location(wrap)
                             : node_get_location(members_src),
                        "classdown internal error: unwrapped class member");
      return NULL;
    }
    node_t *member = class_member_node_get_member(wrap);
    node_kind_t kind = node_get_kind(member);
    if (kind != CLUX_NODE_FIELD && kind != CLUX_NODE_STRUCT_EMBED) {
      clux_context_diag(env->ctx->engine,
                        CLUX_DIAG_ERROR,
                        node_get_location(member),
                        "classdown internal error: class member survived "
                        "the method pass");
      return NULL;
    }
    node_t *field = cd_erase(env, member);
    if (!field) {
      return NULL;
    }
    struct_members_node_add_member(members, field);
  }
  return members;
}

static node_t *cd_erase(cd_env_t *env, node_t *src) {
  if (!src) {
    return NULL;
  }
  /* STMT_CLASS → STMT_STRUCT 逐槽重建（六槽 EXTENDS 位移，不可只改
     kind）：KEYWORD 合成 "struct" 叶、NAME/GENERICS/IMPLEMENTS 递归
     转写、BODY 解壳重建、EXPORT/装饰器原样转写保序。 */
  if (node_get_kind(src) == CLUX_NODE_STMT_CLASS) {
    node_t *decl = stmt_class_node_get_class_decl(src);
    if (!decl) {
      clux_context_diag(env->ctx->engine,
                        CLUX_DIAG_ERROR,
                        node_get_location(src),
                        "classdown internal error: class statement without "
                        "declaration");
      return NULL;
    }
    if (class_decl_node_get_extends(decl)) {
      clux_context_diag(env->ctx->engine,
                        CLUX_DIAG_ERROR,
                        node_get_location(class_decl_node_get_extends(decl)),
                        "class retains an extends clause after flattening");
      return NULL;
    }
    node_t *stmt = create_stmt_struct_node(env->facade);
    if (!stmt) {
      return NULL;
    }
    node_set_location(stmt, node_get_location(src));
    node_t *new_decl = create_struct_decl_node(env->facade);
    if (!new_decl) {
      return NULL;
    }
    node_set_location(new_decl, node_get_location(decl));
    node_t *keyword = cd_text_leaf(env, "struct", node_get_location(decl));
    if (!keyword) {
      return NULL;
    }
    struct_decl_node_set_keyword(new_decl, keyword);
    node_t *name = cd_erase(env, class_decl_node_get_name(decl));
    if (!name) {
      return NULL;
    }
    struct_decl_node_set_name(new_decl, name);
    node_t *generics = cd_erase(env, class_decl_node_get_generics(decl));
    if (!generics && class_decl_node_get_generics(decl)) {
      return NULL;
    }
    struct_decl_node_set_generics(new_decl, generics);
    node_t *implements = cd_erase(env, class_decl_node_get_implements(decl));
    if (!implements && class_decl_node_get_implements(decl)) {
      return NULL;
    }
    struct_decl_node_set_implements(new_decl, implements);
    node_t *body_src = class_decl_node_get_body(decl);
    node_t *body = NULL;
    if (body_src) {
      body = cd_body(env, body_src);
      if (!body) {
        return NULL;
      }
    }
    struct_decl_node_set_body(new_decl, body);
    stmt_struct_node_set_struct_decl(stmt, new_decl);
    node_t *export = cd_erase(env, stmt_class_node_get_export(src));
    if (!export && stmt_class_node_get_export(src)) {
      return NULL;
    }
    stmt_struct_node_set_export(stmt, export);
    for (size_t idx = 0; idx < stmt_class_node_get_decorator_count(src);
         idx++) {
      node_t *decorator =
          cd_erase(env, stmt_class_node_get_decorator(src, idx));
      if (!decorator) {
        return NULL;
      }
      stmt_struct_node_add_decorator(stmt, decorator);
    }
    return stmt;
  }
  /* EXPR_CLASS_DECL/CLASS_MEMBERS 独立出现（不经 STMT_CLASS 包装）：
     声明本体属 expression 层，理论仅经 STMT_CLASS 壳进树——独立出现
     即管线违约，快速失败不静默克隆（fail face 保持可见）。 */
  if (node_get_kind(src) == CLUX_NODE_EXPR_CLASS_DECL ||
      node_get_kind(src) == CLUX_NODE_CLASS_MEMBERS) {
    clux_context_diag(env->ctx->engine,
                      CLUX_DIAG_ERROR,
                      node_get_location(src),
                      "classdown internal error: unwrapped class construct");
    return NULL;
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
    node_t *clone = cd_erase(env, child);
    if (!clone) {
      return NULL;
    }
    node_add_child(out, clone);
  }
  return out;
}

node_t *pass_classdown(pipe_ctx_t *ctx, node_t *tree_in) {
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
                      "classdown requires a program node");
    return NULL;
  }
  cd_env_t env;
  env.ctx = ctx;
  env.facade = pass_arena_facade(ctx->arena);
  if (!env.facade) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return NULL;
  }
  node_t *out = cd_erase(&env, tree_in);
  if (!out) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return NULL;
  }
  return out;
}

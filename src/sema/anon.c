/* raii_anon.c（T2.3-c，表位 12，US202612090001 §2.7.4）：匿名构造
   具名化——PASS_IN_PLACE 单趟：预扫描 TYPE 槽 NULL 的 EXPR_CONSTRUCT
   → nonamed$N（1 起计数，收集序），输入树原位回填 TYPE 槽名字叶，
   合成 struct nonamed$N { ... } 追加 PROGRAM 末尾（产物 out == in.ast）。

   幂等性（lifecycle 趟复用本 scan 的双判定）：TYPE 槽已回填为
   nonamed$ 前缀名字叶的构造在复跑时按叶文本再收集（名字不变，
   anon->node 指向各自输入树构造节点，克隆期 lc_plan 反查用）；
   零收集 = 无匿名构造。anon struct 合成由本趟全量追加（consumed
   跳过逻辑仅 lifecycle 趟收尾——空壳删除走 R1 按名回溯）。 */
#include "sema/pass_ctx.h"
#include "sema/sema_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/allocator.h"
#include "core/location.h"
#include "core/vec.h"
#include "engine/context.h"
#include "parser/node.h"
#include "parser/node_construct.h"
#include "parser/node_construct_field.h"
#include "parser/node_field.h"
#include "parser/node_literal.h"
#include "parser/node_program.h"
#include "parser/node_struct_decl.h"
#include "parser/node_stmt_struct.h"
#include "parser/node_struct_member.h"

/* 匿名构造预扫描（先序全树，双判定）：TYPE 槽 NULL（anon 趟命中）→
   nonamed$N（1 起计数，收集序）；TYPE 槽为 nonamed$ 前缀名字叶
   （lifecycle 趟命中，anon 趟已回填）→ 名字取叶文本。失败返回 -1。 */
int anon_scan(raii_env_t *env, node_t *node) {
  if (!node) {
    return 0;
  }
  if (node_get_kind(node) == CLUX_NODE_EXPR_CONSTRUCT) {
    node_t *type_slot = node_get_child(node, CLUX_EXPR_CONSTRUCT_TYPE);
    char *name = NULL;
    if (!type_slot) {
      char buf[32];
      int written = snprintf(
          buf, sizeof(buf), "nonamed$%zu", vec_get_size(env->anons) + 1);
      if (written <= 0 || (size_t)written >= sizeof(buf)) {
        return -1;
      }
      name = allocator_alloc(env->channel, (size_t)written + 1);
      if (name) {
        memcpy(name, buf, (size_t)written + 1);
      }
    } else if (raii_leaf_prefix(type_slot, "nonamed$")) {
      name = raii_leaf_text(env, type_slot);
    }
    if (name) {
      anon_entry_t *anon = allocator_alloc(env->channel, sizeof(anon_entry_t));
      if (!anon) {
        allocator_free(env->channel, (void **)&name);
        return -1;
      }
      anon->name = name;
      anon->node = node;
      anon->consumed = 0;
      if (!vec_push(env->anons, anon)) {
        allocator_free(env->channel, (void **)&anon->name);
        allocator_free(env->channel, (void **)&anon);
        return -1;
      }
    } else if (!type_slot) {
      /* TYPE 槽 NULL 且取名失败 = OOM。 */
      return -1;
    }
  }
  vec_t *children = node_get_children(node);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    if (anon_scan(env, (node_t *)vec_get(children, idx)) != 0) {
      return -1;
    }
  }
  return 0;
}

/* 输入树 anon 表反查（克隆期 TYPE 槽回填 / ANON_FIELDS 整槽消费）。 */
anon_entry_t *anon_find(raii_env_t *env, node_t *src) {
  for (size_t idx = 0; idx < vec_get_size(env->anons); idx++) {
    anon_entry_t *anon = (anon_entry_t *)vec_get(env->anons, idx);
    if (anon->node == src) {
      return anon;
    }
  }
  return NULL;
}

/* struct nonamed$N { ... } 合成：字段取 CONSTRUCT_FIELD（NAME 渲染
   identifier，TYPE 按 VALUE 字面量推断：bool / 带后缀数值以后缀定
   类型 / 无后缀整数默认 i32，非字面量置 NULL 等检查期分期）；位置
   元素与 rest 不进 struct 形态。失败返回 NULL。 */
node_t *anon_synth(raii_env_t *env, const anon_entry_t *anon) {
  const location_t *loc = node_get_location(anon->node);
  node_t *members = create_struct_members_node(env->facade);
  if (!members) {
    return NULL;
  }
  vec_t *elems = node_get_children(anon->node);
  for (size_t e = (size_t)CLUX_EXPR_CONSTRUCT_FIRST_ELEM;
       e < vec_get_size(elems);
       e++) {
    node_t *elem = (node_t *)vec_get(elems, e);
    if (!elem || node_get_kind(elem) != CLUX_NODE_EXPR_CONSTRUCT_FIELD) {
      continue;
    }
    node_t *name_src = construct_field_node_get_name(elem);
    node_t *value = construct_field_node_get_value(elem);
    node_t *field = create_field_node(env->facade);
    if (!field) {
      return NULL;
    }
    node_set_location(field, node_get_location(elem));
    if (raii_is_name_form(name_src)) {
      char *text = raii_leaf_text(env, name_src);
      node_t *name =
          text ? raii_ident(env, text, node_get_location(name_src)) : NULL;
      if (text) {
        allocator_free(env->channel, (void **)&text);
      }
      if (!name) {
        return NULL;
      }
      field_node_set_name(field, name);
    } else {
      field_node_set_name(field, NULL);
    }
    const char *type_name = NULL;
    char *suffix_src = NULL;
    if (value && node_get_kind(value) == CLUX_NODE_LITERAL_BOOLEAN) {
      type_name = "bool";
    } else if (value && node_get_kind(value) == CLUX_NODE_LITERAL_NUMERIC) {
      char *text = location_get(node_get_location(value), env->channel);
      if (!text) {
        return NULL;
      }
      size_t num_len = 0;
      const char *suffix =
          sema_render_strip_suffix(text, strlen(text), &num_len);
      suffix_src =
          suffix ? allocator_alloc(env->channel, strlen(suffix) + 1) : NULL;
      if (suffix && suffix_src) {
        strcpy(suffix_src, suffix);
      }
      type_name = suffix_src ? suffix_src : "i32";
      allocator_free(env->channel, (void **)&text);
      if (suffix && !suffix_src) {
        return NULL;
      }
    }
    if (type_name) {
      node_t *type =
          raii_ident(env, type_name, value ? node_get_location(value) : loc);
      if (!type) {
        allocator_free(env->channel, (void **)&suffix_src);
        return NULL;
      }
      field_node_set_type(field, type);
    } else {
      field_node_set_type(field, NULL);
    }
    allocator_free(env->channel, (void **)&suffix_src);
    struct_members_node_add_member(members, field);
  }
  node_t *decl = create_struct_decl_node(env->facade);
  if (!decl) {
    return NULL;
  }
  raii_synth_loc(decl, loc);
  node_t *keyword = raii_symbol(env, "struct", loc);
  if (!keyword) {
    return NULL;
  }
  struct_decl_node_set_keyword(decl, keyword);
  node_t *name = raii_ident(env, anon->name, loc);
  if (!name) {
    return NULL;
  }
  struct_decl_node_set_name(decl, name);
  struct_decl_node_set_generics(decl, NULL);
  struct_decl_node_set_implements(decl, NULL);
  struct_decl_node_set_body(decl, members);
  node_t *stmt = create_stmt_struct_node(env->facade);
  if (!stmt) {
    return NULL;
  }
  raii_synth_loc(stmt, loc);
  stmt_struct_node_set_struct_decl(stmt, decl);
  stmt_struct_node_set_export(stmt, NULL);
  return stmt;
}

/* ---- 驱动器（表位 12，PASS_IN_PLACE：out == in.ast） ---- */

node_t *pass_anon(pipe_ctx_t *ctx, node_t *tree_in) {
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
  if (!env.facade || !env.channel) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return NULL;
  }
  env.anons = create_vec(env.channel);
  if (!env.anons) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return NULL;
  }
  node_t *out = NULL;
  if (anon_scan(&env, tree_in) != 0) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    out = NULL;
  } else {
    out = tree_in;
    /* 原位回填 TYPE 槽（收集序；anon->node 指向输入树构造节点）。 */
    for (size_t idx = 0; idx < vec_get_size(env.anons); idx++) {
      anon_entry_t *anon = (anon_entry_t *)vec_get(env.anons, idx);
      node_t *type =
          raii_ident(&env, anon->name, node_get_location(anon->node));
      if (!type) {
        out = NULL;
        break;
      }
      node_set_child(anon->node, CLUX_EXPR_CONSTRUCT_TYPE, type);
    }
  }
  if (out) {
    /* 合成收尾：全部 anon struct（收集序）追加 PROGRAM 末尾。 */
    for (size_t idx = 0; idx < vec_get_size(env.anons); idx++) {
      anon_entry_t *anon = (anon_entry_t *)vec_get(env.anons, idx);
      node_t *synth = anon_synth(&env, anon);
      if (!synth) {
        out = NULL;
        break;
      }
      program_node_add_stmt(out, synth);
    }
  }
  /* scratch 清理（条目/name 归 channel；树上节点归包 arena）。 */
  while (vec_get_size(env.anons) > 0) {
    anon_entry_t *anon =
        (anon_entry_t *)vec_erase(env.anons, vec_get_size(env.anons) - 1);
    if (anon) {
      allocator_free(env.channel, (void **)&anon->name);
      allocator_free(env.channel, (void **)&anon);
    }
  }
  delete_vec(&env.anons);
  if (!out) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return NULL;
  }
  return out;
}

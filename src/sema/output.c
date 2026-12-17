/* 输出期（US202611280001 T11，delta-design 2.1/2.11 条款 6、delta-spec
   5.15.1.6/6.5/6.7）：最终固化树纯克隆 → program_t。零变换逐节点克隆
   （raii_clone 通用路径同构：create_node + node_set_location + 逐 children
   保 NULL 槽），分配全部来自 out_allocator；三条产物化通道：
   - $f$ id 叶消解：mount 挂载的函数定义名（$f$N）查不动点表定夺展示名
     ——display 已定夺（lift mangling/method 方法全局化触碰过）用 display，
     未定夺回退 key 尾段（最后一个 "." 之后，模块级键即原名——普通
     函数原名还原的唯一通道）；消解后产物不含任何 id 叶（5.15.1.6）；
   - $t$ id 叶逃逸快败：mount 只挂 $f$（树上 TYPE 槽为结构形态渲染），
     $t$ 叶出现即形态违约，diag internal error 不产出坏 program_t
     （"$t$" 三字符精确前缀，$tmp$ 不误伤）；
   - synthetic 叶文本 re-own：合成名字叶/字面量叶（$closure$N/$env/
     $defer$N/$tmp$N/$iter/$dispose$T/nonamed$N/实例名/补后缀字面量等）
     的 loc 文本自持于 mount_arena（借用只到 sema 销毁），克隆时经
     program_intern_string 重指产物字符串表——产物新造文本自持，不借
     sema 生命周期（clone.c reown 同构）。协议名原样保留仅换文本载体。
   非 synthetic 叶/节点 loc 借用户源码缓冲，按"调用方先消费产物后销毁
   sema"契约原样浅拷。最终树归 final_arena（sema_destroy 销毁），本
   pass 不消耗。 */
#include "sema/pipeline.h"
#include "sema/sema_internal.h"

#include <stdint.h>
#include <string.h>

#include "engine/module.h"
#include "parser/node.h"
#include "parser/node_assign.h"

typedef struct {
  allocator_t *out;   /* = sema->out_allocator：产物唯一分配通道 */
  program_t *program; /* 目标产物（intern 通道） */
  clux_sema_t *sema;  /* 借用：fixpoint 表 + diag 通道 */
} po_env_t;

/* 名字叶形态（mount/n5 同一判据）：无孩子 SYMBOL / LITERAL_IDENTIFIER。 */
static int po_is_name_leaf(node_t *node) {
  return vec_get_size(node_get_children(node)) == 0 &&
         (node_get_kind(node) == CLUX_NODE_SYMBOL ||
          node_get_kind(node) == CLUX_NODE_LITERAL_IDENTIFIER);
}

/* 字面量叶（无孩子）：synthetic 时文本自持 mount_arena（如补 i32 后缀
   的数值字面量），须 re-own。 */
static int po_is_literal_leaf(node_t *node) {
  if (vec_get_size(node_get_children(node)) != 0) {
    return 0;
  }
  switch (node_get_kind(node)) {
  case CLUX_NODE_LITERAL_UNDEFINED:
  case CLUX_NODE_LITERAL_STRING:
  case CLUX_NODE_LITERAL_CHARACTER:
  case CLUX_NODE_LITERAL_NUMERIC:
  case CLUX_NODE_LITERAL_BOOLEAN:
    return 1;
  default:
    return 0;
  }
}

/* id 前缀精确匹配（三字符 "$x$"，$tmp$/$iter 等更长协议名不误伤）。 */
static int po_has_id_prefix(const location_t *loc, const char *prefix) {
  size_t len = strlen(prefix);
  return (size_t)(loc->end.offset - loc->begin.offset) >= len &&
         memcmp(loc->begin.offset, prefix, len) == 0;
}

/* synthetic 叶区间文本 re-own：program_intern_string 去重登记，loc 改指
   产物字符串表（NUL 结尾稳定借用）。返回 0 = 成功，非 0 = 失败（OOM
   diag 已报）。空区间为非常态（合成叶恒非空文本），保守跳过。 */
static int po_reown_span(po_env_t *env, location_t *loc) {
  size_t len = (size_t)(loc->end.offset - loc->begin.offset);
  if (len == 0) {
    return 0;
  }
  const char *owned =
      program_intern_string(env->program, loc->begin.offset, len);
  if (!owned) {
    clux_context_diag(
        env->sema->ctx, CLUX_DIAG_ERROR, NULL, "output pass out of memory");
    return -1;
  }
  loc->begin.offset = owned;
  loc->end.offset = owned + len;
  return 0;
}

/* $f$ id 叶消解：id 文本（NUL 终结，mount_arena 自持）查表 → display
   未定夺回退 key 尾段。返回 0 = 成功（loc 已改指 intern 展示名，
   synthetic 保持），非 0 = 形态违约/OOM（diag 已报）。 */
static int po_resolve_func_id(po_env_t *env, location_t *loc) {
  sema_fixpoint_func_t *entry =
      sema_fixpoint_find_func(&env->sema->fixpoint, loc->begin.offset);
  if (!entry) {
    clux_context_diag(env->sema->ctx,
                      CLUX_DIAG_ERROR,
                      loc,
                      "internal error: function id '%s' not registered in "
                      "fixpoint table",
                      loc->begin.offset);
    return -1;
  }
  const char *display = entry->display;
  if (!display) {
    const char *dot = strrchr(entry->key, '.');
    display = dot ? dot + 1 : entry->key;
  }
  size_t len = strlen(display);
  const char *owned = program_intern_string(env->program, display, len);
  if (!owned) {
    clux_context_diag(
        env->sema->ctx, CLUX_DIAG_ERROR, NULL, "output pass out of memory");
    return -1;
  }
  loc->begin.offset = owned;
  loc->end.offset = owned + len;
  return 0;
}

/* 语句级 `_ = e` 判定（typecheck.c EXPR_ASSIGN discard 放行同构）：
   left 为 `_` 名字叶（SYMBOL/LITERAL_IDENTIFIER 无孩子），symbol 为
   纯 '='（无复合赋值运算符）。 */
static int po_is_discard_assign(node_t *assign) {
  node_t *left = assign_node_get_left(assign);
  node_t *symbol = assign_node_get_symbol(assign);
  if (!left || !symbol || !po_is_name_leaf(left)) {
    return 0;
  }
  const location_t *lloc = node_get_location(left);
  if ((size_t)(lloc->end.offset - lloc->begin.offset) != 1 ||
      lloc->begin.offset[0] != '_') {
    return 0;
  }
  return location_is(node_get_location(symbol), "=");
}

static node_t *po_clone(po_env_t *env, node_t *src) {
  if (!src) {
    return NULL;
  }
  node_kind_t kind = node_get_kind(src);
  location_t loc = *node_get_location(src);
  /* synthetic 叶三通道（5.15.1.6）：非叶 synthetic 节点 loc 借用户源码
     位置（错误消息面向用户），原样浅拷不 intern。 */
  if (location_is_synthetic(&loc) &&
      (po_is_name_leaf(src) || po_is_literal_leaf(src))) {
    if (po_is_name_leaf(src) && po_has_id_prefix(&loc, "$f$")) {
      if (po_resolve_func_id(env, &loc) != 0) {
        return NULL;
      }
    } else if (po_is_name_leaf(src) && po_has_id_prefix(&loc, "$t$")) {
      clux_context_diag(env->sema->ctx,
                        CLUX_DIAG_ERROR,
                        &loc,
                        "internal error: type id '%s' escaped to output",
                        loc.begin.offset);
      return NULL;
    } else if (po_reown_span(env, &loc) != 0) {
      return NULL;
    }
  }
  /* discard 转写通道（US202612170002 T2.2）：语句级 `_ = e` 产物化为
     STMT_DISCARD（parser 永不产出本 kind，先例 EXPR_PTR_MEMBER）。
     #368 丢弃绑定无存储、无绑定名，无 C 实体；cbe 通用渲染
     `(void)(e);`。value 走递归克隆共享三条产物化通道（synthetic
     reown/$f$ 消解/$t$ 快败）。 */
  if (kind == CLUX_NODE_STMT_EXPR &&
      vec_get_size(node_get_children(src)) == 1) {
    node_t *expr = (node_t *)vec_get(node_get_children(src), 0);
    if (expr && node_get_kind(expr) == CLUX_NODE_EXPR_ASSIGN &&
        po_is_discard_assign(expr)) {
      node_t *right = assign_node_get_value(expr);
      node_t *value = po_clone(env, right);
      if (!value && right) {
        return NULL; /* 克隆失败（diag 已报） */
      }
      node_t *out = create_node(env->out, CLUX_NODE_STMT_DISCARD);
      if (!out) {
        delete_node(&value);
        clux_context_diag(
            env->sema->ctx, CLUX_DIAG_ERROR, NULL, "output pass out of memory");
        return NULL;
      }
      node_set_location(out, &loc);
      node_add_child(out, value);
      return out;
    }
  }
  node_t *out = create_node(env->out, kind);
  if (!out) {
    clux_context_diag(
        env->sema->ctx, CLUX_DIAG_ERROR, NULL, "output pass out of memory");
    return NULL;
  }
  node_set_location(out, &loc);
  vec_t *children = node_get_children(src);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    node_t *child = (node_t *)vec_get(children, idx);
    if (!child) {
      node_add_child(out, NULL); /* NULL 槽保留下标（desugar 起共协议） */
      continue;
    }
    node_t *copy = po_clone(env, child);
    if (!copy) {
      delete_node(&out); /* 部分克隆树递归释放，internd 串随 program */
      return NULL;
    }
    node_add_child(out, copy);
  }
  return out;
}

/* 模块 id 短 hash 锚定（US202612100001-cbackend输出 D3）：模块名 +
   固定盐过 FNV-1a 32 位，渲染八位小写十六进制。hash 输入仅模块 id 与
   固定盐（无时间/路径随机量），重跑幂等；仅 cbe 消费（模块前缀命名
   输入），exec/compiler/VM 不感知。模块缺失（裸 sema）不锚定。 */
void sema_anchor_module_hash(program_t *program, const char *name) {
  static const char kSalt[] = "clux-module-id-v1";
  uint32_t hash = 2166136261u; /* FNV-1a offset basis */
  for (size_t i = 0; name[i] != '\0'; ++i) {
    hash ^= (unsigned char)name[i];
    hash *= 16777619u; /* FNV-1a prime */
  }
  for (size_t i = 0; kSalt[i] != '\0'; ++i) {
    hash ^= (unsigned char)kSalt[i];
    hash *= 16777619u;
  }
  char text[9];
  static const char kHex[] = "0123456789abcdef";
  for (size_t i = 0; i < 8; ++i) {
    unsigned nib = hash & 0xFu;
    /* 首字符强制标识符安全域：纯 hex 前缀 62.5% 概率数字开头，非合法
       C 标识符（build 端到端 cc 编译暴露）。数字 nibble 映射 a-j，
       字母 nibble 维持原文——存量字母开头 hash 幂等不变。 */
    text[7 - i] =
        (i == 7 && nib < 10u) ? (char)('a' + (int)nib) : kHex[nib];
    hash >>= 4;
  }
  text[8] = '\0';
  program_set_module_hash(program, text);
}

program_t *pass_output(clux_sema_t *sema, node_t *final) {
  if (!sema || !final || !sema->out_allocator ||
      node_get_kind(final) != CLUX_NODE_PROGRAM) {
    return NULL; /* 形态违约：不产出坏 program_t */
  }
  program_t *program = create_program(sema->out_allocator);
  if (!program) {
    return NULL;
  }
  if (sema->module) {
    program_set_module_name(program, clux_module_get_name(sema->module));
    sema_anchor_module_hash(program, clux_module_get_name(sema->module));
  }
  po_env_t env = {sema->out_allocator, program, sema};
  node_t *decls = po_clone(&env, final);
  if (!decls) {
    delete_program(&program);
    return NULL;
  }
  program_set_decls(program, decls);
  return program;
}

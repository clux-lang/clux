/* raii_service.c：raii 组共享服务（T2.3-b 拆自 raii 组旧单趟 单趟
   驱动器，实现原样平移仅去 static 跨文件可见）。按 delta-design
   §2.7.4 实现分层收敛四类服务：
   1) 文本/节点合成基础（raii_text_node 族 + 渲染辅助族）；
   2) 类型求值（raii_type_eval/raii_expr_type 树上类型重放器）；
   3) hook/known 预扫描与 life 登记族（$dispose$/$copy$/$assign$
      mangle/register/谓词 + binds 名字栈）；
   4) 生命周期合成器（raii_synth_dispose/raii_synth_copy_assign/
      raii_render_type）。T2.3-c 拆层后由 raii_anon/raii_lifecycle/
   raii_hoist 三层共用；批3 命名迁移批统一改前缀。 */
#include "sema/sema_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/allocator.h"
#include "core/location.h"
#include "core/vec.h"
#include "engine/array.h"
#include "engine/context.h"
#include "engine/module.h"
#include "engine/optional.h"
#include "engine/ptr.h"
#include "engine/qualifier.h"
#include "engine/scope.h"
#include "engine/slice.h"
#include "engine/struct.h"
#include "engine/tuple.h"
#include "engine/type.h"
#include "engine/union.h"
#include "engine/value.h"
#include "parser/node.h"
#include "parser/node_assign.h"
#include "parser/node_binary.h"
#include "parser/node_builtin.h"
#include "parser/node_call.h"
#include "parser/node_construct.h"
#include "parser/node_construct_field.h"
#include "parser/node_field.h"
#include "parser/node_func_decl.h"
#include "parser/node_func_param.h"
#include "parser/node_group.h"
#include "parser/node_literal.h"
#include "parser/node_program.h"
#include "parser/node_stmt_block.h"
#include "parser/node_stmt_do_while.h"
#include "parser/node_stmt_expr.h"
#include "parser/node_stmt_for.h"
#include "parser/node_stmt_func.h"
#include "parser/node_stmt_if.h"
#include "parser/node_stmt_jump.h"
#include "parser/node_stmt_return.h"
#include "parser/node_stmt_switch.h"
#include "parser/node_stmt_var.h"
#include "parser/node_stmt_while.h"
#include "parser/node_struct_decl.h"
#include "parser/node_stmt_struct.h"
#include "parser/node_struct_member.h"
#include "parser/node_subscript.h"
#include "parser/node_switch_branch.h"
#include "parser/node_ternary.h"
#include "parser/node_tuple.h"
#include "sema/fixpoint.h"

/* ---- 文本/节点渲染基础（desugar 同款通道协议） ---- */

/* 合成文本叶子：文本投 sema mount_arena（跨 pass 存活，pass arena
   链交替中被销毁而挂载文本随固化树存活至输出期；sema 缺席兜底本
   pass arena）；loc 就近借引用区间 + synthetic 标记（豁免 $ 保留
   检查）。arena 分配失败返回 NULL。 */
node_t *raii_text_node(raii_env_t *env,
                       node_kind_t kind,
                       const char *text,
                       const location_t *ref) {
  size_t len = strlen(text);
  pass_arena_t *text_arena = (env->sema && env->sema->mount_arena)
                                 ? env->sema->mount_arena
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

node_t *raii_ident(raii_env_t *env, const char *name, const location_t *ref) {
  return raii_text_node(env, CLUX_NODE_LITERAL_IDENTIFIER, name, ref);
}

node_t *raii_symbol(raii_env_t *env, const char *text, const location_t *ref) {
  return raii_text_node(env, CLUX_NODE_SYMBOL, text, ref);
}

/* 合成 loc：拷贝引用 loc（line/col 透传）+ synthetic 标记。 */
void raii_synth_loc(node_t *node, const location_t *ref) {
  location_t loc = *ref;
  location_mark_synthetic(&loc);
  node_set_location(node, &loc);
}

/* 名字形态：无孩子叶子且 kind ∈ {SYMBOL, LITERAL_IDENTIFIER}。 */
int raii_is_name_form(node_t *node) {
  if (!node) {
    return 0;
  }
  node_kind_t kind = node_get_kind(node);
  if (kind != CLUX_NODE_SYMBOL && kind != CLUX_NODE_LITERAL_IDENTIFIER) {
    return 0;
  }
  return vec_get_size(node_get_children(node)) == 0;
}

/* 名字叶文本拷贝（channel，调用方 free）。 */
char *raii_leaf_text(raii_env_t *env, node_t *leaf) {
  if (!raii_is_name_form(leaf)) {
    return NULL;
  }
  return location_get(node_get_location(leaf), env->channel);
}

/* 名字叶前缀判定（loc 区间 memcmp，免分配）。 */
int raii_leaf_prefix(node_t *leaf, const char *prefix) {
  if (!raii_is_name_form(leaf)) {
    return 0;
  }
  size_t len = strlen(prefix);
  const char *begin = node_get_location(leaf)->begin.offset;
  const char *end = node_get_location(leaf)->end.offset;
  return (size_t)(end - begin) >= len && memcmp(begin, prefix, len) == 0;
}

/* 数值叶 → u64（负数/非数值叶返回 0）。 */
int raii_leaf_u64(raii_env_t *env, node_t *node, uint64_t *out) {
  if (!node || node_get_kind(node) != CLUX_NODE_LITERAL_NUMERIC ||
      vec_get_size(node_get_children(node)) != 0) {
    return 0;
  }
  char *text = location_get(node_get_location(node), env->channel);
  if (!text) {
    return 0;
  }
  char *end = NULL;
  unsigned long long value = strtoull(text, &end, 0);
  int ok = end && *end == '\0' && end != text && text[0] != '-';
  allocator_free(env->channel, (void **)&text);
  if (ok) {
    *out = value;
  }
  return ok;
}

/* ---- 渲染辅助族（dispose.c 同构，mount_arena 文本通道） ---- */

node_t *raii_numeric(raii_env_t *env, size_t value, const location_t *ref) {
  char buf[32];
  int written = snprintf(buf, sizeof(buf), "%zu", value);
  if (written <= 0 || (size_t)written >= sizeof(buf)) {
    return NULL;
  }
  return raii_text_node(env, CLUX_NODE_LITERAL_NUMERIC, buf, ref);
}

node_t *raii_binary(raii_env_t *env,
                    const char *op,
                    node_t *left,
                    node_t *right,
                    const location_t *ref) {
  node_t *sym = raii_symbol(env, op, ref);
  if (!sym) {
    return NULL;
  }
  node_t *binary = create_binary_node(env->facade);
  if (!binary) {
    return NULL;
  }
  raii_synth_loc(binary, ref);
  binary_node_set_left(binary, left);
  binary_node_set_symbol(binary, sym);
  binary_node_set_right(binary, right);
  return binary;
}

/* 前缀一元表达式：LEFT 缺失，SYMBOL=运算符，RIGHT=操作数。 */
node_t *raii_prefix_expr(raii_env_t *env,
                         const char *op,
                         node_t *operand,
                         const location_t *ref) {
  node_t *sym = raii_symbol(env, op, ref);
  if (!sym) {
    return NULL;
  }
  node_t *prefix = create_binary_node(env->facade);
  if (!prefix) {
    return NULL;
  }
  raii_synth_loc(prefix, ref);
  binary_node_set_symbol(prefix, sym);
  binary_node_set_right(prefix, operand);
  return prefix;
}

/* 后缀一元形态（.& / .*）：复用二元节点，SYMBOL=运算符，RIGHT 缺失。 */
node_t *raii_wrap_postfix(raii_env_t *env, node_t *operand, const char *op) {
  node_t *sym = raii_symbol(env, op, node_get_location(operand));
  if (!sym) {
    return NULL;
  }
  node_t *wrap = create_binary_node(env->facade);
  if (!wrap) {
    return NULL;
  }
  raii_synth_loc(wrap, node_get_location(operand));
  binary_node_set_left(wrap, operand);
  binary_node_set_symbol(wrap, sym);
  return wrap;
}

/* <base>.<name> 成员访问（base 是 *T，成员访问经 ptr 委托解引用）。
   批 28 旧协议：TYPE 槽挂 $ptr 判别叶；批 31 起切换为 PTR_MEMBER 专用
   节点——raii 合成发生在 mount（typecheck 尾）之后，mount 无机会替
   换，合成点直接产出专用节点（SYMBOL 恒 "."，`->` 渲染判别由 kind
   承载）。 */
node_t *raii_member_access(raii_env_t *env,
                           const char *base,
                           const char *name,
                           const location_t *ref) {
  node_t *self = raii_ident(env, base, ref);
  if (!self) {
    return NULL;
  }
  node_t *member = raii_ident(env, name, ref);
  if (!member) {
    return NULL;
  }
  node_t *binary = raii_binary(env, ".", self, member, ref);
  if (!binary) {
    return NULL;
  }
  node_t *access = create_ptr_member_node(env->facade);
  if (!access) {
    return NULL;
  }
  raii_synth_loc(access, ref);
  binary_node_set_left(access, binary_node_get_left(binary));
  binary_node_set_symbol(access, binary_node_get_symbol(binary));
  binary_node_set_right(access, binary_node_get_right(binary));
  node_set_child(binary, CLUX_EXPR_BINARY_LEFT, NULL);
  node_set_child(binary, CLUX_EXPR_BINARY_SYMBOL, NULL);
  node_set_child(binary, CLUX_EXPR_BINARY_RIGHT, NULL);
  return access;
}

/* #name(arg) 内建调用节点（名字为去 '#' 的 SYMBOL，与 parser 同构）。 */
node_t *raii_builtin_node(raii_env_t *env,
                          const char *name,
                          node_t *arg,
                          const location_t *ref) {
  node_t *sym = raii_symbol(env, name, ref);
  if (!sym) {
    return NULL;
  }
  node_t *builtin = create_builtin_node(env->facade);
  if (!builtin) {
    return NULL;
  }
  raii_synth_loc(builtin, ref);
  builtin_node_set_name(builtin, sym);
  builtin_node_add_arg(builtin, arg);
  return builtin;
}

/* <callee>(<target>[.& if take_addr]) 语句（STMT_EXPR 包装）。 */
node_t *raii_call_stmt_of(raii_env_t *env,
                          node_t *callee,
                          node_t *target,
                          int take_addr,
                          const location_t *ref) {
  node_t *arg = target;
  if (take_addr && !(arg = raii_wrap_postfix(env, target, ".&"))) {
    return NULL;
  }
  node_t *call = create_call_node(env->facade);
  if (!call) {
    return NULL;
  }
  raii_synth_loc(call, ref);
  call_node_set_callee(call, callee);
  call_node_add_arg(call, arg);
  node_t *wrap = create_stmt_expr_node(env->facade);
  if (!wrap) {
    return NULL;
  }
  raii_synth_loc(wrap, ref);
  stmt_expr_node_set_expr(wrap, call);
  return wrap;
}

/* if (cond) { stmt } 语句（THEN 为单语句块）。 */
node_t *raii_wrap_if(raii_env_t *env,
                     node_t *cond,
                     node_t *stmt,
                     const location_t *ref) {
  node_t *then = create_stmt_block_node(env->facade);
  if (!then) {
    return NULL;
  }
  raii_synth_loc(then, ref);
  node_add_child(then, stmt);
  node_t *if_stmt = create_stmt_if_node(env->facade);
  if (!if_stmt) {
    return NULL;
  }
  raii_synth_loc(if_stmt, ref);
  stmt_if_node_set_condition(if_stmt, cond);
  stmt_if_node_set_then(if_stmt, then);
  stmt_if_node_set_else(if_stmt, NULL);
  return if_stmt;
}

/* ---- 树上类型求值（check_type_eval 平移；类型锚点经 desugar..method 克隆
   链已失效，raii 只能走 TYPE 槽 → engine scope 求值） ---- */

/* 名字 → 类型（沿 scope 链查 TYPE kind 值并解引用）。 */
clux_type_t *raii_type_find(raii_env_t *env, const char *name) {
  clux_value_t *found =
      clux_scope_get(clux_context_get_scope(env->ctx->engine), name);
  if (!found ||
      clux_type_get_kind(clux_value_get_type(found)) != CLUX_TYPE_TYPE) {
    return NULL;
  }
  return *(clux_type_t **)clux_value_get_raw(found, 0);
}

/* 类型表达式 → clux_type_t：前缀 * / [] / [N] / ? / const / volatile
   / as 为 EXPR_BINARY 单/双子，元组为 EXPR_TUPLE，GROUP 穿透；未
   覆盖形态静默 NULL（泛型实例使用点已被 T4 折叠为实例名叶，无需
   SUBSCRIPT 通道）。 */
clux_type_t *raii_type_eval(raii_env_t *env, node_t *node) {
  if (!node) {
    return NULL;
  }
  clux_context_t *ctx = env->ctx->engine;
  switch (node_get_kind(node)) {
  case CLUX_NODE_EXPR_GROUP:
    return raii_type_eval(env, group_node_get_expr(node));
  case CLUX_NODE_SYMBOL:
  case CLUX_NODE_LITERAL_IDENTIFIER: {
    if (!raii_is_name_form(node)) {
      return NULL;
    }
    char *name = raii_leaf_text(env, node);
    clux_type_t *type = name ? raii_type_find(env, name) : NULL;
    if (name) {
      allocator_free(env->channel, (void **)&name);
    }
    return type;
  }
  case CLUX_NODE_EXPR_BINARY: {
    node_t *symbol = binary_node_get_symbol(node);
    char *op = raii_is_name_form(symbol)
                   ? location_get(node_get_location(symbol), env->channel)
                   : NULL;
    node_t *left = binary_node_get_left(node);
    node_t *right = binary_node_get_right(node);
    clux_type_t *result = NULL;
    if (op && strcmp(op, "*") == 0) {
      clux_type_t *base = raii_type_eval(env, right);
      result = base ? clux_context_get_ptr_type(ctx, base) : NULL;
    } else if (op && op[0] == '[' && op[strlen(op) - 1] == ']') {
      /* '[]' 切片与 '[N]' 数组共用二元形态：SYMBOL location 区间跨越
         方括号，按首 '[' 尾 ']' 结构判别，LEFT 是否缺失区分。 */
      clux_type_t *base = raii_type_eval(env, right);
      if (!base) {
        result = NULL;
      } else if (left) {
        uint64_t len = 0;
        result = raii_leaf_u64(env, left, &len)
                     ? clux_context_get_array_type(ctx, base, (size_t)len)
                     : NULL;
      } else {
        result = clux_context_get_slice_type(ctx, base);
      }
    } else if (op && strcmp(op, "?") == 0) {
      clux_type_t *base = raii_type_eval(env, right);
      result = base ? clux_context_get_optional_type(ctx, base) : NULL;
    } else if (op && strcmp(op, "const") == 0) {
      clux_type_t *base = raii_type_eval(env, right);
      result =
          base ? clux_type_get_qualified_type(base, CLUX_TYPE_CONST) : NULL;
    } else if (op && strcmp(op, "volatile") == 0) {
      clux_type_t *base = raii_type_eval(env, right);
      result =
          base ? clux_type_get_qualified_type(base, CLUX_TYPE_VOLATILE) : NULL;
    } else if (op && strcmp(op, "as") == 0) {
      result = raii_type_eval(env, right);
    } else if (op && strcmp(op, "::") == 0 && left && raii_is_name_form(left)) {
      /* T1.7 跨模块类型引用（lib::P）静态解析：left 名（当前 scope 未
         遮蔽）查模块表，模块 scope 直取名值解引用。无 exports 门禁——
         typecheck 层（层位 2）先于 raii 层（12-14），未导出已诊断，本层
         静默重放。 */
      clux_context_t *ctx2 = env->ctx->engine;
      char *mname = raii_leaf_text(env, left);
      clux_module_t *module = NULL;
      if (mname) {
        if (!clux_scope_get(clux_context_get_scope(ctx2), mname)) {
          module = clux_context_get_module(ctx2, mname);
        }
        allocator_free(env->channel, (void **)&mname);
      }
      if (module && raii_is_name_form(right)) {
        char *mtext = raii_leaf_text(env, right);
        clux_value_t *found =
            mtext ? clux_scope_get(clux_module_get_scope(module), mtext) : NULL;
        if (mtext) {
          allocator_free(env->channel, (void **)&mtext);
        }
        if (found &&
            clux_type_get_kind(clux_value_get_type(found)) == CLUX_TYPE_TYPE) {
          result = *(clux_type_t **)clux_value_get_raw(found, 0);
        }
      }
    }
    if (op) {
      allocator_free(env->channel, (void **)&op);
    }
    return result;
  }
  case CLUX_NODE_EXPR_TUPLE: {
    size_t count = tuple_node_get_elem_count(node);
    if (!count) {
      return clux_context_get_tuple_type(ctx, NULL, 0);
    }
    clux_type_t **elems =
        allocator_alloc(env->channel, count * sizeof(clux_type_t *));
    if (!elems) {
      return NULL;
    }
    int ok = 1;
    for (size_t idx = 0; idx < count; idx++) {
      elems[idx] = raii_type_eval(env, tuple_node_get_elem(node, idx));
      if (!elems[idx]) {
        ok = 0;
      }
    }
    clux_type_t *result =
        ok ? clux_context_get_tuple_type(env->ctx->engine, elems, count) : NULL;
    allocator_free(env->channel, (void **)&elems);
    return result;
  }
  default:
    return NULL;
  }
}

/* ---- disposable 谓词（钩子判定走 raii 自建 hooks 表） ---- */

raii_hook_t *
raii_find_hook(raii_env_t *env, const char *struct_name, const char *method) {
  if (!struct_name || !method) {
    return NULL;
  }
  for (size_t idx = 0; idx < vec_get_size(env->hooks); idx++) {
    raii_hook_t *hook = (raii_hook_t *)vec_get(env->hooks, idx);
    if (hook && strcmp(hook->struct_name, struct_name) == 0 &&
        strcmp(hook->method, method) == 0) {
      return hook;
    }
  }
  return NULL;
}

/* 隐式构造匹配（§3.15.5，批F-3 裁决三统一钩子协议：有钩子必须用
   钩子）：名字形态源 x: U，T 有指针 self 的 __init__ 即命中退化；形参
   个数与类型匹配不是此处的特判，而是退化为 T::__init__(a.&, x) 调用后
   由 flowcheck 调用交验报错（"function expects N arguments, got M" /
   "function argument 1 requires type ..."）。值 self 钩子维持非合法
   形态（不退化）。无 __init__ 的类型不命中 → memcpy 默认通道。 */
raii_hook_t *raii_implicit_init_hook(raii_env_t *env,
                                     const char *struct_name,
                                     clux_type_t *src) {
  if (!struct_name || !src) {
    return NULL;
  }
  raii_hook_t *hook = raii_find_hook(env, struct_name, "__init__");
  return hook && hook->self_ptr ? hook : NULL;
}

/* 生命周期合成族三要素（mode 参数化）：合成名前缀 / 生命周期钩子名 /
   登记表。 */
const char *raii_life_prefix(raii_life_mode_t mode) {
  switch (mode) {
  case RAII_LIFE_COPY:
    return "$copy$";
  case RAII_LIFE_ASSIGN:
    return "$assign$";
  default:
    return "$dispose$";
  }
}

const char *raii_life_hook_method(raii_life_mode_t mode) {
  switch (mode) {
  case RAII_LIFE_COPY:
    return "__init_copy__";
  case RAII_LIFE_ASSIGN:
    return "__assign__";
  default:
    return "__dispose__";
  }
}

vec_t **raii_life_table(raii_env_t *env, raii_life_mode_t mode) {
  switch (mode) {
  case RAII_LIFE_COPY:
    return &env->copies;
  case RAII_LIFE_ASSIGN:
    return &env->assigns;
  default:
    return &env->disposes;
  }
}

/* 生命周期非平凡谓词（§4.17.1，dispose.c 同构）：限定包裹走
   kind_unwrap，容器按成分递归，递归深度由类型有限大小天然封顶。
   copy/assign 款容器（?T/[N]T/union/tuple）延后——.#take 破坏性
   取载荷无借用读取面（#438 裁决）。 */
int raii_type_needs_life(raii_env_t *env,
                         clux_type_t *type,
                         raii_life_mode_t mode) {
  if (!type) {
    return 0;
  }
  clux_type_kind_t kind = clux_type_kind_unwrap(type);
  if (kind == CLUX_TYPE_CLASS) {
    /* class 一律非平凡（§5.16.5-1），但 raii 钩子表只收全局化 $f$N
       形态——批1 class 钩子未全局化（#410 合成体在 class 体内），
       不可见时保守直通（零登记零合成零破坏），全局化批次可见即
       自动开门。class 生命周期合成 = 钩子体全权（#410 合成默认
       已含 class 值字段对应钩子），不走 struct 款字段递归。 */
    const char *name = clux_type_get_name(type);
    return name && raii_find_hook(env, name, raii_life_hook_method(mode)) ? 1
                                                                          : 0;
  }
  if (kind == CLUX_TYPE_STRUCT) {
    const char *name = clux_type_get_name(type);
    if (!name) {
      return 0;
    }
    if (raii_find_hook(env, name, raii_life_hook_method(mode))) {
      return 1;
    }
    size_t count = clux_struct_field_count(type);
    for (size_t idx = 0; idx < count; idx++) {
      const clux_struct_field_t *field = clux_struct_get_field(type, idx);
      if (field && raii_type_needs_life(env, field->type, mode)) {
        return 1;
      }
    }
    return 0;
  }
  if (mode != RAII_LIFE_DISPOSE) {
    return 0; /* 容器款 copy/assign 延后（破坏性取载荷无借用读取面） */
  }
  if (kind == CLUX_TYPE_OPTIONAL) {
    clux_type_t *base = clux_type_get_optional_base(type);
    return base ? raii_type_needs_life(env, base, mode) : 0;
  }
  if (kind == CLUX_TYPE_ARRAY) {
    clux_type_t *base = clux_array_get_base(type);
    return base ? raii_type_needs_life(env, base, mode) : 0;
  }
  if (kind == CLUX_TYPE_UNION) {
    size_t count = clux_union_member_count(type);
    for (size_t idx = 0; idx < count; idx++) {
      const clux_union_member_t *member = clux_union_get_member(type, idx);
      if (member && raii_type_needs_life(env, member->type, mode)) {
        return 1;
      }
    }
    return 0;
  }
  if (kind == CLUX_TYPE_TUPLE) {
    size_t count = clux_tuple_elem_count(type);
    for (size_t idx = 0; idx < count; idx++) {
      if (raii_type_needs_life(env, clux_tuple_get_elem(type, idx), mode)) {
        return 1;
      }
    }
  }
  return 0;
}

/* disposable 谓词薄包装（dispose 语义，既有调用面免改）。 */
int raii_type_needs_dispose(raii_env_t *env, clux_type_t *type) {
  return raii_type_needs_life(env, type, RAII_LIFE_DISPOSE);
}

/* ---- 生命周期合成族命名与登记 ---- */

/* "<prefix>" + mangled(类型名) → mount_arena 永久文本（可 NULL：类型
   不可名）。mangling：[A-Za-z0-9_$] 保留，其余字节转 $xHH。 */
const char *raii_mangle_type_name(raii_env_t *env, clux_type_t *type) {
  const char *type_name = type ? clux_type_get_name(type) : NULL;
  if (!type_name) {
    return NULL;
  }
  pass_arena_t *text_arena = (env->sema && env->sema->mount_arena)
                                 ? env->sema->mount_arena
                                 : env->ctx->arena;
  size_t name_len = strlen(type_name);
  char *buf = allocator_alloc(env->channel, name_len * 4 + 1);
  if (!buf) {
    return NULL;
  }
  size_t pos = 0;
  for (size_t idx = 0; idx < name_len; idx++) {
    unsigned char c = (unsigned char)type_name[idx];
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (c >= '0' && c <= '9') || c == '_' || c == '$') {
      buf[pos++] = (char)c;
    } else {
      pos += (size_t)snprintf(buf + pos, 5, "$x%02x", (unsigned)c);
    }
  }
  buf[pos] = '\0';
  char *owned = (char *)pass_arena_alloc(text_arena, pos + 1);
  if (owned) {
    memcpy(owned, buf, pos + 1);
  }
  allocator_free(env->channel, (void **)&buf);
  return owned;
}

/* a + sep + b → mount_arena 永久文本（可 NULL）。 */
const char *
raii_text_join(raii_env_t *env, const char *a, const char *sep, const char *b) {
  if (!a || !sep || !b) {
    return NULL;
  }
  pass_arena_t *text_arena = (env->sema && env->sema->mount_arena)
                                 ? env->sema->mount_arena
                                 : env->ctx->arena;
  size_t a_len = strlen(a);
  size_t sep_len = strlen(sep);
  size_t b_len = strlen(b);
  char *buf = allocator_alloc(env->channel, a_len + sep_len + b_len + 1);
  if (!buf) {
    return NULL;
  }
  memcpy(buf, a, a_len);
  memcpy(buf + a_len, sep, sep_len);
  memcpy(buf + a_len + sep_len, b, b_len);
  buf[a_len + sep_len + b_len] = '\0';
  char *owned =
      (char *)pass_arena_alloc(text_arena, a_len + sep_len + b_len + 1);
  if (owned) {
    memcpy(owned, buf, a_len + sep_len + b_len + 1);
  }
  allocator_free(env->channel, (void **)&buf);
  return owned;
}

const char *
raii_life_mangle(raii_env_t *env, clux_type_t *type, raii_life_mode_t mode) {
  const char *name = raii_mangle_type_name(env, type);
  return name ? raii_text_join(env, raii_life_prefix(mode), "", name) : NULL;
}

/* 跨型 assign callee：$assign$<mangled(dst)>$<mangled(src)>（鸭子互赋
   #444 批次1——(dst,src) 全序对一 callee）。 */
const char *raii_life_mangle2(raii_env_t *env,
                              clux_type_t *dst,
                              clux_type_t *src,
                              raii_life_mode_t mode) {
  const char *d = raii_mangle_type_name(env, dst);
  const char *s = d ? raii_mangle_type_name(env, src) : NULL;
  const char *head =
      s ? raii_text_join(env, raii_life_prefix(mode), "", d) : NULL;
  return head ? raii_text_join(env, head, "$", s) : NULL;
}

/* 合成 callee 既知判定（本批同 mode 登记 + 输入既有顶级函数名——
   幂等去重）。 */
int raii_life_known(raii_env_t *env,
                    const char *callee,
                    raii_life_mode_t mode) {
  vec_t **table = raii_life_table(env, mode);
  for (size_t idx = 0; idx < vec_get_size(*table); idx++) {
    if (((raii_dispose_entry_t *)vec_get(*table, idx))->callee == callee) {
      return 1;
    }
  }
  for (size_t idx = 0; idx < vec_get_size(env->known); idx++) {
    if (strcmp((const char *)vec_get(env->known, idx), callee) == 0) {
      return 1;
    }
  }
  return 0;
}

/* 类型 → callee（同 mode 登记序已存在则复用，否则现算 mangle；
   可 NULL）。 */
const char *
raii_life_callee_of(raii_env_t *env, clux_type_t *type, raii_life_mode_t mode) {
  vec_t **table = raii_life_table(env, mode);
  for (size_t idx = 0; idx < vec_get_size(*table); idx++) {
    raii_dispose_entry_t *entry = (raii_dispose_entry_t *)vec_get(*table, idx);
    if (entry->type == type && !entry->src_type) {
      return entry->callee;
    }
  }
  return raii_life_mangle(env, type, mode);
}

/* dispose 款 callee_of 薄包装（raii_synth_dispose 既有调用面免改）。 */
const char *raii_callee_of(raii_env_t *env, clux_type_t *type) {
  return raii_life_callee_of(env, type, RAII_LIFE_DISPOSE);
}

/* 生命周期合成函数登记：类型指针去重 + 名字幂等去重（输入既有
   $dispose$/$copy$/$assign$ 顶级函数——复跑不重复合成）+ 递归登记
   非平凡成分（合成体内调用的 <prefix><成分> 必然同批存在）。
   登记失败返回 NULL；已存在返回既有 callee。返回 mount_arena callee
   文本。 */
const char *raii_life_register_impl(raii_env_t *env,
                                    clux_type_t *dst,
                                    clux_type_t *src,
                                    const location_t *loc,
                                    raii_life_mode_t mode);

const char *raii_life_register(raii_env_t *env,
                               clux_type_t *type,
                               const location_t *loc,
                               raii_life_mode_t mode) {
  return raii_life_register_impl(env, type, NULL, loc, mode);
}

const char *raii_life_register_impl(raii_env_t *env,
                                    clux_type_t *dst,
                                    clux_type_t *src,
                                    const location_t *loc,
                                    raii_life_mode_t mode) {
  if (!dst) {
    return NULL;
  }
  vec_t **table = raii_life_table(env, mode);
  for (size_t idx = 0; idx < vec_get_size(*table); idx++) {
    raii_dispose_entry_t *entry = (raii_dispose_entry_t *)vec_get(*table, idx);
    if (entry->type == dst && entry->src_type == src) {
      return entry->callee;
    }
  }
  const char *callee = src ? raii_life_mangle2(env, dst, src, mode)
                           : raii_life_mangle(env, dst, mode);
  if (!callee || raii_life_known(env, callee, mode)) {
    return callee;
  }
  raii_dispose_entry_t *entry =
      allocator_alloc(env->channel, sizeof(raii_dispose_entry_t));
  if (!entry) {
    return NULL;
  }
  entry->type = dst;
  entry->src_type = src;
  memset(&entry->loc, 0, sizeof(location_t));
  if (loc) {
    entry->loc = *loc;
  }
  entry->callee = callee;
  if (!vec_push(*table, entry)) {
    allocator_free(env->channel, (void **)&entry);
    return NULL;
  }
  /* 递归登记非平凡成分（§4.17.2 展开表，成分按 dst 侧——跨型鸭子
     字段类型相等，两侧等价）。copy/assign 款 class 字段走全局化钩子
     直调（合成体内 $f$N(self.f.&, o.f.&)），不登记包装体——否则产出
     永不被调用的 $copy$C/$assign$C 死代码。 */
  clux_type_kind_t kind = clux_type_kind_unwrap(dst);
  if (kind == CLUX_TYPE_STRUCT) {
    size_t count = clux_struct_field_count(dst);
    for (size_t idx = 0; idx < count; idx++) {
      const clux_struct_field_t *field = clux_struct_get_field(dst, idx);
      if (!field || !raii_type_needs_life(env, field->type, mode)) {
        continue;
      }
      if (mode != RAII_LIFE_DISPOSE &&
          clux_type_kind_unwrap(field->type) == CLUX_TYPE_CLASS) {
        continue;
      }
      (void)raii_life_register(env, field->type, loc, mode);
    }
    return callee;
  }
  if (kind == CLUX_TYPE_OPTIONAL) {
    clux_type_t *base = clux_type_get_optional_base(dst);
    if (base && raii_type_needs_life(env, base, mode)) {
      (void)raii_life_register(env, base, loc, mode);
    }
    return callee;
  }
  if (kind == CLUX_TYPE_ARRAY) {
    clux_type_t *base = clux_array_get_base(dst);
    if (base && raii_type_needs_life(env, base, mode)) {
      (void)raii_life_register(env, base, loc, mode);
    }
    return callee;
  }
  if (kind == CLUX_TYPE_UNION) {
    size_t count = clux_union_member_count(dst);
    for (size_t idx = 0; idx < count; idx++) {
      const clux_union_member_t *member = clux_union_get_member(dst, idx);
      if (member && raii_type_needs_life(env, member->type, mode)) {
        (void)raii_life_register(env, member->type, loc, mode);
      }
    }
    return callee;
  }
  if (kind == CLUX_TYPE_TUPLE) {
    size_t count = clux_tuple_elem_count(dst);
    for (size_t idx = 0; idx < count; idx++) {
      clux_type_t *elem = clux_tuple_get_elem(dst, idx);
      if (raii_type_needs_life(env, elem, mode)) {
        (void)raii_life_register(env, elem, loc, mode);
      }
    }
  }
  return callee;
}

/* dispose 款登记薄包装（walker 既有调用面免改）。 */
const char *raii_dispose_register(raii_env_t *env,
                                  clux_type_t *type,
                                  const location_t *loc) {
  return raii_life_register(env, type, loc, RAII_LIFE_DISPOSE);
}

/* 跨型 assign 登记（#444 批次1 鸭子互赋）：(dst,src) 二元指针去重，
   callee $assign$<dst>$<src>。合成体内字段转交是同型递归（鸭子字段
   类型相等），成分登记走同型通道。 */
const char *raii_life_register2(raii_env_t *env,
                                clux_type_t *dst,
                                clux_type_t *src,
                                const location_t *loc,
                                raii_life_mode_t mode) {
  if (!dst) {
    return NULL;
  }
  if (!src || src == dst) {
    return raii_life_register(env, dst, loc, mode);
  }
  if (mode != RAII_LIFE_ASSIGN) {
    return NULL; /* copy 款跨型延后（构造面批次2） */
  }
  return raii_life_register_impl(env, dst, src, loc, mode);
}

/* ---- binds：块级名字→类型栈 ---- */

int raii_bind_push(raii_env_t *env, const char *name, clux_type_t *type) {
  if (!name) {
    return 1; /* 无名绑定（不可达，防御）不登记不算失败 */
  }
  raii_bind_t *bind = allocator_alloc(env->channel, sizeof(raii_bind_t));
  if (!bind) {
    return 0;
  }
  size_t len = strlen(name);
  bind->name = allocator_alloc(env->channel, len + 1);
  if (!bind->name) {
    allocator_free(env->channel, (void **)&bind);
    return 0;
  }
  memcpy(bind->name, name, len + 1);
  bind->type = type;
  if (!vec_push(env->binds, bind)) {
    allocator_free(env->channel, (void **)&bind->name);
    allocator_free(env->channel, (void **)&bind);
    return 0;
  }
  return 1;
}

/* 名字 → 类型（栈顶向下，最近遮蔽优先）。 */
clux_type_t *raii_bind_find(raii_env_t *env, const char *name) {
  for (size_t idx = vec_get_size(env->binds); idx > 0; idx--) {
    raii_bind_t *bind = (raii_bind_t *)vec_get(env->binds, idx - 1);
    if (bind && strcmp(bind->name, name) == 0) {
      return bind->type;
    }
  }
  return NULL;
}

void raii_binds_truncate(raii_env_t *env, size_t base) {
  while (vec_get_size(env->binds) > base) {
    raii_bind_t *bind =
        (raii_bind_t *)vec_erase(env->binds, vec_get_size(env->binds) - 1);
    if (bind) {
      allocator_free(env->channel, (void **)&bind->name);
      allocator_free(env->channel, (void **)&bind);
    }
  }
}

/* ---- 树上类型重放器（T10b） ---- */

/* 顶级函数表扫描：STMT_FUNC 名叶文本 → RETURN 槽类型表达式借用。
   失败（分配）返回 -1。 */
int raii_scan_funcs(raii_env_t *env, node_t *program) {
  for (size_t idx = 0; idx < vec_get_size(node_get_children(program)); idx++) {
    node_t *stmt = (node_t *)vec_get(node_get_children(program), idx);
    if (!stmt || node_get_kind(stmt) != CLUX_NODE_STMT_FUNC) {
      continue;
    }
    node_t *decl = stmt_func_node_get_func_decl(stmt);
    node_t *name = decl ? func_decl_node_get_name(decl) : NULL;
    if (!raii_is_name_form(name)) {
      continue;
    }
    raii_func_t *fn = allocator_alloc(env->channel, sizeof(raii_func_t));
    if (!fn) {
      return -1;
    }
    fn->id_text = raii_leaf_text(env, name);
    if (!fn->id_text) {
      allocator_free(env->channel, (void **)&fn);
      return -1;
    }
    fn->ret_expr = func_decl_node_get_return(decl);
    fn->params = func_decl_node_get_params(decl);
    if (!vec_push(env->funcs, fn)) {
      allocator_free(env->channel, (void **)&fn->id_text);
      allocator_free(env->channel, (void **)&fn);
      return -1;
    }
  }
  return 0;
}

raii_func_t *raii_func_find(raii_env_t *env, const char *text) {
  if (!text) {
    return NULL;
  }
  for (size_t idx = 0; idx < vec_get_size(env->funcs); idx++) {
    raii_func_t *fn = (raii_func_t *)vec_get(env->funcs, idx);
    if (fn && strcmp(fn->id_text, text) == 0) {
      return fn;
    }
  }
  return NULL;
}

/* 表达式 → 引擎类型（输入树上重放）：delta-design 2026-11-30 裁决下
   type_results 按固化树节点指针记录，raii 输入是 method 克隆产物、指针全
   变，sema_get_node_type 查询失效——按 desugar..method 输出的结构化形态推导：
   - CALL id 叶 callee（顶级函数/method 方法直调）与闭包实例 callee
     （binary "." + right 叶 "$callee"）→ 顶级函数表 RETURN 槽
     raii_type_eval（闭包 var 名与函数 id 同名，$defer$N 同理）；
   - CONSTRUCT → TYPE 槽 raii_type_eval（匿名已回填 nonamed$N，scope
     无该合成类型 → NULL=不捕获，保守）；
   - 名字叶 → binds（块级/形参）回退 scope 值类型（模块级 var，
     shadow 执行产物；TYPE 值跳过）；
   - .& → PTR(base)；.* → 解基；"." 成员 → 解基后 struct 字段；
     as → 右类型；下标 → 容器成分（元组走常量下标）；三元 → then；
     算术二元 → 左回退右。
   未覆盖形态返回 NULL（调用方保守：lift 不捕获 / 不物化 / #dispose
   保留实参克隆，泄漏合法）。 */
clux_type_t *raii_expr_type(raii_env_t *env, node_t *node) {
  if (!node) {
    return NULL;
  }
  switch (node_get_kind(node)) {
  case CLUX_NODE_EXPR_GROUP:
    return raii_expr_type(env, group_node_get_expr(node));
  case CLUX_NODE_SYMBOL:
  case CLUX_NODE_LITERAL_IDENTIFIER: {
    if (!raii_is_name_form(node)) {
      return NULL;
    }
    char *text = raii_leaf_text(env, node);
    clux_type_t *type = text ? raii_bind_find(env, text) : NULL;
    if (!type && text) {
      clux_context_t *ctx = env->ctx->engine;
      clux_value_t *found = clux_scope_get(clux_context_get_scope(ctx), text);
      type = found && clux_type_get_kind(clux_value_get_type(found)) !=
                          CLUX_TYPE_TYPE
                 ? clux_value_get_type(found)
                 : NULL;
    }
    if (text) {
      allocator_free(env->channel, (void **)&text);
    }
    return type;
  }
  case CLUX_NODE_EXPR_CALL: {
    node_t *callee = call_node_get_callee(node);
    if (raii_is_name_form(callee)) {
      char *text = raii_leaf_text(env, callee);
      raii_func_t *fn = text ? raii_func_find(env, text) : NULL;
      if (text) {
        allocator_free(env->channel, (void **)&text);
      }
      return fn && fn->ret_expr ? raii_type_eval(env, fn->ret_expr) : NULL;
    }
    if (callee && node_get_kind(callee) == CLUX_NODE_EXPR_BINARY) {
      node_t *left = binary_node_get_left(callee);
      node_t *right = binary_node_get_right(callee);
      if (raii_is_name_form(left) && right && raii_is_name_form(right) &&
          location_is(node_get_location(right), "$callee")) {
        /* 闭包实例调用：$f$N.$callee($f$N.&)——var 名与函数 id 同名。 */
        char *text = raii_leaf_text(env, left);
        raii_func_t *fn = text ? raii_func_find(env, text) : NULL;
        if (text) {
          allocator_free(env->channel, (void **)&text);
        }
        return fn && fn->ret_expr ? raii_type_eval(env, fn->ret_expr) : NULL;
      }
    }
    return NULL;
  }
  case CLUX_NODE_EXPR_CONSTRUCT:
    return raii_type_eval(env, node_get_child(node, CLUX_EXPR_CONSTRUCT_TYPE));
  case CLUX_NODE_EXPR_TERNARY:
    return raii_expr_type(env, ternary_node_get_then(node));
  case CLUX_NODE_EXPR_SUBSCRIPT: {
    clux_type_t *base = raii_expr_type(env, subscript_node_get_base(node));
    if (!base) {
      return NULL;
    }
    clux_type_kind_t kind = clux_type_kind_unwrap(base);
    if (kind == CLUX_TYPE_ARRAY) {
      return clux_array_get_base(base);
    }
    if (kind == CLUX_TYPE_SLICE) {
      return clux_slice_get_base(base);
    }
    if (kind == CLUX_TYPE_TUPLE) {
      node_t *arg = subscript_node_get_arg_count(node) > 0
                        ? subscript_node_get_arg(node, 0)
                        : NULL;
      uint64_t idx = 0;
      return raii_leaf_u64(env, arg, &idx)
                 ? clux_tuple_get_elem(base, (size_t)idx)
                 : NULL;
    }
    return NULL;
  }
  case CLUX_NODE_EXPR_BINARY: {
    node_t *symbol = binary_node_get_symbol(node);
    node_t *left = binary_node_get_left(node);
    node_t *right = binary_node_get_right(node);
    if (symbol && raii_is_name_form(symbol)) {
      const location_t *sloc = node_get_location(symbol);
      /* 后缀 .& / .*（合成形态：RIGHT 缺失，LEFT=操作数）。 */
      if (location_is(sloc, ".&") && left && !right) {
        clux_type_t *base = raii_expr_type(env, left);
        return base ? clux_context_get_ptr_type(env->ctx->engine, base) : NULL;
      }
      if (location_is(sloc, ".*") && left && !right) {
        clux_type_t *base = raii_expr_type(env, left);
        return base && clux_type_kind_unwrap(base) == CLUX_TYPE_PTR
                   ? clux_type_get_ptr_base(base)
                   : NULL;
      }
      if (location_is(sloc, ".") && left && right && raii_is_name_form(right)) {
        /* 成员访问：指针接收者经 ptr 委托解引用 → struct 字段。 */
        clux_type_t *base = raii_expr_type(env, left);
        if (base && clux_type_kind_unwrap(base) == CLUX_TYPE_PTR) {
          base = clux_type_get_ptr_base(base);
        }
        if (!base || clux_type_kind_unwrap(base) != CLUX_TYPE_STRUCT) {
          return NULL;
        }
        char *text = raii_leaf_text(env, right);
        clux_type_t *field_type = NULL;
        if (text) {
          size_t count = clux_struct_field_count(base);
          for (size_t idx = 0; idx < count; idx++) {
            const clux_struct_field_t *field = clux_struct_get_field(base, idx);
            if (field && field->name && strcmp(field->name, text) == 0) {
              field_type = field->type;
              break;
            }
          }
          allocator_free(env->channel, (void **)&text);
        }
        return field_type;
      }
      if (location_is(sloc, "as") && right) {
        return raii_type_eval(env, right);
      }
    }
    /* 算术/比较等：左回退右（disposable 判定多数无关，保守）。 */
    clux_type_t *lt = left ? raii_expr_type(env, left) : NULL;
    return lt ? lt : raii_expr_type(env, right);
  }
  case CLUX_NODE_EXPR_PTR_MEMBER: {
    /* 批 31：PTR_MEMBER 专用节点——base 恒 *T（指针接收者），经
       ptr base 解引用 → struct 字段查找（binary "." 指针分支同款）。 */
    node_t *left = binary_node_get_left(node);
    node_t *right = binary_node_get_right(node);
    if (!left || !right || !raii_is_name_form(right)) {
      return NULL;
    }
    clux_type_t *base = raii_expr_type(env, left);
    if (!base || clux_type_kind_unwrap(base) != CLUX_TYPE_PTR) {
      return NULL;
    }
    base = clux_type_get_ptr_base(base);
    if (!base || clux_type_kind_unwrap(base) != CLUX_TYPE_STRUCT) {
      return NULL;
    }
    char *text = raii_leaf_text(env, right);
    clux_type_t *field_type = NULL;
    if (text) {
      size_t count = clux_struct_field_count(base);
      for (size_t idx = 0; idx < count; idx++) {
        const clux_struct_field_t *field = clux_struct_get_field(base, idx);
        if (field && field->name && strcmp(field->name, text) == 0) {
          field_type = field->type;
          break;
        }
      }
      allocator_free(env->channel, (void **)&text);
    }
    return field_type;
  }
  default:
    return NULL;
  }
}

/* ---- 预扫描 ---- */

/* 形参 TYPE 槽文本首字符 '*' 判指针形态（无形参/无 TYPE 返回 0）。
   批D 扩展：构造钩子 self 为义务通道 out *T（前缀文本 "out *"）——
   按指针形态同列（合成调用裸传 self 指针值，转传构造义务）。 */
int raii_param_is_ptr(raii_env_t *env, node_t *decl, size_t param_idx) {
  node_t *params = func_decl_node_get_params(decl);
  node_t *param = params && func_params_node_get_param_count(params) > param_idx
                      ? func_params_node_get_param(params, param_idx)
                      : NULL;
  node_t *type = param ? func_param_node_get_type(param) : NULL;
  if (!type) {
    return 0;
  }
  char *text = location_get(node_get_location(type), env->channel);
  int is_ptr = text && (text[0] == '*' || strncmp(text, "out *", 5) == 0);
  if (text) {
    allocator_free(env->channel, (void **)&text);
  }
  return is_ptr;
}

/* 生命周期方法名判定（fixpoint key 尾段 ∈ 四钩子）。 */
int raii_is_lifecycle_method(const char *tail) {
  return strcmp(tail, "__dispose__") == 0 || strcmp(tail, "__init__") == 0 ||
         strcmp(tail, "__init_copy__") == 0 || strcmp(tail, "__assign__") == 0;
}

/* 生命周期钩子预扫描：PROGRAM 顶级 STMT_FUNC，名字叶为 $f$N id
   形态 → fixpoint key "S.method"（strrchr '.' 取头段 struct 名、
   尾段方法名）反解，尾段 ∈ {__dispose__, __init__, __init_copy__}；
   首参 TYPE 槽文本首字符 '*' 判 self 形态、__init_copy__ 第二参
   同法判 src 形态。未挂载方法（表无条目/键无 '.'）跳过。失败
   返回 -1。 */
int raii_scan_hooks(raii_env_t *env, node_t *program) {
  for (size_t idx = 0; idx < vec_get_size(node_get_children(program)); idx++) {
    node_t *stmt = (node_t *)vec_get(node_get_children(program), idx);
    if (!stmt || node_get_kind(stmt) != CLUX_NODE_STMT_FUNC) {
      continue;
    }
    node_t *decl = stmt_func_node_get_func_decl(stmt);
    node_t *name = decl ? func_decl_node_get_name(decl) : NULL;
    if (!raii_is_name_form(name)) {
      continue;
    }
    char *text = raii_leaf_text(env, name);
    if (!text) {
      return -1;
    }
    if (strchr(text, '$') == NULL) {
      allocator_free(env->channel, (void **)&text);
      continue;
    }
    sema_fixpoint_func_t *entry = sema_fixpoint_find_func(env->fp, text);
    char *id_copy = NULL;
    if (entry && strrchr(entry->key, '.') &&
        raii_is_lifecycle_method(strrchr(entry->key, '.') + 1)) {
      const char *dot = strrchr(entry->key, '.');
      size_t head_len = (size_t)(dot - entry->key);
      const char *tail = dot + 1;
      raii_hook_t *hook = allocator_alloc(env->channel, sizeof(raii_hook_t));
      if (!hook) {
        allocator_free(env->channel, (void **)&text);
        return -1;
      }
      hook->struct_name = allocator_alloc(env->channel, head_len + 1);
      hook->method = allocator_alloc(env->channel, strlen(tail) + 1);
      id_copy = allocator_alloc(env->channel, strlen(text) + 1);
      if (!hook->struct_name || !id_copy || !hook->method) {
        allocator_free(env->channel, (void **)&hook->struct_name);
        allocator_free(env->channel, (void **)&hook->method);
        allocator_free(env->channel, (void **)&hook);
        allocator_free(env->channel, (void **)&text);
        return -1;
      }
      memcpy(hook->struct_name, entry->key, head_len);
      hook->struct_name[head_len] = '\0';
      strcpy(hook->method, tail);
      strcpy(id_copy, text);
      hook->id_name = id_copy;
      hook->self_ptr = raii_param_is_ptr(env, decl, 0);
      hook->src_ptr =
          strcmp(tail, "__init_copy__") == 0 || strcmp(tail, "__assign__") == 0
              ? raii_param_is_ptr(env, decl, 1)
              : 0;
      hook->init_single = 0;
      hook->init_param_type = NULL;
      if (strcmp(tail, "__init__") == 0) {
        /* 隐式构造资格（§3.15.5，批F-3 裁决三）：有非 self 形参即记录
           首个 TYPE 槽（输入树借用，plan 时惰性求值）——退化本身不再
           以形参个数/类型为前提，$tmp:U 中转标注按 param1 取。 */
        node_t *params = func_decl_node_get_params(decl);
        if (params && func_params_node_get_param_count(params) >= 2) {
          node_t *param = func_params_node_get_param(params, 1);
          node_t *ptype = param ? func_param_node_get_type(param) : NULL;
          if (ptype) {
            hook->init_single = 1;
            hook->init_param_type = ptype;
          }
        }
      }
      if (!vec_push(env->hooks, hook)) {
        allocator_free(env->channel, (void **)&hook->struct_name);
        allocator_free(env->channel, (void **)&hook->method);
        allocator_free(env->channel, (void **)&hook->id_name);
        allocator_free(env->channel, (void **)&hook);
        allocator_free(env->channel, (void **)&text);
        return -1;
      }
    }
    allocator_free(env->channel, (void **)&text);
  }
  return 0;
}

/* 既有合成系顶级函数名收集（幂等去重基线：复跑不重复合成同名函数；
   mangling 确定性保证同类型同名）。$dispose$/$copy$/$assign$ 三前缀
   并集。失败返回 -1。 */
int raii_scan_known(raii_env_t *env, node_t *program) {
  for (size_t idx = 0; idx < vec_get_size(node_get_children(program)); idx++) {
    node_t *stmt = (node_t *)vec_get(node_get_children(program), idx);
    if (!stmt || node_get_kind(stmt) != CLUX_NODE_STMT_FUNC) {
      continue;
    }
    node_t *decl = stmt_func_node_get_func_decl(stmt);
    node_t *name = decl ? func_decl_node_get_name(decl) : NULL;
    if (!raii_leaf_prefix(name, "$dispose$") &&
        !raii_leaf_prefix(name, "$copy$") &&
        !raii_leaf_prefix(name, "$assign$")) {
      continue;
    }
    char *text = raii_leaf_text(env, name);
    if (!text) {
      return -1;
    }
    if (!vec_push(env->known, text)) {
      allocator_free(env->channel, (void **)&text);
      return -1;
    }
  }
  return 0;
}

/* 现成节点的合成文本 loc：文本投 mount_arena、区间指向副本（与
   raii_text_node 同协议，供不走 raii_text_node 构造的节点用——undefined
   是 keyword 形态节点，直接借引用区间会让 unparse 吐出引用处原文）。
   失败返回 0。 */
int raii_set_text_loc(raii_env_t *env,
                      node_t *node,
                      const char *text,
                      const location_t *ref) {
  size_t len = strlen(text);
  pass_arena_t *text_arena = (env->sema && env->sema->mount_arena)
                                 ? env->sema->mount_arena
                                 : env->ctx->arena;
  char *owned = (char *)pass_arena_alloc(text_arena, len + 1);
  if (!owned) {
    return 0;
  }
  memcpy(owned, text, len + 1);
  location_t loc = *ref;
  loc.begin.offset = owned;
  loc.end.offset = owned + len;
  location_mark_synthetic(&loc);
  node_set_location(node, &loc);
  return 1;
}

/* 类型表达式重建（合成参数类型 *T 的 T 部分）：按 kind 递归（具名
   叶子/指针/optional/切片/限定前缀/[N]T 数组二元形态/元组节点）。
   失败（无名叶子、零元元组）返回 NULL。 */
node_t *
raii_render_type(raii_env_t *env, clux_type_t *type, const location_t *loc) {
  if (!type) {
    return NULL;
  }
  switch (clux_type_get_kind(type)) {
  case CLUX_TYPE_PTR:
    return raii_prefix_expr(
        env,
        "*",
        raii_render_type(env, clux_type_get_ptr_base(type), loc),
        loc);
  case CLUX_TYPE_CONST:
    return raii_prefix_expr(
        env, "const", raii_render_type(env, clux_type_unwrap(type), loc), loc);
  case CLUX_TYPE_VOLATILE:
    return raii_prefix_expr(env,
                            "volatile",
                            raii_render_type(env, clux_type_unwrap(type), loc),
                            loc);
  case CLUX_TYPE_OPTIONAL:
    return raii_prefix_expr(
        env,
        "?",
        raii_render_type(env, clux_type_get_optional_base(type), loc),
        loc);
  case CLUX_TYPE_SLICE:
    return raii_prefix_expr(
        env, "[]", raii_render_type(env, clux_slice_get_base(type), loc), loc);
  case CLUX_TYPE_ARRAY: {
    size_t len = clux_array_get_length(type);
    node_t *elem = raii_render_type(env, clux_array_get_base(type), loc);
    node_t *length = raii_numeric(env, len, loc);
    if (!elem || !length) {
      return NULL;
    }
    char buf[32];
    int written = snprintf(buf, sizeof(buf), "[%zu]", len);
    if (written <= 0 || (size_t)written >= sizeof(buf)) {
      return NULL;
    }
    return raii_binary(env, buf, length, elem, loc);
  }
  case CLUX_TYPE_TUPLE: {
    size_t count = clux_tuple_elem_count(type);
    if (!count) {
      return NULL;
    }
    node_t *tuple = create_tuple_node(env->facade);
    if (!tuple) {
      return NULL;
    }
    raii_synth_loc(tuple, loc);
    for (size_t idx = 0; idx < count; idx++) {
      node_t *elem = raii_render_type(env, clux_tuple_get_elem(type, idx), loc);
      if (!elem) {
        return NULL;
      }
      tuple_node_add_elem(tuple, elem);
    }
    return tuple;
  }
  default: {
    const char *name = clux_type_get_name(type);
    return name ? raii_ident(env, name, loc) : NULL;
  }
  }
}

/* $dispose$<target_type>(<target>[.&]) 语句（callee 按类型现查登记表）。 */
node_t *raii_dispose_call_of(raii_env_t *env,
                             clux_type_t *target_type,
                             node_t *target,
                             const location_t *loc) {
  const char *callee = raii_callee_of(env, target_type);
  if (!callee || !target) {
    return NULL;
  }
  node_t *callee_node = raii_ident(env, callee, loc);
  if (!callee_node) {
    return NULL;
  }
  return raii_call_stmt_of(env, callee_node, target, 1, loc);
}

/* func $dispose$T(self: *T): void { ... } 合成（§4.17.2 展开表）：
   struct=钩子（method 全局化 id 叶 callee）+逆声明序字段调用；?T=if
   (!#is_none(self.*)) $dispose$B(#take(self.*).&)；[N]T=逆序固定
   for；tag union=逐 disposable variant is 判定链；元组=逆序逐成员
   下标。失败返回 NULL。 */
node_t *raii_synth_dispose(raii_env_t *env, const raii_dispose_entry_t *entry) {
  clux_type_t *type = entry->type;
  const location_t *loc = &entry->loc;
  node_t *block = create_stmt_block_node(env->facade);
  if (!block) {
    return NULL;
  }
  node_set_location(block, loc);
  clux_type_kind_t kind = clux_type_kind_unwrap(type);
  node_t *self = NULL;
  if (kind == CLUX_TYPE_CLASS) {
    /* class 析构 = __dispose__ 钩子体全权（#410 合成默认已含 class 值
       字段 #dispose），raii 不做 struct 款字段递归展开。批1 class 钩子
       未全局化时 needs_dispose 门禁不放行，本分支不达；全局化批次
       自动激活。 */
    raii_hook_t *hook =
        raii_find_hook(env, clux_type_get_name(type), "__dispose__");
    if (hook) {
      node_t *callee = raii_ident(env, hook->id_name, loc);
      self = raii_ident(env, "self", loc);
      if (!callee || !self) {
        return NULL;
      }
      node_t *call = create_call_node(env->facade);
      if (!call) {
        return NULL;
      }
      raii_synth_loc(call, loc);
      call_node_set_callee(call, callee);
      if (!hook->self_ptr) {
        self = raii_wrap_postfix(env, self, ".*");
        if (!self) {
          return NULL;
        }
      }
      call_node_add_arg(call, self);
      node_t *wrap = create_stmt_expr_node(env->facade);
      if (!wrap) {
        return NULL;
      }
      raii_synth_loc(wrap, loc);
      stmt_expr_node_set_expr(wrap, call);
      node_add_child(block, wrap);
    }
  } else if (kind == CLUX_TYPE_STRUCT) {
    /* 钩子（若有）先执行：id 叶直调，按值 self 传 self.*。 */
    raii_hook_t *hook =
        raii_find_hook(env, clux_type_get_name(type), "__dispose__");
    if (hook) {
      node_t *callee = raii_ident(env, hook->id_name, loc);
      self = raii_ident(env, "self", loc);
      if (!callee || !self) {
        return NULL;
      }
      node_t *call = create_call_node(env->facade);
      if (!call) {
        return NULL;
      }
      raii_synth_loc(call, loc);
      call_node_set_callee(call, callee);
      if (!hook->self_ptr) {
        self = raii_wrap_postfix(env, self, ".*");
        if (!self) {
          return NULL;
        }
      }
      call_node_add_arg(call, self);
      node_t *wrap = create_stmt_expr_node(env->facade);
      if (!wrap) {
        return NULL;
      }
      raii_synth_loc(wrap, loc);
      stmt_expr_node_set_expr(wrap, call);
      node_add_child(block, wrap);
    }
    /* 逆声明序递归析构 disposable 字段。 */
    size_t count = clux_struct_field_count(type);
    for (size_t f = count; f > 0; f--) {
      const clux_struct_field_t *field = clux_struct_get_field(type, f - 1);
      if (!field || !raii_type_needs_dispose(env, field->type)) {
        continue;
      }
      node_t *member = raii_member_access(env, "self", field->name, loc);
      if (!member) {
        return NULL;
      }
      node_t *call = raii_dispose_call_of(env, field->type, member, loc);
      if (!call) {
        return NULL;
      }
      node_add_child(block, call);
    }
  } else if (kind == CLUX_TYPE_OPTIONAL) {
    /* if (!#is_none(self.*)) { $dispose$B(#take(self.*).&) }。 */
    clux_type_t *base = clux_type_get_optional_base(type);
    self = raii_ident(env, "self", loc);
    node_t *deref = self ? raii_wrap_postfix(env, self, ".*") : NULL;
    node_t *taken_bare = deref ? raii_ident(env, "self", loc) : NULL;
    node_t *taken =
        taken_bare ? raii_wrap_postfix(env, taken_bare, ".*") : NULL;
    node_t *payload = taken ? raii_builtin_node(env, "take", taken, loc) : NULL;
    node_t *call =
        payload ? raii_dispose_call_of(env, base, payload, loc) : NULL;
    node_t *is_none_bare = call ? raii_ident(env, "self", loc) : NULL;
    node_t *is_none_deref =
        is_none_bare ? raii_wrap_postfix(env, is_none_bare, ".*") : NULL;
    node_t *test_base =
        is_none_deref ? raii_builtin_node(env, "is_none", is_none_deref, loc)
                      : NULL;
    node_t *cond =
        test_base ? raii_prefix_expr(env, "!", test_base, loc) : NULL;
    node_t *if_stmt = cond ? raii_wrap_if(env, cond, call, loc) : NULL;
    if (!if_stmt) {
      return NULL;
    }
    node_add_child(block, if_stmt);
  } else if (kind == CLUX_TYPE_ARRAY) {
    /* for (var i = N; i > 0; i = i - 1) { $dispose$E(self.*[i-1].&) }。 */
    size_t len = clux_array_get_length(type);
    clux_type_t *base = clux_array_get_base(type);
    if (!len || !base) {
      return NULL;
    }
    node_t *idx = raii_ident(env, "i", loc);
    node_t *one = raii_numeric(env, 1, loc);
    node_t *index = one ? raii_binary(env, "-", idx, one, loc) : NULL;
    node_t *sub = index ? create_subscript_node(env->facade) : NULL;
    if (sub) {
      raii_synth_loc(sub, loc);
    }
    node_t *self_bare = sub ? raii_ident(env, "self", loc) : NULL;
    node_t *self_deref =
        self_bare ? raii_wrap_postfix(env, self_bare, ".*") : NULL;
    node_t *body_stmt = NULL;
    if (self_deref) {
      subscript_node_set_base(sub, self_deref);
      subscript_node_add_arg(sub, index);
      body_stmt = raii_dispose_call_of(env, base, sub, loc);
    }
    node_t *body = body_stmt ? create_stmt_block_node(env->facade) : NULL;
    if (body) {
      raii_synth_loc(body, loc);
      node_add_child(body, body_stmt);
    }
    /* var i = N; i > 0; i = i - 1。 */
    node_t *init_kw = body ? raii_symbol(env, "var", loc) : NULL;
    node_t *init_name = init_kw ? raii_ident(env, "i", loc) : NULL;
    node_t *init_value = init_name ? raii_numeric(env, len, loc) : NULL;
    node_t *init = init_value ? create_stmt_var_node(env->facade) : NULL;
    if (init) {
      raii_synth_loc(init, loc);
    }
    node_t *cond_left = init ? raii_ident(env, "i", loc) : NULL;
    node_t *cond_right = cond_left ? raii_numeric(env, 0, loc) : NULL;
    node_t *cond =
        cond_right ? raii_binary(env, ">", cond_left, cond_right, loc) : NULL;
    node_t *up_left = cond ? raii_ident(env, "i", loc) : NULL;
    node_t *up_sym = up_left ? raii_symbol(env, "=", loc) : NULL;
    node_t *up_plus_left = up_sym ? raii_ident(env, "i", loc) : NULL;
    node_t *up_plus_right = up_plus_left ? raii_numeric(env, 1, loc) : NULL;
    node_t *up_value =
        up_plus_right ? raii_binary(env, "-", up_plus_left, up_plus_right, loc)
                      : NULL;
    node_t *update = up_value ? create_assign_node(env->facade) : NULL;
    node_t *loop = update ? create_stmt_for_node(env->facade) : NULL;
    if (!loop) {
      return NULL;
    }
    raii_synth_loc(loop, loc);
    {
      raii_synth_loc(init, loc);
      stmt_var_node_set_keyword(init, init_kw);
      stmt_var_node_set_name(init, init_name);
      stmt_var_node_set_type(init, NULL);
      stmt_var_node_set_value(init, init_value);
      stmt_var_node_set_export(init, NULL);
      stmt_var_node_set_comptime(init, NULL);
      raii_synth_loc(update, loc);
      assign_node_set_left(update, up_left);
      assign_node_set_symbol(update, up_sym);
      assign_node_set_value(update, up_value);
      stmt_for_node_set_init(loop, init);
      stmt_for_node_set_condition(loop, cond);
      stmt_for_node_set_update(loop, update);
      stmt_for_node_set_body(loop, body);
    }
    node_add_child(block, loop);
  } else if (kind == CLUX_TYPE_UNION) {
    /* 逐 disposable variant：if (self.* is v) { $dispose$M(self.v.&) }。 */
    size_t count = clux_union_member_count(type);
    for (size_t idx = 0; idx < count; idx++) {
      const clux_union_member_t *member = clux_union_get_member(type, idx);
      if (!member || !raii_type_needs_dispose(env, member->type)) {
        continue;
      }
      node_t *call_target = raii_member_access(env, "self", member->name, loc);
      node_t *call =
          call_target
              ? raii_dispose_call_of(env, member->type, call_target, loc)
              : NULL;
      node_t *bare = call ? raii_ident(env, "self", loc) : NULL;
      node_t *deref = bare ? raii_wrap_postfix(env, bare, ".*") : NULL;
      node_t *variant = deref ? raii_ident(env, member->name, loc) : NULL;
      node_t *test =
          variant ? raii_binary(env, "is", deref, variant, loc) : NULL;
      node_t *if_stmt = test ? raii_wrap_if(env, test, call, loc) : NULL;
      if (!if_stmt) {
        return NULL;
      }
      node_add_child(block, if_stmt);
    }
  } else if (kind == CLUX_TYPE_TUPLE) {
    /* 逆序逐 disposable 成员下标转交。 */
    size_t count = clux_tuple_elem_count(type);
    for (size_t e = count; e > 0; e--) {
      clux_type_t *elem = clux_tuple_get_elem(type, e - 1);
      if (!elem || !raii_type_needs_dispose(env, elem)) {
        continue;
      }
      node_t *sub = create_subscript_node(env->facade);
      if (!sub) {
        return NULL;
      }
      raii_synth_loc(sub, loc);
      node_t *bare = raii_ident(env, "self", loc);
      node_t *deref = bare ? raii_wrap_postfix(env, bare, ".*") : NULL;
      node_t *idx = raii_numeric(env, e - 1, loc);
      if (!deref || !idx) {
        return NULL;
      }
      subscript_node_set_base(sub, deref);
      subscript_node_add_arg(sub, idx);
      node_t *call = raii_dispose_call_of(env, elem, sub, loc);
      if (!call) {
        return NULL;
      }
      node_add_child(block, call);
    }
  } else {
    return NULL; /* 谓词保证不可达（cunion/基础/指针等不登记） */
  }
  /* func $dispose$T(self: *T): void { ... } 声明本体。 */
  node_t *fn = create_func_decl_node(env->facade);
  if (!fn) {
    return NULL;
  }
  raii_synth_loc(fn, loc);
  node_t *keyword = raii_symbol(env, "func", loc);
  node_t *name = raii_ident(env, entry->callee, loc);
  if (!keyword || !name) {
    return NULL;
  }
  func_decl_node_set_keyword(fn, keyword);
  func_decl_node_set_name(fn, name);
  func_decl_node_set_generics(fn, NULL);
  func_decl_node_set_captures(fn, NULL);
  node_t *params = create_func_params_node(env->facade);
  node_t *param = create_func_param_node(env->facade);
  if (!params || !param) {
    return NULL;
  }
  raii_synth_loc(param, loc);
  node_t *param_name = raii_ident(env, "self", loc);
  /* 参数类型 *T：前缀一元形态（SYMBOL="*"，RIGHT=类型表达式）。 */
  node_t *base = raii_render_type(env, type, loc);
  node_t *ptr = base ? raii_prefix_expr(env, "*", base, loc) : NULL;
  if (!param_name || !ptr) {
    return NULL;
  }
  func_param_node_set_name(param, param_name);
  func_param_node_set_type(param, ptr);
  func_param_node_set_default(param, NULL);
  func_params_node_add_param(params, param);
  func_decl_node_set_params(fn, params);
  node_t *ret = raii_ident(env, "void", loc);
  if (!ret) {
    return NULL;
  }
  func_decl_node_set_return(fn, ret);
  func_decl_node_set_body(fn, block);
  /* D4 #5（US202612180001）：lifecycle 合成体（$dispose$T / $copy$T /
     $assign$T）在 install 段 sweep 之后产树（表位 13 晚于段层），
     orig/keep 均须本点显式打标。 */
  if (sema_marker_attach_orig_name(env->facade, fn) != 0 ||
      sema_marker_mark_keep(env->facade, fn) != 0) {
    return NULL;
  }
  node_t *stmt = create_stmt_func_node(env->facade);
  if (!stmt) {
    return NULL;
  }
  raii_synth_loc(stmt, loc);
  stmt_func_node_set_func_decl(stmt, fn);
  stmt_func_node_set_export(stmt, NULL);
  stmt_func_node_set_comptime(stmt, NULL);
  return stmt;
}

/* func $copy$T(self: *T, o: *T): void / func $assign$T(...) 合成（#438：
   非平凡 struct 鸭子互赋半边收口，mangle/register/谓词与 $dispose$T
   同构）。CLASS=生命周期钩子体全权（id 叶直调，self_ptr/src_ptr 决定
   按值形参包 .*）；STRUCT=钩子（若有）先执行 + 声明序逐字段：class
   字段=其钩子直调（批3 全局化后可见，不可见保守直通）、非平凡嵌套
   struct 字段=递归同 mode 合成体调用 <prefix>$F(self.f.&, o.f.&)、
   平凡字段=直赋 self.f = o.f。容器字段延后（谓词判 0 不达）。
   两参合成体失败返回 NULL。 */
node_t *raii_synth_copy_assign(raii_env_t *env,
                               const raii_dispose_entry_t *entry,
                               raii_life_mode_t mode) {
  clux_type_t *type = entry->type;
  const location_t *loc = &entry->loc;
  const char *method = raii_life_hook_method(mode);
  clux_type_kind_t kind = clux_type_kind_unwrap(type);
  if (kind != CLUX_TYPE_CLASS && kind != CLUX_TYPE_STRUCT) {
    return NULL; /* 谓词保证不可达（容器款 copy/assign 延后判 0） */
  }
  node_t *block = create_stmt_block_node(env->facade);
  if (!block) {
    return NULL;
  }
  node_set_location(block, loc);
  /* 宿主钩子（若有）先执行：<hook_id>(self[.*], o[.*])。CLASS 宿主
     谓词保证钩子在（缺失=防御失败）。跨型鸭子条目（#444 批次1）跳过
     宿主 __assign__——签名 (self: *A, o: *A) 不接受 o: *B，纯按字段
     转交（非平凡只在具体字段上，钩子转交互补语义）。 */
  raii_hook_t *hook =
      entry->src_type ? NULL
                      : raii_find_hook(env, clux_type_get_name(type), method);
  if (hook) {
    node_t *callee = raii_ident(env, hook->id_name, loc);
    node_t *self_arg = raii_ident(env, "self", loc);
    node_t *src_arg = raii_ident(env, "o", loc);
    node_t *call =
        callee && self_arg && src_arg ? create_call_node(env->facade) : NULL;
    if (!call) {
      return NULL;
    }
    raii_synth_loc(call, loc);
    call_node_set_callee(call, callee);
    if (!hook->self_ptr) {
      self_arg = raii_wrap_postfix(env, self_arg, ".*");
    }
    if (self_arg && !hook->src_ptr) {
      src_arg = raii_wrap_postfix(env, src_arg, ".*");
    }
    if (!self_arg || !src_arg) {
      return NULL;
    }
    call_node_add_arg(call, self_arg);
    call_node_add_arg(call, src_arg);
    node_t *wrap = create_stmt_expr_node(env->facade);
    if (!wrap) {
      return NULL;
    }
    raii_synth_loc(wrap, loc);
    stmt_expr_node_set_expr(wrap, call);
    node_add_child(block, wrap);
  } else if (kind == CLUX_TYPE_CLASS) {
    return NULL; /* 谓词保证不可达——防御 */
  }
  /* struct 声明序逐字段转交（构造序，dispose 的逆序析构之对偶）。 */
  if (kind == CLUX_TYPE_STRUCT) {
    size_t count = clux_struct_field_count(type);
    for (size_t f = 0; f < count; f++) {
      const clux_struct_field_t *field = clux_struct_get_field(type, f);
      if (!field) {
        continue;
      }
      clux_type_kind_t fkind = clux_type_kind_unwrap(field->type);
      raii_hook_t *field_hook =
          fkind == CLUX_TYPE_CLASS
              ? raii_find_hook(env, clux_type_get_name(field->type), method)
              : NULL;
      if (field_hook) {
        /* class 字段=其全局化钩子直调（形参形态按钩子声明）。钩子
           不可见（未全局化）视同平凡：保守直通不破坏。 */
        node_t *callee = raii_ident(env, field_hook->id_name, loc);
        node_t *l = raii_member_access(env, "self", field->name, loc);
        node_t *r = raii_member_access(env, "o", field->name, loc);
        node_t *call = callee && l && r ? create_call_node(env->facade) : NULL;
        if (!call) {
          return NULL;
        }
        raii_synth_loc(call, loc);
        call_node_set_callee(call, callee);
        /* 实参形态：字段访问已是值形态——指针形参包 .&，值形参原样。 */
        if (field_hook->self_ptr) {
          l = raii_wrap_postfix(env, l, ".&");
        }
        if (l && field_hook->src_ptr) {
          r = raii_wrap_postfix(env, r, ".&");
        }
        if (!l || !r) {
          return NULL;
        }
        call_node_add_arg(call, l);
        call_node_add_arg(call, r);
        node_t *wrap = create_stmt_expr_node(env->facade);
        if (!wrap) {
          return NULL;
        }
        raii_synth_loc(wrap, loc);
        stmt_expr_node_set_expr(wrap, call);
        node_add_child(block, wrap);
      } else if (raii_type_needs_life(env, field->type, mode)) {
        /* 非平凡嵌套 struct 字段=递归同 mode 合成体：两参合成本
           (self: *T, o: *T)，字段取址传入 $<mode>$F(self.f.&, o.f.&)。
           register 成分递归保证被调方同批登记合成。 */
        const char *fcallee = raii_life_callee_of(env, field->type, mode);
        node_t *callee_node = fcallee ? raii_ident(env, fcallee, loc) : NULL;
        node_t *l = callee_node
                        ? raii_member_access(env, "self", field->name, loc)
                        : NULL;
        node_t *l_addr = l ? raii_wrap_postfix(env, l, ".&") : NULL;
        node_t *r =
            l_addr ? raii_member_access(env, "o", field->name, loc) : NULL;
        node_t *r_addr = r ? raii_wrap_postfix(env, r, ".&") : NULL;
        node_t *call = r_addr ? create_call_node(env->facade) : NULL;
        if (!call) {
          return NULL;
        }
        raii_synth_loc(call, loc);
        call_node_set_callee(call, callee_node);
        call_node_add_arg(call, l_addr);
        call_node_add_arg(call, r_addr);
        node_t *wrap = create_stmt_expr_node(env->facade);
        if (!wrap) {
          return NULL;
        }
        raii_synth_loc(wrap, loc);
        stmt_expr_node_set_expr(wrap, call);
        node_add_child(block, wrap);
      } else {
        /* 平凡字段直赋：self.f = o.f。 */
        node_t *l = raii_member_access(env, "self", field->name, loc);
        node_t *r = raii_member_access(env, "o", field->name, loc);
        node_t *sym = l && r ? raii_symbol(env, "=", loc) : NULL;
        node_t *assign = sym ? create_assign_node(env->facade) : NULL;
        if (!assign) {
          return NULL;
        }
        raii_synth_loc(assign, loc);
        assign_node_set_left(assign, l);
        assign_node_set_symbol(assign, sym);
        assign_node_set_value(assign, r);
        /* 语句槽协议：表达式须包 STMT_EXPR（裸 assign 子节点 unparse 走
           loc-text 回退，输出残句）。 */
        node_t *wrap = create_stmt_expr_node(env->facade);
        if (!wrap) {
          return NULL;
        }
        raii_synth_loc(wrap, loc);
        stmt_expr_node_set_expr(wrap, assign);
        node_add_child(block, wrap);
      }
    }
  }
  /* func <callee>(self: *T, o: *T): void { ... } 声明本体（两参，
     dispose 单参封装的双参扩展）。 */
  node_t *fn = create_func_decl_node(env->facade);
  if (!fn) {
    return NULL;
  }
  raii_synth_loc(fn, loc);
  node_t *keyword = raii_symbol(env, "func", loc);
  node_t *name = raii_ident(env, entry->callee, loc);
  if (!keyword || !name) {
    return NULL;
  }
  func_decl_node_set_keyword(fn, keyword);
  func_decl_node_set_name(fn, name);
  func_decl_node_set_generics(fn, NULL);
  func_decl_node_set_captures(fn, NULL);
  node_t *params = create_func_params_node(env->facade);
  if (!params) {
    return NULL;
  }
  /* 参数类型 *T：前缀一元形态（SYMBOL="*"，RIGHT=类型表达式）。跨型
     条目 self: *dst / o: *src（字段类型鸭子相等，字段转交面同型）。
     批D 裁决（2026-12-09）：COPY 模式首参改义务通道——copy 构造
     目标未初始化，字段级 TDZ 由帧机制按签名承载；ASSIGN 保持 *T
     （读改写语义）。US202612150001 M1-2：义务通道正身是 *out T
     （out *T 叠加已删除——R1），AST 形态为 * 外层包 out 前缀内层，
     与 parser 产 *out T 同构（unparse/typecheck_type 同款感知）。 */
  node_t *base = raii_render_type(env, type, loc);
  node_t *inner = (mode == RAII_LIFE_COPY && base)
                      ? raii_prefix_expr(env, "out", base, loc)
                      : base;
  node_t *star = inner ? raii_prefix_expr(env, "*", inner, loc) : NULL;
  /* 源参 o 恒为纯 *T（源对象已初始化，读语义）——义务通道 *out T 仅
     首参 self，不得共用 star（M1-2 回归：$copy$T 源参漂移 *out T）。 */
  node_t *src_ptr = base ? raii_prefix_expr(env, "*", base, loc) : NULL;
  if (src_ptr && entry->src_type) {
    node_t *src_base = raii_render_type(env, entry->src_type, loc);
    src_ptr = src_base ? raii_prefix_expr(env, "*", src_base, loc) : NULL;
  }
  const char *param_names[2] = {"self", "o"};
  for (size_t p = 0; p < 2; p++) {
    node_t *param = create_func_param_node(env->facade);
    node_t *param_name = param ? raii_ident(env, param_names[p], loc) : NULL;
    node_t *param_ptr = p == 0 ? star : src_ptr;
    if (!param || !param_name || !param_ptr) {
      return NULL;
    }
    raii_synth_loc(param, loc);
    func_param_node_set_name(param, param_name);
    func_param_node_set_type(param, param_ptr);
    func_param_node_set_default(param, NULL);
    func_params_node_add_param(params, param);
  }
  func_decl_node_set_params(fn, params);
  node_t *ret = raii_ident(env, "void", loc);
  if (!ret) {
    return NULL;
  }
  func_decl_node_set_return(fn, ret);
  func_decl_node_set_body(fn, block);
  /* D4 #5（US202612180001）：lifecycle 合成体（$dispose$T / $copy$T /
     $assign$T）在 install 段 sweep 之后产树（表位 13 晚于段层），
     orig/keep 均须本点显式打标。 */
  if (sema_marker_attach_orig_name(env->facade, fn) != 0 ||
      sema_marker_mark_keep(env->facade, fn) != 0) {
    return NULL;
  }
  node_t *stmt = create_stmt_func_node(env->facade);
  if (!stmt) {
    return NULL;
  }
  raii_synth_loc(stmt, loc);
  stmt_func_node_set_func_decl(stmt, fn);
  stmt_func_node_set_export(stmt, NULL);
  stmt_func_node_set_comptime(stmt, NULL);
  return stmt;
}

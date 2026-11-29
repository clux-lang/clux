#include "sema/pass_ctx.h"
#include "core/string.h"
#include "engine/diag.h"
#include "engine/error.h"
#include "engine/qualifier.h"
#include "engine/type.h"
#include "engine/value.h"
#include "exec/call.h"
#include "exec/exec.h"
#include "parser/node_call.h"
#include "parser/node_decorator.h"
#include "parser/node_program.h"
#include "parser/node_stmt_block.h"
#include "parser/node_stmt_foreach.h"
#include "parser/node_stmt_if.h"
#include "parser/node_stmt_var.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* 语义期 phase_a（delta-design 2.1/2.2，T2+T3 实装）：
   ① 建 exec-1 独立环境（create_clux_context + 调用执行器安装）；
   ② 按源码序遍历 PROGRAM 顶层（工作队列式）——类型/函数级声明
   （func/type/enum/union/struct/bitfield/interface）经 exec_node 安装
   进 exec-1，comptime var 同经 exec_node 求值+登记（函数调用/构造等
   复杂初值天然覆盖）；普通 var/import/extern 不安装（保持 comptime
   引用普通 var 报错的旧语义）。顶层 comptime if 原位解析：臂块语句
   逐条拼接升为模块级后按序接续处理（臂内声明安装/臂内 comptime var
   求值/嵌套 comptime 递归，交织语义）；顶层 comptime foreach 校验+
   展开为单个 STMT_BLOCK 占位（沿旧 generic clone 形态）。
   ③ comptime var 定义从顶层摘除；④ 全树清扫——函数体内等嵌套位的
   comptime if 剪枝（exec-1 环境完整后统一求条件，匹配旧收集时序）/
   comptime foreach 逐元素展开（迭代变量源子树克隆替换）/ 普通 var
   装饰器材质化（func 值→value 槽改写调用链、标记值→透传、TDZ 无
   初值→静默消费；func/type 级声明装饰器本批不动树，切换批收编）；
   ⑤ 全树 LITERAL_IDENTIFIER 按名命中 exec-1 常量表折叠为字面量
   （沿用旧 sema_const_use_collect 按名折叠语义，声明名槽位边缘情形
   同旧不细化）；⑥ 纯深克隆经 arena 门面产固化树（零变换，仅换
   分配通道）。
   本 pass 无论成败消耗输入树：产物归 ctx->arena，工作树/detached
   节点/exec-1 全部就地销毁。错误经 ctx->engine 上报（exec-1 的 diag
   与真 error 值搬运转发，参照 check_error_diag/pipeline_diag_first）。 */

/* STMT_VAR 的 COMPTIME 槽非 NULL 即 comptime var（旧 sema 同判据）。 */
static int phase_a_is_comptime_var(node_t *stmt) {
  return stmt && node_get_kind(stmt) == CLUX_NODE_STMT_VAR &&
         stmt_var_node_get_comptime(stmt) != NULL;
}

/* 类型/函数级声明安装名单：名字与类型经 exec_node 进入 exec-1 的
   作用域（后续 comptime 引用按名 lookup 命中）。普通 var 不在名单
   ——模块级安装只含名字/类型/函数（2026-11-29 定夺）。 */
static int phase_a_is_decl_stmt(node_kind_t kind) {
  switch (kind) {
  case CLUX_NODE_STMT_FUNC:
  case CLUX_NODE_STMT_TYPE:
  case CLUX_NODE_STMT_ENUM:
  case CLUX_NODE_STMT_UNION:
  case CLUX_NODE_STMT_STRUCT:
  case CLUX_NODE_STMT_BITFIELD:
  case CLUX_NODE_STMT_INTERFACE:
    return 1;
  default:
    return 0;
  }
}

/* 真 error：type 为 ERROR 且非 shadow 占位（check.c check_is_real_error
   同判据）。 */
static int phase_a_is_real_error(clux_value_t *value) {
  return value && clux_value_is_error(value) && !clux_value_is_shadow(value);
}

/* exec-1 错误搬运：exec 侧求值已报的 diag 取第一条转发进 ctx->
   engine（runner 已报错则不级联，故搬运后本 pass 直接失败返回）。 */
static int
phase_a_fwd_exec1_diag(pass_ctx_t *ctx, clux_context_t *exec1, node_t *anchor) {
  if (!clux_context_diag_has_error(exec1)) {
    return 0;
  }
  allocator_t *channel = clux_context_get_allocator(ctx->engine);
  string_t *text = clux_diag_to_string(
      (clux_diag_t *)clux_context_get_diag(exec1, 0), channel);
  clux_context_diag(ctx->engine,
                    CLUX_DIAG_ERROR,
                    node_get_location(anchor),
                    "%s",
                    text ? string_get_data(text) : "unknown error");
  if (text) {
    delete_string(&text);
  }
  return 1;
}

/* 真 error 值搬运（check_error_diag 同模式）：raw 里是 clux_error_t*，
   文案经 diag 入列 ctx->engine。 */
static void
phase_a_value_diag(pass_ctx_t *ctx, node_t *anchor, clux_value_t *value) {
  clux_error_t *error = *(clux_error_t **)clux_value_get_raw(value, 0);
  clux_context_diag(ctx->engine,
                    CLUX_DIAG_ERROR,
                    node_get_location(anchor),
                    "%s",
                    error_get_message(error));
}

/* ---- T3：comptime if 剪枝 / comptime foreach 展开 / var 装饰器材质化 ---- */

static node_t *phase_a_clone_pending(allocator_t *allocator,
                                     node_t *src,
                                     const char *subst_name,
                                     node_t *subst_src);

/* CTFE 结果判真（旧 sema_const_truthy 同域）：BOOL 按布尔、INT 按窄宽
   读出非零、FLOAT 按数值非零；其余类型（STR/struct 等）不可作条件，
   返回 -1 交调用方报错（实现期校正，回写 delta-design）。 */
static int phase_a_value_truthy(clux_value_t *value) {
  clux_type_t *type = clux_value_get_type(value);
  void *raw = clux_value_get_raw(value, 0);
  if (!raw) {
    return -1;
  }
  switch (clux_type_get_kind(type)) {
  case CLUX_TYPE_BOOL:
    return *(bool *)raw ? 1 : 0;
  case CLUX_TYPE_I8:
    return *(int8_t *)raw != 0;
  case CLUX_TYPE_I16:
    return *(int16_t *)raw != 0;
  case CLUX_TYPE_I32:
    return *(int32_t *)raw != 0;
  case CLUX_TYPE_I64:
    return *(int64_t *)raw != 0;
  case CLUX_TYPE_ISIZE:
    return *(intptr_t *)raw != 0;
  case CLUX_TYPE_U8:
    return *(uint8_t *)raw != 0;
  case CLUX_TYPE_U16:
    return *(uint16_t *)raw != 0;
  case CLUX_TYPE_U32:
    return *(uint32_t *)raw != 0;
  case CLUX_TYPE_U64:
    return *(uint64_t *)raw != 0;
  case CLUX_TYPE_USIZE:
    return *(size_t *)raw != 0;
  case CLUX_TYPE_F32:
    return *(float *)raw != 0.0f;
  case CLUX_TYPE_F64:
    return *(double *)raw != 0.0;
  default:
    return -1;
  }
}

/* comptime if 解析（§2.5）：沿 else-if 链（ELSE 槽为嵌套 COMPTIME_IF）
   在 exec-1 逐条件求值追到最终选中臂；命中臂从外壳 if 槽位摘下
   （槽置 NULL，所有权移交调用方），假臂无 else 返回 *out_arm=NULL=
   整条摘除。条件求值 error / 值不可判真 → ERROR diag 中止。
   返回 0 成功 / -1 失败（diag 已报）。 */
static int phase_a_resolve_if(pass_ctx_t *ctx,
                              clux_context_t *exec1,
                              node_t *stmt,
                              node_t **out_arm) {
  node_t *cur = stmt;
  *out_arm = NULL;
  while (node_get_kind(cur) == CLUX_NODE_STMT_COMPTIME_IF) {
    node_t *cond = stmt_if_node_get_condition(cur);
    if (!cond) {
      clux_context_diag(ctx->engine,
                        CLUX_DIAG_ERROR,
                        node_get_location(cur),
                        "comptime if requires a condition");
      return -1;
    }
    clux_value_t *value = exec_operand(exec1, cond);
    if (phase_a_fwd_exec1_diag(ctx, exec1, cond)) {
      return -1;
    }
    if (phase_a_is_real_error(value)) {
      phase_a_value_diag(ctx, cond, value);
      return -1;
    }
    int truthy = value ? phase_a_value_truthy(value) : -1;
    if (truthy < 0) {
      clux_context_diag(ctx->engine,
                        CLUX_DIAG_ERROR,
                        node_get_location(cond),
                        "comptime if condition is not a compile-time bool, "
                        "int, or float value");
      return -1;
    }
    int take_then = truthy != 0;
    node_t *arm =
        take_then ? stmt_if_node_get_then(cur) : stmt_if_node_get_else(cur);
    if (!arm) {
      *out_arm = NULL; /* 假臂无 else：整条摘除 */
      return 0;
    }
    if (node_get_kind(arm) != CLUX_NODE_STMT_COMPTIME_IF) {
      /* 选中臂脱离外壳（未选臂随外壳销毁由调用方负责） */
      node_set_child(
          cur, take_then ? CLUX_STMT_IF_THEN : CLUX_STMT_IF_ELSE, NULL);
      *out_arm = arm;
      return 0;
    }
    cur = arm; /* else-if 链：嵌套 COMPTIME_IF 继续解析 */
  }
  *out_arm = cur;
  return 0;
}

/* 名字形态（旧 sema_node_is_name_form 同判据）：零 children 且
   SYMBOL / LITERAL_IDENTIFIER。 */
static int phase_a_is_name_form(node_t *node) {
  return node && vec_get_size(node_get_children(node)) == 0 &&
         (node_get_kind(node) == CLUX_NODE_SYMBOL ||
          node_get_kind(node) == CLUX_NODE_LITERAL_IDENTIFIER);
}

/* comptime foreach 展开（§2.6）：校验 iterable 为 EXPR_TUPLE 字面、
   迭代变量为名字形态（两违约沿用旧 walk 文案），随后逐元素克隆 body
   （迭代变量按名替换为元素源子树克隆，文本匹配无遮蔽分析——挂起态
   同旧 subst 协议），克隆体插入 siblings 的 at 起始位置（原位顶替
   foreach 语句；调用方须先摘下 foreach 本体）。
   返回 0 成功 / -1 失败（diag 已报）。 */
static int phase_a_expand_foreach_into(pass_ctx_t *ctx,
                                       allocator_t *channel,
                                       node_t *stmt,
                                       vec_t *siblings,
                                       size_t at) {
  node_t *iterable = stmt_foreach_node_get_iterable(stmt);
  if (!iterable || node_get_kind(iterable) != CLUX_NODE_EXPR_TUPLE) {
    clux_context_diag(ctx->engine,
                      CLUX_DIAG_ERROR,
                      node_get_location(stmt),
                      "comptime foreach requires a tuple literal iterable");
    return -1;
  }
  if (!phase_a_is_name_form(stmt_foreach_node_get_name(stmt))) {
    clux_context_diag(ctx->engine,
                      CLUX_DIAG_ERROR,
                      node_get_location(stmt),
                      "comptime foreach requires an identifier iteration "
                      "variable");
    return -1;
  }
  node_t *body = stmt_foreach_node_get_body(stmt);
  if (!body) {
    return 0; /* 容错：无体无可展开 */
  }
  char *name = location_get(node_get_location(stmt_foreach_node_get_name(stmt)),
                            channel);
  if (!name) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return -1;
  }
  vec_t *elems = node_get_children(iterable);
  size_t inserted = 0;
  for (size_t idx = 0; idx < vec_get_size(elems); idx++) {
    node_t *elem = (node_t *)vec_get(elems, idx);
    if (!elem) {
      continue;
    }
    node_t *copy = phase_a_clone_pending(channel, body, name, elem);
    if (!copy) {
      allocator_free(channel, (void **)&name);
      clux_context_diag(
          ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
      return -1;
    }
    vec_insert(siblings, at + inserted, copy);
    inserted++;
  }
  allocator_free(channel, (void **)&name);
  return 0;
}

/* 普通 var 装饰器材质化（exec_apply_decorator 协议，编译期计算裁决
   2026-11-28）：装饰器表达式经 exec-1 求值——func 值→value 槽改写为
   CALL(装饰器表达式克隆, 原值)（源码序链式 [[d1]][[d2]] v → d2(d1(v))，
   同 exec 应用序）；非 func 值（编译期标记）→ 透传，树无变化；
   TDZ（= undefined）/无初值→ 不求值不包装（同旧 exec 跳过语义）。
   处理后装饰器节点全部消费（phase_a 出口无 var 装饰器残留）。
   求值 error → ERROR diag 中止。func/type 级声明装饰器不在本通道
   （运行期 exec 安装天然应用，切换批评估收编——delta-design 2.9）。
   返回 0 成功 / -1 失败（diag 已报）。 */
static int phase_a_decorate_var(pass_ctx_t *ctx,
                                clux_context_t *exec1,
                                allocator_t *channel,
                                node_t *var) {
  size_t count = stmt_var_node_get_decorator_count(var);
  if (count == 0) {
    return 0;
  }
  node_t *value = stmt_var_node_get_value(var);
  if (value && node_get_kind(value) != CLUX_NODE_LITERAL_UNDEFINED) {
    for (size_t idx = 0; idx < count; idx++) {
      node_t *dec = stmt_var_node_get_decorator(var, idx);
      node_t *expr = dec ? decorator_node_get_expr(dec) : NULL;
      if (!expr) {
        clux_context_diag(ctx->engine,
                          CLUX_DIAG_ERROR,
                          node_get_location(dec ? dec : var),
                          "decorator requires an expression");
        return -1;
      }
      clux_value_t *wrapper = exec_operand(exec1, expr);
      if (phase_a_fwd_exec1_diag(ctx, exec1, expr)) {
        return -1;
      }
      if (phase_a_is_real_error(wrapper)) {
        phase_a_value_diag(ctx, expr, wrapper);
        return -1;
      }
      if (!wrapper) {
        clux_context_diag(ctx->engine,
                          CLUX_DIAG_ERROR,
                          node_get_location(expr),
                          "decorator evaluation failed");
        return -1;
      }
      if (clux_type_kind_unwrap(clux_value_get_type(wrapper)) !=
          CLUX_TYPE_FUNC) {
        continue; /* 标记值：透传消费 */
      }
      node_t *callee = phase_a_clone_pending(channel, expr, NULL, NULL);
      node_t *call = create_call_node(channel);
      if (!callee || !call) {
        delete_node(&callee);
        delete_node(&call);
        clux_context_diag(
            ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
        return -1;
      }
      node_set_location(call, node_get_location(expr));
      call_node_set_callee(call, callee);
      call_node_add_arg(call, value);
      stmt_var_node_set_value(var, call);
      value = call;
    }
  }
  /* 装饰器节点消费：逐个即删 + 槽位截断（node_resize_children 不释放，
     删除须显式先行）。 */
  for (size_t idx = 0; idx < count; idx++) {
    node_t *dec = stmt_var_node_get_decorator(var, idx);
    delete_node(&dec);
  }
  node_resize_children(var, CLUX_STMT_VAR_FIRST_DECORATOR);
  return 0;
}

/* 全树清扫（步骤④）：函数体内等嵌套位的 comptime if/foreach 处理 +
   任意位置普通 var 装饰器材质化。顶层 comptime 已在主循环解析，本
   通道只走嵌套位（exec-1 环境完整后统一求值，匹配旧 walk 全量收集
   时序）。语句位 comptime if 换选中臂块/整条摘除；comptime foreach
   逐元素 body 块原位展开（兄弟语句位逐份拼接，不包块——旧
   sema_expand_comptime_foreach_into 同形态）。
   返回 0 成功 / -1 失败（diag 已报）。 */
static int phase_a_sweep(pass_ctx_t *ctx,
                         clux_context_t *exec1,
                         allocator_t *channel,
                         node_t *node) {
  if (!node) {
    return 0;
  }
  if (node_get_kind(node) == CLUX_NODE_STMT_VAR &&
      !phase_a_is_comptime_var(node) &&
      phase_a_decorate_var(ctx, exec1, channel, node) != 0) {
    return -1;
  }
  vec_t *children = node_get_children(node);
  size_t idx = 0;
  while (idx < vec_get_size(children)) {
    node_t *child = (node_t *)vec_get(children, idx);
    if (!child) {
      idx++;
      continue;
    }
    node_kind_t kind = node_get_kind(child);
    if (kind == CLUX_NODE_STMT_COMPTIME_IF) {
      node_t *arm = NULL;
      if (phase_a_resolve_if(ctx, exec1, child, &arm) != 0) {
        return -1;
      }
      if (arm) {
        node_set_child(node, idx, arm); /* 换槽建父子关系，臂块占语句位 */
        delete_node(&child);            /* 未选臂随外壳销毁 */
        if (phase_a_sweep(ctx, exec1, channel, arm) != 0) {
          return -1;
        }
      } else {
        node_t *removed = (node_t *)vec_erase(children, idx);
        delete_node(&removed);
        continue; /* 后续语句前移，idx 不动 */
      }
      continue;
    }
    if (kind == CLUX_NODE_STMT_COMPTIME_FOREACH) {
      vec_erase(children, idx); /* 先摘 foreach 本体再原位展开 */
      int failed =
          phase_a_expand_foreach_into(ctx, channel, child, children, idx);
      delete_node(&child);
      if (failed != 0) {
        return -1;
      }
      continue; /* 展开体各份占语句位，idx 不动逐份处理 */
    }
    if (phase_a_sweep(ctx, exec1, channel, child) != 0) {
      return -1;
    }
    idx++;
  }
  return 0;
}

/* ---- 值 → 字面量渲染（render.c sema_render_const 同算法） ---- */

/* 整数按 kind 宽度读取：引擎按自然宽度 memcpy 存储，i8 负值须按窄宽
   读出再符号扩展（memcpy 进 int64 高位补零会把 -128 读成 128）。 */
static int
phase_a_render_int(clux_type_t *type, void *raw, char *buf, size_t cap) {
  long long sval = 0;
  unsigned long long uval = 0;
  int is_signed = 1;
  switch (clux_type_get_kind(type)) {
  case CLUX_TYPE_I8:
    sval = *(int8_t *)raw;
    break;
  case CLUX_TYPE_I16:
    sval = *(int16_t *)raw;
    break;
  case CLUX_TYPE_I32:
    sval = *(int32_t *)raw;
    break;
  case CLUX_TYPE_I64:
    sval = *(int64_t *)raw;
    break;
  case CLUX_TYPE_ISIZE:
    sval = (long long)*(intptr_t *)raw;
    break;
  case CLUX_TYPE_U8:
    uval = *(uint8_t *)raw;
    is_signed = 0;
    break;
  case CLUX_TYPE_U16:
    uval = *(uint16_t *)raw;
    is_signed = 0;
    break;
  case CLUX_TYPE_U32:
    uval = *(uint32_t *)raw;
    is_signed = 0;
    break;
  case CLUX_TYPE_U64:
    uval = *(uint64_t *)raw;
    is_signed = 0;
    break;
  case CLUX_TYPE_USIZE:
    uval = (unsigned long long)*(size_t *)raw;
    is_signed = 0;
    break;
  default:
    return 0;
  }
  const char *suffix = clux_type_get_name(type);
  if (!suffix) {
    suffix = "i32";
  }
  int len = is_signed ? snprintf(buf, cap, "%lld%s", sval, suffix)
                      : snprintf(buf, cap, "%llu%s", uval, suffix);
  return len > 0 && (size_t)len < cap;
}

/* 字符串渲染：带引号 + 常见转义（\" \\ \n \t \r）；其余控制字符
   渲染失败（语法层转义域保守对齐）；UTF-8 字节原样保留。先数长度
   再填充，文本进 pass arena。 */
static char *phase_a_render_str_text(pass_ctx_t *ctx, const char *str) {
  size_t extra = 0;
  for (const char *p = str; *p; p++) {
    unsigned char c = (unsigned char)*p;
    if (c == '"' || c == '\\' || c == '\n' || c == '\t' || c == '\r') {
      extra += 2;
    } else if (c < 0x20 || c == 0x7f) {
      return NULL;
    } else {
      extra += 1;
    }
  }
  if (extra + 3 < extra) {
    return NULL;
  }
  char *out = pass_arena_alloc(ctx->arena, extra + 3);
  if (!out) {
    return NULL;
  }
  size_t pos = 0;
  out[pos++] = '"';
  for (const char *p = str; *p; p++) {
    char c = *p;
    if (c == '"' || c == '\\') {
      out[pos++] = '\\';
      out[pos++] = c;
    } else if (c == '\n') {
      out[pos++] = '\\';
      out[pos++] = 'n';
    } else if (c == '\t') {
      out[pos++] = '\\';
      out[pos++] = 't';
    } else if (c == '\r') {
      out[pos++] = '\\';
      out[pos++] = 'r';
    } else {
      out[pos++] = c;
    }
  }
  out[pos++] = '"';
  out[pos] = '\0';
  return out;
}

/* 值 → 字面量节点（经 arena 门面分配）：I8..USIZE/F32/F64/BOOL/
   STR 可字面量化，其余（struct 构造值/func 值等）返回 NULL 交调用
   方报错。loc = 引用点 loc 浅拷 + begin/end.offset 改指 arena 文本
   + synthetic 标记（unparse 按区间原文输出，roundtrip 天然成立；
   check 的 '$' 名字检查对合成标记豁免）。 */
static node_t *phase_a_render_literal(pass_ctx_t *ctx,
                                      allocator_t *facade,
                                      clux_value_t *value,
                                      const location_t *ref) {
  clux_type_t *type = clux_value_get_type(value);
  clux_type_kind_t kind = clux_type_get_kind(type);
  void *raw = clux_value_get_raw(value, 0);
  if (!raw) {
    return NULL;
  }
  char buf[64];
  node_kind_t node_kind = CLUX_NODE_LITERAL_NUMERIC;
  const char *text = buf;
  char *owned = NULL;
  size_t text_len;
  switch (kind) {
  case CLUX_TYPE_I8:
  case CLUX_TYPE_I16:
  case CLUX_TYPE_I32:
  case CLUX_TYPE_I64:
  case CLUX_TYPE_ISIZE:
  case CLUX_TYPE_U8:
  case CLUX_TYPE_U16:
  case CLUX_TYPE_U32:
  case CLUX_TYPE_U64:
  case CLUX_TYPE_USIZE:
    if (!phase_a_render_int(type, raw, buf, sizeof(buf))) {
      return NULL;
    }
    break;
  case CLUX_TYPE_F32:
  case CLUX_TYPE_F64: {
    double num = kind == CLUX_TYPE_F32 ? (double)*(float *)raw : *(double *)raw;
    const char *suffix = clux_type_get_name(type);
    if (!suffix) {
      suffix = "f32";
    }
    int len = snprintf(buf, sizeof(buf), "%.17g", num);
    bool needs_dot =
        len > 0 && !strchr(buf, '.') && !strchr(buf, 'e') && !strchr(buf, 'E');
    if (len <= 0 ||
        (size_t)len + (needs_dot ? 2 : 0) + strlen(suffix) >= sizeof(buf)) {
      return NULL;
    }
    if (needs_dot) {
      buf[len] = '.';
      buf[len + 1] = '\0';
    }
    strcat(buf, suffix);
    break;
  }
  case CLUX_TYPE_BOOL:
    node_kind = CLUX_NODE_LITERAL_BOOLEAN;
    text = *(bool *)raw ? "true" : "false";
    break;
  case CLUX_TYPE_STR: {
    node_kind = CLUX_NODE_LITERAL_STRING;
    owned = phase_a_render_str_text(ctx, *(char **)raw);
    if (!owned) {
      return NULL;
    }
    text = owned;
    break;
  }
  default:
    return NULL; /* 不可字面量化（struct 构造/func 值等） */
  }
  text_len = strlen(text);
  /* 确保区间文本落在 arena：buf 栈文本复制一份进本 pass arena
     （owned 已在 arena）。 */
  if (!owned) {
    owned = pass_arena_alloc(ctx->arena, text_len + 1);
    if (!owned) {
      return NULL;
    }
    memcpy(owned, text, text_len + 1);
  }
  node_t *node = create_node(facade, node_kind);
  if (!node) {
    return NULL;
  }
  location_t loc = *ref;
  loc.begin.offset = owned;
  loc.end.offset = owned + text_len;
  location_mark_synthetic(&loc);
  node_set_location(node, &loc);
  return node;
}

/* ---- 步骤⑥：纯深克隆（零变换，分配通道经 arena 门面） ---- */

/* 深克隆（挂起替换态，§2.6 展开机制）：命中迭代变量名字的
   LITERAL_IDENTIFIER 替换为元素源子树克隆（文本匹配无遮蔽分析）；
   元素克隆期间解除挂起防自引用（旧 subst 挂起/恢复协议）。
   subst_name 为 NULL 即纯克隆。分配通道由调用方决定：步骤⑥ 传
   arena 门面（固化树），T3 展开通道传工作树 channel（中间产物，
   随步骤⑥二次克隆后由工作树销毁回收）。 */
static node_t *phase_a_clone_pending(allocator_t *allocator,
                                     node_t *src,
                                     const char *subst_name,
                                     node_t *subst_src) {
  if (!src) {
    return NULL;
  }
  if (subst_name && node_get_kind(src) == CLUX_NODE_LITERAL_IDENTIFIER) {
    char *text = location_get(node_get_location(src), allocator);
    if (text) {
      int match = strcmp(text, subst_name) == 0;
      allocator_free(allocator, (void **)&text);
      if (match) {
        return phase_a_clone_pending(allocator, subst_src, NULL, NULL);
      }
    }
  }
  node_t *out = create_node(allocator, node_get_kind(src));
  if (!out) {
    return NULL;
  }
  node_set_location(out, node_get_location(src));
  vec_t *children = node_get_children(src);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    if (!vec_get(children, idx)) {
      node_add_child(out, NULL); /* NULL 槽保留下标（同 clone.c 协议） */
      continue;
    }
    node_t *child = phase_a_clone_pending(
        allocator, (node_t *)vec_get(children, idx), subst_name, subst_src);
    if (!child) {
      return NULL; /* 半成品归 arena destroy/工作树销毁，调用方按失败处理 */
    }
    node_add_child(out, child);
  }
  return out;
}

static node_t *phase_a_clone_tree(allocator_t *facade, node_t *src) {
  return phase_a_clone_pending(facade, src, NULL, NULL);
}

/* ---- 步骤④：全树按名折叠 ---- */

/* names 命中判定 + 折叠替换：identifier 命中常量表 → lookup 取值
   渲染 → node_set_child 原位替换（自动设 parent）→ 旧节点即删。
   返回 0 成功 / -1 失败（diag 已报）。 */
static int phase_a_fold_children(pass_ctx_t *ctx,
                                 clux_context_t *exec1,
                                 allocator_t *facade,
                                 vec_t *names,
                                 node_t *node) {
  if (!node) {
    return 0;
  }
  vec_t *children = node_get_children(node);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    node_t *child = (node_t *)vec_get(children, idx);
    if (!child) {
      continue;
    }
    if (node_get_kind(child) == CLUX_NODE_LITERAL_IDENTIFIER &&
        vec_get_size(names) > 0) {
      allocator_t *channel = clux_context_get_allocator(ctx->engine);
      char *name = location_get(node_get_location(child), channel);
      const char *hit = NULL;
      if (name) {
        for (size_t n = 0; n < vec_get_size(names); n++) {
          const char *entry = (const char *)vec_get(names, n);
          if (entry && strcmp(entry, name) == 0) {
            hit = entry;
            break;
          }
        }
        allocator_free(channel, (void **)&name);
      }
      if (hit) {
        clux_value_t *value =
            clux_context_lookup(exec1, hit, node_get_location(child));
        if (phase_a_fwd_exec1_diag(ctx, exec1, child)) {
          return -1;
        }
        if (phase_a_is_real_error(value)) {
          phase_a_value_diag(ctx, child, value);
          return -1;
        }
        node_t *lit = phase_a_render_literal(
            ctx, facade, value, node_get_location(child));
        if (!lit) {
          clux_context_diag(ctx->engine,
                            CLUX_DIAG_ERROR,
                            node_get_location(child),
                            "cannot fold comptime constant '%s' to a literal",
                            hit);
          return -1;
        }
        node_set_child(node, idx, lit);
        delete_node(&child); /* 旧 identifier 即删（不再进 detached） */
        continue;            /* 字面量无 children，无需递归 */
      }
    }
    if (phase_a_fold_children(ctx, exec1, facade, names, child) != 0) {
      return -1;
    }
  }
  return 0;
}

/* ---- pass 入口 ---- */

node_t *pass_phase_a(pass_ctx_t *ctx, node_t *tree_in) {
  if (!ctx || !tree_in) {
    if (tree_in) {
      delete_node(&tree_in); /* 消耗输入树契约：失败路径同样销毁 */
    }
    return NULL;
  }
  clux_context_t *engine = ctx->engine;
  allocator_t *channel = clux_context_get_allocator(engine);
  vec_t *names = create_vec(channel); /* comptime var 名表（借用顺序表） */
  clux_context_t *exec1 = NULL;
  node_t *out = NULL;
  if (!names) {
    clux_context_diag(engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    goto fail;
  }
  /* ① exec-1 独立环境：与语义 ctx 完全隔离的求值上下文。 */
  exec1 = create_clux_context(channel);
  if (!exec1) {
    clux_context_diag(engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    goto fail;
  }
  exec_call_install_executor(exec1);

  /* ② 源码序工作队列：声明安装 + comptime var 求值入常量表（后定义
     引用先定义，exec 侧作用域链天然承载顺序语义）。顶层 comptime if
     原位解析——选中臂语句拼接升模块级后按序接续处理（交织语义）；
     顶层 comptime foreach 校验+展开为单个 STMT_BLOCK 占位（沿旧
     generic-clone 顶层包块形态）。 */
  {
    vec_t *prog = node_get_children(tree_in);
    size_t idx = 0;
    while (idx < vec_get_size(prog)) {
      node_t *stmt = (node_t *)vec_get(prog, idx);
      if (!stmt) {
        idx++;
        continue;
      }
      node_kind_t kind = node_get_kind(stmt);
      if (kind == CLUX_NODE_STMT_COMPTIME_IF) {
        node_t *arm = NULL;
        if (phase_a_resolve_if(ctx, exec1, stmt, &arm) != 0) {
          goto fail;
        }
        vec_erase(prog, idx); /* 先摘本节点再拼臂内容，idx 不动接续处理 */
        if (arm) {
          vec_t *arm_children = node_get_children(arm);
          size_t arm_count = vec_get_size(arm_children);
          for (size_t a = 0; a < arm_count; a++) {
            vec_insert(prog, idx + a, vec_get(arm_children, a));
          }
          node_resize_children(arm, 0); /* 借出后脱钩，壳槽位随壳释放 */
          delete_node(&arm);
        }
        delete_node(&stmt);
        continue;
      }
      if (kind == CLUX_NODE_STMT_COMPTIME_FOREACH) {
        node_t *block = create_stmt_block_node(channel);
        if (!block) {
          clux_context_diag(
              engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
          goto fail;
        }
        node_set_location(block, node_get_location(stmt));
        if (phase_a_expand_foreach_into(
                ctx, channel, stmt, node_get_children(block), 0) != 0) {
          delete_node(&block);
          goto fail;
        }
        vec_erase(prog, idx);
        vec_insert(prog, idx, block);
        delete_node(&stmt);
        idx++; /* 展开块为普通语句占位，队列不进入块内部 */
        continue;
      }
      int is_comptime = phase_a_is_comptime_var(stmt);
      if (!is_comptime && !phase_a_is_decl_stmt(kind)) {
        idx++; /* 普通 var/import/extern：不安装（引用即报错语义保持） */
        continue;
      }
      if (is_comptime && !stmt_var_node_get_value(stmt)) {
        node_t *name_node = stmt_var_node_get_name(stmt);
        clux_context_diag(engine,
                          CLUX_DIAG_ERROR,
                          node_get_location(stmt),
                          "comptime variable requires an initializer");
        (void)name_node;
        goto fail;
      }
      clux_value_t *value = exec_node(exec1, stmt);
      if (phase_a_fwd_exec1_diag(ctx, exec1, stmt)) {
        goto fail;
      }
      if (phase_a_is_real_error(value)) {
        phase_a_value_diag(ctx, stmt, value);
        goto fail;
      }
      if (is_comptime) {
        node_t *name_node = stmt_var_node_get_name(stmt);
        char *name = location_get(node_get_location(name_node), channel);
        if (!name || !value) {
          if (name) {
            allocator_free(channel, (void **)&name);
          }
          clux_context_diag(engine,
                            CLUX_DIAG_ERROR,
                            node_get_location(stmt),
                            "comptime variable declaration failed");
          goto fail;
        }
        vec_push(names, name);
      }
      idx++;
    }
  }

  /* ③ comptime var 定义摘除：倒序 vec_erase（迭代器安全），语句
     整树即删。 */
  {
    vec_t *children = node_get_children(tree_in);
    for (size_t idx = vec_get_size(children); idx-- > 0;) {
      node_t *stmt = (node_t *)vec_get(children, idx);
      if (phase_a_is_comptime_var(stmt)) {
        node_t *removed = (node_t *)vec_erase(children, idx);
        delete_node(&removed);
      }
    }
  }

  /* ④ 全树清扫（exec-1 环境已完整）：嵌套位 comptime if 统一剪枝
     （匹配旧 walk 全量收集时序）/ 嵌套 comptime foreach 逐元素 body
     块兄弟位展开（不包块，沿旧 expand_into 形态）/ 任意位置普通 var
     装饰器材质化（func 值改写调用链，标记值透传，TDZ 静默消费）。 */
  if (phase_a_sweep(ctx, exec1, channel, tree_in) != 0) {
    goto fail;
  }

  /* ⑤ 全树按名折叠：命中常量表的引用点替换为字面量（arena 终态
     节点，delete 工作树时 free 为 no-op，归 arena destroy 批量释放）。 */
  {
    allocator_t *facade = pass_arena_facade(ctx->arena);
    if (!facade) {
      clux_context_diag(
          engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
      goto fail;
    }
    if (phase_a_fold_children(ctx, exec1, facade, names, tree_in) != 0) {
      goto fail;
    }
    /* ⑥ 纯深克隆产固化树（零变换，经门面全部落进本 pass arena）。 */
    out = phase_a_clone_tree(facade, tree_in);
    if (!out) {
      clux_context_diag(
          engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
      goto fail;
    }
  }

  /* 收尾：工作树销毁 + 名表/exec-1 释放。arena 替换节点（字面量）
     free 走门面 no-op 无泄漏，其内存归 arena destroy。 */
  delete_node(&tree_in);
  for (size_t idx = 0; idx < vec_get_size(names); idx++) {
    char *name = (char *)vec_get(names, idx);
    allocator_free(channel, (void **)&name);
  }
  delete_vec(&names);
  delete_clux_context(&exec1);
  return out;

fail:
  if (tree_in) {
    delete_node(&tree_in);
  }
  if (names) {
    for (size_t idx = 0; idx < vec_get_size(names); idx++) {
      char *name = (char *)vec_get(names, idx);
      allocator_free(channel, (void **)&name);
    }
    delete_vec(&names);
  }
  delete_clux_context(&exec1);
  return NULL;
}

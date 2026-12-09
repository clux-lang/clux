/* check-1（delta-design 2.2 语义期值/表达式检查）：check.c 值/表达式
   半部的管线内副本——算法零改写搬运（check_expr/check_call_value/
   check_stmt/check_func_decl/check_module_register/check_decorator 家族
   原样复制，static 符号 TU 内隔离），差异仅编排入口：检查域从旧
   旧 walk 期收集表检查域换为 phase_a
   交付的固化树顶层（T4 物化实例体已拼树尾，instance_bodies 恒空）。
   编排位置：T1.4 起为管线第 2 表位 typecheck 层（pass_typecheck，本
   文件尾部）——phase_a ⑥ 深克隆产固化树后对之全树演算（用户裁决
   2026-11-30：type_results 按节点指针记录，克隆后检查使 N2/N3 的
   sema_get_node_type 查询天然命中固化树节点；delta-design 2.2 的
   「check-1 → 克隆」顺序描述随 T5 回写为「克隆 → check-1」），其后
   紧随 T7a 收尾挂载（mount 消费 type_results，同层保序）。演算
   环境为主 engine（与旧管线同环境：名字登记进 module scope、diag
   直达、type_results/dfa 栈/return_type 共用主 sema 字段）。旧
   check.c 编排入口已随 T12 切换批删除。
   以下为 check.c 原头注释（算法语义全述，照旧生效）：§8.8 P7 + P8
   类型环境 + 名字解析 + 表达式 shadow 推断——第一遍按声明序把模块级
   名字登记进 module scope；第二遍逐函数体建帧；表达式按 shadow 演算
   产出类型结果（引擎槽位对 shadow 输出 shadow，无副作用）；非法调用点
   报 diag；错误全收集不 fast-fail；值登记全部走 create_* 通道；装饰器
   检查协议与 exec_apply_decorator 对齐（标记类透传、消息逐字一致）。 */
#include "sema/sema_internal.h"
#include "sema/pipeline.h"
#include "core/allocator.h"
#include "core/error.h"
#include "core/location.h"
#include "core/vec.h"
#include "engine/bitfield.h"
#include "engine/class.h"
#include "engine/enum.h"
#include "engine/error.h"
#include "engine/ptr.h"
#include "engine/qualifier.h"
#include "engine/scope.h"
#include "engine/cunion.h"
#include "engine/interface_type.h"
#include "engine/struct.h"
#include "engine/type.h"
#include "engine/union.h"
#include "engine/array.h"
#include "engine/optional.h"
#include "engine/out.h"
#include "engine/slice.h"
#include "engine/tuple.h"
#include "engine/value.h"
#include "parser/node_assign.h"
#include "parser/node_binary.h"
#include "parser/node_bitfield_decl.h"
#include "parser/node_bitfield_field.h"
#include "parser/node_builtin.h"
#include "parser/node_call.h"
#include "parser/node_class_decl.h"
#include "parser/node_class_member.h"
#include "parser/node_construct.h"
#include "parser/node_construct_field.h"
#include "parser/node_decorator.h"
#include "parser/node_enum_decl.h"
#include "parser/node_enum_variant.h"
#include "parser/node_field.h"
#include "parser/node_func_capture.h"
#include "parser/node_func_decl.h"
#include "parser/node_func_param.h"
#include "parser/node_generic_param.h"
#include "parser/node_group.h"
#include "parser/node_interface_decl.h"
#include "parser/node_program.h"
#include "parser/node_rest.h"
#include "parser/node_slice.h"
#include "parser/node_stmt_assert.h"
#include "parser/node_stmt_bitfield.h"
#include "parser/node_stmt_block.h"
#include "parser/node_stmt_defer.h"
#include "parser/node_stmt_do_while.h"
#include "parser/node_stmt_enum.h"
#include "parser/node_stmt_expr.h"
#include "parser/node_stmt_extern_cfunc.h"
#include "parser/node_stmt_extern_var.h"
#include "parser/node_stmt_for.h"
#include "parser/node_stmt_foreach.h"
#include "parser/node_stmt_func.h"
#include "parser/node_stmt_if.h"
#include "parser/node_stmt_class.h"
#include "parser/node_stmt_interface.h"
#include "parser/node_stmt_return.h"
#include "parser/node_stmt_static_assert.h"
#include "parser/node_stmt_struct.h"
#include "parser/node_stmt_switch.h"
#include "parser/node_stmt_type.h"
#include "parser/node_stmt_union.h"
#include "parser/node_stmt_var.h"
#include "parser/node_stmt_while.h"
#include "parser/node_struct_decl.h"
#include "parser/node_struct_member.h"
#include "parser/node_subscript.h"
#include "parser/node_switch_branch.h"
#include "parser/node_ternary.h"
#include "parser/node_tuple.h"
#include "parser/node_union.h"
#include <stdlib.h>
#include <string.h>

static void check_stmt(clux_sema_t *sema, node_t *stmt);
static clux_value_t *check_expr(clux_sema_t *sema, node_t *node);
static void check_func_decl(clux_sema_t *sema, node_t *decl);
static clux_type_t *
check_func_signature(clux_sema_t *sema, node_t *decl, int report);
static clux_type_t *
check_decorator(clux_sema_t *sema, node_t *decorator, clux_type_t *subject);

/* ---- 基础提取 ---- */

/* 名字提取：location 文本拷贝（调用方 allocator_free）。 */
static char *check_name_of(allocator_t *allocator, node_t *node) {
  if (!node) {
    return NULL;
  }
  return location_get(node_get_location(node), allocator);
}

/* 名字形态：无孩子叶子且 kind ∈ {SYMBOL, LITERAL_IDENTIFIER}。 */
static int check_is_name_form(node_t *node) {
  if (!node) {
    return 0;
  }
  node_kind_t kind = node_get_kind(node);
  if (kind != CLUX_NODE_SYMBOL && kind != CLUX_NODE_LITERAL_IDENTIFIER) {
    return 0;
  }
  return vec_get_size(node_get_children(node)) == 0;
}

/* 丢弃绑定 '_'（保留名）：仅可作纯 '=' 赋值目标——无需声明、可反复
   赋任意类型、不可读取。name-form 叶子按文本判别。 */
static int check_is_discard_name(clux_sema_t *sema, node_t *node) {
  if (!check_is_name_form(node)) {
    return 0;
  }
  allocator_t *allocator = clux_context_get_allocator(sema->ctx);
  char *name = check_name_of(allocator, node);
  int is_discard = name && strcmp(name, "_") == 0;
  allocator_free(allocator, (void **)&name);
  return is_discard;
}

/* 数值叶子 → u64（负数/非数值叶子返回 0）。数组长度与 bitfield 宽度用。 */
static int
check_numeric_u64(allocator_t *allocator, node_t *node, uint64_t *out) {
  if (!node || node_get_kind(node) != CLUX_NODE_LITERAL_NUMERIC ||
      vec_get_size(node_get_children(node)) != 0) {
    return 0;
  }
  char *text = check_name_of(allocator, node);
  if (!text) {
    return 0;
  }
  char *end = NULL;
  unsigned long long value = strtoull(text, &end, 0);
  int ok = end && *end == '\0' && end != text && text[0] != '-';
  allocator_free(allocator, (void **)&text);
  if (ok) {
    *out = value;
  }
  return ok;
}

/* ---- P8：错误值通道 ---- */

/* 真 error：type 为 ERROR 且 data!=0。占位值（error 类型 + data==0）是
   shadow——被引用时静默降级，防 error 假传播。 */
static int check_is_real_error(clux_value_t *value) {
  return value && clux_value_is_error(value) && !clux_value_is_shadow(value);
}

/* 真 error 值 → diag（stmt 边界消费）：raw 里是 clux_error_t*，消息经
   diag 入列后从下一条语句继续。 */
static void
check_error_diag(clux_sema_t *sema, node_t *node, clux_value_t *value) {
  clux_error_t *error = *(clux_error_t **)clux_value_get_raw(value, 0);
  clux_context_diag(sema->ctx,
                    CLUX_DIAG_ERROR,
                    node_get_location(node),
                    "%s",
                    error_get_message(error));
}

/* 表达式求值 + stmt 边界消费：真 error 转 diag 后丢弃（错误到此为止，
   不再向上传播）。 */
static clux_value_t *check_expr_checked(clux_sema_t *sema, node_t *node) {
  clux_value_t *value = check_expr(sema, node);
  if (check_is_real_error(value)) {
    check_error_diag(sema, node, value);
    return NULL;
  }
  return value;
}

/* ---- P8：字面量定型（与 exec/literal.c 同构） ---- */

static const struct {
  const char *text;
  clux_binary_op_t op;
} k_check_binary_ops[] = {
    {"+", CLUX_OP_ADD},
    {"-", CLUX_OP_SUB},
    {"*", CLUX_OP_MUL},
    {"/", CLUX_OP_DIV},
    {"%", CLUX_OP_MOD},
    {"&", CLUX_OP_AND},
    {"|", CLUX_OP_OR},
    {"^", CLUX_OP_XOR},
    {"<<", CLUX_OP_SHL},
    {">>", CLUX_OP_SHR},
    {"==", CLUX_OP_EQ},
    {"!=", CLUX_OP_NE},
    {"<", CLUX_OP_LT},
    {"<=", CLUX_OP_LE},
    {">", CLUX_OP_GT},
    {">=", CLUX_OP_GE},
};

static const struct {
  const char *text;
  clux_prefix_op_t op;
} k_check_prefix_ops[] = {
    {"+", CLUX_OP_PLUS},
    {"-", CLUX_OP_NEGATIVE},
    {"~", CLUX_OP_NOT},
    {"!", CLUX_OP_LNOT},
};

static int check_binary_op_text(const char *text, clux_binary_op_t *out) {
  for (size_t idx = 0;
       idx < sizeof(k_check_binary_ops) / sizeof(k_check_binary_ops[0]);
       idx++) {
    if (strcmp(text, k_check_binary_ops[idx].text) == 0) {
      *out = k_check_binary_ops[idx].op;
      return 1;
    }
  }
  return 0;
}

static int check_prefix_op_text(const char *text, clux_prefix_op_t *out) {
  for (size_t idx = 0;
       idx < sizeof(k_check_prefix_ops) / sizeof(k_check_prefix_ops[0]);
       idx++) {
    if (strcmp(text, k_check_prefix_ops[idx].text) == 0) {
      *out = k_check_prefix_ops[idx].op;
      return 1;
    }
  }
  return 0;
}

/* 类型族值（type/模板/占位）：作为操作数时类型不可演算，降级。 */
static int check_is_opaque_value(clux_value_t *value) {
  clux_type_kind_t kind = clux_type_get_kind(clux_value_get_type(value));
  return kind == CLUX_TYPE_TYPE || kind == CLUX_TYPE_TYPE_TEMPLATE ||
         kind == CLUX_TYPE_FUNC_TEMPLATE || kind == CLUX_TYPE_ERROR;
}

/* 数字字面量定性：loc 直读文本剥后缀（白名单同 parser）；无后缀整数
   默认 i32，浮点后缀 f32/f64，exec/literal.c 同构。 */
static clux_type_t *check_numeric_type(clux_sema_t *sema, node_t *node) {
  const location_t *loc = node_get_location(node);
  const char *text = loc->begin.offset;
  size_t len = (size_t)(loc->end.offset - loc->begin.offset);
  size_t num_len = len;
  const char *suffix = sema_render_strip_suffix(text, len, &num_len);
  clux_type_kind_t kind = CLUX_TYPE_I32;
  if (suffix) {
    if (strcmp(suffix, "i8") == 0) {
      kind = CLUX_TYPE_I8;
    } else if (strcmp(suffix, "i16") == 0) {
      kind = CLUX_TYPE_I16;
    } else if (strcmp(suffix, "i64") == 0) {
      kind = CLUX_TYPE_I64;
    } else if (strcmp(suffix, "u8") == 0) {
      kind = CLUX_TYPE_U8;
    } else if (strcmp(suffix, "u16") == 0) {
      kind = CLUX_TYPE_U16;
    } else if (strcmp(suffix, "u32") == 0) {
      kind = CLUX_TYPE_U32;
    } else if (strcmp(suffix, "u64") == 0) {
      kind = CLUX_TYPE_U64;
    } else if (strcmp(suffix, "isize") == 0) {
      kind = CLUX_TYPE_ISIZE;
    } else if (strcmp(suffix, "usize") == 0) {
      kind = CLUX_TYPE_USIZE;
    } else if (strcmp(suffix, "f32") == 0) {
      kind = CLUX_TYPE_F32;
    } else if (strcmp(suffix, "f64") == 0) {
      kind = CLUX_TYPE_F64;
    }
  }
  return clux_context_builtin_type(sema->ctx, kind);
}

/* 字面量 → 定型 shadow（表达式结果形态静态可知）：
   STRING→str、CHARACTER→u8、BOOLEAN→bool、UNDEFINED→NULL（TDZ，
   类型由声明标注决定）。 */
static clux_value_t *check_literal_value(clux_sema_t *sema, node_t *node) {
  clux_context_t *ctx = sema->ctx;
  switch (node_get_kind(node)) {
  case CLUX_NODE_LITERAL_NUMERIC:
    return clux_context_create_shadow_value(ctx,
                                            check_numeric_type(sema, node));
  case CLUX_NODE_LITERAL_STRING:
    return clux_context_create_shadow_value(
        ctx, clux_context_builtin_type(ctx, CLUX_TYPE_STR));
  case CLUX_NODE_LITERAL_CHARACTER:
    return clux_context_create_shadow_value(
        ctx, clux_context_builtin_type(ctx, CLUX_TYPE_U8));
  case CLUX_NODE_LITERAL_BOOLEAN:
    return clux_context_create_shadow_value(
        ctx, clux_context_builtin_type(ctx, CLUX_TYPE_BOOL));
  default:
    return NULL;
  }
}

/* ---- 名字登记 ---- */

/* 登记前门禁：本层判重 + 内建类型遮蔽诊断。
   - 本层已有同名：dup_diag（局部语句）报 "duplicate declaration"；静默
     （模块级/块级预扫描）直接跳过——模块级同名判重/补完由检查期
     phase_c Phase 1 模块表（pc_dup_or_complete，5.12/5.14 通道协议）
     统一产出，check-1 的 scope-shadow 登记不重复报。
   - 命中 global 内建类型名（TYPE kind 值）：报 "cannot shadow builtin
     type"，仍继续登记（外层名字允许遮蔽，遮蔽本身合法只是要提示）。
   - §1.3 三分法：'$' 为编译器保留（$ 前缀合成符号 / $ 中缀连接符；
     lexer 禁 '$' 首字符故合成名用户不可写出，但 '$' 可作后续字符——
     用户仍能写出 id$x，真名含 '$' 照报不误）。用户声明名含 '$' 报
     "reserved for compiler-generated symbols" 并引导改名，仍继续
     登记（防级联）。物化实例体豁免走 synthetic loc（T4 pa_mat_clone
     改名时已标 synthetic；旧管线查 instance_bodies 表的通道在新管线
     恒空失效，check-1 副本据此改判 loc），体内源码代换名不含 '$'
     照常受检。
   返回 1 = 允许登记（*name_out 由调用方释放），0 = 跳过。 */

static int check_define_gate(clux_sema_t *sema,
                             node_t *name_node,
                             int dup_diag,
                             char **name_out) {
  if (!name_node || !check_is_name_form(name_node)) {
    return 0;
  }
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  char *name = check_name_of(allocator, name_node);
  if (!name) {
    return 0;
  }
  if (strchr(name, '$') &&
      !location_is_synthetic(node_get_location(name_node))) {
    clux_context_diag(ctx,
                      CLUX_DIAG_ERROR,
                      node_get_location(name_node),
                      "declaration name '%s' contains '$', which is reserved "
                      "for compiler-generated symbols; rename without '$'",
                      name);
  }
  clux_scope_t *scope = clux_context_get_scope(ctx);
  if (clux_scope_defined_here(scope, name)) {
    if (dup_diag) {
      clux_context_diag(ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(name_node),
                        "duplicate declaration '%s'",
                        name);
    }
    allocator_free(allocator, (void **)&name);
    return 0;
  }
  clux_value_t *builtin =
      clux_scope_get(clux_context_get_global_scope(ctx), name);
  if (builtin &&
      clux_type_get_kind(clux_value_get_type(builtin)) == CLUX_TYPE_TYPE) {
    clux_context_diag(ctx,
                      CLUX_DIAG_ERROR,
                      node_get_location(name_node),
                      "cannot shadow builtin type '%s'",
                      name);
  }
  *name_out = name;
  return 1;
}

/* 类型名登记（type alias / struct / enum / union / bitfield 名）：
   described 非空 → type value（名字即类型名，check_type_find 命中）；
   空 → 占位值（error 类型 + 零存储——名字可解析但不可当类型用，
   防引用级联 "undefined name" 假阳性）。 */
static void check_define_type_name(clux_sema_t *sema,
                                   node_t *name_node,
                                   clux_type_t *described,
                                   int dup_diag) {
  char *name = NULL;
  if (!check_define_gate(sema, name_node, dup_diag, &name)) {
    return;
  }
  clux_context_t *ctx = sema->ctx;
  if (described) {
    clux_context_create_type_value(
        ctx, described, name, node_get_location(name_node));
  } else {
    clux_context_create_value(ctx,
                              clux_context_get_error_type(ctx),
                              0,
                              name,
                              node_get_location(name_node));
  }
  allocator_free(clux_context_get_allocator(ctx), (void **)&name);
}

/* 值名登记（var / 形参 / 捕获 / 函数名）：create_value 挂当前 scope，
   携带值的类型（缺省占位 error 类型，零存储）。data==0 即 shadow——
   check pass 登记的值天然无存储，引用点按 shadow 演算。 */
static void check_define_value_name(clux_sema_t *sema,
                                    node_t *name_node,
                                    clux_type_t *value_type,
                                    int dup_diag) {
  char *name = NULL;
  if (!check_define_gate(sema, name_node, dup_diag, &name)) {
    return;
  }
  clux_context_t *ctx = sema->ctx;
  clux_context_create_value(ctx,
                            value_type ? value_type
                                       : clux_context_get_error_type(ctx),
                            0,
                            name,
                            node_get_location(name_node));
  allocator_free(clux_context_get_allocator(ctx), (void **)&name);
}

/* 泛型定义登记：模板值（AST 载荷借用原树，P7 仅作名字环境占位——
   泛型使用点 EXPR_SUBSCRIPT 静默跳过，载荷无人读取）。 */
static void check_define_template(clux_sema_t *sema,
                                  node_t *name_node,
                                  node_t *ast,
                                  int is_func) {
  char *name = NULL;
  if (!check_define_gate(sema, name_node, 0, &name)) {
    return;
  }
  clux_context_t *ctx = sema->ctx;
  if (is_func) {
    clux_context_create_func_template(
        ctx, ast, name, node_get_location(name_node));
  } else {
    clux_context_create_type_template(
        ctx, ast, name, node_get_location(name_node));
  }
  allocator_free(clux_context_get_allocator(ctx), (void **)&name);
}

/* ---- 类型求值 ---- */

/* 前置声明：SUBSCRIPT 实例通道与 interface 构建器互相引用。 */
static clux_type_t *check_build_interface_decl(clux_sema_t *sema, node_t *decl);

/* 名字 → 类型（沿 scope 链查 TYPE kind 值并解引用）。 */
static clux_type_t *check_type_find(clux_sema_t *sema, const char *name) {
  clux_value_t *found = clux_scope_get(clux_context_get_scope(sema->ctx), name);
  if (!found ||
      clux_type_get_kind(clux_value_get_type(found)) != CLUX_TYPE_TYPE) {
    return NULL;
  }
  return *(clux_type_t **)clux_value_get_raw(found, 0);
}

/* 类型表达式 → clux_type_t。report=1 时未声明类型报 diag（形参/返回/
   局部 var/构造/标注等类型位置）；模块级与预扫描一律 report=0（求值
   失败降级占位即可，未声明的引用由名字检查通道兜底）。前缀 * / [] /
   [N] / ? / const / volatile 为 EXPR_BINARY 单/双子，tuple 为
   EXPR_TUPLE；未覆盖形态（泛型实例使用点 EXPR_SUBSCRIPT、func type、
   声明本体）静默返回 NULL。 */
static clux_type_t *
check_type_eval(clux_sema_t *sema, node_t *node, int report) {
  if (!node) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  switch (node_get_kind(node)) {
  case CLUX_NODE_EXPR_GROUP:
    return check_type_eval(sema, group_node_get_expr(node), report);
  case CLUX_NODE_SYMBOL:
  case CLUX_NODE_LITERAL_IDENTIFIER: {
    if (!check_is_name_form(node)) {
      return NULL;
    }
    char *name = check_name_of(allocator, node);
    clux_type_t *type = name ? check_type_find(sema, name) : NULL;
    if (!type && report && name) {
      clux_context_diag(ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(node),
                        "undeclared type '%s'",
                        name);
    }
    allocator_free(allocator, (void **)&name);
    return type;
  }
  case CLUX_NODE_EXPR_BINARY: {
    node_t *symbol = binary_node_get_symbol(node);
    char *op = check_name_of(allocator, symbol);
    node_t *left = binary_node_get_left(node);
    node_t *right = binary_node_get_right(node);
    clux_type_t *result = NULL;
    if (op && strcmp(op, "*") == 0) {
      clux_type_t *base = check_type_eval(sema, right, report);
      result = base ? clux_context_get_ptr_type(ctx, base) : NULL;
    } else if (op && op[0] == '[' && op[strlen(op) - 1] == ']') {
      /* '[]' 切片与 '[N]' 数组共用二元形态：SYMBOL location 区间跨越
         方括号（长度居中时 location_get 读出 "[2]" 而非 "[]"），按
         首 '[' 尾 ']' 结构判别，LEFT 是否缺失区分切片/数组。 */
      clux_type_t *base = check_type_eval(sema, right, report);
      if (!base) {
        result = NULL;
      } else if (left) {
        uint64_t len = 0;
        result = check_numeric_u64(allocator, left, &len)
                     ? clux_context_get_array_type(ctx, base, (size_t)len)
                     : NULL;
      } else {
        result = clux_context_get_slice_type(ctx, base);
      }
    } else if (op && strcmp(op, "?") == 0) {
      clux_type_t *base = check_type_eval(sema, right, report);
      result = base ? clux_context_get_optional_type(ctx, base) : NULL;
    } else if (op && strcmp(op, "const") == 0) {
      clux_type_t *base = check_type_eval(sema, right, report);
      result =
          base ? clux_type_get_qualified_type(base, CLUX_TYPE_CONST) : NULL;
    } else if (op && strcmp(op, "volatile") == 0) {
      clux_type_t *base = check_type_eval(sema, right, report);
      result =
          base ? clux_type_get_qualified_type(base, CLUX_TYPE_VOLATILE) : NULL;
    } else if (op && strcmp(op, "out") == 0) {
      /* out 前缀（§5.17）：构造 OUT(T) 状态标记——位置决定通道
         （OUT(T) 值 TDZ / *out T 整体通道 / out *T 义务通道）；
         运行期值与 base 同构（out vtable 静态委托）。 */
      clux_type_t *base = check_type_eval(sema, right, report);
      result = base ? clux_type_get_out_type(base) : NULL;
    } else if (op && strcmp(op, "as") == 0) {
      result = check_type_eval(sema, right, report);
    }
    allocator_free(allocator, (void **)&op);
    return result;
  }
  case CLUX_NODE_EXPR_TUPLE: {
    size_t count = tuple_node_get_elem_count(node);
    if (!count) {
      return clux_context_get_tuple_type(ctx, NULL, 0);
    }
    clux_type_t **elems =
        allocator_alloc(allocator, count * sizeof(clux_type_t *));
    int ok = 1;
    for (size_t idx = 0; idx < count; idx++) {
      elems[idx] =
          check_type_eval(sema, tuple_node_get_elem(node, idx), report);
      if (!elems[idx]) {
        ok = 0;
      }
    }
    clux_type_t *result =
        ok ? clux_context_get_tuple_type(ctx, elems, count) : NULL;
    allocator_free(allocator, (void **)&elems);
    return result;
  }
  case CLUX_NODE_EXPR_SUBSCRIPT: {
    /* §8.14 P17：泛型 interface 实例使用点（类型位置/约束位置的
       IWriter[i32] / IWriter[W]——W 已由约束通道在临时绑定 scope 内
       define）。base 名查 type 模板值取载荷 interface decl，实参逐个
       check_type_eval 后 push scope 按参名 define，成员签名在绑定环境
       内经 check_build_interface_decl 构建（引擎结构去重，同组合恒等，
       §6.10）。非 interface 模板 / comptime 值参 / 参数包 / 实参不齐
       静默 NULL——使用点检查与实例体通道兜底。 */
    node_t *base = subscript_node_get_base(node);
    if (!check_is_name_form(base)) {
      return NULL;
    }
    char *name = check_name_of(allocator, base);
    clux_value_t *found =
        name ? clux_scope_get(clux_context_get_scope(ctx), name) : NULL;
    node_t *decl = found && clux_type_get_kind(clux_value_get_type(found)) ==
                                CLUX_TYPE_TYPE_TEMPLATE
                       ? (node_t *)clux_context_template_ast(found)
                       : NULL;
    if (decl && node_get_kind(decl) == CLUX_NODE_STMT_INTERFACE) {
      decl = stmt_interface_node_get_interface_decl(decl);
    }
    allocator_free(allocator, (void **)&name);
    node_t *generics =
        (decl && node_get_kind(decl) == CLUX_NODE_EXPR_INTERFACE_DECL)
            ? interface_decl_node_get_generics(decl)
            : NULL;
    if (!generics) {
      return NULL;
    }
    vec_t *params = node_get_children(generics);
    vec_t *children = node_get_children(node);
    /* 下标实参自槽 1 起（槽 0 为 base），与 walk 实例化收集同构。 */
    size_t arg_count = vec_get_size(children) - 1;
    size_t param_count = vec_get_size(params);
    if (!param_count || arg_count != param_count) {
      return NULL; /* 默认值省略槽由物化/实例化通道对齐，不在此补齐 */
    }
    clux_context_push_scope(ctx);
    clux_type_t *type = NULL;
    int ok = 1;
    for (size_t idx = 0; idx < param_count && ok; idx++) {
      node_t *param = (node_t *)vec_get(params, idx);
      if (!param || node_get_kind(param) != CLUX_NODE_GENERIC_PARAM ||
          generic_param_node_get_type(param)) {
        ok = 0; /* 参数包 / comptime 值参非 interface 实例求值形态 */
        break;
      }
      clux_type_t *arg =
          check_type_eval(sema, (node_t *)vec_get(children, idx + 1), report);
      check_define_type_name(sema, generic_param_node_get_name(param), arg, 0);
      if (!arg) {
        ok = 0;
      }
    }
    if (ok) {
      type = check_build_interface_decl(sema, decl);
    }
    clux_context_pop_scope(ctx);
    return type;
  }
  default:
    return NULL;
  }
}

/* ---- 类型构建（声明体 → 引擎类型） ---- */

/* 非泛型 STMT_STRUCT → struct 类型。FIELD 成员逐个求值，STMT_VAR /
   STMT_FUNC / EMBED 成员跳过（方法与属性已由 walk §2.10 hoist）；任一
   字段求值失败整体降级（返回 NULL，登记占位）。字段名经引擎 strs
   驻留，调用方临时 buffer 构建后释放。 */
static clux_type_t *check_build_struct(clux_sema_t *sema, node_t *stmt) {
  node_t *decl = stmt_struct_node_get_struct_decl(stmt);
  node_t *body = decl ? struct_decl_node_get_body(decl) : NULL;
  if (!decl || !body) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  char *name = check_name_of(allocator, struct_decl_node_get_name(decl));
  if (!name) {
    return NULL;
  }
  vec_t *children = node_get_children(body);
  size_t count = vec_get_size(children);
  if (!count) {
    clux_type_t *empty = clux_context_begin_struct_type(ctx, name, NULL, 0);
    allocator_free(allocator, (void **)&name);
    return empty; /* 零字段合法 */
  }
  clux_struct_field_t *fields =
      allocator_alloc(allocator, count * sizeof(clux_struct_field_t));
  size_t filled = 0;
  int ok = 1;
  for (size_t idx = 0; idx < count; idx++) {
    node_t *member = vec_get(children, idx);
    if (member && node_get_kind(member) == CLUX_NODE_STRUCT_EMBED) {
      /* `...` 嵌入域门禁（§5.16.4-5，#414）：嵌入类型须为 struct——
         class 值形态成员禁止嵌入。嵌入展开随 exec 通道（sema 字段表
         展开缺口随后续批补齐），此处只落域门禁与 exec 同文案。 */
      node_t *embed_type_node = struct_embed_node_get_type(member);
      clux_type_t *embed_type =
          embed_type_node ? check_type_eval(sema, embed_type_node, 0) : NULL;
      if (embed_type && clux_type_get_kind(embed_type) != CLUX_TYPE_STRUCT) {
        const char *embed_type_name = clux_type_get_name(embed_type);
        clux_context_diag(sema->ctx,
                          CLUX_DIAG_ERROR,
                          node_get_location(member),
                          "struct '%s' embed requires a struct type, got '%s'",
                          name,
                          embed_type_name ? embed_type_name : "<unknown>");
      }
      continue;
    }
    if (!member || node_get_kind(member) != CLUX_NODE_FIELD) {
      continue; /* var/func 成员不参与字段表 */
    }
    char *name = check_name_of(allocator, field_node_get_name(member));
    clux_type_t *type = check_type_eval(sema, field_node_get_type(member), 0);
    /* §8.13 P16：字段装饰器 eval-only（exec 端以 type value 为实参
       invoke，check 层不可模拟同一形态——opaque gate）；求值诊断
       只报告，不影响字段表构建。 */
    for (size_t didx = 0; didx < field_node_get_decorator_count(member);
         didx++) {
      check_decorator(sema, field_node_get_decorator(member, didx), NULL);
    }
    if (name && type) {
      fields[filled].name = name;
      fields[filled].type = type;
      filled++;
    } else {
      ok = 0;
      allocator_free(allocator, (void **)&name);
    }
  }
  clux_type_t *result =
      ok ? clux_context_begin_struct_type(ctx, name, fields, filled) : NULL;
  for (size_t idx = 0; idx < filled; idx++) {
    allocator_free(allocator, (void **)&fields[idx].name);
  }
  allocator_free(allocator, (void **)&fields);
  allocator_free(allocator, (void **)&name);
  return result;
}

/* 非泛型 STMT_CLASS → class 类型（#411）：BODY 是 CLASS_MEMBERS 成员表
   （CLASS_MEMBER 包装，#406 协议），字段成员仅 FIELD——属性（STMT_VAR）
   与内部类型（STMT_TYPE）已由 phase_a ②e 平铺为模块级声明（C$x/C$T），
   类体内不再参与字段表，方法 STMT_FUNC 成员（含 ②d 合成四钩子）。字段
   表经 context 两阶段 begin 构建托管；extends 迁移（②c）与钩子合成
   （②d）已在 phase_a 展开，此处成员即全量。无体前向声明（body NULL）
   降级 NULL 占位（前向声明 class 的类型登记随后续批次）。 */
static clux_type_t *check_build_class(clux_sema_t *sema, node_t *stmt) {
  node_t *decl = stmt_class_node_get_class_decl(stmt);
  node_t *body = decl ? class_decl_node_get_body(decl) : NULL;
  if (!decl || !body) {
    return NULL; /* 无体前向声明：降级占位 */
  }
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  char *name = check_name_of(allocator, class_decl_node_get_name(decl));
  if (!name) {
    return NULL;
  }
  size_t count = class_members_node_get_member_count(body);
  if (!count) {
    clux_type_t *empty = clux_context_begin_class_type(ctx, name, NULL, 0);
    allocator_free(allocator, (void **)&name);
    return empty; /* 零字段合法 */
  }
  clux_struct_field_t *fields =
      allocator_alloc(allocator, count * sizeof(clux_struct_field_t));
  size_t filled = 0;
  int ok = 1;
  for (size_t idx = 0; idx < count; idx++) {
    node_t *wrapper = class_members_node_get_member(body, idx);
    node_t *member = wrapper ? class_member_node_get_member(wrapper) : NULL;
    if (member && node_get_kind(member) == CLUX_NODE_STRUCT_EMBED) {
      /* `...` 嵌入域门禁（§5.16.4-5，#414）：class 嵌入只接受 struct
         （class 嵌 class 报错，class 嵌 struct 合法）。展开随 exec 通道
         （sema 字段表展开缺口随后续批补齐），此处只落域门禁与 exec
         同文案。 */
      node_t *embed_type_node = struct_embed_node_get_type(member);
      clux_type_t *embed_type =
          embed_type_node ? check_type_eval(sema, embed_type_node, 0) : NULL;
      if (embed_type && clux_type_get_kind(embed_type) != CLUX_TYPE_STRUCT) {
        const char *embed_type_name = clux_type_get_name(embed_type);
        clux_context_diag(sema->ctx,
                          CLUX_DIAG_ERROR,
                          node_get_location(member),
                          "class '%s' embed requires a struct type, got '%s'",
                          name,
                          embed_type_name ? embed_type_name : "<unknown>");
      }
      continue;
    }
    if (!member || (node_get_kind(member) != CLUX_NODE_FIELD &&
                    node_get_kind(member) != CLUX_NODE_STMT_FUNC)) {
      continue; /* 属性（②e 已平铺为模块级 C$x）/未知成员不参与字段表 */
    }
    if (node_get_kind(member) == CLUX_NODE_STMT_FUNC) {
      continue; /* 方法随 install 通道 */
    }
    char *fname = check_name_of(allocator, field_node_get_name(member));
    clux_type_t *ftype = check_type_eval(sema, field_node_get_type(member), 0);
    if (fname && ftype) {
      fields[filled].name = fname;
      fields[filled].type = ftype;
      filled++;
    } else {
      ok = 0;
      allocator_free(allocator, (void **)&fname);
    }
  }
  clux_type_t *result =
      ok ? clux_context_begin_class_type(ctx, name, fields, filled) : NULL;
  for (size_t idx = 0; idx < filled; idx++) {
    allocator_free(allocator, (void **)&fields[idx].name);
  }
  allocator_free(allocator, (void **)&fields);
  allocator_free(allocator, (void **)&name);
  return result;
}

/* class 方法三表安装（#411，与 struct 侧同构）：壳 define 之后调用，
   STMT_FUNC 成员构建签名 + 产 func shadow 值（含 ②d 合成四钩子
   ——__init__ 天然在方法表中，位置构造签名交验的输入）。泛型方法跳过
   （随实例化通道）。安装失败静默（只允许一次，重复路径 no-op）。
   签名求值 report=1（#418）：class 方法按设计不走 exec-1 声明期通道
   （exec_stmt_class：方法/钩子不在 exec 值层），struct 侧由 exec-1
   检查的「签名中类型声明先于使用」职责由 install 承担——install 发生
   在 register 循环逐条处理本 class 语句时，时序与 struct 的 exec 期
   检查等价（后续顶层类型尚未登记），未解析名字即报。 */
static void check_class_install_methods(clux_sema_t *sema,
                                        node_t *stmt,
                                        clux_type_t *type) {
  if (!type || clux_type_get_kind(type) != CLUX_TYPE_CLASS) {
    return;
  }
  node_t *decl = stmt_class_node_get_class_decl(stmt);
  node_t *body = decl ? class_decl_node_get_body(decl) : NULL;
  if (!body) {
    return;
  }
  size_t count = class_members_node_get_member_count(body);
  if (!count) {
    return;
  }
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  clux_class_attr_t attrs[count];
  const char *methods[count];
  size_t filled = 0;
  for (size_t idx = 0; idx < count; idx++) {
    node_t *wrapper = class_members_node_get_member(body, idx);
    node_t *member = wrapper ? class_member_node_get_member(wrapper) : NULL;
    if (!member || node_get_kind(member) != CLUX_NODE_STMT_FUNC) {
      continue;
    }
    node_t *func_decl = stmt_func_node_get_func_decl(member);
    node_t *name_node = func_decl ? func_decl_node_get_name(func_decl) : NULL;
    if (!func_decl || func_decl_node_get_generics(func_decl) || !name_node) {
      continue; /* 泛型方法/缺名：随实例化通道，不进名单 */
    }
    char *mname = location_get(node_get_location(name_node), allocator);
    clux_type_t *signature = check_func_signature(sema, func_decl, 1);
    if (!mname || !signature) {
      allocator_free(allocator, (void **)&mname);
      continue;
    }
    /* 方法装饰器链式交验（与 struct 侧同构）：实参不符恰报一条，
       回退原签名安装。 */
    clux_type_t *subject = signature;
    for (size_t didx = 0; didx < stmt_func_node_get_decorator_count(member);
         didx++) {
      subject = check_decorator(
          sema, stmt_func_node_get_decorator(member, didx), subject);
      if (subject) {
        signature = subject;
      }
    }
    attrs[filled].name = mname;
    attrs[filled].value = clux_context_create_shadow_value(ctx, signature);
    methods[filled] = mname;
    filled++;
  }
  if (filled) {
    (void)clux_context_install_class_tables(
        ctx, type, attrs, filled, methods, filled);
  }
  for (size_t idx = 0; idx < filled; idx++) {
    allocator_free(allocator, (void **)&attrs[idx].name);
  }
}

/* class pub 名单收集安装（#412，白皮书 §5.16.2 二元制）：遍历
   CLASS_MEMBER 包装的 PUB 槽收集公有成员名（字段 FIELD/STMT_VAR、方法
   STMT_FUNC；合成钩子 PUB 槽 NULL 即私有）交 context 驻留安装。有体即
   安装（空名单也置位——全私有类名单安装后 private 判定才生效）。 */
static void check_class_install_visibility(clux_sema_t *sema,
                                           node_t *stmt,
                                           clux_type_t *type) {
  if (!type || clux_type_get_kind(type) != CLUX_TYPE_CLASS) {
    return;
  }
  node_t *decl = stmt_class_node_get_class_decl(stmt);
  node_t *body = decl ? class_decl_node_get_body(decl) : NULL;
  if (!body) {
    return;
  }
  size_t count = class_members_node_get_member_count(body);
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  const char *names[count ? count : 1];
  size_t filled = 0;
  for (size_t idx = 0; idx < count; idx++) {
    node_t *wrapper = class_members_node_get_member(body, idx);
    node_t *pub = wrapper ? class_member_node_get_pub(wrapper) : NULL;
    node_t *member = wrapper ? class_member_node_get_member(wrapper) : NULL;
    if (!pub || !member) {
      continue; /* 私有成员（PUB 槽 NULL）不入名单 */
    }
    node_t *name_node = NULL;
    if (node_get_kind(member) == CLUX_NODE_FIELD ||
        node_get_kind(member) == CLUX_NODE_STMT_VAR) {
      name_node = node_get_kind(member) == CLUX_NODE_FIELD
                      ? field_node_get_name(member)
                      : stmt_var_node_get_name(member);
    } else if (node_get_kind(member) == CLUX_NODE_STMT_FUNC) {
      node_t *func_decl = stmt_func_node_get_func_decl(member);
      name_node = func_decl ? func_decl_node_get_name(func_decl) : NULL;
    } else {
      continue; /* 其余成员形态不在二元制覆盖面 */
    }
    if (!name_node) {
      continue;
    }
    char *name = location_get(node_get_location(name_node), allocator);
    if (!name) {
      continue;
    }
    names[filled++] = name;
  }
  (void)clux_context_install_class_visibility(
      ctx, type, filled ? names : NULL, filled);
  for (size_t idx = 0; idx < filled; idx++) {
    allocator_free(allocator, (void **)&names[idx]);
  }
}

/* class 成员可见性判定门（#412，delta-design §2.7）：类外访问私有成员
   报 private——信息量优先，指明成员名与宿主类型，不假装 not found。
   公有（1）放行；非成员（-1）放行交 not found 通道诊断；类内访问经
   current_class_type 留缝放行（check-1 现行不 walk 方法体，字段恒
   NULL=类外判定）；名单未安装（非 check 路径建的 class）放行保持旧行
   为。命中产 error value 堵 magic 链二次诊断。 */
static clux_value_t *check_class_visibility_gate(clux_sema_t *sema,
                                                 clux_type_t *type,
                                                 const char *name,
                                                 const location_t *loc) {
  if (!type || !name || clux_type_get_kind(type) != CLUX_TYPE_CLASS ||
      sema->current_class_type == type ||
      !clux_class_visibility_installed(type)) {
    return NULL;
  }
  if (clux_class_member_visibility(type, name) != 0) {
    return NULL;
  }
  const char *type_name = clux_type_get_name(type);
  return clux_context_create_error_message(sema->ctx,
                                           loc,
                                           "member '%s' of class '%s'"
                                           " is private",
                                           name,
                                           type_name ? type_name : "<unknown>");
}

/* 非泛型 STMT_ENUM → enum 类型。底层缺省 i32，须整数或 str；variant 值
   NULL 按序号、数值叶子按字面量，其余形态（含 str 底层常量）P7 降级。 */
static clux_type_t *check_build_enum(clux_sema_t *sema, node_t *stmt) {
  node_t *decl = stmt_enum_node_get_enum_decl(stmt);
  node_t *body = decl ? enum_decl_node_get_body(decl) : NULL;
  if (!decl || !body) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  char *name = check_name_of(allocator, enum_decl_node_get_name(decl));
  clux_type_t *underlying =
      check_type_eval(sema, enum_decl_node_get_underlying(decl), 0);
  if (!underlying) {
    underlying = clux_context_builtin_type(ctx, CLUX_TYPE_I32);
  }
  clux_type_kind_t kind = clux_type_get_kind(underlying);
  int is_integer = (kind >= CLUX_TYPE_I8 && kind <= CLUX_TYPE_U64) ||
                   kind == CLUX_TYPE_ISIZE || kind == CLUX_TYPE_USIZE;
  vec_t *children = node_get_children(body);
  size_t count = vec_get_size(children);
  if (!name || (!is_integer && kind != CLUX_TYPE_STR) || !count) {
    allocator_free(allocator, (void **)&name);
    return NULL; /* 空表/底层非整数非 str 由引擎 error 通道兜底 */
  }
  clux_enum_variant_t *variants =
      allocator_alloc(allocator, count * sizeof(clux_enum_variant_t));
  size_t filled = 0;
  int ok = 1;
  for (size_t idx = 0; idx < count; idx++) {
    node_t *variant = vec_get(children, idx);
    if (!variant || node_get_kind(variant) != CLUX_NODE_ENUM_VARIANT) {
      continue;
    }
    char *vname = check_name_of(allocator, enum_variant_node_get_name(variant));
    node_t *value = enum_variant_node_get_value(variant);
    uint64_t raw = 0;
    if (!vname || kind == CLUX_TYPE_STR ||
        (value && !check_numeric_u64(allocator, value, &raw))) {
      ok = 0; /* str 底层常量与非数值形态留待 P8+（常量折叠通道） */
      allocator_free(allocator, (void **)&vname);
      continue;
    }
    variants[filled].name = vname;
    variants[filled].value = value ? raw : (uint64_t)filled;
    variants[filled].str = NULL;
    filled++;
  }
  clux_type_t *result = ok ? clux_context_create_enum_type(
                                 ctx, name, underlying, variants, filled)
                           : NULL;
  for (size_t idx = 0; idx < filled; idx++) {
    allocator_free(allocator, (void **)&variants[idx].name);
  }
  allocator_free(allocator, (void **)&variants);
  allocator_free(allocator, (void **)&name);
  return result;
}

/* 非泛型 STMT_UNION → tag union / cunion（按关键字文本分派）。成员
   FIELD 逐个求值，任一失败或空表降级。 */
static clux_type_t *check_build_union(clux_sema_t *sema, node_t *stmt) {
  node_t *decl = stmt_union_node_get_union_decl(stmt);
  node_t *body = decl ? union_node_get_body(decl) : NULL;
  if (!decl || !body) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  char *name = check_name_of(allocator, union_node_get_name(decl));
  char *keyword = check_name_of(allocator, union_node_get_keyword(decl));
  int is_cunion = keyword && strcmp(keyword, "cunion") == 0;
  allocator_free(allocator, (void **)&keyword);
  vec_t *children = node_get_children(body);
  size_t count = vec_get_size(children);
  if (!name || !count) {
    allocator_free(allocator, (void **)&name);
    return NULL; /* 空成员表非法（引擎契约） */
  }
  clux_union_member_t *members =
      allocator_alloc(allocator, count * sizeof(clux_union_member_t));
  size_t filled = 0;
  int ok = 1;
  for (size_t idx = 0; idx < count; idx++) {
    node_t *member = vec_get(children, idx);
    if (!member || node_get_kind(member) != CLUX_NODE_FIELD) {
      continue;
    }
    char *mname = check_name_of(allocator, field_node_get_name(member));
    clux_type_t *type = check_type_eval(sema, field_node_get_type(member), 0);
    if (mname && type) {
      /* 域门禁（§5.16.4-5，2026-12-05 裁决）：cunion 无判别信息，class
         值形态成员的钩子派发无正确解，类型构造期拒绝——[N]A/?A 等容器
         嵌套由 trivial 递归推导覆盖；`*A` 指针借用平凡放行。tag union
         携带判别走 is 判定链派发变体钩子，不受此禁。与 exec 通道同文案。*/
      if (is_cunion && !clux_type_is_trivial(type)) {
        const char *tname = clux_type_get_name(type);
        if (!tname) {
          tname = "<unknown>";
        }
        clux_context_diag(sema->ctx,
                          CLUX_DIAG_ERROR,
                          node_get_location(member),
                          "cunion '%s' member '%s' has a non-trivial type "
                          "'%s' (cunion cannot hold class values; borrow "
                          "with '*%s' instead)",
                          name,
                          mname,
                          tname,
                          tname);
      }
      members[filled].name = mname;
      members[filled].type = type;
      filled++;
    } else {
      ok = 0;
      allocator_free(allocator, (void **)&mname);
    }
  }
  clux_type_t *result =
      ok && filled
          ? (is_cunion
                 ? clux_context_create_cunion_type(
                       ctx,
                       name,
                       (const clux_cunion_member_t *)(const void *)members,
                       filled)
                 : clux_context_create_union_type(ctx, name, members, filled))
          : NULL;
  for (size_t idx = 0; idx < filled; idx++) {
    allocator_free(allocator, (void **)&members[idx].name);
  }
  allocator_free(allocator, (void **)&members);
  allocator_free(allocator, (void **)&name);
  return result;
}

/* 非泛型 STMT_BITFIELD → bitfield 类型。底层缺省 u32 且仅 u8/u16/u32/
   u64；字段名 + 数值宽度，任一非法降级。 */
static clux_type_t *check_build_bitfield(clux_sema_t *sema, node_t *stmt) {
  node_t *decl = stmt_bitfield_node_get_bitfield_decl(stmt);
  node_t *body = decl ? bitfield_decl_node_get_body(decl) : NULL;
  if (!decl || !body) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  char *name = check_name_of(allocator, bitfield_decl_node_get_name(decl));
  clux_type_t *underlying =
      check_type_eval(sema, bitfield_decl_node_get_underlying(decl), 0);
  if (!underlying) {
    underlying = clux_context_builtin_type(ctx, CLUX_TYPE_U32);
  }
  clux_type_kind_t kind = clux_type_get_kind(underlying);
  if (kind != CLUX_TYPE_U8 && kind != CLUX_TYPE_U16 && kind != CLUX_TYPE_U32 &&
      kind != CLUX_TYPE_U64) {
    allocator_free(allocator, (void **)&name);
    return NULL;
  }
  vec_t *children = node_get_children(body);
  size_t count = vec_get_size(children);
  if (!name || !count) {
    allocator_free(allocator, (void **)&name);
    return NULL; /* 空字段表非法（引擎契约） */
  }
  clux_bitfield_field_def_t *fields =
      allocator_alloc(allocator, count * sizeof(clux_bitfield_field_def_t));
  size_t filled = 0;
  int ok = 1;
  for (size_t idx = 0; idx < count; idx++) {
    node_t *field = vec_get(children, idx);
    if (!field || node_get_kind(field) != CLUX_NODE_BITFIELD_FIELD) {
      continue;
    }
    char *fname = check_name_of(allocator, bitfield_field_node_get_name(field));
    uint64_t width = 0;
    if (!fname ||
        !check_numeric_u64(
            allocator, bitfield_field_node_get_width(field), &width) ||
        width == 0) {
      ok = 0;
      allocator_free(allocator, (void **)&fname);
      continue;
    }
    fields[filled].name = fname;
    fields[filled].width = (size_t)width;
    filled++;
  }
  clux_type_t *result = ok ? clux_context_create_bitfield_type(
                                 ctx, name, underlying, fields, filled)
                           : NULL;
  for (size_t idx = 0; idx < filled; idx++) {
    allocator_free(allocator, (void **)&fields[idx].name);
  }
  allocator_free(allocator, (void **)&fields);
  allocator_free(allocator, (void **)&name);
  return result;
}

/* ---- P8：func 签名构建 ---- */

/* 声明 → func 类型（供模块级/局部函数名携带类型与闭包表达式定型）。
   report 转发给类型槽求值（模块级登记静默，帧内已由 check_func_decl
   报过）。捕获表支持 FUNC_CAPTURE 单项与 FUNC_PARAMS 容错两形态；
   无标注捕获从当前作用域现值取类型（|f| 捕获的是定义点的名字），
   缺返回类型/缺形参标注整体降级 NULL（登记占位，调用点静默放行）。 */
static clux_type_t *
check_func_signature(clux_sema_t *sema, node_t *decl, int report) {
  if (!decl || func_decl_node_get_generics(decl)) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  node_t *return_node = func_decl_node_get_return(decl);
  if (!return_node) {
    return NULL; /* 缺返回类型：exec 报硬错误，check 侧 P8 降级 */
  }
  clux_type_t *return_type = check_type_eval(sema, return_node, report);
  if (!return_type) {
    return NULL;
  }
  /* 匿名闭包无函数名——签名本身携带闭包类型（形参/返回/捕获俱全），
     缺名不应让整体降级为未知类型；用内部合成名构建（clux 中不存在
     未知类型的标识符）。 */
  static const char closure_name[] = "<closure>";
  char *name = check_name_of(allocator, func_decl_node_get_name(decl));
  if (!name) {
    name = allocator_alloc(allocator, sizeof(closure_name));
    memcpy(name, closure_name, sizeof(closure_name));
  }
  /* 捕获表：与 check_captures 同两形态。 */
  node_t *captures_node = func_decl_node_get_captures(decl);
  vec_t *capture_children =
      captures_node ? node_get_children(captures_node) : NULL;
  size_t capture_capacity =
      capture_children ? vec_get_size(capture_children) : 0;
  clux_func_capture_t *captures =
      capture_capacity
          ? allocator_alloc(allocator,
                            capture_capacity * sizeof(clux_func_capture_t))
          : NULL;
  size_t capture_filled = 0;
  if (captures_node &&
      node_get_kind(captures_node) == CLUX_NODE_FUNC_CAPTURES) {
    for (size_t idx = 0; idx < capture_capacity; idx++) {
      node_t *child = vec_get(capture_children, idx);
      if (!child || node_get_kind(child) != CLUX_NODE_FUNC_CAPTURE) {
        continue;
      }
      char *cname = check_name_of(allocator, func_capture_node_get_name(child));
      node_t *ctype_node = func_capture_node_get_type(child);
      clux_type_t *ctype =
          ctype_node ? check_type_eval(sema, ctype_node, report) : NULL;
      if (!ctype && !ctype_node && cname) {
        /* |f| 无标注捕获：类型取定义点作用域现值。 */
        clux_value_t *found =
            clux_scope_get(clux_context_get_scope(ctx), cname);
        clux_type_t *found_type = found ? clux_value_get_type(found) : NULL;
        if (found_type && clux_type_get_kind(found_type) != CLUX_TYPE_ERROR &&
            clux_type_get_kind(found_type) != CLUX_TYPE_TYPE) {
          ctype = found_type;
        }
      }
      if (!cname || !ctype) {
        allocator_free(allocator, (void **)&cname);
        continue; /* 不可定型的捕获项跳过（签名仍可构建） */
      }
      captures[capture_filled].name = cname;
      captures[capture_filled].type = ctype;
      capture_filled++;
    }
  }
  /* 形参类型序列：任一缺类型整体降级。 */
  node_t *params_node = func_decl_node_get_params(decl);
  size_t param_count =
      params_node ? func_params_node_get_param_count(params_node) : 0;
  clux_type_t **params =
      param_count
          ? allocator_alloc(allocator, param_count * sizeof(clux_type_t *))
          : NULL;
  int params_ok = 1;
  for (size_t idx = 0; idx < param_count; idx++) {
    node_t *param = func_params_node_get_param(params_node, idx);
    node_t *ptype_node = param ? func_param_node_get_type(param) : NULL;
    clux_type_t *ptype =
        ptype_node ? check_type_eval(sema, ptype_node, report) : NULL;
    if (!ptype) {
      params_ok = 0;
      break;
    }
    params[idx] = ptype;
  }
  clux_type_t *signature = NULL;
  if (params_ok && name) {
    signature = clux_context_create_func_type(
        ctx, name, captures, capture_filled, params, param_count, return_type);
    /* 捕获名经 create_func_type 驻留，临时名统一释放。 */
    for (size_t idx = 0; idx < capture_filled; idx++) {
      allocator_free(allocator, (void **)&captures[idx].name);
    }
  } else {
    for (size_t idx = 0; idx < capture_filled; idx++) {
      allocator_free(allocator, (void **)&captures[idx].name);
    }
  }
  allocator_free(allocator, (void **)&params);
  allocator_free(allocator, (void **)&captures);
  allocator_free(allocator, (void **)&name);
  return signature;
}

/* §8.9 P12：interface 真实构建——成员签名逐个经 check_func_signature 求
   值（与显式 func 类型表达式结构一致即恒等），clux_context_create_
   interface_type 入库（结构去重、成员名经 strs 驻留）。§8.14 P17：非泛型
   定义与泛型实例体（物化后 GENERICS 已摘除，形参已代换为实参树）同构
   构建；成员非法（缺名/缺返回/带体/带捕获/带泛型/非签名节点）整体降级
   NULL——登记占位保持旧行为，定义体硬错误由 exec 通道兜底。 */
static clux_type_t *check_build_interface_decl(clux_sema_t *sema,
                                               node_t *decl) {
  node_t *body = decl ? interface_decl_node_get_body(decl) : NULL;
  if (!decl || !body) {
    return NULL;
  }
  size_t count = interface_members_node_get_member_count(body);
  if (count == 0) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  clux_interface_member_t *members =
      allocator_alloc(allocator, count * sizeof(clux_interface_member_t));
  for (size_t idx = 0; idx < count; idx++) {
    members[idx].name = NULL;
    members[idx].func = NULL;
  }
  int failed = 0;
  for (size_t idx = 0; idx < count && !failed; idx++) {
    node_t *member = interface_members_node_get_member(body, idx);
    if (!member || node_get_kind(member) != CLUX_NODE_EXPR_FUNC_DECL ||
        func_decl_node_get_body(member) ||
        func_decl_node_get_captures(member) ||
        func_decl_node_get_generics(member)) {
      failed = 1;
      break;
    }
    members[idx].name =
        check_name_of(allocator, func_decl_node_get_name(member));
    members[idx].func = check_func_signature(sema, member, 0);
    if (!members[idx].name || !members[idx].func ||
        clux_type_get_kind(members[idx].func) != CLUX_TYPE_FUNC) {
      failed = 1;
    }
  }
  clux_type_t *type = NULL;
  if (!failed) {
    char *name = check_name_of(allocator, interface_decl_node_get_name(decl));
    type = clux_context_create_interface_type(
        ctx, name ? name : "interface", members, count);
    allocator_free(allocator, (void **)&name);
  }
  for (size_t idx = 0; idx < count; idx++) {
    allocator_free(allocator, (void **)&members[idx].name);
  }
  allocator_free(allocator, (void **)&members);
  return type;
}

static clux_type_t *check_build_interface(clux_sema_t *sema, node_t *stmt) {
  return check_build_interface_decl(
      sema, stmt_interface_node_get_interface_decl(stmt));
}

/* ---- 模块级注册（第一遍，按声明序） ---- */

static void check_module_register(clux_sema_t *sema, node_t *stmt);

static void check_module_register_list(clux_sema_t *sema, node_t *block) {
  if (!block) {
    return;
  }
  vec_t *children = node_get_children(block);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    check_module_register(sema, vec_get(children, idx));
  }
}

static void check_module_register(clux_sema_t *sema, node_t *stmt) {
  if (!stmt) {
    return;
  }
  switch (node_get_kind(stmt)) {
  case CLUX_NODE_STMT_VAR: {
    /* 模块级 var（含 comptime var）：TYPE 槽静默求值升级占位（值表达式
       P8 不检查——walk 的常量回填/CTFE 通道负责）。P15（§8.12）：
       有初值且非 undefined 时装饰器链式包装登记类型（TDZ 与 exec
       同构跳过；无标注 var 类型在定点通道定型，签名交验降级），
       失败回退未装饰类型登记防级联。 */
    clux_type_t *annotated =
        check_type_eval(sema, stmt_var_node_get_type(stmt), 0);
    node_t *value_node = stmt_var_node_get_value(stmt);
    clux_type_t *bound = annotated;
    if (value_node &&
        node_get_kind(value_node) != CLUX_NODE_LITERAL_UNDEFINED) {
      clux_type_t *subject = annotated;
      for (size_t didx = 0; didx < stmt_var_node_get_decorator_count(stmt);
           didx++) {
        subject = check_decorator(
            sema, stmt_var_node_get_decorator(stmt, didx), subject);
        if (subject) {
          bound = subject;
        }
      }
    }
    /* §4.17 P1（#424 统一 trivial，2026-12-05 裁决）：全局/模块级 var 禁
       非平凡——全局生存期无作用域出口，RAII 析构无插入点（显式 #dispose
       不受限，但全局本就罕见）。判定走 trivial 正交字段（非平凡 ⊇ 需
       析构，class 一律非平凡）。报错后照常登记名字，防级联未定义错误
       （emit 被 has_error 阻断）。 */
    if (check_is_discard_name(sema, stmt_var_node_get_name(stmt))) {
      clux_context_diag(sema->ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(stmt),
                        "'_' is reserved for discarding values and "
                        "cannot be declared");
    }
    if (bound && !clux_type_is_trivial(bound)) {
      allocator_t *diag_alloc = clux_context_get_allocator(sema->ctx);
      char *diag_name = check_name_of(diag_alloc, stmt_var_node_get_name(stmt));
      clux_context_diag(sema->ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(stmt),
                        "module-level variable '%s' has a non-trivial type "
                        "(RAII); use a local variable or #dispose",
                        diag_name ? diag_name : "?");
      allocator_free(diag_alloc, (void **)&diag_name);
    }
    check_define_value_name(sema, stmt_var_node_get_name(stmt), bound, 0);
    return;
  }
  case CLUX_NODE_STMT_FUNC: {
    node_t *decl = stmt_func_node_get_func_decl(stmt);
    node_t *name = decl ? func_decl_node_get_name(decl) : NULL;
    if (decl && func_decl_node_get_generics(decl)) {
      check_define_template(sema, name, decl, 1);
    } else if (decl) {
      /* 非泛型函数：静默构建签名登记——函数名携带类型后，函数体与跨
         函数调用可签名交验（P8）。P15（§8.12）：装饰器链式包装签名
         （exec 落地后名字即包装值），define 前求值与 exec 同序；失败
         回退原签名登记防级联。 */
      clux_type_t *signature = check_func_signature(sema, decl, 0);
      clux_type_t *bound = signature;
      clux_type_t *subject = signature;
      for (size_t didx = 0; didx < stmt_func_node_get_decorator_count(stmt);
           didx++) {
        subject = check_decorator(
            sema, stmt_func_node_get_decorator(stmt, didx), subject);
        if (subject) {
          bound = subject;
        }
      }
      check_define_value_name(sema, name, bound, 0);
    } else {
      check_define_value_name(sema, name, NULL, 0);
    }
    return;
  }
  case CLUX_NODE_STMT_TYPE: {
    node_t *name = stmt_type_node_get_name(stmt);
    if (stmt_type_node_get_generics(stmt)) {
      check_define_template(sema, name, stmt, 0);
    } else {
      clux_type_t *type =
          check_type_eval(sema, stmt_type_node_get_value(stmt), 0);
      /* §8.13 P16：类型位置装饰器 eval-only（func 交验留 exec 运行期
         报告），define 前求值以对齐 exec 拦截语义。 */
      for (size_t didx = 0; didx < stmt_type_node_get_decorator_count(stmt);
           didx++) {
        check_decorator(sema, stmt_type_node_get_decorator(stmt, didx), NULL);
      }
      check_define_type_name(sema, name, type, 0);
    }
    return;
  }
  case CLUX_NODE_STMT_STRUCT: {
    node_t *decl = stmt_struct_node_get_struct_decl(stmt);
    node_t *name = decl ? struct_decl_node_get_name(decl) : NULL;
    if (decl && struct_decl_node_get_generics(decl)) {
      check_define_template(sema, name, stmt, 0);
    } else {
      clux_type_t *type = check_build_struct(sema, stmt);
      /* §8.12 P15：顶层装饰器在 define 前求值（类型语句 eval-only，对齐
         exec P14 三段式的拦截语义）；attr 成员装饰器就地链式检查。 */
      for (size_t didx = 0; didx < stmt_struct_node_get_decorator_count(stmt);
           didx++) {
        check_decorator(sema, stmt_struct_node_get_decorator(stmt, didx), NULL);
      }
      check_define_type_name(sema, name, type, 0);
    }
    return;
  }
  case CLUX_NODE_STMT_CLASS: {
    /* #411 class 登记通道：泛型走模板；非泛型带体走 build（字段壳 +
       define）→ install 方法（含 ②d 合成四钩子，__init__ 进方法表供
       位置构造签名交验）；无体前向声明降级占位（随后续批次）。装饰器
       eval-only（与 struct 侧同构）。 */
    node_t *decl = stmt_class_node_get_class_decl(stmt);
    node_t *name = decl ? class_decl_node_get_name(decl) : NULL;
    if (decl && class_decl_node_get_generics(decl)) {
      check_define_template(sema, name, stmt, 0);
    } else {
      clux_type_t *type = check_build_class(sema, stmt);
      for (size_t didx = 0; didx < stmt_class_node_get_decorator_count(stmt);
           didx++) {
        check_decorator(sema, stmt_class_node_get_decorator(stmt, didx), NULL);
      }
      check_define_type_name(sema, name, type, 0);
      /* 类型名 define 后安装方法名单（签名可解析 class 自身）。 */
      check_class_install_methods(sema, stmt, type);
      /* #412 可见性：pub 名单安装（空名单也置位，private 判定生效）。 */
      check_class_install_visibility(sema, stmt, type);
    }
    return;
  }
  case CLUX_NODE_STMT_ENUM: {
    node_t *decl = stmt_enum_node_get_enum_decl(stmt);
    node_t *name = decl ? enum_decl_node_get_name(decl) : NULL;
    for (size_t didx = 0; didx < stmt_enum_node_get_decorator_count(stmt);
         didx++) {
      check_decorator(sema, stmt_enum_node_get_decorator(stmt, didx), NULL);
    }
    check_define_type_name(sema, name, check_build_enum(sema, stmt), 0);
    return;
  }
  case CLUX_NODE_STMT_UNION: {
    node_t *decl = stmt_union_node_get_union_decl(stmt);
    node_t *name = decl ? union_node_get_name(decl) : NULL;
    if (decl && union_node_get_generics(decl)) {
      check_define_template(sema, name, stmt, 0);
    } else {
      for (size_t didx = 0; didx < stmt_union_node_get_decorator_count(stmt);
           didx++) {
        check_decorator(sema, stmt_union_node_get_decorator(stmt, didx), NULL);
      }
      check_define_type_name(sema, name, check_build_union(sema, stmt), 0);
    }
    return;
  }
  case CLUX_NODE_STMT_BITFIELD: {
    node_t *decl = stmt_bitfield_node_get_bitfield_decl(stmt);
    node_t *name = decl ? bitfield_decl_node_get_name(decl) : NULL;
    for (size_t didx = 0; didx < stmt_bitfield_node_get_decorator_count(stmt);
         didx++) {
      check_decorator(sema, stmt_bitfield_node_get_decorator(stmt, didx), NULL);
    }
    check_define_type_name(sema, name, check_build_bitfield(sema, stmt), 0);
    return;
  }
  case CLUX_NODE_STMT_INTERFACE: {
    /* §8.9 P12：真实构建后登记——约束表达式经 check_type_eval 可解析出
       interface 类型（结构判定/派生判定的输入）。构建失败降级占位。
       §8.14 P17：泛型定义登记模板值（与 struct/union 同构），实例体
       （物化后 GENERICS 已摘除非泛型）走真实构建；约束/类型位置的
       IWriter[W] 实例使用点经 check_type_eval 的 SUBSCRIPT 通道解析。 */
    node_t *decl = stmt_interface_node_get_interface_decl(stmt);
    node_t *name = decl ? interface_decl_node_get_name(decl) : NULL;
    if (decl && interface_decl_node_get_generics(decl)) {
      check_define_template(sema, name, stmt, 0);
    } else {
      for (size_t didx = 0;
           didx < stmt_interface_node_get_decorator_count(stmt);
           didx++) {
        check_decorator(
            sema, stmt_interface_node_get_decorator(stmt, didx), NULL);
      }
      check_define_type_name(sema, name, check_build_interface(sema, stmt), 0);
    }
    return;
  }
  case CLUX_NODE_STMT_EXTERN_CFUNC: {
    /* §4.17.6 FFI 禁令（2026-12-05 裁决，#424）：cfunc 形参与返回类型
       拒绝非平凡——判定统一走 #408 trivial 正交字段（与 cunion 域门禁
       同一谓词，非平凡 ⊇ 需析构）。指针恒平凡（*T、*void 借用通道）。
       预扫描通道（report=0）：类型可解析才判，照常登记。 */
    node_t *params = stmt_extern_cfunc_node_get_params(stmt);
    size_t count = params ? func_params_node_get_param_count(params) : 0;
    for (size_t pidx = 0; pidx < count; pidx++) {
      node_t *param = func_params_node_get_param(params, pidx);
      node_t *ptype = param ? func_param_node_get_type(param) : NULL;
      clux_type_t *type = ptype ? check_type_eval(sema, ptype, 0) : NULL;
      if (type && !clux_type_is_trivial(type)) {
        const char *tname = clux_type_get_name(type);
        if (!tname) {
          tname = "<unknown>";
        }
        clux_context_diag(sema->ctx,
                          CLUX_DIAG_ERROR,
                          node_get_location(param),
                          "FFI boundary rejects non-trivial type '%s': "
                          "C ABI cannot move clux objects; pass '*%s' "
                          "or use the '*void' channel instead",
                          tname,
                          tname);
      }
    }
    node_t *rnode = stmt_extern_cfunc_node_get_return(stmt);
    clux_type_t *rtype = rnode ? check_type_eval(sema, rnode, 0) : NULL;
    if (rtype && !clux_type_is_trivial(rtype)) {
      const char *tname = clux_type_get_name(rtype);
      if (!tname) {
        tname = "<unknown>";
      }
      clux_context_diag(sema->ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(rnode),
                        "FFI boundary rejects non-trivial type '%s': "
                        "C ABI cannot move clux objects; pass '*%s' "
                        "or use the '*void' channel instead",
                        tname,
                        tname);
    }
    check_define_value_name(
        sema, stmt_extern_cfunc_node_get_name(stmt), NULL, 0);
    return;
  }
  case CLUX_NODE_STMT_EXTERN_VAR: {
    /* §4.17.6 FFI 禁令同判（#424 统一 trivial）：extern 变量类型拒绝
       非平凡。 */
    node_t *tnode = stmt_extern_var_node_get_type(stmt);
    clux_type_t *type = tnode ? check_type_eval(sema, tnode, 0) : NULL;
    if (type && !clux_type_is_trivial(type)) {
      const char *tname = clux_type_get_name(type);
      if (!tname) {
        tname = "<unknown>";
      }
      clux_context_diag(sema->ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(tnode),
                        "FFI boundary rejects non-trivial type '%s': "
                        "C ABI cannot move clux objects; pass '*%s' "
                        "or use the '*void' channel instead",
                        tname,
                        tname);
    }
    check_define_value_name(sema, stmt_extern_var_node_get_name(stmt), NULL, 0);
    return;
  }
  case CLUX_NODE_STMT_COMPTIME_IF:
    /* 槽布局与 STMT_IF 相同：THEN/ELSE 为块，体内声明照常注册。 */
    check_module_register_list(sema, node_get_child(stmt, 2));
    check_module_register_list(sema, node_get_child(stmt, 3));
    return;
  case CLUX_NODE_STMT_COMPTIME_FOREACH:
    /* 槽布局与 STMT_FOREACH 相同：BODY 为块。 */
    check_module_register_list(sema, node_get_child(stmt, 4));
    return;
  default:
    return; /* import/reexport/extern_lib/test/表达式语句不登记 */
  }
}

/* ---- 函数体帧（第二遍） ---- */

/* 捕获表：FUNC_CAPTURES（FUNC_CAPTURE 单项，或 defer 容错下的
   FUNC_PARAMS 形态）。类型标注按类型位置报 diag，默认值 P7 跳过。 */
static void check_captures(clux_sema_t *sema, node_t *captures) {
  if (!captures || node_get_kind(captures) != CLUX_NODE_FUNC_CAPTURES) {
    return;
  }
  vec_t *children = node_get_children(captures);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    node_t *child = vec_get(children, idx);
    if (!child) {
      continue;
    }
    if (node_get_kind(child) == CLUX_NODE_FUNC_CAPTURE) {
      clux_type_t *type =
          check_type_eval(sema, func_capture_node_get_type(child), 1);
      check_define_value_name(sema, func_capture_node_get_name(child), type, 1);
    } else if (node_get_kind(child) == CLUX_NODE_FUNC_PARAMS) {
      size_t count = func_params_node_get_param_count(child);
      for (size_t pidx = 0; pidx < count; pidx++) {
        node_t *param = func_params_node_get_param(child, pidx);
        clux_type_t *type =
            check_type_eval(sema, func_param_node_get_type(param), 1);
        check_define_value_name(sema, func_param_node_get_name(param), type, 1);
      }
    }
  }
}

/* ---- §8.8 P10：DFA 确定性赋值（§8.6） ---- */

/* 局部 var 赋值状态栈：栈顶向下首个同名即内层遮蔽（与作用域链同构）。
   帧内活动（dfa_frames>0）才启用——模块级 var 不参与。 */

/* 自栈顶向下找首个同名条目（内层遮蔽）。 */
static sema_dfa_entry_t *check_dfa_find(clux_sema_t *sema, const char *name) {
  if (!name) {
    return NULL;
  }
  for (size_t idx = vec_get_size(sema->dfa_entries); idx > 0; idx--) {
    sema_dfa_entry_t *entry =
        (sema_dfa_entry_t *)vec_get(sema->dfa_entries, idx - 1);
    if (entry->name && strcmp(entry->name, name) == 0) {
      return entry;
    }
  }
  return NULL;
}

/* 注册点：只有函数体局部 STMT_VAR（形参/迭代变量/嵌套函数名天然已赋
   或不参与）。assigned 按初值 AST 形态：有初值且非 undefined 即已赋
   （运行期 TDZ 只在无初值/undefined 时出现，shadow 可演算性与之无关）。
   名字取 location 文本拷贝，所有权归条目（截断/销毁时释放）。 */
static void
check_dfa_define(clux_sema_t *sema, node_t *name_node, int assigned) {
  if (!sema->dfa_frames || !name_node) {
    return;
  }
  allocator_t *allocator = clux_context_get_allocator(sema->ctx);
  char *name = check_name_of(allocator, name_node);
  if (!name) {
    return;
  }
  sema_dfa_entry_t *entry = allocator_alloc(allocator, sizeof(*entry));
  entry->name = name;
  entry->assigned = assigned;
  vec_push(sema->dfa_entries, entry);
}

/* 消费点：名字引用命中未赋条目即报（与运行期 TDZ 消息分离的静态消息，
   §8.6）。 */
static void
check_dfa_consume(clux_sema_t *sema, node_t *node, const char *name) {
  if (!sema->dfa_frames || !name || sema->locate_exempt) {
    return; /* locate_exempt：#out(x) 名字叶操作数不算读消费（5.17.1
               规则12——委托是地址转交非值读取，TDZ 变量直接委托） */
  }
  sema_dfa_entry_t *entry = check_dfa_find(sema, name);
  if (entry && !entry->assigned) {
    clux_context_diag(sema->ctx,
                      CLUX_DIAG_ERROR,
                      node_get_location(node),
                      "use before assignment '%s'",
                      name);
  }
}

/* const 静态检查的 TDZ 豁免探针：name-form 目标命中未赋条目（对齐
   运行期 TDZ 首赋值旁路 mutable 检查）。必须在 check_dfa_assign_target
   置位前调用；非 name-form/无条目（模块级 var/形参）视为已赋。 */
static int check_dfa_target_is_unassigned(clux_sema_t *sema, node_t *left) {
  if (!sema->dfa_frames || !check_is_name_form(left)) {
    return 0;
  }
  allocator_t *allocator = clux_context_get_allocator(sema->ctx);
  char *name = check_name_of(allocator, left);
  sema_dfa_entry_t *entry = check_dfa_find(sema, name);
  int unassigned = entry && !entry->assigned;
  allocator_free(allocator, (void **)&name);
  return unassigned;
}

/* 赋值标记：EXPR_ASSIGN 左操作数 name-form 时先置位（赋值目标不是
   消费点；先置位再求值左侧，查表天然不再误报）。非 name-form 目标
   （member/subscript）不标记——其 base 读取按正常消费点检查。 */
static void check_dfa_assign_target(clux_sema_t *sema, node_t *left) {
  if (!sema->dfa_frames || !check_is_name_form(left)) {
    return;
  }
  allocator_t *allocator = clux_context_get_allocator(sema->ctx);
  char *name = check_name_of(allocator, left);
  sema_dfa_entry_t *entry = check_dfa_find(sema, name);
  if (entry) {
    entry->assigned = 1;
  }
  allocator_free(allocator, (void **)&name);
}

/* assigned 快照（if 合流/循环保守/短路与三元不提升/defer 隔离用）。
   调用方持 flags 数组，check_dfa_restore 恢复并释放。 */
static int *check_dfa_snapshot(clux_sema_t *sema, size_t *out_size) {
  size_t size = vec_get_size(sema->dfa_entries);
  *out_size = size;
  if (!size) {
    return NULL;
  }
  allocator_t *allocator = clux_context_get_allocator(sema->ctx);
  int *flags = allocator_alloc(allocator, size * sizeof(int));
  for (size_t idx = 0; idx < size; idx++) {
    flags[idx] =
        ((sema_dfa_entry_t *)vec_get(sema->dfa_entries, idx))->assigned;
  }
  return flags;
}

static void check_dfa_restore(clux_sema_t *sema, int *flags, size_t size) {
  if (flags) {
    for (size_t idx = 0; idx < size && idx < vec_get_size(sema->dfa_entries);
         idx++) {
      ((sema_dfa_entry_t *)vec_get(sema->dfa_entries, idx))->assigned =
          flags[idx];
    }
    allocator_t *allocator = clux_context_get_allocator(sema->ctx);
    allocator_free(allocator, (void **)&flags);
  }
}

/* 水位标记：与 5 对 scope push/pop 配对（块/for/foreach/defer + 帧内
   任意嵌套），pop 截断 entries（vec 不持元素所有权，条目手工释放）。 */
static void check_dfa_mark_push(clux_sema_t *sema) {
  if (!sema->dfa_frames) {
    return;
  }
  allocator_t *allocator = clux_context_get_allocator(sema->ctx);
  size_t *mark = allocator_alloc(allocator, sizeof(size_t));
  *mark = vec_get_size(sema->dfa_entries);
  vec_push(sema->dfa_marks, mark);
}

static void check_dfa_mark_pop(clux_sema_t *sema) {
  if (!sema->dfa_frames) {
    return;
  }
  allocator_t *allocator = clux_context_get_allocator(sema->ctx);
  size_t size = vec_get_size(sema->dfa_marks);
  if (!size) {
    return;
  }
  size_t *mark = (size_t *)vec_get(sema->dfa_marks, size - 1);
  size_t target = *mark;
  allocator_free(allocator, (void **)&mark);
  vec_pop(sema->dfa_marks);
  size = vec_get_size(sema->dfa_entries);
  while (size > target) {
    sema_dfa_entry_t *entry =
        (sema_dfa_entry_t *)vec_get(sema->dfa_entries, size - 1);
    allocator_free(allocator, (void **)&entry->name);
    allocator_free(allocator, (void **)&entry);
    vec_pop(sema->dfa_entries);
    size--;
  }
}

/* 捕获消费检查：FUNC_CAPTURE 名字按定义点外层条目做消费点检查
   （捕获即拷贝，捕获点即消费点）。帧换栈/defer 隔离前调用。
   FUNC_PARAMS 容错形态与 check_captures 一致地展开。 */
static void check_dfa_capture_consumes(clux_sema_t *sema, node_t *captures) {
  if (!captures || node_get_kind(captures) != CLUX_NODE_FUNC_CAPTURES ||
      !sema->dfa_frames) {
    return;
  }
  vec_t *children = node_get_children(captures);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    node_t *child = vec_get(children, idx);
    if (!child) {
      continue;
    }
    if (node_get_kind(child) == CLUX_NODE_FUNC_CAPTURE) {
      node_t *name_node = func_capture_node_get_name(child);
      allocator_t *allocator = clux_context_get_allocator(sema->ctx);
      char *name = check_name_of(allocator, name_node);
      check_dfa_consume(sema, name_node, name);
      allocator_free(allocator, (void **)&name);
    } else if (node_get_kind(child) == CLUX_NODE_FUNC_PARAMS) {
      size_t count = func_params_node_get_param_count(child);
      for (size_t pidx = 0; pidx < count; pidx++) {
        node_t *param = func_params_node_get_param(child, pidx);
        node_t *name_node = func_param_node_get_name(param);
        allocator_t *allocator = clux_context_get_allocator(sema->ctx);
        char *name = check_name_of(allocator, name_node);
        check_dfa_consume(sema, name_node, name);
        allocator_free(allocator, (void **)&name);
      }
    }
  }
}

/* 函数体帧：push scope → 捕获 → 形参（先全部登记再查默认值——默认
   值可引用任意形参）→ 返回类型 → 逐语句检查 → pop。
   STMT_FUNC 与闭包 EXPR_FUNC_DECL 共用本通道。泛型定义体不检查
   （实例体的检查随实例化通道，P8+）。P10：帧换栈——捕获名先按外层
   条目做消费点检查，再换空白帧进体（嵌套帧不查外层自由名，首版
   保守）；出帧清空 entries 还原外层栈。 */
static void check_func_decl(clux_sema_t *sema, node_t *decl) {
  if (!decl || func_decl_node_get_generics(decl)) {
    return;
  }
  clux_context_t *ctx = sema->ctx;
  check_dfa_capture_consumes(sema, func_decl_node_get_captures(decl));
  vec_t *saved_entries = sema->dfa_entries;
  sema->dfa_entries = create_vec(clux_context_get_allocator(ctx));
  sema->dfa_frames++;
  clux_context_push_scope(ctx);
  node_t *body = func_decl_node_get_body(decl);
  check_captures(sema, func_decl_node_get_captures(decl));
  node_t *params = func_decl_node_get_params(decl);
  size_t count = params ? func_params_node_get_param_count(params) : 0;
  for (size_t idx = 0; idx < count; idx++) {
    node_t *param = func_params_node_get_param(params, idx);
    clux_type_t *type =
        check_type_eval(sema, func_param_node_get_type(param), 1);
    check_define_value_name(sema, func_param_node_get_name(param), type, 1);
  }
  for (size_t idx = 0; idx < count; idx++) {
    node_t *param = func_params_node_get_param(params, idx);
    check_expr_checked(sema, func_param_node_get_default(param));
  }
  /* P9：签名返回类型进 return_type 上下文（体内 return 匹配依据），
     出体恢复外层（嵌套函数互不串扰）。 */
  clux_type_t *saved_return = sema->return_type;
  sema->return_type = check_type_eval(sema, func_decl_node_get_return(decl), 1);
  if (body) {
    check_stmt(sema, body);
  }
  sema->return_type = saved_return;
  clux_context_pop_scope(ctx);
  /* P10：帧收尾——清空本帧 entries（vec 不持所有权，条目手工释放）
     后还原外层栈。 */
  {
    allocator_t *allocator = clux_context_get_allocator(ctx);
    size_t size = vec_get_size(sema->dfa_entries);
    while (size > 0) {
      sema_dfa_entry_t *entry =
          (sema_dfa_entry_t *)vec_get(sema->dfa_entries, size - 1);
      allocator_free(allocator, (void **)&entry->name);
      allocator_free(allocator, (void **)&entry);
      vec_pop(sema->dfa_entries);
      size--;
    }
    delete_vec(&sema->dfa_entries);
  }
  sema->dfa_entries = saved_entries;
  sema->dfa_frames--;
}

/* ---- 语句检查 ---- */

/* 值 → 绑定类型：可演算的值类型（排除占位 error/类型族——var 不可绑
   定 type value，var T = i32 的类型标注治理是 STMT_TYPE 的职责）。 */
static clux_type_t *check_value_bind_type(clux_value_t *value) {
  if (!value || check_is_opaque_value(value)) {
    return NULL;
  }
  return clux_value_get_type(value);
}

/* ---- P9：语句级检查 ---- */

/* 兼容判定（§8.4）：值与目标类型恒等或经引擎 safe_cast 吸收即兼容
   （var 初始化/赋值/实参/return 与运行期走同一通道，失败消息天然与
   exec 逐字一致）。任一侧不可演算或类型族值降级放行（P9 不硬报
   未知形态）。不兼容返回真 error（调用侧转 diag），兼容返回 NULL。 */
static clux_value_t *check_safe_cast_gap(clux_sema_t *sema,
                                         clux_value_t *value,
                                         clux_type_t *target) {
  if (!value || !target || check_is_opaque_value(value)) {
    return NULL;
  }
  clux_type_t *source = clux_value_get_type(value);
  /* OUT 目标吸收 base 值（§5.17 规则1 写通道）：TDZ 首赋值/履行写
     （p.* = v / out T 目标首写）按剥离 OUT 的 base 目标判兼容；OUT 值
     源侧读/转传经 out vtable safe_cast 委托 base 读通道——两侧同构
     由委托+剥离合围，类型判等不受影响（OUT(T)≠T 严格）。 */
  if (clux_type_get_kind(target) == CLUX_TYPE_OUT) {
    target = clux_type_out_unwrap(target);
  }
  if (clux_type_equal(source, target)) {
    return NULL;
  }
  clux_value_t *cast = clux_context_safe_cast(sema->ctx, value, target, NULL);
  return check_is_real_error(cast) ? cast : NULL;
}

/* 隐式构造资格（白皮书 §3.15 统一钩子协议，批F-3 裁决三：有钩子必须
   用钩子，与 N5 n5_implicit_init_hook 同谓词）：目标为 class 且带
   指针 self 的 __init__ method 即命中退化（#420 三表删除后钩子宿主
   仅 class——struct 是纯数据记录，无钩子，走 memcpy/报错通道）。
   命中还须退化为 T::__init__(a.&, src) 调用后可交验通过：__init__
   恰一值形参且 source 判等（与调用交验同判据）——退化产物发生在
   check-1 之后，phase_c 无实参交验通道，此处的静态镜像校验就是
   唯一把关点（#420：class↔class / struct→class 异型赋值静默位拷贝
   缺口由此收口）。check 放行面严格 ⊆ N5 退化面（var 定义槽/直调
   实参/return/var VALUE 槽一层构造字段），命中即免 safe_cast 报错；
   不命中仍按通道报错（memcpy 直通只限无钩子类型，§3.15）。值 self
   钩子维持非合法形态（不命中）。 */
static int check_implicit_init_hit(clux_type_t *target,
                                   clux_type_t *source,
                                   node_t *source_node) {
  /* N5 四槽退化均以名字形态源为前提（n5_is_name_form 门控），check
     放行面须 ⊆ 退化面：字面量/成员访问等非名字叶源 N5 不退化，
     放行会造成静默位拷贝初始化（缺口 3b）。 */
  if (!check_is_name_form(source_node) || !target || !source ||
      clux_type_get_kind(target) != CLUX_TYPE_CLASS ||
      !clux_class_is_method(target, "__init__")) {
    return 0;
  }
  const clux_class_attr_t *attr = clux_class_find_attr(target, "__init__");
  clux_value_t *fn = attr ? attr->value : NULL;
  clux_type_t *ftype = fn ? clux_value_get_type(fn) : NULL;
  if (!ftype || clux_type_get_kind(ftype) != CLUX_TYPE_FUNC ||
      clux_func_param_count(ftype) != 2) {
    return 0;
  }
  clux_type_t *self_param = clux_type_out_unwrap(clux_func_get_param(ftype, 0));
  if (!self_param || clux_type_get_kind(self_param) != CLUX_TYPE_PTR) {
    return 0;
  }
  return clux_type_equal(source, clux_func_get_param(ftype, 1));
}

/* 构造源隐式构造资格（批F-3 裁决一/二，与 N5 n5_lc_plan INIT_ARG 分支
   同谓词）：初值是构造表达式（匿名 .{...} / 异型 .V{args}）且目标 T
   带指针 self + 至少一个非 self 形参的 __init__ → N5 退化为
   var $tmp:U = <构造>; T::__init__(a.&, $tmp)，V→U 兼容经 var 初始化
   safe_cast 通道兜底。命中即免 gap 报错；无 __init__ 或无值形参不命中
   （memcpy/报错通道不受影响）。 */
static int check_construct_init_hit(clux_type_t *target) {
  if (!target || clux_type_get_kind(target) != CLUX_TYPE_CLASS ||
      !clux_class_is_method(target, "__init__")) {
    return 0;
  }
  const clux_class_attr_t *attr = clux_class_find_attr(target, "__init__");
  clux_value_t *fn = attr ? attr->value : NULL;
  clux_type_t *ftype = fn ? clux_value_get_type(fn) : NULL;
  if (!ftype || clux_type_get_kind(ftype) != CLUX_TYPE_FUNC ||
      clux_func_param_count(ftype) < 2) {
    return 0;
  }
  clux_type_t *self_param = clux_type_out_unwrap(clux_func_get_param(ftype, 0));
  clux_type_t *param = clux_func_get_param(ftype, 1);
  if (!self_param || !param ||
      clux_type_get_kind(self_param) != CLUX_TYPE_PTR) {
    return 0;
  }
  return 1;
}

/* 到位钩子存在性（批F-3 位置构造放行判定）：T 带指针 self 的 __init__
   即钩子存在，形参个数不限（退化为 T::__init__(a.&, args...) 后由
   phase_c 调用交验报错，裁决三）。与 check_construct_init_hit 的差别：
   不要求首个非 self 形参——N5_LC_INIT unpack 退化面（位置构造成员直传
   钩子）无需 param1；INIT_ARG 中转退化面（$tmp:U 标注）才需要。 */
static int check_init_hook_present(clux_type_t *target) {
  if (!target || clux_type_get_kind(target) != CLUX_TYPE_CLASS ||
      !clux_class_is_method(target, "__init__")) {
    return 0;
  }
  const clux_class_attr_t *attr = clux_class_find_attr(target, "__init__");
  clux_value_t *fn = attr ? attr->value : NULL;
  clux_type_t *ftype = fn ? clux_value_get_type(fn) : NULL;
  if (!ftype || clux_type_get_kind(ftype) != CLUX_TYPE_FUNC ||
      clux_func_param_count(ftype) < 1) {
    return 0;
  }
  clux_type_t *self_param = clux_type_out_unwrap(clux_func_get_param(ftype, 0));
  if (!self_param || clux_type_get_kind(self_param) != CLUX_TYPE_PTR) {
    return 0;
  }
  return 1;
}

/* 构造源 class 字段槽协议判定（#411，§5.16.5-4）：结构化构造源中
   class 类型字段槽只允许两种来源——内层位置构造 .C{...}（经 __init__
   协议交验）或同类型值（经 __init_copy__）；字面异型直通报协议错并给
   指引（§5.16.8-7）。owner 是构造源基准类型（struct）；返回 1=协议
   覆盖（合法形态放行或协议错已报——调用方跳过 safe_cast gap 防双报），
   0=非 class 字段槽（走既有通道）。 */
static int check_class_slot_covered(clux_sema_t *sema,
                                    clux_type_t *owner,
                                    node_t *elem,
                                    clux_value_t *value) {
  if (!owner || !elem ||
      node_get_kind(elem) != CLUX_NODE_EXPR_CONSTRUCT_FIELD) {
    return 0;
  }
  node_t *fname = construct_field_node_get_name(elem);
  if (!fname) {
    return 0;
  }
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  char *fstr = location_get(node_get_location(fname), allocator);
  const clux_struct_field_t *field =
      fstr ? clux_struct_find_field(owner, fstr) : NULL;
  allocator_free(allocator, (void **)&fstr);
  if (!field || !field->type ||
      clux_type_get_kind(field->type) != CLUX_TYPE_CLASS) {
    return 0;
  }
  /* 两合法形态：内层位置构造（经 __init__）；同类型值（经
     __init_copy__）。 */
  node_t *value_node = construct_field_node_get_value(elem);
  if (value_node && node_get_kind(value_node) == CLUX_NODE_EXPR_CONSTRUCT) {
    return 1;
  }
  if (value && !check_is_opaque_value(value) &&
      clux_type_equal(clux_value_get_type(value), field->type)) {
    return 1;
  }
  const char *cname = clux_type_get_name(field->type);
  clux_context_diag(ctx,
                    CLUX_DIAG_ERROR,
                    node_get_location(elem),
                    "class field of type '%s' must be initialized by "
                    "positional construction '%s{...}' or a same-type value",
                    cname ? cname : "<unknown>",
                    cname ? cname : "<unknown>");
  return 1;
}

/* #411：class 位置构造协议交验（§5.16.1-2/§5.16.8-7）——.C{args}
   语义期按 __init__ 签名报个数/类型错（C.__init__(dst, args) 调用
   形态物化归 N5 槽位通道，#413 开 class 门禁）。具名元素与 __init__
   互斥拒绝（与 struct 侧同文案）；不可演算实参不硬报（与
   check_call_value 同则）；无 __init__ 或签名不可解析降级静默
   （未装表/签名异常）。self 是 param 0（合成/显式钩子同协议），
   期待实参个数 = pcount - 1。 */
static void check_class_init_protocol(clux_sema_t *sema,
                                      clux_type_t *type,
                                      node_t *node,
                                      clux_value_t **values,
                                      size_t elem_count,
                                      int anon_slot) {
  clux_context_t *ctx = sema->ctx;
  const char *type_name = clux_type_get_name(type);
  type_name = type_name ? type_name : "<anonymous>";
  const clux_class_attr_t *init_attr = clux_class_find_attr(type, "__init__");
  clux_value_t *fn = init_attr ? init_attr->value : NULL;
  clux_type_t *sig =
      fn && !check_is_opaque_value(fn) ? clux_value_get_type(fn) : NULL;
  int sig_ok = sig && clux_type_get_kind(sig) == CLUX_TYPE_FUNC &&
               clux_func_param_count(sig) >= 1; /* param 0: self 目标位 */
  size_t pcount = sig_ok ? clux_func_param_count(sig) : 0;
  size_t positional = 0;
  int named_rejected = 0;
  for (size_t idx = 0; idx < elem_count; idx++) {
    node_t *elem = construct_node_get_elem(node, idx);
    if (elem && node_get_kind(elem) == CLUX_NODE_EXPR_CONSTRUCT_FIELD) {
      if (anon_slot) {
        /* 匿名槽具名元素（form 4，§5.16.5-6 #413 保留通道）：字段名
           命中 class 字段表 → 静默放行交 N5 __init_copy__ 临时三连
           （named 不按 __init__ 签名计数）；未命中报 no field——异型
           匿名隐式构造按 #413 裁决有意删除（struct 侧静默现状留观察，
           class 侧明确报错）。 */
        node_t *fname = construct_field_node_get_name(elem);
        if (fname) {
          allocator_t *allocator = clux_context_get_allocator(ctx);
          char *fstr = location_get(node_get_location(fname), allocator);
          int hit = 0;
          if (fstr) {
            size_t fcount = clux_struct_field_count(type);
            for (size_t fidx = 0; fidx < fcount; fidx++) {
              const clux_struct_field_t *field =
                  clux_struct_get_field(type, fidx);
              if (field && field->name && strcmp(field->name, fstr) == 0) {
                hit = 1;
                break;
              }
            }
            if (!hit) {
              clux_context_diag(ctx,
                                CLUX_DIAG_ERROR,
                                node_get_location(elem),
                                "type '%s' has no field '%s'",
                                type_name,
                                fstr);
            }
            allocator_free(allocator, (void **)&fstr);
          }
        }
        named_rejected = 1; /* 个数检查跳过：named 走三连不计数 */
        continue;
      }
      if (sig_ok) {
        /* 具名元素与钩子互斥（与 struct 侧同文案）。 */
        clux_context_diag(ctx,
                          CLUX_DIAG_ERROR,
                          node_get_location(elem),
                          "cannot construct '%s' with named fields: "
                          "'__init__' is present",
                          type_name);
        named_rejected = 1;
      }
      continue;
    }
    positional++;
    if (!sig_ok || positional >= pcount) {
      continue; /* 超签名的实参归个数控错统一报 */
    }
    if (!values[idx] || check_is_opaque_value(values[idx])) {
      continue; /* 不可演算实参不硬报 */
    }
    clux_type_t *ptype = clux_func_get_param(sig, positional);
    clux_type_t *atype = clux_value_get_type(values[idx]);
    if (!ptype || clux_type_equal(atype, ptype)) {
      continue;
    }
    clux_value_t *gap = check_safe_cast_gap(sema, values[idx], ptype);
    if (gap) {
      const char *pname = clux_type_get_name(ptype);
      const char *aname = clux_type_get_name(atype);
      clux_context_diag(ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(elem),
                        "constructor argument %zu of class '%s' requires "
                        "type '%s', got '%s'",
                        positional,
                        type_name,
                        pname ? pname : "<unknown>",
                        aname ? aname : "<unknown>");
    }
  }
  /* 具名元素已单独报互斥错（或匿名场景走三连不计数），收尾个数检查
     跳过（避免双报）。 */
  if (sig_ok && !named_rejected && positional != pcount - 1) {
    size_t expect = pcount - 1;
    clux_context_diag(ctx,
                      CLUX_DIAG_ERROR,
                      node_get_location(node),
                      "constructor of class '%s' expects %zu argument%s, "
                      "got %zu",
                      type_name,
                      expect,
                      expect == 1 ? "" : "s",
                      positional);
  }
}

/* 条件须 bool（if/while/do-while/for/assert/static assert，与 exec/stmt.c
   的运行期判定同构、消息逐字一致）。可演算非 bool 报 diag；不可演算
   降级。what 为语句名（"while"/"assert" 等）。 */
static void check_cond_bool(clux_sema_t *sema,
                            clux_value_t *cond,
                            node_t *node,
                            const char *what) {
  if (!cond || check_is_opaque_value(cond)) {
    return;
  }
  clux_type_t *type = clux_value_get_type(cond);
  if (clux_type_get_kind(type) != CLUX_TYPE_BOOL) {
    const char *type_name = clux_type_get_name(type);
    clux_context_diag(sema->ctx,
                      CLUX_DIAG_ERROR,
                      node_get_location(node),
                      "%s condition must be 'bool', got '%s'",
                      what,
                      type_name ? type_name : "<unknown>");
  }
}

static void check_stmt(clux_sema_t *sema, node_t *stmt) {
  if (!stmt) {
    return;
  }
  clux_context_t *ctx = sema->ctx;
  switch (node_get_kind(stmt)) {
  case CLUX_NODE_STMT_BLOCK: {
    clux_context_push_scope(ctx);
    check_dfa_mark_push(sema);
    size_t count = stmt_block_node_get_stmt_count(stmt);
    for (size_t idx = 0; idx < count; idx++) {
      check_stmt(sema, stmt_block_node_get_stmt(stmt, idx));
    }
    check_dfa_mark_pop(sema);
    clux_context_pop_scope(ctx);
    return;
  }
  case CLUX_NODE_STMT_VAR: {
    /* 标注优先、推断兜底（声明类型治理 var 绑定）；类型结果表锚点
       是 STMT_VAR 语句节点本体。P9：标注与初值兼有时走 safe_cast
       兼容判定（与运行期 var 初始化同一通道）。 */
    if (check_is_discard_name(sema, stmt_var_node_get_name(stmt))) {
      clux_context_diag(sema->ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(stmt),
                        "'_' is reserved for discarding values and "
                        "cannot be declared");
    }
    clux_type_t *type = check_type_eval(sema, stmt_var_node_get_type(stmt), 1);
    node_t *value_node = stmt_var_node_get_value(stmt);
    /* 批F-2/F-3（#402 修复）：初值上下文标志仅在初值本身是构造时置位
       （CONSTRUCT 字段槽放行面见 EXPR_CONSTRUCT）——非构造初值（如
       g(.S{f: y}) 的调用）不得让嵌套构造错误继承 var 目标位；初值检
       查完即清——后续兄弟语句的构造不再享受。 */
    if (value_node && node_get_kind(value_node) == CLUX_NODE_EXPR_CONSTRUCT) {
      sema->construct_in_var_value = 1;
      sema->construct_slot_target = type; /* 批F-3 到位判定：第一层构造可判位 */
    }
    clux_value_t *value = check_expr_checked(sema, value_node);
    sema->construct_in_var_value = 0;
    sema->construct_slot_target = NULL;
    if (type && value) {
      /* 异型源命中 __init__ 隐式构造（名字叶源，N5 INIT_SINGLE 退化面
  内）或构造源命中（匿名/异型 .V{args}，N5 INIT_ARG 退化面内）免报；
         先判再查避免产生 gap error 值（§3.15 矩阵，批F-2/批F-3）。 */
      int init_hit = check_implicit_init_hit(
                         type, clux_value_get_type(value), value_node) ||
                     (value_node &&
                      node_get_kind(value_node) == CLUX_NODE_EXPR_CONSTRUCT &&
                      check_construct_init_hit(type));
      clux_value_t *gap =
          init_hit ? NULL : check_safe_cast_gap(sema, value, type);
      if (gap) {
        check_error_diag(sema, value_node ? value_node : stmt, gap);
      }
    }
    clux_type_t *bind = type ? type : check_value_bind_type(value);
    /* §8.12 P15：有初值且非 undefined 时装饰器链式包装绑定类型（TDZ
       与 exec 同构跳过；无初值也不适用）。失败回退 last-good 防级联。 */
    if (value_node &&
        node_get_kind(value_node) != CLUX_NODE_LITERAL_UNDEFINED && bind) {
      clux_type_t *subject = bind;
      for (size_t didx = 0; didx < stmt_var_node_get_decorator_count(stmt);
           didx++) {
        subject = check_decorator(
            sema, stmt_var_node_get_decorator(stmt, didx), subject);
        if (subject) {
          bind = subject;
        }
      }
    }
    check_define_value_name(sema, stmt_var_node_get_name(stmt), bind, 1);
    sema_record_node_type(sema, stmt, bind);
    /* P10：函数体局部 var 登记赋值状态（形态级，与 phase_c 同粒度：有
       初值且非 undefined 即已赋；`var x: T;` 与 `= undefined` 均未赋）。
       不得以演算值非 NULL 判已赋——匿名构造源（TYPE 槽 NULL）check 演算
       按设计降级返回 NULL（EXPR_CONSTRUCT 出口），以其判已赋会让构造源
       var 的消费误报 use before assignment。 */
    check_dfa_define(sema,
                     stmt_var_node_get_name(stmt),
                     value_node && node_get_kind(value_node) !=
                                       CLUX_NODE_LITERAL_UNDEFINED);
    return;
  }
  case CLUX_NODE_STMT_IF: {
    node_t *cond_node = stmt_if_node_get_condition(stmt);
    check_cond_bool(sema, check_expr_checked(sema, cond_node), cond_node, "if");
    /* P10：两臂分别演算后合流——未赋集合取并集（两臂都赋才算赋）。
       无 else 时 else 臂等价于快照（不提升）。 */
    size_t base_size = 0;
    int *base = sema->dfa_frames ? check_dfa_snapshot(sema, &base_size) : NULL;
    check_stmt(sema, stmt_if_node_get_then(stmt));
    size_t then_size = 0;
    int *then_flags =
        sema->dfa_frames ? check_dfa_snapshot(sema, &then_size) : NULL;
    check_dfa_restore(sema, base, base_size);
    check_stmt(sema, stmt_if_node_get_else(stmt));
    if (then_flags) {
      for (size_t idx = 0;
           idx < then_size && idx < vec_get_size(sema->dfa_entries);
           idx++) {
        sema_dfa_entry_t *entry =
            (sema_dfa_entry_t *)vec_get(sema->dfa_entries, idx);
        entry->assigned = entry->assigned && then_flags[idx];
      }
      allocator_t *allocator = clux_context_get_allocator(ctx);
      allocator_free(allocator, (void **)&then_flags);
    }
    return;
  }
  case CLUX_NODE_STMT_WHILE: {
    /* P10：循环保守——出口保持循环前状态（体内赋值不提升，可能零次
       执行；cond 内赋值按循环前快照一并恢复）。 */
    size_t snap_size = 0;
    int *snap = sema->dfa_frames ? check_dfa_snapshot(sema, &snap_size) : NULL;
    node_t *cond_node = stmt_while_node_get_condition(stmt);
    check_cond_bool(
        sema, check_expr_checked(sema, cond_node), cond_node, "while");
    check_stmt(sema, stmt_while_node_get_body(stmt));
    check_dfa_restore(sema, snap, snap_size);
    return;
  }
  case CLUX_NODE_STMT_DO_WHILE: {
    check_stmt(sema, stmt_do_while_node_get_body(stmt));
    node_t *cond_node = stmt_do_while_node_get_condition(stmt);
    check_cond_bool(
        sema, check_expr_checked(sema, cond_node), cond_node, "do-while");
    return;
  }
  case CLUX_NODE_STMT_FOR: {
    clux_context_push_scope(ctx);
    check_dfa_mark_push(sema);
    node_t *init = stmt_for_node_get_init(stmt);
    if (init) {
      if (node_get_kind(init) == CLUX_NODE_STMT_VAR) {
        check_stmt(sema, init);
      } else {
        check_expr_checked(sema, init);
      }
    }
    /* P10：循环保守——init 后快照，cond/update/body 的赋值不提升。 */
    size_t snap_size = 0;
    int *snap = sema->dfa_frames ? check_dfa_snapshot(sema, &snap_size) : NULL;
    node_t *cond_node = stmt_for_node_get_condition(stmt);
    check_cond_bool(
        sema, check_expr_checked(sema, cond_node), cond_node, "for");
    check_expr_checked(sema, stmt_for_node_get_update(stmt));
    check_stmt(sema, stmt_for_node_get_body(stmt));
    check_dfa_restore(sema, snap, snap_size);
    check_dfa_mark_pop(sema);
    clux_context_pop_scope(ctx);
    return;
  }
  case CLUX_NODE_STMT_FOREACH: {
    /* iterable 在外层作用域求值（迭代变量对 iterable 不可见）。迭代
       变量绑定：标注优先、iterable 元素类型兜底（ARRAY/SLICE 取 base）；
       类型结果表锚点是迭代变量 NAME 节点。var/裸名两形态（§4.9）：
       var 每轮在轮作用域内重新定义；裸名前提是 name 已在外层定义，
       每轮给既有绑定赋值——解析既有绑定（未定义自动 diag），元素
       类型兼容性走 safe_cast 判定（与赋值同通道）。 */
    clux_value_t *iterable =
        check_expr_checked(sema, stmt_foreach_node_get_iterable(stmt));
    /* 类型结果表锚点：iterable 节点（脱糖 $iter 提升的类型回填）。 */
    sema_record_node_type(sema,
                          stmt_foreach_node_get_iterable(stmt),
                          iterable ? clux_value_get_type(iterable) : NULL);
    clux_context_push_scope(ctx);
    check_dfa_mark_push(sema);
    clux_type_t *type =
        check_type_eval(sema, stmt_foreach_node_get_type(stmt), 1);
    clux_type_t *bind = type;
    if (!bind && iterable) {
      clux_type_t *source = clux_value_get_type(iterable);
      clux_type_kind_t kind = clux_type_get_kind(source);
      if (kind == CLUX_TYPE_ARRAY) {
        bind = clux_array_get_base(source);
      } else if (kind == CLUX_TYPE_SLICE) {
        bind = clux_slice_get_base(source);
      }
    }
    node_t *name_node = stmt_foreach_node_get_name(stmt);
    if (stmt_foreach_node_get_keyword(stmt)) {
      check_define_value_name(sema, name_node, bind, 1);
      sema_record_node_type(sema, name_node, bind);
    } else {
      /* 裸名不是消费点（循环可能零次，赋值也不提升 DFA）。 */
      check_dfa_assign_target(sema, name_node);
      clux_value_t *target = check_expr_checked(sema, name_node);
      if (target && bind) {
        clux_value_t *element = clux_context_create_shadow_value(ctx, bind);
        clux_value_t *gap =
            check_safe_cast_gap(sema, element, clux_value_get_type(target));
        if (gap) {
          check_error_diag(sema, name_node, gap);
        }
      }
    }
    /* P10：循环保守——体内赋值不提升到出口（可能零次执行）。 */
    size_t snap_size = 0;
    int *snap = sema->dfa_frames ? check_dfa_snapshot(sema, &snap_size) : NULL;
    check_stmt(sema, stmt_foreach_node_get_body(stmt));
    check_dfa_restore(sema, snap, snap_size);
    check_dfa_mark_pop(sema);
    clux_context_pop_scope(ctx);
    return;
  }
  case CLUX_NODE_STMT_COMPTIME_IF:
  case CLUX_NODE_STMT_COMPTIME_FOREACH:
    return; /* 编译期构造整树跳过（walk 已剪枝/展开，emit 通道负责） */
  case CLUX_NODE_STMT_SWITCH: {
    check_expr_checked(sema, stmt_switch_node_get_value(stmt));
    node_t *branches = stmt_switch_node_get_body(stmt);
    size_t count =
        branches ? switch_branches_node_get_branch_count(branches) : 0;
    for (size_t idx = 0; idx < count; idx++) {
      node_t *branch = switch_branches_node_get_branch(branches, idx);
      if (!branch) {
        continue;
      }
      node_t *patterns = switch_branch_node_get_patterns(branch);
      size_t pcount =
          patterns ? switch_patterns_node_get_pattern_count(patterns) : 0;
      for (size_t pidx = 0; pidx < pcount; pidx++) {
        check_expr_checked(sema,
                           switch_patterns_node_get_pattern(patterns, pidx));
      }
      check_stmt(sema, switch_branch_node_get_body(branch));
    }
    return;
  }
  case CLUX_NODE_STMT_DEFER:
    /* P10：捕获点即消费点（先按外层条目检查）；体内赋值/登记不外泄
     （快照恢复 + 水位截断）。 */
    clux_context_push_scope(ctx);
    check_dfa_capture_consumes(sema, stmt_defer_node_get_captures(stmt));
    size_t defer_snap_size = 0;
    int *defer_snap =
        sema->dfa_frames ? check_dfa_snapshot(sema, &defer_snap_size) : NULL;
    check_dfa_mark_push(sema);
    check_captures(sema, stmt_defer_node_get_captures(stmt));
    check_stmt(sema, stmt_defer_node_get_body(stmt));
    check_dfa_mark_pop(sema);
    check_dfa_restore(sema, defer_snap, defer_snap_size);
    clux_context_pop_scope(ctx);
    return;
  case CLUX_NODE_STMT_RETURN: {
    /* P9：return 值与签名返回类型走 safe_cast 兼容判定（与帧边界的
       运行期 cast 同一通道）。return_type 上下文 NULL（不在函数体/
       void/未定局）或值不可演算时放行。 */
    node_t *value_node = stmt_return_node_get_value(stmt);
    /* 批F-3（#402）：return 槽到位目标位（N5 ret plan construct_hit
       退化面）——构造值检查前置 slot_target，捕获即清。 */
    if (value_node && node_get_kind(value_node) == CLUX_NODE_EXPR_CONSTRUCT &&
        sema->return_type) {
      sema->construct_slot_target = sema->return_type;
    }
    clux_value_t *value = check_expr_checked(sema, value_node);
    sema->construct_slot_target = NULL;
    if (value && sema->return_type) {
      /* 异型源命中单参 __init__ 隐式构造（N5 ret plan 退化面内）免报。 */
      clux_value_t *gap =
          check_implicit_init_hit(
              sema->return_type, clux_value_get_type(value), value_node)
              ? NULL
              : check_safe_cast_gap(sema, value, sema->return_type);
      if (gap) {
        check_error_diag(sema, value_node ? value_node : stmt, gap);
      }
    }
    return;
  }
  case CLUX_NODE_STMT_ASSERT: {
    node_t *cond_node = stmt_assert_node_get_condition(stmt);
    check_cond_bool(
        sema, check_expr_checked(sema, cond_node), cond_node, "assert");
    return;
  }
  case CLUX_NODE_STMT_STATIC_ASSERT: {
    node_t *cond_node = stmt_static_assert_node_get_condition(stmt);
    check_cond_bool(
        sema, check_expr_checked(sema, cond_node), cond_node, "static assert");
    return;
  }
  case CLUX_NODE_STMT_EXPR: {
    /* 丢弃检查：表达式语句必须无值可用——void 调用/不可演算降级放行；
       非 void 演算结果丢弃即报（显式丢弃写 '_ = expr;'）。赋值（含
       复合）语句的顶层操作是写入，不属于丢弃求值结果，放行。真
       error 已由 check_expr_checked 转 diag，值为 NULL 不再报。 */
    node_t *expr_stmt_value = stmt_expr_node_get_expr(stmt);
    while (expr_stmt_value &&
           node_get_kind(expr_stmt_value) == CLUX_NODE_EXPR_GROUP) {
      expr_stmt_value = group_node_get_expr(expr_stmt_value);
    }
    if (expr_stmt_value &&
        node_get_kind(expr_stmt_value) == CLUX_NODE_EXPR_ASSIGN) {
      check_expr_checked(sema, expr_stmt_value);
      return;
    }
    clux_value_t *value = check_expr_checked(sema, expr_stmt_value);
    if (value && !check_is_opaque_value(value) &&
        clux_type_get_kind(clux_value_get_type(value)) != CLUX_TYPE_VOID) {
      const char *tname = clux_type_get_name(clux_value_get_type(value));
      clux_context_diag(sema->ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(expr_stmt_value),
                        "expression result of type '%s' is discarded; "
                        "use '_ = ...' to discard explicitly",
                        tname ? tname : "<unknown>");
    }
    return;
  }
  case CLUX_NODE_STMT_FUNC: {
    /* L 批（US202611280001）：块级预扫描废除——嵌套函数在定义点按
       源码序登记（前向引用由显式无体声明表达）。无体 = 前向声明：
       只静默登记签名（声明后定义前调用按签名交验），不进体检查。
       泛型走模板登记（定义体随实例化通道）。§8.12 P15：装饰器对
       登记的 shadow 签名就地 retype（链式包装）；error 类型占位
       （签名构建失败）不 retype，防二次误报。 */
    node_t *decl = stmt_func_node_get_func_decl(stmt);
    node_t *name = decl ? func_decl_node_get_name(decl) : NULL;
    if (decl && func_decl_node_get_generics(decl)) {
      check_define_template(sema, name, decl, 1);
    } else if (decl) {
      clux_type_t *signature = check_func_signature(sema, decl, 0);
      check_define_value_name(sema, name, signature, 0);
      if (stmt_func_node_get_decorator_count(stmt) > 0) {
        allocator_t *allocator = clux_context_get_allocator(ctx);
        char *entry_name = check_name_of(allocator, name);
        clux_value_t *entry =
            entry_name ? clux_scope_get(clux_context_get_scope(ctx), entry_name)
                       : NULL;
        if (entry && clux_value_is_shadow(entry) &&
            clux_type_get_kind(clux_value_get_type(entry)) != CLUX_TYPE_ERROR) {
          clux_type_t *subject = clux_value_get_type(entry);
          for (size_t didx = 0; didx < stmt_func_node_get_decorator_count(stmt);
               didx++) {
            clux_type_t *wrapped = check_decorator(
                sema, stmt_func_node_get_decorator(stmt, didx), subject);
            if (wrapped) {
              subject = wrapped;
              clux_value_retype(entry, subject);
            }
          }
        }
        allocator_free(allocator, (void **)&entry_name);
      }
      if (func_decl_node_get_body(decl)) {
        check_func_decl(sema, decl);
      }
    } else {
      check_define_value_name(sema, name, NULL, 0);
    }
    return;
  }
  case CLUX_NODE_STMT_TYPE: {
    /* L 批：类型别名在定义点登记（源码序）。非泛型急切求值（体内
       `var x: Foo` 引用局部别名须先行入库）；泛型走模板；类型位置
       装饰器 eval-only（§8.13 P16，与模块级同构）。 */
    node_t *name = stmt_type_node_get_name(stmt);
    if (stmt_type_node_get_generics(stmt)) {
      check_define_template(sema, name, stmt, 0);
    } else {
      clux_type_t *type =
          check_type_eval(sema, stmt_type_node_get_value(stmt), 0);
      for (size_t didx = 0; didx < stmt_type_node_get_decorator_count(stmt);
           didx++) {
        check_decorator(sema, stmt_type_node_get_decorator(stmt, didx), NULL);
      }
      check_define_type_name(sema, name, type, 0);
    }
    return;
  }
  case CLUX_NODE_STMT_STRUCT:
  case CLUX_NODE_STMT_ENUM:
  case CLUX_NODE_STMT_UNION:
  case CLUX_NODE_STMT_BITFIELD:
  case CLUX_NODE_STMT_INTERFACE: {
    /* L 批（US202611280001）：块级预扫描废除——局部类型族语句在定义
       点登记（源码序；泛型走模板，§8.14 P17 同模块级）。§8.12 P15：
       顶层装饰器 eval-only（exec 同构丢弃类型改写，仅求值表达式）。 */
    switch (node_get_kind(stmt)) {
    case CLUX_NODE_STMT_STRUCT: {
      node_t *decl = stmt_struct_node_get_struct_decl(stmt);
      node_t *name = decl ? struct_decl_node_get_name(decl) : NULL;
      if (decl && struct_decl_node_get_generics(decl)) {
        check_define_template(sema, name, stmt, 0);
      } else {
        check_define_type_name(sema, name, check_build_struct(sema, stmt), 0);
      }
      for (size_t didx = 0; didx < stmt_struct_node_get_decorator_count(stmt);
           didx++) {
        check_decorator(sema, stmt_struct_node_get_decorator(stmt, didx), NULL);
      }
      break;
    }
    case CLUX_NODE_STMT_ENUM: {
      node_t *decl = stmt_enum_node_get_enum_decl(stmt);
      node_t *name = decl ? enum_decl_node_get_name(decl) : NULL;
      check_define_type_name(sema, name, check_build_enum(sema, stmt), 0);
      for (size_t didx = 0; didx < stmt_enum_node_get_decorator_count(stmt);
           didx++) {
        check_decorator(sema, stmt_enum_node_get_decorator(stmt, didx), NULL);
      }
      break;
    }
    case CLUX_NODE_STMT_UNION: {
      node_t *decl = stmt_union_node_get_union_decl(stmt);
      node_t *name = decl ? union_node_get_name(decl) : NULL;
      if (decl && union_node_get_generics(decl)) {
        check_define_template(sema, name, stmt, 0);
      } else {
        check_define_type_name(sema, name, check_build_union(sema, stmt), 0);
      }
      for (size_t didx = 0; didx < stmt_union_node_get_decorator_count(stmt);
           didx++) {
        check_decorator(sema, stmt_union_node_get_decorator(stmt, didx), NULL);
      }
      break;
    }
    case CLUX_NODE_STMT_BITFIELD: {
      node_t *decl = stmt_bitfield_node_get_bitfield_decl(stmt);
      node_t *name = decl ? bitfield_decl_node_get_name(decl) : NULL;
      check_define_type_name(sema, name, check_build_bitfield(sema, stmt), 0);
      for (size_t didx = 0; didx < stmt_bitfield_node_get_decorator_count(stmt);
           didx++) {
        check_decorator(
            sema, stmt_bitfield_node_get_decorator(stmt, didx), NULL);
      }
      break;
    }
    default: { /* STMT_INTERFACE */
      node_t *decl = stmt_interface_node_get_interface_decl(stmt);
      node_t *name = decl ? interface_decl_node_get_name(decl) : NULL;
      if (decl && interface_decl_node_get_generics(decl)) {
        check_define_template(sema, name, stmt, 0);
      } else {
        check_define_type_name(
            sema, name, check_build_interface(sema, stmt), 0);
      }
      for (size_t didx = 0;
           didx < stmt_interface_node_get_decorator_count(stmt);
           didx++) {
        check_decorator(
            sema, stmt_interface_node_get_decorator(stmt, didx), NULL);
      }
      break;
    }
    }
    return;
  }
  default:
    return; /* import/extern/test/comptime 块等跳过 */
  }
}

/* ---- 表达式检查（P8：shadow 演算） ---- */

/* 泛型使用点判定：EXPR_SUBSCRIPT 的 base 是泛型定义名。args 是类型
   实参，整树不按值引用检查。 */
static int check_is_generic_use(clux_sema_t *sema, node_t *node) {
  node_t *base = subscript_node_get_base(node);
  if (!check_is_name_form(base)) {
    return 0;
  }
  allocator_t *allocator = clux_context_get_allocator(sema->ctx);
  char *name = check_name_of(allocator, base);
  if (!name) {
    return 0;
  }
  int hit = 0;
  for (size_t idx = 0; idx < vec_get_size(sema->generic_defs); idx++) {
    sema_generic_def_t *def =
        (sema_generic_def_t *)vec_get(sema->generic_defs, idx);
    if (def->name && strcmp(def->name, name) == 0) {
      hit = 1;
      break;
    }
  }
  allocator_free(allocator, (void **)&name);
  return hit;
}

/* 名字引用 → 值（借用）：未声明的名字报 diag（P7 通道不变）后降级。 */
static clux_value_t *check_lookup_value(clux_sema_t *sema, node_t *node) {
  if (!check_is_name_form(node)) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  char *name = check_name_of(allocator, node);
  clux_value_t *found =
      name ? clux_scope_get(clux_context_get_scope(ctx), name) : NULL;
  /* '_' 丢弃绑定不可读取（纯 '=' 赋值目标在 EXPR_ASSIGN 通道拦截，
     不经此处）。 */
  if (name && strcmp(name, "_") == 0) {
    clux_context_diag(ctx,
                      CLUX_DIAG_ERROR,
                      node_get_location(node),
                      "cannot read discard binding '_'");
    allocator_free(allocator, (void **)&name);
    return NULL;
  }
  /* comptime 常量的真值在 const_defs 表（walk 期 CTFE 求值）——scope
     里 P7 预扫描登记的是 error 占位 shadow。占位命中常量表时按 kind
     物化对应类型的 shadow 参与演算，引用点类型可演算（普通 var 占位
     不在表，不受影响）。 */
  if (name && found && clux_value_is_shadow(found) &&
      clux_type_get_kind(clux_value_get_type(found)) == CLUX_TYPE_ERROR) {
    for (size_t idx = 0; idx < vec_get_size(sema->const_defs); idx++) {
      sema_const_def_t *def =
          (sema_const_def_t *)vec_get(sema->const_defs, idx);
      if (def->name && strcmp(def->name, name) == 0) {
        clux_type_t *type =
            def->value.kind == SEMA_CONST_BOOL
                ? clux_context_builtin_type(ctx, CLUX_TYPE_BOOL)
                : (def->value.type_name
                       ? check_type_find(sema, def->value.type_name)
                       : NULL);
        found = type ? clux_context_create_shadow_value(ctx, type) : NULL;
        break;
      }
    }
  }
  /* P10：DFA 消费点——名字引用命中未赋条目即报（§8.6）。 */
  check_dfa_consume(sema, node, name);
  if (name && !found) {
    clux_context_diag(ctx,
                      CLUX_DIAG_ERROR,
                      node_get_location(node),
                      "undefined name '%s'",
                      name);
  }
  allocator_free(allocator, (void **)&name);
  return found;
}

/* 运算符魔法回退（定义见魔法区）：引擎槽位失败时按 §3.15.2 静态
   同构派发 struct 钩子。 */
static clux_value_t *check_magic_binary_once(clux_sema_t *sema,
                                             clux_value_t *left,
                                             clux_value_t *right,
                                             clux_binary_op_t op,
                                             node_t *node);
static clux_value_t *check_magic_prefix_once(clux_sema_t *sema,
                                             clux_value_t *operand,
                                             clux_prefix_op_t op,
                                             node_t *node);

/* 前缀一元：操作数 error 自传播；类型族/不可知操作数降级；其余交给
   引擎 prefix 槽位（shadow 演算，不支持报 error 值）；引擎失败且
   操作数为带钩子的 struct 时魔法回退（§3.15.2，链断保留原错误）。 */
static clux_value_t *
check_prefix_value(clux_sema_t *sema, node_t *operand, clux_prefix_op_t op) {
  clux_value_t *value = check_expr(sema, operand);
  if (check_is_real_error(value) || !value) {
    return value;
  }
  if (check_is_opaque_value(value)) {
    return NULL;
  }
  clux_value_t *result =
      clux_context_prefix(sema->ctx, op, value, node_get_location(operand));
  if (!result || check_is_real_error(result)) {
    clux_value_t *magic = check_magic_prefix_once(sema, value, op, operand);
    if (magic) {
      result = magic;
    }
  }
  return result;
}

/* 槽位二元：类型族操作数（type/模板/占位）不可演算降级；其余交给引擎
   binary 槽位（shadow 演算，槽位缺失报 "does not support operator"）；
   引擎失败且前导操作数为带钩子的 struct 时魔法回退（§3.15.2，链断
   保留原错误）。 */
static clux_value_t *check_binary_value(clux_sema_t *sema,
                                        clux_value_t *left,
                                        clux_value_t *right,
                                        clux_binary_op_t op,
                                        node_t *node) {
  if (!left || !right) {
    return NULL;
  }
  if (check_is_opaque_value(left) || check_is_opaque_value(right)) {
    return NULL;
  }
  clux_value_t *result =
      clux_context_binary(sema->ctx, op, left, right, node_get_location(node));
  if (!result || check_is_real_error(result)) {
    clux_value_t *magic = check_magic_binary_once(sema, left, right, op, node);
    if (magic) {
      result = magic;
    }
  }
  return result;
}

/* 逻辑 &&/||（无引擎槽位）：两支须 bool——可演算类型非 bool 报
   "does not support operator"（与引擎槽位缺失消息同构）；任一支不可
   知降级。 */
static clux_value_t *check_logic_value(clux_sema_t *sema,
                                       clux_value_t *left,
                                       clux_value_t *right,
                                       const char *op,
                                       node_t *node) {
  if (!left || !right) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  clux_type_t *ltype = clux_value_get_type(left);
  clux_type_t *rtype = clux_value_get_type(right);
  int lknown = !check_is_opaque_value(left);
  int rknown = !check_is_opaque_value(right);
  clux_type_kind_t lk = lknown ? clux_type_get_kind(ltype) : CLUX_TYPE_ERROR;
  clux_type_kind_t rk = rknown ? clux_type_get_kind(rtype) : CLUX_TYPE_ERROR;
  if (lknown && lk != CLUX_TYPE_BOOL) {
    const char *name = clux_type_get_name(ltype);
    clux_context_diag(ctx,
                      CLUX_DIAG_ERROR,
                      node_get_location(node),
                      "type '%s' does not support operator '%s'",
                      name ? name : "<unknown>",
                      op);
    return NULL;
  }
  if (rknown && rk != CLUX_TYPE_BOOL) {
    const char *name = clux_type_get_name(rtype);
    clux_context_diag(ctx,
                      CLUX_DIAG_ERROR,
                      node_get_location(node),
                      "type '%s' does not support operator '%s'",
                      name ? name : "<unknown>",
                      op);
    return NULL;
  }
  if (!lknown || !rknown) {
    return NULL;
  }
  return clux_context_create_shadow_value(
      ctx, clux_context_builtin_type(ctx, CLUX_TYPE_BOOL));
}

/* ---- P8：__deref__/__const_deref__ 魔法方法链影子层（白皮书 §3.15.5，
   与 exec/magic.c 静态同构） ----
   check 不执行用户代码——钩子调用替换为 struct_attr 取方法签名，用
   return type 的 shadow 值推进视图；self 形参 C++ const 原则经
   check_safe_cast_gap 静态判定（类型系统天然编码单向门）。const 矩阵与
   深度护栏与运行期一致：非 const 接收者优先 __deref__、缺省降级
   __const_deref__（加 const 安全）；const 接收者仅认 __const_deref__，
   仅有 __deref__ 报真 error（丢 const 撕毁写保护）；深度默认 8
   （CLUX_MAGIC_DEREF_DEPTH 覆盖，0 禁用整条展开）。 */

#define CHECK_MAGIC_DEREF "__deref__"
#define CHECK_MAGIC_CONST_DEREF "__const_deref__"
#define CHECK_MAGIC_INDEX "__index__"
#define CHECK_MAGIC_CONST_INDEX "__const_index__"
#define CHECK_MAGIC_SLICE "__slice__"
#define CHECK_MAGIC_CONST_SLICE "__const_slice__"
#define CHECK_MAGIC_LEN "__len__"
#define CHECK_MAGIC_ASSIGN "__assign__"

typedef int (*check_magic_accept_fn)(clux_type_t *, const char *);

/* 魔法派发宿主判定（#420 三表删除收口）：魔法方法宿主只有 class——
   struct 是纯数据记录（delta-spec 5.16），无方法/钩子表。 */
static int check_magic_is_host(clux_type_t *type) {
  return clux_type_get_kind(type) == CLUX_TYPE_CLASS;
}

/* 宿主方法名单判定（#420 后 CLASS-only）。 */
static int check_magic_is_method(clux_type_t *type, const char *name) {
  return clux_type_get_kind(type) == CLUX_TYPE_CLASS &&
         clux_class_is_method(type, name);
}

static int check_magic_accept_field(clux_type_t *type, const char *name) {
  if (clux_type_get_kind(type) == CLUX_TYPE_CLASS) {
    return clux_class_find_field(type, name) != NULL;
  }
  return clux_struct_find_field(type, name) != NULL;
}

static int check_magic_accept_method(clux_type_t *type, const char *name) {
  return check_magic_is_method(type, name);
}

static clux_type_t *check_magic_unwrap(clux_value_t *value) {
  clux_type_t *type = clux_value_get_type(value);
  clux_type_t *unwrapped = clux_type_unwrap(type);
  return unwrapped ? unwrapped : type;
}

/* const 矩阵选钩子（与 exec/magic.c 同款，prefer/fallback 名对入参）：
   返回选中钩子名；链断返回 NULL；const 接收者仅有 prefer 时产真 error
   （丢 const 拒绝）。 */
static clux_value_t *check_magic_select_hook(clux_context_t *ctx,
                                             clux_value_t *current,
                                             clux_type_t *unwrapped,
                                             const char *prefer,
                                             const char *fallback,
                                             const location_t *loc,
                                             const char **hook) {
  bool is_const = clux_type_is_const(clux_value_get_type(current));
  bool has_prefer = check_magic_is_method(unwrapped, prefer);
  bool has_fallback = check_magic_is_method(unwrapped, fallback);
  if (is_const) {
    if (has_fallback) {
      *hook = fallback;
      return NULL;
    }
    if (has_prefer) {
      const char *type_name = clux_type_get_name(unwrapped);
      return clux_context_create_error_message(
          ctx,
          loc,
          "cannot drop 'const' to call '%s' on type '%s'",
          prefer,
          type_name ? type_name : "<unknown>");
    }
    return NULL; /* 双钩子皆缺：链断 */
  }
  if (has_prefer) {
    *hook = prefer;
    return NULL;
  }
  if (has_fallback) {
    *hook = fallback; /* 降级：加 const 安全 */
    return NULL;
  }
  return NULL; /* 链断 */
}

/* 钩子调用一步的静态同构：receiver 形态（值接收者 *T 影子，指针原样）
   → self 形参 const 协变判定 → extra 逐个对相应形参走同一交验
   （exec 侧 safe_cast 吸收天然交验，此处显式补齐）→ return type 的
   shadow 值即下一视图。NULL = 链断；真 error = 链上硬错误。 */
static clux_value_t *check_magic_invoke_hook(clux_sema_t *sema,
                                             clux_value_t *current,
                                             const char *hook,
                                             clux_value_t **extra,
                                             size_t extra_count,
                                             const location_t *loc) {
  clux_context_t *ctx = sema->ctx;
  clux_type_t *unwrapped = check_magic_unwrap(current);
  clux_value_t *method = clux_context_class_attr(ctx, unwrapped, hook, loc);
  if (!method || check_is_real_error(method)) {
    return method;
  }
  clux_value_t *first = current;
  if (clux_type_get_kind(clux_value_get_type(current)) != CLUX_TYPE_PTR) {
    first = clux_context_create_shadow_value(
        ctx, clux_context_get_ptr_type(ctx, clux_value_get_type(current)));
  }
  clux_type_t *self_param = clux_func_get_param(clux_value_get_type(method), 0);
  if (self_param) {
    clux_value_t *gap = check_safe_cast_gap(sema, first, self_param);
    if (gap) {
      return gap;
    }
  }
  for (size_t idx = 0; idx < extra_count; idx++) {
    clux_type_t *param =
        clux_func_get_param(clux_value_get_type(method), idx + 1);
    if (!param) {
      const char *type_name = clux_type_get_name(unwrapped);
      return clux_context_create_error_message(
          ctx,
          loc,
          "magic method '%s' on type '%s' takes too few arguments",
          hook,
          type_name ? type_name : "<unknown>");
    }
    clux_value_t *gap = check_safe_cast_gap(sema, extra[idx], param);
    if (gap) {
      return gap;
    }
  }
  clux_type_t *rtype = clux_func_get_return_type(clux_value_get_type(method));
  if (!rtype || !clux_type_is_seal(rtype)) {
    return NULL; /* 钩子签名未定局：链断 */
  }
  return clux_context_create_shadow_value(ctx, rtype);
}

/* ---- 运算符魔法静态同构（白皮书 §3.15.2）：op → 钩子名映射 ---- */

static const char *check_magic_binary_hook(clux_binary_op_t op) {
  switch (op) {
  case CLUX_OP_ADD:
    return "__add__";
  case CLUX_OP_SUB:
    return "__sub__";
  case CLUX_OP_MUL:
    return "__mul__";
  case CLUX_OP_DIV:
    return "__div__";
  case CLUX_OP_MOD:
    return "__mod__";
  case CLUX_OP_AND:
    return "__and__";
  case CLUX_OP_OR:
    return "__or__";
  case CLUX_OP_XOR:
    return "__xor__";
  case CLUX_OP_SHL:
    return "__shl__";
  case CLUX_OP_SHR:
    return "__shr__";
  case CLUX_OP_EQ:
  case CLUX_OP_NE:
    return "__eq__";
  case CLUX_OP_LT:
    return "__lt__";
  case CLUX_OP_LE:
    return "__le__";
  case CLUX_OP_GT:
    return "__gt__";
  case CLUX_OP_GE:
    return "__ge__";
  default:
    return NULL;
  }
}

static int check_magic_is_compare_op(clux_binary_op_t op) {
  return op == CLUX_OP_EQ || op == CLUX_OP_NE || op == CLUX_OP_LT ||
         op == CLUX_OP_LE || op == CLUX_OP_GT || op == CLUX_OP_GE;
}

static const char *check_magic_prefix_hook(clux_prefix_op_t op) {
  switch (op) {
  case CLUX_OP_NEGATIVE:
    return "__neg__";
  case CLUX_OP_NOT:
    return "__bnot__";
  case CLUX_OP_LNOT:
    return "__not__";
  default:
    return NULL; /* 一元 '+' 无对应钩子，不派发 */
  }
}

/* 比较族/逻辑非钩子的 bool 返回强制（与 exec/magic.c 的
   magic_require_bool 同文案）。 */
static clux_value_t *check_magic_require_bool(clux_context_t *ctx,
                                              clux_type_t *rtype,
                                              const char *hook,
                                              clux_type_t *unwrapped,
                                              const location_t *loc) {
  if (clux_type_get_kind(rtype) == CLUX_TYPE_BOOL) {
    return NULL;
  }
  const char *type_name = clux_type_get_name(unwrapped);
  return clux_context_create_error_message(
      ctx,
      loc,
      "magic method '%s' on type '%s' must return 'bool'",
      hook,
      type_name ? type_name : "<unknown>");
}

/* 二元运算符回退静态同构（§3.15.2）：前导操作数为 struct 且带单钩子时
   派发——rhs 按指针传（值形态造 *R 影子，与 exec clux_context_ref
   同构），*R → *const R 经 check_safe_cast_gap 判定；rtype shadow 即
   结果类型。比较族（含 ==/!=，NE 影子类型即 bool 无需取反）强制
   bool 返回。NULL = 链断（调用方保留原运算错误），真 error 优先
   传播。 */
static clux_value_t *check_magic_binary_once(clux_sema_t *sema,
                                             clux_value_t *left,
                                             clux_value_t *right,
                                             clux_binary_op_t op,
                                             node_t *node) {
  if (!left || !right || check_is_real_error(left) ||
      check_is_real_error(right)) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  const location_t *loc = node_get_location(node);
  clux_type_t *unwrapped = check_magic_unwrap(left);
  if (!check_magic_is_host(unwrapped)) {
    return NULL; /* 内建运算语义永远优先，其余形态不归此处 */
  }
  const char *hook = check_magic_binary_hook(op);
  if (!hook || !check_magic_is_method(unwrapped, hook)) {
    return NULL; /* 链断：调用方保留原运算错误 */
  }
  clux_value_t *rhs = right;
  if (clux_type_get_kind(clux_value_get_type(right)) != CLUX_TYPE_PTR) {
    rhs = clux_context_create_shadow_value(
        ctx, clux_context_get_ptr_type(ctx, clux_value_get_type(right)));
  }
  clux_value_t *result =
      check_magic_invoke_hook(sema, left, hook, &rhs, 1, loc);
  if (!result || check_is_real_error(result)) {
    return result;
  }
  if (check_magic_is_compare_op(op)) {
    clux_value_t *denied = check_magic_require_bool(
        ctx, clux_value_get_type(result), hook, unwrapped, loc);
    if (denied) {
      return denied;
    }
  }
  return result;
}

/* 前缀一元回退静态同构：-a → __neg__、~a → __bnot__、!a → __not__
   （强制 bool 返回）；一元 + 不派发。返回契约与二元回退一致。 */
static clux_value_t *check_magic_prefix_once(clux_sema_t *sema,
                                             clux_value_t *operand,
                                             clux_prefix_op_t op,
                                             node_t *node) {
  if (!operand || check_is_real_error(operand)) {
    return NULL;
  }
  const char *hook = check_magic_prefix_hook(op);
  if (!hook) {
    return NULL; /* 一元 '+' 无钩子 */
  }
  clux_context_t *ctx = sema->ctx;
  const location_t *loc = node_get_location(node);
  clux_type_t *unwrapped = check_magic_unwrap(operand);
  if (!check_magic_is_host(unwrapped)) {
    return NULL;
  }
  if (!check_magic_is_method(unwrapped, hook)) {
    return NULL; /* 链断：调用方保留原运算错误 */
  }
  clux_value_t *result =
      check_magic_invoke_hook(sema, operand, hook, NULL, 0, loc);
  if (!result || check_is_real_error(result)) {
    return result;
  }
  if (op == CLUX_OP_LNOT) {
    clux_value_t *denied = check_magic_require_bool(
        ctx, clux_value_get_type(result), hook, unwrapped, loc);
    if (denied) {
      return denied;
    }
  }
  return result;
}

/* 纯 '=' 赋值回退静态同构（白皮书 §3.15.2）：target 为带 __assign__ 的
   struct 且非 const 时影子验签——self *T gap + rhs *R gap（值形态造
   指针影子，*R → *const R 由交验吸收），返回类型必须 VOID。
   void 永不 seal（engine 唯一例外），故不能复用 check_magic_invoke_hook
   的 seal 门禁，独立验签。返回 NULL 表示链断（调用方走原 safe_cast
   判定通道），真 error 为硬错误，其余非 NULL 即成功哨兵 value（赋值
   表达式产右值 shadow，值语义与原通道一致）。初始化位置不经过此处。 */
static clux_value_t *check_magic_assign_once(clux_sema_t *sema,
                                             clux_value_t *target,
                                             clux_value_t *value,
                                             node_t *node) {
  if (!target || !value || check_is_real_error(target) ||
      check_is_real_error(value) || check_is_opaque_value(target) ||
      check_is_opaque_value(value)) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  const location_t *loc = node_get_location(node);
  if (clux_type_is_const(clux_value_get_type(target))) {
    return NULL; /* const 目标走原通道报错不在钩子层撕毁写保护 */
  }
  clux_type_t *unwrapped = check_magic_unwrap(target);
  if (!check_magic_is_host(unwrapped)) {
    return NULL; /* 只有 struct/class 归魔法派发 */
  }
  if (!check_magic_is_method(unwrapped, CHECK_MAGIC_ASSIGN)) {
    return NULL; /* 链断：调用方走原 safe_cast 判定 */
  }
  clux_value_t *method =
      clux_context_class_attr(ctx, unwrapped, CHECK_MAGIC_ASSIGN, loc);
  if (!method || check_is_real_error(method)) {
    return method;
  }
  /* self：值形态造 *T 影子（指针原样），对 param0 走同一交验。 */
  clux_value_t *first = target;
  if (clux_type_get_kind(clux_value_get_type(target)) != CLUX_TYPE_PTR) {
    first = clux_context_create_shadow_value(
        ctx, clux_context_get_ptr_type(ctx, clux_value_get_type(target)));
  }
  clux_type_t *self_param = clux_func_get_param(clux_value_get_type(method), 0);
  if (self_param) {
    clux_value_t *gap = check_safe_cast_gap(sema, first, self_param);
    if (gap) {
      return gap;
    }
  }
  /* rhs：值形态造 *R 影子（指针原样），对 param1 交验。 */
  clux_value_t *rhs = value;
  if (clux_type_get_kind(clux_value_get_type(value)) != CLUX_TYPE_PTR) {
    rhs = clux_context_create_shadow_value(
        ctx, clux_context_get_ptr_type(ctx, clux_value_get_type(value)));
  }
  clux_type_t *rhs_param = clux_func_get_param(clux_value_get_type(method), 1);
  if (!rhs_param) {
    const char *type_name = clux_type_get_name(unwrapped);
    return clux_context_create_error_message(
        ctx,
        loc,
        "magic method '__assign__' on type '%s' takes too few arguments",
        type_name ? type_name : "<unknown>");
  }
  clux_value_t *rhs_gap = check_safe_cast_gap(sema, rhs, rhs_param);
  if (rhs_gap) {
    return rhs_gap;
  }
  clux_type_t *rtype = clux_func_get_return_type(clux_value_get_type(method));
  if (!rtype) {
    return NULL; /* 签名未定局：链断 */
  }
  if (clux_type_get_kind(rtype) != CLUX_TYPE_VOID) {
    const char *type_name = clux_type_get_name(unwrapped);
    return clux_context_create_error_message(
        ctx,
        loc,
        "magic method '__assign__' on type '%s' must return 'void'",
        type_name ? type_name : "<unknown>");
  }
  return value; /* 成功：表达式值语义与原通道一致 */
}

/* 链驱动（成员查找型静态同构）：指针经引擎 deref 影子一步（不消耗钩子
   深度）；struct 视图 accept 命中即返回该视图；未命中按矩阵选钩子。
   NULL = 链断（调用方保留原错误/降级）；真 error = 链上硬错误。 */
static clux_value_t *check_magic_walk(clux_sema_t *sema,
                                      clux_value_t *receiver,
                                      check_magic_accept_fn accept,
                                      const char *name,
                                      const location_t *loc) {
  clux_context_t *ctx = sema->ctx;
  size_t limit = clux_context_get_magic_deref_depth(ctx);
  if (limit == 0) {
    return NULL; /* 禁用整条展开：链断 */
  }
  size_t depth = 0;
  clux_value_t *current = receiver;
  for (;;) {
    clux_type_t *unwrapped = check_magic_unwrap(current);
    clux_type_kind_t kind = clux_type_get_kind(unwrapped);
    if (kind == CLUX_TYPE_PTR) {
      current = clux_context_deref(ctx, current, loc);
      if (!current || check_is_real_error(current)) {
        return current;
      }
      continue;
    }
    if (kind != CLUX_TYPE_STRUCT && kind != CLUX_TYPE_CLASS) {
      return NULL; /* 不可解析形态：链断 */
    }
    if (accept(unwrapped, name)) {
      return current;
    }
    if (depth >= limit) {
      return clux_context_create_error_message(
          ctx,
          loc,
          "deref chain of '%s' exceeds depth limit %zu",
          CHECK_MAGIC_DEREF,
          limit);
    }
    depth++;
    const char *hook = NULL;
    clux_value_t *denied = check_magic_select_hook(ctx,
                                                   current,
                                                   unwrapped,
                                                   CHECK_MAGIC_DEREF,
                                                   CHECK_MAGIC_CONST_DEREF,
                                                   loc,
                                                   &hook);
    if (denied) {
      return denied;
    }
    if (!hook) {
      return NULL; /* 链断 */
    }
    current = check_magic_invoke_hook(sema, current, hook, NULL, 0, loc);
    if (!current || check_is_real_error(current)) {
      return current;
    }
  }
}

/* ".*" 一步钩子（静态同构）：指针走引擎 deref 影子原通道，struct 走
   一步钩子；钩子返回指针时补 deref 影子产 base 视图。 */
static clux_value_t *check_magic_deref_once(clux_sema_t *sema,
                                            clux_value_t *operand,
                                            const location_t *loc) {
  if (!operand || check_is_real_error(operand)) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  clux_type_t *unwrapped = check_magic_unwrap(operand);
  if (!check_magic_is_host(unwrapped)) {
    return NULL; /* 指针走引擎 deref 原通道，其余形态不归此处 */
  }
  if (clux_context_get_magic_deref_depth(ctx) == 0) {
    return NULL; /* 禁用整条展开 */
  }
  const char *hook = NULL;
  clux_value_t *denied = check_magic_select_hook(ctx,
                                                 operand,
                                                 unwrapped,
                                                 CHECK_MAGIC_DEREF,
                                                 CHECK_MAGIC_CONST_DEREF,
                                                 loc,
                                                 &hook);
  if (denied) {
    return denied;
  }
  if (!hook) {
    return NULL;
  }
  clux_value_t *next =
      check_magic_invoke_hook(sema, operand, hook, NULL, 0, loc);
  if (!next || check_is_real_error(next)) {
    return next;
  }
  if (clux_type_kind_unwrap(clux_value_get_type(next)) == CLUX_TYPE_PTR) {
    return clux_context_deref(ctx, next, loc);
  }
  return next;
}

/* "a[i]" 一次性派发（静态同构 exec_magic_index_view）：base 非 struct
   链断（内建下标形态不归此处）；按 const 矩阵选 __index__ /
   __const_index__；index 实参对第二形参静态交验；钩子返回指针 R 时补
   deref 影子产元素视图，R 为带 __deref__ 的 struct 走一步钩子复用。
   NULL = 链断（调用方保留原下标错误）；真 error = 硬错误优先传播。 */
static clux_value_t *check_magic_index_once(clux_sema_t *sema,
                                            clux_value_t *receiver,
                                            clux_value_t *index,
                                            const location_t *loc) {
  if (!receiver || check_is_real_error(receiver) || !index ||
      check_is_real_error(index)) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  clux_type_t *unwrapped = check_magic_unwrap(receiver);
  if (!check_magic_is_host(unwrapped)) {
    return NULL; /* 内建下标形态不归此处 */
  }
  if (clux_context_get_magic_deref_depth(ctx) == 0) {
    return NULL; /* 禁用整条展开 */
  }
  const char *hook = NULL;
  clux_value_t *denied = check_magic_select_hook(ctx,
                                                 receiver,
                                                 unwrapped,
                                                 CHECK_MAGIC_INDEX,
                                                 CHECK_MAGIC_CONST_INDEX,
                                                 loc,
                                                 &hook);
  if (denied) {
    return denied;
  }
  if (!hook) {
    return NULL; /* 链断 */
  }
  clux_value_t *index_extra[1] = {index};
  clux_value_t *next =
      check_magic_invoke_hook(sema, receiver, hook, index_extra, 1, loc);
  if (!next || check_is_real_error(next)) {
    return next;
  }
  clux_type_t *next_unwrapped = check_magic_unwrap(next);
  if (clux_type_get_kind(next_unwrapped) == CLUX_TYPE_PTR) {
    return clux_context_deref(ctx, next, loc);
  }
  if (check_magic_is_host(next_unwrapped)) {
    return check_magic_deref_once(sema, next, loc);
  }
  return NULL; /* R 不可解引用形态：链断 */
}

/* "a[lo:hi]" 一次性派发（静态同构 exec_magic_slice_view）：base 非
   struct 链断（内建切片形态不归此处）；按 const 矩阵选 __slice__ /
   __const_slice__；缺省边界影子补全——lo 缺省补 usize shadow，hi 缺省
   走 __len__ 影子求值（单钩子，缺失按白皮书报错）；lo/hi 逐个对第二/
   三形参静态交验。返回值为钩子 return type 的 shadow（通常 []T），
   不额外解引用。NULL = 链断（调用方保留原切片错误）；真 error =
   硬错误优先传播。 */
static clux_value_t *check_magic_slice_once(clux_sema_t *sema,
                                            clux_value_t *receiver,
                                            clux_value_t *lo,
                                            clux_value_t *hi,
                                            const location_t *loc) {
  if (!receiver || check_is_real_error(receiver)) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  clux_type_t *unwrapped = check_magic_unwrap(receiver);
  if (!check_magic_is_host(unwrapped)) {
    return NULL; /* 内建切片形态不归此处 */
  }
  if (clux_context_get_magic_deref_depth(ctx) == 0) {
    return NULL; /* 禁用整条展开 */
  }
  const char *hook = NULL;
  clux_value_t *denied = check_magic_select_hook(ctx,
                                                 receiver,
                                                 unwrapped,
                                                 CHECK_MAGIC_SLICE,
                                                 CHECK_MAGIC_CONST_SLICE,
                                                 loc,
                                                 &hook);
  if (denied) {
    return denied;
  }
  if (!hook) {
    return NULL; /* 链断 */
  }
  clux_value_t *low = lo;
  if (!low) {
    /* 省略下界 ⇒ 0usize：影子补 usize shadow（不执行用户代码）。 */
    low = clux_context_create_shadow_value(
        ctx, clux_context_builtin_type(ctx, CLUX_TYPE_USIZE));
  }
  clux_value_t *high = hi;
  if (!high) {
    /* 省略上界 ⇒ #len(a)：__len__ 缺失按白皮书报错；影子求值走钩子
       签名（struct_attr 取 return type shadow），self 加 const 安全
       吸收与 exec 一致。 */
    if (!check_magic_is_method(unwrapped, CHECK_MAGIC_LEN)) {
      const char *type_name = clux_type_get_name(unwrapped);
      return clux_context_create_error_message(
          ctx,
          loc,
          "omitted upper bound requires '__len__' on type '%s'",
          type_name ? type_name : "<unknown>");
    }
    high =
        check_magic_invoke_hook(sema, receiver, CHECK_MAGIC_LEN, NULL, 0, loc);
    if (!high || check_is_real_error(high)) {
      return high;
    }
  }
  clux_value_t *extra[2] = {low, high};
  return check_magic_invoke_hook(sema, receiver, hook, extra, 2, loc);
}

/* "." 成员访问：LEFT 值经引擎 field 槽位（shadow 产出成员类型 shadow）；
   RIGHT 恒为成员名叶子。未定型 LEFT 降级。miss 时按 §3.15.5 走
   __deref__ 魔法方法链影子回退（直接成员优先，链断保留原结果）。 */
static clux_value_t *
check_field_value(clux_sema_t *sema, clux_value_t *left, node_t *right) {
  if (!left || !check_is_name_form(right)) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  char *member = check_name_of(allocator, right);
  if (!member) {
    return NULL;
  }
  /* #412 可见性门：class 私有字段类外访问报 private（含影子读），错
     误值直返堵 __deref__ 魔法链二次诊断。 */
  clux_type_t *left_type = clux_type_unwrap(clux_value_get_type(left));
  clux_value_t *gate = check_class_visibility_gate(
      sema,
      left_type ? left_type : clux_value_get_type(left),
      member,
      node_get_location(right));
  if (gate) {
    allocator_free(allocator, (void **)&member);
    return gate;
  }
  clux_value_t *result =
      clux_context_field(ctx, left, member, node_get_location(right));
  if ((!result || check_is_real_error(result)) && !check_is_real_error(left)) {
    clux_value_t *target = check_magic_walk(
        sema, left, check_magic_accept_field, member, node_get_location(right));
    if (target && !check_is_real_error(target)) {
      result =
          clux_context_field(ctx, target, member, node_get_location(right));
    } else if (target) {
      result = target; /* 链上硬错误优先传播 */
    }
  }
  allocator_free(allocator, (void **)&member);
  return result;
}

/* "::" 命名空间访问：LEFT 须 type value（raw 解引用取被描述类型），
   经 clux_context_get_member 读 attribute/variant/subtype。 */
static clux_value_t *
check_member_value(clux_sema_t *sema, clux_value_t *left, node_t *right) {
  if (!left ||
      clux_type_get_kind(clux_value_get_type(left)) != CLUX_TYPE_TYPE) {
    return NULL;
  }
  if (!check_is_name_form(right)) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  char *member = check_name_of(allocator, right);
  if (!member) {
    return NULL;
  }
  clux_type_t *described = *(clux_type_t **)clux_value_get_raw(left, 0);
  /* #412 可见性门：跨模块/本模块 "::" 访问同一通道判定——pub 元数据装
     在 engine 类型上，导入方拿到的是同一类型对象。 */
  clux_value_t *gate = check_class_visibility_gate(
      sema, described, member, node_get_location(right));
  if (gate) {
    allocator_free(allocator, (void **)&member);
    return gate;
  }
  clux_value_t *result =
      described ? clux_context_get_member(
                      ctx, described, member, node_get_location(right))
                : NULL;
  allocator_free(allocator, (void **)&member);
  return result;
}

/* as 转换：目标类型按类型位置求值后经引擎 cast 槽位。 */
static clux_value_t *check_cast_value(clux_sema_t *sema,
                                      clux_value_t *value,
                                      node_t *type_node,
                                      node_t *node) {
  clux_type_t *target = check_type_eval(sema, type_node, 1);
  if (!target || !value) {
    return NULL;
  }
  return clux_context_cast(sema->ctx, value, target, node_get_location(node));
}

/* out 兼容四向表（5.17.1 规则6，delta-design §2.2）：判等严格
   （OUT(T) ≠ T）之外的 PTR 转换槽单向偏序。只发生在实参交验位
   （check_call_value），不进类型层 extends——递归点单向门：OUT 剥离
   仅在顶层 PTR 槽内一次，不经容器递归传播（防 const 协变同款
   复合递归泄漏，风险表 §6 第一行）。
   降级门 *out T（已履行）→ *T / 重写门 *T → *out T（同 C# out 收
   已初始化）/ 单向吸收 out *T → *out T（整体赋值必消全字段）；
   out *T 值形参（OUT 包装）天然全拒。 */
static int check_out_arg_gate(clux_type_t *ptype, clux_type_t *atype) {
  if (!ptype || clux_type_get_kind(ptype) != CLUX_TYPE_PTR) {
    return 0; /* 非 *形参无转换槽；out *T 值形参（OUT 包装）全拒 */
  }
  clux_type_t *pbase = clux_type_get_ptr_base(ptype);
  if (!pbase || !atype) {
    return 0;
  }
  int p_out = clux_type_is_out(pbase);
  if (clux_type_get_kind(atype) == CLUX_TYPE_OUT) {
    /* 单向吸收：out *T 实参 → *out T 形参（OUT 基须为 PTR，其余 OUT
       值形态不进本门） */
    clux_type_t *abase = clux_type_get_out_base(atype);
    return p_out && abase && clux_type_get_kind(abase) == CLUX_TYPE_PTR &&
           clux_type_equal(clux_type_get_out_base(pbase),
                           clux_type_get_ptr_base(abase));
  }
  if (clux_type_get_kind(atype) != CLUX_TYPE_PTR) {
    return 0;
  }
  clux_type_t *abase = clux_type_get_ptr_base(atype);
  if (!abase || p_out == clux_type_is_out(abase)) {
    return 0; /* 同侧（都 plain/都 *out）：判等主通道已裁决，不重复放行 */
  }
  if (p_out) {
    /* 重写门：*T 实参 → *out T 形参 */
    return clux_type_equal(clux_type_get_out_base(pbase), abase);
  }
  /* 降级门：*out T 实参 → *T 形参（"已履行"的状态约束由 phase_c DFA
     承载——TDZ 名字的地址进 plain 通道走 tdz-to-plain-ptr，本层只认类型） */
  return clux_type_equal(pbase, clux_type_get_out_base(abase));
}

/* 批C-3 签名清除（5.17.1 规则9，用例2）：*out T 形参 + TDZ 目标实参
   （双轨——x.& 取址 / #out(x) 委托）→ 实参演算前置位本层 DFA 条目。
   时序即解法（与 phase_c 帧表清除双层同款）：x.& 的操作数叶消费检查
   （check_dfa_consume）发生在 check_expr 实参演算中，置位先行则
   天然无报错，无需豁免机制。只看签名零函数体回溯；模块级 var 无
   DFA 条目天然不适用；裸名形态不置位（普通值裸传 *out 是类型层
   错误，转传履行的帧表侧由 phase_c guard 承载）。 */
static void
check_out_signature_clear(clux_sema_t *sema, clux_type_t *param, node_t *arg) {
  if (!param || clux_type_get_kind(param) != CLUX_TYPE_PTR) {
    return;
  }
  clux_type_t *base = clux_type_get_ptr_base(param);
  if (!base || !clux_type_is_out(base)) {
    return;
  }
  node_t *target = NULL;
  if (node_get_kind(arg) == CLUX_NODE_EXPR_BINARY &&
      !binary_node_get_right(arg)) {
    allocator_t *allocator = clux_context_get_allocator(sema->ctx);
    char *op = check_name_of(allocator, binary_node_get_symbol(arg));
    int is_addr = op && strcmp(op, ".&") == 0;
    allocator_free(allocator, (void **)&op);
    node_t *left = binary_node_get_left(arg);
    if (is_addr && check_is_name_form(left)) {
      target = left;
    }
  } else if (node_get_kind(arg) == CLUX_NODE_EXPR_BUILTIN &&
             builtin_node_get_arg_count(arg) == 1) {
    allocator_t *allocator = clux_context_get_allocator(sema->ctx);
    char *bname = check_name_of(allocator, builtin_node_get_name(arg));
    int is_out = bname && strcmp(bname, "out") == 0;
    allocator_free(allocator, (void **)&bname);
    node_t *operand = builtin_node_get_arg(arg, 0);
    if (is_out && check_is_name_form(operand)) {
      target = operand;
    }
  }
  if (!target) {
    return;
  }
  allocator_t *allocator = clux_context_get_allocator(sema->ctx);
  char *name = check_name_of(allocator, target);
  if (name) {
    sema_dfa_entry_t *entry = check_dfa_find(sema, name);
    if (entry && !entry->assigned) {
      entry->assigned = 1;
    }
    allocator_free(allocator, (void **)&name);
  }
}

/* 调用点签名交验（§8.8 P8）：engine invoke 对 shadow 实参跳过 type_equal，
   类型比对由这里全量完成——个数与消息均与 func.c invoke 一致。个数错/
   类型错报 diag 后降级；校验通过产出返回类型 shadow（不执行函数体）。 */
static clux_value_t *check_call_value(clux_sema_t *sema,
                                      node_t *node,
                                      clux_value_t *callee,
                                      clux_value_t **argv,
                                      size_t argc) {
  if (!callee ||
      clux_type_get_kind(clux_value_get_type(callee)) != CLUX_TYPE_FUNC) {
    return NULL; /* 模板/类型/占位 callee：推导随实例化通道（P8+） */
  }
  clux_context_t *ctx = sema->ctx;
  clux_type_t *ftype = clux_value_get_type(callee);
  size_t pcount = clux_func_param_count(ftype);
  if (argc != pcount) {
    clux_context_diag(ctx,
                      CLUX_DIAG_ERROR,
                      node_get_location(node),
                      "function expects %zu argument%s, got %zu",
                      pcount,
                      pcount == 1 ? "" : "s",
                      argc);
    return NULL;
  }
  for (size_t idx = 0; idx < argc; idx++) {
    clux_value_t *arg = argv[idx];
    if (!arg || check_is_opaque_value(arg)) {
      continue; /* 不可演算实参不硬报 */
    }
    clux_type_t *ptype = clux_func_get_param(ftype, idx);
    clux_type_t *atype = clux_value_get_type(arg);
    /* 异型实参命中单参 __init__ 隐式构造（N5 args plan 名字 callee 直调
       退化面内）免报；member call/__call__ 派发点不退不放行。 */
    if (!ptype ||
        (!clux_type_equal(atype, ptype) &&
         !check_implicit_init_hit(ptype, atype, call_node_get_arg(node, idx)) &&
         !check_out_arg_gate(ptype, atype))) {
      const char *pname = ptype ? clux_type_get_name(ptype) : NULL;
      const char *aname = clux_type_get_name(atype);
      clux_context_diag(ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(node),
                        "function argument %zu requires type '%s', got '%s'",
                        idx,
                        pname ? pname : "<unknown>",
                        aname ? aname : "<unknown>");
      return NULL;
    }
  }
  clux_type_t *rtype = clux_func_get_return_type(ftype);
  if (!rtype || !clux_type_is_seal(rtype)) {
    return NULL; /* void/未定局返回类型：调用结果不可用 */
  }
  return clux_context_create_shadow_value(ctx, rtype);
}

/* ---- §8.12 P15：装饰器检查通道 ---- */

/* 单装饰器静态检查（与 exec_apply_decorator 协议对齐，§9.1/§9.6）：
   - 表达式缺失：报 "decorator requires an expression"（与 exec 逐字
     一致——parser 容错产出的残缺节点 walk 通道不覆盖）。
   - 求值真 error：转 diag 后返回 NULL（后续装饰器降级 eval-only）。
   - 求值为 func 且 subject 可演算：以 subject 的 shadow 为唯一实参走
     check_call_value 签名交验（个数/实参类型，消息与运行期 invoke
     一致），通过返回包装后类型（供后续装饰器链与名字登记消费）。
   - 其余（编译期标记/模板/不可演算/subject 未知）：假定透传，原样
     返回（§9.1 标记类；类型装饰器不改写类型本体 §9.6；模板装饰器
     随实例化通道逐实例检查）。 */
static clux_type_t *
check_decorator(clux_sema_t *sema, node_t *decorator, clux_type_t *subject) {
  if (!decorator) {
    return subject;
  }
  node_t *expr = decorator_node_get_expr(decorator);
  if (!expr) {
    clux_context_diag(sema->ctx,
                      CLUX_DIAG_ERROR,
                      node_get_location(decorator),
                      "decorator requires an expression");
    return NULL;
  }
  clux_value_t *wrapper = check_expr(sema, expr);
  if (check_is_real_error(wrapper)) {
    check_error_diag(sema, expr, wrapper);
    return NULL;
  }
  if (!wrapper || check_is_opaque_value(wrapper) ||
      clux_type_kind_unwrap(clux_value_get_type(wrapper)) != CLUX_TYPE_FUNC) {
    return subject; /* 标记透传 / 模板实例通道 / 不可演算降级 */
  }
  if (!subject) {
    return subject; /* 被装饰物类型不可演算：签名交验降级 */
  }
  clux_value_t *argv[1] = {
      clux_context_create_shadow_value(sema->ctx, subject)};
  clux_value_t *result = check_call_value(sema, expr, wrapper, argv, 1);
  return result ? clux_value_get_type(result) : NULL;
}

/* 方法调用 a.b(args) 的静态推断（与 exec/call.c 的 exec_member_call 同构，
   白皮书 §3.5.1：实例调用是 T::b(a, args) 的语法糖）。检查通道：
   receiver 经 check_expr 演算；ptr 接收者 deref 作查找通道（argv[0] 仍
   用原接收者）；qualifier unwrap 后查 struct 方法名单——可演算的
   STRUCT 接收者无此方法报 diag（消息与 exec 逐字一致）；非 struct /
   不可演算形态降级 NULL（P9 不硬报未知形态）。receiver 前置为第一
   实参（值接收者产 *T shadow，指针接收者原样），self 形参经 safe_cast
   兼容判定（*T 对 *const T 协变放行），其余实参严格判等（与
   check_call_value 同规则）。 */
static clux_value_t *check_member_call_value(clux_sema_t *sema, node_t *node) {
  node_t *callee_node = call_node_get_callee(node);
  node_t *receiver_node = binary_node_get_left(callee_node);
  node_t *name_node = binary_node_get_right(callee_node);
  const location_t *op_loc =
      node_get_location(binary_node_get_symbol(callee_node));
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  clux_value_t *receiver = check_expr(sema, receiver_node);
  if (check_is_real_error(receiver)) {
    return receiver;
  }
  if (!receiver || check_is_opaque_value(receiver)) {
    return NULL; /* 接收者不可演算：整调用降级 */
  }
  /* 类型结果表锚点：receiver 自身类型（T9 mount 固化消费——按原 receiver
     形态判定值/指针通道，PTR deref/值取址在固化侧自做）。 */
  sema_record_node_type(sema, receiver_node, clux_value_get_type(receiver));
  if (!name_node || node_get_kind(name_node) != CLUX_NODE_LITERAL_IDENTIFIER) {
    return NULL; /* 非 name 形态方法名（P9 不硬报） */
  }
  char *name = location_get(node_get_location(name_node), allocator);
  /* 批F-3（#402）：闭包实例调用（N2 退化形 c.$callee(c.$env, args)）实参
     站到位目标位——receiver 是 FUNC 钩子签名时构造实参按形参下标判位
     （实参 0 为 $env 借用，与形参 0 同为 $env，下标对齐，N5 arg_base=1
     同构）。 */
  clux_type_t *closure_ftype =
      name && strcmp(name, "$callee") == 0 &&
              clux_type_get_kind(clux_value_get_type(receiver)) ==
                  CLUX_TYPE_FUNC
          ? clux_value_get_type(receiver)
          : NULL;
  size_t argc = call_node_get_arg_count(node);
  clux_value_t **argv =
      argc ? allocator_alloc(allocator, argc * sizeof(clux_value_t *)) : NULL;
  for (size_t idx = 0; idx < argc; idx++) {
    node_t *arg_node = call_node_get_arg(node, idx);
    clux_type_t *param =
        closure_ftype && idx < clux_func_param_count(closure_ftype)
            ? clux_func_get_param(closure_ftype, idx)
            : NULL;
    if (param && arg_node &&
        node_get_kind(arg_node) == CLUX_NODE_EXPR_CONSTRUCT) {
      sema->construct_slot_target = param;
    }
    argv[idx] = check_expr(sema, arg_node);
    sema->construct_slot_target = NULL; /* 捕获即清——逐实参独立判位 */
  }
  clux_value_t *arg_error = NULL;
  for (size_t idx = 0; idx < argc; idx++) {
    if (check_is_real_error(argv[idx])) {
      arg_error = argv[idx];
      break;
    }
  }
  if (arg_error) {
    allocator_free(allocator, (void **)&name);
    allocator_free(allocator, (void **)&argv);
    return arg_error; /* 实参错误按序传播（receiver 已先行检查） */
  }
  /* 指针接收者先 deref 产 base 作查找通道（与 exec 同构：argv[0] 仍用
     原接收者，deref 只管名单查找）。 */
  clux_value_t *lookup = receiver;
  if (clux_type_get_kind(clux_value_get_type(receiver)) == CLUX_TYPE_PTR) {
    lookup = clux_context_deref(ctx, receiver, op_loc);
    if (check_is_real_error(lookup)) {
      allocator_free(allocator, (void **)&name);
      allocator_free(allocator, (void **)&argv);
      return lookup;
    }
  }
  clux_type_t *receiver_type = clux_type_unwrap(clux_value_get_type(lookup));
  if (!receiver_type) {
    receiver_type = clux_value_get_type(lookup);
  }
  clux_value_t *result = NULL;
  do {
    if (clux_type_get_kind(receiver_type) != CLUX_TYPE_STRUCT &&
        clux_type_get_kind(receiver_type) != CLUX_TYPE_CLASS) {
      break; /* 非 struct/class 接收者降级（namespace/内建形态 P9 不硬报） */
    }
    /* #412 可见性门：class 私有方法（含合成钩子）类外调用报 private。 */
    clux_value_t *gate =
        check_class_visibility_gate(sema, receiver_type, name, op_loc);
    if (gate) {
      result = gate;
      break;
    }
    /* __deref__/__const_deref__ 魔法方法链影子回退（§3.15.5，与 exec
       同构）：方法名单 miss 时沿链推进视图，命中视图成为新 receiver；
       链断（NULL）保留 miss，链上硬错误优先传播。 */
    if (!check_magic_is_method(receiver_type, name)) {
      clux_value_t *target = check_magic_walk(
          sema, lookup, check_magic_accept_method, name, op_loc);
      if (target && !check_is_real_error(target)) {
        receiver = target; /* argv[0] 影子换链产物（下方 *T 重建） */
        lookup = target;
        receiver_type = clux_type_unwrap(clux_value_get_type(lookup));
        if (!receiver_type) {
          receiver_type = clux_value_get_type(lookup);
        }
      } else if (target) {
        result = target; /* 链上硬错误优先传播 */
        break;
      }
    }
    if (!check_magic_is_method(receiver_type, name)) {
      const char *type_name = clux_type_get_name(receiver_type);
      clux_context_diag(ctx,
                        CLUX_DIAG_ERROR,
                        op_loc,
                        "type '%s' has no method '%s'",
                        type_name ? type_name : "<unknown>",
                        name);
      break;
    }
    clux_value_t *method =
        clux_context_class_attr(ctx, receiver_type, name, op_loc);
    if (check_is_real_error(method)) {
      result = method;
      break;
    }
    /* receiver 前置为一般首参：值接收者产 *T shadow，指针接收者原样。 */
    clux_value_t *first = receiver;
    if (clux_type_get_kind(clux_value_get_type(receiver)) != CLUX_TYPE_PTR) {
      first = clux_context_create_shadow_value(
          ctx, clux_context_get_ptr_type(ctx, clux_value_get_type(receiver)));
    }
    clux_type_t *ftype = clux_value_get_type(method);
    size_t pcount = clux_func_param_count(ftype);
    if (argc + 1 != pcount) {
      clux_context_diag(ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(node),
                        "function expects %zu argument%s, got %zu",
                        pcount,
                        pcount == 1 ? "" : "s",
                        argc + 1);
      break;
    }
    /* self 形参安全转换兼容判定（*T 对 *const T 协变放行），失败消息
       与运行期 safe_cast 一致。 */
    clux_type_t *self_param = clux_func_get_param(ftype, 0);
    if (self_param) {
      clux_value_t *gap = check_safe_cast_gap(sema, first, self_param);
      if (gap) {
        result = gap;
        break;
      }
    }
    /* 其余实参严格判等（与 check_call_value 同规则，锚定形参 idx+1）。 */
    int mism = 0;
    for (size_t idx = 0; idx < argc; idx++) {
      clux_value_t *arg = argv[idx];
      if (!arg || check_is_opaque_value(arg)) {
        continue; /* 不可演算实参不硬报 */
      }
      clux_type_t *ptype = clux_func_get_param(ftype, idx + 1);
      clux_type_t *atype = clux_value_get_type(arg);
      if (!ptype || !clux_type_equal(atype, ptype)) {
        const char *pname = ptype ? clux_type_get_name(ptype) : NULL;
        const char *aname = clux_type_get_name(atype);
        clux_context_diag(ctx,
                          CLUX_DIAG_ERROR,
                          node_get_location(node),
                          "function argument %zu requires type '%s', got '%s'",
                          idx + 1,
                          pname ? pname : "<unknown>",
                          aname ? aname : "<unknown>");
        mism = 1;
        break;
      }
    }
    if (mism) {
      break;
    }
    clux_type_t *rtype = clux_func_get_return_type(ftype);
    if (!rtype || !clux_type_is_seal(rtype)) {
      break; /* void/未定局返回类型：调用结果不可用 */
    }
    result = clux_context_create_shadow_value(ctx, rtype);
  } while (0);
  allocator_free(allocator, (void **)&name);
  allocator_free(allocator, (void **)&argv);
  return result;
}

/* __call__ 调用魔法影子检查（白皮书 §3.15.2，与 exec_magic_call 同构）：
   callee 类型 qualifier unwrap 后为带 __call__ 的 struct 时交验钩子签名
   ——callee 前置为 self（值形态产 *T shadow），个数锚定
   argc+1，self 经 check_safe_cast_gap（const 接收者产 *const T 对 *T
   self 被协变方向拒绝），其余实参严格判等（锚定 idx+1），返回 seal
   rtype shadow。指针形态 callee（*T）不自动解引用派发（魔法方法严格
   适用 struct 本体），与其他非 struct 形态一同返回 NULL 降级
   check_call_value（struct callee 非 FUNC 在彼处沉默，通道互不干扰）。 */
static clux_value_t *check_magic_call_value(clux_sema_t *sema,
                                            node_t *node,
                                            clux_value_t *callee,
                                            clux_value_t **argv,
                                            size_t argc) {
  if (!callee || check_is_opaque_value(callee)) {
    return NULL; /* callee 不可演算：整调用降级 */
  }
  clux_context_t *ctx = sema->ctx;
  clux_type_t *callee_type = clux_type_unwrap(clux_value_get_type(callee));
  if (!callee_type) {
    callee_type = clux_value_get_type(callee);
  }
  if (!callee_type || !check_magic_is_host(callee_type)) {
    return NULL; /* 函数值/闭包等可调用形态不归魔法派发；*T 指针形态
                    不自动解引用（魔法方法严格适用宿主本体） */
  }
  if (!check_magic_is_method(callee_type, "__call__")) {
    return NULL; /* 无钩子：降级原调用通道（非 FUNC callee 维持沉默） */
  }
  clux_value_t *method = clux_context_class_attr(
      ctx, callee_type, "__call__", node_get_location(node));
  if (check_is_real_error(method)) {
    return method;
  }
  /* callee 前置为 self：值形态产 *T shadow，指针原样。 */
  clux_value_t *first = callee;
  if (clux_type_get_kind(clux_value_get_type(callee)) != CLUX_TYPE_PTR) {
    first = clux_context_create_shadow_value(
        ctx, clux_context_get_ptr_type(ctx, clux_value_get_type(callee)));
  }
  clux_type_t *ftype = clux_value_get_type(method);
  size_t pcount = clux_func_param_count(ftype);
  if (argc + 1 != pcount) {
    clux_context_diag(ctx,
                      CLUX_DIAG_ERROR,
                      node_get_location(node),
                      "function expects %zu argument%s, got %zu",
                      pcount,
                      pcount == 1 ? "" : "s",
                      argc + 1);
    return NULL;
  }
  /* self 形参安全转换兼容判定（与 check_member_call_value 同款）。 */
  clux_type_t *self_param = clux_func_get_param(ftype, 0);
  if (self_param) {
    clux_value_t *gap = check_safe_cast_gap(sema, first, self_param);
    if (gap) {
      return gap;
    }
  }
  /* 其余实参严格判等（与 check_call_value 同规则，锚定形参 idx+1）。 */
  for (size_t idx = 0; idx < argc; idx++) {
    clux_value_t *arg = argv[idx];
    if (!arg || check_is_opaque_value(arg)) {
      continue; /* 不可演算实参不硬报 */
    }
    clux_type_t *ptype = clux_func_get_param(ftype, idx + 1);
    clux_type_t *atype = clux_value_get_type(arg);
    if (!ptype || !clux_type_equal(atype, ptype)) {
      const char *pname = ptype ? clux_type_get_name(ptype) : NULL;
      const char *aname = clux_type_get_name(atype);
      clux_context_diag(ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(node),
                        "function argument %zu requires type '%s', got '%s'",
                        idx + 1,
                        pname ? pname : "<unknown>",
                        aname ? aname : "<unknown>");
      return NULL;
    }
  }
  clux_type_t *rtype = clux_func_get_return_type(ftype);
  if (!rtype || !clux_type_is_seal(rtype)) {
    return NULL; /* void/未定局返回类型：调用结果不可用 */
  }
  return clux_context_create_shadow_value(ctx, rtype);
}

/* #len(a) 影子检查（白皮书 §3.15.2，与 exec_expr_builtin 的 "len" 分支
   同构）：slice/array/str 内建语义优先，产 usize 影子；struct 走
   __len__ 钩子签名交验——个数锚定 1、self 经
   check_safe_cast_gap（const 接收者产 *const T 对 *T self 被协变方向
   拒绝）、强制 usize 返回（签名 (self: *const T) -> usize）。实参
   不可演算返回 NULL 降级不硬报；非 len 可用形态报与运行期逐字一致的
   内建错误。 */
static clux_value_t *
check_len_value(clux_sema_t *sema, node_t *node, clux_value_t *arg) {
  if (!arg || check_is_opaque_value(arg)) {
    return NULL; /* 实参不可演算：降级不硬报 */
  }
  clux_context_t *ctx = sema->ctx;
  clux_type_t *atype = clux_type_unwrap(clux_value_get_type(arg));
  if (!atype) {
    atype = clux_value_get_type(arg);
  }
  clux_type_kind_t kind = clux_type_get_kind(atype);
  if (kind == CLUX_TYPE_SLICE || kind == CLUX_TYPE_ARRAY ||
      kind == CLUX_TYPE_STR) {
    return clux_context_create_shadow_value(
        ctx, clux_context_builtin_type(ctx, CLUX_TYPE_USIZE));
  }
  /* *T 指针形态不自动解引用派发（魔法方法严格适用 struct 本体）：
     落入下方与运行期逐字一致的内建错误。 */
  if (check_magic_is_host(atype) && check_magic_is_method(atype, "__len__")) {
    clux_value_t *method =
        clux_context_class_attr(ctx, atype, "__len__", node_get_location(node));
    if (check_is_real_error(method)) {
      return method;
    }
    /* arg 前置为 self：值形态产 *T shadow，指针原样。 */
    clux_value_t *first = arg;
    if (clux_type_get_kind(clux_value_get_type(arg)) != CLUX_TYPE_PTR) {
      first = clux_context_create_shadow_value(
          ctx, clux_context_get_ptr_type(ctx, clux_value_get_type(arg)));
    }
    clux_type_t *ftype = clux_value_get_type(method);
    size_t pcount = clux_func_param_count(ftype);
    if (pcount != 1) {
      clux_context_diag(ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(node),
                        "function expects %zu argument%s, got %zu",
                        pcount,
                        pcount == 1 ? "" : "s",
                        (size_t)1);
      return NULL;
    }
    /* self 形参安全转换兼容判定（与 check_magic_call_value 同款）。 */
    clux_type_t *self_param = clux_func_get_param(ftype, 0);
    if (self_param) {
      clux_value_t *gap = check_safe_cast_gap(sema, first, self_param);
      if (gap) {
        return gap;
      }
    }
    clux_type_t *rtype = clux_func_get_return_type(ftype);
    if (!rtype || !clux_type_is_seal(rtype)) {
      return NULL; /* void/未定局返回类型：调用结果不可用 */
    }
    /* 白皮书签名 (self: *const T) -> usize：非 usize 返回是签名
       违规（与 exec "len" 分支同文案）。 */
    if (clux_type_get_kind(rtype) != CLUX_TYPE_USIZE) {
      const char *struct_name = clux_type_get_name(atype);
      clux_context_diag(ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(node),
                        "magic method '__len__' on type '%s' must return "
                        "'usize'",
                        struct_name ? struct_name : "<unknown>");
      return NULL;
    }
    return clux_context_create_shadow_value(ctx, rtype);
  }
  /* 非 len 可用形态：与运行期错误文案逐字一致。 */
  const char *type_name = clux_type_get_name(clux_value_get_type(arg));
  return clux_context_create_error_message(
      ctx,
      node_get_location(node),
      "builtin '#len' requires a slice, array, string, or a struct with "
      "'__len__', got '%s'",
      type_name ? type_name : "<unknown>");
}

static clux_value_t *check_expr(clux_sema_t *sema, node_t *node) {
  if (!node) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  switch (node_get_kind(node)) {
  case CLUX_NODE_SYMBOL:
  case CLUX_NODE_SOURCE_TEXT:
    return NULL; /* 运算符/源码片段叶子，不是可求值表达式 */
  case CLUX_NODE_LITERAL_IDENTIFIER:
    return check_lookup_value(sema, node);
  case CLUX_NODE_LITERAL_NUMERIC:
  case CLUX_NODE_LITERAL_STRING:
  case CLUX_NODE_LITERAL_CHARACTER:
  case CLUX_NODE_LITERAL_BOOLEAN:
    return check_literal_value(sema, node);
  case CLUX_NODE_LITERAL_UNDEFINED:
    return NULL; /* TDZ：类型由声明标注决定（§4.1） */
  case CLUX_NODE_EXPR_GROUP:
    return check_expr(sema, group_node_get_expr(node));
  case CLUX_NODE_EXPR_TUPLE: {
    /* 值位置元组（§8.5）：逐元素影子检查后聚合类型产影子——var 推断
       bind、dispose 登记与推断显式化均经类型表消费该结果。元素真
       error 透传；元素不可演算（NULL/opaque）整体降级 NULL 防级联。 */
    size_t count = tuple_node_get_elem_count(node);
    clux_type_t **elems =
        count ? allocator_alloc(allocator, count * sizeof(clux_type_t *))
              : NULL;
    clux_value_t *result = NULL;
    int ok = 1;
    for (size_t idx = 0; idx < count; idx++) {
      clux_value_t *elem = check_expr(sema, tuple_node_get_elem(node, idx));
      if (check_is_real_error(elem)) {
        result = elem;
        ok = 0;
        break;
      }
      if (!elem || check_is_opaque_value(elem)) {
        ok = 0;
        break;
      }
      elems[idx] = clux_value_get_type(elem);
    }
    if (ok) {
      clux_type_t *type = clux_context_get_tuple_type(ctx, elems, count);
      result = type ? clux_context_create_shadow_value(ctx, type) : NULL;
      /* 类型结果表锚点：元组根节点记录聚合类型（§4.17 P3 return 槽
         $ret 物化的类型来源——锚点缺失时 materialize_return 保守跳过
         物化+析构，已捕获的 $tmp 泄漏）。 */
      if (result) {
        sema_record_node_type(sema, node, check_value_bind_type(result));
      }
    }
    allocator_free(allocator, (void **)&elems);
    return result;
  }
  case CLUX_NODE_EXPR_BINARY: {
    node_t *symbol = binary_node_get_symbol(node);
    char *op = check_name_of(allocator, symbol);
    if (!op) {
      return NULL;
    }
    node_t *left = binary_node_get_left(node);
    node_t *right = binary_node_get_right(node);
    clux_value_t *result = NULL;
    if (left == NULL) {
      /* 无左操作数：前缀一元（+ - ~ !）或类型前缀表达式
         （*T/[]T/[N]T/?T/const/volatile——后者按类型求值产 type value）。 */
      clux_prefix_op_t pop;
      if (check_prefix_op_text(op, &pop)) {
        result = check_prefix_value(sema, right, pop);
      } else {
        clux_type_t *type = check_type_eval(sema, node, 1);
        if (type) {
          result = clux_context_create_type_value(
              ctx, type, NULL, node_get_location(node));
        }
      }
    } else if (strcmp(op, ".") == 0) {
      clux_value_t *value = check_expr(sema, left);
      if (check_is_real_error(value)) {
        result = value;
      } else {
        result = check_field_value(sema, value, right);
      }
    } else if (strcmp(op, "::") == 0) {
      clux_value_t *value = check_expr(sema, left);
      if (check_is_real_error(value)) {
        result = value;
      } else {
        result = check_member_value(sema, value, right);
      }
    } else if (strcmp(op, "as") == 0) {
      clux_value_t *value = check_expr(sema, left);
      if (check_is_real_error(value)) {
        result = value;
      } else {
        result = check_cast_value(sema, value, right, node);
      }
    } else if (strcmp(op, "is") == 0) {
      /* is 成员判定（§5.7）：引擎通道 shadow 感知——union 影子产 bool
         影子、非 union 产真 error。右侧是成员名叶子，不解析为表达式。 */
      clux_value_t *value = check_expr(sema, left);
      if (check_is_real_error(value)) {
        result = value;
      } else if (!check_is_name_form(right)) {
        result = NULL;
      } else {
        char *member = check_name_of(allocator, right);
        result = member ? clux_context_is_member(
                              ctx, value, member, node_get_location(right))
                        : NULL;
        allocator_free(allocator, (void **)&member);
      }
    } else if (right == NULL &&
               (strcmp(op, ".&") == 0 || strcmp(op, ".*") == 0 ||
                strcmp(op, ".!") == 0)) {
      /* 后缀一元（§5.12/§5.13）：取址 / 解引用 / 断言取 optional 载荷。
         引擎通道 shadow 感知——影子操作数产出对应类型影子、非法操作数
         产真 error，与运行期执行语义同构。 */
      clux_value_t *value = check_expr(sema, left);
      if (check_is_real_error(value)) {
        result = value;
      } else if (strcmp(op, ".&") == 0) {
        result = clux_context_ref(ctx, value, node_get_location(node));
      } else if (strcmp(op, ".*") == 0) {
        result = clux_context_deref(ctx, value, node_get_location(node));
        if ((!result || check_is_real_error(result)) &&
            !check_is_real_error(value)) {
          clux_value_t *magic =
              check_magic_deref_once(sema, value, node_get_location(node));
          if (magic) {
            result = magic;
          }
        }
      } else {
        result = clux_context_take(ctx, value, node_get_location(node));
      }
    } else if (strcmp(op, "&&") == 0 || strcmp(op, "||") == 0) {
      clux_value_t *lvalue = check_expr(sema, left);
      /* P10：短路右侧可能不执行——赋值不提升（读取照常检查）。 */
      size_t rhs_size = 0;
      int *rhs_flags =
          sema->dfa_frames ? check_dfa_snapshot(sema, &rhs_size) : NULL;
      clux_value_t *rvalue = check_expr(sema, right);
      check_dfa_restore(sema, rhs_flags, rhs_size);
      if (check_is_real_error(lvalue)) {
        result = lvalue;
      } else if (check_is_real_error(rvalue)) {
        result = rvalue;
      } else {
        result = check_logic_value(sema, lvalue, rvalue, op, node);
      }
    } else {
      clux_binary_op_t bop;
      if (check_binary_op_text(op, &bop)) {
        clux_value_t *lvalue = check_expr(sema, left);
        clux_value_t *rvalue = check_expr(sema, right);
        if (check_is_real_error(lvalue)) {
          result = lvalue;
        } else if (check_is_real_error(rvalue)) {
          result = rvalue;
        } else {
          result = check_binary_value(sema, lvalue, rvalue, bop, node);
        }
      }
      /* 未知运算符：parser 容错产物，静默放行 */
    }
    allocator_free(allocator, (void **)&op);
    return result;
  }
  case CLUX_NODE_EXPR_TERNARY: {
    node_t *cond_node = ternary_node_get_condition(node);
    clux_value_t *cond = check_expr(sema, cond_node);
    /* P9：条件须 bool（与 exec/expr.c 的运行期判定同构、消息一致）。
       不可演算降级。 */
    if (cond && !check_is_real_error(cond) && !check_is_opaque_value(cond) &&
        clux_type_get_kind(clux_value_get_type(cond)) != CLUX_TYPE_BOOL) {
      const char *type_name = clux_type_get_name(clux_value_get_type(cond));
      clux_context_diag(ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(cond_node),
                        "type '%s' does not support operator '?:'",
                        type_name ? type_name : "<unknown>");
    }
    /* P10：两臂均可能不执行——赋值不提升（读取照常检查）。 */
    size_t then_size = 0;
    int *then_flags =
        sema->dfa_frames ? check_dfa_snapshot(sema, &then_size) : NULL;
    clux_value_t *then_value = check_expr(sema, ternary_node_get_then(node));
    check_dfa_restore(sema, then_flags, then_size);
    size_t else_size = 0;
    int *else_flags =
        sema->dfa_frames ? check_dfa_snapshot(sema, &else_size) : NULL;
    clux_value_t *else_value = check_expr(sema, ternary_node_get_else(node));
    check_dfa_restore(sema, else_flags, else_size);
    if (check_is_real_error(cond)) {
      return cond;
    }
    if (check_is_real_error(then_value)) {
      return then_value;
    }
    if (check_is_real_error(else_value)) {
      return else_value;
    }
    /* 两支类型一致时结果是该类型，否则降级（P8 不做合并）。 */
    if (then_value && else_value &&
        clux_type_equal(clux_value_get_type(then_value),
                        clux_value_get_type(else_value)) &&
        !check_is_opaque_value(then_value)) {
      return clux_context_create_shadow_value(ctx,
                                              clux_value_get_type(then_value));
    }
    return NULL;
  }
  case CLUX_NODE_EXPR_ASSIGN: {
    /* '_' 丢弃绑定：纯 '=' 只演算右侧（副作用检查保留），目标不演算、
       不登记 DFA，表达式无值（不可读取；STMT_EXPR 丢弃判据据此放行）。
       复合赋值读取 '_' 即报错。 */
    if (check_is_discard_name(sema, assign_node_get_left(node))) {
      if (!location_is(node_get_location(assign_node_get_symbol(node)), "=")) {
        clux_context_diag(sema->ctx,
                          CLUX_DIAG_ERROR,
                          node_get_location(assign_node_get_left(node)),
                          "cannot read discard binding '_'");
        return NULL;
      }
      clux_value_t *discard = check_expr(sema, assign_node_get_value(node));
      if (check_is_real_error(discard)) {
        return discard;
      }
      return NULL;
    }
    /* 双侧求值（左值形态错误照常传播）。P9：赋值兼容——目标可演算且
       值可演算时走 safe_cast 判定（与运行期 assign 同一通道），不兼容
       产真 error 沿表达式上抛（stmt 边界转 diag）。P10：左操作数
       name-form 时先置位再求值（赋值目标不是消费点）。 */
    /* P10（const 补）：TDZ 探针须在置位前捕获——const 静态检查的首赋值
       豁免依赖"未赋"状态，check_dfa_assign_target 会先置位。 */
    int target_tdz =
        check_dfa_target_is_unassigned(sema, assign_node_get_left(node));
    check_dfa_assign_target(sema, assign_node_get_left(node));
    clux_value_t *target = check_expr(sema, assign_node_get_left(node));
    clux_value_t *value = check_expr(sema, assign_node_get_value(node));
    if (check_is_real_error(target)) {
      return target;
    }
    if (check_is_real_error(value)) {
      return value;
    }
    if (target &&
        location_is(node_get_location(assign_node_get_symbol(node)), "=")) {
      /* __assign__ 魔法回退影子验签（§3.15.2）：带钩子的 struct 目标改由
         钩子定义赋值语义；链断（无钩子/非 struct/const）走原 safe_cast
         判定。复合赋值不经此处（运算回退在 binary/once 通道）。 */
      clux_value_t *hook = check_magic_assign_once(sema, target, value, node);
      if (hook) {
        return hook; /* 成功产 value / 硬错误，二者都终结表达式 */
      }
    }
    if (target) {
      clux_value_t *gap =
          check_safe_cast_gap(sema, value, clux_value_get_type(target));
      if (gap) {
        return gap;
      }
    }
    /* const 静态拒绝（与运行期 context_assign 同语义同文案，顺序同样在
       safe_cast 之后）：目标限定链含 const 即拒写入（volatile 放行由
       is_const 只认 const 限定自然涵盖）；TDZ 首赋值豁免；opaque 降级。
       纯 '=' 与复合赋值同拒（运行期两路都经 context_assign）。 */
    if (target && !target_tdz && !check_is_opaque_value(target) &&
        clux_type_is_const(clux_value_get_type(target))) {
      clux_type_t *target_type = clux_value_get_type(target);
      const char *target_name = clux_type_get_name(target_type);
      return clux_context_create_error_message(sema->ctx,
                                               node_get_location(node),
                                               "cannot assign to a value of "
                                               "type '%s'",
                                               target_name ? target_name
                                                           : "<unknown>");
    }
    return value;
  }
  case CLUX_NODE_EXPR_SUBSCRIPT: {
    if (check_is_generic_use(sema, node)) {
      return NULL; /* 泛型实例使用点：args 是类型实参 */
    }
    clux_value_t *base = check_expr(sema, subscript_node_get_base(node));
    size_t count = subscript_node_get_arg_count(node);
    clux_value_t **args =
        count ? allocator_alloc(allocator, count * sizeof(clux_value_t *))
              : NULL;
    for (size_t idx = 0; idx < count; idx++) {
      args[idx] = check_expr(sema, subscript_node_get_arg(node, idx));
    }
    clux_value_t *result = NULL;
    if (check_is_real_error(base)) {
      result = base;
    } else {
      for (size_t idx = 0; idx < count; idx++) {
        if (check_is_real_error(args[idx])) {
          result = args[idx];
          break;
        }
      }
    }
    if (!result && base && count == 1 && args[0] &&
        !check_is_opaque_value(base) && !check_is_opaque_value(args[0])) {
      /* 单实参值形态：数组/切片下标（引擎 index 槽位，shadow 演算）；
         miss 时按 §3.15.4 走 __index__ 魔法方法链影子回退（内建语义
         优先，链断保留原下标错误）。多实参/类型值 base 是实例化/类型
         构造形态，降级。 */
      result = clux_context_index(ctx, base, args[0], node_get_location(node));
      if ((!result || check_is_real_error(result)) &&
          !check_is_real_error(base)) {
        clux_value_t *view = check_magic_index_once(
            sema, base, args[0], node_get_location(node));
        if (view && !check_is_real_error(view)) {
          result = view;
        } else if (view) {
          result = view; /* 链上硬错误优先传播 */
        }
      }
    }
    allocator_free(allocator, (void **)&args);
    return result;
  }
  case CLUX_NODE_EXPR_SLICE: {
    clux_value_t *base = check_expr(sema, slice_node_get_base(node));
    clux_value_t *lo = check_expr(sema, slice_node_get_lo(node));
    clux_value_t *hi = check_expr(sema, slice_node_get_hi(node));
    if (check_is_real_error(base)) {
      return base;
    }
    if (check_is_real_error(lo)) {
      return lo;
    }
    if (check_is_real_error(hi)) {
      return hi;
    }
    if (!base || check_is_opaque_value(base)) {
      return NULL;
    }
    if ((lo && check_is_opaque_value(lo)) ||
        (hi && check_is_opaque_value(hi))) {
      return NULL;
    }
    /* 切片：单实参值形态（引擎 slice 槽位，shadow 演算）；miss 时按
       §3.15.4 走 __slice__ 魔法方法影子回退（内建语义优先，缺省边界
       在回退通道内补全，链断保留原切片错误）。 */
    clux_value_t *result =
        clux_context_slice(ctx, base, lo, hi, node_get_location(node));
    if ((!result || check_is_real_error(result)) &&
        !check_is_real_error(base)) {
      clux_value_t *view =
          check_magic_slice_once(sema, base, lo, hi, node_get_location(node));
      if (view && !check_is_real_error(view)) {
        result = view;
      } else if (view) {
        result = view; /* 链上硬错误优先传播 */
      }
    }
    return result;
  }
  case CLUX_NODE_EXPR_CALL: {
    node_t *callee_node = call_node_get_callee(node);
    /* 方法调用糖（obj.m(args) 的 "." callee）走专属通道：receiver 前置
       首参 + 方法名单查找（exec_member_call 同构）。 */
    if (callee_node && node_get_kind(callee_node) == CLUX_NODE_EXPR_BINARY &&
        location_is(node_get_location(binary_node_get_symbol(callee_node)),
                    ".")) {
      clux_value_t *member_result = check_member_call_value(sema, node);
      /* 类型结果表锚点：方法调用产出类型（§4.17 P3 临时根判定，
         与下方 call_done 处的普通调用同规则）。 */
      if (member_result && !check_is_real_error(member_result)) {
        sema_record_node_type(sema, node, check_value_bind_type(member_result));
      }
      return member_result;
    }
    clux_value_t *callee = check_expr(sema, callee_node);
    size_t argc = call_node_get_arg_count(node);
    /* 批F-3（#402）：实参站到位目标位（N5 args plan construct_hit 退化
       面）——callee 形态门控镜像 N5（$defer$ 协议调用跳过；member call
       早退不设、闭包实例 "$callee" 形态走 member 通道自身实参站）。 */
    clux_type_t *call_ftype =
        callee && !check_is_real_error(callee) &&
                clux_type_get_kind(clux_value_get_type(callee)) ==
                    CLUX_TYPE_FUNC
            ? clux_value_get_type(callee)
            : NULL;
    if (call_ftype && check_is_name_form(callee_node)) {
      char *cname = check_name_of(allocator, callee_node);
      if (cname && strncmp(cname, "$defer$", 7) == 0) {
        call_ftype = NULL; /* N1 defer 退出点协议调用：不设目标位 */
      }
      allocator_free(allocator, (void **)&cname);
    } else {
      call_ftype = NULL; /* 仅名字形态直调与 N5 退化面同构 */
    }
    clux_value_t **argv =
        argc ? allocator_alloc(allocator, argc * sizeof(clux_value_t *)) : NULL;
    for (size_t idx = 0; idx < argc; idx++) {
      node_t *arg_node = call_node_get_arg(node, idx);
      clux_type_t *param = call_ftype && idx < clux_func_param_count(call_ftype)
                               ? clux_func_get_param(call_ftype, idx)
                               : NULL;
      if (param && arg_node &&
          node_get_kind(arg_node) == CLUX_NODE_EXPR_CONSTRUCT) {
        sema->construct_slot_target = param;
      }
      /* C-3 签名清除（规则9）：*out 形参的 TDZ 目标实参在演算前清除
         DFA 登记——取址/委托两轨，时序即解法。 */
      check_out_signature_clear(sema, param, arg_node);
      argv[idx] = check_expr(sema, arg_node);
      sema->construct_slot_target = NULL; /* 捕获即清——逐实参独立判位 */
    }
    /* 错误全收集后按序传播：callee 先于实参。 */
    clux_value_t *result = NULL;
    if (check_is_real_error(callee)) {
      result = callee;
    } else {
      for (size_t idx = 0; idx < argc; idx++) {
        if (check_is_real_error(argv[idx])) {
          result = argv[idx];
          break;
        }
      }
    }
    if (!result) {
      for (size_t idx = 0; idx < argc; idx++) {
        node_t *arg_node = call_node_get_arg(node, idx);
        if (arg_node && node_get_kind(arg_node) == CLUX_NODE_EXPR_REST) {
          result = NULL; /* 参数包实参降级（P8） */
          goto call_done;
        }
      }
      /* __call__ 调用魔法优先分流：struct callee 命中则整调按钩子签名
         交验；降级 NULL 走普通调用通道（struct callee 非 FUNC 在彼处
         沉默，诊断不重复）。 */
      result = check_magic_call_value(sema, node, callee, argv, argc);
      if (!result) {
        result = check_call_value(sema, node, callee, argv, argc);
      }
    }
  call_done:
    /* 类型结果表锚点：CALL 返回类型（§4.17 P3 clone 期临时根判定按
       此处登记类型做生命周期判定，N5 侧 n5_type_needs_dispose）。 */
    if (result && !check_is_real_error(result)) {
      sema_record_node_type(sema, node, check_value_bind_type(result));
    }
    allocator_free(allocator, (void **)&argv);
    return result;
  }
  case CLUX_NODE_EXPR_BUILTIN: {
    /* §4.17 #dispose 单实参：实参演算类型登记进类型结果表——emit
       脱糖改写 $dispose$T 时按实参节点取 T。 */
    int is_dispose = 0;
    int is_out_builtin = 0;
    clux_value_t *first = NULL;
    if (builtin_node_get_arg_count(node) == 1) {
      char *bname = check_name_of(allocator, builtin_node_get_name(node));
      is_dispose = bname && strcmp(bname, "dispose") == 0;
      is_out_builtin = bname && strcmp(bname, "out") == 0;
      allocator_free(allocator, (void **)&bname);
    }
    for (size_t idx = 0; idx < builtin_node_get_arg_count(node); idx++) {
      node_t *arg_node = builtin_node_get_arg(node, idx);
      /* #out(x) 名字叶操作数不算 DFA 读消费（5.17.1 规则12）：委托是
         地址转交非值读取——豁免位只在名字叶形态置位（成员访问形态
         base 是正常消费），求值完即清零。 */
      int exempt = is_out_builtin && check_is_name_form(arg_node);
      if (exempt) {
        sema->locate_exempt = 1;
      }
      clux_value_t *arg = check_expr(sema, arg_node);
      if (exempt) {
        sema->locate_exempt = 0;
      }
      if (check_is_real_error(arg)) {
        return arg;
      }
      if (idx == 0) {
        first = arg;
      }
      if (is_dispose && idx == 0) {
        sema_record_node_type(
            sema, builtin_node_get_arg(node, 0), check_value_bind_type(arg));
      }
    }
    /* §4.17 P1.5：optional 族内建的影子层类型规则（"P9+ 按名字接入"的
       首批）——#some(T,v)/#none(T) 产 ?T 影子（载荷类型走类型求值通道，
       arg0 是类型位置实体）；#take(?T)（`.!` 糖同通道）产载荷 T 影子、
       #is_none 产 bool 影子，二者直接复用引擎 shadow 感知原语，非
       optional 实参演算为真 error（消息与运行期同构）。RAII 合成体
       $dispose$T(#take(self.*).&) 过检查通道依赖 #take 的影子产出，
       缺失会被 DFA 误判 use before assignment。实参不可演算时按既有
       占位策略降级 NULL，不硬报。 */
    char *bname = check_name_of(allocator, builtin_node_get_name(node));
    clux_value_t *result = NULL;
    size_t argc = builtin_node_get_arg_count(node);
    if (bname && strcmp(bname, "some") == 0 && argc == 2) {
      clux_type_t *base =
          check_type_eval(sema, builtin_node_get_arg(node, 0), 0);
      if (base) {
        result = clux_context_create_shadow_value(
            ctx, clux_context_get_optional_type(ctx, base));
      }
    } else if (bname && strcmp(bname, "none") == 0 && argc == 1) {
      clux_type_t *base =
          check_type_eval(sema, builtin_node_get_arg(node, 0), 0);
      if (base) {
        result = clux_context_create_shadow_value(
            ctx, clux_context_get_optional_type(ctx, base));
      }
    } else if (bname && strcmp(bname, "take") == 0 && argc == 1 && first) {
      result = clux_context_take(ctx, first, node_get_location(node));
    } else if (bname && strcmp(bname, "is_none") == 0 && argc == 1 && first) {
      result = clux_context_is_none(ctx, first, node_get_location(node));
    } else if (bname && strcmp(bname, "len") == 0 && argc == 1) {
      /* §3.15.2 #len(a)：内建语义优先（slice/array/str 产 usize 影子），
         struct 带 __len__ 走钩子签名交验产 rtype 影子；不可演算降级
         NULL 不硬报（与 exec_expr_builtin 的 "len" 分支同构）。 */
      result = check_len_value(sema, node, first);
    } else if (bname && strcmp(bname, "out") == 0 && argc == 1 && first) {
      /* 5.17.1 规则12：#out(x) 显式委托内建——产 *out T 影子
         （PTR(OUT(T))：x: out T 直通剥 OUT 回包 / x: T 重写门语义
         加冕同形）；操作数 DFA 豁免在实参 walk 环（locate_exempt）。
         运行期擦除同构于 x.&（delta-design §2.6），exec 通道同 ref。 */
      clux_type_t *atype = clux_value_get_type(first);
      clux_type_t *base =
          clux_type_is_out(atype) ? clux_type_get_out_base(atype) : atype;
      if (base) {
        result = clux_context_create_shadow_value(
            ctx, clux_context_get_ptr_type(ctx, clux_type_get_out_type(base)));
      }
    }
    allocator_free(allocator, (void **)&bname);
    return result;
  }
  case CLUX_NODE_EXPR_CONSTRUCT: {
    /* 批F-2：捕获 var VALUE 槽标志后即清——只有第一层构造的字段槽享受
       隐式构造放行（精确对齐 N5 fields plan 嵌套构造不退化）。 */
    int in_var_value = sema->construct_in_var_value;
    sema->construct_in_var_value = 0;
    clux_type_t *slot_target = sema->construct_slot_target;
    sema->construct_slot_target = NULL; /* 捕获即清——只有第一层可判位 */
    clux_type_t *type = check_type_eval(sema, construct_node_get_type(node), 1);
    clux_value_t *first_error = NULL;
    size_t elem_count = construct_node_get_elem_count(node);
    clux_value_t *values[elem_count ? elem_count : 1];
    for (size_t idx = 0; idx < elem_count; idx++) {
      node_t *elem = construct_node_get_elem(node, idx);
      node_t *value_node =
          elem && node_get_kind(elem) == CLUX_NODE_EXPR_CONSTRUCT_FIELD
              ? construct_field_node_get_value(elem)
              : elem;
      /* 批F-3（#402）：字段槽到位目标位（N5 fields plan construct_hit
         退化面）——var VALUE 一层构造（in_var_value && slot_target ==
         type 门控，精确对齐 N5 退化面）的字段值是构造时按字段名查
         field_type 判位，捕获即清。 */
      int field_slot = 0;
      if (in_var_value && slot_target == type && type &&
          clux_type_is_seal(type) &&
          clux_type_get_kind(type) == CLUX_TYPE_STRUCT && elem &&
          node_get_kind(elem) == CLUX_NODE_EXPR_CONSTRUCT_FIELD && value_node &&
          node_get_kind(value_node) == CLUX_NODE_EXPR_CONSTRUCT) {
        node_t *fname = construct_field_node_get_name(elem);
        if (fname) {
          char *fstr = location_get(node_get_location(fname), allocator);
          if (fstr) {
            size_t fcount = clux_struct_field_count(type);
            for (size_t fidx = 0; fidx < fcount; fidx++) {
              const clux_struct_field_t *field =
                  clux_struct_get_field(type, fidx);
              if (field && field->name && strcmp(field->name, fstr) == 0) {
                sema->construct_slot_target = field->type;
                field_slot = 1;
                break;
              }
            }
            allocator_free(allocator, (void **)&fstr);
          }
        }
      }
      clux_value_t *value = check_expr(sema, value_node);
      if (field_slot) {
        sema->construct_slot_target = NULL; /* 捕获即清——逐元素独立判位 */
      }
      values[idx] = value;
      if (check_is_real_error(value) && !first_error) {
        first_error = value;
      }
      /* 类型结果表锚点：构造字段节点记录字段值演算类型。 */
      if (elem && node_get_kind(elem) == CLUX_NODE_EXPR_CONSTRUCT_FIELD) {
        sema_record_node_type(sema, elem, check_value_bind_type(value));
      }
    }
    if (first_error) {
      return first_error;
    }
    /* P9：struct 构造完备性（与 exec/expr.c construct_named_struct 同构、
       消息逐字一致）——全 named 元素：未知字段/重复字段/缺字段/字段值
       safe_cast 兼容；位置元素按 mixed 报（位置构造随 exec 现状）。
       非 struct（union 族等）与未定局类型随 exec 通道，不静态硬报。 */
    if (type && clux_type_is_seal(type) &&
        clux_type_get_kind(type) == CLUX_TYPE_STRUCT) {
      const char *type_name = clux_type_get_name(type);
      type_name = type_name ? type_name : "<anonymous>";
      size_t field_count = clux_struct_field_count(type);
      /* 批F-3 到位位置构造（#402 扩三槽）：T 带指针 self __init__ 且本
         构造是 var/实参/return 槽的到位目标（同类型表指针相等，
         EXPR_CONSTRUCT 一层捕获）→ 位置构造放行（N5_LC_INIT unpack
         /construct_hit 退化面），缺字段循环一并跳过。in_var_value 不
         参与判定（ret/args 槽无 var 上下文），仅保留字段槽 gap 门控
         职责。钩子形参交验后置到 phase_c（裁决三）。 */
      int init_hooked = check_init_hook_present(type);
      int positional_ok = init_hooked && slot_target == type;
      int construct_rejected = 0; /* #405：钩子拒绝已报明确语义错误，
                                     缺字段二级诊断不再级联。 */
      unsigned char covered[field_count ? field_count : 1];
      memset(covered, 0, sizeof(covered));
      for (size_t idx = 0; idx < elem_count; idx++) {
        node_t *elem = construct_node_get_elem(node, idx);
        if (!elem) {
          continue;
        }
        if (node_get_kind(elem) != CLUX_NODE_EXPR_CONSTRUCT_FIELD) {
          /* 位置元素四态：到位位置放行；钩子存在但非到位位置报到位
             要求；无钩子维持 mixed 报错（随 exec 现状）。 */
          if (positional_ok) {
            continue;
          }
          if (init_hooked) {
            clux_context_diag(ctx,
                              CLUX_DIAG_ERROR,
                              node_get_location(elem),
                              "cannot construct '%s' here: '__init__' "
                              "requires an initialization target",
                              type_name);
            construct_rejected = 1;
            continue;
          }
          clux_context_diag(ctx,
                            CLUX_DIAG_ERROR,
                            node_get_location(elem),
                            "named and positional elements cannot be mixed "
                            "in construction");
          continue;
        }
        if (init_hooked) {
          /* 具名元素与钩子互斥（白皮书 §3.15 L630）：有 __init__ 的
             类型拒绝具名构造——初始化必须经钩子协议到位。 */
          clux_context_diag(ctx,
                            CLUX_DIAG_ERROR,
                            node_get_location(elem),
                            "cannot construct '%s' with named fields: "
                            "'__init__' is present",
                            type_name);
          construct_rejected = 1;
          continue;
        }
        node_t *name_node = construct_field_node_get_name(elem);
        if (!name_node) {
          continue;
        }
        char *name = location_get(node_get_location(name_node), allocator);
        size_t midx = (size_t)-1;
        for (size_t fidx = 0; fidx < field_count; fidx++) {
          const clux_struct_field_t *field = clux_struct_get_field(type, fidx);
          if (field && field->name && strcmp(field->name, name) == 0) {
            midx = fidx;
            break;
          }
        }
        if (midx == (size_t)-1) {
          clux_context_diag(ctx,
                            CLUX_DIAG_ERROR,
                            node_get_location(elem),
                            "type '%s' has no field '%s'",
                            type_name,
                            name);
          allocator_free(allocator, (void **)&name);
          continue;
        }
        if (covered[midx]) {
          clux_context_diag(ctx,
                            CLUX_DIAG_ERROR,
                            node_get_location(elem),
                            "duplicate field '%s' in construction of '%s'",
                            name,
                            type_name);
          allocator_free(allocator, (void **)&name);
          continue;
        }
        /* 字段值兼容：与 construct_write_view 的运行期 safe_cast 同通道
           （复用外层演算结果，不二次求值防双报）。var VALUE 槽一层构造
           的异型字段值命中单参 __init__ 隐式构造（N5 fields plan 退化面
           内）免报；其余位置构造不退不放行。 */
        clux_type_t *field_type = clux_struct_get_field(type, midx)->type;
        /* #411：class 字段槽协议（§5.16.5-4 两合法来源——内层位置构造
           经 __init__ / 同类型值经 __init_copy__；字面异型直通报协议错
           并给指引），协议覆盖时跳过 safe_cast gap 防双报。 */
        if (check_class_slot_covered(sema, type, elem, values[idx])) {
          allocator_free(allocator, (void **)&name);
          covered[midx] = 1;
          continue;
        }
        /* values[idx] NULL 守卫：匿名构造字段源（form 4）不可静态演算，
           历史行为即 !value 静默放行（与 var 槽匿名构造同通道）——
           check_implicit_init_hit 只覆盖名字叶源，构造源不在此放行。 */
        clux_value_t *gap =
            (in_var_value && values[idx] &&
             check_implicit_init_hit(field_type,
                                     clux_value_get_type(values[idx]),
                                     construct_field_node_get_value(elem)))
                ? NULL
                : check_safe_cast_gap(sema, values[idx], field_type);
        if (gap) {
          node_t *value_node2 = construct_field_node_get_value(elem);
          check_error_diag(sema, value_node2 ? value_node2 : elem, gap);
        }
        allocator_free(allocator, (void **)&name);
        covered[midx] = 1;
      }
      if (!positional_ok && !construct_rejected) {
        for (size_t fidx = 0; fidx < field_count; fidx++) {
          if (!covered[fidx]) {
            clux_context_diag(ctx,
                              CLUX_DIAG_ERROR,
                              node_get_location(node),
                              "missing field '%s' in construction of '%s'",
                              clux_struct_get_field(type, fidx)->name,
                              type_name);
          }
        }
      }
    }
    /* #411：class 位置构造协议（§5.16.1-2）——具名 .C{args} / 匿名
       var 槽 .{args}（slot_target 捕获）统一按 __init__ 签名交验；
       匿名 struct 槽逐具名元素过 class 字段槽直通拒绝（§5.16.5-4
       匿名面）。struct 具名构造不受影响（上块原样保留）。 */
    if (type && clux_type_is_seal(type) &&
        clux_type_get_kind(type) == CLUX_TYPE_CLASS) {
      check_class_init_protocol(sema, type, node, values, elem_count, 0);
    } else if (!type && slot_target && clux_type_is_seal(slot_target) &&
               clux_type_get_kind(slot_target) == CLUX_TYPE_CLASS) {
      check_class_init_protocol(sema, slot_target, node, values, elem_count, 1);
    } else if (!type && slot_target && clux_type_is_seal(slot_target) &&
               clux_type_get_kind(slot_target) == CLUX_TYPE_STRUCT &&
               in_var_value) {
      for (size_t idx = 0; idx < elem_count; idx++) {
        (void)check_class_slot_covered(
            sema, slot_target, construct_node_get_elem(node, idx), values[idx]);
      }
    }
    if (type && clux_type_is_seal(type)) {
      /* 类型结果表锚点：构造根节点记录构造类型（§4.17 P3 临时根
         判定，字段节点锚点见上方）。 */
      sema_record_node_type(sema, node, type);
      return clux_context_create_shadow_value(ctx, type);
    }
    return NULL; /* 匿名构造（TYPE 槽 NULL）与未定局类型降级 */
  }
  case CLUX_NODE_EXPR_FUNC_DECL: {
    if (func_decl_node_get_generics(node)) {
      return NULL; /* 泛型闭包定义体随实例化通道（P8+） */
    }
    check_func_decl(sema, node); /* 帧 + diag */
    /* 出帧后静默重建签名（捕获查定义点外层作用域现值）作为闭包类型。 */
    clux_type_t *signature = check_func_signature(sema, node, 0);
    return signature ? clux_context_create_shadow_value(ctx, signature) : NULL;
  }
  case CLUX_NODE_EXPR_STRUCT_DECL:
  case CLUX_NODE_EXPR_ENUM_DECL:
  case CLUX_NODE_EXPR_UNION:
  case CLUX_NODE_EXPR_BITFIELD_DECL:
  case CLUX_NODE_EXPR_INTERFACE_DECL:
  case CLUX_NODE_EXPR_FUNC_TYPE:
    /* 声明本体/函数类型在表达式位置：名字归预扫描通道；成员名/捕获名/
       形参名是声明槽，不按引用查，不产出可演算值。 */
    return NULL;
  case CLUX_NODE_EXPR_REST:
    return NULL; /* rest 形态由使用点（调用/形参表）自行降级 */
  default:
    break;
  }
  /* 未覆盖节点：沿用 P7 的名字巡检（只查引用不演算）。 */
  vec_t *children = node_get_children(node);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    clux_value_t *child = check_expr(sema, vec_get(children, idx));
    if (check_is_real_error(child)) {
      return child;
    }
  }
  return NULL;
}

/* ---- 模块级 var 初始化器（C 常量初始化器规则） ---- */

/* 名字判别：comptime 常量表命中（walk 期已按源码序入表）或模块级函数
   名（C 地址常量对应物）——二者是初值位置仅有的合法名字引用；普通
   模块 var（含已定型者）一律按运行期值拒绝（C 静态存储期规则：
   initializer element is not constant）。 */
static int check_modvar_name_is_const(clux_sema_t *sema, const char *name) {
  for (size_t idx = 0; idx < vec_get_size(sema->const_defs); idx++) {
    sema_const_def_t *def = (sema_const_def_t *)vec_get(sema->const_defs, idx);
    if (def->name && strcmp(def->name, name) == 0) {
      return 1;
    }
  }
  clux_value_t *found = clux_scope_get(clux_context_get_scope(sema->ctx), name);
  return found &&
         clux_type_get_kind(clux_value_get_type(found)) == CLUX_TYPE_FUNC;
}

/* 名字已定型判定（§8.15 地址型第二遍用）：scope 中该名字解析到非
   error 类型（普通 var 已由第一遍 check_modvar_resolve 回填 / 函数注册
   期即定）。 */
static int check_modvar_name_typed(clux_sema_t *sema, const char *name) {
  clux_value_t *found = clux_scope_get(clux_context_get_scope(sema->ctx), name);
  return found &&
         clux_type_get_kind(clux_value_get_type(found)) != CLUX_TYPE_ERROR;
}

/* 地址常量操作数就绪走查（§8.15 单遍收窄）：递归收集初始化器中的
   ".&" 纯名字操作数，逐一判定就绪——comptime 常量表命中，或名字在
   scope 中已定型（非 error 占位：源码序在前的已定义 var / 带标注
   声明 var / 函数注册签名）。未就绪者报 "undefined name"（与名字
   解析通道文案一致）后由调用方跳过定型（占位留 error 防级联）：
   无声明前向引用 / 互引用 / 无标注自引用的指针模式类型无穷回归
   不可解，一律按未声明名字拒收（C 靠显式声明+标注兜底）。纯名字
   形态以外的 ".&" 操作数已由 init_is_const 拒收，不会到达本函数。 */
static int check_modvar_addr_operands_ready(clux_sema_t *sema, node_t *expr) {
  if (!expr) {
    return 1;
  }
  if (node_get_kind(expr) == CLUX_NODE_EXPR_BINARY) {
    if (!binary_node_get_right(expr)) {
      allocator_t *allocator = clux_context_get_allocator(sema->ctx);
      char *op = check_name_of(allocator, binary_node_get_symbol(expr));
      int is_addr = op && strcmp(op, ".&") == 0;
      allocator_free(allocator, (void **)&op);
      if (is_addr) {
        node_t *operand = binary_node_get_left(expr);
        if (!operand ||
            node_get_kind(operand) != CLUX_NODE_LITERAL_IDENTIFIER ||
            vec_get_size(node_get_children(operand)) != 0) {
          return 1; /* 非纯名字：init_is_const 已报，不重复诊断 */
        }
        char *name = check_name_of(allocator, operand);
        int ready = name && (check_modvar_name_is_const(sema, name) ||
                             check_modvar_name_typed(sema, name));
        if (!ready) {
          clux_context_diag(sema->ctx,
                            CLUX_DIAG_ERROR,
                            node_get_location(operand),
                            "undefined name '%s'",
                            name ? name : "<unknown>");
        }
        allocator_free(allocator, (void **)&name);
        return ready;
      }
    }
    return check_modvar_addr_operands_ready(sema, binary_node_get_left(expr)) &&
           check_modvar_addr_operands_ready(sema, binary_node_get_right(expr));
  }
  if (node_get_kind(expr) == CLUX_NODE_EXPR_TUPLE) {
    vec_t *children = node_get_children(expr);
    for (size_t idx = 0; idx < vec_get_size(children); idx++) {
      if (!check_modvar_addr_operands_ready(sema,
                                            (node_t *)vec_get(children, idx))) {
        return 0;
      }
    }
    return 1;
  }
  if (node_get_kind(expr) == CLUX_NODE_EXPR_CONSTRUCT) {
    size_t elem_count = construct_node_get_elem_count(expr);
    for (size_t idx = 0; idx < elem_count; idx++) {
      if (!check_modvar_addr_operands_ready(
              sema, construct_node_get_elem(expr, idx))) {
        return 0;
      }
    }
    return 1;
  }
  if (node_get_kind(expr) == CLUX_NODE_EXPR_CONSTRUCT_FIELD) {
    return check_modvar_addr_operands_ready(
        sema, construct_field_node_get_value(expr));
  }
  return 1;
}

/* 形态白名单（递归）：字面量 / 合法名字 / 二元运算（运算符限定算术/
   位/比较——下标 "[]"、member "."、赋值 "=" 等同为 EXPR_BINARY 形态，
   按符号拒收；一元 prefix 形态 LEFT 为 NULL 时同表限定）/ 元组聚合 /
   构造（类型槽与具名字段名槽跳过，字段值递归）。函数调用、ternary、
   闭包、内置函数等运行期求值形态一律拒绝——唯装饰器材质化 CALL
   （synthetic loc，实参递归校验）放行，见 case 内注。 */
static int check_modvar_init_is_const(clux_sema_t *sema, node_t *expr) {
  if (!expr) {
    return 1;
  }
  switch (node_get_kind(expr)) {
  case CLUX_NODE_LITERAL_UNDEFINED:
  case CLUX_NODE_LITERAL_STRING:
  case CLUX_NODE_LITERAL_CHARACTER:
  case CLUX_NODE_LITERAL_NUMERIC:
  case CLUX_NODE_LITERAL_BOOLEAN:
    return 1;
  case CLUX_NODE_LITERAL_IDENTIFIER: {
    if (vec_get_size(node_get_children(expr)) != 0) {
      return 0;
    }
    allocator_t *allocator = clux_context_get_allocator(sema->ctx);
    char *name = check_name_of(allocator, expr);
    int ok = name && check_modvar_name_is_const(sema, name);
    allocator_free(allocator, (void **)&name);
    return ok;
  }
  case CLUX_NODE_EXPR_BINARY: {
    allocator_t *allocator = clux_context_get_allocator(sema->ctx);
    char *op = check_name_of(allocator, binary_node_get_symbol(expr));
    if (op && !binary_node_get_right(expr) && strcmp(op, ".&") == 0) {
      /* 地址常量（§8.15 单遍收窄）：&b 不读 b 的值、只取符号地址——C
         常量表达式。本层只验纯名字操作数形态（字面量/成员取址等拒收
         ——C 中字面量非对象）；名字就绪（源码序在前的已声明/已定型
         名字）由 check_modvar_addr_operands_ready 统一裁决并报
         "undefined name"。 */
      node_t *operand = binary_node_get_left(expr);
      int ok = operand &&
               node_get_kind(operand) == CLUX_NODE_LITERAL_IDENTIFIER &&
               vec_get_size(node_get_children(operand)) == 0;
      allocator_free(allocator, (void **)&op);
      return ok;
    }
    clux_binary_op_t binary;
    int ok = 0;
    if (op && check_binary_op_text(op, &binary)) {
      ok = 1; /* 算术/位/比较二元 */
    } else {
      clux_prefix_op_t prefix;
      ok = !binary_node_get_left(expr) && op &&
           check_prefix_op_text(op, &prefix); /* 一元 prefix 形态 */
    }
    allocator_free(allocator, (void **)&op);
    return ok && check_modvar_init_is_const(sema, binary_node_get_left(expr)) &&
           check_modvar_init_is_const(sema, binary_node_get_right(expr));
  }
  case CLUX_NODE_EXPR_TUPLE: {
    vec_t *children = node_get_children(expr);
    for (size_t idx = 0; idx < vec_get_size(children); idx++) {
      if (!check_modvar_init_is_const(sema, (node_t *)vec_get(children, idx))) {
        return 0;
      }
    }
    return 1;
  }
  case CLUX_NODE_EXPR_CONSTRUCT: {
    size_t elem_count = construct_node_get_elem_count(expr);
    for (size_t idx = 0; idx < elem_count; idx++) {
      if (!check_modvar_init_is_const(sema,
                                      construct_node_get_elem(expr, idx))) {
        return 0;
      }
    }
    return 1;
  }
  case CLUX_NODE_EXPR_CONSTRUCT_FIELD:
    return check_modvar_init_is_const(sema,
                                      construct_field_node_get_value(expr));
  case CLUX_NODE_EXPR_CALL: {
    /* phase_a 装饰器材质化 CALL 放行（delta-design 问题 5 定稿：材质化
       为 CALL 节点留待 check 期解析）：synthetic loc 是材质化标记
       （phase_a_decorate_var 打标），callee 为已过 exec-1 求值验证的
       装饰器表达式不再收窄，实参（用户原初值）递归保持常量校验。
       用户源码 CALL（真实 loc）仍属运行期求值形态，照拒。 */
    if (!location_is_synthetic(node_get_location(expr))) {
      return 0;
    }
    size_t arg_count = call_node_get_arg_count(expr);
    for (size_t idx = 0; idx < arg_count; idx++) {
      if (!check_modvar_init_is_const(sema, call_node_get_arg(expr, idx))) {
        return 0;
      }
    }
    return 1;
  }
  default:
    return 0;
  }
}

/* 模块级 var 定型：check_expr_checked 演算 + 回填类型结果表（§8.5—
   clone 渲染器按 STMT_VAR 锚点取推断类型）+ clux_value_retype 升级
   error 占位。DFA 天然 no-op（模块级不建帧）。 */
static void check_modvar_resolve(clux_sema_t *sema, node_t *stmt) {
  allocator_t *allocator = clux_context_get_allocator(sema->ctx);
  char *name = check_name_of(allocator, stmt_var_node_get_name(stmt));
  if (!name) {
    return;
  }
  clux_value_t *value = check_expr_checked(sema, stmt_var_node_get_value(stmt));
  clux_type_t *bind = check_value_bind_type(value);
  if (bind && clux_type_get_kind(bind) != CLUX_TYPE_ERROR) {
    sema_record_node_type(sema, stmt, bind);
    clux_value_t *placeholder =
        clux_scope_get(clux_context_get_scope(sema->ctx), name);
    if (placeholder && clux_value_is_shadow(placeholder) &&
        clux_type_get_kind(clux_value_get_type(placeholder)) ==
            CLUX_TYPE_ERROR) {
      clux_value_retype(placeholder, bind);
    }
  }
  allocator_free(allocator, (void **)&name);
}

/* ---- 入口 ---- */

/* ---- §8.9 P12：泛型约束检查 ---- */

/* 约束子树是否引用任一形参名（F-bounded 形态如 IWriter[W]，§8.14 P17
   起在形参绑定环境内真实求值）。 */
static int check_constraint_refs_param(node_t *node, vec_t *param_names) {
  if (!node) {
    return 0;
  }
  if (node_get_kind(node) == CLUX_NODE_LITERAL_IDENTIFIER) {
    for (size_t idx = 0; idx < vec_get_size(param_names); idx++) {
      const char *param = (const char *)vec_get(param_names, idx);
      if (param && location_is(node_get_location(node), param)) {
        return 1;
      }
    }
  }
  vec_t *children = node_get_children(node);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    if (check_constraint_refs_param(vec_get(children, idx), param_names)) {
      return 1;
    }
  }
  return 0;
}

/* 约束判定（消息与 exec generic.c check_generic_constraint 逐字对齐，
   测试对照保证两侧语义一致）：interface 约束按结构判定——实参类型提供
   全部成员（attr 表名字命中 + func 签名 type_equal）即满足；非 interface
   约束（类型模式）按派生关系判定。返回 0=满足，非 0=不满足（diag 已发）。 */
static int check_constraint_satisfied(clux_sema_t *sema,
                                      clux_type_t *actual,
                                      clux_type_t *req,
                                      const location_t *loc) {
  const char *actual_name = clux_type_get_name(actual);
  const char *req_name = clux_type_get_name(req);
  const char *arg_text = actual_name ? actual_name : "<unknown>";
  const char *req_text = req_name ? req_name : "<unknown>";
  if (clux_type_get_kind(req) == CLUX_TYPE_INTERFACE) {
    size_t count = clux_interface_member_count(req);
    for (size_t idx = 0; idx < count; idx++) {
      const clux_interface_member_t *member =
          clux_interface_get_member(req, idx);
      /* #420 三表删除后 method 本体只在 class 的 attribute 表。 */
      const clux_class_attr_t *attr =
          clux_type_get_kind(actual) == CLUX_TYPE_CLASS
              ? clux_class_find_attr(actual, member->name)
              : NULL;
      if (!attr || !attr->value) {
        clux_context_diag(sema->ctx,
                          CLUX_DIAG_ERROR,
                          loc,
                          "type '%s' does not satisfy interface constraint "
                          "'%s': missing member '%s'",
                          arg_text,
                          req_text,
                          member->name);
        return 1;
      }
      clux_type_t *attr_type = clux_value_get_type(attr->value);
      if (clux_type_get_kind(attr_type) != CLUX_TYPE_FUNC ||
          !clux_type_equal(attr_type, member->func)) {
        clux_context_diag(sema->ctx,
                          CLUX_DIAG_ERROR,
                          loc,
                          "type '%s' does not satisfy interface constraint "
                          "'%s': member '%s' signature mismatch",
                          arg_text,
                          req_text,
                          member->name);
        return 1;
      }
    }
    return 0;
  }
  if (!clux_type_extends(actual, req)) {
    clux_context_diag(sema->ctx,
                      CLUX_DIAG_ERROR,
                      loc,
                      "type '%s' does not satisfy constraint '%s'",
                      arg_text,
                      req_text);
    return 1;
  }
  return 0;
}

/* 约束检查 pass：物化体 GENERICS 槽已摘除（实例体非泛型），检查走原树
   ——sema_instance_body_t 的 stmt（泛型定义原树含约束槽）+ param_names /
   args 按 §2.3 收集序对齐。逐参判定：值参数（comptime，TYPE 槽非空）的
   约束暂缓；类型参数约束求值（双方均 check_type_eval，report=0——名字级
   错误由 P7 通道兜底防双报）后判定；F-bounded（约束引用形参名，§8.14
   P17）在形参绑定环境内求值（IWriter[W] 经 SUBSCRIPT 通道解析实例）。
   约束求值失败对齐 exec 报 evaluation failed；实参类型不可求值时静默剔除
   （既有通道/物化体已覆盖该错误）。失败实例体从 tops 原地剔除
   （2026-11-26 定稿：单一约束诊断，防 body 级联二次错误）。 */
static void check_generic_constraints(clux_sema_t *sema, vec_t *tops) {
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  vec_t *excluded = create_vec(allocator);
  for (size_t b = 0; b < vec_get_size(sema->instance_bodies); b++) {
    sema_instance_body_t *body =
        (sema_instance_body_t *)vec_get(sema->instance_bodies, b);
    node_t *inst_stmt = body->inst_stmt;
    if (!inst_stmt) {
      continue;
    }
    node_t *generics = sema_stmt_generics_node(body->stmt);
    vec_t *params = generics ? node_get_children(generics) : NULL;
    size_t count = params ? vec_get_size(params) : 0;
    if (count > vec_get_size(body->args)) {
      count = vec_get_size(body->args); /* 防御：收集对齐已保证等长 */
    }
    for (size_t idx = 0; idx < count; idx++) {
      node_t *param = (node_t *)vec_get(params, idx);
      if (!param || node_get_kind(param) != CLUX_NODE_GENERIC_PARAM) {
        continue; /* rest（参数包）非逐参约束形态 */
      }
      node_t *constraint = generic_param_node_get_constraint(param);
      if (!constraint || generic_param_node_get_type(param)) {
        continue; /* 无约束 / comptime 值参数约束暂缓 */
      }
      clux_type_t *req = NULL;
      if (check_constraint_refs_param(constraint, body->param_names)) {
        /* F-bounded（§8.14 P17）：约束引用形参名（IWriter[W]）——push
           临时绑定 scope，按实例实参把全部形参 define 为类型值后在同一
           环境求值约束（SUBSCRIPT 通道解析泛型 interface 实例），求值
           完毕 pop 回。 */
        clux_context_push_scope(ctx);
        for (size_t p = 0; p < count; p++) {
          node_t *pnode = (node_t *)vec_get(params, p);
          if (!pnode || node_get_kind(pnode) != CLUX_NODE_GENERIC_PARAM) {
            continue;
          }
          clux_type_t *arg =
              check_type_eval(sema, (node_t *)vec_get(body->args, p), 0);
          check_define_type_name(
              sema, generic_param_node_get_name(pnode), arg, 0);
        }
        req = check_type_eval(sema, constraint, 0);
        clux_context_pop_scope(ctx);
      } else {
        req = check_type_eval(sema, constraint, 0);
      }
      if (!req) {
        clux_context_diag(ctx,
                          CLUX_DIAG_ERROR,
                          node_get_location(constraint),
                          "generic constraint evaluation failed");
        vec_push(excluded, inst_stmt);
        break;
      }
      clux_type_t *actual =
          check_type_eval(sema, (node_t *)vec_get(body->args, idx), 0);
      if (!actual) {
        vec_push(excluded, inst_stmt);
        break; /* 实参类型不可求值：错误已由使用点/物化体通道报告 */
      }
      if (check_constraint_satisfied(
              sema, actual, req, node_get_location(constraint))) {
        vec_push(excluded, inst_stmt);
        break;
      }
    }
  }
  if (vec_get_size(excluded) > 0) {
    size_t out = 0;
    for (size_t idx = 0; idx < vec_get_size(tops); idx++) {
      node_t *stmt = (node_t *)vec_get(tops, idx);
      int drop = 0;
      for (size_t e = 0; e < vec_get_size(excluded); e++) {
        if (stmt == vec_get(excluded, e)) {
          drop = 1;
          break;
        }
      }
      if (!drop) {
        vec_set(tops, out++, stmt);
      }
    }
    vec_resize(tops, out);
  }
  delete_vec(&excluded);
}

int check1_run(clux_sema_t *sema, node_t *tree) {
  if (!sema || !sema->ctx || !tree ||
      node_get_kind(tree) != CLUX_NODE_PROGRAM) {
    return -1;
  }
  /* current scope 须为 module scope（管线入口 pipeline_onion_run 已建 "main"
     模块并 set_current_module）。检查域 = phase_a 交付的固化树顶层：
     §8.7 P11 物化语义在 T4 后换形态——物化实例体拼接 prog 尾后随树
     深克隆固化，当普通声明走同一套 register/函数体/方法体循环（已在
     tops 内）；instance_bodies（T12 修④，phase_a 登记）仅供 §8.9 P12
     约束判定 + 失败实例体剔除，此处不追加（防双计）。 */
  allocator_t *allocator = clux_context_get_allocator(sema->ctx);
  vec_t *tops = create_vec(allocator);
  size_t count = program_node_get_stmt_count(tree);
  for (size_t idx = 0; idx < count; idx++) {
    vec_push(tops, program_node_get_stmt(tree, idx));
  }
  count = vec_get_size(tops);
  for (size_t idx = 0; idx < count; idx++) {
    check_module_register(sema, vec_get(tops, idx));
  }
  /* §8.9 P12 约束检查（register 后：interface/struct 类型均已入库）：
     失败实例体从 tops 剔除，后续函数体/方法体/var 循环不再遍历。 */
  check_generic_constraints(sema, tops);
  count = vec_get_size(tops);
  for (size_t idx = 0; idx < count; idx++) {
    node_t *stmt = vec_get(tops, idx);
    if (!stmt || node_get_kind(stmt) != CLUX_NODE_STMT_FUNC) {
      continue;
    }
    node_t *decl = stmt_func_node_get_func_decl(stmt);
    /* L 批：无体 func = 前向声明——签名已由 register 循环登记，体内
       检查随定义到达。 */
    if (decl && !func_decl_node_get_generics(decl) &&
        func_decl_node_get_body(decl)) {
      check_func_decl(sema, decl);
    }
  }
  /* struct 方法体纳入检查通道（与模块级函数体同等待遇）：方法签名已于
     register 循环安装三表（check_struct_install_methods），这里逐个非
     泛型方法走 check_func_decl（帧 + 语句检查 + DFA）；泛型方法随实例
     化通道。方法名归三表（不裸 define），check_func_decl 只登记形参，
     不产生重复登记。class 方法体同构（#418：STMT_CLASS 的
     CLASS_MEMBER 包装内 STMT_FUNC，含 ②d 合成四钩子）。 */
  for (size_t idx = 0; idx < count; idx++) {
    node_t *stmt = vec_get(tops, idx);
    if (!stmt || (node_get_kind(stmt) != CLUX_NODE_STMT_STRUCT &&
                  node_get_kind(stmt) != CLUX_NODE_STMT_CLASS)) {
      continue;
    }
    if (node_get_kind(stmt) == CLUX_NODE_STMT_CLASS) {
      node_t *cdecl = stmt_class_node_get_class_decl(stmt);
      node_t *cbody = cdecl ? class_decl_node_get_body(cdecl) : NULL;
      if (!cbody) {
        continue;
      }
      /* #418：方法体检查期间设置 current_class_type——类内访问私有成员
         （self.x）经可见性门留缝放行（#412 语义：类外才判 private）；
         名字在 register 循环已 define，按名反查类型。检查完恢复 NULL。 */
      node_t *cname = class_decl_node_get_name(cdecl);
      char *class_name =
          cname ? location_get(node_get_location(cname),
                               clux_context_get_allocator(sema->ctx))
                : NULL;
      clux_type_t *saved_class_type = sema->current_class_type;
      sema->current_class_type =
          class_name ? check_type_find(sema, class_name) : NULL;
      if (class_name) {
        allocator_free(clux_context_get_allocator(sema->ctx),
                       (void **)&class_name);
      }
      size_t mcount = class_members_node_get_member_count(cbody);
      for (size_t midx = 0; midx < mcount; midx++) {
        node_t *wrapper = class_members_node_get_member(cbody, midx);
        node_t *member = wrapper ? class_member_node_get_member(wrapper) : NULL;
        if (!member || node_get_kind(member) != CLUX_NODE_STMT_FUNC) {
          continue;
        }
        node_t *func_decl = stmt_func_node_get_func_decl(member);
        if (func_decl && !func_decl_node_get_generics(func_decl)) {
          check_func_decl(sema, func_decl);
        }
      }
      sema->current_class_type = saved_class_type;
      continue;
    }
    node_t *decl = stmt_struct_node_get_struct_decl(stmt);
    node_t *body = decl ? struct_decl_node_get_body(decl) : NULL;
    if (!body) {
      continue;
    }
    vec_t *members = node_get_children(body);
    for (size_t midx = 0; midx < vec_get_size(members); midx++) {
      node_t *member = vec_get(members, midx);
      if (!member || node_get_kind(member) != CLUX_NODE_STMT_FUNC) {
        continue;
      }
      node_t *func_decl = stmt_func_node_get_func_decl(member);
      if (func_decl && !func_decl_node_get_generics(func_decl)) {
        check_func_decl(sema, func_decl);
      }
    }
  }
  /* comptime 常量影子安装（T12 修③消费点限制）：comptime var 定义已由
     phase_a 摘除、真值走折叠通道，此处按 const_defs 把名字以物化类型
     shadow 安装进 scope——模块级 var 初始化器中 K.& 的操作数可解析
     定型（ref 产 *T 记入 type_results）。安装时点即消费点限制本体：
     函数/方法体在上方已检查完，体内 K.& 查无此名 → "undefined name"
     （comptime 指针不允许运行期消费，用户裁决 2026-12-01）。 */
  {
    clux_scope_t *scope = clux_context_get_scope(sema->ctx);
    for (size_t cidx = 0; cidx < vec_get_size(sema->const_defs); cidx++) {
      sema_const_def_t *def =
          (sema_const_def_t *)vec_get(sema->const_defs, cidx);
      if (!def->name || clux_scope_defined_here(scope, def->name)) {
        continue; /* 普通同名 var 已注册（阴影合法）：不覆盖 */
      }
      clux_type_t *type =
          def->value.kind == SEMA_CONST_BOOL
              ? clux_context_builtin_type(sema->ctx, CLUX_TYPE_BOOL)
              : (def->value.type_name
                     ? check_type_find(sema, def->value.type_name)
                     : NULL);
      if (!type) {
        continue; /* 类型不可解析：引用点按 undefined name 兜底 */
      }
      clux_context_create_value(sema->ctx, type, 0, def->name, NULL);
    }
  }
  /* 模块级 var 值检查（C 常量初始化器规则，§8.15 单遍收窄）：初值必须
     是编译期可知表达式（字面量 / comptime 常量 / 函数名地址常量 / 聚合
     构造的递归组合），引用普通模块 var（值形态）与函数调用等运行期求
     值形态一律拒绝。".&" 取址是地址常量不读操作数的值，但收窄为单遍
     源码序：操作数须为在前已就绪名字（comptime 常量 / 已定型 var /
     函数签名）——var a = b.&; var b = 1; 中 b 未声明即报 "undefined
     name"，补 var b: i32; 声明后通过（带标注声明即定型，a 单遍演算
     回填 *i32）。互引用/无标注自引用（类型无穷回归不可解）同报
     undefined name；带标注自引用 var a: *i32 = a.&; 合法。comptime
     var 跳过（初值合法性由 walk 期 CTFE 通道独占校验，防双报）。违规
     者报 ERROR 后跳过定型（占位留 error，防下游连锁假诊断）。 */
  for (size_t idx = 0; idx < count; idx++) {
    node_t *stmt = vec_get(tops, idx);
    if (!stmt || node_get_kind(stmt) != CLUX_NODE_STMT_VAR ||
        stmt_var_node_get_comptime(stmt)) {
      continue;
    }
    node_t *value_node = stmt_var_node_get_value(stmt);
    if (!value_node) {
      continue;
    }
    if (!check_modvar_init_is_const(sema, value_node)) {
      char *name = check_name_of(allocator, stmt_var_node_get_name(stmt));
      clux_context_diag(sema->ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(value_node),
                        "initializer of module-level var '%s' is not a "
                        "compile-time constant",
                        name ? name : "<unknown>");
      allocator_free(allocator, (void **)&name);
      continue;
    }
    if (!check_modvar_addr_operands_ready(sema, value_node)) {
      continue;
    }
    check_modvar_resolve(sema, stmt);
  }
  delete_vec(&tops); /* 只借原树/物化体指针，释放外壳 */
  return 0;
}

/* T1.4（US202612090001 §2.9）：check-1 从 phase_a 内部调用出列为管线
   第 2 表位 typecheck 层（T5 编排遗留形态解除）。调用点位等价平移：
   固化树产出（phase_a ⑥）之后、mount 挂载之前——mount 的 var 显式
   化/TYPE 槽回填读 check-1 的 type_results（按节点指针记录），故两者
   必须同层保持「check-1 → mount」执行序与旧直调逐字同序（批2 拆层时
   mount 随 solidify 归位再分离，§2.6 映射表）。identity 复合层：树
   本体不变（mount 原位改写），mount 产块经 pass_arena_facade 落进
   本层 work arena，由薄壳 absorb 并入前一 arena。失败路径不逐节点
   销毁——固化树归 pass arena，由薄壳层销毁接管；诊断已收集即失败
   （check-1 全收集不 fast-fail，此处汇总判定）。 */
node_t *pass_typecheck(pipe_ctx_t *ctx, node_t *tree) {
  if (!ctx || !tree) {
    return NULL;
  }
  if (check1_run(ctx->sema, tree) != 0 ||
      clux_context_diag_has_error(ctx->engine)) {
    return NULL;
  }
  if (phase_a_mount_ids(ctx, tree) != 0) {
    return NULL;
  }
  return tree;
}

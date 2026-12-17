#include "exec/exec.h"
#include "core/location.h"
#include "engine/context.h"
#include "engine/error.h"
#include "engine/interface.h"
#include "engine/value.h"
#include "exec/stmt.h"
#include "parser/node.h"
#include "exec/literal.h"
#include "exec/expr.h"
#include "exec/call.h"

typedef clux_value_t *(*exec_fn_t)(clux_context_t *ctx, node_t *node);
static exec_fn_t g_exec_callbacks[CLUX_NODE_KIND_MAX] = {
    /*CLUX_NODE_SYMBOL*/ NULL,
    /*CLUX_NODE_PROGRAM*/ NULL,
    /*CLUX_NODE_LITERAL_UNDEFINED*/ NULL,
    /*CLUX_NODE_LITERAL_STRING*/ exec_literal_string,
    /*CLUX_NODE_LITERAL_CHARACTER*/ exec_literal_charactor,
    /*CLUX_NODE_LITERAL_NUMERIC*/ exec_literal_numeric,
    /*CLUX_NODE_LITERAL_BOOLEAN*/ exec_literal_boolean,
    /*CLUX_NODE_LITERAL_IDENTIFIER*/ exec_literal_identifier,
    /*CLUX_NODE_SOURCE_TEXT*/ NULL,
    /*CLUX_NODE_EXPR_ASSIGN*/ exec_expr_assign,
    /*CLUX_NODE_EXPR_TERNARY*/ exec_expr_ternary,
    /*CLUX_NODE_EXPR_BINARY*/ exec_expr_binary,
    /*CLUX_NODE_EXPR_PTR_MEMBER*/ exec_expr_binary,
    /*CLUX_NODE_EXPR_SUBSCRIPT*/ exec_expr_subscript,
    /*CLUX_NODE_EXPR_SLICE*/ exec_expr_slice,
    /*CLUX_NODE_EXPR_REST*/ NULL,
    /*CLUX_NODE_EXPR_CALL*/ exec_expr_call,
    /*CLUX_NODE_EXPR_BUILTIN*/ exec_expr_builtin,
    /*CLUX_NODE_EXPR_CONSTRUCT*/ exec_expr_construct,
    /*CLUX_NODE_EXPR_CONSTRUCT_FIELD*/ NULL,
    /*CLUX_NODE_EXPR_GROUP*/ exec_expr_group,
    /*CLUX_NODE_EXPR_TUPLE*/ exec_expr_tuple,
    /*CLUX_NODE_EXPR_FUNC_TYPE*/ exec_expr_func_type,
    /*CLUX_NODE_EXPR_FUNC_DECL*/ exec_expr_func_decl,
    /*CLUX_NODE_FUNC_CAPTURES*/ NULL,
    /*CLUX_NODE_FUNC_CAPTURE*/ NULL,
    /*CLUX_NODE_FUNC_PARAMS*/ NULL,
    /*CLUX_NODE_FUNC_PARAM*/ NULL,
    /*CLUX_NODE_EXPR_UNION*/ exec_expr_union,
    /*CLUX_NODE_EXPR_ENUM_DECL*/ exec_expr_enum_decl,
    /*CLUX_NODE_EXPR_STRUCT_DECL*/ exec_expr_struct_decl,
    /*CLUX_NODE_EXPR_CLASS_DECL*/ NULL,
    /*CLUX_NODE_EXPR_BITFIELD_DECL*/ exec_expr_bitfield_decl,
    /*CLUX_NODE_EXPR_INTERFACE_DECL*/ exec_expr_interface_decl,
    /*CLUX_NODE_INTERFACE_MEMBERS*/ NULL,
    /*CLUX_NODE_STRUCT_MEMBERS*/ NULL,
    /*CLUX_NODE_STRUCT_EMBED*/ NULL,
    /*CLUX_NODE_CLASS_MEMBERS*/ NULL,
    /*CLUX_NODE_CLASS_MEMBER*/ NULL,
    /*CLUX_NODE_IMPLEMENTS*/ NULL,
    /*CLUX_NODE_ENUM_VARIANT*/ NULL,
    /*CLUX_NODE_ENUM_VARIANTS*/ NULL,
    /*CLUX_NODE_FIELD*/ NULL,
    /*CLUX_NODE_FIELDS*/ NULL,
    /*CLUX_NODE_BITFIELD_FIELD*/ NULL,
    /*CLUX_NODE_BITFIELD_FIELDS*/ NULL,
    /*CLUX_NODE_GENERIC_PARAMS*/ NULL,
    /*CLUX_NODE_GENERIC_PARAM*/ NULL,
    /*CLUX_NODE_STMT_BLOCK*/ exec_stmt_block,
    /*CLUX_NODE_STMT_EXPR*/ exec_stmt_expr,
    /*CLUX_NODE_STMT_RETURN*/ exec_stmt_return,
    /*CLUX_NODE_STMT_EMPTY*/ exec_stmt_empty,
    /*CLUX_NODE_STMT_BREAK*/ exec_stmt_break,
    /*CLUX_NODE_STMT_CONTINUE*/ exec_stmt_continue,
    /*CLUX_NODE_STMT_DEFER*/ exec_stmt_defer,
    /*CLUX_NODE_STMT_IF*/ exec_stmt_if,
    /*CLUX_NODE_STMT_COMPTIME_IF*/ exec_stmt_if,
    /*CLUX_NODE_STMT_WHILE*/ exec_stmt_while,
    /*CLUX_NODE_STMT_FOR*/ exec_stmt_for,
    /*CLUX_NODE_STMT_FOREACH*/ exec_stmt_foreach,
    /*CLUX_NODE_STMT_COMPTIME_FOREACH*/ exec_stmt_foreach,
    /*CLUX_NODE_STMT_DO_WHILE*/ exec_stmt_do_while,
    /*CLUX_NODE_STMT_SWITCH*/ exec_stmt_switch,
    /*CLUX_NODE_SWITCH_BRANCHES*/ NULL,
    /*CLUX_NODE_SWITCH_BRANCH*/ NULL,
    /*CLUX_NODE_SWITCH_PATTERNS*/ NULL,
    /*CLUX_NODE_DECORATOR*/ NULL,
    /*CLUX_NODE_STMT_FUNC*/ exec_stmt_func,
    /*CLUX_NODE_STMT_VAR*/ exec_stmt_var,
    /*CLUX_NODE_STMT_TYPE*/ exec_stmt_type,
    /*CLUX_NODE_STMT_ENUM*/ exec_stmt_enum,
    /*CLUX_NODE_STMT_UNION*/ exec_stmt_union,
    /*CLUX_NODE_STMT_STRUCT*/ exec_stmt_struct,
    /*CLUX_NODE_STMT_CLASS*/ exec_stmt_class,
    /*CLUX_NODE_STMT_BITFIELD*/ exec_stmt_bitfield,
    /*CLUX_NODE_STMT_TEST*/ NULL,
    /*CLUX_NODE_STMT_IMPORT*/ NULL,
    /*CLUX_NODE_STMT_REEXPORT*/ NULL,
    /*CLUX_NODE_STMT_EXTERN_LIB*/ NULL,
    /*CLUX_NODE_STMT_EXTERN_CFUNC*/ NULL,
    /*CLUX_NODE_STMT_EXTERN_VAR*/ NULL,
    /*CLUX_NODE_STMT_STATIC_ASSERT*/ exec_stmt_static_assert,
    /*CLUX_NODE_STMT_ASSERT*/ exec_stmt_assert,
    /*CLUX_NODE_STMT_INTERFACE*/ exec_stmt_interface,
    /*CLUX_NODE_STMT_DISCARD*/
    NULL, /* sema 输出期合成（US202612170002 T2.2），晚于 exec-1 求值 */
};

static const char *node_kind_name(node_kind_t kind) {
  switch (kind) {
  case CLUX_NODE_SYMBOL:
    return "SYMBOL";
  case CLUX_NODE_PROGRAM:
    return "PROGRAM";
  case CLUX_NODE_LITERAL_UNDEFINED:
    return "LITERAL_UNDEFINED";
  case CLUX_NODE_LITERAL_STRING:
    return "LITERAL_STRING";
  case CLUX_NODE_LITERAL_CHARACTER:
    return "LITERAL_CHARACTER";
  case CLUX_NODE_LITERAL_NUMERIC:
    return "LITERAL_NUMERIC";
  case CLUX_NODE_LITERAL_BOOLEAN:
    return "LITERAL_BOOLEAN";
  case CLUX_NODE_LITERAL_IDENTIFIER:
    return "LITERAL_IDENTIFIER";
  case CLUX_NODE_SOURCE_TEXT:
    return "SOURCE_TEXT";
  case CLUX_NODE_EXPR_ASSIGN:
    return "EXPR_ASSIGN";
  case CLUX_NODE_EXPR_TERNARY:
    return "EXPR_TERNARY";
  case CLUX_NODE_EXPR_BINARY:
    return "EXPR_BINARY";
  case CLUX_NODE_EXPR_PTR_MEMBER:
    return "EXPR_PTR_MEMBER";
  case CLUX_NODE_EXPR_SUBSCRIPT:
    return "EXPR_SUBSCRIPT";
  case CLUX_NODE_EXPR_SLICE:
    return "EXPR_SLICE";
  case CLUX_NODE_EXPR_REST:
    return "EXPR_REST";
  case CLUX_NODE_EXPR_CALL:
    return "EXPR_CALL";
  case CLUX_NODE_EXPR_BUILTIN:
    return "EXPR_BUILTIN";
  case CLUX_NODE_EXPR_CONSTRUCT:
    return "EXPR_CONSTRUCT";
  case CLUX_NODE_EXPR_CONSTRUCT_FIELD:
    return "EXPR_CONSTRUCT_FIELD";
  case CLUX_NODE_EXPR_GROUP:
    return "EXPR_GROUP";
  case CLUX_NODE_EXPR_TUPLE:
    return "EXPR_TUPLE";
  case CLUX_NODE_EXPR_FUNC_TYPE:
    return "EXPR_FUNC_TYPE";
  case CLUX_NODE_EXPR_FUNC_DECL:
    return "EXPR_FUNC_DECL";
  case CLUX_NODE_FUNC_CAPTURES:
    return "FUNC_CAPTURES";
  case CLUX_NODE_FUNC_CAPTURE:
    return "FUNC_CAPTURE";
  case CLUX_NODE_FUNC_PARAMS:
    return "FUNC_PARAMS";
  case CLUX_NODE_FUNC_PARAM:
    return "FUNC_PARAM";
  case CLUX_NODE_EXPR_UNION:
    return "EXPR_UNION";
  case CLUX_NODE_EXPR_ENUM_DECL:
    return "EXPR_ENUM_DECL";
  case CLUX_NODE_EXPR_STRUCT_DECL:
    return "EXPR_STRUCT_DECL";
  case CLUX_NODE_EXPR_BITFIELD_DECL:
    return "EXPR_BITFIELD_DECL";
  case CLUX_NODE_EXPR_INTERFACE_DECL:
    return "EXPR_INTERFACE_DECL";
  case CLUX_NODE_INTERFACE_MEMBERS:
    return "INTERFACE_MEMBERS";
  case CLUX_NODE_STRUCT_MEMBERS:
    return "STRUCT_MEMBERS";
  case CLUX_NODE_STRUCT_EMBED:
    return "STRUCT_EMBED";
  case CLUX_NODE_IMPLEMENTS:
    return "IMPLEMENTS";
  case CLUX_NODE_ENUM_VARIANT:
    return "ENUM_VARIANT";
  case CLUX_NODE_ENUM_VARIANTS:
    return "ENUM_VARIANTS";
  case CLUX_NODE_FIELD:
    return "FIELD";
  case CLUX_NODE_FIELDS:
    return "FIELDS";
  case CLUX_NODE_BITFIELD_FIELD:
    return "BITFIELD_FIELD";
  case CLUX_NODE_BITFIELD_FIELDS:
    return "BITFIELD_FIELDS";
  case CLUX_NODE_GENERIC_PARAMS:
    return "GENERIC_PARAMS";
  case CLUX_NODE_GENERIC_PARAM:
    return "GENERIC_PARAM";
  case CLUX_NODE_STMT_BLOCK:
    return "STMT_BLOCK";
  case CLUX_NODE_STMT_EXPR:
    return "STMT_EXPR";
  case CLUX_NODE_STMT_RETURN:
    return "STMT_RETURN";
  case CLUX_NODE_STMT_EMPTY:
    return "STMT_EMPTY";
  case CLUX_NODE_STMT_BREAK:
    return "STMT_BREAK";
  case CLUX_NODE_STMT_CONTINUE:
    return "STMT_CONTINUE";
  case CLUX_NODE_STMT_DEFER:
    return "STMT_DEFER";
  case CLUX_NODE_STMT_IF:
    return "STMT_IF";
  case CLUX_NODE_STMT_COMPTIME_IF:
    return "STMT_COMPTIME_IF";
  case CLUX_NODE_STMT_WHILE:
    return "STMT_WHILE";
  case CLUX_NODE_STMT_FOR:
    return "STMT_FOR";
  case CLUX_NODE_STMT_FOREACH:
    return "STMT_FOREACH";
  case CLUX_NODE_STMT_COMPTIME_FOREACH:
    return "STMT_COMPTIME_FOREACH";
  case CLUX_NODE_STMT_DO_WHILE:
    return "STMT_DO_WHILE";
  case CLUX_NODE_STMT_SWITCH:
    return "STMT_SWITCH";
  case CLUX_NODE_SWITCH_BRANCHES:
    return "SWITCH_BRANCHES";
  case CLUX_NODE_SWITCH_BRANCH:
    return "SWITCH_BRANCH";
  case CLUX_NODE_SWITCH_PATTERNS:
    return "SWITCH_PATTERNS";
  case CLUX_NODE_DECORATOR:
    return "DECORATOR";
  case CLUX_NODE_STMT_FUNC:
    return "STMT_FUNC";
  case CLUX_NODE_STMT_VAR:
    return "STMT_VAR";
  case CLUX_NODE_STMT_TYPE:
    return "STMT_TYPE";
  case CLUX_NODE_STMT_ENUM:
    return "STMT_ENUM";
  case CLUX_NODE_STMT_UNION:
    return "STMT_UNION";
  case CLUX_NODE_STMT_STRUCT:
    return "STMT_STRUCT";
  case CLUX_NODE_STMT_BITFIELD:
    return "STMT_BITFIELD";
  case CLUX_NODE_STMT_TEST:
    return "STMT_TEST";
  case CLUX_NODE_STMT_IMPORT:
    return "STMT_IMPORT";
  case CLUX_NODE_STMT_REEXPORT:
    return "STMT_REEXPORT";
  case CLUX_NODE_STMT_EXTERN_LIB:
    return "STMT_EXTERN_LIB";
  case CLUX_NODE_STMT_EXTERN_CFUNC:
    return "STMT_EXTERN_CFUNC";
  case CLUX_NODE_STMT_EXTERN_VAR:
    return "STMT_EXTERN_VAR";
  case CLUX_NODE_STMT_STATIC_ASSERT:
    return "STMT_STATIC_ASSERT";
  case CLUX_NODE_STMT_ASSERT:
    return "STMT_ASSERT";
  case CLUX_NODE_STMT_INTERFACE:
    return "STMT_INTERFACE";
  case CLUX_NODE_STMT_DISCARD:
    return "STMT_DISCARD";
  default:
    return "<unknown>";
  }
}

clux_value_t *exec_node(clux_context_t *ctx, node_t *node) {
  if (!node) {
    return clux_context_create_error_message(
        ctx, NULL, "execution requires a node");
  }
  node_kind_t kind = node_get_kind(node);
  if (g_exec_callbacks[kind] == NULL) {
    const location_t *loc = node_get_location(node);
    return clux_context_create_error_message(ctx,
                                             (location_t *)loc,
                                             "unsupported node kind: %s",
                                             node_kind_name(kind));
  }
  return g_exec_callbacks[kind](ctx, node);
}

/* 分派表槽位探测（US202612160001 T2.4 验收③）：模块级语句槽位保持
   NULL 是设计决定——exec 是 CTFE 函数级工具，模块级语句（import/
   reexport）进入 exec 前已被编排层消解，本 story 不新增分派。 */
int exec_node_has_handler(node_kind_t kind) {
  return kind < CLUX_NODE_KIND_MAX && g_exec_callbacks[kind] != NULL;
}

/* 操作数求值统一通道（exec 的消费点）：error 优先传播，shadow 拒绝
   （shadow 只存在于 sema 的影子执行与块提升的类型推断），TDZ 消费校验
   （声明后未经首次赋值，报 use of a value before initialization）。
   shadow 模式（块提升的无标注 var 类型推断）下：shadow 是正常货币原样
   放行；TDZ 读取按变量类型产 shadow——推断只看类型，真实读取与初始化
   检查留待执行期。 */
static clux_value_t *
exec_operand_ex(clux_context_t *ctx, node_t *node, int allow_tdz) {
  clux_value_t *value = exec_node(ctx, node);
  if (!value) {
    /* 无值（如空块）：原样上抛，唯一合法消费点是调用帧边界。 */
    return value;
  }
  if (clux_value_is_error(value)) {
    return value;
  }
  if (clux_context_is_shadow_mode(ctx)) {
    if (clux_value_is_tdz(value)) {
      return clux_context_create_shadow_value(ctx, clux_value_get_type(value));
    }
    return value;
  }
  if (clux_value_is_shadow(value)) {
    return clux_context_create_error_message(
        ctx,
        node_get_location(node),
        "shadow value is not allowed in execution");
  }
  if (allow_tdz && clux_value_is_tdz(value)) {
    /* §3.15.5a 调用点豁免（运行期面）：静态三层规则保证唯一存活到
       执行期的 TDZ 取址是退化钩子构造通道（.& 首实参），取址即授权
       到位构造。钩子经指针写穿存储，无名字赋值通道可清标志——随
       取址清除 TDZ，后续按名读取不再被运行期拒绝。 */
    clux_value_set_tdz(value, false);
    return value;
  }
  return clux_context_consume_value(ctx, value, node_get_location(node));
}

clux_value_t *exec_operand(clux_context_t *ctx, node_t *node) {
  return exec_operand_ex(ctx, node, 0);
}

clux_value_t *exec_operand_ref(clux_context_t *ctx, node_t *node) {
  return exec_operand_ex(ctx, node, 1);
}

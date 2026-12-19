/* validate.c——cbe 入口常驻趟（#529 架构件批）。cbe 消费的应是
   sema 产物中"C 可达子集"：入口趟先做 test 块擦除（擦除通道首个
   落地场景——顶层 STMT_TEST 丢弃，program_t 本体保持只读），再对
   全树做冻结 kind 白名单校验，超范围构造提前报错（英文通道），
   不等 transform 走到才拒绝（用户裁决 2026-12-12：白名单常驻，
   未来加特性非必要不允许修改）。零足迹残留（interface/comptime/
   泛型原式——transform 现行跳过分支同判据）走登记在册的豁免
   通道：整子树跳过不校验，待后续迁移到擦除通道后收紧。 */
#include "cbe/transform_internal.h"
#include "parser/node_func_decl.h"
#include "parser/node_stmt_extern_cfunc.h"
#include "parser/node_stmt_extern_var.h"
#include "parser/node_stmt_func.h"
#include "parser/node_stmt_var.h"

/* 冻结白名单（#529 裁决：常驻校验，非必要不修改）。收录标准 =
   今日 transform/printer 已消费的 C 可达节点族 + 语句/表达式
   机器的容器节点；豁免通道外的 kind 一律提前报错。 */
static bool va_kind_allowed(node_kind_t kind) {
  switch (kind) {
  /* 文本叶与字面量族 */
  case CLUX_NODE_SYMBOL:
  case CLUX_NODE_LITERAL_UNDEFINED:
  case CLUX_NODE_LITERAL_STRING:
  case CLUX_NODE_LITERAL_CHARACTER:
  case CLUX_NODE_LITERAL_NUMERIC:
  case CLUX_NODE_LITERAL_BOOLEAN:
  case CLUX_NODE_LITERAL_IDENTIFIER:
  /* 表达式 */
  case CLUX_NODE_EXPR_ASSIGN:
  case CLUX_NODE_EXPR_TERNARY:
  case CLUX_NODE_EXPR_BINARY:
  case CLUX_NODE_EXPR_PTR_MEMBER: /* 批 31：指针接收者成员访问专用节点 */
  case CLUX_NODE_EXPR_SUBSCRIPT:
  case CLUX_NODE_EXPR_SLICE:
  case CLUX_NODE_EXPR_CALL:
  case CLUX_NODE_EXPR_BUILTIN:
  case CLUX_NODE_EXPR_CONSTRUCT:
  case CLUX_NODE_EXPR_CONSTRUCT_FIELD:
  case CLUX_NODE_EXPR_GROUP:
  case CLUX_NODE_EXPR_FUNC_TYPE:
  case CLUX_NODE_EXPR_FUNC_DECL:
  /* 类型声明聚合机器 */
  case CLUX_NODE_EXPR_UNION:
  case CLUX_NODE_EXPR_ENUM_DECL:
  case CLUX_NODE_ENUM_VARIANT:
  case CLUX_NODE_ENUM_VARIANTS:
  case CLUX_NODE_EXPR_STRUCT_DECL:
  case CLUX_NODE_STRUCT_MEMBERS:
  case CLUX_NODE_STRUCT_EMBED:
  case CLUX_NODE_FIELD:
  case CLUX_NODE_FIELDS:
  /* implements 列表：transform 跳过该槽（约束检查归 sema），
     非泛型 struct/class 携带 implements 时 C 输出零足迹。 */
  case CLUX_NODE_IMPLEMENTS:
  /* US202612190001 D2（delta-spec 5.31 规则 3 态 b）：decorator 放行
     进 transform——func/方法面由 transform func 防御位产出专用诊断
     （语义化拒绝）；var 面出树零 DECORATOR（decorate 层全消费），
     白名单自然通过零触发；类型/字段面装饰器由 transform 既有防御位
     拒绝，拦截语义不变。白名单本身仍是冻结 kind 集合（#529 不变式，
     零条件逻辑）。 */
  case CLUX_NODE_DECORATOR:
  /* 函数机器 */
  case CLUX_NODE_FUNC_CAPTURES:
  case CLUX_NODE_FUNC_CAPTURE:
  case CLUX_NODE_FUNC_PARAMS:
  case CLUX_NODE_FUNC_PARAM:
  /* 语句（函数体域） */
  case CLUX_NODE_STMT_BLOCK:
  case CLUX_NODE_STMT_EXPR:
  /* US202612170002 T2.2：丢弃语句（sema 输出期自 `_ = e` 转写合成），
     printer 渲染 `(void)(e);`——子节点为任意已收录表达式。 */
  case CLUX_NODE_STMT_DISCARD:
  case CLUX_NODE_STMT_RETURN:
  case CLUX_NODE_STMT_EMPTY:
  case CLUX_NODE_STMT_BREAK:
  case CLUX_NODE_STMT_CONTINUE:
  case CLUX_NODE_STMT_IF:
  case CLUX_NODE_STMT_WHILE:
  case CLUX_NODE_STMT_FOR:
  case CLUX_NODE_STMT_DO_WHILE:
  case CLUX_NODE_STMT_VAR:
  case CLUX_NODE_STMT_SWITCH:
  case CLUX_NODE_SWITCH_BRANCHES:
  case CLUX_NODE_SWITCH_BRANCH:
  case CLUX_NODE_SWITCH_PATTERNS:
  /* 顶层声明 */
  case CLUX_NODE_STMT_FUNC:
  case CLUX_NODE_STMT_STRUCT:
  case CLUX_NODE_STMT_UNION:
  case CLUX_NODE_STMT_ENUM:
  case CLUX_NODE_STMT_TYPE:
  /* #520：位域声明族（STMT_BITFIELD → DECL → FIELDS → FIELD）。 */
  case CLUX_NODE_STMT_BITFIELD:
  case CLUX_NODE_EXPR_BITFIELD_DECL:
  case CLUX_NODE_BITFIELD_FIELDS:
  case CLUX_NODE_BITFIELD_FIELD:
  /* US202612160001 T3.3：import 语句——transform 主循环零 C body
     足迹，printer 按 §5.25 规则 1a 镜像翻译为 include（子节点
     alias=LITERAL_IDENTIFIER / path=LITERAL_STRING 均已收录）。 */
  case CLUX_NODE_STMT_IMPORT:
  /* US202612170002 T1.2：extern 三声明——原型/声明由 printer 渲染进
     声明方 .c 声明区（extern lib 纯 clux 侧登记零渲染）。子节点均为
     已收录 kind：export 标志=SYMBOL、lib/name=LITERAL_IDENTIFIER、
     path=LITERAL_STRING、形参表=FUNC_PARAMS 族、类型表达式族。
     `[export] extern`（getter 非 NULL）与块内 extern 由入口趟显式
     拒绝（见 va_fail_export_extern/va_fail_block_extern）。 */
  case CLUX_NODE_STMT_EXTERN_LIB:
  case CLUX_NODE_STMT_EXTERN_CFUNC:
  case CLUX_NODE_STMT_EXTERN_VAR:
  /* 同上：extern cfunc 形参表尾孤立 `...`（无子节点，parser_read_expr_rest
     孤立形态）——variadic 原型 `, ...` 渲染的数据来源。 */
  case CLUX_NODE_EXPR_REST:
    return true;
  default:
    return false;
  }
}

/* 白名单越界报错（英文，提前于 transform 的细粒度拒绝）。构造名
   复用 cbe_kind_desc（现存构造名通道，缓议面错误文本匹配依赖）。 */
static bool va_fail_outside(cbe_ctx_t *ctx, node_t *node) {
  clux_error_t *error = create_error(ctx->a,
                                     node ? node_get_location(node) : NULL,
                                     "construct '%s' is outside the frozen "
                                     "C-backend whitelist",
                                     cbe_kind_desc(node));
  if (error) {
    vec_push(ctx->errors, error);
  }
  return false;
}

/* `[export] extern` 拒绝（delta-spec §5.27 规则 8）：port 包形态的
   跨边界导出无 C 侧对应物，C 后端显式拒绝；普通（无 [export]）
   extern 不受影响（getter NULL 放行）。 */
static bool va_fail_export_extern(cbe_ctx_t *ctx, node_t *node) {
  clux_error_t *error = create_error(ctx->a,
                                     node ? node_get_location(node) : NULL,
                                     "export extern declarations are not "
                                     "supported by the C backend");
  if (error) {
    vec_push(ctx->errors, error);
  }
  return false;
}

/* 块内 extern 拒绝（T1.1 定夺）：parser 允许块内声明
   （parser_read_stmt 通用分派），C 后端只做模块级原型/声明渲染，
   块内形态显式拒绝（顶层限定，非白名单误伤）。 */
static bool va_fail_block_extern(cbe_ctx_t *ctx, node_t *node) {
  clux_error_t *error = create_error(ctx->a,
                                     node ? node_get_location(node) : NULL,
                                     "extern declarations are only supported "
                                     "at module scope in the C backend");
  if (error) {
    vec_push(ctx->errors, error);
  }
  return false;
}

/* 全树递归校验：豁免子树整体跳过；白名单 kind 递归 children
   （NULL 槽位跳过）；越界 kind 报错。depth 为顶层深度（顶层语句=1，
   随子节点递增）——块内 extern（深度 ≥2）在白名单命中前显式拒绝。 */
static bool va_walk(cbe_ctx_t *ctx, node_t *node, int depth) {
  node_kind_t kind = node_get_kind(node);
  if (depth > 1 && (kind == CLUX_NODE_STMT_EXTERN_LIB ||
                    kind == CLUX_NODE_STMT_EXTERN_CFUNC ||
                    kind == CLUX_NODE_STMT_EXTERN_VAR)) {
    /* 块内 export extern 优先报 export 文案（更精确归因）；普通块内
       extern 报块内文案。 */
    if ((kind == CLUX_NODE_STMT_EXTERN_CFUNC &&
         stmt_extern_cfunc_node_get_export(node)) ||
        (kind == CLUX_NODE_STMT_EXTERN_VAR &&
         stmt_extern_var_node_get_export(node))) {
      return va_fail_export_extern(ctx, node);
    }
    return va_fail_block_extern(ctx, node);
  }
  if (!va_kind_allowed(kind)) {
    return va_fail_outside(ctx, node);
  }
  vec_t *children = node_get_children(node);
  size_t count = vec_get_size(children);
  for (size_t i = 0; i < count; i++) {
    node_t *child = (node_t *)vec_get(children, i);
    if (child && !va_walk(ctx, child, depth + 1)) {
      return false;
    }
  }
  return true;
}

/* 顶层节点豁免/擦除判定（与 transform 主循环现行跳过分支同判据）。 */
static bool va_skip_top(cbe_ctx_t *ctx, node_t *stmt) {
  (void)ctx;
  switch (node_get_kind(stmt)) {
  case CLUX_NODE_STMT_INTERFACE:
    /* 约束位置实体（仅 T: I 槽消费），C 输出零足迹。 */
    return true;
  case CLUX_NODE_STMT_FUNC:
    /* comptime 函数（零运行期足迹）与泛型函数模板原式（实例已物化）。 */
    return stmt_func_node_get_comptime(stmt) ||
           func_decl_node_get_generics(stmt_func_node_get_func_decl(stmt));
  case CLUX_NODE_STMT_STRUCT:
  case CLUX_NODE_STMT_UNION:
    /* 泛型类型声明模板原式（solidify 已物化具体实例）。 */
    return tr_is_generic_type_decl(stmt);
  case CLUX_NODE_STMT_VAR:
    /* comptime var（值已在管线语义期消费，零 C 代码足迹）。 */
    return stmt_var_node_get_comptime(stmt);
  default:
    return false;
  }
}

/* 入口常驻趟：PROGRAM 校验 + 顶层视图构建（STMT_TEST 擦除，其余
   借用指针入 vec——容器不持有元素所有权，delete_vec 只释放自身，
   cbe_emit_program 两条退出路径负责释放）+ 冻结白名单校验。
   返回视图（失败 NULL，由调用方清理已建视图）。 */
vec_t *cbe_entry_trip(cbe_ctx_t *ctx, node_t *decls) {
  if (!ctx || !decls) {
    return NULL;
  }
  if (node_get_kind(decls) != CLUX_NODE_PROGRAM) {
    va_fail_outside(ctx, decls);
    return NULL;
  }
  vec_t *view = create_vec(ctx->a);
  if (!view) {
    return NULL;
  }
  vec_t *children = node_get_children(decls);
  size_t count = vec_get_size(children);
  for (size_t i = 0; i < count; i++) {
    node_t *stmt = (node_t *)vec_get(children, i);
    if (!stmt) {
      continue;
    }
    /* 擦除通道首个落地场景：test 块归 clux test 体系，C 输出整体
       无视——program_t 只读契约下不删本体，仅从视图丢弃。 */
    if (node_get_kind(stmt) == CLUX_NODE_STMT_TEST) {
      continue;
    }
    if (!vec_push(view, stmt)) {
      delete_vec(&view);
      return NULL;
    }
  }
  for (size_t i = 0; i < vec_get_size(view); i++) {
    node_t *stmt = (node_t *)vec_get(view, i);
    /* 顶层 `[export] extern` 拒绝先于豁免/白名单（export extern 非
       零足迹形态，va_skip_top 不覆盖 extern kind，此处即终判）。 */
    if (((node_get_kind(stmt) == CLUX_NODE_STMT_EXTERN_CFUNC &&
          stmt_extern_cfunc_node_get_export(stmt)) ||
         (node_get_kind(stmt) == CLUX_NODE_STMT_EXTERN_VAR &&
          stmt_extern_var_node_get_export(stmt)))) {
      va_fail_export_extern(ctx, stmt);
      delete_vec(&view);
      return NULL;
    }
    if (va_skip_top(ctx, stmt)) {
      continue; /* 登记在册的零足迹豁免：整子树跳过。 */
    }
    if (!va_walk(ctx, stmt, 1)) {
      delete_vec(&view);
      return NULL;
    }
  }
  return view;
}

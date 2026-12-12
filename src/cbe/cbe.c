/* cbe.c——C 后端输出入口（US202612100001 delta-design D1/D4）。
   编排：参数校验 → ctx 装配 → transform（program_t → C AST）→
   printer（C AST → C11 文本 + 落盘）。cbe 对 program_t 只读
   （const 契约），不分配、不修改；错误通道复用 clux_error_t
   （构造名+源位置+消息），归 cbe_result_t.errors 由调用方释放。 */
#include "cbe/cbe_internal.h"
#include "core/program.h"
#include <stdio.h>

/* ---- 共享错误工具（transform/printer 复用，D1 统一错误通道） ---- */

/* kind → 构造中文名（错误通道文案）。未收录 kind 走静态缓冲区
   "kind<N> 构造"（单次错误构造内短生命周期使用）。 */
const char *cbe_kind_desc(node_t *node) {
  switch (node_get_kind(node)) {
  case CLUX_NODE_LITERAL_UNDEFINED:
    return "undefined 字面量";
  case CLUX_NODE_LITERAL_CHARACTER:
    return "字符字面量";
  case CLUX_NODE_SOURCE_TEXT:
    return "源码片段";
  case CLUX_NODE_EXPR_TERNARY:
    return "三元表达式";
  case CLUX_NODE_EXPR_BINARY:
    return "二元表达式";
  case CLUX_NODE_EXPR_PTR_MEMBER:
    /* M2-7b 批 31：新代码报错文案一律英文。 */
    return "pointer member access";
  case CLUX_NODE_EXPR_SUBSCRIPT:
    return "下标表达式";
  case CLUX_NODE_EXPR_SLICE:
    return "切片表达式";
  case CLUX_NODE_EXPR_REST:
    return "rest 表达式";
  case CLUX_NODE_EXPR_BUILTIN:
    return "内建调用";
  case CLUX_NODE_EXPR_CONSTRUCT:
    return "构造表达式";
  case CLUX_NODE_EXPR_CONSTRUCT_FIELD:
    return "构造字段";
  case CLUX_NODE_EXPR_TUPLE:
    return "元组";
  case CLUX_NODE_EXPR_FUNC_TYPE:
    return "函数类型";
  case CLUX_NODE_EXPR_FUNC_DECL:
    return "函数声明表达式";
  case CLUX_NODE_EXPR_UNION:
    return "union 定义";
  case CLUX_NODE_EXPR_ENUM_DECL:
    return "枚举声明";
  case CLUX_NODE_EXPR_STRUCT_DECL:
    return "struct 声明";
  case CLUX_NODE_EXPR_CLASS_DECL:
    return "class 声明";
  case CLUX_NODE_STMT_DEFER:
    return "defer 语句";
  case CLUX_NODE_STMT_IF:
    return "if 语句";
  case CLUX_NODE_STMT_COMPTIME_IF:
    return "comptime if 语句";
  case CLUX_NODE_STMT_FOR:
    return "for 语句";
  case CLUX_NODE_STMT_FOREACH:
    return "foreach 语句";
  case CLUX_NODE_STMT_COMPTIME_FOREACH:
    return "comptime foreach 语句";
  case CLUX_NODE_STMT_DO_WHILE:
    return "do-while 语句";
  case CLUX_NODE_STMT_SWITCH:
    return "switch 语句";
  case CLUX_NODE_STMT_FUNC:
    return "函数语句";
  case CLUX_NODE_STMT_VAR:
    return "变量定义语句";
  case CLUX_NODE_STMT_TYPE:
    return "类型别名语句";
  case CLUX_NODE_STMT_ENUM:
    return "枚举语句";
  case CLUX_NODE_STMT_UNION:
    return "union 语句";
  case CLUX_NODE_STMT_STRUCT:
    return "struct 语句";
  case CLUX_NODE_STMT_CLASS:
    return "class 语句";
  case CLUX_NODE_STMT_BITFIELD:
    return "位域语句";
  case CLUX_NODE_STMT_TEST:
    return "test 块";
  case CLUX_NODE_STMT_IMPORT:
    return "import 语句";
  case CLUX_NODE_STMT_REEXPORT:
    return "reexport 语句";
  case CLUX_NODE_STMT_EXTERN_LIB:
    return "extern lib 语句";
  case CLUX_NODE_STMT_EXTERN_CFUNC:
    return "extern cfunc 语句";
  case CLUX_NODE_STMT_EXTERN_VAR:
    return "extern var 语句";
  case CLUX_NODE_STMT_STATIC_ASSERT:
    return "static_assert 语句";
  case CLUX_NODE_STMT_ASSERT:
    return "assert 语句";
  case CLUX_NODE_STMT_INTERFACE:
    return "interface 语句";
  case CLUX_NODE_DECORATOR:
    return "装饰器";
  case CLUX_NODE_IMPLEMENTS:
    return "implements 列表";
  default: {
    static char buf[32];
    snprintf(buf, sizeof(buf), "kind%d 构造", (int)node_get_kind(node));
    return buf;
  }
  }
}

/* 走错误通道报"构造 X 尚不支持 C 后端输出"（统一文案，delta-spec
   规则 1）——禁止静默跳过/兜底原文输出（unparse 前车之鉴）。 */
bool cbe_fail_unsupported(cbe_ctx_t *ctx, node_t *node, const char *desc) {
  clux_error_t *error = create_error(ctx->a,
                                     node ? node_get_location(node) : NULL,
                                     "构造 %s 尚不支持 C 后端输出",
                                     desc);
  if (error) {
    vec_push(ctx->errors, error);
  }
  return false;
}

bool cbe_emit_program(const program_t *prog,
                      const char *output_dir,
                      allocator_t *allocator,
                      cbe_result_t *result) {
  if (!prog || !output_dir || !allocator || !result) {
    return false;
  }
  result->errors = create_vec(allocator);
  result->c_path = NULL;
  result->h_path = NULL;
  /* 访问器为 C 不透明类型的非 const self 惯例，单点 cast 保持
     对外 const 契约：cbe 不修改 program_t。 */
  program_t *mutable_prog = (program_t *)prog;
  cbe_ctx_t ctx;
  ctx.a = allocator;
  ctx.errors = result->errors;
  ctx.module_hash = program_get_module_hash(mutable_prog);
  ctx.module_name = program_get_module_name(mutable_prog);
  ctx.output_dir = output_dir;
  node_t *decls = program_get_decls(mutable_prog);
  ctx.name_table = NULL;     /* $ 消解表懒创建（naming.c） */
  ctx.exported_names = NULL; /* 导出名表懒创建（M2-3 可见性） */
  ctx.entry_main = NULL;     /* 入口模块 main（M2-6 transform 登记） */
  /* 入口常驻趟（#529）：test 块擦除 + 冻结白名单校验，产出顶层借用
     视图（元素借用指针，vec 只释放自身），两条退出路径均 delete_vec。 */
  vec_t *view = cbe_entry_trip(&ctx, decls);
  if (!view) {
    cbe_naming_table_destroy(&ctx);
    cbe_naming_exported_destroy(&ctx);
    return false;
  }
  if (!cbe_transform(&ctx, view)) {
    delete_vec(&view);
    cbe_naming_table_destroy(&ctx);
    cbe_naming_exported_destroy(&ctx);
    return false;
  }
  bool ok = cbe_printer(&ctx, view, result);
  delete_vec(&view);
  cbe_naming_table_destroy(&ctx);
  cbe_naming_exported_destroy(&ctx);
  return ok;
}

void cbe_result_destroy(cbe_result_t *result) {
  if (!result) {
    return;
  }
  if (result->errors) {
    /* 容器不持有元素所有权：vec 只释放自身，元素逐个 delete_error。 */
    while (vec_get_size(result->errors) > 0) {
      clux_error_t *error = (clux_error_t *)vec_erase(
          result->errors, vec_get_size(result->errors) - 1);
      delete_error(&error);
    }
    delete_vec(&result->errors);
  }
  if (result->c_path) {
    delete_string(&result->c_path);
  }
  if (result->h_path) {
    delete_string(&result->h_path);
  }
}

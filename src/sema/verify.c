#include "sema/verify.h"
#include "parser/node.h"
#include "parser/node_stmt_var.h"

/* 通用根形态：pass 边界树非空且根保持 PROGRAM（phase_a/N1..N5/检查期
   全体 pass 的公共契约；输出期行作用于 pipeline_output 前的 final
   树）。 */
static int verify_root_form(node_t *tree) {
  if (!tree) {
    return PASS_VERIFY_NULL_TREE;
  }
  if (node_get_kind(tree) != CLUX_NODE_PROGRAM) {
    return PASS_VERIFY_BAD_ROOT;
  }
  return PASS_VERIFY_OK;
}

/* 语义期出口细则（T2+T3）：全树无 comptime 构造残留——phase_a 已把
   comptime var 语句定义摘除、引用点折叠为字面量（T2），comptime if
   剪枝、comptime foreach 展开、var 装饰器消费（T3）。边界上任意
   STMT_VAR 的 COMPTIME 槽非 NULL / COMPTIME_IF / COMPTIME_FOREACH
   节点均为契约违约。 */
static int scan_comptime_residue(node_t *node) {
  if (!node) {
    return 0;
  }
  node_kind_t kind = node_get_kind(node);
  if (kind == CLUX_NODE_STMT_COMPTIME_IF ||
      kind == CLUX_NODE_STMT_COMPTIME_FOREACH) {
    return 1;
  }
  if (kind == CLUX_NODE_STMT_VAR && stmt_var_node_get_comptime(node)) {
    return 1;
  }
  size_t count = vec_get_size(node_get_children(node));
  for (size_t idx = 0; idx < count; idx++) {
    if (scan_comptime_residue(node_get_child(node, idx))) {
      return 1;
    }
  }
  return 0;
}

static int verify_phase_a_exit(node_t *tree) {
  int root = verify_root_form(tree);
  if (root != PASS_VERIFY_OK) {
    return root;
  }
  if (scan_comptime_residue(tree)) {
    return PASS_VERIFY_CONTRACT;
  }
  return PASS_VERIFY_OK;
}

/* 契约表（delta-spec 6.7，四段模型 8 行）：行 = pipeline 表位（1=
   语义期、2..6=归一期 N1..N5、7=检查期）+ 输出期（作用于
   pipeline_output 前的 final 树）。未实装段为根形态框架位，随对应
   批次叠加专属谓词（先根形态后细则，或谓词内部叠加）。 */
typedef int (*pass_verify_fn)(node_t *tree);
static const pass_verify_fn g_pass_verify[] = {
    verify_phase_a_exit, /* 语义期: 无 comptime var/if/foreach 残留
                            （T2/T3）；后续批叠加泛型物化出口 */
    verify_root_form,    /* N1: +无 DEFER/FOREACH 语法节点（T6） */
    verify_root_form,    /* N2: +闭包仅存 env+callee 平面形态（T7） */
    verify_root_form,    /* N3: +模块作用域外无局部类型/函数声明（T8） */
    verify_root_form,    /* N4: +无 member_call（T9） */
    verify_root_form,    /* N5: +无匿名构造（T9） */
    verify_root_form,    /* 检查期: +名字/类型/DFA 检查零错误（T5/T11） */
    verify_root_form,    /* 输出期: program_t 产物契约（6.5）在
                            pipeline_output 内校验（T11） */
};

int pass_verify(int pass_id, node_t *tree) {
  size_t rows = sizeof(g_pass_verify) / sizeof(g_pass_verify[0]);
  if (pass_id < 1 || (size_t)pass_id > rows) {
    return PASS_VERIFY_BAD_ID;
  }
  return g_pass_verify[pass_id - 1](tree);
}

const char *pass_verify_message(int result) {
  switch (result) {
  case PASS_VERIFY_OK:
    return "ok";
  case PASS_VERIFY_BAD_ID:
    return "unknown pipeline pass";
  case PASS_VERIFY_NULL_TREE:
    return "pipeline produced an empty tree";
  case PASS_VERIFY_BAD_ROOT:
    return "pipeline lost the program root";
  case PASS_VERIFY_CONTRACT:
    return "pipeline pass contract violation";
  }
  return NULL;
}

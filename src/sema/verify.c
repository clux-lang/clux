#include "sema/verify.h"

/* 通用根形态：pass 边界树非空且根保持 PROGRAM（S1-S8 全体 pass 的
   公共契约；S9 行作用于 pipeline_output 前的 final 树）。 */
static int verify_root_form(node_t *tree) {
  if (!tree) {
    return PASS_VERIFY_NULL_TREE;
  }
  if (node_get_kind(tree) != CLUX_NODE_PROGRAM) {
    return PASS_VERIFY_BAD_ROOT;
  }
  return PASS_VERIFY_OK;
}

/* 契约表（delta-spec 6.7）：行 = pass，列 = 形态谓词。B0 全为根形态
   框架位，各 pass 形态细则随对应批次替换为专属谓词（先根形态后
   细则，或谓词内部叠加）。 */
typedef int (*pass_verify_fn)(node_t *tree);
static const pass_verify_fn g_pass_verify[] = {
    verify_root_form, /* S1: +无 comptime var/if/foreach 构造（T2） */
    verify_root_form, /* S2: +无泛型构造（T3） */
    verify_root_form, /* S3: +无 DEFER/FOREACH 语法节点（T4） */
    verify_root_form, /* S4: +名字/类型/DFA 检查零错误（T5） */
    verify_root_form, /* S5: +闭包仅存 env+callee 平面形态（T6） */
    verify_root_form, /* S6: +模块作用域外无局部类型/函数声明（T7） */
    verify_root_form, /* S7: +无 member_call（T8） */
    verify_root_form, /* S8: +无匿名构造（T9） */
    verify_root_form, /* S9: program_t 产物契约（6.5）在
                          pipeline_output 内校验（T10） */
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

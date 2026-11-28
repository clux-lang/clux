#ifndef _H_SEMA_VERIFY_
#define _H_SEMA_VERIFY_
#include "parser/node.h"
#ifdef __cplusplus
extern "C" {
#endif
/* pass 边界形态契约（delta-spec 6.7）：每个 pass 完成后树必须满足的
   形态约束。B0 建 S1-S9 全表框架（通用根形态校验），per-pass 形态
   谓词（S1 后无 comptime 构造 / S2 后无泛型 / S3 后无 DEFER/FOREACH
   节点等）随对应批次填入 verify.c 的契约表——漏填的契约行只查根
   形态，与表框架缺省等价，不会静默漂移。违约即快速失败（runner
   中止管线并报 diag）。 */
typedef enum {
  PASS_VERIFY_OK = 0,
  PASS_VERIFY_BAD_ID,    /* pass_id 越界 */
  PASS_VERIFY_NULL_TREE, /* pass 边界不允许空树 */
  PASS_VERIFY_BAD_ROOT,  /* 边界树根必须保持 CLUX_NODE_PROGRAM */
  PASS_VERIFY_CONTRACT,  /* per-pass 形态契约违约（细则随批填入） */
} pass_verify_result_t;

int pass_verify(int pass_id, node_t *tree);
const char *pass_verify_message(int result); /* 诊断文本，未知返回 NULL */
#ifdef __cplusplus
}
#endif
#endif

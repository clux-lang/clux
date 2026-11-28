#include "sema/pipeline.h"

/* S9 output（B0 占位；delta-design 2.1 / delta-spec 6.5、6.7）
   产物形态与其余 pass 不同：输入 final 树，输出 program_t（decls +
   strings intern），内存来自 out_allocator。B9a（T10）实装纯克隆
   （final 树零变换 → program_t）并在此处销毁管线最终 arena；此前
   返回 NULL 仅作形态占位，pipeline_output 仅供形态占位与测试。 */
program_t *pass_s9_output(clux_sema_t *sema, node_t *final) {
  (void)sema;
  (void)final;
  return NULL;
}

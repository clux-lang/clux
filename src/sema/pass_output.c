#include "sema/pipeline.h"

/* 输出期（占位；delta-design 2.1 / delta-spec 6.5、6.7）
   产物形态与其余 pass 不同：输入 final 树，输出 program_t（decls +
   strings intern），内存来自 out_allocator。T11 实装纯克隆（final
   树零变换 → program_t）；最终 arena 归 sema_destroy 销毁（final
   树生命周期延至 sema 销毁，delta-design 2.5）。此前返回 NULL 仅作
   形态占位，pipeline_output 仅供形态占位与测试。 */
program_t *pass_output(clux_sema_t *sema, node_t *final) {
  (void)sema;
  (void)final;
  return NULL;
}

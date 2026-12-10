#ifndef _H_CBE_CBE_
#define _H_CBE_CBE_
#include "core/allocator.h"
#include "core/error.h"
#include "core/string.h"
#include "core/vec.h"
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif

/* 前置声明（完整定义在 core/program.h）。 */
typedef struct _program_t program_t;

/* cbe（C backend）产物结果（US202612100001 delta-design §4）。
   - errors 非空 = 失败：构造名+源位置+消息（clux_error_t 承载）；
   - 成功时 c_path/h_path 为生成物路径（含 cluxrt 复制产物）。
   生命周期归 cbe_result_destroy，调用方不再触碰。 */
typedef struct {
  vec_t *errors;    /* clux_error_t* 向量（空 vec = 无错误） */
  string_t *c_path; /* 成功：.c 产物路径；失败 NULL */
  string_t *h_path; /* 成功：.h 产物路径；失败 NULL */
} cbe_result_t;

/* 转写 + 打印 + 落盘一体化入口；失败返回 false 且 errors 非空。
   - prog 为 const 输入：cbe 不分配、不修改 program_t；
   - output_dir 为输出目录（不存在则创建），产物分层置于其下：
     <out>/src/<name>.c + <name>.h（生成代码）、
     <out>/runtime/cluxrt.c + cluxrt.h（由源码树 runtime/ 复制）；
   - result 由调用方栈分配，本函数全权填充，释放走 cbe_result_destroy。
   骨架阶段（M1-4）：transform 未实装——恒失败并产出一条
   "构造 X 尚不支持 C 后端输出"错误（M1-6 替换为 kind 分派实装）。 */
bool cbe_emit_program(const program_t *prog,
                      const char *output_dir,
                      allocator_t *allocator,
                      cbe_result_t *result);

/* 释放 result 全部字段（errors 元素逐个 delete_error——容器不持有元素
   所有权，vec 只释放自身；路径 string 归各自 delete_string）。 */
void cbe_result_destroy(cbe_result_t *result);

#ifdef __cplusplus
}
#endif
#endif

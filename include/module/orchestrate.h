#ifndef _H_MODULE_ORCHESTRATE_
#define _H_MODULE_ORCHESTRATE_
#include "core/allocator.h"
#include "core/vec.h"
#ifdef __cplusplus
extern "C" {
#endif
/* 多模块编排器（US202612160001 delta-design §2.3/§4.1）：独立于 pipeline
   的模块级编排关注点——pipeline 保持单模块编译职责与签名不变，本编排器
   按拓扑序逐模块装配并调用（可被 build/run/test 子命令复用）。
   生命周期：program 列表归调用方（逐个 delete_program）；
   module/sema 用完即销毁（engine module 归 context 注册表）。 */

/* engine 层 context（诊断通道 + modules 注册表）；前向声明避免拖入
   engine 头依赖。 */
typedef struct _clux_context_t clux_context_t;

/* 多模块编排主入口：
   1. module_graph_build 建图（四类 import 诊断快速失败，全英文）。
   2. 按拓扑序逐模块三段（T1.5 骨架实装前两段）：
      a. 预创建 engine module（文件 stem 命名）挂 sema——同 stem 撞名
         诊断拒绝（duplicate module name，T1.1 裁决①）；
      b. pipeline_run 19 层单模块编译（AST 自图节点缓存移交，pipeline
         消耗输入树后节点摘除所有权防双释放）；
      c. pipeline_output 产 program（stem 模块名）入列表；sema 用完即
         销毁（program 独立存活）。
      模块级执行注册 exports/globals 段为结构占位（T1.7/T2.4 接入）。
   模块 N 完成全部三段后模块 N+1 才开始 pipeline_run（§2.4 时序裁决）。
   任一阶段快速失败：已产出 program 整体回收，后续模块不再编译（不级
   联二次错误）；诊断经 context 托管 diag 表。
   返回 0 成功（*out_programs = program_t* 列表，拓扑序）；失败返回
   1（*out_programs 不写）。 */
int module_orchestrate(allocator_t *allocator,
                       clux_context_t *context,
                       const char *entry_path,
                       vec_t **out_programs);

#ifdef __cplusplus
}
#endif
#endif

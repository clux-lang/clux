#ifndef _H_ENGINE_OUT_
#define _H_ENGINE_OUT_
#include "engine/interface.h"
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
/* out 未初始化态（TDZ）包装类型：挂在 base 的 children 表中按 kind 分桶
   interning（与 qualifier 同模式）。位置决定通道：OUT(T)=值 TDZ、
   PTR(OUT(T))=*out T 整体通道、OUT(PTR(T))=out *T 义务通道。纯编译期
   状态标记——size/align/平凡性透传 base，运行期值与 base 同构；判等
   严格递归（OUT(T)≠T），兼容四向是 typecheck 显式门，不进类型层
   extends 偏序。不并入 qualifier 通道：unwrap/is_const 不穿透 OUT。 */
clux_type_t *clux_type_get_out_type(clux_type_t *base);
/* 是否为 OUT 包装（kind 判定，NULL 安全）。 */
bool clux_type_is_out(clux_type_t *type);
/* 非 OUT 类型返回 NULL，否则返回被包装的 base（单层）。 */
clux_type_t *clux_type_get_out_base(clux_type_t *type);
/* 剥除全部 OUT 包装层（降级门用）；非 OUT 类型原样返回。 */
clux_type_t *clux_type_out_unwrap(clux_type_t *type);
#ifdef __cplusplus
}
#endif
#endif

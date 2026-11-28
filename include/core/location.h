#ifndef _H_CORE_LOCATION_
#define _H_CORE_LOCATION_
#include <stdbool.h>
#include <stdint.h>
#include "core/allocator.h"
#include "core/position.h"
#ifdef __cplusplus
extern "C" {
#endif
struct _location_t {
  const char *filename;
  position_t begin;
  position_t end;
  /* 来源标记（sema 归一化管线 delta-design 3.2，2026-11-28 定夺）：
     0 = 用户源码（默认——create_node memset loc，部分初始化亦补零），
     1 = 编译器合成。合成节点的 filename/begin/end 仍指向用户源码位置
     （错误消息面向用户），标记仅供 S4 check 的 '$' 名字检查豁免判定。
     值拷贝语义天然传播：node_set_location / 结构体整体赋值自动携带，
     全部克隆通道零改动零遗漏。*/
  int synthetic;
};
typedef struct _location_t location_t;
char *location_get(const location_t *loc, allocator_t *allocator);
bool location_is(const location_t *loc, const char *str);
void location_mark_synthetic(location_t *loc);
bool location_is_synthetic(const location_t *loc);
#ifdef __cplusplus
}
#endif
#endif

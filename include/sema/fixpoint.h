#ifndef _H_SEMA_FIXPOINT_
#define _H_SEMA_FIXPOINT_
#include "core/allocator.h"
#include "core/vec.h"
#include "engine/type.h"
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
/* 不动点表（delta-design 2.11，US202611280001 T7a）：语义期 typecheck
   收尾对固化树挂载内部 id 之后，类型/函数对象即语义期不变点——归一
   期 closure/lift/method 提升类 pass 孤立移动对象时只改本表条目的 display_name，
   树上 id 叶零改写；输出期按 id 消解展示名写回。条目单点取号、永不
   变、永不复用：
   - 类型：原生/具名类型原名即 id（注册表唯一，零分配零 mangling）；
     无名类型 $t$N 序号兜底；
   - 函数：$f$N 序号；键为结构化路径键（typecheck 只把函数登记为
     shadow 签名值、主 engine 无 clux_function_t 对象，故不能以函数
     对象指针为键——同源码 → 同键 → 同 id，幂等回归锚定于此）。
   生命周期：内嵌 clux_sema_t，随 sema 生灭（destroy 全销毁条目）。 */

typedef struct {
  const char *id;    /* 分配于表 allocator（=原名或 $t$N） */
  clux_type_t *type; /* 借用：类型对象（条目去重键） */
  char *display;     /* 展示名（表 allocator），NULL=未定夺 */
} sema_fixpoint_type_t;

typedef struct {
  const char *id; /* $f$N（表 allocator） */
  char *key;      /* 结构化路径键（表 allocator，查询键） */
  char *display;  /* 展示名（表 allocator），NULL=未定夺 */
} sema_fixpoint_func_t;

typedef struct {
  allocator_t *allocator; /* 借用：条目与字符串的分配通道 */
  vec_t *types;           /* sema_fixpoint_type_t* */
  vec_t *funcs;           /* sema_fixpoint_func_t* */
  size_t t_seq;           /* $t$N 计数（先 ++ 再取号，从 1 起） */
  size_t f_seq;           /* $f$N 计数（同上） */
} sema_fixpoint_t;

/* 建/销（sema_create/sema_destroy 配对调用）。init 失败（分配不出
   vec）由 alloc 者兜底：allocator 超限 panic，NULL 通道为调用方契约
   违约。 */
void sema_fixpoint_init(sema_fixpoint_t *fp, allocator_t *allocator);
void sema_fixpoint_destroy(sema_fixpoint_t *fp);

/* 类型对象取 id：去重键为对象指针（同对象恒同 id）；具名类型原名即
   id，无名类型取 $t$N。返回表持有字符串。 */
const char *sema_fixpoint_type_id(sema_fixpoint_t *fp, clux_type_t *type);

/* 函数结构化路径键取 id：同键恒同 id（表内复用），新键取 $f$N；键
   文本由表持有副本。 */
const char *sema_fixpoint_func_id(sema_fixpoint_t *fp, const char *key);

/* 按结构化路径键纯查询已取号 id（不取号不登记——消费面不可用取号
   API 以免任意名字消耗 $f$N 序列破坏 golden 稳定）；未命中返回 NULL
   （嵌套/未取号形态，消费方回落原名）。 */
const char *sema_fixpoint_func_id_by_key(sema_fixpoint_t *fp,
                                         const char *key);

/* 按 id 直查条目（closure/lift/输出期消费），未命中返回 NULL。 */
sema_fixpoint_type_t *sema_fixpoint_find_type(sema_fixpoint_t *fp,
                                              const char *id);
sema_fixpoint_func_t *sema_fixpoint_find_func(sema_fixpoint_t *fp,
                                              const char *id);

/* 展示名定夺（覆盖旧值）与查询：set 返回 -1=未命中；display 未定夺
   返回 NULL。 */
int sema_fixpoint_set_display(sema_fixpoint_t *fp,
                              const char *id,
                              const char *display);
const char *sema_fixpoint_display(const sema_fixpoint_t *fp, const char *id);

/* 按 id 第 nth 次出现（0 基，表序 = 登记序 = 树先序）定夺类型条目展示
   名：深块同名提升的按序消歧通道（lift，delta-spec 5.12.1——同 id 多
   条目时按 id 的 set_display 只能命中首个）。未命中返回 -1。 */
int sema_fixpoint_set_type_display_nth(sema_fixpoint_t *fp,
                                       const char *id,
                                       size_t nth,
                                       const char *display);
#ifdef __cplusplus
}
#endif
#endif

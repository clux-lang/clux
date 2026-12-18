#ifndef _H_SEMA_USE_REGISTRY_
#define _H_SEMA_USE_REGISTRY_
#include "core/allocator.h"
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
/* 引用登记表（US202612180001 delta-design §3.1，spec §5.30 规则 1/2/9）：
   sema 侧 per-entity 引用状态表——函数/全局 var/形参的 use 状态唯一
   载体，剪枝判定唯一输入（unused/prune 层只读不写）。

   ---- #519 反射留口契约（签名稳定，定稿后只可加新 API 不可改签名）----
   登记谓词 API 是编译期感知实体引用的单一通道：未来静态反射在编译期
   消费函数/类型实体元信息时，经 use_mark_use（或 use_mark_exempt 带
   USE_EXEMPT_REFLECT）登记引用，实体即免剪枝——反射可达 = 登记引用 =
   免剪枝；反射实现不触碰 unused/prune 层，剪枝实现不感知反射。

   键协议（delta-design D2）：实体键 = 不动点内部 id（$f$N/$eq 等结构
   化路径键，原生/具名原名即 id）；形参键 = 函数 id + 形参名组合。
   id 文本由登记表持有副本（不借用树上 loc 文本——REBUILD 层整树
   重建后借用悬空）。

   内存协议：表内全部块内存经构造传入 allocator_t 统一通道分配
   （泄露检测完整性保持），destroy 单点回收；容器 key 由本模块
   （作为容器调用方）提供。 */

typedef struct _use_registry_t use_registry_t;

/* 豁免面五类（spec §5.30 规则 6）——活根候选，位图可叠加。 */
typedef enum {
  USE_EXEMPT_EXPORT = 1 << 0,    /* pub/export——install 层标记 */
  USE_EXEMPT_ENTRY = 1 << 1,     /* main 入口——install 层按名标记 */
  USE_EXEMPT_MAGIC = 1 << 2,     /* 魔法派发链钩子——classhook/solidify */
  USE_EXEMPT_DECORATOR = 1 << 3, /* 装饰器求值体——decorate */
  USE_EXEMPT_REFLECT = 1 << 4,   /* 反射登记——#519 消费点（预留） */
} use_exempt_kind_t;

use_registry_t *use_registry_create(allocator_t *channel);
void use_registry_destroy(use_registry_t **reg);

/* ---- 登记谓词 API（唯一写入通道；单次 O(1)，set 语义幂等） ---- */

/* 声明建项：install 层对模块级声明（函数/全局 var）零登记兜底——
   仅入表不置任何标志位，保证「无引用无豁免」实体也有条目可报死根；
   声明不构成引用（module_used 不置位）。幂等，返回 0 成功，
   -1 参数/分配失败。 */
int use_mark_declare(use_registry_t *reg, const char *entity_id);

/* 引用登记：referrer 引用了 entity_id——登记即建引用边（级联抑制的
   边来源）。referrer 为 NULL 表示模块级/init 引用（活根候选）。
   返回 0 成功，-1 参数/分配失败。 */
int use_mark_use(use_registry_t *reg,
                 const char *referrer_id,
                 const char *entity_id);

/* 豁免登记：entity 属豁免面（活根）；多 kind 位图叠加。 */
int use_mark_exempt(use_registry_t *reg,
                    const char *entity_id,
                    use_exempt_kind_t kind);

/* 形参读登记：func_id 函数体内读取形参 param。 */
int use_mark_param(use_registry_t *reg, const char *func_id, const char *param);

/* 别名归并：mount 前按源码原名登记的状态（install/decorate 层——
   彼时 $f$N 尚未取号，登记只能用原名），在 mount 取号环节归并到
   不动点 id 条目（豁免位/模块级引用/出边/形参读全量转移）。
   alias 条目自身不撤销（豁免位保留，消费面按树上 id 叶查询不再
   命中原名）——归并幂等，重复调用零漂移。alias 无条目时 no-op
   （多数函数无 pre-mount 登记）。返回 0 成功，-1 参数/分配失败。 */
int use_alias(use_registry_t *reg, const char *alias_id, const char *canonical_id);

/* ---- 闭包计算（unused 层单点触发，幂等） ---- */

/* 活根可达闭包（delta-design D6）：活根 = 豁免位图非零 ∪ 模块级引用
   边目标；worklist BFS 沿出边传播 reachable（O(V+E)，死环天然安全）；
   死集合按 Kahn 剥离判别（与登记序无关——登记序是跨实体混合序，
   不作源码序报根依据）：死内部入度 0 者报根，剥离级联吸收（仅被死
   B 引用者不报）；残料死环按登记序取首报根并抑制连通分量。
   返回 0 成功，-1 参数/分配失败；重复调用幂等（结果位只读复用）。 */
int use_registry_finalize(use_registry_t *reg);

/* ---- 查询（unused/prune 层只读；finalize 后生效） ---- */

/* 实体是否活根可达。未登记实体 = 无引用无豁免 = 不可达（返回 false）；
   reachable 位由 finalize 写入，finalize 前查询返回 false。 */
bool use_query_reachable(const use_registry_t *reg, const char *entity_id);

/* 实体是否死闭包报根（源码序首个未抑制死实体——unused 层 warning
   的唯一报点；闭包内其余实体及活实体均返回 false）。 */
bool use_query_dead_root(const use_registry_t *reg, const char *entity_id);

/* 实体是否属豁免面（spec §5.30 规则 6 位图非零）——豁免 = 活根 +
   警告双豁免：unused 层死根面天然不触发（豁免即 reachable），形参
   warning/discard 面按本查询豁免（豁免实体产物逐字节不变——规则 7
   验收口径，插 discard 改写豁免体产物即违约）。 */
bool use_query_exempt(const use_registry_t *reg, const char *entity_id);

/* func_id 函数体内是否读取过形参 param。未登记函数/未读形参返回
   false（未读 = warning + discard 候选）。 */
bool use_query_param_read(const use_registry_t *reg,
                          const char *func_id,
                          const char *param);
#ifdef __cplusplus
}
#endif
#endif

/* cluxrt.h——C 后端产物随附运行时的接口契约头（US202612100001 D6）。
   与 runtime/cluxrt.c 配套，构建期由源码树 runtime/ 逐字复制进
   <out>/runtime/；生成代码与 cluxrt 之间的协议漂移在此显式暴露。

   契约面（M2-5 定稿，M2-6/M2-7 接线时扩展）：
   - cluxrt_env_t 不透明环境（US202612170003 T2.2b env 首参 ABI）：
     定义私有 cluxrt.c，本头仅前向声明 + create/destroy/argc/argv
     访问器。C main 创建 env → cluxrt_entry(env) → destroy，返回值
     透传退出码；env 是生成代码全函数首参（cluxrt_env_t *）的唯一
     来源——未来运行期服务（GC/异常/profile）经 env 扩展，不改函数
     ABI。
   - cluxrt_entry：固定名模块入口跳板。cluxrt 的 C main 创建 env 后
     调用它；生成代码在入口模块定义同名函数，经 env 访问器构造
     args 切片后转调模块前缀 clux main（<prefix>_main）。跳板签名不
     依赖任何生成侧 typedef，仅用原始 C 形参——两个翻译单元各自的
     struct 定义只要布局一致即可（切片 = { 指针, size_t len } 胖
     指针）。
   - panic/assert 通道：语义化消息 + 非零退出码（确定性失败非 UB）。
   - slice 越界检查 / optional 判别辅助：越界访问在运行期确定性
     报错退出，不进入未定义行为。

   include 契约（US202612170002 T3.3 固化）：本头只引 <stdbool.h>/
   <stddef.h>/<stdint.h> 三个 freestanding 可用头；标准库 IO 头
   （stdio.h 等）只允许出现在 cluxrt.c 翻译单元——生成产物据此保持
   零标准库 IO 头的隔离不变式（§5.27 规则 6）。 */
#ifndef CLUXRT_H
#define CLUXRT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* cluxrt_env_t 前向声明（定义私有 cluxrt.c）：运行期环境不透明
   句柄。create 失败（OOM）返回 NULL——调用方（C main）以 panic
   通道终止而非带空 env 续行。 */
typedef struct cluxrt_env cluxrt_env_t;

/* env 生命周期与访问器（US202612170003 T2.2b）。 */
cluxrt_env_t *cluxrt_env_create(int32_t argc, const char *const *argv);
void cluxrt_env_destroy(cluxrt_env_t *env);
int32_t cluxrt_env_argc(const cluxrt_env_t *env);
const char *const *cluxrt_env_argv(const cluxrt_env_t *env);

/* 固定名模块入口跳板（由生成代码定义，M2-6 落地）：env 由 cluxrt
   的 C main 创建后传入；返回值经 cluxrt 的 main 透传为进程退出码。 */
int32_t cluxrt_entry(cluxrt_env_t *env);

/* panic 通道：向 stderr 打印 "clux panic: <msg>" 后以非零码退出
   （确定性失败）。msg 为 NULL 时打印占位 "(null)"。 */
void cluxrt_panic(const char *msg);

/* assert 通道：cond 为假时以 msg 走 panic。 */
void cluxrt_assert(bool cond, const char *msg);

/* slice 下标越界检查：index 越界（index >= len）时携带 len/index
   语义化消息走 panic；合法时原样返回 index（内联表达式友好）。 */
size_t cluxrt_check_index(size_t len, size_t index);

/* slice 区间越界检查：start > end 或 end > len 时携带语义化消息走
   panic；合法时返回 start。 */
size_t cluxrt_check_slice(size_t len, size_t start, size_t end);

/* optional 判别辅助：has 为假（解包 none）时以 msg 走 panic。 */
void cluxrt_check_opt(bool has, const char *msg);

/* str 长度辅助：#len(str) 通道（M2-7b 批 19），NULL 归 0。str 的
   C 表示是 const char* 零长约定，长度按原始字节串 strlen 计算。 */
size_t cluxrt_str_len(const char *s);

/* str 内容相等辅助：==/!= 通道（M2-7b 批 22）——str 的 C 表示是
   const char* 指针，判等是内容比较语义（str_eq 归一 strcmp == 0）。
   NULL 归一空串语义与 cluxrt_str_len 一致（NULL 当 "" 比较）。 */
bool cluxrt_str_eq(const char *a, const char *b);

#ifdef __cplusplus
}
#endif

#endif /* CLUXRT_H */

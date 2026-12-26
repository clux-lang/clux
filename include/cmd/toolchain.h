#ifndef _H_CMD_TOOLCHAIN_
#define _H_CMD_TOOLCHAIN_
#include "core/allocator.h"
#include "core/vec.h"
#include <stdbool.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

/* 工具链层（US202612170003 delta-design §2.2/§2.4/§2.6）：工具链嗅探、
   编译命令组装与子进程执行，与 CLI flag 解析彻底解耦。
   - 库模式（cdylib/staticlib）与 AR 嗅探随库模式 story 暂缓另立项
     （2026-12-17 裁决：前置缺口=C API 导出系统四件套）。
   - 生命周期约定：tc.cc_path 与 argv 动态元素走 allocator 分配，
     err_msg 由调用方 allocator_free 释放；cfg 全借用指针零所有权。 */

/* 嗅探结果：cc_path 拷贝自候选名或 CC 值（PATH 解析交由 spawn 原生
   语义）；is_windows 由实现按编译期平台注入，控制产物后缀与 CRT 转义。 */
typedef struct {
  char *cc_path;
  bool is_windows;
} toolchain_t;

/* 编译模式：本 story 仅 bin 单命令直出（编译+链接一体）。cdylib/
   staticlib 枚举与链接分派随库模式 story 追加。 */
typedef enum {
  BUILD_MODE_BIN,
} build_mode_t;

/* 命令组装配置——全部借用指针，toolchain 层零所有权。
   src_files 为完整输入集合（vec 元素为 const char* 借用，含
   `<out>/src/` 下全部翻译单元与 `<out>/runtime/cluxrt.c`，显式
   列出不用通配符）。 */
typedef struct {
  build_mode_t mode;
  bool release;           /* true=release(-O2)；false=debug(-g -O0) */
  const char *out_dir;    /* 输出目录（-I 包含与 -o 目标前缀） */
  const char *stem;       /* 产物名词干（模块词干） */
  vec_t *src_files;       /* const char* 借用元素集合 */
  const char *cflags_env; /* CFLAGS 拆分项来源；NULL/空跳过 */
} build_compile_cfg_t;

/* 嗅探（delta-spec §5.28 规则 1/8）：CC 环境变量（显式设置且可用时
   优先，探测失败不静默回退 PATH）＞ clang ＞ gcc ＞ cc。候选可用性
   = 实跑 `<候选> --version`（spawn 启动成功且退出码 0；启动失败即
   "不可执行"，ENOENT/EACCES/ERROR_FILE_* 同形皆算）。MSVC 风格
   （基名 cl/clang-cl 或值含 msvc 三元组子串）显式拒绝。
   成功填 *tc（cc_path 归 allocator，调用方负责 free_toolchain）；
   失败填 *err_msg（英文诊断，allocator 分配，调用方释放）。 */
bool toolchain_probe(allocator_t *allocator, toolchain_t *tc, char **err_msg);

/* 注入式嗅探（测试通道）：候选序列与 CC 值由调用方提供，语义与
   toolchain_probe 完全一致——cc_env 非空时独占（失败即报错不回退），
   否则依序尝试 candidates。candidates 元素为借用字符串。 */
bool toolchain_probe_candidates(allocator_t *allocator,
                                const char *cc_env,
                                const char *const *candidates,
                                size_t candidate_count,
                                toolchain_t *tc,
                                char **err_msg);

/* MSVC 风格判别纯函数（两级：基名去目录去扩展名后全等 cl/clang-cl；
   值含 msvc 子串——均大小写不敏感）。 */
bool toolchain_is_msvc_name(const char *name);

/* 命令组装纯函数（delta-design §2.4，白盒单测主靶点，不执行子进程）：
   依固定顺序填充 argv 向量（char* 元素）——
     <cc> [档位项] [CFLAGS 拆分项] [致命项 -std=c11 -I<out>]
     [-o <out>/<stem>[.exe]] [src_files 逐项]
   致命项后置构造不可覆盖性（CFLAGS="-std=c99" 仍 C11 生效）；
   CFLAGS 按空白拆分（连续空白一个分隔符），不支持引号内嵌空格；
   -o 目标产物名 Windows 显带 .exe 后缀（posix 无后缀）。
   argv 元素全部由 allocator 分配（含静态项拷贝），vec 本身归调用方；
   释放走 toolchain_argv_free。 */
void toolchain_build_compile_cmd(allocator_t *allocator,
                                 const toolchain_t *tc,
                                 const build_compile_cfg_t *cfg,
                                 vec_t *argv);

/* 执行协议（delta-design §2.1，规则 7）：spawn 双实现——POSIX
   posix_spawn + waitpid(WEXITSTATUS)，Windows CreateProcessW +
   GetExitCodeProcess；argv 数组直传零 shell（禁止 system()）。
   Windows 侧 argv→lpCommandLine 的 CRT 参数转义收敛于本层单点
   toolchain_join_argv_windows。silence_stdout=true 时子进程 stdout
   重定向空设备（探针防版本文本噪声）；stderr 恒继承透传。
   启动失败与子进程非零退出两类失败分别报错（诊断含阶段名）；
   成功返回 true。err_msg 语义同 toolchain_probe。 */
bool toolchain_spawn(allocator_t *allocator,
                     const toolchain_t *tc,
                     vec_t *argv,
                     bool silence_stdout,
                     const char *stage_desc,
                     char **err_msg);

/* Windows CRT 转义单点 join：argv 元素按 MSVC 命令行解析规则转义并
   以空格连接为单条命令行字符串（allocator 分配，调用方释放）。
   平台无关纯函数，白盒断言拼装结果；仅 Windows spawn 路径消费。 */
char *toolchain_join_argv_windows(allocator_t *allocator, vec_t *argv);

/* 释放 argv 全部元素（逐个 allocator_free）并清空 vec；vec 自身归
   调用方 delete_vec。 */
void toolchain_argv_free(allocator_t *allocator, vec_t *argv);

/* 释放 tc.cc_path 并置 NULL（vec/string 均不归本层）。 */
void toolchain_destroy(allocator_t *allocator, toolchain_t *tc);

#ifdef __cplusplus
}
#endif
#endif

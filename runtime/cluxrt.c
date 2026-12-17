/* cluxrt.c——C 后端产物随附的固定手写运行时（US202612100001 D6）。
   构建期由源码树 runtime/ 逐字复制进 <out>/runtime/，与 cluxrt.h
   配套；本文件必须保持可移植 C11（MSVC/GCC/Clang，
   -std=c11 -Wall -Wextra 零警告），禁止引用源码树路径。

   职责：
   - cluxrt_env_t 不透明环境（US202612170003 T2.2b）：定义私有本
     文件，create/destroy/argc/argv 访问器对外；生成代码全函数首参
     （cluxrt_env_t *）经它扩展运行期服务，不改函数 ABI；
   - 全产物唯一的 C main 定义（D6）：创建 env 后经固定名
     cluxrt_entry 跳板进入 clux 模块入口，销毁 env，返回值透传为
     退出码；
   - panic/assert 通道：语义化消息 + 非零退出（exit(70)），一切
     运行期失败走此通道，确定性终止，非未定义行为。 */
#include "cluxrt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* panic 退出码：70（EX_SOFTWARE，非零）。 */
#define CLUXRT_PANIC_EXIT 70

/* ---- cluxrt_env_t 不透明环境（T2.2b env 首参 ABI） ---- */

struct cluxrt_env {
  int32_t argc;
  const char *const *argv;
};

cluxrt_env_t *cluxrt_env_create(int32_t argc, const char *const *argv) {
  cluxrt_env_t *env = (cluxrt_env_t *)malloc(sizeof(cluxrt_env_t));
  if (env == NULL) {
    return NULL;
  }
  env->argc = argc;
  env->argv = argv;
  return env;
}

void cluxrt_env_destroy(cluxrt_env_t *env) {
  free(env);
}

int32_t cluxrt_env_argc(const cluxrt_env_t *env) {
  return env != NULL ? env->argc : 0;
}

const char *const *cluxrt_env_argv(const cluxrt_env_t *env) {
  return env != NULL ? env->argv : NULL;
}

void cluxrt_panic(const char *msg) {
  fprintf(stderr, "clux panic: %s\n", msg ? msg : "(null)");
  exit(CLUXRT_PANIC_EXIT);
}

void cluxrt_assert(bool cond, const char *msg) {
  if (!cond) {
    cluxrt_panic(msg);
  }
}

size_t cluxrt_check_index(size_t len, size_t index) {
  if (index >= len) {
    char buf[64];
    snprintf(buf, sizeof buf, "index %zu out of bounds (len %zu)", index, len);
    cluxrt_panic(buf);
  }
  return index;
}

size_t cluxrt_check_slice(size_t len, size_t start, size_t end) {
  if (start > end || end > len) {
    char buf[80];
    snprintf(buf,
             sizeof buf,
             "slice range %zu..%zu out of bounds (len %zu)",
             start,
             end,
             len);
    cluxrt_panic(buf);
  }
  return start;
}

void cluxrt_check_opt(bool has, const char *msg) {
  if (!has) {
    cluxrt_panic(msg);
  }
}

size_t cluxrt_str_len(const char *s) { return s ? strlen(s) : 0; }

bool cluxrt_str_eq(const char *a, const char *b) {
  if (!a) {
    a = "";
  }
  if (!b) {
    b = "";
  }
  return strcmp(a, b) == 0;
}

int main(int argc, char **argv) {
  cluxrt_env_t *env =
      cluxrt_env_create((int32_t)argc, (const char *const *)argv);
  if (env == NULL) {
    cluxrt_panic("failed to create runtime environment");
  }
  int32_t rc = cluxrt_entry(env);
  cluxrt_env_destroy(env);
  return (int)rc;
}

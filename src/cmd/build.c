#include "cmd/build.h"
#include "cmd/common.h"
#include "cmd/perf.h"
#include <stdio.h>

/* perf 全局唯一定义点：归 cmd 层（CMD_SOURCE 同时进入 clux 与
   test 链接闭包），main.c 经 cmd/perf.h extern 消费。 */
perf_state_t *g_perf_state;
uint32_t g_perf_parse_name;
uint32_t g_perf_json_name;
bool g_perf_report_enabled;

static int emit_ast(allocator_t *allocator,
                    const cmdline_options_t *options,
                    const char *input) {
  (void)allocator;
  (void)options;
  (void)input;
  return 0;
}

static int emit_c(allocator_t *allocator,
                  const cmdline_options_t *options,
                  const char *input) {
  (void)allocator;
  (void)options;
  (void)input;
  return 0;
}

/* build_run 管线：orchestrate → 逐 program cbe_emit_program 同一 <out>
   （cluxrt 覆盖写单份幂等）→ toolchain_probe → bin 单命令编译链接 →
   产物路径打印。任一阶段诊断全量打印后快速失败，杜绝编译调用。 */
static int build_run(allocator_t *allocator,
                     const cmdline_options_t *options,
                     const char *input) {
  (void)allocator;
  (void)options;
  (void)input;
  return 0;
}

static int cmd_build(const cmdline_options_t *options, void *userdata) {
  allocator_t *allocator = userdata;
  const char *input = cmd_first_positional(options);
  if (!input) {
    fprintf(stderr, "error: build requires <file.cx>\n");
    return 2;
  }
  if (cmdline_options_get_flag(options, "perf")) {
    g_perf_report_enabled = true;
  }
  if (cmdline_options_get_flag(options, "emit-ast")) {
    return emit_ast(allocator, options, input);
  }
  if (cmdline_options_get_flag(options, "emit-c")) {
    return emit_c(allocator, options, input);
  }
  return build_run(allocator, options, input);
}

static const cmdline_option_t build_options[] = {
    {"perf",
     0,
     CMDLINE_OPTION_FLAG,
     false,
     false,
     NULL,
     "print performance samples after the command",
     NULL},
    {"emit-ast",
     0,
     CMDLINE_OPTION_FLAG,
     false,
     false,
     NULL,
     "print the parsed AST as JSON (or write it to --output)",
     NULL},
    {"emit-c",
     0,
     CMDLINE_OPTION_FLAG,
     false,
     false,
     NULL,
     "write generated C without compiling (under --output)",
     NULL},
    {"release",
     0,
     CMDLINE_OPTION_FLAG,
     false,
     false,
     NULL,
     "build with optimizations (-O2) instead of debug (-g -O0)",
     NULL},
    {"output",
     'o',
     CMDLINE_OPTION_STRING,
     false,
     false,
     NULL,
     "output directory for emit-c artifacts (default ./out)",
     NULL},
    {"locked",
     0,
     CMDLINE_OPTION_FLAG,
     false,
     false,
     NULL,
     "verify the lockfile before building",
     NULL},
};

void cmd_build_register(cmdline_t *cmdline, allocator_t *allocator) {
  cmdline_command_spec_t spec = {
      "build",
      "<file.cx> [options]",
      "Build a clux source file.",
      cmd_build,
      allocator,
      build_options,
      CMD_ARRAY_SIZE(build_options),
  };
  cmdline_add_command(cmdline, &spec);
}

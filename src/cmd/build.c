#include "cbe/cbe.h"
#include "cmd/build.h"
#include "cmd/common.h"
#include "cmd/perf.h"
#include "cmd/toolchain.h"
#include "core/error.h"
#include "core/json.h"
#include "core/program.h"
#include "core/string.h"
#include "core/vec.h"
#include "engine/context.h"
#include "engine/diag.h"
#include "module/orchestrate.h"
#include "parser/node.h"
#include "parser/node_program.h"
#include "parser/parser.h"
#include "parser/program.h"
#include "sema/pipeline.h"
#include "sema/sema.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* perf 全局唯一定义点：归 cmd 层（CMD_SOURCE 同时进入 clux 与
   clux_test 链接闭包），main.c 经 cmd/perf.h extern 消费。 */
perf_state_t *g_perf_state;
uint32_t g_perf_parse_name;
uint32_t g_perf_json_name;
bool g_perf_report_enabled;

/* 前置声明：emit_c 成功路径（T1.5 纯 WARNING 透传）消费，定义在
   build 默认路径段。 */
static void build_print_diags(allocator_t *allocator, clux_context_t *ctx);

static char *read_source_file(allocator_t *allocator, const char *path) {
  FILE *file = fopen(path, "rb");
  if (!file) {
    return NULL;
  }
  if (fseek(file, 0, SEEK_END) != 0) {
    fclose(file);
    return NULL;
  }
  long length = ftell(file);
  if (length < 0) {
    fclose(file);
    return NULL;
  }
  rewind(file);
  char *source = allocator_alloc(allocator, (size_t)length + 1);
  size_t read = fread(source, 1, (size_t)length, file);
  fclose(file);
  if (read != (size_t)length) {
    allocator_free(allocator, (void **)&source);
    return NULL;
  }
  source[length] = '\0';
  return source;
}

static int emit_ast(allocator_t *allocator,
                    const cmdline_options_t *options,
                    const char *input) {
  char *source = read_source_file(allocator, input);
  if (!source) {
    fprintf(stderr, "error: cannot read '%s'\n", input);
    return 1;
  }
  perf_start(g_perf_state, g_perf_parse_name);
  parser_t *parser = create_parser(allocator, input, source);
  node_t *program = parser_read_program(allocator, parser);
  perf_end(g_perf_state, g_perf_parse_name);

  perf_start(g_perf_state, g_perf_json_name);
  json_writer_t *writer = create_json_writer(allocator, source);
  program_node_to_json(writer, program);
  string_t *json = json_writer_release(writer);
  delete_json_writer(&writer);
  perf_end(g_perf_state, g_perf_json_name);

  int status = 0;
  vec_t *errors = parser_get_error(parser);
  for (size_t i = 0; i < vec_get_size(errors); i++) {
    clux_error_t *error = (clux_error_t *)vec_get(errors, i);
    string_t *text = error_to_string(error, allocator);
    fprintf(stderr, "%s\n", string_get_data(text));
    delete_string(&text);
    status = 1;
  }

  const char *output = cmdline_options_get_string(options, "output");
  if (output) {
    FILE *file = fopen(output, "wb");
    if (!file) {
      fprintf(stderr, "error: cannot write '%s'\n", output);
      status = 1;
    } else {
      fwrite(string_get_data(json), 1, string_get_size(json), file);
      fputc('\n', file);
      fclose(file);
    }
  } else {
    fputs(string_get_data(json), stdout);
    fputc('\n', stdout);
  }

  delete_string(&json);
  delete_node(&program);
  delete_parser(&parser);
  allocator_free(allocator, (void **)&source);
  return status;
}

/* --emit-c 聚合链（M3-1/M3-2）：parser→sema(pipeline)→emit→cbe→落盘。
   sema 有错快速失败不进 cbe（诊断全量打印后返回）；产物分层由
   cbe_emit_program 布置——<out>/src/<name>.c+.h + <out>/runtime/cluxrt.c+.h，
   目录自包含可独立分发。 */
/* 输入路径词干（D8 验收：foo.cx → foo）：去目录、去 .cx 后缀。
   module_hash 不随改名（符号前缀稳定），仅文件名与 include guard
   随输入词干——guard 由 printer 消毒（非 alnum→'_'）。 */
static char *emit_c_stem(allocator_t *allocator, const char *input) {
  const char *base = input;
  for (const char *p = input; *p; p++) {
    if (*p == '/' || *p == '\\') {
      base = p + 1;
    }
  }
  size_t len = strlen(base);
  if (len > 3 && strcmp(base + len - 3, ".cx") == 0) {
    len -= 3;
  }
  char *stem = allocator_alloc(allocator, len + 1);
  if (!stem) {
    return NULL;
  }
  memcpy(stem, base, len);
  stem[len] = '\0';
  return stem;
}

static int emit_c(allocator_t *allocator,
                  const cmdline_options_t *options,
                  const char *input) {
  char *source = read_source_file(allocator, input);
  if (!source) {
    fprintf(stderr, "error: cannot read '%s'\n", input);
    return 1;
  }
  clux_context_t *ctx = create_clux_context(allocator);
  clux_sema_t *sema = sema_create(ctx, allocator);
  parser_t *parser = create_parser(allocator, input, source);
  node_t *ast = parser_read_program(allocator, parser);

  int status = 0;
  vec_t *perrs = parser_get_error(parser);
  if (!ast || (perrs && vec_get_size(perrs) != 0u)) {
    status = 1;
    size_t pn = perrs ? vec_get_size(perrs) : 0;
    for (size_t i = 0; i < pn; i++) {
      clux_error_t *pe = (clux_error_t *)vec_get(perrs, i);
      string_t *d = error_to_string(pe, allocator);
      fprintf(stderr, "%s\n", d ? string_get_data(d) : "?");
      delete_string(&d);
    }
  } else {
    node_t *final = pipeline_run(sema, ast);
    if (!final || clux_context_diag_has_error(ctx)) {
      status = 1;
      size_t n = clux_context_diag_count(ctx);
      for (size_t i = 0; i < n; i++) {
        string_t *d = clux_diag_to_string(
            (clux_diag_t *)clux_context_get_diag(ctx, i), allocator);
        fprintf(stderr, "%s\n", d ? string_get_data(d) : "?");
        delete_string(&d);
      }
    } else {
      /* US202612180001 T1.5：纯 WARNING 通道——has_error 不含 WARNING，
         成功（退出码 0）路径残余 WARNING/NOTE 仍须透传到 stderr。 */
      build_print_diags(allocator, ctx);
      program_t *program = pipeline_output(sema, final);
      if (!program) {
        fprintf(stderr, "error: pipeline output failed for '%s'\n", input);
        status = 1;
      } else {
        char *stem = emit_c_stem(allocator, input);
        if (stem && *stem) {
          program_set_module_name(program, stem);
          allocator_free(allocator, (void **)&stem);
        }
        const char *output = cmdline_options_get_string(options, "output");
        const char *out_dir = output ? output : "out";
        cbe_result_t result;
        if (cbe_emit_program(program, out_dir, allocator, &result)) {
          fprintf(stdout,
                  "%s\n%s\n",
                  string_get_data(result.c_path),
                  string_get_data(result.h_path));
        } else {
          status = 1;
          size_t n = result.errors ? vec_get_size(result.errors) : 0;
          for (size_t i = 0; i < n; i++) {
            clux_error_t *e = (clux_error_t *)vec_get(result.errors, i);
            string_t *d = error_to_string(e, allocator);
            fprintf(
                stderr, "%s\n", d ? string_get_data(d) : error_get_message(e));
            delete_string(&d);
          }
        }
        cbe_result_destroy(&result);
        delete_program(&program);
      }
    }
  }

  delete_parser(&parser);
  sema_destroy(&sema);
  delete_clux_context(&ctx);
  allocator_free(allocator, (void **)&source);
  return status;
}

/* ---- build 默认路径（US202612170003 delta-design §2.6/§5.1）---- */

/* allocator 通道字符串拷贝（源文件路径收集跨 cbe_result_destroy 存活）。 */
static char *build_strdup(allocator_t *allocator, const char *s) {
  size_t len = strlen(s) + 1;
  char *copy = (char *)allocator_alloc(allocator, len);
  if (copy != NULL) {
    memcpy(copy, s, len);
  }
  return copy;
}

/* context 托管诊断全量打印（orchestrate 四类 import 诊断透传，规则 5；
   US202612180001 T1.5 起兼作纯 WARNING 透传——has_error 不含 WARNING，
   成功路径调用本函数只打 WARNING/NOTE，退出码不受影响）。 */
static void build_print_diags(allocator_t *allocator, clux_context_t *ctx) {
  size_t n = clux_context_diag_count(ctx);
  for (size_t i = 0; i < n; i++) {
    string_t *d = clux_diag_to_string(
        (clux_diag_t *)clux_context_get_diag(ctx, i), allocator);
    fprintf(stderr, "%s\n", d ? string_get_data(d) : "?");
    delete_string(&d);
  }
}

/* build_run 管线：orchestrate → 逐 program cbe_emit_program 同一 <out>
   （cluxrt 覆盖写单份幂等）→ toolchain_probe → bin 单命令编译链接 →
   产物路径打印。任一阶段诊断全量打印后快速失败，杜绝编译调用。 */
static int build_run(allocator_t *allocator,
                     const cmdline_options_t *options,
                     const char *input) {
  clux_context_t *ctx = create_clux_context(allocator);
  vec_t *programs = NULL;
  int status = 0;
  if (module_orchestrate(allocator, ctx, input, &programs) != 0) {
    build_print_diags(allocator, ctx);
    status = 1;
  } else {
    /* US202612180001 T1.5：orchestrate 无错时残余诊断只可能是
       WARNING/NOTE，透传到 stderr 且不改变退出码。 */
    build_print_diags(allocator, ctx);
    const char *output = cmdline_options_get_string(options, "output");
    const char *out_dir = output ? output : "out";
    char *stem = emit_c_stem(allocator, input);

    /* emit 循环：全部 program 落同一 <out>，src 下 .c 路径收集入编译
       输入集合（路径拷贝，跨 cbe_result_destroy 存活）。 */
    vec_t *src_files = create_vec(allocator);
    size_t n = vec_get_size(programs);
    for (size_t i = 0; i < n && status == 0; i++) {
      program_t *prog = (program_t *)vec_get(programs, i);
      cbe_result_t result;
      if (cbe_emit_program(prog, out_dir, allocator, &result)) {
        char *cpath = build_strdup(allocator, string_get_data(result.c_path));
        if (cpath != NULL) {
          vec_push(src_files, cpath);
        }
        cbe_result_destroy(&result);
      } else {
        status = 1;
        size_t en = result.errors ? vec_get_size(result.errors) : 0;
        for (size_t j = 0; j < en; j++) {
          clux_error_t *e = (clux_error_t *)vec_get(result.errors, j);
          string_t *d = error_to_string(e, allocator);
          fprintf(
              stderr, "%s\n", d ? string_get_data(d) : error_get_message(e));
          delete_string(&d);
        }
        cbe_result_destroy(&result);
      }
    }

    if (status == 0 && stem != NULL && *stem != '\0') {
      /* cluxrt 单份：最后一个 emit 覆盖写入的副本即编译输入。 */
      char rt_path[1024];
      snprintf(rt_path, sizeof(rt_path), "%s/runtime/cluxrt.c", out_dir);
      char *rt = build_strdup(allocator, rt_path);
      if (rt != NULL) {
        vec_push(src_files, rt);
      }

      toolchain_t tc;
      char *err = NULL;
      if (!toolchain_probe(allocator, &tc, &err)) {
        fprintf(stderr, "error: %s\n", err ? err : "out of memory");
        allocator_free(allocator, (void **)&err);
        status = 1;
      } else {
        build_compile_cfg_t cfg;
        cfg.mode = BUILD_MODE_BIN;
        cfg.release = cmdline_options_get_flag(options, "release");
        cfg.out_dir = out_dir;
        cfg.stem = stem;
        cfg.src_files = src_files;
        cfg.cflags_env = getenv("CFLAGS");

        vec_t *argv = create_vec(allocator);
        toolchain_build_compile_cmd(allocator, &tc, &cfg, argv);
        char *spawn_err = NULL;
        if (!toolchain_spawn(
                allocator, &tc, argv, false, "compile and link", &spawn_err)) {
          fprintf(
              stderr, "error: %s\n", spawn_err ? spawn_err : "out of memory");
          allocator_free(allocator, (void **)&spawn_err);
          status = 1;
        } else {
          /* 产物路径：Windows 显带 .exe 后缀（posix 无后缀）。 */
          char artifact[1024];
#ifdef _WIN32
          snprintf(artifact, sizeof(artifact), "%s/%s.exe", out_dir, stem);
#else
          snprintf(artifact, sizeof(artifact), "%s/%s", out_dir, stem);
#endif
          fprintf(stdout, "%s\n", artifact);
        }
        toolchain_argv_free(allocator, argv);
        delete_vec(&argv);
        toolchain_destroy(allocator, &tc);
      }
    } else if (status == 0) {
      fprintf(stderr, "error: cannot derive module stem from '%s'\n", input);
      status = 1;
    }

    while (vec_get_size(src_files) > 0) {
      char *path = (char *)vec_erase(src_files, vec_get_size(src_files) - 1);
      allocator_free(allocator, (void **)&path);
    }
    delete_vec(&src_files);
    allocator_free(allocator, (void **)&stem);

    while (vec_get_size(programs) > 0) {
      program_t *prog =
          (program_t *)vec_erase(programs, vec_get_size(programs) - 1);
      delete_program(&prog);
    }
    delete_vec(&programs);
  }
  delete_clux_context(&ctx);
  return status;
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

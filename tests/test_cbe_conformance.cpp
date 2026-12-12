/* test_cbe_conformance.cpp——M2-7a conformance 语料门禁（US202612100001）。
   逐文件跑 parse → pipeline_run（19 层全量）→ pipeline_output →
   cbe_emit_program：前三段为硬门禁——语料须与当前语言形态同步，
   parse 与 pipeline 零错误；cbe 段仅报告，失败不阻塞门禁。
   cbe 失败分两类（2026-12-11 裁决）：已知缓议面（模板 rest/参数包、
   metadata 装饰器/反射、位域——实现与设计有 gap，各自后续单独立项，
   命中预期诊断打印 known deferred face，见 kDeferredFaces）与其余
   unexpected face（新失败面，回归信号）。
   08-modules 排除：多文件 import 语义归 M3-2 build 聚合，单文件
   pipeline 必然失败（undefined 跨文件符号），不在本门禁范围。 */
#include "cbe/cbe.h"
#include "core/allocator.h"
#include "core/error.h"
#include "core/program.h"
#include "engine/context.h"
#include "engine/diag.h"
#include "parser/parser.h"
#include "parser/program.h"
#include "sema/pipeline.h"
#include "sema/sema.h"
#include <cstring>
#include <fstream>
#include <gtest/gtest.h>
#include <sstream>
#include <string>
#include <vector>

namespace {

/* 已知缓议面（2026-12-11 用户裁决，各自后续单独立项）：
   cbe 失败且错误文本命中 expect_diag → 打印 known deferred face；
   缓议文件意外 CBE 通过 → 打印 resolved 提示（立项可回收）；
   其余文件 cbe 失败 → unexpected face（真回归信号）。 */
struct DeferredFace {
  const char *rel;
  const char *expect_diag;
  const char *backlog;
};

static const DeferredFace kDeferredFaces[] = {
    {"06-generics.cx",
     "rest expression",
     "templates: rest param / value pack C channel"},
    {"09-metadata.cx",
     /* #529 起装饰器在入口常驻趟被冻结白名单拦截（早于 transform
        的常量初始化器拒绝），错误文本随拦截点前移同步。 */
     "decorator",
     "metadata: decorator initializer / reflection C channel"},
    {"10-bitfields.cx",
     "bitfield statement",
     "bitfields: storage+accessor C channel (design-impl gap)"},
};

static const DeferredFace *find_deferred(const std::string &rel) {
  for (const DeferredFace &f : kDeferredFaces) {
    if (rel == f.rel) {
      return &f;
    }
  }
  return nullptr;
}

std::string read_corpus(const std::string &rel) {
  std::ifstream in(std::string(CLUX_SOURCE_DIR) + "/conformance/" + rel);
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

/* 单文件全链路探针：parse+pipeline 零错误返回 true（门禁判据）；
   cbe_emit_program 结果只打印诊断报告——失败路径也是 M2-7b 调研
   数据，不参与门禁判定。资源全路径释放，失败分支同样清理。 */
bool probe_file(const std::string &rel) {
  std::string src = read_corpus(rel);
  if (src.empty()) {
    std::cout << "=== " << rel << " === CORPUS MISSING\n";
    return false;
  }
  allocator_t *a = create_allocator(malloc, free);
  clux_context_t *ctx = create_clux_context(a);
  clux_sema_t *sema = sema_create(ctx, a);
  parser_t *p = create_parser(a, rel.c_str(), src.c_str());
  node_t *ast = parser_read_program(a, p);
  bool pass = true;
  if (!ast || vec_get_size(parser_get_error(p)) != 0u) {
    pass = false;
    std::cout << "=== " << rel << " === PARSE FAIL\n";
    vec_t *perrs = parser_get_error(p);
    size_t pn = perrs ? vec_get_size(perrs) : 0;
    for (size_t i = 0; i < pn; i++) {
      clux_error_t *pe = (clux_error_t *)vec_get(perrs, i);
      string_t *d = error_to_string(pe, a);
      std::cout << "  perr[" << i << "]:\n"
                << (d ? string_get_data(d) : "?") << "\n";
      delete_string(&d);
    }
  } else {
    node_t *final = pipeline_run(sema, ast);
    if (!final || clux_context_diag_has_error(ctx)) {
      pass = false;
      std::cout << "=== " << rel << " === PIPELINE FAIL\n";
      size_t n = clux_context_diag_count(ctx);
      for (size_t i = 0; i < n; i++) {
        string_t *d = clux_diag_to_string(
            (clux_diag_t *)clux_context_get_diag(ctx, i), a);
        std::cout << "  diag[" << i << "]: " << (d ? string_get_data(d) : "?")
                  << "\n";
        delete_string(&d);
      }
    } else {
      program_t *program = pipeline_output(sema, final);
      if (!program) {
        pass = false;
        std::cout << "=== " << rel
                  << " === OUTPUT FAIL (pipeline_output NULL)\n";
      } else {
        cbe_result_t result;
        /* 按语料名分目录落盘：编译验证批（M2-7b）逐语料取产物做
           cc -std=c11 -Wall -Wextra 门禁。 */
        std::string out_dir = std::string(CLUX_TEST_TMP_DIR) +
                              "/cbe_conf_probe/" +
                              rel.substr(0, rel.rfind('.'));
        bool ok = cbe_emit_program(program, out_dir.c_str(), a, &result);
        const DeferredFace *deferred = find_deferred(rel);
        if (ok) {
          std::cout << "=== " << rel << " === CBE OK";
          if (deferred) {
            std::cout << " (deferred face resolved? backlog: "
                      << deferred->backlog << ")";
          }
          std::cout << ": "
                    << (result.c_path ? string_get_data(result.c_path) : "?")
                    << "\n";
        } else {
          /* 已知缓议面判定：任一错误文本含预期诊断即归类。 */
          bool known = false;
          size_t n = result.errors ? vec_get_size(result.errors) : 0;
          if (deferred) {
            for (size_t i = 0; i < n && !known; i++) {
              clux_error_t *e = (clux_error_t *)vec_get(result.errors, i);
              const char *msg = e ? error_get_message(e) : nullptr;
              if (msg && std::strstr(msg, deferred->expect_diag)) {
                known = true;
              }
            }
          }
          std::cout << "=== " << rel << " === CBE FAIL ("
                    << (known ? "known deferred face — backlog: "
                              : "unexpected face:\n");
          if (known) {
            std::cout << deferred->backlog << "):\n";
          }
          for (size_t i = 0; i < n; i++) {
            clux_error_t *e = (clux_error_t *)vec_get(result.errors, i);
            string_t *d = error_to_string(e, a);
            std::cout << "  err[" << i << "]:\n"
                      << (d ? string_get_data(d) : error_get_message(e))
                      << "\n";
            delete_string(&d);
          }
        }
        cbe_result_destroy(&result);
        delete_program(&program);
      }
    }
  }
  delete_parser(&p);
  sema_destroy(&sema);
  delete_clux_context(&ctx);
  delete_allocator(&a);
  return pass;
}

} // namespace

TEST(CbeConformanceGate, ParseAndPipelineClean) {
  /* 08-modules/main.cx 排除（多文件 import 归 M3-2 build 聚合）。 */
  static const char *const kCorpus[] = {
      "01-lexical.cx",
      "02-types.cx",
      "03-declarations.cx",
      "03-magic.cx",
      "04-statements.cx",
      "05-expressions.cx",
      "06-generics.cx",
      "09-metadata.cx",
      "10-bitfields.cx",
      "11-testing.cx",
  };
  for (const char *rel : kCorpus) {
    EXPECT_TRUE(probe_file(rel)) << "corpus out of sync: " << rel;
  }
}

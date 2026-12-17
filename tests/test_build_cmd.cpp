/* build 子命令黑盒测试（US202612170003 T2.3）：真 CLI 子进程跑 clux.exe，
   断言三面——--mode 按未知选项既有报错形态拒绝（本 story 不注册该选项，
   库模式 story 恢复）、emit 后诊断不进编译调用（源含 sema 错误：stderr
   透传诊断 + 零 exe 产物，规则 7/诊断通道快速失败）、orchestrate 失败
   透传（import 未解析：诊断全量打印后快速失败，规则 5）。
   黑盒走 system() 子进程而非进程内调用：cmd 入口读全局 cmdline 状态且
   main() 独占装配，测试进程不可复入。CWD 为 build 目录（ctest 运行目录），
   clux.exe 相对路径可直接解析。 */
#include "core/allocator.h"

#include <gtest/gtest.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

#ifdef _WIN32
#define EXE_SUFFIX ".exe"
#else
#define EXE_SUFFIX ""
#endif

namespace {

std::string read_file_or_empty(const char *path) {
  FILE *f = fopen(path, "rb");
  if (!f) {
    return "";
  }
  fseek(f, 0, SEEK_END);
  long len = ftell(f);
  rewind(f);
  std::vector<char> buf(len > 0 ? (size_t)len + 1 : 1, '\0');
  if (len > 0) {
    size_t read = fread(buf.data(), 1, (size_t)len, f);
    buf[read] = '\0';
  }
  fclose(f);
  return std::string(buf.data());
}

void write_file(const char *path, const char *content) {
  FILE *f = fopen(path, "wb");
  ASSERT_NE(f, nullptr) << "cannot write " << path;
  fputs(content, f);
  fclose(f);
}

/* 黑盒运行 clux.exe；返回 exit code，stdout/stderr 落捕档回填。Windows
   cmd.exe 引号规则：命令含引号时整条须包一对额外引号，否则 cmd /c 解析
   错位（"The process cannot access the file..."）。 */
int run_clux(const std::string &args, std::string *out, std::string *err) {
  std::string dir = CLUX_TEST_TMP_DIR;
  std::string out_path = dir + "/build_cmd_stdout.txt";
  std::string err_path = dir + "/build_cmd_stderr.txt";
  /* Windows cmd.exe 引号规则：命令含引号时整条须包一对额外引号，否则
     cmd /c 解析错位；posix sh -c 无此规则，直接拼接即可。 */
#ifdef _WIN32
  std::string cmd = "\"clux" EXE_SUFFIX " " + args + " >\"" + out_path +
                    "\" 2>\"" + err_path + "\"\"";
#else
  std::string cmd = "./clux " + args + " >\"" + out_path + "\" 2>\"" +
                    err_path + "\"";
#endif
  int code = system(cmd.c_str());
  if (out != nullptr) {
    *out = read_file_or_empty(out_path.c_str());
  }
  if (err != nullptr) {
    *err = read_file_or_empty(err_path.c_str());
  }
  return code;
}

} /* namespace */

/* --mode 未注册：走 cmdline 既有「unknown option」报错形态（T2.3 ①；
   --mode 随库模式 story 注册，届时本用例改断言合法值分派）。 */
TEST(BuildCmdTest, ModeOptionRejectedAsUnknown) {
  std::string dir = CLUX_TEST_TMP_DIR;
  std::string cx = dir + "/cmd_mode.cx";
  write_file(cx.c_str(),
             "export func main(args: []str): i32 {\n"
             "    return 0;\n"
             "}\n");
  std::string out;
  std::string err;
  int code = run_clux("build --mode bin \"" + cx + "\" -o \"" + dir +
                          "/cmd_mode_out\"",
                      &out,
                      &err);
  EXPECT_NE(code, 0);
  EXPECT_NE(err.find("unknown option '--mode'"), std::string::npos)
      << "stderr: " << err;
  /* 未进编译调用：零 exe 产物。 */
  EXPECT_EQ(read_file_or_empty((dir + "/cmd_mode_out/main" EXE_SUFFIX).c_str()),
            "");
}

/* 源含 sema 错误：诊断 stderr 透传 + 快速失败，不产 exe（规则 7——
   编译调用杜绝在诊断后发生）。 */
TEST(BuildCmdTest, SemaErrorSkipsCompilerInvocation) {
  std::string dir = CLUX_TEST_TMP_DIR;
  std::string cx = dir + "/cmd_semerr.cx";
  write_file(cx.c_str(),
             "export func main(args: []str): i32 {\n"
             "    var x: i32 = \"not a number\";\n"
             "    return x;\n"
             "}\n");
  std::string out;
  std::string err;
  int code = run_clux(
      "build \"" + cx + "\" -o \"" + dir + "/cmd_semerr_out\"", &out, &err);
  EXPECT_NE(code, 0);
  EXPECT_NE(err.find("error"), std::string::npos) << "stderr: " << err;
  /* 快速失败：无编译产物（目录不建 exe）。 */
  EXPECT_EQ(read_file_or_empty(
                (dir + "/cmd_semerr_out/cmd_semerr" EXE_SUFFIX).c_str()),
            "");
}

/* orchestrate 失败（import 路径不可解析）：四类 import 诊断透传 +
   快速失败（规则 5——context 托管诊断全量打印，调用方 build_print_diags）。 */
TEST(BuildCmdTest, OrchestrateFailurePassesDiagnosticsThrough) {
  std::string dir = CLUX_TEST_TMP_DIR;
  std::string cx = dir + "/cmd_badimport.cx";
  write_file(cx.c_str(),
             "import helper from \"./does_not_exist\";\n"
             "export func main(args: []str): i32 {\n"
             "    return 0;\n"
             "}\n");
  std::string out;
  std::string err;
  int code = run_clux(
      "build \"" + cx + "\" -o \"" + dir + "/cmd_badimport_out\"", &out, &err);
  EXPECT_NE(code, 0);
  EXPECT_NE(err.find("error"), std::string::npos) << "stderr: " << err;
  EXPECT_EQ(read_file_or_empty(
                (dir + "/cmd_badimport_out/cmd_badimport" EXE_SUFFIX).c_str()),
            "");
}

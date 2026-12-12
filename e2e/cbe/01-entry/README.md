# 01-entry — 入口协议

## 测什么

M2-6 入口协议（D6）的最小端到端形态：`clux build --emit-c` 对带
`export func main(args: []str): i32` 的单文件走完 parser → pipeline →
cbe 全链，产物落 `<out>/src/main.{c,h}` + `<out>/runtime/cluxrt.{c,h}`。

## 期望编译器行为

- 产物按输入词干命名（`main.cx` → `main.c` / `main.h`，D8 验收）
- include guard 按词干消毒：`_MAIN_H`
- `.c` 首行 include 词干头，次行经 `"runtime/cluxrt.h"` 锚定 `-I<out>`
- clux main 映射为模块前缀符号 `fc0ecd69_main`（`main` 模块 hash 稳定）
- 入口模块生成 `cluxrt_entry` 跳板：argc/argv 包装成 `clux_slice_str`
  胖指针后转调前缀 main；C `main` 由 cluxrt 提供，不在产物内
- `[]str` 参数走 `(void)args;` 显式 unused 参数处置，严格 C11 零警告

## 运行期望

```
run_exit=42
```

链接 cluxrt 运行，退出码 = clux main 返回值 42。

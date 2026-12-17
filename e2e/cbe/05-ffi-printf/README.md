# 05-ffi-printf — FFI extern 通道 + 多模块 e2e 门禁

## 测什么

US202612170002 F-03（§5.27 规则 1/2/6/7）：FFI extern 三声明的端到端
黑盒形态——`extern lib libc from "*"` + `extern cfunc libc::printf(fmt:
str, ...): i32` 经 `clux build --emit-c` 渲染自包含原型，调用点裸名直连
C 符号；variadic 实参超额放行（T2.2 交验分流）；多模块门禁（#598 收口）
——main.cx import 辅助模块 helper.cx，两翻译单元分别 emit 后统一
cc 编译 + 链接 + 运行。

## 期望编译器行为

- extern lib 零渲染（纯 clux 侧登记）；extern cfunc 声明方 .c 渲染
  自包含原型 `extern int32_t printf(const char *fmt, ...);`
- **隔离不变式**：产物零标准库 IO 头（golden 逐字节钉死——无 stdio.h，
  include 链只有 stdbool/stddef/stdint + cluxrt.h + 模块头镜像）
- import 镜像（§5.25 规则 1a）：`import helper from "./helper"` →
  main.c/main.h 均出 `#include "src/helper.h"`（相对 `-I<out>` 锚点）
- 两模块落盘同构：`out/src/main.{c,h}` + `out/src/helper.{c,h}`，
  runtime/cluxrt.{c,h} 单份自包含
- `_ = printf(...)` 走 STMT_DISCARD（US202612170002 T2.2 sema 转写）
  → cbe 渲染 `(void)(printf(...));`

## 运行期望

```
run_exit=0
run_stdout=clux ffi: str=printf num=42
```

两翻译单元 + cluxrt 链接运行，stdout 输出
`clux ffi: str=printf num=42`（格式符只用 %s/%d，无平台相关格式符），
退出码 0。

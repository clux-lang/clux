# cbe 端到端黑盒用例（US202612100001 M3）

## 目录约定

每个用例一个目录（`NN-name/`），main.cx 为必有入口；多模块用例可再放
辅助模块（如 `helper.cx`，与 main.cx 平铺同级）。文件角色：

| 文件 | 角色 |
| ---- | ---- |
| `*.cx` | clux 输入源码（完全黑盒：目录内全部 `.cx` 各自经 `clux build --emit-c --output <同一out>` 进入编译器；`main.cx` 必有） |
| `*.c` / `*.h` | emit-c 预期产物（golden，逐字节比对 `out/src/` 下同名产物） |
| `README.md` | 用例说明：测什么、期望编译器行为，可含机器可读期望行 |

`README.md` 中的机器可读期望行（驱动脚本读取；两者可并列）：

```
run_exit=<N>       # 链接运行期望退出码
run_stdout=<...>   # 链接运行期望 stdout（声明值不含尾换行）
```

`run_stdout` 协议：声明值与实际 stdout 逐字节比对——实际输出剥除末尾
单个 `\n`（Windows `\r\n` 行尾视作单个换行）；先断言输出再断言退出码。
任一声明即触发链接运行；都缺省则只做编译验证不运行。

## 驱动方式

```bash
scripts/cbe_e2e.sh           # 全部用例；产物落 build/tmp/cbe_e2e/<case>/
```

脚本对每个用例依次执行：

1. **黑盒 emit-c（多模块）**：用例目录全部 `*.cx` 逐一 `clux build <cx> --emit-c --output build/tmp/cbe_e2e/<case>`（产物落 `<out>/src/<词干>.c|.h`，布局同构）
2. **产物比对**：用例目录每个 golden（`*.c`/`*.h`）与 `<out>/src/` 下同名产物逐字节 diff；`runtime/cluxrt.{c,h}` 存在性检查
3. **编译验证**：`<out>/src/*.c` 每个翻译单元 `cc -std=c11 -Wall -Wextra -Werror -I<out> -c`
4. **链接运行**（声明了 `run_exit` 或 `run_stdout` 的用例）：`cc -std=c11 -I<out> <out>/src/*.c <out>/runtime/cluxrt.c -o app` 后运行，先断言 stdout（若声明）再断言退出码

## 现阶段判定范围

- emit-c 输出符合预期（golden diff 零差异）
- C 编译器对产物的编译结果符合预期（严格 C11 零警告）
- 声明的运行用例：stdout 逐字节正确（若声明）+ 退出码正确

## 用例清单

- [01-entry](01-entry/) — 入口协议：export main 标准签名、模块前缀符号、`cluxrt_entry` 跳板
- [02-visibility](02-visibility/) — 可见性映射：export 外部链接进 `.h`，非导出函数 `static` 不进 `.h`
- [03-bitfields](03-bitfields/) — 位域布局：`i1..iN` 位成员渲染与 ABI 布局钉死
- [04-magic](04-magic/) — magic 消费点固化：class + magic 经 mount 固化后全部以普通调用形态进入 C 产物（输出树零 magic 派发形态）
- [05-ffi-printf](05-ffi-printf/) — FFI extern 三声明（printf variadic）+ 多模块门禁：import include 镜像、隔离不变式（零标准库 IO 头）、双翻译单元链接运行 stdout 断言
- [09-decorated-func](09-decorated-func/) — func 装饰器态 a 物化（US202612190002 T3.3）：[[add100]] func raw 声明期双实体物化，cbe 零装饰器残渲染 + 链接运行包装语义断言（raw=105）

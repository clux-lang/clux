# cbe 端到端黑盒用例（US202612100001 M3）

## 目录约定

每个用例一个目录（`NN-name/`），内含四个文件：

| 文件 | 角色 |
| ---- | ---- |
| `main.cx` | clux 输入源码（完全黑盒：只经 `clux build --emit-c` CLI 进入编译器） |
| `main.c` | emit-c 预期产物（golden，逐字节比对 `out/src/main.c`） |
| `main.h` | emit-c 预期头文件（golden，逐字节比对 `out/src/main.h`） |
| `README.md` | 用例说明：测什么、期望编译器行为，可含机器可读期望行 |

`README.md` 中的机器可读期望行（驱动脚本 `grep` 读取）：

```
run_exit=<N>   # 链接运行期望退出码；缺省只做编译验证不运行
```

## 驱动方式

```bash
scripts/cbe_e2e.sh           # 全部用例；产物落 build/tmp/cbe_e2e/<case>/
```

脚本对每个用例依次执行：

1. **黑盒 emit-c**：`clux build e2e/cbe/<case>/main.cx --emit-c --output build/tmp/cbe_e2e/<case>`
2. **产物比对**：`src/main.c` / `src/main.h` 与 golden 逐字节 diff；`runtime/cluxrt.{c,h}` 存在性检查
3. **编译验证**：`cc -std=c11 -Wall -Wextra -Werror -I<out> -c <out>/src/main.c`
4. **链接运行**（声明了 `run_exit` 的用例）：`cc -std=c11 -I<out> <out>/src/main.c <out>/runtime/cluxrt.c -o app` 后运行断言退出码

## 现阶段判定范围

- emit-c 输出符合预期（golden diff 零差异）
- C 编译器对产物的编译结果符合预期（严格 C11 零警告；声明的运行用例退出码正确）

## 用例清单

- [01-entry](01-entry/) — 入口协议：export main 标准签名、模块前缀符号、`cluxrt_entry` 跳板
- [02-visibility](02-visibility/) — 可见性映射：export 外部链接进 `.h`，非导出函数 `static` 不进 `.h`

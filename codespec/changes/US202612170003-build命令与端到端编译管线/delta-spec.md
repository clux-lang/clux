# US202612170003 Spec 增量设计

> 本文档描述对全量 SPEC.md 的增量变更，使用 ADDED/MODIFIED/REMOVED 标记。
> 完成后需合并到全量 SPEC.md 中。

---

## ADDED Requirements

### 5.28 build 命令与端到端编译管线（US202612170003）

> 承接：§5.16（emit-c 选项）、§5.25（C 后端验收注记）、§5.26（modules 会话
> 级化）、§5.27（FFI extern C 消费通道与 e2e 门禁）。本节将 e2e 门禁已验证的
> "emit→cc→链接→运行" shell 原型内化为 `clux build` 产品路径。

#### 5.28.1 业务规则

1. **编译工具链嗅探**：build 编译阶段必须按下述顺序确定 C 编译器——`CC`
   环境变量（若设置且可执行）＞ `clang` ＞ `gcc` ＞ `cc`。归档工具嗅探
   （`AR` ＞ `llvm-ar` ＞ `ar`）随 staticlib 库模式一并暂缓另立项
   （2026-12-17 裁决，见规则 4 暂缓注记）。
   - **验收条件**：`CC=<path>` 指向合法编译器 → build 使用该编译器
   - **验收条件**：无 `CC` 且 `clang` 在 PATH → 使用 `clang`
   - **验收条件**：全部候选不可用 → build 失败并报明确英文诊断，列出全部
     已尝试候选与 `CC`/`AR` 覆盖提示（如 `no C compiler found: tried
     clang, gcc, cc (set CC to override)`），退出码非 0
   - **验收条件**：`CC` 指向的路径不可执行 → 同上诊断形态（不静默回退到
     PATH 嗅探）

2. **编译选项组装协议**：build 必须在编译调用中强制追加致命项——
   `-std=c11` 与 cluxrt include 路径（`-I<out>`）；`CFLAGS` 环境变量的
   内容被尊重并以追加方式并入（优化级别、`-g` 等可自定义），但**不得**
   覆盖致命项。
   - **验收条件**：`CFLAGS="-std=c99"` 时编译命令仍以 C11 语义编译
     （致命项后置生效）
   - **验收条件**：`CFLAGS="-O3"` 时该优化级别生效（档位默认值被用户
     显式覆盖）
   - **验收条件**：`CFLAGS` 含空格/多 flag 原样拆分并入，不破坏致命项

3. **编译档位**：build 必须提供两档——默认 **debug** 档（`-g -O0 -Wall
   -Wextra`，不含 `-Werror`）；`--release` 切 **release** 档（`-O2`，
   警告集与 debug 档一致）。
   - **验收条件**：默认调用 → 编译命令含 `-g -O0 -Wall -Wextra`、不含
     `-Werror`
   - **验收条件**：`--release` → 编译命令含 `-O2`、不含 `-Werror`
   - **禁止项**：build 默认值不得引入 `-Werror`——零警告标准归 e2e 门禁
     （§5.27 规则 7），不进用户日常 build

4. **编译模式**：本 story build 仅支持 **bin** 模式（默认且唯一，不注册
   `--mode` 选项）；`cdylib`/`staticlib` 库模式及 `--mode` 选项**整体暂缓
   另立项**（2026-12-17 用户裁决）。
   - **验收条件**：bin（默认）→ 链接产出可执行文件 `<stem>`（Windows 宿主
     自动 `.exe` 后缀），产物可运行
   - **暂缓依据**：库模式验收"产物可被第三方 C 程序链接消费"的前置缺口
     =C API 导出系统——cfunc 函数定义（cbe 现状拒绝）、裸名导出（clux 名
     与编译后名一致；现状 C 符号统一模块前缀）、符号冲突检查、extern "C"
     类 C 链接关键字均未支持；现状下库产物可链接但不构成真正 C API
   - **暂缓注记**：库模式恢复时须闭环原禁止项——`cdylib`/`staticlib`
     模式不生成 `main` 跳板调用（入口函数按普通导出函数处理，经 cbe 入口
     参数化 gen_entry=false）

5. **多模块聚合**：build 必须基于 orchestrate 模块图聚合入口 `.cx` 的
   import 闭包——闭包内全部模块 emit 到同一 `<out>/src/`（
   `<out>/src/<词干>.c|.h` 同构布局，§5.24 布局契约）后整批编译链接；
   `cluxrt` 必须以单份参与链接（`<out>/runtime/cluxrt.{c,h}` 落盘副本或
   源码树 runtime，二选一经设计定夺，规格只约束"单份、include 契约不破"
   ）。
   - **验收条件**：入口含 `import`（含 FFI extern 声明，§5.27 形态）→
     一条 `clux build main.cx` 产出含全部依赖的可执行文件
   - **验证条件**：import 目标缺失/循环 → orchestrate 既有诊断（§5.24
     四类快速失败）原样透传，build 不重复诊断
   - **验收条件**：`--emit-c` 行为零变动（单文件/既有语义不变）

6. **产物与中间产物约定**：`--output`（默认 `./out`）为目录，承载 C 产物
   （`src/`、`runtime/`）与最终二进制产物；**C 中间产物默认保留**——
   编译失败时已完成产物不清理（便于诊断重跑）。
   - **验收条件**：build 成功 → `<out>` 下 C 产物与二进制产物并存
   - **验收条件**：编译失败 → `<out>/src/` 已 emit 的产物保留
   - **验收条件**：`--output` 指向不存在目录 → 按需创建（与 cbe_emit_program
     既有行为对齐），创建失败报英文诊断

7. **诊断通道与快速失败**：sema/cbe 诊断存在时必须杜绝进入编译调用
   （沿 §5.16 emit-c 既有先例全量打印后返回）；编译/链接/归档失败必须
   原样透传子进程 stderr 并附加 clux 侧一行定位（失败阶段与翻译单元）；
   cbe known deferred face（模板/metadata，§5.21 分类）报错文本 build 侧
   **零改写**只透传。
   - **验收条件**：源含 sema 错误 → 无任何编译器调用发生
   - **验收条件**：源触发 cbe deferred face → 报错文本与 `--emit-c` 通道
     逐字节一致
   - **验收条件**：翻译单元编译失败 → stderr 含编译器原始输出 + clux
     定位行，退出码非 0

8. **嗅探风格保护**：嗅探到 MSVC 风格编译器（`cl`/`clang-cl`/`CC` 指向
   MSVC 目标三元组）时必须显式拒绝（英文诊断 `MSVC-style compilers are
   not supported yet`），**禁止**误用 GCC 风格 flag 调用。
   - **验收条件**：`CC=cl` → 拒绝诊断，无编译调用
   - **验收条件**：`CC=<gcc 形态>` → 正常使用

#### 5.28.2 交互流程

```mermaid
sequenceDiagram
    participant User as 用户
    participant CLI as clux build
    participant Graph as orchestrate 模块图
    participant CBE as cbe_emit_program
    participant TC as 工具链嗅探
    participant CC as C 编译器/ar

    User->>CLI: clux build main.cx [--release] [-o DIR]
    activate CLI
    CLI->>Graph: 构建 import 闭包
    Graph-->>CLI: 模块序列（缺失/循环→既有诊断透传，终止）
    CLI->>CBE: 全闭包 emit 到 <out>/src
    CBE-->>CLI: src/*.c|.h + runtime/（诊断→打印，终止）
    CLI->>TC: CC 环境变量 + PATH 嗅探
    TC-->>CLI: 编译器/归档工具（全失败→诊断，终止）
    CLI->>CC: cc -std=c11 -I<out> [档位] [CFLAGS] <out>/src/*.c <out>/runtime/cluxrt.c
    CC-->>CLI: 产物（失败→stderr 透传 + 定位行，终止）
    CLI-->>User: 产物路径 + 退出码 0
    deactivate CLI
```

#### 5.28.3 异常场景

1. **场景：工具链嗅探全失败**
   - **触发条件**：`CC` 未设置或不可执行，且 PATH 无 clang/gcc/cc
   - **系统行为**：build 在 emit 之后、编译调用之前快速失败
   - **用户感知**：`error: no C compiler found: tried clang, gcc, cc (set CC to override)`（文案形态，最终以设计定稿为准），退出码非 0

2. **场景：编译失败**
   - **触发条件**：翻译单元或链接阶段编译器报错
   - **系统行为**：透传编译器 stderr + clux 侧定位行；`<out>` 已有产物保留
   - **用户感知**：编译器原始诊断 + clux 定位行，退出码非 0

3. **场景：MSVC 风格编译器被嗅探命中**
   - **触发条件**：`CC=cl` 或 PATH 仅含 MSVC 形态工具
   - **系统行为**：显式拒绝，不发起 GCC 风格调用
   - **用户感知**：MSVC 未支持诊断，退出码非 0

4. **场景：`--mode` 选项未注册（库模式暂缓）**
   - **触发条件**：用户传入 `--mode`（cdylib/staticlib 连同 C API 导出
     系统另立项，本 story 不注册该选项）
   - **系统行为**：选项解析层按未知选项既有惯例报错（不进入 emit 编排）
   - **用户感知**：未知选项英文诊断，退出码非 0

## MODIFIED Requirements

### 5.27 FFI extern C 消费通道与 variadic 语义

#### 5.27.1 业务规则

7. **多模块 e2e 门禁**：（规则正文不变）注记追加——build 命令（§5.28）
   落地后，e2e 门禁（scripts/cbe_e2e.sh 独立 shell 管线）作为 golden diff
   防回归闸门的地位**不变**；build 命令冒烟门禁（bin 可运行）为并行的
   补充验收通道，两者互不替代。
   - **验收条件**（追加）：build 批次提交不得修改 scripts/cbe_e2e.sh 的
     判定逻辑与既有用例语义

## REMOVED Requirements

### build 命令 `--keep-c` flag

**删除原因**：§5.28 规则 6 确定 C 中间产物默认保留后，`--keep-c` 语义
（编译后保留 C）成为默认行为，flag 冗余。

**迁移路径**：`--keep-c` 当前为已注册未消费 flag（无行为）；删除前 grep
脚本/测试/文档确认零消费者；若有外部消费者，保留 flag 注册为不消费的
兼容占位（与 `--locked` 同等待遇）并在此注记。

---

## 数据约束变更

无——build 管线不引入新的持久化数据对象；`<out>` 目录布局沿用 §5.24
cbe 产物布局契约。

---

## 术语变更

### ADDED

**编译档位（build profile）**
: build 命令的编译配置预设——debug（默认）与 release（--release），决定
  优化级别与调试信息；警告集两档一致（§5.28 规则 3）。

**编译模式（build mode）**
: build 命令的产物形态——本 story 仅 bin（可执行，默认且唯一）；
  cdylib/staticlib 及 `--mode` 选项随 C API 导出系统缺口暂缓另立项
  （§5.28 规则 4）。

**致命项（non-overridable flags）**
: build 编译调用中强制追加、不可被 CFLAGS 覆盖的编译选项——`-std=c11` 与
  cluxrt include 路径（§5.28 规则 2）。

---

## 合并检查清单

- [ ] ADDED §5.28 插入全量 SPEC.md（§5.27 之后、第 6 章之前）
- [ ] MODIFIED §5.27 规则 7 注记替换原有规则文本（规则正文不动）
- [ ] REMOVED --keep-c：确认全量 SPEC.md 是否记载该 flag；有则删除并检查
      命令文档同步
- [ ] 章节编号核对（§5.28 之后无既有章节冲突）
- [ ] mermaid 图表可正常渲染

## 约束

- 规格要可验证、无歧义——每条规则均已挂验收条件
- 技术实现细节（子进程执行协议、Windows 路径引号规则、cluxrt 单份实现
  选型）归 delta-design，不在本节展开
- 与 §5.16（emit-c 选项）行为零冲突：`--emit-c` 语义不变，build 是其上
  叠加的编译段

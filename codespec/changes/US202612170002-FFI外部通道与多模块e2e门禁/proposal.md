# US202612170002 FFI 外部通道与多模块 e2e 门禁 需求澄清

## 1. 背景与动机

### 1.1 现状痛点

clux 程序当前无法消费 C 库函数（如 libc 的 printf/puts），导致：

- **cbe 零渲染**：parser 三类 extern 声明语法齐备（`extern lib <alias> from "path";` /
  `[export] extern cfunc <lib>::<name>(params): ret;` / `extern var <lib>::<name>: type;`，
  白皮书 §8.8/§8.10），check 侧 FFI trivial 门禁已落地（#424，2026-12-05 裁决），但
  cbe 白名单将三个 STMT_EXTERN_* kind 全部拒绝——黑盒实证：

  ```
  $ clux build probe.cx --emit-c
  error: construct 'extern lib statement' is outside the frozen C-backend whitelist
   --> probe.cx:1:1
  ```

- **#598 多模块 e2e 门禁挂起**：e2e/cbe 门禁当前只做到 golden diff + cc 编译验证 +
  run_exit 退出码断言，无运行输出断言；多模块 emit→cc→运行的正向端到端门禁因缺
  printf 输出通道无法收口。

- **正向端到端用例被阻塞**：用户方向裁决——「先做 FFI，然后是 test，这两者完成
  才能真正完成正向端到端用例」（test story = #536）。

### 1.2 调研实证（2026-12-17，黑盒+代码双侧）

- **str 已等价 `const char *`，无需重设计**（修正「str 是胖指针」的初始判断）：
  - 类型层：`src/engine/type.c:254` `CLUX_TYPE_STR` 列入 trivial kind 表
  - FFI 门禁：`src/sema/typecheck_type.c:1350` 逐位 `clux_type_is_trivial` →
    str 跨 FFI 签名今日已放行
  - engine 值层：`src/engine/str.c:25-28` 单 `char*`、NUL 结尾、strlen/strcmp 语义
  - cbe 渲染：`src/cbe/printer_type.c:55` `str → "const char *"`
  - 胖指针的只是 `[]T` slice 系（clux_slice_str、args 包装），与 str 本体无关
- **匿名 variadic `...` 语法已解析，但 sema 分野检查缺失**：
  `parser_read_expr_rest` 支持孤立 rest（func.c:207 注释「C FFI 的变参 `...`」）；
  黑盒实证 `extern cfunc libc::printf(fmt: str, ...): i32;` 连同调用点全过
  parser→sema→check，唯一报错即 cbe 白名单拒绝。但两个分野检查今日不存在：
  (a) 普通 `func f(a: i32, ...)` 的拒绝发生在 **exec 层**（expr.c:826，报
  「parameter pack requires a name」——参数包语境的偶然拦截，非显式 variadic
  门禁）；(b) **非尾位** `...`（`printf(fmt: str, ..., n: i32)`）全链照过
- **具名 `...args: Args` 是模板 Rest 语法**，另一通道：黑盒实证
  `func pack[T, ...Args](a: T, rest: ...Args)` 解析检查一切正常，与本 story
  的匿名 `...` 无冲突；本 story 不触碰该通道
- **check 侧已就绪**：FFI trivial 门禁（typecheck_type.c:1339/1386）、flowcheck
  外部符号可见性登记（flowcheck_walk.c:1421，不参与判重）
- **cbe 缺口主体**：transform.c/printer.c 三个 STMT_EXTERN_* kind 零渲染分支；
  cbe.c:94-99 仅有 kind→desc 报错文案映射
- **e2e 门禁形态**：每用例目录 main.cx + golden main.c/main.h + README 机器可读
  `run_exit=<N>`；驱动 scripts/cbe_e2e.sh 四步（黑盒 emit-c → golden 逐字节 diff →
  cc -std=c11 -Wall -Wextra -Werror 编译 → run_exit 声明时链接运行断言）

### 1.3 FFI 体系原则（本 story 的设计基准）

- **clux 不直接消费 C 语言的头文件和源码**：C ABI 交互一律通过
  **extern 声明 + 库引入**完成。printf 等接口不是 clux 去引用 `stdio.h`，
  而是通过 `extern lib` + `extern cfunc` 声明得到（cbe 自渲染原型，
  零 include 依赖——用户已定夺）。
- **两种库引入方式**（白皮书 §8.8）：
  1. 具名动态库：`extern lib <alias> from "<path>";`
  2. `*` 占位：`extern lib <alias> from "*";`——库由**外部构建指定**，
     `*` 表示当前进程自身已链接的符号。**C 标准库接口属于后者**
     （cc 默认链接 libc，链接期自然满足）。
- **未来 nolibc 选项**：关闭 libc 默认链接（链接时自然出错）——本 story
  不做，仅作为设计基准记录。
- `extern lib` 语句本身在 C 产物中**零渲染**（纯 clux 侧登记）；
  cfunc/var 的 C 表示由 cbe 自渲染原型/声明承载。
- **隔离不变式（声明冲突规避，2026-12-17 增补）**：clux 无 `int` 等无指明宽度
  的 C 类型，FFI 原型一律渲染定长类型（`i32 → int32_t`，printer_type.c:45）。
  产物 .c 的 include 链**永不出现标准库 IO 头**——`cluxrt.h` 只引
  stdbool/stddef/stdint 三个无冲突基础头（现状已满足），stdio/stdlib/string
  仅在 `cluxrt.c` 翻译单元内（panic 通道）。自渲染原型（如
  `extern int32_t printf(const char *fmt, ...);`）与 libc 系统头原型
  构造性不同现，声明冲突被排除；主流平台 `int32_t` 与 `int` 为兼容
  typedef，C11 重复声明按 typedef 兼容判等。

### 1.4 业务驱动

- 打通 clux → C 的函数消费通道，clux 程序获得完整 libc 生态访问能力
- 以 printf 输出断言收口 #598 多模块 e2e 正向门禁（spec §5.25 注记：
  「cc 编译链接运行」为规格终态，随 FFI printf 通道立项后以 e2e 门禁收口）
- 与 test story（#536）共同解锁正向端到端用例

## 2. 变更内容

### 2.1 功能清单

| 功能ID | 功能名称 | 优先级 | 说明 |
|--------|----------|--------|------|
| F-01 | cbe extern 三声明渲染 | P0 | transform/printer 白名单放行 STMT_EXTERN_LIB/CFUNC/VAR；cfunc 按签名自渲染 C extern 原型（用户定夺：cbe 自渲染原型，零 include 依赖）；extern var 渲染 C extern 变量声明；`extern lib` 语句产物零渲染（纯 clux 侧登记，供 cfunc/var 限定名解析与 `*`/具名形态区分）；调用点/引用点直 call/直引用 |
| F-02 | variadic `...` 语义收口 | P0 | **新增两个显式 sema 检查**：(a) 匿名 `...` 仅允许出现在 extern cfunc 形参表——普通 func 中的孤立 `...` 由 check 层显式拒绝（今日的拒绝在 exec 层 expr.c:826 偶然发生，报错文案是参数包语境，须前移）；(b) `...` 仅允许尾位（今日非尾位照过）。收口调用点签名交验链路：定参逐位检查 + variadic 尾参放行超额实参；trivial 门禁对 `...` 位豁免确认（`...` 无类型不参与逐位检查）。具名 `...args: Args` 属模板 Rest 语法通道，不受本项影响 |
| F-03 | e2e 门禁扩展 | P0 | scripts/cbe_e2e.sh 新增机器可读 `run_stdout=<text>` 行：运行输出断言；新增多模块用例（main.cx + 模块 .cx）与 printf FFI 用例（`extern lib libc from "*";` + `extern cfunc libc::printf(fmt: str, ...): i32;`，字符串/数值格式化输出断言——printf 按本 story §1.3 原则经 extern 声明得到，非引用 stdio.h） |
| F-04 | 文档链同步 | P1 | 白皮书 §8 FFI 章节按落地形态修订；cluxrt.h include 契约固化（只引 stdbool/stddef/stdint，标准库 IO 头只在 cluxrt.c 翻译单元）落入白皮书/设计文档；全量 spec §5.25 注记收敛（printf 通道以本 story 落地）；vscode 语法着色如涉及同步 |

### 2.2 用户故事

**目标用户**：clux 语言使用者（系统程序员），需要在 clux 程序中调用 C 库函数并验证编译产物行为。

**US-01**：作为 clux 用户，我希望声明 `extern cfunc libc::printf(fmt: str, ...): i32;`
并在程序中直接调用，以便 clux 程序能输出格式化文本。

**验收标准**：
- [ ] `clux build --emit-c` 对含三类 extern 声明的源产出合法 C11（cc -Wall -Wextra -Werror 零警告）
- [ ] .c 中自渲染 `extern int32_t printf(const char *fmt, ...);` 原型
  （i32 渲染定长 int32_t，clux 无裸 int），零系统头依赖——产物翻译单元
  include 链零标准库 IO 头（cluxrt.h 契约：只引 stdbool/stddef/stdint，
  stdio 等仅在 cluxrt.c 翻译单元），自渲染原型与系统头声明构造性隔离
- [ ] variadic 调用点超额实参放行；定参逐位类型交验不放松
- [ ] `...` 出现在普通 func 形参表或非尾位时由 check 层显式报错（今日普通 func
  的拒绝在 exec 层偶然发生、非尾位照过——两项检查均为新增）
- [ ] FFI trivial 门禁行为不变（非平凡类型照旧拒绝；str/指针照旧放行）

**US-02**：作为编译器维护者，我希望 e2e/cbe 门禁支持多模块 emit→cc→运行→输出断言，
以便回归捕获跨模块 + FFI + cluxrt 链路的任何破坏。

**验收标准**：
- [ ] scripts/cbe_e2e.sh 支持 `run_stdout=` 机器可读行（与 run_exit 并列，可同时声明）
- [ ] 新增多模块 FFI printf 用例：main.cx import 辅助模块 +
  `extern cfunc libc::printf(fmt: str, ...): i32;` + 运行输出断言全绿
- [ ] 既有 01-entry~04-magic 用例零回归
- [ ] 产物 .c include 链断言零标准库 IO 头（隔离不变式回归捕获：
      golden diff 逐字节比对已天然覆盖——golden 中 include 行固化）

### 2.3 不在范围内

- **`[export] extern` 导出方向（port 包形态）**：本 story 只做 clux 消费 C 方向；
  `export extern cfunc/var` 把 C 声明放进模块导出表构成 port 包的形态
  （白皮书 §8.9、docs/port-packages.md）不在范围，cbe 显式拒绝
- **C 头文件/源码消费**：clux 不直接消费 C 语言的头文件和源码（§1.3 原则）；
  lib → 系统头映射表（`libc → #include <stdio.h>` 之类）明确不做——cbe 自渲染
  extern 原型（用户定夺，C 里自渲染原型自包含合法）
- **nolibc 选项**：关闭 libc 默认链接的编译选项未来立项，本 story 仅记录设计基准
- **具名参数包 `...args: Args`**：模板 Rest 语法通道，黑盒实证现状正常，本 story
  不触碰
- **str 重设计**：str 已等价 `const char *`（调研实证），无任何 str 改动
- **test story（#536）**：sema 侧 unused 治理 + 丢弃语法 + test 擦除孤儿清扫，FFI 收口后另立项
- **cbe 缓议失败面**（#518 模板 / #519 metadata）：维持既有门禁行为不变

## 3. 影响分析

### 3.1 受影响的规格

| 规格章节 | 变更类型 | 说明 |
|----------|----------|------|
| §4.17.6 FFI 非平凡禁令 | 修订 | 追加 variadic `...` 位豁免条款（`...` 无类型，不参与 trivial 逐位检查） |
| §5.25 cbe 批次注记 | 修订 | 「cc 编译链接运行」注记随本 story 收口；printf 通道落地 |
| §8.8/§8.10 extern 声明 | 修订 | variadic 尾参 `...` 形态定稿（仅 extern cfunc、仅尾位） |
| e2e 门禁协议 | 新增 | `run_stdout=<text>` 机器可读行协议 |

### 3.2 受影响的设计

| 设计章节 | 变更类型 | 说明 |
|----------|----------|------|
| cbe transform | 新增 | STMT_EXTERN_LIB/CFUNC/VAR 三 kind 白名单放行 + 渲染分支 |
| cbe printer | 新增 | extern 原型渲染（含 variadic `...`）、extern 变量声明渲染、调用点直 call |
| cbe 白名单校验趟 | 修改 | 三 kind 从拒绝名单移入允许名单 |
| typecheck 调用点交验 | 修改 | variadic extern cfunc 调用：定参逐位 + 超额放行 |
| scripts/cbe_e2e.sh | 修改 | run_stdout 断言步骤扩展 |

### 3.3 破坏性变更

- **是否有破坏性变更**：否
- **影响范围**：cbe 白名单放行属纯增量（今日这些 kind 本就 fail-fast 报错，无既有消费方）；
  variadic 语法今日已可解析（黑盒实证），收口的是未定义的调用点行为
- **迁移方案**：无

### 3.4 依赖关系

- 前置已就绪：parser 三类 extern 声明（含 variadic 解析）、FFI trivial 门禁（#424）、
  flowcheck 外部符号登记、多模块编译链（US202612170001 收口）、cluxrt 跳板协议
- 后绪：test story（#536）依赖本 story 收口后启动；正向端到端用例两者共同解锁

## 4. DFX约束（本次新增）

### 4.1 性能

| 约束项 | 指标 | 优先级 |
|--------|------|--------|
| extern 原型渲染 | 编译期 O(声明数)，零运行时开销 | P1 |

### 4.2 可靠性

| 约束项 | 要求 | 优先级 |
|--------|------|--------|
| 产物 C11 合法性 | cc -std=c11 -Wall -Wextra -Werror 零警告编译通过 | P0 |
| e2e 门禁确定性 | run_stdout 断言稳定（printf 输出不依赖平台差异——避免 %zd 等平台相关格式符） | P0 |

## 5. 里程碑

| 里程碑 | 交付内容 | 完成标志 |
|--------|----------|----------|
| M1 | F-01 + F-02：cbe extern 渲染 + variadic 语义收口 | 含 extern cfunc printf 的源 emit 出合法 C，cc 编译零警告；全量测试绿 |
| M2 | F-03：e2e 门禁 run_stdout + 多模块 FFI 用例 | 新用例全绿 + 既有用例零回归 |
| M3 | F-04：文档链同步收口 | 白皮书/spec/设计文档勾稽一致，全量绿 + ASAN 零泄漏 + 提交推送 |

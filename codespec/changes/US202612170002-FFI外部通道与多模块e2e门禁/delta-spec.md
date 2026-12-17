# US202612170002 Spec 增量设计

> 本文档描述对 SPEC.md 的增量变更，使用 ADDED/MODIFIED/REMOVED 标记。
> 完成后需合并到全量 SPEC.md 中。

---

## ADDED Requirements

### 5.27 FFI extern C 消费通道与 variadic 语义（US202612170002）

#### 5.27.1 业务规则

1. **cbe extern 三声明渲染**：`--emit-c` 产物对三类 extern 声明的
   C 表示如下——
   - `extern cfunc <lib>::<name>(params): ret;` → 自渲染 C extern 函数
     原型（按签名逐位渲染，**零 include 依赖**——cbe 自渲染原型，
     C 中自渲染原型自包含合法）；
   - `extern var <lib>::<name>: type;` → 渲染 C extern 变量声明；
   - `extern lib <alias> from "<path>";` → **产物零渲染**（纯 clux 侧
     登记语句，供 cfunc/var 限定名解析与 `*`/具名形态区分）；
   - 调用点/引用点直 call/直引用（经 flowcheck 外部符号登记解析）。
   - **验收条件**：`clux build probe.cx --emit-c`（probe 含三类 extern
     声明 + cfunc 调用点）→ 产出合法 C11，cc -std=c11 -Wall -Wextra
     -Werror 零警告编译通过
   - **验收条件**：产物 .c 中存在自渲染 extern 原型/变量声明，且不含
     任何由 extern 声明引入的 `#include`

2. **原型定长类型渲染与声明冲突隔离不变式**：clux 无 `int` 等无指明
   长度的 C 类型，FFI 原型一律渲染定长类型（`i32 → int32_t`）。
   **产物 .c 的 include 链永不出现标准库 IO 头**——`cluxrt.h` 只引
   stdbool/stddef/stdint 三个无冲突基础头，stdio/stdlib/string 仅在
   `cluxrt.c` 翻译单元内。自渲染原型与 libc 系统头原型构造性不同现，
   声明冲突被排除。
   - **验收条件**：`extern cfunc libc::printf(fmt: str, ...): i32;` 的
     产物含 `extern int32_t printf(const char *fmt, ...);` 原型，
     产物翻译单元 include 链零标准库 IO 头
   - **验收条件**：`cluxrt.h` include 链仅为 stdbool/stddef/stdint
     （契约固化；标准库 IO 头仅出现在 cluxrt.c）

3. **匿名 variadic `...` 语义收口**（两个新增显式 check 层检查）：
   - (a) 匿名 `...` **仅允许出现在 extern cfunc 形参表**——普通 func
     形参表中的孤立 `...` 由 check 层显式拒绝（今日的拒绝发生在 exec
     层且报错文案是参数包语境，须前移为显式 variadic 门禁）；
   - (b) `...` **仅允许尾位**（今日非尾位 `...` 全链照过）。
   - 具名 `...args: Args` 属模板 Rest 语法通道，不受本条约束。
   - **验收条件**：`func f(a: i32, ...)` → check 层编译报错（显式
     variadic 门禁文案，非「parameter pack requires a name」）
   - **验收条件**：`extern cfunc f(fmt: str, ..., n: i32): i32;`
     （非尾位）→ check 层编译报错
   - **验收条件**：`func pack[T, ...Args](a: T, rest: ...Args)` →
     行为不变（模板 Rest 通道零回归）

4. **variadic 调用点签名交验**：variadic extern cfunc 调用按「定参
   逐位类型交验 + 超额实参放行」收口——定参（`...` 前的形参）逐位
   类型检查不放松；超额实参（越过定参的实参）放行不做逐位交验。
   - **验收条件**：`printf("x", 1, 2)`（定参 1 个、实参 3 个）→ 放行
   - **验收条件**：定参位类型不匹配（如 `printf(42, ...)`）→ 编译报错
     （逐位交验不放松）

5. **FFI trivial 门禁行为不变 + `...` 位豁免**：trivial 门禁
   （§5.16 规则 7）行为不变——非平凡类型照旧拒绝、str/指针照旧放行；
   `...` 无类型，不参与 trivial 逐位检查（豁免确认，非新检查）。
   - **验收条件**：既有 FFI trivial 测试零回归
   - **验收条件**：`extern cfunc libc::printf(fmt: str, ...): i32;`
     → `...` 位放行（不触发 trivial 检查）

6. **e2e/cbe 门禁 `run_stdout` 协议**：用例 README 新增机器可读行
   `run_stdout=<text>`——运行输出断言，与 `run_exit=<N>` 并列可同时
   声明；驱动脚本按 序（emit → golden diff → cc → 运行断言）
   执行，stdout **剥除末尾单个 `\n` 后**须逐字节等于声明值
   （尾换行规约：声明值不含尾换行，printf 不自动补换行，用例自行
   控制）。
   - **验收条件**：声明 `run_exit=0` + `run_stdout=hello` 的用例：
     运行输出 `hello`（或 `hello\n`）→ 全绿；输出偏差 → 门禁失败
   - **验收条件**：run_stdout 断言稳定（printf 输出不依赖平台差异——
     避免平台相关格式符）

7. **多模块 FFI printf e2e 用例**：e2e/cbe 新增多模块用例——main.cx
   import 辅助模块 + `extern lib libc from "*";` +
   `extern cfunc libc::printf(fmt: str, ...): i32;` + 运行输出断言。
   printf 按本 story 原则经 extern 声明得到，非引用 stdio.h。
   - **验收条件**：新用例全绿（golden diff + cc 零警告 + 运行输出
     断言）；既有 01-entry~04-magic 用例零回归

8. **`[export] extern` 导出方向显式拒绝**：本 story 仅做 clux 消费 C
   方向；`[export] extern cfunc/var`（port 包形态，白皮书 §8.9）进
   cbe 时**显式拒绝**。parser 侧 export 是同 kind 子节点标志
   （`[export] extern` 与普通 extern 共享 STMT_EXTERN_CFUNC/VAR），
   白名单按 kind 放行不区分该标志，故拒绝须按 export 子节点判别。
   - **验收条件**：`[export] extern cfunc libc::printf(fmt: str, ...):
     i32;` 进 `--emit-c` → cbe 报错（拒绝诊断），不放行渲染
   - **验收条件**：普通（无 `[export]`）extern 三声明照常放行
     （拒绝判别不误伤）

#### 5.27.2 交互流程

```mermaid
sequenceDiagram
    participant U as clux 用户
    participant CBE as cbe (transform/printer)
    participant CC as cc 编译器
    participant E2E as e2e 门禁 (cbe_e2e.sh)

    U->>CBE: clux build main.cx --emit-c
    Note over CBE: extern lib → 零渲染（登记）<br/>extern cfunc → 自渲染 int32_t 原型<br/>extern var → 渲染 extern 变量声明
    CBE-->>U: out/src/*.c/.h（include 链零标准库 IO 头）
    U->>CC: cc -std=c11 -Iout out/src/*.c runtime/cluxrt.c
    CC-->>U: 可执行文件（printf 经 libc 符号链接）
    E2E->>E2E: emit → golden diff → cc → run_exit/run_stdout 断言
```

#### 5.27.3 异常场景

1. **`...` 出现在普通 func 形参表**
   - **触发条件**：`func f(a: i32, ...)` 声明
   - **系统行为**：check 层显式拒绝（新增门禁，报错文案为 variadic 语境）
   - **用户感知**：编译错误：anonymous variadic '...' is only allowed in extern cfunc parameter lists

2. **`...` 非尾位**
   - **触发条件**：`extern cfunc f(fmt: str, ..., n: i32): i32;`
   - **系统行为**：check 层显式拒绝（新增门禁）
   - **用户感知**：编译错误：variadic '...' must be the last parameter

3. **FFI 签名非平凡类型**
   - **触发条件**：既有 §5.16 规则 7 门禁面
   - **系统行为**：照旧拒绝（行为不变）
   - **用户感知**：既有 FFI non-trivial 诊断

4. **`[export] extern` 进 cbe**
   - **触发条件**：`[export] extern cfunc/var` 声明的源执行 `--emit-c`
   - **系统行为**：cbe 显式拒绝（规则 8，按 export 子节点判别，
     不受白名单 kind 放行影响）
   - **用户感知**：编译错误：export extern declarations are not
     supported by the C backend

## MODIFIED Requirements

### 5.25 cbe 多模块输出（US202612160001）——批次验收注记收口

**规则 1/1a 验收中「cc 编译链接运行」注记** ← (原为：「cc 编译链接
运行」「-Iout 编译链接」为规格终态，随 FFI（printf 通道）/test 子命令
立项后以 e2e 门禁收口，不由本批次承载)

- 「cc 编译链接运行」「-Iout 编译链接」验收以本 story（US202612170002）
  的 e2e 门禁收口：多模块 FFI printf 用例（§5.27 规则 7）覆盖
  emit→cc→运行→输出断言全链路。
  - **验收条件**：多模块 FFI printf 用例全绿即视为该注记收口

## REMOVED Requirements

无。

---

## 数据约束变更

无（本 story 无新增领域对象；e2e README 机器可读行为 §5.27 规则 6 的
协议约束，不构成数据模型变更）。

---

## 术语变更

### ADDED

**匿名 variadic `...`（C variadic）**
: extern cfunc 形参表尾位的孤立 rest 语法，表示 C 可变参数——无类型、
  不参与 trivial 逐位检查、仅 extern cfunc、仅尾位。

---

## 合并检查清单

- [ ] ADDED 内容已添加到对应章节（§5.27）
- [ ] MODIFIED 内容已替换原有内容（§5.25 批次验收注记）
- [ ] REMOVED 内容已从 SPEC.md 中删除（无）
- [ ] 章节编号已重新整理
- [ ] mermaid 图表可正常渲染
- [ ] §5.16 规则 7（FFI 非平凡禁令）追加 `...` 位豁免确认的交叉引用
  （豁免为「不参与检查」的事实确认，规则 7 文字不改动——由 §5.27
  规则 5 承载）

## 约束
- 规格要可验证、无歧义
- 每条规格必须有明确的验收标准
- 引用 SPEC.md 时要标注具体章节
- 不涉及技术实现细节（那是设计阶段的事）

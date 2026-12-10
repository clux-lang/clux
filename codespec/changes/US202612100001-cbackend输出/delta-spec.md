# US202612100001 Spec 增量设计（C 后端输出）

> 本文档描述对 SPEC.md 的增量变更，使用 ADDED/MODIFIED/REMOVED 标记。
> 完成后需合并到全量 SPEC.md 中。

---

## ADDED Requirements

### 5.19 C 后端输出 cbe（US202612100001）

> 新增独立模块 src/cbe：将 sema 出口产物 program_t 转写为 C AST（CLUX AST
> 子集表示，缺失的 C 节点按需补齐，不引入独立 C AST 数据结构），经 C 打印器
> 输出严格 C11 源码。cbe 不进 sema 洋葱层表，是 program_t 的下游消费者。

#### 5.19.1 业务规则

1. **转写层全量覆盖 + 显式报错**：cbe 必须全量覆盖 sema 出口构造
   （?T/optional、slice、tag union 等复合类型一并给出 C 表示）；遇到尚不支持
   的构造时必须显式报错（含构造名与源位置），禁止静默跳过、静默劣化或部分输出。
   - **验收条件**：含未覆盖构造的 .cx 走 `build --emit-c` → 编译失败，诊断指明不支持的构造名
   - **验收条件**：已覆盖构造集全部可转写 → 产出可独立编译的 C 文本

2. **模块前缀命名**：clux 函数名转写必须携带模块前缀；前缀由 program_t 新增
   的模块 id 锚定短 hash 字段生成（sema 对外 API 不变）；禁止 clux 函数名直接
   映射为同名 C 符号。
   - **验收条件**：两个模块存在同名函数 foo → 生成 C 符号互不冲突（前缀可区分）
   - **验收条件**：同一模块重跑转写 → 前缀稳定一致（幂等）

3. **可见性映射与导出传递性**：export 对象必须在 `.h` 中声明并保持外部链接；
   非 export 对象仅存 `.c` 并转写为 C `static`（文件外禁止访问）。export class
   的子类型与方法/属性必须继承导出属性一并导出。模块机制完整落地前以 export
   标注驱动，不依赖模块系统其余部分。
   - **验收条件**：非 export 函数 → `.h` 无声明、`.c` 中带 `static`
   - **验收条件**：export class 的方法/属性 → `.h` 中有对应声明
   - **验收条件**：跨文件引用非导出符号 → C 编译报未声明（禁止通过）

4. **入口协议**：clux 标准入口签名 `func main(args: []str): i32`，必须 export；
   C 语言 main 函数由 runtime/cluxrt.c 提供——将 argc/argv 包装转写为 clux
   `[]str` 后调用模块前缀的 clux main，并透传返回值作为进程退出码。clux main
   转写后为模块前缀名，禁止直接映射为 C main。
   - **验收条件**：含 `export func main(args: []str): i32` 的 .cx → 产物 + cluxrt 独立编译链接运行，退出码 = clux main 返回值
   - **验收条件**：源码无 main 或 main 未 export → `build --emit-c` 显式报错
   - **验收条件**：生成的 `.c`/`.h` grep `int main(` 定义 → 仅 cluxrt.c 一处

5. **产物布局**：输出目录按层划分——生成代码置 `<out>/src/`（与 clux
   源码项目同构，当前单文件 = `src/<name>.c` + `src/<name>.h` 一对；
   导出对象在 `.h` 声明，非导出仅存 `.c`）；cluxrt（`cluxrt.c` +
   `cluxrt.h`）由源码树 `runtime/` 复制进 `<out>/runtime/`；`<out>/deps/`
   为未来三方件预留（本 US 仅约定命名，不创建目录）；`--output` 指定
   **输出目录**——目录不存在则创建，未指定时默认 `./out`。
   - **验收条件**：`clux build foo.cx --emit-c --output out/` → out/src/ 下产出 foo.c + foo.h、out/runtime/ 下产出 cluxrt.c + cluxrt.h，`cc -std=c11 -Iout out/src/*.c out/runtime/cluxrt.c -o app` 可得到二进制
   - **验收条件**：未指定 `--output` → 产物落 `./out`（不存在则创建）
   - **验收条件**：`.h` 只含导出对象声明，函数实现体不在 `.h` 中
   - **验收条件**：输出目录自包含，可独立分发（不依赖源码树 runtime/）

6. **打印器与 C 方言语义**：生成的 C 必须是严格 C11，`-Wall -Wextra` 下零警告；
   test 块首版跳过；模块级 var 必须产出 **C 静态初始化器**（编译期可知，
   与既有"模块级 var 初始化器编译期可知性校验（C 规范）"对齐）——clux 严格
   要求模块级全局变量的 C 初始化等价，初始化器无法 C 静态表达即为 sema
   校验缺陷，cbe 显式报错；禁止生成模块级 init 包装函数。
   - **验收条件**：产物经约定编译器集 `-std=c11 -Wall -Wextra` 编译 → 零警告零错误
   - **验收条件**：未被引用的非导出函数（static）= 代码缺陷信号——cbe 不做剪枝不做标记，该形态经 C 编译 `-Wunused-function` 警告暴露为失败（使用分析后续在 sema 落地后前移为编译期诊断）
   - **验收条件**：模块级 var（含依赖链 a 引用 b）→ C 产物为静态初始化器定义（.c 顶层，无 init 函数），零运行期初始化代码

7. **cluxrt 接口契约**：runtime/cluxrt.c 必须至少提供：C main 入口（argc/argv →
   `[]str` 包装 + 调用模块前缀 clux main + 返回值透传）、panic/assert 通道、
   复合类型辅助（slice 越界检查、optional 判别等具体面归设计定夺）。
   - **验收条件**：clux panic → 运行时打印语义化消息并以非零码退出
   - **验收条件**：slice 越界访问 → 运行时确定性失败，非未定义行为

#### 5.19.2 交互流程

```mermaid
sequenceDiagram
    participant CLI
    participant PAR as parser
    participant SEMA as sema(洋葱管线)
    participant CBE as cbe 转写层
    participant PRN as C 打印器
    participant CC as C 编译器

    CLI->>PAR: 解析 .cx
    PAR-->>SEMA: PROGRAM 原树
    SEMA-->>CBE: program_t（含模块 id 短 hash）
    activate CBE
    CBE->>CBE: 函数名加模块前缀
    CBE->>CBE: 可见性映射（export→.h+外部链接 / 非 export→static）
    CBE->>CBE: 导出传递性（class 子类型/方法/属性随 export）
    CBE-->>PRN: C AST（CLUX AST 子集表示）
    PRN->>PRN: 打印严格 C11 文本
    PRN-->>CLI: <name>.c + <name>.h
    CLI->>CLI: 分层落盘（out/src/ 生成代码 + out/runtime/ 复制 cluxrt.c/.h）
    deactivate CBE
    CLI-->>CC: 分层产物可独立编译（含 C main 入口）
```

#### 5.19.3 异常场景

1. **场景：不支持的 sema 出口构造**
   - **触发条件**：转写层遇到未覆盖的构造
   - **系统行为**：显式报错，指明构造名与源位置，不产出（或不完整产出即失败）
   - **用户感知**：明确的"构造 X 尚不支持 C 后端输出"诊断，非静默缺失

2. **场景：main 缺失或未 export**
   - **触发条件**：源码无 main，或 main 未标注 export
   - **系统行为**：`build --emit-c` 快速失败
   - **用户感知**：明确的入口签名/导出要求诊断（含标准签名提示）

3. **场景：未被引用的非导出函数**
   - **触发条件**：非 export 函数转 static 后无调用点
   - **系统行为**：不剪枝不标记（未引用函数是代码错误），经 C 编译
     `-Wunused-function` 告警暴露；使用分析在 sema 落地后前移为编译期诊断
   - **用户感知**：C 编译阶段该函数名告警，构建失败

4. **场景：模块级 var 初始化器无法 C 静态表达**
   - **触发条件**：初始化器不是 C 可静态求值形态（sema 编译期可知性校验
     漏放上游缺陷）
   - **系统行为**：cbe 显式报错（指明 var 名与源位置），不产出错误 C
   - **用户感知**：明确的"模块级 var 初始化器不可静态表达/sema 缺陷"诊断

5. **场景：test 块**
   - **触发条件**：源码含 test 块
   - **系统行为**：首版跳过，不产出对应 C 代码
   - **用户感知**：`--emit-c` 产物中无 test 对应物（后续版本扩展）

---

## MODIFIED Requirements

### 3.1.2 模块依赖方向

1. **依赖方向**：core ← parser ← sema → engine → exec；sema → cbe（cbe 为
   program_t 的下游消费者，独立模块 src/cbe，不进 sema 洋葱层表）；sema 依赖
   engine（类型判等/CTFE）但不反向；core 头不反向依赖 parser（program.h 仅
   前置声明 node_t）  ← (原为: core ← parser ← sema → engine → exec；sema 依赖 engine（类型判等/CTFE）但不反向；core 头不反向依赖 parser（program.h 仅前置声明 node_t）。)

### 3.3 编译主链时序（现状）

1. **主链时序**：在既有 CLI→PAR→SEMA→EXE→EMI→CV 链基础上，`--emit-c` 时
   为 CLI→PAR→SEMA→EMI→CBE→落盘（CBE 消费 EMI 产出的 program_t，产出
   `<name>.c` + `<name>.h` + runtime/cluxrt.c）  ← (原为: 仅 CLI→PAR→SEMA→EXE→EMI→CV，program_t 交下游 compiler/VM，无 C 后端环节)

### 5.9 工具链

1. **build 选项**：build 子命令的 `--emit-c` 从 STRING 改为 **FLAG**（开关，
   无值）；`--output` 语义扩展为**输出目录**——生成代码置 `<out>/src/`、
   cluxrt（cluxrt.c/.h）复制进 `<out>/runtime/`，目录不存在则创建，
   未指定时默认 `./out`；产物布局见 §5.19。
   run 子命令的 `--emit-c`/`--keep-c` 占位选项（现行
   not-implemented）行为与 build 对齐，具体归设计定夺。
   ← (原为: `--emit-c` 为 STRING 选项接受单值输出路径；`--output` 为
   "output executable path" 单一可执行路径语义)

### 5.18 sema 洋葱管线组合协议（US202612090001）

1. **管线范围边界**：洋葱管线仅组织 sema 内部变换；cbe 不安装为洋葱层，是
   输出期产物 program_t 的下游消费者；program_t 新增模块 id 锚定短 hash 字段
   供 cbe 生成模块前缀函数名（输出期纯克隆协议与既有下游消费协议不变，
   §5.10.1 规则 6）  ← (原为: 未声明输出层产物的第二消费者与 program_t 模块 id 字段)

### 6.5 emit 形态约束（下游契约）

| 约束 | 内容 |
|------|------|
| 单一函数形态 | 下游（exec + cbe）只面对 env+callee 形态（无真闭包/普通函数分叉）  ← (原为: 下游只面对 env+callee 形态) |
| 顶层形态 | 提升项已 mangled 到模块级；匿名构造已具名化（保持） |
| 零合成残留 | 用户可见 namespace 无 `$`；剪枝/comptime 求值已固化（cbe 侧对合成名消解为合法 C 标识符后输出） |
| 字符串常量 | 全部进 program strings（intern 去重，稳定借用）（保持） |
| 模块 id 短 hash | program_t 携带模块 id 锚定短 hash 字段（cbe 模块前缀命名输入，§5.19.1 规则 2）← (原为: 无此行) |

---

## REMOVED Requirements

无。

---

## 数据约束变更

### ADDED

#### 6.9 cbe 产物数据约束

1. **C 方言**：产物必须是严格 C11 文本；`-Wall -Wextra` 零警告（§6.6 测试
   数据约束同样适用于产物断言）。
2. **符号命名**：生成 C 符号 = 模块前缀（模块 id 短 hash 锚定）+ 转写名；
   合成名（`$` 空间，§6.1）在产物中消解为合法 C 标识符，用户可见产物无 `$`。
3. **产物布局**：输出目录分层——生成代码置 `<out>/src/`（与 clux 源码
   项目同构，当前单文件 = `src/<name>.c` + `src/<name>.h` 一对），
   cluxrt（`cluxrt.c`/`cluxrt.h`）复制进 `<out>/runtime/`（产物目录自
   包含，可独立分发）；`<out>/deps/` 为未来三方件预留不创建；`.h` 仅含
   导出对象声明；`--output` 指定输出目录（缺省 `./out`）。
4. **可见性编码**：export = 外部链接 + `.h` 声明；非 export = C `static` +
   仅存 `.c`；export class 的子类型/方法/属性继承导出属性（导出传递性）。
5. **program_t 扩展**：新增模块 id 锚定短 hash 字段；既有字段与下游
   （compiler/VM）消费协议不变。

### MODIFIED

无。

---

## 术语变更

### ADDED

**cbe（C 后端）**
: 独立模块 src/cbe——将 sema 出口产物 program_t 转写为 C AST（CLUX AST 子集
表示）并经 C 打印器输出严格 C11 源码的编译后端；不进 sema 洋葱层表。

**cluxrt**
: 固定随附的 C 运行时支撑（runtime/cluxrt.c）——提供 C main 入口（argc/argv
包装转写 clux `[]str` 后调用模块前缀的 clux main）、panic/assert 通道与
复合类型辅助。

**导出传递性**
: export class 的子类型与方法/属性继承该 class 的导出属性，随 class 一并
在 `.h` 中声明导出的规则。

---

## 合并检查清单

- [ ] ADDED §5.19 内容已添加到第5章核心能力
- [ ] ADDED §6.9 内容已添加到第6章数据约束
- [ ] MODIFIED §3.1.2 / §3.3 / §5.9 / §5.18 / §6.5 内容已替换原有内容
- [ ] REMOVED 无
- [ ] 章节编号已重新整理（5.19/6.9 顺延）
- [ ] mermaid 图表可正常渲染
- [ ] M3 文档同步阶段覆盖白皮书 08-modules.md 入口签名章节
  （`func main(): i32` → `func main(args: []str): i32`）

## 约束
- 规格要可验证、无歧义
- 每条规格必须有明确的验收标准
- 引用 SPEC.md 时要标注具体章节
- 不涉及技术实现细节（那是设计阶段的事）——转写层内部结构、缺失 C 节点清单、
  slice/optional 的 C 表示、未使用 static 函数处理方式均归 delta-design 定夺

# US202612160001 Spec 增量设计

> 本文档描述对 SPEC.md 的增量变更，使用 ADDED/MODIFIED/REMOVED 标记。
> 完成后需合并到全量 SPEC.md 中。

---

## ADDED Requirements

### 5.20 模块图与 import 路径规则（US202612160001）

#### 5.20.1 业务规则

1. **import 路径规则——仅显式相对路径 + 项目根逃逸禁令**：import 路径字符串
   必须以 `./` 或 `../` 开头；路径基准为**导入文件所在目录**；自动补全
   `.cx` 扩展名。**安全边界——项目根约束**：项目根按**两级判定协议**确定
   ——无 `clux.mod` 时，编译器执行（工作）目录即项目根（与输出目录 out
   对应）；引入 `clux.mod` 后，`clux.mod` 所在目录即项目根（`clux.mod`
   仅作根定位锚点，**不作模块发现**——与规则 5 禁止项不冲突）。任何
   import 路径经 `..` 段消解（规范路径归一）后**不得逃逸出项目根**——
   多级 `../` 攀爬越界、绝对路径一律拒绝，报 import 路径逃逸诊断
   （报错引导，不静默尝试）。
   - **验收条件**：`import shapes from "./lib/shapes"`（导入文件同目录下
     `lib/shapes.cx` 存在）→ 解析成功
   - **验收条件**：`import shapes from "../lib/shapes"`（父目录 `lib/shapes.cx`
     存在且仍在项目根内）→ 解析成功
   - **验收条件**：裸名 `import shapes from "shapes"`、绝对路径
     `import x from "C:/lib/x"`、包名式 `import x from "std/io"` → 报
     import 路径形态非法诊断（报错引导，不静默尝试）
   - **验收条件**：位于 `lib/` 的文件 `import x from "../../outside"`
     （`..` 段消解后越出项目根）→ 报路径逃逸诊断，拒绝加载项目根外
     任何文件
   - **验收条件**：`clux build cmd/main.cx`（无 clux.mod，执行目录为根）→
     main.cx 中 `import x from "../x"`（消解为执行目录根下 `x.cx`）合法；
     `import y from "../../y"`（`..` 段消解后越出执行目录）→ 报逃逸诊断
     拒绝编译

2. **模块图构建**：编译以入口 .cx 为根，沿 import 语句 DFS 解析并加载依赖
   文件，构建模块有向图；模块以**规范路径**为唯一 key，文件 stem 为展示名；
   编译顺序为拓扑序（叶子模块先于使用方编译）。
   - **验收条件**：入口 main.cx import "./lib/shapes" → 模块图含两个节点，
     shapes 先于 main 编译
   - **验收条件**：`./lib/x.cx` 与 `./lib/../lib/x.cx` 解析到同一模块（规范
     路径归一，Windows/POSIX 分隔符统一）

3. **循环 import 拒绝**：模块图中出现环（a import b 且 b import a，含经
   reexport 构成的环）→ 报 `circular import` 诊断并拒绝编译；**禁止栈溢出
   或死循环**。
   - **验收条件**：a.cx ↔ b.cx 互相 import → 报 circular import 诊断
     （含环路径 a → b → a），非崩溃

4. **文件缺失诊断**：import 目标文件不存在 → 报明确诊断，含 **import 站点
   位置回溯链**（从入口到失败站点的完整 import 链）。
   - **验收条件**：`import shapes from "./lib/missing"` 且该文件不存在 →
     诊断含 import 语句位置与解析后的目标路径

5. **禁止项——无清单文件发现**：模块发现**完全由 import 语句驱动**；禁止读取
   `clux.mod` 或任何清单/配置文件发现模块；禁止支持外部依赖/三方件（import
   仅可指向本仓库/本目录内文件）。
   - **验收条件**：目录中存在未被 import 的 .cx 文件 → 该文件不参与编译

6. **禁止项——增量/动态**：每次全量编译全部依赖模块；无模块级缓存/指纹；
   无动态加载（dlopen）语义，import 全部静态链接。
   - **验收条件**：重复编译两次同一入口 → 两次均完整编译全部模块

#### 5.20.2 交互流程

```mermaid
flowchart TD
    A[入口 main.cx] --> B[clean DFS import 扫描]
    B -->|路径非法形态| E1[import 路径诊断 拒绝]
    B -->|文件缺失| E2[缺文件诊断+回溯链 拒绝]
    B -->|访问中节点命中| E3[circular import 诊断 拒绝]
    B --> C[模块图就绪]
    C --> D[拓扑排序 叶子先行]
    D --> F[逐模块 parser→sema→emit]
```

#### 5.20.3 异常场景

1. **循环 import**
   - **触发条件**：DFS 中命中「访问中」状态节点
   - **系统行为**：快速失败，输出环路径诊断
   - **用户感知**：`circular import: a -> b -> a`（含位置）
2. **import 路径非法形态**
   - **触发条件**：路径不以 `./`/`../` 开头
   - **系统行为**：诊断拒绝，不尝试裸名/绝对路径解析
   - **用户感知**：import 路径形态非法诊断（引导使用相对路径）
3. **import 目标文件缺失/不可读**
   - **触发条件**：补全 `.cx` 后文件不存在
   - **系统行为**：诊断拒绝，含 import 站点回溯链
   - **用户感知**：module not found 诊断（含目标路径与站点位置）
4. **import 路径逃逸项目根**
   - **触发条件**：import 路径经 `..` 段消解后越出项目根（多级 `../` 攀爬
     越界），或为绝对路径
   - **系统行为**：诊断拒绝，不静默尝试解析项目根外文件（项目根两级判定：
     无 `clux.mod` 时=编译器执行目录，引入后=`clux.mod` 所在目录）
   - **用户感知**：import path escapes project root 诊断（含消解后路径）

### 5.21 导出可见性与跨模块符号解析（US202612160001）

#### 5.21.1 业务规则

1. **六类导出符号**：`export` 可修饰六类声明——struct、class、func、
   type alias、var、interface；被导出符号经 `mod::name` 链可被导入模块
   消费（类型引用/函数调用/变量读取/类型别名使用/interface 约束引用）。
   - **验收条件**：`export struct Point` + `shapes::Point` 跨模块类型
     引用 → 通过
   - **验收条件**：`export func scale` + `shapes::scale(...)` 跨模块调用
     → 通过
   - **验收条件**：`export var version` + `shapes::version` 跨模块变量
     读取 → 通过
   - **验收条件**：`export type Pair = [2]i32` + `shapes::Pair` 跨模块
     类型别名使用 → 通过

2. **class 整体导出**：`export class` 导出时，class 的**属性与方法随类型
   对象整体导出**（属性/方法经类型对象 attributes 携带；导出标志经
   classdown 转写原样保序）。
   - **验收条件**：`export class Counter` + 导入方 `shapes::Counter{}`
     构造 + 实例方法调用 + 属性访问全链路 → 通过

3. **interface 导出与跨模块泛型约束**：`export interface` 可被导入方在
   泛型约束位置引用（`T extends shapes::Shape`），约束判定按既有
   interface 协议执行。
   - **验收条件**：导入方泛型约束 `T extends shapes::Shape` 引用被导出
     interface → 约束判定按既有协议执行

4. **未导出符号不可见**：未经 `export` 修饰的符号，导入方经 `mod::`
   访问 → 报不可见诊断（跨模块可见性以 export 标志为准，禁止裸名兜底
   泄漏）。
   - **验收条件**：shapes.cx 中非导出 `func helper` + main 中
     `shapes::helper(...)` → 报符号不可见诊断

5. **exported 符号语义完整性**：跨模块消费的导出符号，其语义（类型、
   签名、生命周期、RAII、const 正确性等）与同模块消费一致——import 不
   改变符号行为，仅改变可见范围。
   - **验收条件**：`shapes::Point` 在 main 中的构造/析构/赋值行为与
     shapes 模块内使用一致

6. **禁止项——跨模块可见性旁路**：禁止任何绕过 export 标志获得被导入
   模块符号的通道（flowcheck 裸名兜底登记对外部符号**不再放行**）。
   - **验收条件**：仅 import 而未导出的符号以裸名在 main 出现 → 报
     未定义符号诊断

#### 5.21.2 交互流程

```mermaid
sequenceDiagram
    participant Main as main.cx（使用方）
    participant Sema as sema（拓扑序编译）
    participant Shapes as shapes.cx（定义方）

    Shapes->>Sema: 先编译（叶子）→ 符号表/exports 就绪
    Sema->>Main: 后编译（使用方）
    Main->>Sema: mod::name 引用
    Sema->>Sema: 查被导入模块导出表
    alt 符号已导出
        Sema-->>Main: 绑定成功（类型/签名/值完整语义）
    else 符号未导出
        Sema-->>Main: 不可见诊断
    end
```

> 注：该时序同时落地 M5 遗留问题的裁决——**依赖模块先于使用方编译**（拓扑
> 序），被导入符号表在使用方 sema 编译期已就绪，消除「exports 在 run 后
> 产出导致编译期查不到」的时序矛盾。

#### 5.21.3 异常场景

1. **未导出符号经 `mod::` 访问**
   - **触发条件**：符号存在但无 export 标志
   - **系统行为**：诊断拒绝
   - **用户感知**：symbol not exported 诊断（含定义位置提示）

### 5.22 reexport 传递闭包（US202612160001）

#### 5.22.1 业务规则

1. **reexport 传递导入**：`export * from "./path"` 将目标模块的**全部已
   导出符号**经本模块传递导出；使用方 import 本模块后可访问上游导出
   （多级链式传递构成传递闭包）。
   - **验收条件**：mid.cx 含 `export * from "./leaf"`，main import mid →
     main 经 mid 的 alias 访问 leaf 的导出符号 → 通过

2. **同款路径规则与环检测**：reexport 路径规则与 import 一致（仅显式相对
   路径，§5.20 规则 1）；reexport 参与同一模块图（§5.20 规则 2）与循环
   检测（§5.20 规则 3）——经 reexport 构成的环同样报 circular import。
   - **验收条件**：a reexport b、b import a → 报 circular import

3. **只传递已导出符号**：reexport 只传递目标模块 export 标志修饰的符号；
   目标模块的私有符号不因 `export *` 泄漏。
   - **验收条件**：leaf.cx 的非导出符号经 mid `export *` 后在 main 访问
     → 仍报不可见诊断

#### 5.22.2 异常场景

1. **reexport 目标文件缺失/路径非法**
   - **触发条件/行为**：与 import 同款诊断（§5.20.3）
   - **用户感知**：同 §5.20.3

### 5.23 泛型实例化归属——定义方模块物化（US202612160001）

#### 5.23.1 业务规则

1. **实例化请求路由**：跨模块泛型使用点（如 main 中 `shapes::Box[i32]`）
   产生实例化请求（模板名 + 实参），请求**发回定义方模块的管线**（shapes），
   由其 fixpoint 机构化并纳入**定义方模块自身**。
   - **验收条件**：main 消费 `shapes::Box[i32]` → 物化实例出现在 shapes
     模块的符号命名空间中（非 main）

2. **物化体归属协议**：物化实例归属定义方 module 的 namespace/exports
   协议——随定义方模块导出、参与其析构、被 cbe 渲染进定义方输出；使用方
   仅保留引用。
   - **验收条件**：`shapes::Box[i32]` 的 cbe 输出渲染在 shapes.c（定义方），
     main.c 只保留引用

3. **同模块实例化不变**：定义方模块内部的泛型实例化行为与现状一致（本
   规则只改变**跨模块**使用点的归属）。
   - **验收条件**：shapes 模块内自用 `Box[i32]` → 物化体仍在 shapes
     （行为与单文件时代一致）

4. **exec CTFE 通道同归属**：exec 侧泛型实例化（CTFE 兜底通道）产生的
   实例同样归属定义方模块（禁止实例进使用方 context）。
   - **验收条件**：exec CTFE 泛型实例化跨模块触发 → 实例登记于定义方模块

#### 5.23.2 交互流程

```mermaid
sequenceDiagram
    participant Main as main（使用方）
    participant Route as 实例化路由
    participant Shapes as shapes（定义方）

    Main->>Route: shapes::Box[i32] 使用点
    Route->>Shapes: 实例化请求（模板名+实参）
    Shapes->>Shapes: fixpoint 机构化
    Shapes-->>Route: 物化实例（归属 shapes）
    Route-->>Main: 实例引用（main 不持有物化体）
```

#### 5.23.3 异常场景

1. **使用方残留物化**
   - **触发条件**：实现回归（物化体拼进使用方树）
   - **系统行为**：验收用例（物化归属断言）失败拦截
   - **用户感知**：cbe 输出实例化体出现在使用方 .c → 测试失败

### 5.24 exec 跨模块导出物消费（US202612160001）

#### 5.24.1 业务规则

1. **exec 定位——CTFE 与函数级工具**：exec 是类型级/函数级对象的解释
   执行工具（CTFE）；exec **只消费模块导入的内容**（已注册的其它模块
   导出物），**不关心 import**——import/reexport 模块级语句由模块编排
   层消解，不进入 exec。
   - **验收条件**：exec 求值含 `A::b` 跨模块调用的函数体 → 经已注册
     导出物求值成功

2. **导出物注册先行**：模块编排层把被导入模块的导出物注册进 context
   modules 表**先于**使用方 exec 求值；exec 经 `A::b` 路径消费已注册
   导出物。
   - **验收条件**：main exec 期调用 `shapes::scale(...)` → 从 shapes
     模块注册表取得函数值并调用

3. **维持设计决定——模块级语句不做 exec 分派**：STMT_IMPORT/
   STMT_REEXPORT 的 exec 分派槽维持 NULL（既有设计决定：模块级语句不
   做 exec 分派）；本 story **不新增**模块级语句的 exec 分派。
   - **验收条件**：exec 分派表模块级语句槽位仍为 NULL → 现状保持

#### 5.24.2 异常场景

1. **exec 期引用未注册导出物**
   - **触发条件**：编排层未注册或符号未导出
   - **系统行为**：按既有未定义符号路径诊断
   - **用户感知**：undefined symbol 诊断

### 5.25 cbe 多模块输出（US202612160001）

#### 5.25.1 业务规则

1. **每模块一对 .c/.h，out/src 下与源码目录同构**：`--emit-c` 输出目录中，
   每个参与编译的模块各产出一个 .c 文件与配套 .h 文件；**模块产物统一位于
   `out/src/` 之下**（与 `out/runtime/` 及未来 `out/deps/` 隔离——延续存量
   单文件 `out/src/<name>.c+.h` 布局）；**`out/src/` 内部目录结构与源码
   .cx 文件目录同构**（main.cx → out/src/main.c + main.h；
   ./lib/shapes.cx → out/src/lib/shapes.c + lib/shapes.h）；include 处理
   与相互链接交给 cc，编译器不做链接。
   - **验收条件**：`clux build main.cx --emit-c -o out` 且 main import
     ./lib/shapes → out/src 下存在 main.c，out/src/lib 下存在 shapes.c
     与 shapes.h
   - **验收条件**：全部 .c 经 cc 编译链接后运行，结果正确

1a. **模块间 include 从 import 镜像翻译，统一 `src/` 前缀**：使用方模块的
   .c/.h 中对被导入模块头文件的引用由 import 路径镜像翻译而来，路径以
   `src/` 为前缀——a（main.cx）import b（`import b from "./lib/b"`）→
   a 的产物翻译为 `#include "src/lib/b.h"`；cc 编译时只需
   `-I<out>` 即可完成全部依赖查找。
   - **验收条件**：main.c/main.h 中 `#include "src/lib/b.h"` 形态正确，
     cc 仅凭 `-Iout` 编译链接成功（不依赖其它 include 搜索路径）

2. **跨模块符号消歧**：跨模块同名符号经 naming 模块前缀消歧（既有
   `cbe_naming_module_symbol` 基建），双模块零符号冲突。
   - **验收条件**：main 与 shapes 各有同名 `helper` 函数 → cbe 输出
     两符号经模块前缀消歧，cc 链接零冲突

3. **class 方法渲染归属**：跨模块消费的 class 方法渲染在定义方 .c，
   使用方仅引用（与 §5.23 物化归属一致）。
   - **验收条件**：`shapes::Counter` 的方法体渲染在 out/src/lib/shapes.c
     （定义方目录同构路径），out/src/main.c 仅引用

4. **单文件特例兼容**：模块图为单节点（入口无 import）时，输出形态与
   现有单文件 --emit-c 行为兼容。
   - **验收条件**：单文件程序 emit 输出与改动前等价（既有 e2e
     01-entry~04-magic 零回归）

> **批次验收范围注记（US202612160001，2026-12-16 裁决）**：本批次以
> DT 单测验收覆盖落盘路径/include 文本/naming 消歧断言；上述验收条件中
> 的「cc 编译链接运行」「-Iout 编译链接」为规格终态，随 FFI（printf
> 通道）/test 子命令立项后以 e2e 门禁收口，不由本批次承载。

---

## MODIFIED Requirements

### 5.6 模块系统（M5）

#### 5.6.1 业务规则

1. **多模块编译（原为：单文件特例——模块名硬编码 "main"）**：
   模块以**规范路径**为唯一 key、文件 stem 为展示名；入口模块展示名仍为
   "main"（入口文件 stem 的特例，行为兼容）；依赖模块先于使用方编译
   （拓扑序，叶子先行）。
   ← (原为：`pipeline.c` 入口无模块则以 "main" 硬编码创建；编译器一次只
   看一个 .cx 文件)
   - **验收条件**：单文件程序 → 模块图为单节点，行为与改动前一致
   - **验收条件**：多文件程序 → 每模块一个 module 对象，key 不冲突

2. **exports 时机（M5 遗留裁决）**：依赖模块的符号表/导出面在**使用方
   sema 编译期之前**就绪（拓扑序保证）——「sema 编译期需查被导入符号但
   exports 在 run 后产出」的时序矛盾由**编译顺序**消除。
   ← (原为：exports 为 run 阶段产出，sema 编译期不可查)
   - **验收条件**：使用方 sema 编译期查 `mod::name` → 命中依赖模块已
     就绪的导出符号

3. **既有基建不变式保留**：modules rbtree；作用域链
   global→module→closure→argument→body；跨模块类型引用
   IMPORT→GET_MEMBER（不折叠）；方法存 attributes（不拼符号名）。
   - **验收条件**：既有 module/sema/exec 单测零回归

### 5.9 工具链

1. **build 多文件聚合（原为：单文件读取）**：`clux build <entry.cx>
   --emit-c -o <dir>` 入口仍为单个 .cx 文件；内部按模块图（§5.20）聚合
   编译，输出每模块一对 .c/.h（§5.25，统一位于 `out/src/` 下且目录与源码
   同构，模块间 include 带 `src/` 前缀）。
   ← (原为：--emit-c 链单文件读取，整个编译器一次只看一个 .cx 文件)
   - **验收条件**：build CLI 形态与参数不变；多文件程序完整编译输出

### 5.4 泛型（§6）

1. **实例化归属**：在既有「语义期物化（单态化+不动点循环）」基础上追加：
   **跨模块使用点的物化体归属定义方模块**（实例化请求路由协议，详见
   §5.23）。
   ← (原为：物化体一律拼进当前编译单元 program 树——单文件时代隐式归属
   唯一宿主模块，跨模块后该落点作废)
   - **验收条件**：跨模块泛型用例（`shapes::Box[i32]`）→ 物化体归属
     shapes（§5.23 详则）

---

## REMOVED Requirements

无删除章节。（flowcheck import alias 裸名兜底登记行为在 §5.21 规则 6 收紧，
属 MODIFIED 语义强化，非独立删除项。）

---

## 数据约束变更

### ADDED

#### 6.X 模块标识

1. **模块 key**：规范路径（Windows/POSIX 分隔符统一归一；大小写 Windows
   容忍但不依赖）——全编译会话内唯一。
2. **模块名**：文件 stem（展示/诊断用）；入口模块 "main" 为兼容特例。
3. **import alias**：import 语句声明的别名，使用方模块内引用被导入模块的
   唯一入口。

### MODIFIED

#### 6.Y exports 产出时机

1. **时机**：依赖模块完整编译（含导出面产出）先于使用方 sema ← (原为：
   exports 为 run 阶段产出，使用方编译期不可查)

---

## 术语变更

### ADDED

**模块图**
: 以入口 .cx 为根、沿 import/reexport 语句构成的有向依赖图；节点=模块，
  边=import/reexport 依赖；编译顺序为其拓扑序。

**规范路径**
: 分隔符归一（统一正斜杠）、`.`/`..` 段消解后的模块文件绝对路径；模块的
  唯一 key。

**circular import**
: 模块图中出现环（含 reexport 边构成的环）时的诊断名；本阶段一律报错
  拒绝。

**定义方模块（defining module）**
: 泛型模板（或任意符号）声明所在的模块；跨模块实例化的物化体归属该模块。

**实例化请求**
: 跨模块泛型使用点产生的（模板名+实参）二元组；由编排层路由至定义方模块
  的 fixpoint 机构化。

**reexport**
: `export * from "path"` 语句；把目标模块已导出符号经本模块传递导出。

---

## 合并检查清单

- [x] ADDED 内容已添加到对应章节（§5.20~§5.25 挂接在 §5.19 之后）
- [x] MODIFIED 内容已替换原有内容（§5.6 扩写 / §5.9 build 收紧 / §5.4 追加归属）
- [x] REMOVED 内容已从 SPEC.md 中删除（无）
- [x] 章节编号已重新整理
- [x] mermaid 图表可正常渲染

## 约束
- 规格要可验证、无歧义
- 每条规格必须有明确的验收标准
- 引用 SPEC.md 时要标注具体章节
- 不涉及技术实现细节（那是设计阶段的事）

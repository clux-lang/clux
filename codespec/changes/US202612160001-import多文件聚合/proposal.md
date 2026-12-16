# US202612160001-import多文件聚合 需求澄清

## 1. 背景与动机

### 1.1 现状痛点

clux 当前 **import/export 语法已完整落地但下游全断**：

- **parser 层完整**：`import x from "path"`（`src/parser/import.c:14`）、`export <decl>`
  标志子节点（`statement.c:249` read_export 前缀）、`export * from`（`reexport.c:32`）
  均已解析；lexer 关键字齐备（`lexer.c:122,132`）。
- **sema 层仅登记**：flowcheck 把 import alias 当外部符号做裸名兜底登记
  （`flowcheck_walk.c:1406-1436`），`::` 路径引用整跳；**不做任何模块加载**。
- **exec/cbe 层全缺**：exec 是 CTFE、类型级/函数级对象的执行工具，**不是模块级
  执行工具**——模块级语句（import/reexport）不做 exec 分派（`exec.c:91-92` 两槽
  NULL 是设计决定，非缺口）；真正的缺口是 exec **无法消费其它模块的导出物**
  （如 `A::b` 形态的跨模块函数调用/变量读取——当前 context 只有一个宿主模块）。
  cbe 白名单外拒绝（`cbe.c:90-93`）。
- **build 严格单文件**：`--emit-c` 链单文件读取，模块名硬编码 `"main"`
  （`pipeline.c:430-440`）；整个编译器一次只看一个 .cx 文件。
- **engine 基建齐备但闲置**：`clux_module_t`（name/globals/exports/scope/node）、
  context modules rbtree、调用帧作用域链 global→module→closure→argument→body
  均已实现且有单测（`engine/module.c`、`context.c:2557+`、`exec/call.c:80-124`），
  但**没有任何「加载文件→建模块」的运行时链路**。
- **泛型实例化落点错误**：物化体直接 `node_add_child(tree_in, body)` 拼进当前
  program 树（`semantic.c:1687` inst_materialize），exec CTFE 通道同样实例进当前
  context（`exec/generic.c`）——一切实例化都落在唯一宿主模块。跨模块 import 后
  「在被导入模块上物化」**无处落点**。

由此，conformance 多文件语料 `conformance/08-modules/`（main.cx + lib/shapes.cx，
`import shapes from "./lib/shapes"` + 四类导出符号消费）被 cbe conformance 门禁
**显式排除**（`test_cbe_conformance.cpp:9,174`——注记「多文件 import 语义归 M3-2
build 聚合」）。本 story 落地后该语料转为**断言设计文本参考**（不进门禁——
验收口径裁决见 §2.4）。

### 1.2 业务驱动

- **多文件工程能力**：clux 需求 #518/#519/#536 等后续项以及任何真实规模的项目都
  依赖先把多文件编译通道打通；单文件是当前最大的工程能力缺口。
- **cbe 多文件输出的前置**：`--emit-c` 已能产出可编译链接的 C，但仅限单文件；
  多模块 C 输出（每模块一 .c）需要先有多模块编译。
- **泛型归属正确性**：泛型实例化归属定义方模块是模块边界的本质要求——实例化体
  应随定义方模块导出、析构、被 cbe 渲染，而非散落在使用方。

## 2. 变更内容

### 2.1 功能清单

| 功能ID | 功能名称 | 优先级 | 说明 |
|--------|----------|--------|------|
| F-01 | 模块图构建（driver 层） | P0 | 入口 .cx DFS 解析 import 路径→加载依赖文件→拓扑序；路径规则=仅显式相对路径（`./`/`../`，基于导入文件目录，自动补 `.cx`），其余形态报错；**项目根逃逸禁令**——项目根两级判定：无 `clux.mod` 时=编译器执行（工作）目录（与 out 对应），引入后=`clux.mod` 所在目录（仅作根定位锚点，不作模块发现）；import 路径经 `..` 段消解后不得越出项目根（多级 `../` 攀爬越界、绝对路径一律报 import 路径逃逸诊断，拒绝加载项目根外任何文件；例：`clux build cmd/main.cx` → `../xxx` 为合法上限，`../..` 即逃逸）；**循环 import 报错拒绝**（circular import 诊断） |
| F-02 | 多模块流水线编排 | P0 | 每模块独立 parser→sema→emit；拆除 `"main"` 硬编码（`pipeline.c:432`）；模块以**规范路径**为 key、文件 stem 为名；依赖模块先于使用方编译（拓扑序，叶子先行） |
| F-03 | sema 跨模块符号解析 | P0 | import alias 绑定被导入模块符号表；`mod::name` 链解析**六类**导出符号（struct/class/func/type alias/var/interface）；class 属性与方法随类型对象整体导出（classdown 转写 EXPORT 原样保序 `classdown.c:171-175`，attributes 整体携带）；interface 导出支撑跨模块泛型约束（`T extends shapes::Shape`）；解决 M5 遗留的「sema 编译期需查被导入符号但 exports 在 run 后产出」时序问题 |
| F-04 | reexport 传递闭包 | P1 | `export * from "..."` 传递导入：main 可经中介模块访问上游导出；与 import 同款路径规则与循环检测 |
| F-05 | exec 跨模块导出物消费 | P1 | exec 作为 CTFE **只消费模块导入的内容、不关心 import**：模块编排层把被导入模块的导出物注册进 context modules 表，exec 经 `A::b` 路径消费已注册导出物（跨模块函数调用/变量读取/类型构造）；**不对 STMT_IMPORT/STMT_REEXPORT 做 exec 分派**（exec 是函数级工具，模块级语句在进入 exec 前已被编排层消解）；跨模块调用帧 current_module 切换基建已有（`exec/call.c:80-124`） |
| F-06 | 泛型实例化归属重构 | P0 | **定义方模块物化**：使用点把实例化请求（模板名+实参）发回定义方模块的 pipeline，由其 fixpoint 机构化并纳入自身模块（后续随模块导出）；物化体归属定义方 module 的 namespace/exports 协议 |
| F-07 | cbe 多模块输出 | P1 | **每模块一对 .c/.h，统一位于 out/src 下且与源码目录同构**（main.cx → out/src/main.c+main.h；lib/shapes.cx → out/src/lib/shapes.c+lib/shapes.h；与 out/runtime 及未来 out/deps 隔离）；模块间 include 从 import 镜像翻译并带 `src/` 前缀（`#include "src/lib/b.h"`，cc 仅需 `-Iout`）；naming 模块前缀已有双模块消歧基建（`cbe_naming_module_symbol`、module_hash）；include/链接交给 cc |
| F-08 | 验收门禁：跨模块泛型用例 + cbe 落盘断言 | P0 | 新增跨模块泛型实例化验收用例（`shapes::Box[i32]` 形态，物化体归属定义方）；cbe 多模块落盘产物 DT 断言（路径/include 文本/naming 消歧）；conformance/08-modules 仅作文本参考、e2e 门禁留待 FFI/test 立项（验收口径裁决见 §2.4） |

> **优先级定义**
> - P0：MVP必须——多文件编译链路无法绕过
> - P1：重要增强——reexport/exec/cbe 是模块系统完整性要求

### 2.2 用户故事

**US-01**：作为 clux 多文件开发者，我希望在 main.cx 中
`import shapes from "./lib/shapes"` 并消费 `shapes::Point/scale/version/Pair`
四类导出符号，以便把项目拆成多文件组织。

**验收标准**：
- [x] `conformance/08-modules/main.cx` 语义（exportedType/exportedFunc/
      exportedVar/exportedTypeAlias/localCodeSeesImport 五组）以 DT 单测覆盖
      （语料仅作文本参考，不进门禁——§2.4 裁决）
- [x] 循环 import（a↔b）报 `circular import` 诊断，非崩溃
- [x] 路径非法形态（裸名/绝对路径/缺文件）报明确诊断
- [x] 路径逃逸（`..` 段消解后越出项目根）报明确诊断，拒绝加载项目根外文件
- [x] 未 export 符号经 `mod::` 访问报不可见诊断

**US-04**：作为库作者，我希望 `export class Counter`（属性/方法随类型整体
导出）与 `export interface Shape`（供跨模块泛型约束 `T extends shapes::Shape` 引用）
可被导入方消费，以便导出面覆盖 class/interface 两类形态。

**验收标准**：
- [x] `shapes::Counter` 跨模块构造 + 实例方法调用 + 属性访问全链路通过
      （class 属性/方法经类型对象 attributes 整体携带——classdown 转写
      `classdown.c:171-175` EXPORT 原样保序已核）
- [x] `export interface Shape` 被导入方泛型约束 `T extends shapes::Shape` 引用，
      约束判定按既有 interface 协议执行
- [x] cbe 输出中 class 方法渲染在定义方 .c，导入方仅引用

**US-02**：作为泛型库作者，我希望在被导入模块中定义泛型（`export class Box[T]`），
在 main 中使用 `shapes::Box[i32]`，实例化体**归属 shapes 模块**（随其导出、被
cbe 渲染进 shapes.c），以便实例化不散落在使用方。

**验收标准**：
- [x] 新增跨模块泛型验收用例：main 消费 `shapes::Box[i32]` 全链路通过
- [x] 物化实例在 shapes 模块的符号命名空间中（非 main）
- [x] cbe 输出中实例化体渲染在 shapes.c（定义方），main.c 只保留引用

**US-03**：作为 clix/cbe 用户，我希望 `clux build main.cx --emit-c -o out` 产出
`out/src/main.c` + `out/src/lib/shapes.c` + 配套 .h（模块产物统一位于 out/src 下
且与源码目录同构，与 out/runtime 隔离；模块间 include 带 `src/` 前缀，cc 仅需
`-Iout`），用 cc 编译链接后运行结果正确，以便多文件工程获得与单文件一致的
C 输出体验。

**验收标准**：
- [x] cbe 多模块落盘产物 DT 断言全通过：out/src 同构路径、include `src/` 前缀
      文本、cc 仅需 `-Iout`（e2e emit→cc→运行门禁留待 FFI/test 立项——§2.4 裁决）
- [x] 双模块符号通过 naming 模块前缀消歧，零冲突
- [x] 现有 01-entry~04-magic 单文件 e2e 零回归

### 2.3 不在范围内

- **`clux.mod` 项目级多文件**：不读取任何清单文件；模块发现完全由 import 语句驱动。
- **三方件/包管理**：不支持任何外部依赖；import 仅指向本仓库/本目录文件。
- **import 环放行**：循环 import 一律报错拒绝；类型/签名级环放行如后续有需求单独立项。
- **非显式相对路径**：裸名（`"shapes"`）、绝对路径、包名式（`"std/io"`）import 本
  阶段不实现，报错引导。此约束与「无 clux.mod」边界一致。
- **项目根逃逸**：import 路径经 `..` 段消解后越出项目根（项目根两级判定：无
  `clux.mod` 时=编译器执行目录，引入后=`clux.mod` 所在目录；与 out 对应）一律
  报路径逃逸诊断拒绝，禁止加载项目根外任何文件（与 out/src 输出隔离分仓配套
  的安全边界）。
- **增量编译/缓存**：每次全量编译全部依赖；模块级缓存/指纹后续立项。
- **动态加载**：无 dlopen 语义；import 全部静态链接。

### 2.4 验收口径裁决（2026-12-16）

- **本 story 全程以 DT 单元测试验收**：
  - `conformance/08-modules/` 语料在 test 子命令落地前**仅作断言设计文本参考**，
    不进 conformance 门禁；`test_cbe_conformance.cpp:9,174` 的排除名单
    **保留不摘除**。
  - e2e emit→cc→运行门禁在 FFI（printf 通道）完成前不可行（无 printf），
    留待 FFI/test 子命令后续立项（tasks T3.4 登记）；cbe 多模块输出以
    **落盘产物断言**替代（路径/include 文本/naming 消歧）。
  - 长期验收态（conformance 转正 + e2e 黑盒门禁）随 FFI/test 立项收口，
    不由本 story 承载。
- 下文 conformance 与 e2e 相关表述均按本节口径理解。

## 3. 影响分析

### 3.1 受影响的规格

| 规格章节 | 变更类型 | 说明 |
|----------|----------|------|
| 白皮书 §8 模块（docs/whitepaper/08-modules.md） | 修改 | 与实现面收敛：路径规则（仅显式相对）、循环报错、reexport 闭包、泛型归属；`clux.mod` 相关表述标注「规划中，未实现」 |
| 全量 spec §5.x 模块相关节 | 修改 | import 解析规则、模块图构建、跨模块符号可见性与 `::` 链协议 |
| 全量 spec 泛型实例化节 | 修改 | 实例化归属：定义方模块物化协议 |
| 全量 spec cbe 节 | 修改 | 每模块一 .c 输出形态 |

### 3.2 受影响的设计

| 设计章节 | 变更类型 | 说明 |
|----------|----------|------|
| driver 层设计 | 新增 | 模块图构建器：DFS import 扫描、路径解析、拓扑排序、循环检测 |
| sema pipeline 编排 | 修改 | 单 pipeline run→多模块编排（拓扑序，叶子先编译）；`"main"` 模块硬编码拆除（`pipeline.c:432`） |
| sema 符号解析 | 修改 | import alias 绑定、跨模块符号查找、exports 产出时序（M5 遗留问题裁决落地） |
| 泛型 fixpoint 机构 | 修改 | 实例化请求跨模块路由：使用点→定义方模块 pipeline |
| exec | 修改 | 跨模块导出物消费通道：`A::b` 路径解析到已注册模块导出物；模块级语句不做 exec 分派（维持现状设计决定） |
| cbe | 修改 | 多模块 program 集合输入；每模块一 .c 渲染 |

### 3.3 破坏性变更

- **是否有破坏性变更**：否（语言语法零变更；import/export 语法已存在不动）
- **影响范围**：
  - `pipeline.c:432` `"main"` 硬编码拆除——所有依赖 pipeline 创建模块的 sema
    测试需核对（入口模块名仍可为 "main"（文件 stem），行为兼容）。
  - build CLI 行为不变（仍 `clux build <file.cx> --emit-c -o <dir>`），仅内部
    从单文件变多文件。
  - conformance 门禁：`test_cbe_conformance.cpp:9,174` 的排除名单在
    test 子命令落地前**保留不摘除**（§2.4 裁决——语料仅作断言设计文本参考），
    非破坏。
- **迁移方案**：无需迁移；单文件程序 = 模块图为单节点的特例，现有单文件行为
  逐一由既有测试回归保障。

### 3.4 依赖关系

- engine module 基建（module.c/context.rbtree/调用帧链）已就绪，无前置依赖。
- naming 模块前缀消歧（cbe #509/M1-5 批次）已就绪。
- 与 #518（cbe 模板失败面）/ #519（cbe metadata 失败面）正交：本 story 的跨模块
  泛型验收用例若触达 cbe 模板失败面，按既有门禁分类（known deferred face）挂起，
  不阻塞本 story。

## 4. DFX约束

### 4.1 性能

| 约束项 | 指标 | 优先级 |
|--------|------|--------|
| 模块图构建 | 线性于文件数+import 数；无二次路径比较（规范路径一次归一） | P1 |
| 全量编译 | conformance 规模（<20 文件）秒级 | P1 |

### 4.2 可靠性

| 约束项 | 要求 | 优先级 |
|--------|------|--------|
| 循环 import | 明确诊断 + 快速失败，不得栈溢出/死循环 | P0 |
| 文件缺失/权限 | 明确诊断（含 import 站点位置回溯链） | P0 |
| 路径归一 | Windows/POSIX 分隔符统一；大小写在 Windows 容忍但不依赖 | P1 |
| 内存 | 多模块 sema 用完即销毁（M5 决策延续），ASAN 零泄漏 | P0 |

## 5. 里程碑

| 里程碑 | 交付内容 | 完成标志 |
|--------|----------|----------|
| M1 | F-01 模块图构建 + F-02 多模块流水线编排 + F-03 sema 跨模块符号解析 | 跨模块符号解析/循环 import/路径错误/逃逸诊断 DT 单测全通过（conformance 语义以 DT 覆盖——§2.4 裁决） |
| M2 | F-06 泛型归属重构 + F-04 reexport + F-05 exec 跨模块通道 | 跨模块泛型用例 check+exec 全绿；reexport 闭包用例通过 |
| M3 | F-07 cbe 多模块输出 + F-08 验收门禁收口 | cbe 多模块落盘断言单测全绿（out/src 同构/include 前缀/naming 消歧）；e2e 门禁 FFI 后续立项登记（T3.4）；全量回归 + ASAN 零泄漏 |

# US202612160001 Design 增量设计

> 本文档描述对 DESIGN.md 的增量变更。
> 完成后需合并到全量 DESIGN.md 中。

---

## 1. 设计背景

### 1.1 设计目标

打通 import 驱动的多文件编译全链路（对应 delta-spec §5.20~§5.25）：

1. **模块图构建**：以入口 .cx 为根、沿 import/reexport DFS 构建有向图；
   规范路径唯一 key；循环检测（报诊断非崩溃）；拓扑排序（叶子先行）。
2. **多模块编排**：拆除 pipeline `"main"` 硬编码（`pipeline.c:432`），按
   拓扑序逐模块编译；依赖模块的导出面先于使用方 sema 就绪（M5 遗留
   exports 时机裁决落地）。
3. **跨模块符号解析**：`mod::name` 六类导出符号消费；未导出符号不可见；
   flowcheck 裸名兜底对外部符号收紧。
4. **泛型定义方物化**：跨模块使用点的实例化请求路由回定义方模块
   fixpoint，物化体归属定义方。
5. **exec 导出物消费**：编排层注册被导入模块导出物，exec 经 `A::b`
   路径消费（exec 是 CTFE 函数级工具，模块级语句不做 exec 分派——
   维持设计决定）。
6. **cbe 多模块输出**：每模块一对 .c/.h，统一位于 out/src 下且与源码目录
   同构；模块间 include 从 import 镜像翻译并带 `src/` 前缀（cc 仅需 -Iout）。

### 1.2 设计约束

1. **pipeline 19 层洋葱不变**：pipeline 保持单模块编译职责；多模块逻辑
   不进层表。
2. **engine module 基建不动结构**：`clux_module_t`（name/node/globals/
   exports/scope 协议）、context modules rbtree、作用域链
   global→module→closure→argument→body 均延续。
3. **单文件特例兼容**：模块图为单节点时行为与现状一致（入口模块名
   仍为 "main"、既有 e2e 零回归）。
4. **每文件只 parse 一次**：图构建期完整 parse，AST 按模块缓存，拓扑序
   编译直接复用。
5. **exec 分派表模块级语句槽位维持 NULL**：STMT_IMPORT/STMT_REEXPORT
   不做 exec 分派（本 story 不新增）。
6. **诊断全英文、快速失败**：每个阶段边界快速失败，不级联二次错误；
   循环/缺文件/非法形态/路径逃逸诊断含 import 站点回溯链。
7. **依赖不得逃逸出项目根（安全约束）**：项目根按两级判定协议确定——无
   `clux.mod` 时=编译器执行（工作）目录（与输出目录 out 对应），引入
   `clux.mod` 后=其所在目录（仅作根定位锚点，不作模块发现）；import 路径
   经 `..` 段消解后必须落在项目根内——多级 `../` 攀爬越界、绝对路径一律
   报错拒绝，禁止加载项目根外任何文件（与 out/src 输出隔离分仓配套的
   边界不变式；例：`clux build cmd/main.cx` → main.cx 中 `../xxx` 为合法
   上限，`../..` 即逃逸）。**实现范围注记**：clux.mod 当前不存在于语言中，
   本 story 仅实现执行目录分支；`clux.mod` 根定位分支为协议预留，随清单
   文件立项实现。
8. **ASAN 零泄漏**：多模块 sema 用完即销毁（M5 决策延续）。

### 1.3 非目标

- clux.mod 清单文件、包管理、三方件（模块发现完全由 import 驱动）。
- 增量编译 / 模块级缓存 / 指纹。
- 动态加载（dlopen）语义。
- import 环放行（类型/签名级环后续单独立项）。

---

## 2. 设计决策

### 2.1 模块图构建器落点——src/module/ 新目录

**决策**：新增 `src/module/`（`graph.h`/`graph.c`），作为编译期模块图
构建的独立编译单元；与 `src/engine/module.c`（运行时模块对象）职责分层。

**背景**：模块图是 parser 与 pipeline 之间的编译期概念（路径解析、DFS、
拓扑排序、import 站点回溯）；engine 的 `clux_module_t` 是运行时命名边界
对象（globals/exports/scope）。两者同名不同层，须物理分离避免耦合。

**方案对比**：

| 方案 | 优点 | 缺点 |
|------|------|------|
| src/module/ 新目录（采纳） | 编译期图/运行时对象分层清晰；与 src/parser、src/sema、src/cbe 平级 | 新增顶层目录 |
| src/core/ 与 program_t 同层 | 模块图是中性交接物 | core 是引擎无关基建，模块图依赖 parser（取 import 列表），放 core 引入反向依赖 |
| src/cmd/ driver 层 | 贴近 CLI | 模块图被 build 与后续 test/run 子命令共用，放 cmd 无法复用 |

**理由**：
- 图构建依赖 parser（完整 parse 取 AST 与 import 语句），必须在 parser
  之上、cmd 之下——src/module/ 是唯一不引入反向依赖的平级落点。
- 后续子命令（run/test）复用同一编排链路，不锁定在 build。

### 2.2 import 扫描方式——完整 parse 一次 + AST 缓存

**决策**：图构建期对每个文件做**完整 parser 解析**，AST 按模块缓存于
图节点；拓扑序确定后 sema 编译直接消费缓存 AST，不再二次 parse。

**背景**：parser 层 import/reexport 语法已完整（`import.c:14`/
`reexport.c:32`/`statement.c:249`）。

**方案对比**：

| 方案 | 优点 | 缺点 |
|------|------|------|
| 完整 parse + AST 缓存（采纳） | 每文件只 parse 一次；import 站点位置（诊断回溯链）天然来自 AST；parse 错误在图构建期统一暴露 | 图构建期需处理 parse 错误面 |
| 轻量 token 扫描 | 图构建更快 | 每文件解析两次；import 位置回溯需独立维护；两套解析路径漂移风险 |

**理由**：
- conformance 规模（<20 文件）parse 开销可忽略，性能约束（proposal
  §4.1）不构成区分点。
- parse 错误在图构建期快速失败符合「阶段边界快速失败」既有纪律。

### 2.3 编排架构——独立编排器驱动 pipeline

**决策**：多模块编排放 `src/module/orchestrate.c`（编排器）；pipeline_run
保持单模块职责与签名不变，由编排器按拓扑序逐模块装配并调用。

**背景**：当前 build 链（`build.c:127` emit_c）单文件直通：read→parse→
pipeline_run→pipeline_output→cbe_emit_program。pipeline 入口的模块装配
兜底是 `"main"` 硬编码（`pipeline.c:430-440`）。

**方案对比**：

| 方案 | 优点 | 缺点 |
|------|------|------|
| 独立编排器（采纳） | pipeline 19 层零改动；单模块职责内聚；可被 build/run/test 复用 | build 链改造面稍大 |
| pipeline_run 内部全包 | 调用方无感 | 图构建/循环检测/拓扑排序塞进 pipeline，破坏洋葱模型层职责；pipeline 产生模块级副作用 |

**理由**：
- 编排是**模块级**关注点，pipeline 是**单模块内**关注点——两者正交，
  与洋葱引擎「层表只管单模块变换」一致。
- pipeline 兜底路径保留（sema->module 为空仍创建模块）——单模块测试
  直调 pipeline_run 的既有用例零改动。

**pipeline 侧唯一改动**：模块装配协议——编排器**预创建** engine module
（按文件 stem 命名）挂到 sema 后再调 pipeline_run；pipeline 入口发现
sema->module 已挂则直接使用（现有 if (!module) 分支天然兼容）。硬编码
"main" 仅在无编排器直调场景保留（入口文件 stem 为 main.cx 时等价）。

### 2.4 跨模块符号解析通道——context modules 表单通道

**决策**：使用方 sema check 期查询被导入模块导出符号走 **context
modules rbtree 单通道**——依赖模块完成编译（含模块级语句执行、engine
module 注册、exports/globals 名表填充）后，使用方 sema 才开始。

**背景**：M5 v2 设计里 modules rbtree 是模块唯一注册表；exports 为
run 阶段产出曾致「sema 编译期不可查」时序矛盾（M5 遗留）。delta-spec
§5.21 时序图裁决：拓扑序消除矛盾。

**方案对比**：

| 方案 | 优点 | 缺点 |
|------|------|------|
| context modules 表单通道（采纳） | 与 exec 消费同一通道（`A::b` 走 GET_MEMBER 查 modules 表）；一套可见性判定（exports 名表）；M5 架构延续 | 依赖模块须完成到模块级执行 |
| sema 期独立导出索引 | exports 与 run 解耦 | 两套导出表（sema 期索引 + run 期 exports）漂移；可见性判定重写一份 |

**理由**：
- **单通道即单一事实源**：可见性（是否在 exports）与符号值（类型/
  签名/值）都从 context 查，import 不改变符号行为只改变可见范围
  （delta-spec §5.21 规则 5）天然成立。
- 拓扑序下「依赖模块完整走完 → 使用方 sema 开跑」与 delta-spec §5.21
  时序图逐帧对应；对 check 期而言 exports 已是**既有事实**而非未来产物。
- 跨模块类型引用 IMPORT→GET_MEMBER 不折叠的既有协议（M5 不变式）直接
  复用，check 侧只需在 GET_MEMBER 解析处接入 modules 表查询。

**时序细节**：多模块编译中每个模块的「编译」界定为完整链（parse 缓存
→ pipeline_run → 模块级语句执行注册 exports）。编排器按拓扑序推进，
模块 N 完成全部三段后模块 N+1 才开始 pipeline_run。

### 2.5 泛型实例化路由——编排器中转

**决策**：跨模块泛型使用点（`shapes::Box[i32]`）产生的实例化请求由
**编排器中转**：使用方 sema 收集请求（模板名+实参+来源定位）→ 编排器
把请求转交定义方模块的 pipeline 增量重跑（fixpoint 消费新请求物化）→
物化体归属定义方模块，实例引用回填使用方。

**背景**：现状物化体一律 `node_add_child(tree_in, body)` 拼进当前编译
单元（`semantic.c:1687`）——单文件时代隐式归属唯一宿主，跨模块后落点
作废（delta-spec MODIFIED §5.4）。拓扑序保证定义方模块先于使用方编译，
定义方 pipeline/fixpoint 机构已存在且可增量重入（T2.1 fixpoint 段 +
install/instantiate 两层）。

**方案对比**：

| 方案 | 优点 | 缺点 |
|------|------|------|
| 编排器中转（采纳） | sema 保持模块内关注点；路由/归属策略集中在编排层；定义方 fixpoint 重用既有机构 | 多一跳中转 |
| sema 内直调定义方 fixpoint API | 少一层 | sema 产生跨模块副作用；模块间耦合进层表；归属协议散落 |

**理由**：
- 与 2.3 同构：跨模块的编排类决策一律归编排器，层表/趟保持模块内纯粹。
- 定义方模块物化后其导出面**扩充**（新实例可被后续使用方消费），编排器
  天然掌握「哪个模块的 fixpoint 需要重跑、以什么顺序」的全局视野。
- exec CTFE 通道同归属（delta-spec §5.23 规则 4）：exec 侧实例化请求
  同经编排器路由到定义方，禁止实例进使用方 context。

### 2.6 cbe 多模块输出——out/src 下目录同构 + include src 前缀翻译

**决策**：cbe 保持单 program 渲染职责（`cbe_emit_program` 不改签名），
编排器按模块逐个调用；落盘布局为**模块产物统一位于 `out/src/` 之下，
`out/src/` 内部目录与源码 .cx 目录同构**——每模块一对 .c/.h
（main.cx → out/src/main.c+main.h；lib/shapes.cx → out/src/lib/shapes.c+
lib/shapes.h，输出子目录按需创建）；`out/src/` 与 `out/runtime/`（既有）
及未来 `out/deps/` 隔离，延续存量单文件 `out/src/<name>.c+.h` 分层。
**模块间 include 从 import 语句镜像翻译，统一加 `src/` 前缀**：使用方
a（main.cx）`import b from "./lib/b"` → a 的产物中 `#include "src/lib/b.h"`
——cc 编译时只需 `-I<out>` 即可完成全部依赖查找。

**背景**：`cbe_emit_program` 已产出单 program 的 .c+.h（`<out>/src/
<name>.c+.h` + `<out>/runtime/cluxrt.c+.h`）；naming 模块前缀消歧基建
已就绪（`cbe_naming_module_symbol`、module_hash）。2026-12-16 用户裁决
（两条）：①输出目录结构与源码 cx 目录同构（替代早前平铺 lib_shapes.c
方案）；②模块产物不落 `out/` 根而延续隔离分层（src/runtime/deps 三仓），
模块间 include 镜像 import 并带 `src/` 前缀使 cc 仅需 `-Iout`——delta-spec
§5.25 已同步勘误。

**方案对比**：

| 方案 | 优点 | 缺点 |
|------|------|------|
| out/src 下目录同构 + include src 前缀（采纳） | 嵌套目录下同名 stem 不冲突；源码↔产物映射直观；与 runtime/deps 隔离清晰；cc 单一 `-Iout` 查找 | 落盘需按相对路径建子目录；include 生成需统一前缀规则 |
| out/ 根目录同构（out/lib/shapes.c） | include 路径少一层前缀 | 破坏存量 src/runtime 分层；未来 deps 无隔离空间 |
| 平铺 + 路径前缀消歧（lib_shapes.c） | 落盘简单 | 不同目录同名 stem 需要扁平化改名规则，映射不直观 |
| stem 直接命名 | 最简单 | 同名 stem 的 .c 在同一输出目录冲突 |

**理由**：
- **分层隔离延续存量事实**：单文件时代产物已在 `out/src/`，runtime 在
  `out/runtime/`——多模块产物镜像进 `out/src/` 是最小扰动扩展，未来
  `out/deps/`（三方 C 依赖）天然有独立落点，互不污染。
- **include 镜像 import + `src/` 前缀使 -Iout 单锚点成立**：全部模块
  include 形如 `#include "src/lib/b.h"`，从输出目录根出发可寻址任何
  模块头文件——cc 命令行不随模块数增长。
- 目录嵌套天然消歧，无需发明扁平化改名规则。
- cluxrt 复制一份至输出目录根部（runtime/cluxrt.c+.h），引用路径同为
  `-Iout` 锚点下的 `runtime/cluxrt.h`——目录自包含可独立分发的既有
  特性保留。
- 单文件特例：模块图单节点时输出形态与现状完全等价（入口 stem 命名，
  `out/src/main.c`），既有 e2e 01-entry~04-magic 零回归。

---

## 3. 数据模型变更

### 3.1 新增结构

#### module_graph_t（src/module/graph.h）

| 字段 | 类型 | 说明 |
|------|------|------|
| nodes | vec_t* | module_node_t* 全体节点（入口优先） |
| by_key | hashmap（key=规范路径字符串） | 规范路径 → 节点索引，唯一 key 查找 |
| order | vec_t* | 拓扑序结果（module_node_t*，叶子先行） |
| allocator | allocator_t* | 借用 |

所有权：nodes/order 归图所有；AST 归节点所有，图销毁时随节点 delete。

#### module_node_t

| 字段 | 类型 | 说明 |
|------|------|------|
| key | string_t* | 规范路径（分隔符归一、`.`/`..` 段消解、统一正斜杠） |
| display_name | string_t* | 文件 stem（展示/诊断用） |
| source | string_t* | 源码文本（parse 输入，借用至 AST 构建） |
| ast | node_t* | 缓存的完整 program AST（图构建期 parse 产出） |
| imports | vec_t* | import_edge_t*：alias + 路径字面量 + 站点 loc |
| reexports | vec_t* | reexport_edge_t*：路径字面量 + 站点 loc |
| deps | vec_t* | 依赖节点指针（import+reexport 合并，去重） |
| state | enum {WHITE, GRAY, BLACK} | DFS 三色（环检测） |

不变式：`key` 全图唯一；`deps` 中每个依赖节点均在本图 nodes 内（无悬空
边——缺文件诊断在建边期完成）。

### 3.2 修改结构

#### program_t（include/core/program.h）——不变

单模块中性交接物协议不变；多模块表现为**多个 program 实例**（每模块
一个），由编排器持有列表。cbe 按单 program 逐个渲染。

#### clux_module_t（include/engine/module.h）——不变

name/node/globals/exports/scope 协议延续；多模块下每模块一个实例，
注册进 context modules rbtree（按 display_name 或规范路径挂 key，实施
批次核对 rbtree 现行 key 协议后定，倾向沿用现行 name key + 编排器保证
stem 不冲突场景的唯一性诊断）。

---

## 4. 接口设计变更

### 4.1 新增接口（src/module/graph.h）

```c
/* 构建模块图：入口完整 parse → DFS import/reexport 解析 → 全部依赖
   parse 缓存。四类快速失败诊断（均含站点回溯链，英文文案）：
   - import path form invalid（非 ./ ../ 开头）
   - import path escapes project root（.. 段消解后越出项目根，含
     绝对路径——项目根无 clux.mod 时=编译器执行目录，引入后=clux.mod
     所在目录，与 out 对应）
   - module not found（补 .cx 后不存在）
   - circular import（含环路径 a -> b -> a）
   返回 0 成功；错误经 compiler diag 通道产出。 */
int module_graph_build(allocator_t *allocator,
                       clux_diag_sink_t *diag,       /* 既有诊断通道形态，实施批对齐 */
                       const char *entry_path,
                       module_graph_t **out_graph);

/* 拓扑排序：叶子先行；返回内部 order（借用，不转移所有权）。 */
vec_t *module_graph_topo_order(module_graph_t *graph);

void delete_module_graph(module_graph_t **graph);
```

#### 编排器（src/module/orchestrate.h）

```c
/* 多模块编排主入口（build/run/test 共用）：
   1. module_graph_build 建图
   2. 按拓扑序逐模块：预创建 engine module 挂 sema → pipeline_run →
      模块级执行注册 exports/globals → program 产出入列表
   3. 使用方 sema 期间收集的跨模块实例化请求 → 编排器路由定义方
      fixpoint 增量重跑 → 物化归属定义方、引用回填
   4. 返回 program 列表（拓扑序，供 cbe 逐个渲染）
   任一阶段快速失败。 */
int module_orchestrate(allocator_t *allocator,
                       const char *entry_path,
                       vec_t **out_programs);   /* program_t* 列表 */
```

### 4.2 修改接口

#### pipeline_run（src/sema/pipeline.c）——签名不变，装配协议扩展

- 编排器预创建 module（文件 stem 命名）挂 `sema->module` 后调用；
  pipeline 入口 `if (!module)` 分支保留（单模块直调兼容路径）。
- `"main"` 硬编码仅存于无编排器兜底分支；入口模块经编排器时以入口
  文件 stem 命名（main.cx → "main"，行为兼容）。

#### cbe_emit_program（src/cbe/cbe.c）——签名不变，落盘路径参数化

- 增加按模块相对路径落盘的入口（或输出目录参数语义扩展）：编排器传入
  模块相对源码树的路径（lib/shapes.cx → "lib/shapes"），落盘时按需
  创建子目录，统一落在 `out/src/` 之下（out/src/lib/shapes.c +
  out/src/lib/shapes.h）。
- **模块间 include 从 import 镜像翻译，带 `src/` 前缀**：使用方产物引用
  被导入模块头文件时生成 `#include "src/lib/b.h"`（import "./lib/b"
  的镜像），printer include 生成按此协议；cc 仅 `-Iout` 即可寻址全部
  模块头与 cluxrt。
- cluxrt 复制保持输出目录根部一份（runtime/，`#include "runtime/cluxrt.h"`
  同 `-Iout` 锚点）。

#### flowcheck import alias 处理（src/sema/flowcheck_walk.c:1406-1436）——语义收紧

- 裸名兜底登记对外部符号**不再放行**：import alias 仅作 `mod::name`
  链的模块名绑定；裸名消费未导出符号 → 报 undefined symbol。

---

## 5. 流程设计

### 5.1 build 多文件聚合全流程

```mermaid
flowchart TD
    A[clux build main.cx --emit-c -o out] --> B[module_graph_build]
    B --> B1[入口完整 parse AST 缓存]
    B1 --> B2[DFS import/reexport 边解析]
    B2 -->|路径形态非法| E1[import path form invalid 诊断]
    B2 -->|路径逃逸项目根| E1a[import path escapes project root 诊断]
    B2 -->|文件缺失| E2[module not found 诊断+回溯链]
    B2 -->|GRAY 命中| E3[circular import 诊断+环路径]
    B2 --> B3[全部依赖 parse 缓存]
    B3 --> B4[拓扑排序 叶子先行]
    B4 --> C[module_orchestrate 拓扑序逐模块]
    C --> C1[预创建 engine module stem 命名]
    C1 --> C2[pipeline_run 19 层单模块]
    C2 --> C3[模块级执行注册 exports]
    C3 --> C4[program 产出入列表]
    C4 -->|下一模块| C1
    C4 --> D[实例化请求路由: 使用方请求→定义方 fixpoint 增量重跑]
    D --> E[cbe 逐 program 渲染]
    E --> E4[落盘 out/src 下目录同构 + include src前缀 cc仅-Iout]
    E4 --> F[全部诊断打印/返回]
```

**流程说明**：

1. 图构建一次性完成（含全部文件 parse），四类 import 错误（形态非法/
   逃逸项目根/文件缺失/循环）全部在此边界快速失败——下游不再出现
   「编译到一半才发现路径错」。
2. 拓扑序逐模块三段（装配→pipeline→执行注册）严格串行；模块 N 的
   exports 就绪是模块 N+1 sema 查询的前置条件（§2.4 时序裁决）。
3. 实例化路由发生在使用方 sema 收集完请求之后、cbe 渲染之前；定义方
   fixpoint 增量重跑后其 program 产物更新，编排器重新收集。

### 5.2 跨模块实例化路由时序

```mermaid
sequenceDiagram
    participant Main as main（使用方 sema）
    participant Orch as 编排器
    participant Shapes as shapes（定义方 pipeline）

    Shapes->>Orch: 先完成（拓扑序保证）program/exports 就绪
    Orch->>Main: 使用方 pipeline_run 开始
    Main->>Main: 遇 shapes::Box[i32] → 收集实例化请求（不本模块物化）
    Main->>Orch: 提交请求（模板名+实参+定位）
    Orch->>Shapes: 转交请求 → fixpoint 增量重跑
    Shapes->>Shapes: 机构化 Box[i32] → 物化体归属 shapes program
    Shapes-->>Orch: 更新后的 program + 实例符号引用
    Orch-->>Main: 实例引用回填（main 不持有物化体）
```

### 5.3 异常流程

1. **循环 import**：DFS 三色标记 GRAY 命中即快速失败，输出环路径
   （`circular import: a -> b -> a`），不栈溢出不死循环。
2. **文件缺失**：补 `.cx` 后不存在 → `module not found`，诊断含 import
   站点位置 + 解析后目标路径 + 从入口到站点的回溯链。
3. **路径非法形态**：不以 `./`/`../` 开头 → `import path form invalid`，
   不静默尝试任何解析。
4. **路径逃逸项目根**：`..` 段消解（规范路径归一）后越出项目根
   （无 clux.mod 时=编译器执行目录，引入后=clux.mod 所在目录；
   与 out 对应），含绝对路径 →
   `import path escapes project root`，拒绝加载项目根外任何文件，
   不静默尝试任何解析。
5. **未导出符号**：`mod::name` 命中但不在目标模块 exports →
   `symbol not exported`（含定义位置提示）；裸名消费 →
   `undefined symbol`。

---

## 6. 风险与缓解

| 风险 | 可能性 | 影响 | 缓解措施 |
|------|--------|------|----------|
| 多模块 sema 生命周期：依赖模块 sema 销毁后 engine module/scope 借用悬空（既有教训：子 sema 销毁使 module_info 悬空） | 中 | 高 | 模块 engine 对象注册进 context 后生命周期归 context；sema 销毁时序在编排器集中管理；ASAN 扫描为收口门禁 |
| modules rbtree key 协议与 stem 重名：两依赖模块同 stem（a/util.cx 与 b/util.cx） | 中 | 中 | 实施批次核对现行 rbtree key；若 name key 则编排器加同 stem 诊断或改规范路径 key（delta-spec §5.20 规则 2 已锚定规范路径为唯一 key） |
| 实例化路由的 fixpoint 重入收敛：定义方增量重跑可能再产生新的跨模块请求（定义方又消费第三方模块） | 低 | 高 | 路由循环以拓扑序+fixpoint 不动点既有收敛协议兜底；验收用例含跨模块多级泛型链 |
| cbe 模块间 include 路径生成（`#include "src/lib/b.h"` 统一前缀协议） | 中 | 中 | include 从 import 语句镜像翻译，全部相对 `-Iout` 锚点（无 `../` 相对攀爬）；e2e cc 仅凭 -Iout 编译链接门禁覆盖；cluxrt 同锚点（runtime/）复核 |
| conformance/08-modules 复活暴露存量语义缺口（语料陈旧适配面） | 高 | 中 | M2-7a 先例：逐例归因（修语料或修实现），known deferred face 挂起不阻塞（与 #518/#519 正交） |
| Windows/POSIX 路径归一（分隔符/大小写） | 中 | 中 | 规范路径统一正斜杠 + 段消解一次归一（消解结果同时用于项目根逃逸检查——越界即 `import path escapes project root` 诊断）；Windows 大小写容忍但不依赖（delta-spec 数据约束） |
| pipeline_run 直调兼容面：sema 测试直调无编排器场景 | 低 | 低 | `if (!module)` 兜底分支保留；既有 pipeline/sema 单测零改动验收 |

---

## 7. 待解决问题

- [x] modules rbtree 现行 key 协议核对（name vs 规范路径）——**已裁决
      （T1.1，2026-12-16）**：现行 context modules rbtree key =
      `hash_sdb(name)`（模块名哈希）+ 桶内 `strcmp` 精确匹配（代码依据：
      `src/engine/context.c` `clux_context_create_module` 插入点——
      `uint32_t key = hash_sdb(name)` → `rbtree_find`/`rbtree_insert`；
      同 name 重名先注册者保留、新建返回 NULL，不产生半成品）。裁决：
      **context 层维持 name 协议不动**（engine module 基建不动结构约束）；
      **模块图层 by_key 用规范路径**（delta-spec §5.20 规则 2 锚定）——
      同 stem 文件（a/util.cx 与 b/util.cx）在图层 key 不同、不冲突；
      编排层以 stem 命名向 context 注册 module 时同 stem 撞名（两次
      `create_module` 同名 → 第二次 NULL）→ **诊断拒绝**（duplicate
      module name，英文文案），不引入路径消歧命名。
- [x] 实例化请求的收集粒度：使用方 sema 收集完全部请求一次性提交，
      还是逐请求即时路由——**已裁决（T2.1，2026-12-16）：批式（收集
      完全部请求一次性提交）**。依据（fixpoint 增量重入成本）：现行
      `pipeline_onion_run` 是一次性全跑——onion 重建 + 入口
      `sema_clear_type_results` 清类型表 + 从 parser 树全层重跑；
      genv（`ctx->fixpoint`，defs/instances/sites 三表）是 fixpoint 段
      跨轮局部状态，pipeline 退出即销毁（`pass_semantic_abort` + 正常
      路径），**段级增量重入 API 不存在**。因此「定义方 fixpoint 增量
      重跑」的真实形态是**定义方 pipeline 整跑一轮**（跨模块请求作为
      种子进 instantiate 收集段）：逐请求即时路由 = 每个使用点触发一次
      定义方全跑，成本 O(使用点数)；批式 = 使用方 sema 不打断，sema
      收尾后编排器一次转交，定义方一轮 fixpoint 段天然批量消费全部
      新请求（`inst_materialize` 遍历整张 instances 表物化），成本压到
      O(拓扑序轮数)。且 instances 以合成实例名（`Box$i32`）去重，重复
      请求零物化成本——批式收集时同名合并。图级不动点（定义方物化
      再消费第三方 → 新请求 → 再路由）与 onion fixpoint 内层循环正交：
      批式把外层保持为编排器拓扑序轮循环，协议不交织。
- [x] module_graph_build 的诊断通道形态——**已裁决（T1.1，2026-12-16）**：
      **复用 engine 托管 diag 通道，不建独立 error vec**。依据：build.c
      现行打印链路（`src/cmd/build.c` `emit_c`：`pipeline_run` 后
      `clux_context_diag_has_error` 快速失败 → 遍历
      `clux_context_get_diag` + `clux_diag_to_string` 统一打印 stderr）
      即 context diags 表唯一消费通道；engine diag 基建完备（context
      `diags` vec + `create_clux_diagv`/`has_error`/`get_diag` API +
      `diag.c` `clux_diag_to_string`）。四类 import 诊断写入同一 context
      diags 表（`module_graph_build` 的 diag 参数 = context 托管表），
      build.c 打印链路**零改动**即覆盖；独立 error vec 会形成第二打印
      通道，弃用。
- [x] reexport 传递闭包的边展开时机：图构建期边收集（deps 合并）与
      check 期 `mod::name` 经 alias 中转解析的衔接细节——**已裁决
      （T2.1，2026-12-16）：装配期导出面合并**。图构建期边收集**已实现**
      （`build.c` reexport 边提取 `module_node_add_reexport` + import/
      reexport 合并 deps 指针去重；四类诊断/路径规则/循环检测对 reexport
      边同款生效），闭包物化不在图层做。衔接协议：**编排器按拓扑序装配
      中介模块 b 时（上游 c 已就绪），把 c 的 exports 并入 b 的 exports、
      c 对应符号值借用登记进 b 的 module scope**——`b::x`（x 实为 c 导出、
      经 b reexport）在 b 的导出面自然命中，check 期
      `check_module_member_value` **零改动**。门禁语义传递成立：只并
      exports 不并 globals，c 未导出符号不进 b 面（reexport 只转口不
      破门禁）。否决方案对比：①check 期 miss 动态中转（b 面未命中时查
      b 的 reexports 目标）——check 层跨层读图层引用，且每次 miss 多跳
      查询，通道分裂；②module 对象加 reexport 中转字段——违 T1.1 裁决①
      「engine module 基建不动结构」；③传递闭包全并入 b 面（c 的全部
      globals 一并登记）——污染 b 语义面，未导出符号借 reexport 泄漏，
      诊断归属错报。装配期合并一次成型，check/run 两侧共用同一份合并后
      的 exports/globals 面，单一事实源不分裂。
- [x] cluxrt 多模块仅一份与各 .c include 路径的对齐——**已裁决
      （T3.1，2026-12-16）：多模块下 cluxrt 协议零改动**。代码依据：
      ①复制通道 `pr_copy_runtime`（`src/cbe/printer.c`）源码树
      `runtime/cluxrt.c+.h`（构建期 CLUX_RUNTIME_DIR 宏注入）逐字
      复制到**固定落点** `<out>/runtime/`；②调用点在
      `cbe_emit_program` 落盘段——每模块一次，落点固定+同源 ⇒ 多模块
      重复写为同内容幂等覆写，**终态恰一份**（多模块编排下每模块
      cbe_emit_program 重复读源+写盘 N 次，幂等无害；是否把复制
      提升到编排层一次属 T3.4 评估项，非本项门槛）；③生成代码
      `#include "runtime/cluxrt.h"` 与模块产物 include 同以
      `-I<out>` 单锚点——单锚点天然覆盖多模块，模块间 include 的
      `src/` 前缀（T3.3）与 runtime 前缀并行不悖，cc 仅凭
      `-I<out>` 完成全部查找。既有断言（cbe 批 23）：test_cbe.cpp
      复制落点 + `-I<out>` 引用形态断言续用，T3.4 cbe 多模块单测
      补「多模块 emit 后 runtime/ 下恰一份 cluxrt.c+.h」终态断言。
- [x] exec-1 隔离环境下的跨模块 CTFE 消费机制（T2.4 实现期发现，
      2026-12-16 登记）：使用方 pipeline 的 exec 求值发生在 exec-1
      独立 context（`semantic.c` `create_clux_context`，生命周期 =
      单次 run），而 modules 注册与模块 scope 导出值均在 engine
      context——comptime var 初始化器经 `A::b` 消费跨模块导出物在
      真链路上需要「exec-1 镜像 modules 注册 + 导出值跨 context
      借用」机制，当前未设计。T2.4 按验收口径（DT 单测）以同
      context 注册+消费单测收口；e2e 全链路消费待本项裁决后补
      （候选方向：编排层向 exec-1 镜像模块名表 + 值重执行注册；
      需先定 exec-1 值所有权与 allocator 生命周期边界）。
      ——**已收口（US202612170001-modules表会话级化，2026-12-17）**：
      modules 表会话级化为 engine context 唯一拥有、exec-1 经
      `clux_context_share_modules` 借用同一表（同一 `clux_module_t`
      对象），跨模块导出值经 engine 侧模块值镜像进模块 scope，exec-1
      按名短路绑定消费；e2e 真值用例
      （`comptime var x = shapes::scale(2)` 固化值 4）全链路验收，
      详见 `codespec/changes/US202612170001-modules表会话级化/`
      四文档链。

---

## 合并检查清单

- [x] 模块图构建器设计（§2.1/§2.2/§4.1）已添加到 DESIGN.md
- [x] 编排架构与 pipeline 装配协议（§2.3/§4.2）已添加
- [x] 跨模块符号解析通道（§2.4）已添加
- [x] 实例化路由设计（§2.5/§5.2）已添加
- [x] cbe 多模块输出（§2.6）已添加
- [x] mermaid 图表可正常渲染
- [x] 与 delta-spec §5.20~§5.25 规则逐条可追溯

## 约束
- 设计要与 DESIGN.md 的架构风格保持一致（洋葱模型分层、C API、
  快速失败、ASAN 门禁）
- 每个设计决策要说明理由（方案对比+理由）
- 考虑与现有系统的兼容性（单文件特例、pipeline 直调、既有 e2e）

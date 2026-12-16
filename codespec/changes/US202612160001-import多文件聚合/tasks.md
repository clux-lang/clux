# US202612160001-import多文件聚合 开发任务规划

> 依据：proposal.md（F-01~F-08 / M1-M3 里程碑）、delta-spec.md（§5.20~§5.25）、
> delta-design.md（§2 六大设计决策、§4 接口、§7 五个待解决问题）。
> 三条会话内裁决已定稿：①out/src 布局+include `src/` 前缀；②项目根逃逸禁令；
> ③项目根两级判定协议（无 clux.mod=执行目录；本 story 仅实现执行目录分支）。

---

## 0. 任务概览与验收口径

| 批次 | 覆盖功能 | 任务数 | 完成标志 |
|------|----------|--------|----------|
| M1 | F-01 模块图 / F-02 多模块编排 / F-03 跨模块符号解析 | T1.1~T1.8 | 四类 import 诊断用例全绿；拓扑序用例全绿；单文件特例等价回归零失败 |
| M2 | F-06 泛型归属路由 / F-04 reexport 闭包 / F-05 exec 通道 | T2.1~T2.4 | 跨模块泛型（shapes::Box[i32] 归属定义方）单测全绿；reexport 闭包单测全绿；exec `A::b` 消费单测全绿 |
| M3 | F-07 cbe 多模块输出 / F-08 验收门禁 | T3.1~T3.6 | cbe 多模块落盘断言单测全绿；全量回归零失败；ASAN 零泄漏；文档同步收口 |

**验收口径（2026-12-16 用户裁决）**：
- 本 story 全程以** DT 单元测试**为验收手段，逐任务同步交付单测。
- `conformance/08-modules/` 语料在 test 子命令落地前**仅作文本参考**，不进任何门禁。
- e2e emit→cc→运行断言门禁在 FFI（printf 通道）完成前**不可行**，留待 FFI/test
  子命令后续立项；本 story M3 以 cbe 落盘产物断言（路径/include 文本/naming 消歧）替代。

---

## M1 批次：模块图构建 + 多模块编排 + 跨模块符号解析

### T1.1 调研收口：modules rbtree key 协议 + 图构建诊断通道形态

**内容**：
- 核对 context modules rbtree 现行 key 协议（name vs 规范路径）——决定同 stem
  （a/util.cx 与 b/util.cx）处理：诊断拒绝 or 规范路径 key（delta-spec §5.20
  规则 2 已锚定规范路径为唯一 key）。
- 对齐 `module_graph_build` 诊断通道形态：复用 compiler diag（engine 托管 diag
  数组）还是独立 error vec——对齐 build.c 现行打印链路后定。
- 结论**回写 delta-design.md §7**（勾销对应待解决问题项）。

**验收标准**：
- [ ] rbtree key 协议结论落档（含现行代码依据：context.c rbtree 插入点）
- [ ] 诊断通道形态结论落档（含 build.c 打印链路依据）
- [ ] delta-design §7 ①③ 两项标注已裁决

**依赖**：无（M1 首项）。**追溯**：delta-design §7①③ / §3.2。

### T1.2 src/module/ 模块图数据结构 + 规范路径归一

**内容**：
- 新建 `src/module/graph.h` / `graph.c`（CMake GLOB 零构建改动，touch
  CMakeLists 触发重扫描）。
- `module_graph_t`（nodes / by_key 规范路径唯一 key / order / allocator）与
  `module_node_t`（key / display_name=文件 stem / source / ast 缓存 /
  imports+reexports 含站点 loc / deps 去重 / WHITE-GRAY-BLACK 三色）。
- 规范路径归一函数：分隔符统一正斜杠、`.`/`..` 段消解、结果同时用于项目根
  逃逸检查（越界即逃逸诊断）。
- 所有权：nodes/order 归图；AST 归节点，图销毁随节点 delete。

**验收标准**：
- [ ] 结构与所有权协议与 delta-design §3.1 一致
- [ ] 路径归一单测：`./a/../b` 段消解、Windows 反斜杠归一、`..` 消解越界检出
- [ ] delete_module_graph 零泄漏（ASAN）

**依赖**：T1.1。**追溯**：delta-design §2.1/§2.2/§3.1。

### T1.3 module_graph_build 主流程：完整 parse + AST 缓存 + 环检测 + 拓扑序

**内容**：
- `module_graph_build(allocator, diag, entry_path, out_graph)`：入口完整 parse
  → DFS import/reexport 边解析 → 全部依赖 parse 缓存（每文件只 parse 一次）。
- 三色标记环检测（GRAY 命中即快速失败）；`module_graph_topo_order` 叶子先行。
- 建边期完成缺文件诊断，保证不变式：deps 中每个依赖节点均在 nodes 内。

**验收标准**：
- [ ] 单文件特例：模块图单节点，入口 stem 命名，行为与现状等价
- [ ] 拓扑序单测：菱形依赖（main→a→c、main→b→c）叶子 c 先行
- [ ] 环检测单测：a↔b 报 circular import 非栈溢出非死循环
- [ ] AST 缓存单测：同文件不重复 parse（计数断言）

**依赖**：T1.2（+T1.1 诊断通道结论）。**追溯**：delta-design §2.2/§4.1/§5.3。

### T1.4 四类快速失败诊断 + import 站点回溯链

**内容**：
- 四类诊断（全英文文案）：import path form invalid（非 `./`/`../` 开头）/
  import path escapes project root（`..` 段消解后越出项目根——执行目录分支，
  含绝对路径）/ module not found（补 `.cx` 后不存在）/ circular import（含环
  路径 `a -> b -> a`）。
- 每类诊断含 import 站点位置 + 从入口到站点的回溯链。

**验收标准**：
- [ ] 四类诊断逐例单测（文案断言 + 站点位置断言）
- [ ] `clux build cmd/main.cx` 判定示例：`../x` 消解合法、`../../y` 逃逸拒绝
- [ ] 不静默尝试任何解析（非法形态不 fallthrough）

**依赖**：T1.3。**追溯**：delta-spec §5.20 规则 1 / delta-design §4.1/§5.3。

### T1.5 orchestrate 编排器骨架

**内容**：
- 新建 `src/module/orchestrate.h` / `orchestrate.c`。
- `module_orchestrate(allocator, entry_path, out_programs)`：建图 → 按拓扑序
  逐模块三段（预创建 engine module（stem 命名）→ pipeline_run → 模块级执行
  注册 exports/globals）→ program 产出入列表；任一阶段快速失败。
- 模块 N 完成全部三段后模块 N+1 才开始 pipeline_run（§2.4 时序裁决）。

**验收标准**：
- [ ] 单文件特例：orchestrate 单节点产出单 program，与直通链路等价
- [ ] 双模块（main+lib）：拓扑序编译顺序断言，program 列表顺序 = 拓扑序
- [ ] 任一模块失败整体快速失败，不级联二次错误

**依赖**：T1.3、T1.4。**追溯**：delta-design §2.3/§2.4/§4.1。

### T1.6 pipeline 装配协议（"main" 硬编码拆除）

**内容**：
- `src/sema/pipeline.c:430-440`：orchestrate 预创建 module（文件 stem 命名）
  挂 `sema->module` 后调 pipeline_run；pipeline 入口发现已挂则直接使用。
- `"main"` 硬编码仅存于无编排器直调兜底分支（`if (!module)` 保留——sema
  单测直调零改动）。

**验收标准**：
- [ ] 既有 pipeline/sema 单测零改动通过（直调兼容面）
- [ ] 经 orchestrate 时模块以文件 stem 命名（main.cx → "main"，行为兼容）
- [ ] pipeline 19 层洋葱零改动（层表 diff 为空）

**依赖**：T1.5。**追溯**：delta-design §2.3/§4.2。

### T1.7 sema 跨模块符号解析（context modules 单通道）

**内容**：
- sema check 期 GET_MEMBER 解析处接入 context modules rbtree 查询：依赖模块
  完成编译（exports 已是既有事实——拓扑序保证）后，使用方查询六类导出符号
  （struct/class/func/type alias/var/interface）。
- 跨模块类型引用 IMPORT→GET_MEMBER 不折叠协议复用（M5 不变式）。
- 未导出符号：`mod::name` 命中但不在 exports → `symbol not exported` 诊断。

**验收标准**：
- [ ] 六类导出符号逐一单测（含 class attributes 整体携带、interface 跨模块
      泛型约束 `T extends shapes::Shape`）
- [ ] 未导出符号经 `mod::` 访问报不可见诊断
- [ ] class 属性/方法随类型对象整体导出，方法渲染归属定义方（cbe 断言留 M3）

**依赖**：T1.5、T1.1（rbtree key 结论）。**追溯**：delta-spec §5.21/§5.22 /
delta-design §2.4。

### T1.8 flowcheck 裸名兜底收紧

**内容**：
- `src/sema/flowcheck_walk.c:1406-1436`：import alias 仅作 `mod::name` 链的
  模块名绑定；裸名兜底登记对外部符号不再放行，裸名消费未导出符号 →
  `undefined symbol`。

**验收标准**：
- [x] 裸名消费导出符号报 undefined symbol 单测
- [x] `mod::name` 链消费不受影响回归
- [x] 既有 flowcheck 单测归因通过（预期断言更新或确认为真 bug 修复）

**依赖**：T1.7。**追溯**：delta-spec §5.21 规则 / delta-design §4.2。

---

## M2 批次：泛型归属路由 + reexport 闭包 + exec 通道

### T2.1 调研收口：实例化收集粒度 + reexport 衔接时机

**内容**：
- 实例化请求收集粒度：使用方 sema 收集完全部请求一次性提交 vs 逐请求即时
  路由——按 fixpoint 重入成本定夺。
- reexport 传递闭包的边展开时机：图构建期边收集（deps 合并）与 check 期
  `mod::name` 经 alias 中转解析的衔接细节。
- 结论**回写 delta-design.md §7** ②④。

**验收标准**：
- [x] 两项结论落档（含 fixpoint 增量重入成本依据）
- [x] delta-design §7 ②④ 标注已裁决

**依赖**：M1 收口。**追溯**：delta-design §7②④/§2.5。

### T2.2 跨模块泛型实例化路由（F-06，单任务全链路）

**内容**：
- 使用方 sema 收集跨模块实例化请求（模板名+实参+来源定位，按 T2.1 裁决的
  粒度）→ 编排器转交定义方 pipeline fixpoint 增量重跑 → 物化体归属定义方
  模块 → 实例引用回填使用方。
- 拆除单文件落点 `node_add_child(tree_in, body)`（`semantic.c:1687`）在跨模块
  场景的失效路径；exec CTFE 通道实例请求同路由（`exec/generic.c`），禁止实例
  进使用方 context。

**验收标准**：
- [x] `shapes::Box[i32]` 全链路单测：物化实例在 shapes 模块符号命名空间
- [x] 定义方导出面扩充后可被后续使用方消费（拓扑序多级链用例）
- [x] fixpoint 重入收敛：定义方增量重跑再产生第三方请求时按拓扑序+不动点收敛
- [x] 物化体归属断言：使用方 program 不持有物化体

**依赖**：T2.1。**追溯**：delta-spec §5.23/§5.4 MODIFIED / delta-design §2.5/§5.2。

### T2.3 reexport 传递闭包（F-04）

**内容**：
- `export * from "..."` 传递导入：图构建期 reexport 边并入 deps（与 import 同款
  路径规则、四类诊断、循环检测）；check 期 `mod::name` 经 alias 中转解析上游
  导出（按 T2.1 裁决的衔接协议）。
- main 可经中介模块访问上游导出。

**验收标准**：
- [x] a→b→c 链（b reexport c）单测：main 经 `b::x` 消费 c 的导出 x
- [x] reexport 路径形态/逃逸/缺失/循环四类诊断与 import 同款生效
- [x] 边去重（import+reexport 合并 deps，无重复节点）

**依赖**：T2.1、T1.4。**追溯**：delta-spec §5.20 规则（reexport）/ delta-design §7④。

### T2.4 exec 跨模块导出物消费（F-05）

**内容**：
- 编排层把被导入模块导出物注册进 context modules 表；exec 经 `A::b` 路径
  消费已注册导出物（跨模块函数调用/变量读取/类型构造）。
- 调用帧 current_module 切换基建复用（`exec/call.c:80-124`）。
- **不做** STMT_IMPORT/STMT_REEXPORT 的 exec 分派（exec 是 CTFE 函数级工具，
  模块级语句进入 exec 前已被编排层消解——维持设计决定）。

**验收标准**：
- [x] exec `A::b` 跨模块函数调用/变量读取单测
- [x] 未注册符号经 exec 访问快速失败（英文诊断）
- [x] exec 分派表模块级语句槽位保持 NULL 断言

**依赖**：T2.2。**追溯**：delta-spec §5.22/§5.23 / delta-design §2.4/§2.5。

---

## M3 批次：cbe 多模块输出 + 验收门禁

### T3.1 调研收口：cluxrt 单份与多模块 include 对齐

**内容**：
- cluxrt 多模块仅一份与各 .c include 路径的对齐（cbe 批 23 先例复核）：
  runtime/cluxrt.c+.h 复制保持输出目录根部一份，`#include "runtime/cluxrt.h"`
  与模块 include 同 `-Iout` 锚点。
- 结论**回写 delta-design.md §7** ⑤。

**验收标准**：
- [x] cluxrt include 路径与模块 include 协议一致的结论落档
- [x] delta-design §7 ⑤ 标注已裁决（§7 全部清零）

**依赖**：M2 收口。**追溯**：delta-design §7⑤/§2.6。

### T3.2 cbe 落盘路径参数化（out/src 目录同构）

**内容**：
- `cbe_emit_program` 签名不变，增加按模块相对路径落盘的入口（或输出目录参数
  语义扩展）：模块相对源码树路径落盘（`lib/shapes.cx` → `out/src/lib/shapes.c+`
  `.h`，按需创建子目录），统一位于 `out/src/` 下，与 runtime/deps 隔离。
- 单文件特例：模块图单节点输出形态与现状完全等价（out/src/main.c）。

**验收标准**：
- [x] 嵌套目录模块落盘单测（子目录按需创建、路径断言）
- [x] 既有 e2e 单文件产物路径零回归
- [x] ASAN 零泄漏（目录/文件句柄无泄漏）

**依赖**：T3.1。**追溯**：delta-spec §5.25 / delta-design §2.6。

### T3.3 include `src/` 前缀镜像翻译

**内容**：
- 模块间 include 从 import 语句镜像翻译，统一 `src/` 前缀：使用方 a
  `import b from "./lib/b"` → a 产物 `#include "src/lib/b.h"`。
- 全部 include 相对 `-Iout` 锚点（无 `../` 相对攀爬）；printer include 生成按
  此协议；cluxrt 同锚点（`runtime/cluxrt.h`）。

**验收标准**：
- [x] include 文本断言单测：多级嵌套（`src/lib/b.h`）、cluxrt（`runtime/cluxrt.h`）
      —— `CbeEmitTest.ImportMirrorIncludeGolden`（.c/.h 双侧断言
      `#include "src/lib/b.h"`、`#include "src/a/b/c.h"` 与
      `#include "runtime/cluxrt.h"`），另含
      `ImportMirrorParentDirResolves`（`../util` → `source/util.h` 词法消解）与
      `ImportMirrorEscapeRejected`（越根拒绝）（caf7f5a）
- [x] naming 模块前缀消歧（`cbe_naming_module_symbol`/module_hash）：双模块
      同名符号零冲突单测 —— 基建与白盒覆盖归因 M1-5 既有用例
      （`cbe_naming_module_symbol` 前缀消歧 + `module_hash` 消费链）；
      双模块同名符号端到端消歧断言在 T3.4 双模块 emit 落盘用例中收口
- [x] 单文件特例 include 形态与现状等价 —— includes 空串零拼接
      （`string_get_size==0` 条件守卫），既有单文件 golden 全量绿实证
      （3469/3469）

**依赖**：T3.2。**追溯**：delta-spec §5.25 / delta-design §2.6。

### T3.4 cbe 多模块输出单测（DT 验收替代 e2e）

**内容**：
- **DT 单测覆盖**（替代 e2e emit→cc→运行门禁——FFI/test 子命令落地前的
  2026-12-16 裁决）：多模块 emit 落盘断言（路径/include 文本/naming 消歧/
  物化体渲染归属定义方）。
- `conformance/08-modules/` 语料仅作断言设计文本参考，**不进门禁**。
- e2e 多文件 emit→cc→运行断言门禁留待 FFI 立项：在任务列表登记后续项。

**验收标准**：
- [x] 双模块（main+lib/shapes）emit：落盘路径+include 文本+符号消歧断言全绿
      —— `CbeEmitTest.MultiModuleEmitLaysOutAndIncludes`：`<out>/src/lib/shapes.c`
      与 `<out>/src/main.c` 落盘路径、`#include "src/lib/shapes.h"` 镜像（.c/.h
      双侧）、cluxrt 单份同锚点、同名导出 `value` 经 module_hash 前缀消歧
      （各 .c 只含本模块前缀定义，零冲突）；orchestrate 阶段3 module_name
      覆写为图节点 key + `sema_anchor_module_hash` 同步重锚（升格公开），
      name/hash 同源；全量 ctest 3471 零回归（371348f）
- [x] 跨模块泛型物化体渲染在定义方 .c 断言（使用方仅引用）——
      `CbeEmitTest.MultiModuleInstantiationOwnedByDefiner`：`Box$i32`
      物化体定义（`a1b2c3d4_Box_i32`，$→_ 消解 + hash 前缀）只在定义方
      lib/shapes .c 渲染，使用方 main .c 仅含调用点引用 + include，零定义体
- [x] 后续 e2e 立项任务已登记（含 FFI printf 依赖注记）—— 任务列表 #598
      「cbe 后续立项：多模块 e2e emit→cc→运行门禁（FFI printf 依赖）」：
      运行期输出断言依赖 FFI printf（extern C 通道）落地；落地前先做
      多模块产物可编译（cc -c 全体 .c 零错误）的编译型门禁

**依赖**：T3.3、T2.2。**追溯**：proposal F-07/F-08 裁决口径 / delta-design §2.6。

### T3.5 全量回归 + ASAN 零泄漏收口

**内容**：
- 全量测试回归零失败；WSL 下 ASAN 扫描零泄漏（addr2line 符号化）。
- 多模块 sema 用完即销毁（M5 决策延续）；单文件 e2e 既有用例零回归。

**验收标准**：
- [x] ctest 全绿（含 M1/M2/M3 新增单测）—— Windows build 全量 3471/3471
      passed（US202612160001 新增单测全数在内：module_graph 15 + orchestrate
      21 + cbe 多模块 2）
- [x] ASAN 扫描 PASSED（零泄漏、无 UAF）—— WSL build-asan 全量 ctest
      3471/3471 passed（EntryModulesLinkAndRun 1 例因 clang 缺失 Skipped，
      属既有协议；addr2line 符号化，detect_leaks=1）
- [x] 既有 01-entry~04-magic 单文件 e2e 零回归 —— WSL 下
      `scripts/cbe_e2e.sh` 4 cases checked, 0 failed（黑盒 golden 逐字节
      diff + 严格 C11 编译全过）

**依赖**：T3.4。**追溯**：proposal §4.2 / delta-design §1.2 约束 8。

### T3.6 文档同步（M3 末尾单列）

**内容**：
- 白皮书 §8（docs/whitepaper/08-modules.md）：与实现面收敛——路径规则（仅
  显式相对）、循环报错、reexport 闭包、泛型归属；`clux.mod` 表述标注「规划中，
  未实现」。
- 确认 delta-design §7 全部勾销、合并检查清单逐项勾稽；delta-spec §5.20~§5.25
  规则与实现逐条可追溯复核。

**验收标准**：
- [ ] 白皮书 §8 更新且 clux.mod 预留表述准确（两级判定协议）
- [ ] 三文档（spec/design/proposal）与实现态一致，合并检查清单全勾
- [ ] 与 delta-spec §5.20~§5.25 规则逐条可追溯

**依赖**：T3.5。**追溯**：proposal §3.1 / delta-design 合并检查清单。

---

## 1. 任务依赖关系

```mermaid
flowchart TD
    T11[T1.1 rbtree key+诊断通道调研] --> T12[T1.2 图结构+路径归一]
    T12 --> T13[T1.3 graph_build 主流程]
    T13 --> T14[T1.4 四类诊断+回溯链]
    T13 --> T15[T1.5 orchestrate 骨架]
    T14 --> T15
    T15 --> T16[T1.6 pipeline 装配协议]
    T11 --> T17[T1.7 跨模块符号解析]
    T15 --> T17
    T17 --> T18[T1.8 flowcheck 收紧]

    T18 --> T21[T2.1 粒度+衔接调研]
    T21 --> T22[T2.2 泛型路由全链路]
    T21 --> T23[T2.3 reexport 闭包]
    T22 --> T24[T2.4 exec 导出物消费]

    T24 --> T31[T3.1 cluxrt 对齐调研]
    T31 --> T32[T3.2 cbe 落盘参数化]
    T32 --> T33[T3.3 include src 前缀]
    T33 --> T34[T3.4 cbe 多模块单测]
    T22 --> T34
    T34 --> T35[T3.5 全量回归+ASAN]
    T35 --> T36[T3.6 文档同步]
```

- 批次内串行推进；每任务对应一次代码提交（含单测）。
- M1/M2/M3 批次间按里程碑完成标志收口后推进。

## 2. 回滚方案

- 各任务独立提交，任一批次失败回滚至上一任务提交点。
- 模块图单节点 = 现状：单文件特例回归保障任意批次回滚后单文件链路完好。
- 整体回滚：摘除 `src/module/` 编排接入点，恢复 build.c 单文件直通
  （pipeline `if (!module)` 兜底分支永续保留，直调面不受影响）。
- 诊断/编排均为新增链路，回滚不触碰既有 19 层洋葱与 engine 基建。

## 3. 验证方法

1. **逐任务**：单测同步交付（本任务验收标准所列用例），随提交运行。
2. **每批收口**：单文件特例等价回归（orchestrate 单节点 = 直通链路）必跑。
3. **M3 收口**：ctest 全量回归 + WSL ASAN 零泄漏扫描（addr2line 符号化，
   PASSED 为最后一行即零泄漏）。
4. **口径声明**：conformance/08-modules 语料仅文本参考；e2e emit→cc→运行
   门禁留待 FFI/test 子命令立项（T3.4 登记后续项）。

## 4. AI Agent 执行指引

- 每个任务开工前先读 delta-design 对应章节与涉及源文件现有实现。
- 新增源文件后 touch CMakeLists.txt + `cmake -B build` 重扫 GLOB
  （**禁止根目录 `cmake .`**）。
- 诊断文案一律**英文**（新代码禁止中文报错文案）；每个编译阶段边界快速失败。
- 测试临时文件统一用 CMake 注入的 CLUX_TEST_TMP_DIR（build/tmp），禁止系统
  临时目录。
- 修复失败先读错误输出归因，不重复同一失败动作；预期断言更新与真 bug 修复
  逐例区分（开发后分析失败用例纪律）。
- 调研类任务（T1.1/T2.1/T3.1）结论必须回写 delta-design §7 后再进后续任务。

## 5. 约束

- 任务粒度 0.5-2 天；每任务对应一次提交；不跨任务混合改动面。
- pipeline 19 层洋葱不变；多模块逻辑不进层表；engine module 基建不动结构。
- 每文件只 parse 一次（图构建期缓存 AST，拓扑序编译直接复用）。
- exec 分派表模块级语句槽位维持 NULL；`clux.mod` 分支仅协议预留不实现。
- ASAN 零泄漏为收口门禁；多模块 sema 用完即销毁。
- 语言语法零变更（import/export 语法已存在不动）；单文件行为由既有测试回归保障。

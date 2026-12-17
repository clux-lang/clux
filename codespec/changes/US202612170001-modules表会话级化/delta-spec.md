# US202612170001 Spec 增量设计

> 本文档描述对 SPEC.md 的增量变更，使用 ADDED/MODIFIED/REMOVED 标记。
> 完成后需合并到全量 SPEC.md 中。

---

## ADDED Requirements

### 5.26 modules 表会话级共享（US202612170001）

#### 5.26.1 业务规则

1. **会话唯一拥有者**：modules 注册表所有权归**编译会话**——由 engine
   context（会话拥有者）创建并唯一持有；同一会话内任意数量求值 context
   （exec-1 等）经共享接口引用**同一张表**，不复制、不逐条镜像。
   - **验收条件**：engine context 与 exec-1 各自调用
     `clux_context_get_module(ctx, "shapes")` → 返回**同一个**
     `clux_module_t*`（指针相等）
   - **验收条件**：exec-1 中 `A::b` 消费链
     （`expr.c` → `clux_context_get_module` → `exec_module_member`）
     → 命中 engine context 注册的模块，经 exports 门禁取得借用值，零改动

2. **早期全量注册——注册与填充两阶段**：模块**注册**（向 modules 表
   create_module 建立名字→模块映射）必须发生在编排层**图构建完成后、
   任何模块 pipeline 启动前**，按模块图全量一次性完成；模块**内容填充**
   （exports/scope/符号登记）仍按拓扑序在使用方 sema 之前完成（§5.24
   规则 2 时序约束不变）。
   - **验收条件**：图构建后任意时刻（含任一模块 sema/exec 中）经
     `A::b` 解析任意已入图模块名 → 名字可解析（值未填充时按既有
     未定义符号路径诊断，不因缺注册而 miss）
   - **验收条件**：同 stem 撞名（a/util.cx 与 b/util.cx）→ 仍报
     duplicate module name 诊断拒绝，报出时机不晚于现状

3. **释放恰一次——dispose 分叉**：会话销毁时模块对象与 modules 表
   由**拥有者（engine context）恰好释放一次**；共享者（exec-1）销毁时
   只解绑自身对表的引用，**不触碰** modules 表内容与 module 对象。
   - **验收条件**：exec-1 销毁（含 `pass_semantic_abort` 与正常退出
     两路径）后 engine context 继续消费模块导出物 → 无 UAF
   - **验收条件**：engine context 销毁后无模块对象泄漏 → ASAN 零泄漏

4. **exec-1 只读防护**：exec-1（非拥有者 context）上调用
   `clux_context_create_module` 必须立即 panic（fail-fast，不静默、
   不降级、不返回 NULL）。
   - **验收条件**：exec-1 上 create_module → panic，消息为英文且语义
     化（指明只读共享 context 禁止注册模块）
   - **验收条件**：engine context 上 create_module → 行为不变

5. **禁止项——exec-1 写模块面**：显式不变式——exec-1 **永不写**
   modules 表（无插入/删除/替换）且**永不写** module 对象的 exports /
   scope（无导出登记、无符号写入）。
   - **验收条件**：exec-1 全生命周期内 modules 表条目集合与各 module
     对象 exports/scope 的写操作数 = 0（断言固化）
   - **验收条件**：跨模块泛型实例化登记仍走 genv/编排层
     `clux_module_declare` 通道 → 本 story 不改该通道，exec-1 无直写

#### 5.26.2 交互流程

```mermaid
sequenceDiagram
    participant OC as orchestrate 编排层
    participant EC as engine context(拥有者)
    participant E1 as exec-1(共享者)
    participant PL as 各模块 pipeline

    OC->>OC: module_graph_build(图构建)
    OC->>EC: 图构建后早期全量 create_module(注册)
    loop 拓扑序逐模块
        OC->>PL: pipeline_run(内容填充: exports/scope)
    end
    PL->>E1: exec-1 创建(semantic.c)
    E1->>EC: share_modules(接共享表, owns_modules=false)
    E1->>E1: comptime var = A::b(查 ctx->modules 命中)
    E1-->>E1: 销毁: 只解绑, 不释放模块
    EC-->>EC: 会话销毁: dispose 恰一次
```

#### 5.26.3 异常场景

1. **场景：exec-1 上注册模块（编程错误）**
   - **触发条件**：exec-1 环境调用 create_module
   - **系统行为**：立即 panic（fail-fast）
   - **用户感知**：英文 panic 消息（read-only shared context cannot
     register modules 类语义）

2. **场景：注册撞名**
   - **触发条件**：早期全量注册时同 stem 模块名二次注册
     （a/util.cx 与 b/util.cx）
   - **系统行为**：报 duplicate module name 诊断拒绝编译
   - **用户感知**：duplicate module name 诊断（维持 §5.20 既有口径）

3. **场景：共享表悬空（防御性，协议禁止）**
   - **触发条件**：engine context 先于 exec-1 销毁
   - **系统行为**：协议禁止（生命周期包含关系由 semantic.c 创建/
     销毁序保证：exec-1 在 engine context 存活期内创建并先销毁）
   - **用户感知**：不适用（不允许出现）

## MODIFIED Requirements

### 5.24 exec 跨模块导出物消费（US202612160001）

#### 5.24.1 业务规则

2. **导出物注册先行 + 表会话级共享**：模块编排层把被导入模块的导出物
   注册进 context modules 表**先于**使用方 exec 求值；exec（含 exec-1
   求值环境）经 `A::b` 路径消费已注册导出物——modules 表为编译会话级
   共享表（§5.26），exec-1 与 engine context 查询**同一张表**，消费
   通道零改动。  ← (原为: 模块编排层把被导入模块的导出物注册进 context
   modules 表先于使用方 exec 求值；exec 经 `A::b` 路径消费已注册导出物
   ——未覆盖 exec-1 独立求值环境的表可见性)
   - **验收条件**：main exec 期调用 `shapes::scale(...)` → 从 shapes
     模块注册表取得函数值并调用（保持）
   - **验收条件**：exec-1 求值 `comptime var x = shapes::scale(2);`
     → 从共享表命中 shapes 模块，经 exports 门禁取得 scale 函数值，
     编译期完成计算（e2e 真值断言）

### 5.20 模块图与 import 路径规则（US202612160001）

#### 5.20.1 业务规则

2. **模块图构建**：编译以入口 .cx 为根，沿 import 语句 DFS 解析并加载
   依赖文件，构建模块有向图；模块以**规范路径**为唯一 key，文件 stem 为
   展示名；编译顺序为拓扑序（叶子模块先于使用方编译）；**模块注册在图
   构建后早期全量完成（§5.26 规则 2），内容填充随拓扑序 pipeline 进行**。
   ← (原为: …编译顺序为拓扑序（叶子模块先于使用方编译）——注册隐含在
   拓扑序处理中按需进行)
   - **验收条件**：入口 main.cx import "./lib/shapes" → 模块图含两个
     节点，shapes 先于 main 编译（保持）
   - **验收条件**：图构建完成后、任一模块 pipeline 前全部模块名已注册
     进共享表（新增）

### 5.6 模块系统（M5，US202612160001 扩写）

- **既有基建不变式保留**：modules rbtree（**归属升级为会话级共享，
   engine context 唯一拥有 + exec-1 只读共享，§5.26**）；作用域链
   global→module→closure→argument→body；跨模块类型引用
   IMPORT→GET_MEMBER（不折叠）；方法存 attributes（不拼符号名）。
   ← (原为: modules rbtree——挂 clux_context_t 私有，未区分拥有者/共享者)

## REMOVED Requirements

无删除项。

---

## 数据约束变更

无新增领域对象；`clux_context_t` 新增 `owns_modules` 布尔标志与共享
表指针复用现有 `modules` 字段（引擎内部结构，非规格层领域对象）。

---

## 术语变更

### ADDED

**会话级 modules 注册表（session-scoped modules registry）**
: 所有权归编译会话（engine context 会话拥有者）的模块注册表；同一
会话内多个求值 context 共享同一张表；注册（建表项）与填充（内容写入）
两阶段分离；消费者只读。

---

## 合并检查清单

- [x] ADDED §5.26 已添加到 SPEC.md
- [x] MODIFIED §5.24.1 规则 2 已替换原有内容
- [x] MODIFIED §5.20.1 规则 2 已替换原有内容
- [x] MODIFIED §5.6 不变式条目已替换
- [x] 术语「会话级 modules 注册表」已入术语表
- [x] 章节编号无冲突（§5.26 为续位）
- [x] mermaid 图表可正常渲染

## 约束

- 规格可验证：每条规则附验收条件；T3 验收批以 e2e 真值用例 +
  全量 + ASAN 兑现。
- T1.1 裁决①（US202612160001）「engine module 基建不动」由本 story
  显式修订——修订声明落在 delta-design，spec 层仅呈现终态规则。

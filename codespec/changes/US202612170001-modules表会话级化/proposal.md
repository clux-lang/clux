# US202612170001-modules表会话级化 需求澄清

## 1. 背景与动机

### 1.1 现状痛点

US202612160001-import多文件聚合 收口后，delta-design §7 唯一保留开放项：

**exec-1 隔离环境下的跨模块 CTFE 消费机制未设计**。使用方 pipeline 的
exec 求值发生在 exec-1 独立 context（`src/sema/semantic.c` `create_clux_context(channel)`
创建，生命周期 = 单次 run），而 modules 注册与模块 scope 导出值均在
engine context。comptime var 初始化器经 `A::b` 消费跨模块导出物时，
消费链路（`src/exec/expr.c` `A::b` → `clux_context_get_module(ctx, mname)`
→ `exec_module_member`）查的是 **ctx 自己的 modules 表**——exec-1 的
modules 表为空，链路在此断裂。T2.4 当时按 DT 单测口径以「同 context
注册+消费」单测收口，真链路（exec-1 环境）消费未打通。

根因是**所有权层级倒挂**：modules 注册表挂在 `clux_context_t` 私有
（`context->modules` rbtree），这是 M5 单文件时代的遗产——当时一个
context 就是一次完整求值，「会话级注册表挂单次求值环境」成立。多模块
编译引入编排层后，engine context 的生命周期才是编译会话，exec-1 只是
会话内的求值工作台；注册表的会话级语义没有跟着上移。

### 1.2 业务驱动

- **补全跨模块 CTFE 真链路**：comptime var 初始化器消费 `A::b` 导出物
  在 e2e 真链路上可用，兑现 import 多文件聚合的核心价值（编译期跨模块
  计算可见）。
- **修正架构层级**：modules 表所有权与编译会话对齐，消除「每 context
  一张模块表」的冗余与漂移风险；不同 context 天然共享同一 modules
  映射。
- **注册时机前移的附带收益**：编排层图构建后早期全量注册模块名——
  任何时刻全模块名可解析、duplicate module name 诊断前移到图构建后
  立即报出、心智模型与「modules 表 = 会话级注册表」对齐。

## 2. 变更内容

### 2.1 功能清单

| 功能ID | 功能名称 | 优先级 | 说明 |
|--------|----------|--------|------|
| F-01 | owns_modules + share_modules API | P0 | context 增加 owns_modules 标志与 share_modules 接口，dispose 按归属分叉：拥有者销毁模块对象，共享者只解绑不释放 |
| F-02 | orchestrate 注册前移 | P0 | 模块注册从拓扑序惰性创建（处理到模块才 create_module）改为图构建后早期全量注册；后续 sema 流程只做模块内容填充；同 stem 撞名维持诊断拒绝 |
| F-03 | exec-1 接线共享表 | P0 | semantic.c exec-1 创建点调用 share_modules 接 engine context 表；消费通道零改动（expr.c `A::b` 查 ctx->modules 天然命中） |
| F-04 | exec-1 只读防护 | P0 | create_module 在 exec-1（非拥有者）上调用即 panic（NULL 回调语义为不支持时 panic 纪律）；显式不变式「exec-1 永不写 modules 表与 module 对象的 exports/scope」配断言 |
| F-05 | e2e 真值验收 | P0 | e2e 用例 `comptime var x = shapes::scale(2)` 断言真实计算结果（替换 T2.4 同 context 口径单测为真链路口径）+ 全量回归 + WSL ASAN 零泄漏 |
| F-06 | 文档链同步 | P0 | US202612160001 delta-design §7 开放项勾销；全量 spec §5.24/§4.4/§4.9 修订；T1.1 裁决①修订声明；白皮书 §8 同步 |

> **优先级定义**
> - P0：MVP必须，没有此功能产品无法上线
> - P1：重要增强，显著提升核心体验
> - P2：未来优化，锦上添花

### 2.2 用户故事

**US-01**：作为 clux 语言使用者，我希望在多模块工程中用
`comptime var x = shapes::scale(2);` 消费其他模块的导出物并在编译期
完成计算，以便把跨模块常量折叠进生成代码而无需运行期开销。

**验收标准**：
- [ ] e2e 真链路：main 模块 `import shapes;` + `comptime var` 初始化器
      引用 `shapes::scale(2)`，断言最终消费到真实计算结果（非零值占位、
      非 TDZ 错误、非 unresolved 错误）
- [ ] 全模块名在编排层图构建后任意时刻可经 `A::b` 解析
- [ ] 同 stem 撞名（a/util.cx 与 b/util.cx）仍诊断拒绝，时机不晚于现状
- [ ] exec-1 上调用 create_module 即 panic，panic 消息英文且语义化
- [ ] 全量测试绿 + WSL ASAN 零泄漏

**US-02**：作为 clux 编译器维护者，我希望 modules 注册表的生命周期
与编译会话对齐（engine context 会话拥有者唯一持有），以便多个求值
context（engine、exec-1、后续可能的 check-1 等）共享同一份模块映射
而不引入跨 context 拷贝或条目级借用簿记。

**验收标准**：
- [ ] engine context 销毁时模块对象恰好释放一次；exec-1 销毁不触碰
      模块对象与 modules 表内容（只解绑指针）
- [ ] 「exec-1 永不写 modules 表与 module 对象的 exports/scope」不变式
      有断言固化的测试
- [ ] current_module 等 context 私有执行态不受扰动

### 2.3 不在范围内

- **泛型物化路径改造**：实例登记走 genv/编排层 `clux_module_declare`，
  物化值在 exec-1 自己 scope 栈，非 exec-1 直写 modules 表——本 story
  不动该通道。
- **跨 context 值所有权/allocator 生命周期边界的一般化设计**：exec-1
  与 engine context 共享同一 allocator channel（semantic.c:4467 现状），
  本 story 沿用，不引入新的所有权协议。
- **clux.mod 第二分支 / cc 编译链接门禁（#598）**：口径缺口维持独立立项。
- **module 对象结构改造**：clux_module_t 字段不动；只动归属标志与
  dispose 协议。

## 3. 影响分析

### 3.1 受影响的规格

| 规格章节 | 变更类型 | 说明 |
|----------|----------|------|
| 5.24 跨模块导出物消费 | 修改 | exec-1 环境消费链路补全：modules 表会话级共享，`A::b` 在 exec-1 天然命中 |
| 5.20 图层规则 2（by_key 规范路径） | 修改 | 注册时机前移：图层 key 协议不变，注册动作从拓扑序惰性改为图构建后全量 |
| 4.4 编排装配（design） | 修改 | 编排器阶段 2 前插入「早期全量注册」步骤 |
| 4.9 import 多文件聚合（design） | 修改 | modules 表所有权模型更新为会话级 |

### 3.2 受影响的设计

| 设计章节 | 变更类型 | 说明 |
|----------|----------|------|
| context 生命周期（design） | 新增 | owns_modules/share_modules 协议 + dispose 分叉 |
| orchestrate 主流程（design） | 修改 | 图构建 → 早期全量注册 → 拓扑序装配 |

### 3.3 破坏性变更

- **是否有破坏性变更**：是（架构修订，经用户裁决）
- **影响范围**：推翻 US202612160001 T1.1 裁决①「engine module 基建
  不动（结构约束）」的最小扰动约束——context 结构新增 owns_modules
  标志，delete_clux_context 的 modules 销毁段按归属分叉。推翻属本
  story 正当范围，SDD 文档链需显式声明为架构修订（delta-spec/design
  中以修订注记呈现，非静默变更）。
- **迁移方案**：context modules rbtree key 协议（hash(name)+strcmp）与
  clux_module_t 结构均不动；create_module/clux_context_get_module 签名
  不变；消费端（expr.c/check 通道）零改动。破坏面收敛在 context.c
  内部字段与 dispose 路径。

### 3.4 依赖关系

- US202612160001-import多文件聚合 已收口（提交 a6cb779）——本 story
  消费其编排层/orchestrate/共享 allocator channel 基建。
- 遵循既定纪律：NULL 回调语义为不支持时 panic（只读防护形态依据）；
  engine 托管 diag 通道续用（撞名诊断走 context diags 表）。

## 4. DFX约束（本次新增）

### 4.1 性能

| 约束项 | 指标 | 优先级 |
|--------|------|--------|
| 早期全量注册 | 编排层一次性 O(模块数) 建表，后续零建表开销 | P1 |

### 4.2 可靠性

| 约束项 | 要求 | 优先级 |
|--------|------|--------|
| 模块对象释放 | 会话内恰好释放一次（拥有者销毁），共享者 dispose 零触碰 | P0 |
| 只读防护 | exec-1 误写 modules 表即 panic（fail-fast，不静默） | P0 |
| 内存安全 | WSL ASAN 零泄漏零越界 | P0 |

## 5. 里程碑

| 里程碑 | 交付内容 | 完成标志 |
|--------|----------|----------|
| M1（T1 架构批） | owns_modules 字段 + share_modules API + delete_clux_context dispose 分叉 + orchestrate 注册前移 | 单测覆盖 dispose 分叉与早期注册；全量绿 |
| M2（T2 接线批） | semantic.c exec-1 创建点接共享表 + create_module 只读防护 panic + 不变式断言 | exec-1 内 `A::b` 可解析；误写 panic 用例固化 |
| M3（T3 验收批） | e2e 真值用例（comptime var = shapes::scale(2)）+ 全量回归 + WSL ASAN | e2e 断言真实计算结果；3471+ 全绿；ASAN 零泄漏 |
| M4（T4 文档批） | US202612160001 delta-design §7 勾销 + spec §5.24/§4.4/§4.9 修订 + T1.1 裁决①修订声明 + 白皮书 §8 | 文档链勾稽一致 |

## 约束

- 本 story 为架构修订：推翻 US202612160001 T1.1 裁决① 最小扰动约束
  的范围与理由须在 delta-design 显式声明。
- 新代码报错/打印一律英文（含 panic 消息）。
- 测试落盘用 CLUX_TEST_TMP_DIR；重型验证（全量/ASAN）串行执行。

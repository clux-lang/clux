# US202612170001 Design 增量设计

> 本文档描述对 DESIGN.md 的增量变更。
> 完成后需合并到全量 DESIGN.md 中。

---

## 0. 架构修订声明（前置）

本 story **显式推翻 US202612160001 T1.1 裁决①**「context 层维持 name
协议不动（engine module 基建不动结构约束）」的最小扰动约束：为落实
modules 表会话级共享，`clux_context_t` 新增 `owns_modules` 布尔字段，
`delete_clux_context` 的 modules 销毁段按归属分叉。推翻范围收敛于
context.c 内部字段与 dispose 路径——modules rbtree key 协议
（`hash_sdb(name)` + 桶内 strcmp，context.c:2557-2584 现状）、
`clux_module_t` 结构、`create_module`/`get_module` 签名均不动。
该修订经用户裁决（2026-12-17），属本 story 正当范围。

所有权层级修正的根因：modules 表挂 `clux_context_t` 私有是 M5 单文件
时代遗产——当时一个 context 就是一次完整求值，「会话级注册表挂单次
求值环境」成立；多模块编译引入编排层后，engine context 生命周期才是
编译会话，exec-1 只是会话内求值工作台，注册表的会话级语义必须上移。

## 1. 设计背景

### 1.1 设计目标

打通 exec-1 隔离环境下的跨模块 CTFE 消费真链路：`comptime var x =
shapes::scale(2)` 在 e2e 真链路上取得真实计算结果（US202612160001
delta-design §7 唯一保留开放项收口）。

### 1.2 设计约束

1. exec-1 隔离语义保持（写副作用隔离/失败兜底整环境一把 free/
   重入幂等）——共享 modules 表不等于共享 scope 栈/exec 状态。
2. 消费端零改动：expr.c `A::b` 链（`clux_scope_get` miss →
   `clux_context_get_module(ctx, mname)` → `exec_module_member`）签名
   与逻辑不动。
3. 泛型物化通道不动：实例登记走 genv/编排层 `clux_module_declare`，
   物化值在 exec-1 自己 scope 栈。
4. 新代码报错/打印一律英文；NULL 回调语义为不支持时 panic；
   全部堆内存经 allocator_t 通道。
5. 生命周期包含关系：exec-1 在 engine context 存活期内创建并先销毁
   （semantic.c 创建/销毁序既有事实）。

### 1.3 非目标

- 不引入跨 context 值所有权/allocator 生命周期边界的一般化协议
  （exec-1 与 engine context 共享 allocator channel 的现状沿用）。
- 不做 clux.mod 第二分支 / cc 编译链接门禁（#598 独立立项）。
- 不改 module 对象结构与 reexport 装配协议。

---

## 2. 设计决策

### 2.1 modules 表所有权：表级共享（owns_modules 标志 + share API + dispose 分叉）

**决策**：`clux_context_t` 新增 `bool owns_modules`（创建时 true）；
新增 API `clux_context_share_modules(dst, src)`——`dst->modules =
src->modules; dst->owns_modules = false;`；`delete_clux_context`
销毁段分叉：`owns_modules` 为 true 走现行 `module_bucket_dispose` +
`delete_rbtree`（context.c:360-361），false 只置 NULL 不触碰表内容。

**方案对比**：

| 方案 | 优点 | 缺点 |
|------|------|------|
| 表级共享（采纳） | dispose 分叉表粒度一次成型；所有权模型「会话唯一拥有者+消费者」清晰；exec-1 获得完整映射零簿记 | context 结构加字段（推翻 T1.1 裁决①） |
| 条目级镜像借用（exec-1 逐条插借用+每条打标志） | 不改 context 结构 | 每条目借阅簿记 + 条目粒度 dispose 分叉 + 新模块需同步镜像（漂移风险） |
| exec-1 直接复用 engine context | 零结构改动 | 破坏 CTFE 写副作用隔离契约（求值对目标程序不可见）；否决（2026-12-17 用户裁决前置讨论已论证） |

**理由**：
- 现行 dispose 无差别 `module_bucket_dispose(ctx->modules)` 是裸插
  engine module 指针的 double-free 阻断点（context.c:360-361）——
  表级共享把分叉收敛到唯一一处。
- 消费链 `clux_context_get_module(ctx, ...)` 查 `ctx->modules`
  （context.c:2584），表级共享后 exec-1 与 engine 天然同表命中，
  下游 `exec_module_member` 经 exports 门禁取借用值的既有协议不变。

### 2.2 注册时机前移：图构建后早期全量 create_module

**决策**：`module_orchestrate` 在模块图构建后、拓扑序 pipeline 循环
前，遍历全部图节点（按槽位序）调用 `clux_context_create_module` 完成
全量注册；拓扑序循环内原「惰性 create_module」改为「取既有 module +
内容填充」。

**理由**：
- 满足 §5.26 规则 2「注册与填充两阶段」——任何时刻全模块名可解析，
  `A::b` 不因使用方先于依赖方注册而 miss。
- 同 stem 撞名诊断（`create_module` 同名返回 NULL → 诊断拒绝）时机
  前移到图构建后立即报出，诊断通道（context diags 表）与文案不变。
- 图节点数有限（一次编译的文件数），全量注册 O(模块数) 一次性成本。

### 2.3 exec-1 只读防护：create_module panic

**决策**：`clux_context_create_module` 入口检查 `!self->owns_modules`
即 panic，消息英文语义化（read-only shared context cannot register
modules 类）。

**理由**：NULL 回调语义为不支持时 panic 的既定纪律；exec-1 误注册
模块属编程错误，fail-fast 优于静默 NULL 二次错误级联。

### 2.4 不变式「exec-1 永不写 modules 表与 module 对象 exports/scope」

**决策**：以测试断言固化（DT 白盒）：exec-1 生命周期内 (a) modules
表条目集合不变（注册前后快照键集合比对）；(b) 单测中在 exec-1 消费
`A::b` 后断言 module 的 exports/scope 内容与 engine 侧观察一致（写入
只可能来自 engine 侧填充）。不引入运行时写拦截（成本与复杂度不值），
防护点收敛在 create_module panic 单点 + 填充通道全部位于 engine 侧
编排段的代码事实。

### 2.5 验收口径：e2e 真值替换同 context 单测口径

**决策**：T2.4 遗留的同 context「注册+消费」DT 单测保留为白盒回归；
新增 e2e 黑盒用例——多模块工程 main.cx `import shapes` +
`comptime var x = shapes::scale(2);`，断言编译期真实计算结果（值断言，
非仅「无诊断」）。全量 + WSL ASAN 零泄漏收口。

---

## 3. 数据模型变更

### 3.2 修改表

#### 表名：clux_context_t（include/engine/context.h）

**新增字段**：

| 字段 | 类型 | 约束 | 说明 |
|------|------|------|------|
| owns_modules | bool | 创建时恒 true；share 后 false | modules 表归属标志；dispose 分叉依据 |

`modules` 字段复用现行 `rbtree_t*`（context.h:51），语义从「本 context
私有表」扩展为「拥有时为本表；share 后为会话表借用」。

不涉及数据库 DDL（引擎内存结构）。

---

## 4. 接口设计变更

### 4.1 新增接口

#### `clux_context_share_modules(dst, src)`

```c
/* dst 借用 src 的 modules 表（会话级共享）；dst 销毁不释放该表。
   调用方保证 src 存活期包含 dst（生命周期包含关系，§1.2 约束 5）。*/
void clux_context_share_modules(clux_context_t *dst,
                                const clux_context_t *src);
```

- 前置：dst 尚未自建模块（owns_modules 仍 true 且表空时方可接共享，
  防止自有表被静默丢弃）；src->owns_modules 为 true（仅拥有者可被共享）。
- 违反前置 → panic（英文）。

### 4.2 修改接口

#### `clux_context_create_module`（行为收窄）

**变更说明**：入口新增只读防护——`!owns_modules` 时 panic（原行为：
任意 context 均可注册）。拥有者 context 行为完全不变（含同名返回
NULL 协议）。

#### `delete_clux_context`（dispose 分叉）

**变更说明**：modules 销毁段按 `owns_modules` 分叉（§2.1）；其余
销毁路径（scope 树/functions/strings/diags 等）不动。

---

## 5. 流程设计

### 5.1 会话级共享装配时序

```mermaid
sequenceDiagram
    participant B as build.c 调用方
    participant OC as orchestrate
    participant EC as engine context
    participant E1 as exec-1
    participant PL as pipeline(per-module)

    B->>EC: create_clux_context（owns_modules=true）
    B->>OC: module_orchestrate(alloc, EC, ...)
    OC->>OC: module_graph_build（图+诊断）
    OC->>EC: 早期全量 create_module（图节点遍历，注册）
    loop 拓扑序逐模块
        OC->>PL: pipeline_run（取既有 module + 内容填充）
        PL->>E1: exec-1 = create_clux_context(channel)
        E1->>EC: clux_context_share_modules（借表）
        E1->>E1: comptime var = A::b（查共享表命中）
        E1-->>E1: 销毁：owns_modules=false，只解绑
    end
    B-->>EC: 会话销毁：dispose 分叉，模块恰释放一次
```

**流程说明**：

1. engine context 创建即表拥有者（owns_modules=true，行为兼容存量
   单 context 场景：直调 pipeline 的既有用例零改动）。
2. 图构建后早期全量注册——注册失败（撞名）在此处诊断拒绝，先于任何
   pipeline 启动。
3. 每模块 pipeline 内 exec-1 创建点（semantic.c:4467 现状）追加
   share_modules 一行；消费链零改动天然命中。
4. exec-1 销毁（正常退出与 `pass_semantic_abort` 两路径）走 false
   分支只解绑。
5. 会话销毁由 engine context 走 true 分支恰释放一次。

---

## 6. 风险与缓解

| 风险 | 可能性 | 影响 | 缓解措施 |
|------|--------|------|----------|
| dispose 分叉遗漏 exec-1 abort 路径致 UAF | 中 | 高 | 分叉收敛在 delete_clux_context 单点（两销毁路径共用）；DT：exec-1 销毁后 engine 继续消费模块断言 |
| share 前 dst 已有自有模块被静默丢弃 | 低 | 高 | share_modules 前置断言（表空且 owns）+ panic |
| 注册前移后 pipeline 兜底路径（sema->module 空仍创建）与预注册冲突（同模块二次 create 返回 NULL 误判撞名） | 中 | 中 | 兜底分支改为「先查表命中即复用，miss 才创建」；既有单模块直调用例回归验证 |
| 借用期 engine context 先亡（悬空） | 低 | 高 | 生命周期包含关系由 semantic.c 创建/销毁序保证；§1.2 约束 5 显式化 + 测试固化 |
| 存量测试自行 create_clux_context+create_module 的兼容性 | 低 | 低 | 默认 owns_modules=true 行为不变；仅显式 share 的 context 受防护约束 |

---

## 7. 待解决问题

- [x] modules 表所有权形态——表级共享 vs 条目级镜像 vs 复用 engine
      context——**已裁决（2026-12-17，用户）**：表级共享（§2.1）。
- [x] 注册时机——拓扑序惰性 vs 早期全量——**已裁决（2026-12-17，
      用户）**：图构建后早期全量注册，注册与填充两阶段（§2.2）。
- [x] T1.1 裁决①修订授权——**已裁决（2026-12-17，用户）**：推翻
      「engine module 基建不动」约束属本 story 正当范围（§0 声明）。

---

## 合并检查清单

- [ ] owns_modules/share_modules/dispose 分叉设计（§2.1/§3.2/§4.1）
      已合并到 DESIGN.md §4.4 模块系统
- [ ] 注册前移与装配时序（§2.2/§5.1）已合并到 DESIGN.md §4.9
- [ ] 架构修订声明（§0）在 DESIGN.md 终态与 US202612160001
      delta-design §7 勾销注记双向可追溯
- [ ] §4.9.4 风险条目「exec-1 隔离 context 下跨模块 CTFE 消费」
      更新为已收口
- [ ] mermaid 图表可正常渲染

## 约束

- 设计与 DESIGN.md 架构风格一致（决策表/时序图/风险与缓解同构）。
- 与 delta-spec §5.26 五条规则逐条对应：规则 1↔§2.1、规则 2↔§2.2、
  规则 3↔§4.2 dispose 分叉、规则 4↔§2.3、规则 5↔§2.4。

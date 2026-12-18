# US202612170004 Design 增量设计

> 本文档描述对 DESIGN.md 的增量变更。
> 完成后需合并到全量 DESIGN.md 中。

---

## 1. 设计背景

### 1.1 设计目标

打通 `...Args` 值参数包泛型函数的 cbe 通道：实例物化体中 rest 形参
铺平为 N 个 `$` 前缀具体形参、体内消费（`#len`/常量下标）编译期折叠、
动态下标显式拒绝——使 06-generics.cx 探针 CBE OK、kDeferredFaces
漂移收口、e2e 黑盒补用例。落点：`src/sema/semantic.c`（泛型物化协议）
与测试基建，**cbe 白名单零改动**。

### 1.2 设计约束

1. **白名单不变式（#529）**：validate.c 冻结白名单非必要不修改——
   靠物化体无 TUPLE/REST 节点自然通过，而非放行 tuple。
2. **后端零感知原则（§5.19 规则 1）**：与 magic 消减同构——cbe 只看
   普通形参/标识符/字面量，铺平与折叠全部在 sema 物化期完成。
3. **exec 正交**：exec 运行期 pack 绑定（#227）通道不动；exec 与 cbe
   共享同一物化体与折叠调用点——N 形参对 N 实参对 exec 语义等价。
4. **合成名三分法**：`args$0` 形态走既有 `$` 前缀合成通道，不进用户
   命名空间。
5. **幂等性**：inst_materialize 靠 `inst->materialized` 标记 +
   `sema->materialized_names` 跨 run 防重（semantic.c:2094-2112）——
   铺平在克隆时一次性完成，天然幂等，无需新增状态。

### 1.3 非目标

- 元组 `<T1,T2>` 通用 C 表示（独立失败面，如需另行立项）
- 匿名 `, ...` C-variadic（#613 已收口）
- metadata/反射失败面（#519）
- 跨模块参数包（既有显式拒绝维持，semantic.c:1515-1522）
- comptime 值参数包扩展（既有编译期消费路径不动，设计批核实即可）

---

## 2. 设计决策

### 2.1 铺平位置——sema 物化期（inst 克隆链）vs cbe 侧变换

**决策**：铺平在 **sema 物化期**完成——`inst_clone` 克隆形参表时，
rest 形参（EXPR_REST，名为 `args`）命中 owned_pack 收口的 TUPLE 实参
→ 不再克隆 REST 节点，改按 TUPLE 元素逐个合成具体形参
`args$<i>: <第 i 元素类型>`。

**方案对比**：

| 方案 | 优点 | 缺点 |
|------|------|------|
| A. sema 物化期铺平（采纳） | 契合 §6.4「实例化展开」；exec/cbe 共享产物；白名单零改动 | 触及 inst_clone 核心（回归面） |
| B. cbe transform 侧展开 | sema 零改动 | 违反后端零感知；cbe 需懂 pack 语义；kDeferredFaces 探针形态不一致 |
| C. 元组值通道（C struct 表示） | 保形参结构 | 需 tuple C 表示（白名单外另一失败面）；调用点需装箱；面最大 |

**理由**：
- B 直接违反 §5.19 规则 1「后端零感知」先例——magic 消减全部走
  sema 侧固化，pack 铺平是同一设计模式的复制。
- exec 与 cbe 消费同一物化体 + 同一折叠调用点：`args$0/args$1` 顺位
  形参与调用点 N 实参直传对 exec 也成立——铺平统一双后端视图，
  消除「exec 走 pack 绑定 / cbe 走另一形态」的分裂。
- C 需要为 tuple 设计 C struct 并动白名单，与 proposal 排除裁决一致。

**实现要点**（semantic.c）：
- `inst_param_subst`（L1940）扩展：命中形参名且对应实参为
  EXPR_TUPLE（owned_pack 收口形态，L1282-1297）时按铺平协议处理；
  **形参表铺平是结构改写**（一个 REST 节点 → N 个形参节点），
  需在 `inst_clone` 克隆形参表 children 时对 rest 形参槽分流到
  新增 `inst_flatten_rest_param` helper（返回 N 节点列表，
  逐个 node_add_child）。
- 体内引用折叠在克隆定义体时同步处理：`args[i]`（EXPR_SUBSCRIPT，
  base 名叶 == rest 形参名、下标为整型字面量）→ `args$i` 名叶；
  `#len(args)`（EXPR_BUILTIN，#len + 名叶操作数 == rest 形参名）→
  N 字面量节点。
- 铺平形参的类型节点 = `inst_clone(TUPLE 第 i 元素)`（类型实参已收口
  为 TUPLE 元素，类型位置克隆与既有类型实参代换同构）。
- 未识别的 rest 消费形态（如 rest 形参被整体传给另一函数）保持
  原样克隆——由 check 层既有报错或白名单拒绝兜底，不静默改写。

### 2.2 动态下标拒绝落点——check 层（check-1 检查通道）

**决策**：动态下标在 **check 层**（物化体纳入检查通道，#252 先例）
按「铺平 rest 形参注册表」显式拒绝——物化期在 menv/ctx 记录本实例
铺平形参名集合，检查遇 `args[expr]`（expr 非整型常量、base 命中
铺平表）报英文诊断：
`rest parameter '%s' requires a compile-time constant index`。

**理由**：
- 物化期只做确定性改写，**拒绝是检查行为**——与「lexer 层不报语义
  错误」「read 函数契约：失败返回可安全释放节点」两条既有纪律一致：
  物化期遇不确定形态保持原样，判定权归 check。
- 诊断锚点在检查通道才能带使用点位置（物化期 diag 无用户源位）。
- 兜底不变式：若检查漏拦，cbe 白名单对残留 TUPLE/REST 的既有拒绝
  仍然兜底（§5.29.3 场景 2）。

### 2.3 调用点——维持既有折叠，零协议变更

**决策**：`generic_fold_sites` 折叠协议不动——调用点已折叠为实例名
普通调用（N 实参），与铺平后 N 形参顺位一一对应；调用点签名交验
（check 层）按展开后的 N 形参表逐位检查，超额/缺失走既有 arity 诊断。

**理由**：调研实证调用点侧已就绪（使用点折叠先于物化体消费生效）；
唯一缺口是物化体形参表本身。

---

## 3. 数据模型变更

（无表结构变更——本 story 是 AST 物化协议扩展，不新增引擎数据。）

### 3.1 内部结构复用

- `generic_instance_t.owned_pack`（EXPR_TUPLE，L1282 收口）：铺平的
  **唯一数据源**——铺平读它、destroy（L1086）既有释放不动。
- `inst_env_t` 扩展（semantic.c:1930）：追加 `flattened` 只读表
  （铺平形参名 → 下标），供体内折叠与 check 侧拒绝判别；克隆期
  构建、随 menv 栈生命周期，无持久状态。

---

## 4. 接口设计变更

（无公开 API 变更——inst_clone/inst_param_subst/static helper 全部
为 semantic.c 文件内静态函数。）

### 4.1 实现落点清单

| 落点 | 文件 | 变更 |
|------|------|------|
| rest 形参铺平 | src/sema/semantic.c | inst_clone 形参表克隆分流 + `inst_flatten_rest_param` helper |
| 体内消费折叠 | src/sema/semantic.c | 名叶命中铺平表：`#len`→N 字面量、常量下标→`args$i` 名叶 |
| 动态下标拒绝 | src/sema/（check 通道） | 铺平表登记 + 非常量下标显式诊断 |
| 探针登记 | tests/test_cbe_conformance.cpp | kDeferredFaces 移除 06-generics 条目 |
| e2e 用例 | e2e/cbe/（新目录） | 参数包泛型 build→cc→run_stdout 用例 |
| 白盒单测 | tests/（semantics 系） | 物化 golden：铺平形参表 + 折叠体 + 拒绝诊断三面 |

---

## 5. 流程设计

### 5.1 参数包物化铺平时序

```mermaid
sequenceDiagram
    participant Site as 调用点 pack_count[i32,str](...)
    participant Reg as 实例登记（L1282 收口）
    participant Mat as inst_materialize
    participant Clone as inst_clone（铺平钩子）
    participant Chk as check 通道
    participant Cbe as cbe 白名单/渲染

    Site->>Reg: 类型实参超出 positional → owned_pack TUPLE
    Reg->>Mat: 收敛循环取未物化实例
    Mat->>Clone: 克隆定义（形参表 + 体）
    Clone->>Clone: rest 形参 → args$0/args$1（类型=TUPLE 元素克隆）
    Clone->>Clone: #len(args)→2 / args[0]→args$0
    Clone-->>Chk: 物化体（无 TUPLE/REST）+ 铺平表
    Chk->>Chk: 动态下标拒绝（非常量 → 诊断）
    Chk-->>Cbe: 检查通过的物化体
    Cbe-->>Cbe: 白名单自然通过 → N 形参/N 实参渲染
```

**流程说明**：

1. 实例登记期不变——TUPLE 收口与 owned_pack 是既有协议（铺平数据源）。
2. 物化克隆期一次完成铺平 + 体内折叠；`materialized` 标记保证幂等。
3. 检查期处理非确定性形态（动态下标）与既有语义检查。
4. cbe 只消费普通节点——白名单零改动为验收断言而非实现手段。

---

## 6. 风险与缓解

| 风险 | 可能性 | 影响 | 缓解措施 |
|------|--------|------|----------|
| inst_clone 形参表结构改写破坏既有非参数包物化 | 中 | 高 | 分流仅对 rest 形参 + TUPLE 实参组合生效；既有物化 golden 全量回归；非参数包路径走原克隆分支零变动 |
| exec 侧对物化体形参数的隐式依赖（arity 变更） | 中 | 高 | exec 按名绑定 + 顺位实参——N 形参对 N 实参等价；06-generics.cx exec 探针 + 全量 exec 测试守门 |
| rest 形态长尾（整体传参/嵌套包/解构）克隆出非法树 | 中 | 中 | 未识别形态保持原样克隆 + check/白名单双兜底；不静默改写（与既有「交通用克隆，运行期兜底」协议一致） |
| 跨 run 幂等（编排器复跑） | 低 | 高 | materialized 标记既有机制覆盖；跨模块参数包显式拒绝（L1515）维持 |
| kDeferredFaces 移除时序（探针未绿先移登记） | 低 | 低 | T1 实现批内同批收口：探针 CBE OK 与登记移除同一提交 |

---

## 7. 待解决问题

- [ ] comptime 值参数包 `...N: u64` 在 cbe 侧是否确实零感知（物化期
  已消解）——T1 实现批首步黑盒核实（预期：无需改动，仅固化断言）
- [ ] 铺平表在 menv 生命周期外的 check 通道可见性承载（实例级持久 or
      检查期重算）——T1 实现时按最小面定夺
- [ ] 零包实参实例（`pack_count[]`）的探针/黑盒行为核实

---

## 合并检查清单

- [ ] 设计决策/落点清单已对照全量 DESIGN.md 泛型物化章节（semantic 组）
      风格合并
- [ ] 与 delta-spec §5.29 七条规则逐条勾稽
- [ ] mermaid 图表可正常渲染

## 约束

- 设计与 DESIGN.md 洋葱模型/后端零感知的架构风格一致
- 每个决策说明理由（含方案对比）
- 与现有系统兼容性：exec 正交、白名单零改动、合成名三分法复用

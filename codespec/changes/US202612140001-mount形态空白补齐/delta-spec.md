# US202612140001 Spec 增量设计

> 本文档描述对 SPEC.md 的增量变更，使用 ADDED/MODIFIED/REMOVED 标记。
> 完成后需合并到全量 SPEC.md 中。

---

## ADDED Requirements

### 5.19 mount 形态空白补齐——magic 调用点完全消减（US202612140001）

#### 5.19.1 业务规则

1. **后端零感知原则**：魔法函数（运算符/链族钩子）、`::` 静态方法调用、`__call__`、类型判等运算必须在 sema 阶段（mount 挂载）完全消减——后端（cbe/exec 消费固化产物的路径）只看到普通函数调用与全局变量访问，与 C 语言对齐；cbe 零 magic 感知（#529 冻结白名单零触碰）。
   - **验收条件**：class+magic 程序经全管线后，树上无 magic 派发形态残余 → cbe 产物只含普通函数调用/名字叶
   - **验收条件**：cbe 模块（src/cbe/）源码零改动 → 固化协议变更不触碰 printer/transform

2. **magic 二元运算符固化**：`a op b`（op ∈ 15 二元映射：`+ - * / % & | ^ << >> == != < <= > >=`）当左操作数类型 unwrap 后为带 `__add__`/`__sub__`/… 对应钩子的 class 时，mount 必须把整个 EXPR_BINARY 节点替换为 EXPR_CALL——callee 为对应钩子的 fixpoint id 名字叶（键格式沿 mnt_fix_member_call 先例）、左操作数前置首参、右操作数按 exec_magic_binary_view 协议传参；判据必须与 exec 侧回退判据一致（指针接收者/rhs 传参形态、比较族 bool 强制返回）；**二元固化无 const 矩阵分叉**（exec 权威源 exec_magic_binary_view, magic.c:452 不走 magic_select_hook，判据为 unwrap 后 CLASS 且钩子在册；const 矩阵仅存在于链族——见规则 6）。
   - **验收条件**：`(a + b)` 且 `Num.__add__` 在册 → 树上为 `Num$__add__(a, b)` 形态调用（管线驱动 golden）
   - **验收条件**：左操作数为标量/无钩子 class → 节点保持原生 binary 形态（原生运算不触碰）
   - **验收条件**：`a == b` 且 `__eq__` 在册 → 固化为 `__eq__` 钩子调用；`a != b` → 固化为 `__eq__` 调用 + 取反包装（EQ/NE 共用钩子）

3. **magic 一元运算符固化**：一元 `-`/`~`/`!`（对应 `__neg__`/`__bnot__`/`__not__`）同协议固化为单参调用；一元 `+` 无钩子映射，保持原生形态。
   - **验收条件**：`-a` 且 `__neg__` 在册 → `C$__neg__(a)` 调用形态

4. **`::` 静态方法调用固化**：`Type::method(args)` 的 callee（`::` binary）当左叶为 class 名且方法在册时，mount 必须改写为 `C$method` 键 id 叶的普通调用；与 `.` 成员调用不同，**receiver 不前置**（纯静态调用，无 self）。
   - **验收条件**：`Counter::tick()` → 树上为 `Counter$tick()` 形态调用（零前置实参），receiver 概念在产物中不存在
   - **验收条件**：`Type::attr` 属性访问仍走 classflat 既有通道（semantic.c classflat_qualify）→ 本规则不触碰属性侧

5. **类型判等编译期折叠（`__eq__` 钩子优先）**：`==`/`!=` 的权威语义为——左操作数类型定义了 `__eq__` 就固化为其调用；未定义 `__eq__` 的 struct/class，sema 必须按需合成 `$eq` 逐字段比较函数（合成名带 `$` 中缀，fixpoint 幂等登记，精确形式实现批定夺），调用点固化为该函数调用；嵌套复合递归同规则（字段类型有 `__eq__` 调其钩子、无钩子递归合成）。标量/str/slice 判等走既有通道（str 走 `$str`，标量保持原生）。
   - **验收条件**：无钩子 struct `a == b` → 固化为该类型 `$eq` 合成函数调用，且合成体逐字段递归（嵌套字段带 `__eq__` 时调钩子）→ 语料 eqInsideAggregate 语义（Holder.e 走 AlwaysEq.`__eq__`）在 C 侧成立
   - **验收条件**：cbe 产物中无原生 `==` 施加于 struct 值 → cc -std=c11 -Wall -Wextra 零错误
   - **验收条件**：同一合成函数对同类型幂等（重复比较点不重复合成）

6. **index/slice/assign/deref 链固化**：宿主带 `__index__`（及 `__const_index__` fallback）/`__slice__`（`__const_slice__`）/`__assign__`/`__deref__`（`__const_deref__`）钩子的调用点（EXPR_SUBSCRIPT/EXPR_SLICE/赋值/member miss 回退链），mount 必须固化为对应钩子的普通调用；slice hi 缺省走 `__len__` 的 exec 协议（magic.c:358）在固化时同步展开；`__assign__` 固化产物必须消解为 void 语义（赋值表达式整体值缺席时不产值）。
   - **验收条件**：`v[i]` 且 `__index__` 在册 → `C$__index__(v, i)` 调用形态；const 接收者认 `__const_index__` fallback（对齐 exec const 矩阵）
   - **验收条件**：`a = b` 左值类型带 `__assign__` → 赋值槽固化为 `C$__assign__(a, b)` 调用语句
   - **验收条件**：`p.*` 且 `__deref__` 在册 → `C$__deref__(p)` 调用形态

7. **exec/固化产物关系**：mount 固化产物为 exec 与 cbe 共同消费形态；exec 运行期 magic 回退协议（exec_magic_*_view 族）原样保留——仅作固化漏网形态的 CTFE 兜底，不承担正式派发职责。
   - **验收条件**：既有 exec magic 回退测试全部保持绿 → 回退协议未破坏
   - **验收条件**：固化生效后 exec 消费同一调用形态 → `==` 对带 `__eq__` 的 class 在 exec/cbe 两条路径行为一致

#### 5.19.2 交互流程

```mermaid
sequenceDiagram
    participant Src as 源码 (class+magic)
    participant Mnt as mount (输出期挂载)
    participant Exec as exec/CTFE
    participant Cbe as cbe

    Src->>Mnt: 全管线（mount 位于第 8 层 solidify，共 20 层）
    activate Mnt
    Mnt->>Mnt: $str 先判 → magic 钩子判 → ptr_member
    Mnt->>Mnt: 整节点替换 EXPR_CALL / $eq 合成
    Mnt-->>Cbe: 固化产物（普通调用+名字叶）
    Mnt-->>Exec: 同一固化产物
    deactivate Mnt
    Cbe->>Cbe: 机械渲染 id(a,b) → C 源
    Exec->>Exec: 消费固化产物（回退协议兜底）
```

#### 5.19.3 异常场景

1. **场景：钩子签名与固化调用不匹配**
   - **触发条件**：`__add__` 声明签名与二元操作数形态不符（如缺 self 形参）
   - **系统行为**：check 层既有签名交验报错在前，固化不发生（诊断已产出则管线中止）
   - **用户感知**：既有 check 诊断文案

2. **场景：const 接收者无 fallback 钩子**
   - **触发条件**：const 接收者触发钩子但仅声明了非 const 版本
   - **系统行为**：对齐 exec const 矩阵——固化跳过并保持原形态，由 check 层既有报错收口
   - **用户感知**：既有丢 const 诊断

3. **场景：递归类型判等合成**
   - **触发条件**：`$eq` 合成遇递归类型（struct 含自身指针字段）
   - **系统行为**：指针字段按标量指针判等（地址比较），值字段才递归——与引擎逐字段比较的指针语义一致；合成登记幂等防环
   - **用户感知**：无（语义透明）

4. **场景：泛型/模板形态残余**
   - **触发条件**：class+magic 代码含未物化泛型
   - **系统行为**：不属本 story 范围（#518）——固化通道遇泛型形态保持原样，cbe 侧按既有白名单拒绝
   - **用户感知**：既有 cbe 白名单拒绝诊断

---

## MODIFIED Requirements

### 5.8 exec/CTFE

#### 5.8.1 条款修订

1. **行为魔法方法派发宿主与消减时序**：`__add__`/`__len__`/`__call__`/`__deref__` 等运算符/调用/内建族宿主归 class；struct 声明魔法方法 → 报错（struct 运算全部内建）← (原为：同句但无消减时序语义)
   - **验收条件**：magic 调用点在 mount 固化后进入 exec → exec 消费普通调用形态；运行期回退协议仅作 CTFE 兜底保留
   - **验收条件**：`==` 对带 `__eq__` 的 class 从「引擎内建逐字段比较（钩子被引擎槽位遮蔽）」修正为「钩子优先」→ exec 与 cbe 行为统一（行为级变更，既有观察等价断言逐例归因）

---

## 数据约束变更

### MODIFIED

#### 6.7 管线阶段边界形态契约

1. **输出期边界行追加 magic 消减约束** ← (原为：program_t 形态与 6.5 下游契约一致（decls + strings intern）；id 前缀残留扫描)
   - 修改后完整约束：program_t 形态与 6.5 下游契约一致（decls + strings intern）；id 前缀残留扫描（`$t$`/`$f$` 叶逃逸报形态违约）；**零 magic 派发形态残余——钩子宿主上的二元/一元运算符已固化为调用、`::` 方法调用已固化（无 receiver 前置）、`==`/`!=` 对复合类型已折叠（`__eq__` 调用或 `$eq` 合成调用）、index/slice/assign/deref 钩子链已固化（US202612140001）**
   - **验收条件**：管线驱动 golden 在输出期边界断言上述零残余 → 违约即快速失败

---

## 术语变更

### ADDED

**形态固化（call-site fixation）**
: mount 挂载期把隐式语义调用点（运算符/链族/静态调用/判等）整节点改写为普通函数调用（fixpoint id 名字叶 + 操作数前置）的行动；产物对后端零语义残留。

**$eq 合成函数**
: sema 按需为未定义 `__eq__` 的 struct/class 合成的逐字段比较函数（合成名带 `$` 中缀，精确键格式实现批定夺；fixpoint 登记，幂等）；字段递归规则——有 `__eq__` 调钩子、无钩子递归合成、指针字段按地址比较。

**消减（elimination）**
: 语义构造在进入后端前被改写为后端原生等价物的统称；本 story 特指 magic 全家在 mount 的消减。

---

## 合并检查清单

- [ ] ADDED 内容已添加到对应章节（新增 §5.19）
- [ ] MODIFIED 内容已替换原有内容（§5.8 magic 条款）
- [ ] REMOVED 无（无删除条款）
- [ ] 章节编号已重新整理（6.7 追加约束不涉编号）
- [ ] mermaid 图表可正常渲染

## 约束

- 规格要可验证、无歧义
- 每条规格必须有明确的验收标准
- 引用 SPEC.md 时要标注具体章节
- 不涉及技术实现细节（那是设计阶段的事）

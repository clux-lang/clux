# US202612150001 Design 增量设计

> 本文档描述对 DESIGN.md 的增量变更。
> 完成后需合并到全量 DESIGN.md 中。
>
> 推翻 US202612080001 三形态设计（§4.7 旧章整章重写），按两轴正交模型重写。
> 上游：proposal.md（F-01~F-15）、delta-spec.md（新 §5.17 十四条规则、R1~R5、
> §5.14/§5.16.5/§6.8、术语变更）。

---

## 1. 设计背景

### 1.1 设计目标

1. **类型层 out qualifier 化（F-01）**：out 从 CLUX_TYPE_OUT 独立包装 kind 改为
   type_t 上的**限定符正交字段**（与 const/volatile/ownership 同层正交，参照
   ownership 字段先例）；`*out T` = 指针 kind + 目标类型带 out 限定符字段。
2. **位置白名单门禁（F-02/F-03/F-04/F-07）**：out 仅在局部 var 声明
   （`var x: out T = undefined;`）与函数形参指针间接位（`*out T`）合法；判决看
   **解析后 type 对象结构**（别名不洗白）；形参直接 `out <type>`、`var x: T;`
   无初始化器语法删除。
3. **TDZ/out 两轴落地（F-05~F-09）**：qualifier 传播（const vtable field 槽位
   委托同款）、TDZ 四通道消解（field_tdz 位图 + 委托两级粒度）、must-init
   全路径、签名清除单通道（`x.&`，`#out` 内建删除）。
4. **生命周期与擦除（F-10~F-13）**：合成体签名统一（`$init$`/`$copy$` 目标
   `*out T`）、TDZ 整体赋值=构造语义派发（不设禁令）+ 局部 TDZ 逃逸门
   （flowcheck 签名交验）、erase 趟适配、drop 留口。
5. **运行期零变化（硬约束）**：out 是纯编译期标注，检查期结束后擦除，
   exec 引擎层零感知，输出产物零 out 残留。

### 1.2 设计约束

1. 判定复杂度 O(1)：位置/结构判定走正交字段/结构检查，不引入别名分析
   （`*out T` 仅形参合法从根上消除别名追踪需求）。
2. 行为不回退：out const 时序门、签名清除、must-init 旧行为在新模型下
   语义保持；全量测试绿 + WSL ASAN 零泄漏收口。
3. 新增诊断文案一律英文（存量中文文案治理是独立需求，不在本 story 范围）。
4. 测试临时文件落 `build/tmp`（CLUX_TEST_TMP_DIR）；golden 断言同步
   roundtrip=false 纪律。

### 1.3 非目标

- drop 语义实现（F-13 仅留口——保持「析构后重入 TDZ（非 out）」结构可行性）。
- 泛型 × out 深化（随泛型专项 #518 系另行立项）。
- 旧三形态兼容 shim / 迁移期（编译器一次性切换）。
- 运行期 TDZ 标记机制变更（exec 引擎层不动）。
- 存量中文报错文案专项治理。

---

## 2. 设计决策

> 以下七项决策整体替换 §4.7 旧六项设计决策（整章重写裁决，2026-12-15）。

### 2.1 类型层：qualifier 正交字段（替换旧决策 1「CLUX_TYPE_OUT 包装 kind」）

**决策**：删除 CLUX_TYPE_OUT 包装 kind 及其 vtable/注册链路；out 落 type_t
**qualifier 正交字段**（`t->qualifiers` 位或独立 bool，与 ownership 字段同款
先例）。`*out T` 构造 = 指针 kind + 目标类型对象携带 out 限定符；判等对 out
严格（`*out i32` ≠ `*i32`）；clone/size/align 透传不再需要（无包装层）。

**背景**：旧包装 kind 把「限定语义」编码为「类型层次」，导致判等/兼容/
clone 全链路要感知包装展开，且为三形态位置编码提供温床。ownership 正交字段
先例（运行期零标志——所有权由 type_t.ownership 正交字段编码）已验证该模式。

**方案对比**：

| 方案 | 优点 | 缺点 |
|------|------|------|
| A. qualifier 正交字段（采纳） | 与 const/volatile/ownership 同层；O(1) 判定；clone/判等免包装展开；天然支持传播 | 需要迁移全部 CLUX_TYPE_OUT 消费点 |
| B. 保留包装 kind 仅收窄位置 | 改动面小 | 类型层次继续承载限定语义，三形态温床仍在；判等/兼容仍需展开 |
| C. 独立 out_type_t 结构体并行 | 编码显式 | 双类型表示，判等/注册/vtable 双链路，复合爆炸 |

**理由**：
- 两轴正交模型要求 out 与类型结构正交（spec §5.17.1 规则 1 的类型层投影）。
- F-05 传播需要「限定符沿成员访问传导」，包装 kind 做不到委托式传播。
- 消除「位置决定通道」的隐式语义——位置合法性归检查层白名单，类型层只管编码。

### 2.2 兼容运算：单向门收口（替换旧决策 2「判等严格 + 四向表」）

**决策**：兼容运算只保留一套单向门——**`*out T` extends `*T`**（降级放行）；
判等对 out 严格。旧四向表（`out *T` 吸收、双向门两条拒绝）随三形态删除消亡；
重写门语义收窄为「隐式 TDZ `*T → *out T` 改写门」（实参位特设，见 2.5）；
递归点单向门 + unwrap 比较防复合递归泄漏（维持既有防泄漏先例）。

**理由**：
- 三形态删除后，四向表的操作数（`out *T`）不复存在，表自然坍缩为单门。
- 单向门语义 = 「已履行/已消解的 out 可降级读」，与 spec §5.17.1 规则 10 一致。

### 2.3 位置白名单：type 对象结构判定（新决策）

**决策**：out 位置合法性判决在**类型解析完成后的 type 对象**上做结构检查
（qualifier 字段存在性 + 所处位置类别），不在 lexer/parser 词法层预判。
别名（`type P = *out i32;`）只新增作用域内可见名（Value 对象），不改变
Type 对象——使用点解析后按结构判定，天然拒绝洗白。

**方案对比**：

| 方案 | 优点 | 缺点 |
|------|------|------|
| A. 解析后 type 对象结构判定（采纳） | 别名洗白不可能绕过；与类型系统单一致判通道；O(1) | 拒绝点在检查层，报错位置需携带使用点信息 |
| B. 词法层预判 out 关键字位置 | 报错早、文案可指向源码 | 别名一绕即穿；两套判通道漂移 |
| C. 全局别名分析追传播 | 理论完备 | 违背 O(1) 硬约束；过度工程 |

**理由**：
- 位置白名单的语义对象是「类型」不是「词」——别名只改可见名不改类型对象
  是 clux 既有语义（跨模块类型引用走 GET_MEMBER 先例同理）。
- 从根上消除别名追踪需求（`*out T` 仅形参合法 → 无局部 out 指针别名）。

### 2.4 qualifier 传播：const vtable field 槽位委托同款（新决策）

**决策**：out 经成员访问递归传播：`t: out T ⟹ t.a: out i32 ⟹ t.a.&: *out i32`。
机制复用 const vtable field 槽位委托先例（§5.16.5）：成员访问时 base 类型的
out 限定符沿字段槽位传导到成员类型；取地址（`.&`）产 `*out <字段类型>`。
传播**不放松读检查**——out 传播是静态契约传导，TDZ 读检查独立生效（两轴正交）。

**理由**：
- F-05/F-06 的核心：`#out(x)` 的职责（类型匹配）由传播天然覆盖，
  委托坍缩为单通道 `x.&` 才有可能。
- const 先例已验证 field 槽位委托的机制面（vtable 槽位、member_call 分派），
  out 增槽位不走新机制。

### 2.5 签名清除：单通道 `x.&` + 隐式 TDZ 改写门（替换旧决策 6「#out + 擦除同构」）

**决策**：
- **`#out` 内建删除**：EXPR_BUILTIN out 分支、`#out(a) → a.&` 擦除映射、
  双轨并存全部移除；委托单通道收口为 `x.&`。
- **取地址 = TDZ 豁免**：`.&` 不算 DFA 读消费（地址转交非值读取）。
- **隐式 TDZ 改写门**：隐式 TDZ 变量的 `*T` 地址（`var a: T = undefined; a.data.&`）
  在**实参位**经 `*T → *out T` 改写门放行并按签名清除；其余位置维持拦截。
- 签名清除逻辑维持：只看签名、零跨函数分析；整体委托清整体 TDZ、
  字段级委托只清 field_tdz 位（两级粒度）。

**理由**：三条规则（传播 + 取址豁免 + 改写门）联合覆盖 `#out` 全部职责；
双通道坍缩消除语法冗余。安全性不降——读未初始化仍被 TDZ 读检查拦截。

### 2.6 生命周期合成体：目标签名分化 + TDZ 整体赋值=构造语义 + 局部 TDZ 逃逸门（替换旧决策 5 相关）

**决策**：
- `$init$`/`$copy$` 目标签名 `*out T`（写入未初始化目标——出生语义）；
  `$assign$`/`$dispose$` 保持 `*T`（目标已初始化）；`__init__`/`__init_copy__`
  self 强制 `*out T`，`__assign__`/`__dispose__` self 保持 `*T`。
- **TDZ 整体赋值 = 构造语义（2026-12-15 二次裁决，替代原「构造 assign 禁令」
  ——该禁令撤销不实现）**：赋值目标处于 TDZ 时 `=` 派发 `__init_copy__`
  （构造出生），根本不进 `$assign$`；目标离开 TDZ（字段全赋值/整体消解）后
  `=` 派发 `$assign$`，语义正确——**不存在 UB，不设禁令检查**；
  `__init_copy__` 内再写 `self.* = another.*;` → 无限递归 = 合理的用户责任，
  编译器不防。与既有「TDZ 整体赋值=构造语义」通道一致（批 C-4 先例）。
  **整体派发判定看整体 TDZ 状态（表现②交互，2026-12-15 补充）**：`*out T`
  接收时整体视为 TDZ，部分字段赋值只清 field_tdz 位、不把整体带出 TDZ——
  `self.a = 123; self.* = another.*;` 仍派发 `__init_copy__`（flowcheck
  整体派发按「field_tdz 全位清零/整体消解」判离场，字段部分消解不参与
  整体派发判定）。
- **局部 TDZ 逃逸门（原 gap 的正确收敛，flowcheck 签名交验落点）**：
  - 理论框架：**局部 TDZ 是函数局部状态**，不允许逃逸函数边界；
  - 形参契约重述：`*T` = **非 TDZ** 值地址；`*out T` = TDZ **或**非 TDZ
    值地址（接收时整体视为 TDZ 传入、义务转移）——TDZ 值地址的**唯一合法
    逃逸通道**；
  - 检查落点 flowcheck 实参演算/签名交验通道：TDZ 值地址（普通 undefined
    变量、复合未消解字段、构造钩子内处于局部 TDZ 的 self/self 字段地址）
    传 `*T` 形参 → 拒绝；传 `*out T` → 隐式 TDZ 改写门放行（规则 9 通道
    复用，零新增状态机）。
  - 逃逸门外在表现三条（2026-12-15 补充裁决，无需新检查机制）：
    ① 局部 TDZ 不允许 return（读语义，TDZ 读检查拦截）；
    ② 局部 TDZ 参数传递视作完全 TDZ（`*out T` 接收即整体 TDZ、义务转移，
    接收方帧 assigned=0 起步）；
    ③ `=` 派发 `__init_copy__` 还是 `$assign$` 取决于赋值目标**当前**
    是否处于 TDZ。
- 按名前缀豁免表保持**删除态**：lifecycle 层退化形
  （`var a: T = undefined; T::__init__(a.&, ...)`）由类型驱动放行——callee
  签名首参 `*out T` 时检查器在实参演算前对目标置位。

**理由**：派发语义按 TDZ 状态自动分化（构造 vs 赋值），无需人工禁令；
原「触发 assign 是 UB」的前提不成立（TDZ 目标上 `=` 派发构造钩子）。
唯一真 gap 是 TDZ 状态跨函数边界泄漏——`*T`/`*out T` 形参契约区分在签名
交验通道天然覆盖，O(1)、零跨函数分析约束不变。

### 2.7 擦除趟：qualifier 标注照擦（适配，替换旧「#out 同构擦除」）

**决策**：erase 趟（§2.5.2 表位 18）语义从「#out 编译期标注擦除」改为
「**out qualifier 标注擦除**」：检查期存活、DFA 检查结束后擦除完全取消，
检查后产物（类型表回填/签名/输出期类型）零 out 残留；`#out` 语法节点随内建
删除而消失（不再有 `#out(a) → a.&` 映射）。§6.7 检查期边界之后加验
（管线边界形态契约）。

**理由**：运行期零变化硬约束的编译期延伸；qualifier 字段是 type_t 上的
可清位，擦除实现比包装 kind 展开（旧实现整节点替换）更直接。

---

## 3. 数据模型变更

> 本节为编译器核心数据结构变更（无数据库表；合并到 DESIGN.md 第 3 节
> 核心数据结构表与 §2.5.2 映射表）。

### 3.1 type_t（§3.2 行改写）

| 字段/机制 | 原设计 | 新设计 | 说明 |
|-----------|--------|--------|------|
| out 编码 | CLUX_TYPE_OUT 包装 kind（1 子类型，位置决定通道；判等严格递归，clone/size/align 透传 wrapped） | qualifier 正交字段（与 const/volatile/ownership 同层；判等严格参与比较；clone 携带传播） | 包装 kind 及 vtable/注册链路整体删除 |

### 3.2 pc_bind 帧条目（§3.2 行语义注解更新）

| 字段 | 承载内容 | 变更 |
|------|----------|------|
| assigned 置位标志 | TDZ 轴动态状态（` = undefined` 引入 → 消解） | 保留；成为 var 唯一声明形态的 TDZ 承载（无初始化器语法删除） |
| field_tdz 字段级 TDZ 位图 | 复合类型逐字段消解状态 | 保留；四通道消解统一在其上操作（含字段级委托只清目标位） |
| out_const 时序锁定位 | 首赋值即 const 锁定 | 保留；qualifier 模型适配（行为不回退） |
| out_pending（`*out` 形参入帧 assigned=0） | out 轴 must-init 未履行态 | 保留；语义注解更新：静态契约由类型层 qualifier 承载，帧内只管履行 DFA |

### 3.3 AST 层（REMOVED）

- EXPR_BUILTIN `#out` 分支及相关解析/擦除映射：删除。
- 形参 `out <type>` 解析路径：删除。
- `var x: T;` 无初始化器解析路径：删除（unparse/roundtrip 同步收窄）。

---

## 4. 接口设计变更

> 编译器管线层间契约与诊断面（无 REST API）。

### 4.1 新增诊断（检查期，全部英文文案）

| 诊断 | 触发 | 文案（spec §5.17.3 对齐） |
|------|------|------|
| must-init 未履行 | `*out` 形参/显式 out 离场未初始化 | `out target 'p' must be initialized before return (assign p.* or pass to another *out parameter)` |
| 写前禁读 | out 目标履行前被读 / TDZ 字段未消解被读 | `cannot read out target before initialization` |
| TDZ 地址进普通通道（局部 TDZ 逃逸门） | 任意局部 TDZ 值地址（undefined 变量/未消解字段/构造钩子内局部 TDZ 的 self）传 `*T` 形参 | `cannot pass address of uninitialized value to *T parameter (expected *out T)` |
| 非参数场景 out 指针 | 局部定义/字段/返回值/闭包捕获 `*out T` | `'*out T' is only allowed as a function parameter type (alias does not bypass: resolved type is *out T)` |
| 位置违约 | 形参直接 out/字段位/返回值位/容器元素位/out 叠加 | `out is not allowed in this position` |
| 无初始化器 | `var a: T;` | 引导文案：用 `= undefined` 或 `= out`（spec §5.14 验收条件） |

### 4.2 修改契约

| 契约 | 变更 |
|------|------|
| 关键字表 | out 维持关键字（不变）；解析合法位置收窄为两处（局部 var 类型位 + 指针中缀修饰符槽） |
| 指针中缀修饰符槽 | `*out` 与 `*const`/`*volatile` 同一修饰符槽（访问契约三元组，spec 规则 2 维持） |
| 签名清除 | 双轨（`x.&` + `#out(x)`）→ 单通道 `x.&`；新增隐式 TDZ `*T → *out T` 实参位改写门 |
| 生命周期合成体 | `__init__`/`__init_copy__` 门禁从 `out *T` 改为 `*out T`（旧签名硬切，无迁移兼容） |
| erase 契约（表位 18） | 擦除对象从 #out 节点改为 out qualifier 标注；零残留验收不变 |

---

## 5. 流程设计

### 5.1 out 委托全链路（检查期数据流）

```mermaid
sequenceDiagram
    participant Src as 源码 (var x: out T = undefined;)
    participant Parser as parser（白名单两位置）
    participant Sema1 as check-1 typecheck<br/>（qualifier 字段/传播/位置门禁）
    participant Sema2 as check-2 flowcheck<br/>（DFA/签名清除/must-init）
    participant Erase as erase 趟（qualifier 擦除）

    Src->>Parser: 解析 out（type 对象带 qualifier 字段）
    Parser->>Sema1: 位置门禁：type 对象结构判定<br/>（别名洗白拒绝）
    Sema1->>Sema1: qualifier 传播：x.& : *out T<br/>（field 槽位委托）
    Sema1->>Sema2: 调用点 f(x.&)：签名交验<br/>（隐式 TDZ 改写门/取址豁免）
    Sema2->>Sema2: 被调方帧：out_pending →<br/>p.* = v 履行 / 转传（全路径校验）
    Sema2->>Sema2: 返回：按签名无条件清除<br/>调用点 TDZ（整体/field_tdz 位）
    Sema2->>Erase: DFA 完成 → out qualifier 标注擦除
    Erase-->>Src: 产物零 out 残留（普通 *T / T）
```

**流程说明**：
1. 解析期 out 进 type 对象 qualifier 字段（词法层不判位置合法性）；
2. check-1 在类型解析完成后做位置白名单结构判定 + qualifier 传播；
3. check-2 帧内 DFA：out_pending 履行态、隐式 TDZ 改写门、签名清除、
   must-init 全路径、局部 TDZ 逃逸门（TDZ 值地址拒传 `*T` 形参）；
4. erase 趟擦除 qualifier 标注，输出零残留。

### 5.2 TDZ 四通道消解与两级粒度委托（合并 spec §5.17.2 状态图的实现视角）

```mermaid
stateDiagram-v2
    state "field_tdz 位图 / assigned" as dfa {
        [*] --> TDZ: = undefined（显式 out 或隐式）
        TDZ --> Cleared: ①逐字段赋值（逐位清）
        TDZ --> Cleared: ②整体赋值（全位清）
        TDZ --> Cleared: ③拷贝构造（位图继承源状态）
        TDZ --> Cleared: ④委托 f(x.&)/f(x.data.&)
        note right of ④
            整体委托：清 x 全部位
            字段级委托：只清 x.data 位
            粒度跟着委托目标走
        end note
    }
```

---

## 6. 风险与缓解

| 风险 | 可能性 | 影响 | 缓解措施 |
|------|--------|------|----------|
| 测试面改写规模大（三形态/#out/形参 out/无初始化器系用例多，3391 基线回归） | 高 | 高 | F-14 单列：先删旧形态用例（预期失败清单化），再按新门禁补用例；逐例归因（先开发后分析失败用例纪律）；M1 里程碑即收口旧用例清除 |
| #out/包装 kind 删除的残留清理不彻底（vtable/builtin 分支/exec/插件六层） | 中 | 高 | 按字节码协议变更跨层清单：grep CLUX_TYPE_OUT/#out 零残留为完成标准；vscode 插件助记符/关键字表同步（F-15） |
| 别名结构判定对既有类型解析路径的回归（3391 基线） | 中 | 中 | 位置门禁用例（洗白拒绝/局部 out 指针拒绝）先固化；conformance 语料逐例归因 |
| TDZ 整体赋值派发 `__init_copy__` 与既有赋值改写通道（n5_assign_rewrite/批 C-4）交互回归 | 中 | 中 | M2 用例覆盖：构造钩子内 TDZ self 整体赋值派发构造钩子、离开 TDZ 后派发 `$assign$`、`__init_copy__` 内递归自陷放行（用户责任不设检查）；golden 断言派发目标 |
| `var x: T;` 删除波及单遍定型/闭包前向声明语义（§5.14/§8.15） | 中 | 中 | undefined 统一迁移已定稿：闭包/指针前向声明形态迁移用例先写（spec §5.14 规则 2 验收条件）；never defined 检查对 var 消亡的删除点单测 |
| 擦除趟契约变化破坏输出期零残余断言 | 低 | 中 | 表位 18 验收沿用 golden 分层（输出期类型文本比对）；qualifier 擦除单测 |
| DFA/析构插入对 drop 留口失位（未来重入 TDZ 不可行） | 低 | 低 | F-13 留口核查进 M3：确认跳过分支结构不硬编码「一次性」假设 |

---

## 7. 待解决问题

- [x] qualifier 字段编码形态（位标志 vs 独立 bool vs 并入既有 bitmask）：实现批
      M1 起手时按 type_t 现有 qualifier 布局定夺，不阻塞设计。
      **定夺（2026-12-15 M1-1 落地）**：独立 bool 字段（type_t.is_out，
      accessor 对 clux_type_is_out_qualified/mark_out_qualified），置位仅
      发生在 PTR 类型对象（`*out T`，clux_type_get_out_ptr_type 构造并
      mark）；不并入既有位标志，保持与 const/volatile vtable 包装通道
      正交（qualifier 语义走正交字段而非包装 kind 是本 story 决策 2.1/2.2
      本体）。
- [x] 隐式 TDZ 改写门的改写点落 check-1 实参演算还是 check-2 签名交验：
      与签名清除现有实现位对齐后定夺（M1 内）。
      **定夺（2026-12-15 M2-1 落地）**：check-1 实参演算前置借用——
      typecheck.c check_implicit_tdz_out_slot 在实参 walk 时借形参类型
      （sema->addr_of_out_slot 槽），签名清除维持 check-2 调用返回无条件
      清除（沿批 C-3 双层落点先例：置位在演算前、清位在校验后）。
- [x] conformance 语料中旧形态的逐例归因清单（M3 收口时产出）。
      **产出（2026-12-15 M3-2 收口）**：见 tasks.md M3-2 归因清单——
      改写面共 5 处（03-declarations.cx:31 / 03-magic.cx:203·330·335·395，
      全部 `out *T` → `*out T`，发生于 M1-2 硬切批 commit 64ed981）；
      其余旧形态（`#out`/形参直接 out/无初始化器）语料中从未出现，
      零改写归因；四类 pattern 复核 grep 零残留，门禁全绿。

---

## 合并检查清单

- [ ] §4.7 整章替换为「out 限定符重设计」（七项决策 + 2.5 流程图 + M1~M3 批次序）
- [ ] §2.5.2 表位 18 改写（#out 标注擦除 → out qualifier 标注擦除）
- [ ] §3.2 type_t 行改写（CLUX_TYPE_OUT 包装 kind → qualifier 正交字段）
- [ ] §3.2 pc_bind 行语义注解更新（TDZ 动态轴 / out 静态契约分轴表述）
- [ ] §1.2 sema 关键组件清单 erase_out 描述同步
- [ ] 旧落地批次序（批 A~E）替换为 M1~M3 里程碑切面
- [ ] mermaid 图表可正常渲染

## 约束

- 设计与 DESIGN.md 架构风格一致（管线分层/正交字段先例/vtable 委托先例）
- 每项设计决策说明理由（含方案对比的三项已列对比表）
- 与既有系统兼容性：运行期零变化硬约束 / exec 引擎零感知 / 擦除契约边界不变

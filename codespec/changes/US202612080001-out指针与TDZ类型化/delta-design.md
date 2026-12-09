# US202612080001 Design 增量设计

> 本文档描述对 DESIGN.md 的增量变更。
> 完成后需合并到全量 DESIGN.md 中。

---

## 1. 设计背景

### 1.1 设计目标

初始化状态升格为类型系统属性：引入 `CLUX_TYPE_OUT` 编码 out 通道（三形态：
`out T` 值类型 / `*out T` 整体通道 / `out *T` 义务通道），让 check-1 契约
（must-init / 写前禁读 / 签名清除 / out const 时序门）由类型驱动，最终删除
phase_c 前缀豁免表与层1 调用点特判，N5 合成产物直接类型化。

### 1.2 设计约束

1. **运行期零变化**：out 指针运行期=普通指针，纯编译期契约——exec/VM 零感知
   （engine kind 仅参与判等/兼容运算，不新增 vtable 运行期槽位）。
2. **kind 编码一致性**：out 沿用 const/volatile 的包装 kind 先例
   （interface.h:63-64），枚举尾部追加不打断既有序号。
3. **兼容性**：既有 TDZ 行为（undefined 起底 / DFA use-before-assignment /
   运行期消费检查）判定结果不变；新通道是增量非替换（切换批前双轨）。
4. **分批可切换**：类型层/parser/check 各批独立可验证；特判删除放末批
   （依赖 N5 产物类型化先行）——沿用"分批重写共享组件删除须推迟到切换批"纪律。

### 1.3 非目标

- 泛型与 out 的交互扩展（out 泛型约束）；
- out 出现在字段位/容器元素位的支持（规格明确禁止）；
- 闭包捕获 out 变量的特殊规则（按现有捕获语义）；
- 运行期任何初始化检查（全部静态检查）。

---

## 2. 设计决策

### 2.1 out 类型编码：包装 kind（CLUX_TYPE_OUT）+ 位置决定通道

**决策**：新增 `CLUX_TYPE_OUT` 包装 kind（枚举尾部追加），统一编码"目标处于
未初始化态"；**位置决定通道**——

| 语法 | 编码 | 通道 | 语义 |
|------|------|------|------|
| `out T` | `OUT(T)` | TDZ 值 | T 的值未初始化（var 声明显式 TDZ） |
| `x.&`（x: out T） | `PTR(OUT(T))` = `*out T` | 整体通道 | 指向整体未初始化的 T |
| `*out T` | `PTR(OUT(T))` | 整体通道 | 必写且写前禁读，`.*=` 履行 |
| `out *T` | `OUT(PTR(T))` | 义务通道 | 指向已定址、字段级 TDZ 的 T 对象 |

**统一传播语义**：`OUT(X)` = "X 的内容须经出生通道"——out 性经一层指针传播
到所指对象；wrap 值类型 = 值本身 TDZ；wrap 指针 = 指针有效但所指对象字段级
TDZ（指针义务）。

**方案对比**：

| 方案 | 优点 | 缺点 |
|------|------|------|
| A. 包装 kind（采纳） | 与 const/volatile 先例一致；判等/兼容递归结构复用；`x.&` 类型推导自然（OUT(T) 取址→PTR(OUT(T))） | 新 kind 需全 kind 分派表扫尾（unparse/TextMate/判等） |
| B. type_t 正交位字段（同 trivial） | 不新增 kind，分派表零改动 | `out *T` 与 `*out T` 的位置区分需额外内/外位；与 const/volatile 编码风格漂移 |
| C. PTR kind 加 out 标志 | 仅指针域改动 | `out T` 值类型无宿主；违反"同一语义属性一种编码" |

**理由**：位置区分是本设计核心（外=义务/内=目标状态），包装结构天然承载
嵌套位置；const/volatile 全链路（解析→类型构造→判等→展示）是最短复制路径。

### 2.2 兼容偏序实现：判等严格 + 兼容四向表

**决策**：`type_equal` 对 OUT 包装**严格判等**（OUT(T) ≠ T）；兼容运算
（safe/assign 通道）实现四向偏序：

```
降级门：equal(PTR(OUT(T)), PTR(T)) 之外放行 OUT 剥离——*out T 履行后 → *T
重写门：PTR(T) → PTR(OUT(T))      重写放行（C# out 收已初始化）
单向吸收：OUT(PTR(T)) → PTR(OUT(T)) 吸收放行（整体赋值必消全字段）
拒绝：PTR(OUT(T)) → OUT(PTR(T))、PTR(T) → OUT(PTR(T))
```

**理由**：判等严格保证类型身份（签名匹配不被 out 模糊）；兼容只发生在
赋值/传参的转换槽，与既有 `*T extends *const U ⟺ T extends U` 的递归
单向门同一层落点（防止"值语义子类型放宽经复合递归泄漏"同类事故——
OUT 递归位必须单向）。

### 2.3 check-1 帧内 DFA 状态机

**决策**：`*out` 形参的未履行/已履行状态进 check-1 现有 DFA 帧表（phase_c.c
的 `assigned` 字段同构通道），不入类型编码。状态转移：

- 形参入帧：`out_pending`（未履行态：解引用读 → 报 use-before-init；
  `.*=` 或转传 `*out` 形参 → 转已履行）
- 已履行：读合法、可按降级门传 `*T`
- return 前：`out_pending` 存活 → must-init 报错（all-paths 语义复用
  现有确定性赋值汇合框架：if/else 双分支状态合流取交、循环体出口回
  入口状态、do-while 首轮直落）

**理由**：all-paths 履行判定与现有确定性赋值**同构**——`out_pending`
就是 `assigned=0` 的 out 语义翻版，汇合/循环规则零新设计；帧内状态不入
类型（签名恒定），避免类型系统承载流敏感信息。

### 2.4 签名清除落点：调用表达式类型结果表

**决策**：调用点实参为 TDZ 目标且形参含 OUT 时，check-1 在**调用后消费
序列点**直接清除该目标的 TDZ 登记（帧表 `assigned` 置位/字段 TDZ 位图
清除）。只看签名，零函数体回溯。**实参形态双轨（2026-12-08 裁决）**：
`x.&`（取址通道，重写门放行）与 `#out(x)`（显式委托内建通道，§2.6）。

**理由**：调用表达式的实参交验已在 check-1 完成（签名只读），清除动作是
交验的对称副作用，落点最短；与"静态检查函数调用只交验签名"原则一致。
两通道在检查期同构（同一签名清除落点）不是巧合而是必然——它们的
**擦除像相同**（§2.6：`#out(x)` 擦除后就是 `x.&`），检查期分流、擦除后
汇合，清除落点天然唯一。

### 2.5 N5 产物类型化与特判删除分批

**决策**：N5 合成体签名首参带 OUT 编码（**2026-12-09 裁决勘误**：仅
`$copy$T`/`$copy$<dst>$<src>` 构造系合成体首参带 OUT——`$assign$T`/
`$assign$<dst>$<src>` 首参保持 `*T`：赋值目标已初始化，读改写语义与
"写前禁读"矛盾；`$dispose$T` 首参同理保持 `*T`）；`$tmp$` 退化 var
声明类型**保持 T**（2026-12-09 裁决勘误：TDZ 由 DFA assigned 标志承载，
类型层带 OUT 会使 `$tmp.&` = `*out T`，对合成 self 无放行通道，须扩
判等/四向表——零新通道原则下保持 T 是唯一自洽形态）。**切换批**删除
phase_c.c:455 层1 调用点豁免与 :694-713 前缀豁免表（`$` 前缀 DFA 豁免
保留通用合成名检查 `$f$N`/`$closure$N`，仅删 out 语义承载部分）。

**理由**：特判删除依赖合成产物类型化先行（"分批重写共享组件删除须推迟
到切换批"纪律）；豁免放行的合法用例由类型驱动继续放行是删除的验收
闸门——先加类型、跑绿、再删特判、再跑绿。

### 2.6 #out 内建通道与编译期标注擦除（2026-12-08 裁决）

**决策**：实参位 out 义务的传递采用**双通道**——`x.&`（取址通道，重写门
放行，保留语义纯度：`.&` 始终是纯地址常量）与 **`#out(x)` 显式委托内建**
（与形参侧 `*out T` 对称的语法载体）。

**#out 内建语义**：

- 接受可定位表达式（名字叶 / 成员访问 `#out(a.b)`）；
- 类型产出：x: out T → `*out T` 直通；x: T → `*out T`（重写门语义，
  收已初始化变量，同 C# out）；
- **操作数不算 DFA 读消费**——委托是地址转交非值读取，内建通道天然
  豁免 `.&` 通道的"TDZ 名字消费检查命中"问题（这是引入专用内建的
  编译器友好性动因：零上下文特判即可放行 TDZ 变量直接委托）；
- 调用点识别唯一：`#out` AST 标记即签名清除触发点，无需回溯推断
  实参是否"取址于 TDZ"。

**编译期标注擦除（核心原则）**：`out` 类型修饰与 `#out` 内建都是**编译期
标注**——仅 check-1/phase_c 检查期存活，DFA 检查结束后**擦除完全取消**。
擦除映射（检查后产物零 OUT/零 #out 残留）：

```
OUT(PTR(T)) = out *T  ──擦除──►  PTR(T) = *T
PTR(OUT(T)) = *out T  ──擦除──►  PTR(T) = *T
#out(a)              ──擦除──►  a.&
OUT(T)    (var 声明)  ──擦除──►  T（帧表 assigned 已承载初始化态）
```

**双通道合法性的形式化根基 = 擦除同构**：`out *T` 与 `*out T` 擦除后
都是 `*T`，`#out(a)` 擦除后就是 `a.&`——两通道在运行期**汇合到同一
形态**，差异只在检查期的义务标记。因此编译期可以放心让两通道并存
（静态检查各自严格），运行期零分歧——这是"运行期零变化"硬约束的
**编译期延伸**：不仅运行期行为零变化，检查后的产物（类型表回填/
签名/输出期类型文本）也与无标注版本逐字节一致。

**理由**：`x.&` 单通道方案要求 check_dfa_consume 在 `.&` 通道按
"实参位 × 形参是否 `*out`"做上下文特判（推翻已固化的 TDZ 名字消费
检查），且调用点识别需回溯推断；专用内建让 DFA 豁免、签名清除落点
两者都零特判。保留 `x.&` 通道是因擦除同构保证双轨无运行期分歧，
且短形 `f(x.&)` 的书写成本低于 `f(#out(x))`（双轨并存的裁决依据）。

---

## 3. 数据模型变更

### 3.1 类型 kind 扩展

**新增**（include/engine/interface.h 枚举尾部追加）：

| kind | 包装 | 说明 |
|------|------|------|
| `CLUX_TYPE_OUT` | 1 子类型 | 未初始化态包装；位置决定通道（§2.1 表）；运行期值与 wrapped 同构 |

**vtable 槽位**：判等严格递归（child equal）；clone/assign 视同透明包装
（运行期零语义）；size/align 透传 wrapped。

### 3.2 check-1 帧表扩展

**修改**（src/sema/check1.c / phase_c.c 帧条目）：

| 字段 | 原语义 | 新语义 |
|------|--------|--------|
| `assigned` | int（0=TDZ） | 复用；`*out` 形参入帧时=0（out_pending），履行置位 |
| `field_tdz`（新增） | — | 字段级 TDZ 位图（`out *T` 目标逐字段消除位）；全置位=未消除，全清=升格 `*T` |

### 3.3 诊断新增

| 诊断 | 文案（语义化） |
|------|----------------|
| must-init | `out parameter 'p' must be initialized before return (assign p.* or pass to another *out parameter)` |
| use-before-init | `cannot read *out target before initialization` |
| tdz-to-plain-ptr | `cannot pass address of uninitialized value to *T parameter (expected *out T)` |
| out-const-reassign | `cannot assign to const target after initialization` |
| out-position | `out is not allowed in this position` |

---

## 4. 接口设计变更

### 4.1 新增（engine 内部）

```
type_t* type_out(type_t* wrapped);        /* OUT 包装构造（sema_type_register 通道） */
int      type_is_out(type_t* t);           /* OUT 包装判定（unwrap 助手） */
type_t*  type_out_unwrap(type_t* t);       /* 剥 OUT（降级门用） */
```

### 4.2 修改（sema check-1 内部，非公开 API）

- 实参交验：OUT 偏序四向判定挂入现有 safe/assign 兼容运算；
- 调用后清除：调用表达式 walk 的形参-实参配对点（`x.&` 与 `#out(x)`
  双轨同落点，§2.4）；
- must-init 校验：函数体 walk 的 return 汇合点；
- `#out` 内建：parser 沿 `#` 内建先例解析（`#take`/`#len` 通道），
  check 期产 `*out T` + 操作数 DFA 豁免，擦除趟改写回 `a.&`（§2.6）。

---

## 5. 流程设计

### 5.1 *out 形参帧内生命周期

```mermaid
stateDiagram-v2
    [*] --> out_pending: 形参入帧（assigned=0）
    out_pending --> fulfilled: p.* = v
    out_pending --> fulfilled: 转传 *out 形参（调用点清除）
    out_pending --> 错误: 解引用读（use-before-init）
    out_pending --> 错误: return（must-init）
    fulfilled --> fulfilled: 读合法 / 传 *T（降级门）
    [*] --> 签名清除: 调用方视角——f(x.&) 返回即清 TDZ
```

**流程说明**：

1. `out_pending` 态的任何 `p.*` 读消费（load/member/call receiver）触发
   use-before-init；
2. `.*=` 赋值/转传两动作在语句 walk 中识别并置位；
3. if/else 汇合：两分支状态取交（pending∧fulfilled=pending）；
4. 循环：体出口状态不传播到循环后（可能零次）；do-while 首轮直落；
5. return 汇合点统一校验。

### 5.2 切换批删除次序（特判退休）

```mermaid
flowchart TD
    A[批A: 类型层 OUT kind + 判等] --> B[批B: lexer/parser out 关键字 + 两位置]
    B --> C[批C: check-1 契约 + 帧状态机 + 签名清除]
    C --> D[批D: 四钩子 self 门禁切换 + N5 产物类型化]
    D --> E[批E: phase_c 豁免表删除 + 全量改写收口]
    E --> F{全量绿 + ASAN 零泄漏?}
    F -->|否| D
    F -->|是| G[白皮书/SDD 文档合并]
```

**流程说明**：

1. 批A-C 每批独立测试闭环（类型层单测 → 八用例正/负例）；
2. 批D 是切换批（self 门禁硬切 + N5 类型化，一次提交内完成测试面改写）；
3. 批E 删除以"豁免放行用例由类型驱动继续放行"为前置验收。

---

## 6. 风险与缓解

| 风险 | 可能性 | 影响 | 缓解措施 |
|------|--------|------|----------|
| OUT 递归位被复合类型经 equal 放松泄漏（const 协变同款事故） | 中 | 高 | 判等严格 + 兼容四向表的递归点单向门（§2.2）；负例测试：`*T` 经容器递归进 `out *T` 位拒绝 |
| self 门禁硬切破坏全量测试面（#419 同款大改写） | 高 | 中 | 批D 一次切换 + 测试面同批改写（成熟模式）；错误消息引导迁移 |
| N5 产物类型化后 golden 大面积漂移 | 高 | 中 | golden 同批重生成（synthetic loc 通道不变，仅类型文本变化） |
| OUT 与 existing TDZ 双轨期语义冲突（undefined 起底 vs out T） | 中 | 中 | undefined 起底语义内映射为 OUT 编码（批A），双轨仅存在于 check 层新旧通道 |
| all-paths 履行与早期 return 交互（return 路径不覆盖） | 中 | 中 | 复用现有 DFA 同粒度（提前 return 路径与既有 var 一致），负例固化现状 |
| `out *T` 字段 TDZ 位图与 `...` 嵌入/extends 展开交互 | 低 | 中 | 批C 设计时对齐 5.16.3/5.16.4 展开后字段全集起底位图 |
| OUT/#out 标注渗漏到检查后产物（类型表/签名/golden 残留） | 中 | 高 | 擦除趟（§2.6）作为独立批次验收：检查完成后产物零 OUT/零 #out；unparse/golden 断言无 `out` 文本残留即闸门 |

---

## 7. 待解决问题

- [x] OUT 包装与 `...` 嵌入展开字段序的位图对齐细节（批C 设计输入）——C-1 收口：`field_tdz` 位图承载，`.*=` 履行为唯一消除源；签名清除对复合目标的位图清除经 C-3 勘误③收缩，八用例不含该场景
- [x] `as`/safe_cast 与 OUT 的交互（`*out T as *T` 是否显式降级通道）——实现期结论：as/safe_cast 不与 OUT 交互，显式通道由 `#out` 重写门 + 帧内降级门承担（§2.2 四向表）；as 语义不变，有需求再立项
- [x] TextMate/vscode 插件 out 关键字高亮同步（批B 尾，#415 模式）——B-2 收口：clux.tmLanguage.json 修饰符 pattern 加 out + scripts/highlight-check 断言
- [x] unparse/序列化 golden 中 OUT 类型的规范化文本（批A 定 `out`/`*out` 展示序）——B-1（unparse 两位置）+ C-3（OutArgDualTrackCall round-trip 保形 golden）+ E-0（擦除后零 out 文本残留断言）
- [x] 泛型实例化体内 out 类型的物化传递（批C 冒烟确认，预期走既有类型重放器）——按既有通道零改动定夺：OUT 是普通包装 kind，物化走既有类型重放器透传；泛型×out 组合无专项用例（validation 残余建议项，后续批次补冒烟）

---

## 合并检查清单

- [x] 数据模型变更已添加到 DESIGN.md §3（kind 扩展 + 帧表字段）——2026-12-09 合并：§3.2 补 OUT kind 行 + pc_bind 帧条目（assigned/field_tdz 位图/out_const 时序锁定位）
- [x] 设计决策已添加到 DESIGN.md §4（新增 §4.7 out 指针与 TDZ 类型化）——2026-12-09 合并：§4.7 六决策表 + 帧内生命周期状态机 + 落地批次序
- [x] 流程设计已合并（状态机 + 切换批次序）——含 §2.5.2 源文件表 pass_erase_out.c 行 + phase_c.c 行更新
- [x] mermaid 图表可正常渲染——§4.7.2 stateDiagram 已并入

## 约束

- 运行期零变化是硬约束（exec/VM 零感知）
- 判等严格/兼容单向是硬约束（防递归泄漏）
- 每批独立可验证；特判删除必须最后（依赖 N5 类型化先行）

# US202611280001 Spec 增量设计（sema 归一化管线重排）

> 对照基准：codespec/specs/spec.md（全量基准快照）。
> 核心定位：现有 sema（单遍融合 emit 克隆 + ~10 通道按名文本匹配）当作不存在**完全重写**；
> 归一化管线（S1-S9）为唯一正确权威。一次性替换、无双轨。语言语义不变
> （whitepaper 零变更、conformance 通过）；sema 公开 API（sema_create/walk/
> emit/destroy）签名与 program_t 数据结构不变。
> 完成后需合并到全量 SPEC.md 中。

---

## 编号映射（proposal 旧 P 编号 → 本规格 S 编号）

| S 编号（执行序） | 职责 | proposal 旧编号 | 变化说明 |
|---|---|---|---|
| S1 | comptime 求值/剪枝 | P1 | 不变 |
| S2 | 泛型物化 | P2 | 不变 |
| S3 | 控制流脱糖（defer→闭包+LIFO；foreach→索引 for） | P4 | **前移**：由 check 之后移到 check 之前（用户定夺"脱糖前移"） |
| S4 | check（名字+类型+DFA，完整进检含 defer 合成闭包） | P3 | 改在脱糖后执行，输入为 S3 产物树 |
| S5 | 闭包退化（含 defer 闭包）→ env+callee 全平面形态 | P5 | 不变 |
| S6 | 局部提升 + mangling | P6 | 不变（无退化交互，Scan/per-site 机制不存在） |
| S7 | struct 方法全局化 | P7 | 不变 |
| S8 | 匿名具名化 + RAII dispose/lift/unwind | P8 | 不变 |
| S9 | 纯克隆输出 program_t | P9 | 不变 |

映射助记：仅旧 P3/P4 互换（脱糖前移），其余 S↔P 一一对应。

---

## ADDED Requirements

### 5.10 sema 归一化管线（S1-S9）

#### 5.10.1 业务规则

1. **管线顺序定死**：sema 必须按 S1→S2→…→S9 顺序执行 pass，禁止重排、
   合并或跳过任何 pass；每个 pass 只做本 pass 的单一变换，禁止跨 pass
   感知（按名匹配/放行/绕行机制一律不存在）。
   - **验收条件**：对任意合法源码，诊断与产物只取决于各 pass 按序执行的结果 → 无 pass 间文本匹配/旁路表
   - **验收条件**：新增语义特性的改动只触及对应 pass 与其 golden 测试 → 不需要修改其他 pass

2. **AST-to-AST 树交接**：每个 pass 必须消费旧树、产出一棵新树，旧树在
   新树产出后销毁；克隆必须所有权感知（拥有深克隆/借用浅拷贝），全部
   堆内存经 allocator_t 通道，禁止 memcpy 绕过分配器。
   - **验收条件**：任意 pass 边界处，新树可通过 allocator 追踪完整释放、ASAN 零泄漏 → 无未追踪内存
   - **验收条件**：pass 运行前后各 unparse 一次，输出为该 pass 期望的形态快照 → 形态可被 golden 固化

3. **synth_seq 每 pass 单点取号**：每个 pass 必须在自己的单一取号点分配
   合成名序号；合成名在单次编译单元内全局唯一；同一输入重跑同一 pass
   产出相同合成名（pass 内幂等）。
   - **验收条件**：同一 pass 对同一输入执行两次 → 合成名完全一致（EXPECT_STREC 断言）
   - **验收条件**：出现重名合成名时 pass 快速失败并报内部错误 → 不静默吞并

4. **pass 边界快速失败**：上游 pass 失败时禁止进入下游 pass；pass 边界
   必须校验产物形态契约（见 6.7），违约即快速失败；诊断必须指明失败
   所在的 pass。
   - **验收条件**：S1 出错时 S2-S9 不执行 → 无下游二次错误
   - **验收条件**：S3 产物中仍含 defer/foreach 语法节点 → S4 前边界校验失败，报"pass 形态违约"

5. **S9 纯克隆**：S9 只做最终树 → program_t 的纯克隆输出，零变换；
   program_t 的 decls + strings（intern 去重）结构与下游消费协议不变
   （对应 proposal 2.3 不在范围内条款）。
   - **验收条件**：S9 前后 unparse 输出一致 → S9 无改写行为
   - **验收条件**：现有合法源码编译产物被下游正常消费 → 下游仓库零适配

6. **一次性替换无双轨**：替换点必须整体删除旧融合通道，禁止新旧双轨/
   兼容开关共存。
   - **验收条件**：git grep 旧通道标识（风格克隆十通道/closure.c 兼容层/per-site 表/Scan-A/B/C）→ 零残留
   - **验收条件**：仓库内 sema 实现唯一 → 不存在两套可切换管线

#### 5.10.2 交互流程

```mermaid
sequenceDiagram
    participant CLI
    participant API as sema 公开 API
    participant S1 as S1 comptime
    participant S2 as S2 泛型物化
    participant S3 as S3 控制流脱糖
    participant S4 as S4 check
    participant S5 as S5 闭包退化
    participant S6 as S6 局部提升
    participant S7 as S7 方法全局化
    participant S8 as S8 匿名+RAII
    participant S9 as S9 纯克隆输出
    participant CV as 下游 compiler/VM

    CLI->>API: walk(原树)
    API->>S1: 原树
    S1-->>S2: 新树(旧树销毁)
    S2-->>S3: 新树(无泛型构造)
    S3-->>S4: 新树(defer→闭包带原 loc；foreach→索引 for)
    S4->>S4: 名字/类型/DFA 完整进检
    S4-->>S5: 检查通过的树
    S5-->>S6: 新树(全平面 env+callee)
    S6-->>S7: 新树(局部项已提升 mangled)
    S7-->>S8: 新树(member_call 已全局化)
    S8-->>S9: 新树(匿名已具名+RAII 展开)
    S9-->>CV: program_t(纯克隆)
    Note over S1,S9: 任一 pass 失败 → 立即返回，下游 pass 不执行
```

#### 5.10.3 异常场景

1. **场景：上游 pass 失败级联防护**
   - **触发条件**：某 pass 内部产生诊断或断言失败
   - **系统行为**：立即中止管线返回失败，后续 pass 全部不执行
   - **用户感知**：诊断只含失败 pass 的语义信息，无下游混乱二次错误

2. **场景：pass 形态契约违约**
   - **触发条件**：pass 产物含本 pass 应消除的构造（如 S2 后仍有泛型节点）
   - **系统行为**：边界校验快速失败，报内部一致性错误并命名 pass
   - **用户感知**：内部错误码/消息（实现 bug 类，非用户源码错误）

3. **场景：合成名冲突**
   - **触发条件**：synth_seq 产出重复合成名
   - **系统行为**：快速失败
   - **用户感知**：internal error（编号纪律违约，不可静默）

### 5.11 脱糖前移与 defer 合成闭包全量进检

#### 5.11.1 业务规则

1. **S3 产出 defer 合成闭包**：S3 必须把每个 defer 脱糖为普通
   **func 对象**（clux 中闭包与函数是同一概念——`func` 关键字语言对象；
   无任何"合成体合法化伪装"机制，机制细节以 delta-design 2.5 定稿为准），
   并在所属作用域全部退出点按 LIFO 逆序插入调用；foreach 必须脱糖为
   索引 for（iterable 求值一次；var/裸名两形态）。合成节点必须携带
   原源码 loc。
   - **验收条件**：含 defer 的源码经 S3 后，树中无 DEFER 节点、有带原 loc 的闭包节点 → LIFO 顺序可在 golden 断言
   - **验收条件**：defer 在退出点前抛错/return 的路径 → 闭包仍按逆序被安排调用（语义与现行一致，conformance 固化）

2. **defer 合成闭包全量进检**：S4 必须把 S3 产出的合成闭包当作真实闭包
   节点完整进检（名字解析/类型/DFA 全套），禁止特判跳检或降级检查。
   - **验收条件**：defer 体内类型错误/未定义名/TDZ 违约 → S4 报诊断
   - **验收条件**：诊断位置指向用户源码的 defer 语句行 → 合成节点 loc 透传不丢失

3. **诊断指向用户源码**：S4 的输入已非用户原始形态树（含 S1-S3 产物），
   但全部诊断必须指向用户源码位置。
   - **验收条件**：S1-S3 剪枝/物化/脱糖路径上产生的语义诊断 → loc 落在用户源码行

#### 5.11.2 异常场景

1. **场景：defer 合成闭包检查失败**
   - **触发条件**：defer 体内存在类型不匹配或未定义引用
   - **系统行为**：S4 按普通闭包规则报错，管线中止
   - **用户感知**：错误消息指向源码中 defer 语句，无合成名暴露

### 5.12 残留缺口消解（proposal F-12）

#### 5.12.1 业务规则

1. **同层同名不同种类**：check 必须允许同一块内不同种类的同名声明共存
   （如 struct S 与 func S），引用按种类分派。
   - **验收条件**：同块 `struct S` + `func S` → check 通过且回归测试固化
2. **深块同名提升**：S6 提升必须不依赖名字扫描通道，深块同名再声明与
   引用正确解析（旧 Scan-A 深块缺口在新架构中自然消解）。
   - **验收条件**：嵌套深块同名局部类型/函数提升后 mangled 名互不冲突 → golden 断言
3. **struct 方法体内闭包**：struct 方法体内的闭包条目必须正确进入 S5
   退化与 S6 提升链路（§2.10 遗留）。
   - **验收条件**：方法体内闭包捕获的产物形态完整（env+callee 平面形态）→ 下游可消费

### 5.13 测试与交付（golden 快照 + 每批次次序）

#### 5.13.1 业务规则

1. **每 pass golden 快照**：每个 pass 必须有独立 unparse golden 测试
   （EXPECT_STREC 精确断言输入/输出快照，禁止 loc-text 回退掩盖漏分派）。
   - **验收条件**：破坏产物形态的改动 → 在对应 pass 的 golden 层失败，可二分定位 pass
2. **每批次回归纪律**：管线每 pass 一批交付，每批必须全量 gtest 绿 +
   conformance 通过 + WSL ASAN 零泄漏后才进入下一批。
   - **验收条件**：任一批次收尾三项指标齐备 → 才允许开始下一 pass
3. **产物断言重写**：与旧融合形态绑定的产物文本断言（$closure$/$callee$
   期望等）按新管线形态重写；与产物形态无关的测试（parser/engine/exec/
   CTFE）作为语义不变安全网保持绿。
   - **验收条件**：全部断言面向 S9 产物形态 → 无断言依赖旧融合通道产物

---

## MODIFIED Requirements

### 3.3 编译主链时序

- 时序图整体替换为 5.10.2 的 S1-S9 管线图。← (原为：walk 登记→check→
  emit 融合克隆(~10 通道) 的现状时序图)

### 4.4 可维护性约束

1. "**双 emit 禁令**"整行删除。← (原为：expect_sema_text 单 emit
   （synth_seq 不幂等）；新架构下 pass 内幂等性自然成立，重跑/重复 emit
   不再产生序号漂移)
2. 新增"每 pass 单一变换 + 该 pass golden 快照"纪律（见 5.13）。

### 5.2 语义检查（check）

1. **check 输入与时机**：check 在 S4 执行，输入为 S1-S3 产物树（comptime
   已固化、泛型已物化、defer 已成合成闭包）；defer 闭包全量进检（见
   5.11）；诊断仍指向用户源码。← (原为：check 在用户形态树上做；defer
   脱糖发生在 emit 阶段、以局部函数定义形态参与检查，非闭包形态)
2. **删除逐块预扫描机制**：同名遮蔽处理删除"check 逐块预扫描/
   frame_body_block 标记"通道。← (原为：同层同名提升声明逐块预扫描
   （块 scope），函数体直下声明帧入口登记跳过二次扫描)
   - **验收条件**：现有同名遮蔽测试全部保持绿 → 遮蔽语义不回退

### 5.3 闭包与脱糖

1. **整节重写**：删除"单次 emit 融合克隆（~10 通道）按名文本匹配"描述，
   替换为 S1-S9 逐级归一管线（见 5.10）。← (原为：全部脱糖在单次 emit
   融合克隆内完成；通道间靠名字文本匹配)
2. **闭包退化协议保留**：`$closure$f$N` / `$callee$f$N` / `$env` 首参、
   调用点 `f.$callee(f.&, args)`、自递归 `$env.$callee($env, args)`、
   owner==NULL 属性、bail -2/-3/-4 语义码——全部作为 S5 目标形态保留。
   ← (原为：P3 批次 2 后的退化协议文本；协议本身不变，达成方式从融合
   通道改为 S5 pass)
3. **synth_seq 语义更新**：合成名统一自增 id（synth_seq）从"全局单调、
   walk/emit 共用"改为"每 pass 单点取号、pass 内幂等"（见 5.10.1 规则 3
   与 6.1）。

### 6.1 命名约束（synth_seq 行）

1. "连接消歧"行：`$` 中缀 + 统一自增 id（synth_seq，**每 pass 单点取号**）。
   ← (原为：synth_seq，walk/emit 共用序号流)

---

## REMOVED Requirements

### 5.3（现状形态部分）融合 emit 通道架构

**删除内容**：
- "单遍融合 emit 克隆"架构：walk 原树登记资源表 + emit 一次融合克隆携带
  ~10 正交通道（renames/instants/consts/prunes/anons/methods/closures/
  dispose/lift/unwind）；
- 通道间按名文本匹配感知机制（首条命中/放行/绕行）；
- closure.c 兼容层、Scan-A/B/C 敏感名字域检查、per-site 解析表、check
  逐块预扫描 + frame_body_block 标记。

**删除原因**：通道耦合 O(通道数²) 是三次补丁（synth_seq 双取号/Scan 三件
套/per-site 表）的病根；按"设计目标为唯一权威、完全重写"定夺整体移除。

**迁移路径**：S1-S9 管线一次性替换（无双轨、无兼容开关）；语义安全网 =
conformance + 产物无关测试全绿；产物文本断言按新形态重写（5.13 规则 3）。

---

## 数据约束变更

### ADDED

#### 6.7 管线 pass 边界形态契约

| pass 完成后 | 树必须满足的形态约束 |
|---|---|
| S1 | 无 comptime var/if/foreach 构造（求值已固化） |
| S2 | 无泛型构造（实例已物化并入树） |
| S3 | 无 DEFER/FOREACH 语法节点（defer→带原 loc 闭包、foreach→索引 for） |
| S4 | 树完整通过名字/类型/DFA 检查（含 defer 合成闭包；诊断已产出则管线中止） |
| S5 | 闭包仅存 env+callee 平面形态（`$closure$f$N`/`$callee$f$N`/`$env`） |
| S6 | 模块作用域外无局部类型/函数声明（提升项已 mangled 至模块级） |
| S7 | 无 member_call（已改写为 Type$name 自由函数调用） |
| S8 | 无匿名构造（已具名化）；RAII dispose/lift/unwind 已展开 |
| S9 | program_t 形态与 6.5 下游契约一致（decls + strings intern） |

- **验收条件**：每个边界契约有对应 golden 快照/边界断言 → 违约即快速失败
- **验收条件**：6.5 emit 形态约束（单一函数形态/顶层形态/零合成残留用户
  namespace/strings intern）在 S9 产物上逐条成立 → 下游契约不变

### MODIFIED

#### 6.1（synth_seq 行，同上 MODIFIED 章节，不重复）

---

## 术语变更

### ADDED

**归一化管线**
: sema 的分阶段处理序列 S1-S9，每 pass 把更高一层的语言形态压平到更低一层，
  一次克隆只做一个变换；工作随管线推进越来越归一。

**pass**
: 归一化管线中的一个处理阶段，拥有单一职责、单一取号点、明确的输入/输出
  形态契约（见 6.7）。

### MODIFIED

**风格克隆 / 通道 / per-site 表**
: 标记为历史术语（本 US 落地后从实现中删除；全量 spec 合并时移入历史沿革
  或删除）。← (原为：emit 融合克隆与十通道、per-site 解析表的现行架构定义)

**synth_seq**
: 合成名自增序号，每 pass 单点取号、pass 内幂等。← (原为：合成名自增序号
  （全局单调，walk/emit 共用）)

---

## 合并检查清单

- [ ] ADDED 内容已添加到对应章节（5.10-5.13、6.7、术语）
- [ ] MODIFIED 内容已替换原有内容（3.3 图、4.4、5.2、5.3、6.1、synth_seq 术语）
- [ ] REMOVED 内容已从 SPEC.md 中删除（融合 emit 描述、双 emit 禁令、逐块预扫描）
- [ ] 章节编号已重新整理
- [ ] mermaid 图表可正常渲染

## 约束

- 规格要可验证、无歧义；每条规格均有"触发场景 → 预期行为"验收条件
- 不涉及技术实现细节（pass 内部克隆策略/文件布局归 delta-design）
- 引用 SPEC.md 时标注具体章节

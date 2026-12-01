# US202611280001 Design 增量设计（sema 归一化管线重排）

> 对照基准：codespec/specs/design.md（全量基准）+ 本 US delta-spec.md（行为契约）。
> 定位：现有 sema（单遍融合 emit 克隆 + ~10 通道）完全重写为四段模型管线；
> 一次性切换删除，无双轨。本文档是 AI 实现的唯一权威设计输入。
> 完成后需合并到全量 DESIGN.md 中。
>
> **架构修订（2026-11-28 用户裁决）**：原 S1-S9 线性 pass 链模型推翻。理由：
> check/exec/comptime/物化/装饰器是相互依赖的交织网（exec 执行依赖 engine
> 上下文、check 依赖 exec 做剪枝、comptime 依赖 exec 求值、泛型单态化依赖
> exec 结果），无法拆成孤立线性阶段。修正为四段模型（见 2.1）。

---

## 1. 设计背景

### 1.1 设计目标

1. sema 内部架构整体替换为四段模型管线：语义期（复合交织）→ 归一期
   （线性 per-pass）→ 检查期（结构检查）→ 输出期（纯克隆）。
2. 消除通道耦合：新增语义计算只触及语义期；新增形态归一只触及对应 N pass
   与其 golden 测试（US-01）。
3. 语言语义不变：whitepaper 零变更；产物形态与下游消费协议（program_t、
   6.5 约束）不变。
4. 公开 API 签名不变：`sema_create/walk/emit/has_error/destroy` 原样。
5. **exec 是唯一编译期求值器**：sema 不再有第二套表达式求值器（ctfe.c
   常量直推域废弃）；编译期=运行期语义一致（CTFE 哲学）。

### 1.2 设计约束

1. **用例以设计为准绳**：旧产物文本断言（test_sema*/test_purity 的
   expect_sema_text 期望）全部移除重写，不作兼容约束；产物无关 gtest
   （parser/engine/exec/CTFE）全程保绿，作为语言语义不变的安全网。
2. 内存纪律：全部堆内存经 allocator_t 统一通道；所有权感知 clone 禁 memcpy；
   每批次 WSL ASAN 零泄漏。
3. 阶段边界快速失败；诊断命名失败阶段/pass。
4. 性能/内存峰值与旧实现同数量级。
5. 每批次交付完整可验收（该批 golden 绿 + 产物无关 gtest 绿 + ASAN 零泄漏）。

### 1.3 非目标

- 不改语言语义/语法（whitepaper 零变更）。
- 不动 parser/exec 模块（仅消费既有 API；check 算法沿用属"搬运"非"改造"）。
- 不做新语义功能（captured disposable unwind 等不在范围）。
- 不保留任何兼容开关/双轨（开发期新旧共存仅为切换批之前的脚手架）。

---

## 2. 设计决策

### 2.1 四段模型总架构

**决策**：sema 处理序列划分为四个阶段，阶段间 AST-to-AST 交接；归一期内部
为线性 per-pass 链。

```
原树（parser 产物）
  ↓
Stage A 语义期 —— check-1 & exec-1 复合交织至不动点
  │   comptime var/if/foreach 求值与剪枝、装饰器求值应用、
  │   泛型单态化、值/表达式合法性检查（shadow 演算）
  ↓ 语义固化树（源码形态：defer/闭包未脱糖）
Stage B 归一期 —— N1..N5 纯形态线性 per-pass（无语义计算）
  │   N1 defer→普通 func+defer 栈 LIFO 展开；foreach→索引 for
  │   N2 闭包退化 → env+callee 平面形态
  │   N3 局部提升 + mangling
  │   N4 struct 方法全局化
  │   N5 匿名具名化 + RAII dispose/lift/unwind
  ↓ 归一树
Stage C 检查期 —— check-2 全量结构检查
  │   控制流 / DFA / TDZ / 作用域树遮蔽（含 defer 退化形态全量进检）
  ↓ 检查通过树
Stage D 输出期 —— 纯克隆 → program_t(out_allocator)
```

**方案对比**：

| 方案 | 优点 | 缺点 |
|------|------|------|
| A 四段模型：语义期复合 + 归一期线性 + 检查期 + 输出期（采纳） | 交织网在语义期得到诚实表达；exec 唯一求值器；归一期保留 per-pass golden 可测性；check 拆层职责清晰 | 语义期内部不可 per-pass golden（以整体 golden + 事实断言补偿） |
| B S1-S9 线性 pass 链（原设计，推翻） | 全链 per-pass golden | check-1 演算/物化/exec 交织依赖无法线性化——S1 永远缺少 exec 环境，ctfe.c 直推域就是该缺陷的产物 |
| C 全复合单阶段（一切交织，不设归一期） | 无编排问题 | 形态变换（defer/闭包/提升）无语义依赖却被拖进交织复杂度；失去 golden 可测性 |

**关键定性（用户定夺，2026-11-28）**：
- **check-1**：值与表达式的合法性检查——shadow 类型计算带来的结果（类型
  演算/签名交验/实参推断/类型判等）。在语义期内执行，输入为源码形态固化树。
- **check-2**：宏观的上下文合法性检查——控制流、数据流分析（DFA）、TDZ、
  作用域树遮蔽。在检查期执行，输入为归一期产物树（defer 已成普通 func）。
- **exec-1**：语义期内的编译期执行体。**"exec 中已包含完整的执行逻辑"**——
  exec 函数族（`exec_operand`/`exec_apply_decorator`/`clux_context_invoke`）
  全部以 `clux_context_t *ctx` 为第一参数，语义期持有编译期执行环境即可
  直接复用，无需自建求值器。

**公开 API 映射**（签名不变，内部重接线）：

| API | 新内部实现 |
|-----|-----------|
| sema_walk(program) | pipeline_run 执行 语义期→归一期→检查期；任一阶段产出诊断使 has_error=true 且管线中止 |
| sema_emit() | 错误未清时返回 NULL（同现状）；否则执行输出期纯克隆输出 program_t |
| sema_create/destroy | 不变；child sema 销毁悬空 module_info 陷阱已于 B0 收口 |

### 2.2 语义期（Stage A）：check-1 & exec-1 复合交织

**决策**：语义期是一个复合引擎（单文件组 phase_a），内部两类计算体按需互相
驱动，迭代至不动点收敛。不拆成多个线性 pass——交织依赖是语义本质，强行
线性化会重蹈 ctfe.c 直推域覆辙（为线性 S1 残缺求值器）。

**exec-1（编译期执行体）**：
- 持有**编译期执行环境**（基于 `clux_context_t` 独立实例，与运行期 VM 状态
  隔离）；
- **模块级安装**：模块级声明（名字/类型/函数）按源码序逐条安装进编译期环境
  （等价运行期模块加载的语义子集）——comptime 引用、装饰器表达式、类型
  位置表达式的求值依赖该名字环境；
- **求值**：comptime var 初值、comptime if 条件、comptime foreach 迭代域、
  装饰器表达式——全部走 `exec_operand` 系（任意编译期可计算表达式：函数
  调用/构造/字符串，不再局限数值直推域）；
- **装饰器应用**：走 `exec_apply_decorator` 协议（求值为 func → 以被装饰值
  为唯一实参 `clux_context_invoke` 包装；求值为标记值 → 透传）；
- 执行产出 error → 转 ERROR diag（loc 指向用户源码）→ 语义期立即中止。

**check-1（值/表达式演算）**：
- 算法**搬运**自现 check.c 的 `check_expr`/`check_call_value` 家族（scope
  树 + shadow value 演算，算法零改写）；
- 两种编排：
  a) **交织期服务演算**：泛型调用点实参推断（驱动物化）、装饰器包装签名
     （check_decorator 协议）、类型位置表达式演算——按需触发；
  b) **收敛后全树演算**：不动点收敛后对固化树全量做值/表达式合法性检查
     （普通函数体内表达式、类型标注、调用签名），替代原 S4 的类型检查半部。

**交织机制（工作队列 + 不动点）**：

```
初始化：编译期执行环境 + 空工作队列
loop:
  按源码序扫描工作树，逐条处理语义需求：
    comptime var 定义    → exec-1 求值 → 常量事实入表 → 定义标删
    comptime if/foreach  → exec-1 求条件/迭代域 → 剪枝决策
    装饰器               → exec-1 求值+invoke → decl 改写（标记类消费）
    泛型调用点           → check-1 推断实参 → 物化实例体 →
                           实例拼接进树 + 实例体回灌工作队列
                           （实例内 comptime/装饰器在实例语境再处理）
  本轮无新增事实（无新常量/无新实例/无新决策）→ 收敛
收敛后：固化树深克隆 → check-1 对固化树全树演算 → 交付
```

> 顺序修订（2026-11-30 用户裁决）：check-1 编排在深克隆**之后**、
> 对固化树演算。动因：type_results 按节点指针记录，下游 N2/N3
> （lift/closure 的 sema_get_node_type 查询）按固化树节点指针命中，
> 先克隆后检查使指针天然有效，无需指针重映射。

- **收敛性**：每轮产生新事实（常量/实例）严格递增且有限（源码中可物化组合
  有限，同旧实现的 instance 收敛语义）；实现加轮次上限防御（超限报
  internal error）。
- **工作树**：语义期内部对输入树**原地修改**（剪枝摘除/引用折叠/实例拼接），
  收敛后深克隆产固化树交付、原树销毁——边界保持 AST-to-AST 交接纪律，
  语义期内部不受"只读输入"约束（交织期反复改写，克隆交付无意义）。

**值折叠规则（comptime 引用点）**：
- 值可字面量化（数值/布尔/字符串/元组/构造——构造折叠为 CONSTRUCT 字面量
  形态）→ 引用点替换为字面量节点；
- 不可字面量化（func 值等无字面形态）→ ERROR "comptime value is not
  representable as a literal"（实现期按实际语义域校正）。

**ctfe.c 处置**：常量直推域整体废弃删除（delta-spec REMOVED）——求值全走
exec-1；诊断语义保留（求值失败=用户源码 ERROR）。

### 2.3 归一期（Stage B）：N1..N5 纯形态线性 pass

**决策**：归一期五 pass 线性编排——这些变换全部无 exec 依赖、无类型演算
依赖（纯形态改写），互相之间是真实的线性顺序依赖；per-pass arena 链、
synth_seq 隔离、verify 契约、golden 快照纪律全部在此期成立。

**N1 控制流脱糖（defer = 普通 func 对象）**：

clux 中闭包与函数是同一概念（`func` 关键字语言对象），defer 脱糖直接产出
**普通局部函数**，无需任何"合成体伪装"机制。脱糖后的名字落合成空间
（`$defer$N` 仅为示意，实现自选）：

```
defer |捕获| ...body...
    ↓ N1
func |捕获| $defer$N(): void { ...body... }     ← 原位声明，loc 继承 defer 语句
$defer$N();                                     ← 退出点展开时插入调用
```

defer 栈机制（N1 内部数据结构）：
1. 脱糖时把 func 对象**先放在 defer 语句原位置**，然后将其登记进**当前
   scope 的 defer 栈**（一帧 scope 一栈）。
2. **退出点展开 = 两层循环**：大循环沿 scope parent 链找到跳转边界
   （break/continue→循环边界；return→函数边界；块正常结尾→本帧即边界）；
   小循环逐帧弹出 defer 栈逆序插入调用。LIFO 语义由"栈逆序+帧从内到外"
   自然表达，无需 hoisting。
3. 合成名编号 N：由两层循环统计的 defer 总数确定——展开遍历中计数即取号，
   天然保证函数内唯一（N1 独立计数器纪律的具象落地）。

- foreach → 索引 for：iterable 求值一次 + var/裸名两形态（沿用现行语义，
  golden 固化）。
- N2 闭包退化统一处理 defer func 捕获：非零捕获 → env+callee 退化；零捕获
  → 协议零捕获形态（模块级 env 恒只含 `$callee`）。

**N2..N5**：闭包退化（原 S5 协议不变：`$closure$f$N`/`$callee$f$N`/`$env`
首参、调用点改写、bail -2/-3/-4 语义码保留，达成路径改为结构化判定）→
局部提升+mangling（原 S6）→ 方法全局化（原 S7）→ 匿名具名化+RAII（原 S8）。
各 pass 输入/输出形态契约见 delta-spec 6.7。

### 2.4 检查期（Stage C）：check-2 结构检查

**决策**：check.c 算法的**结构检查半部**搬运输用——作用域树构建 + 顺序
遍历 + DFA/TDZ/控制流；重写的是编排：

1. 输入 = N5 产物树（语义已固化、形态已归一、defer 已是普通 func）；
2. **无物化/无 CTFE/无类型演算**——语义期已定型，检查期纯结构验证+诊断；
3. 删除逐块预扫描/frame_body_block/Scan 放行——同名遮蔽由顺序遍历 + 作用域
   树自然处理（delta-spec 5.2 MODIFIED）；
4. defer func 零特判：N1 产物就是普通局部函数，check-2 只按结构规则检查；
   唯一豁免是 `$` 检查面向**用户源码 loc**（synthetic 标记不触发，用户
   源码 `$` 禁令不变）；
5. 诊断指向用户源码（合成节点携带原源码 loc 透传；delta-spec 5.11.1 规则 3）。

**check-1 与 check-2 的防漏检论证**：值/表达式错误全部在语义期源码形态树上
由 check-1 检出；归一期变换为纯形态改写（变换语义正确性由 golden 固化
+conformance 兜底），不引入新的值语义面；check-2 对归一后形态做结构检查，
两层并集 = 原 S4 检查集。B9a 批端到端集成用例专门验证并集完整性。

### 2.5 per-pass arena 链（归一期 + 输出期）

**决策**：归一期每 pass 拥有独立 arena；pass N 从 arena_{N-1} 读树、产树写
arena_N；pass N 完成且形态校验通过后销毁 arena_{N-1}。内存峰值恒定 2 棵树。
输出期从最终 arena 克隆进 program_t（内存来自 out_allocator），结束后销毁
最终 arena。语义期边界同样走独立 arena（固化树 arena；原树由调用方生命周期
管辖，语义期收敛后销毁）。

- B0 已落地的 pass_arena（登记-逐释）：机制保留；首个产树 pass 批次如需
  bump 切片加速，在 pass_arena 实现内部替换，接口不变（大块经 allocator_t
  通道分配并登记、块内 bump 切片、free 为 no-op——产物树永不逐节点销毁，
  整 arena 批量释放；ASAN 大块级检测）。
- **final arena 槽**：sema 持管线最终树所在 arena 的所有权槽（管线运行结束
  不销毁最终 arena，挂 sema；重复运行先释放旧的；sema_emit 消费后/destroy
  时销毁）——防产树后返回悬空指针。B0 契约"调用返回即链清空"相应修订。

### 2.6 synth_seq：每取号单元独立计数器

**决策**：每个产生合成名的计算单元持独立 synth_seq 从 0 起，单元内单函数
取号；取号单元 = 语义期（一个）、N1..N5（各一个）。跨单元冲突由**名字语义
域隔离**兜底：`$defer$N` 仅 N1 产生、`$closure$f$N`/`$callee$f$N` 仅 N2
产生、N3 mangling（`原名$N`）独立域、语义期合成名（物化实例名等）独立域。

**理由**：golden 序号稳定——上游单元取号量变化不漂移本单元 golden。
**验收映射**：delta-spec 5.10.1 规则 4。

### 2.7 边界校验与快速失败

**决策**：verify.c 实现 delta-spec 6.7 形态契约表——阶段出口与归一期每
pass 完成后做轻量 kind 扫描。违约 = internal error，快速失败并命名阶段/pass。
校验为固定开销 O(树规模)，与 pass 本身同数量级。B0 已落地框架（契约表 +
根形态谓词）不变，表行按四段模型重排。

### 2.8 测试基建（golden 分层）

**决策**：

1. **归一期 per-pass golden**：`golden_pass(N_k, 源码) → EXPECT_STREC
   (unparse(in)) / EXPECT_STREC(unparse(out))`——输入输出双快照、精确断言
   （防 unparse fallback 掩盖漏分派）；测试文件 tests/test_pass_n1.cpp …
   test_pass_n5.cpp，骨架测试独立 tests/test_pipeline.cpp。
2. **语义期整体 golden + 语义事实断言**：语义期为复合体，不设 per-pass
   golden；以整体 golden（源码 → 固化树 unparse 快照，tests/test_phase_a.cpp）
   + 语义事实断言（常量折叠值、物化实例清单、装饰器消费结果、剪枝决策）
   固化行为。
3. **幂等回归**：同一计算单元重跑两次 unparse 一致（synth_seq 纪律的守卫
   测试）。
4. 旧产物断言（test_sema*/test_purity 的 expect_sema_text）在切换批全部
   移除，按新形态全部重写——**以设计为准绳，不移植旧期望**。
5. 产物无关 gtest（parser/engine/exec）+ conformance 语义用例全程保绿。

### 2.9 装饰器求值（语义期完成）

**决策**：装饰器是编译期计算（用户定夺：等价于 comptime 展开的语法糖），
求值与应用在语义期 exec-1 完成——求值走 `exec_operand`（任意编译期表达式），
应用走 `exec_apply_decorator` 协议（func → invoke 包装；标记 → 透传消费）。
泛型按实例计算的装饰器随实例物化在实例语境求值（同在语义期内）。
check-1 保留装饰器表达式的签名演算（包装后类型供名字登记）。
运行期 exec 的 decl 装饰器应用通道在切换批随融合通道一并评估收编。

### 2.10 声明/定义分离与提升废除（语言语义变更，2026-11-29 用户裁决）

**决策**：废除块级提升（exec `exec_stmt_block_hoist` 三 pass + check 块级
预扫描隐式前向可见），语言改为**声明/定义分离 + 严格源码序 + 显式前向
声明**（行为契约 delta-spec 5.14）：

- **var**：`var a: T;` 声明（必须带类型标注，TDZ 未定义态）/ `var a = init;`
  或 `var a: T = init;` 定义（类型可推断）；comptime 变体同；
- **func**：无体 = 前向声明（签名安装）、有体 = 定义，语法零新增；
- **闭包**：前向声明经 `var f: func |捕获表|(): R;` 类型标注表达；捕获
  保持定义点快照（后向捕获废除）；
- **§8.15 地址常量前向引用收窄（2026-11-29 补充裁决）**：模块级 `.&`
  的前向引用同样要求补前向声明——白名单"操作数放宽为任意模块级已声明
  名字"条款废止，改为"源码序在前的已声明/已定义名字"；check 两遍定型
  协议废除（声明先行 → 引用点类型恒已知 → 单遍定型）；互引用指针模式
  改报 undeclared；单语句自引用（`var a: *i32 = a.&;`，须带类型标注，
  C `int *a = &a;` 对应物）名字注册先行维持合法；
- **类型自引用**：struct/union/enum 声明语句内名字壳预注册（非跨语句提升）；
- **类型前向声明（2026-11-29 补充裁决；泛型部分 2026-11-30 修订推翻）**：
  无体类型语句即类型前向声明——`struct B;` / `union U;` /
  `enum E: i32;`（enum 前向声明必须携带底层类型，2026-11-29 定夺）/
  `type A;`。声明注册名字 + 未定局壳的不完整类型（声明后定义前仅指针
  位置可用，值位置报 incomplete type）；声明后无定义由检查期报
  no definition（与无体 func 同构）。
- **泛型不可前向声明（2026-11-30 用户裁决，推翻同日的"定义补完"初版）**：
  前向声明的可消费性依赖实体有运行时地址——func 声明可被调用消费、
  type 声明可被标注消费；泛型模板没有地址，唯一消费方式是实例化而
  实例化必须有体。无体泛型声明（struct/func/interface/type 四通道）
  在 exec 语义层直接报 "generic '%s' cannot be forward declared: a
  generic can only be consumed by instantiation, which requires a
  body"；初版实现的 probe 补完链路（exec_template_completion_probe +
  clux_template_set_ast）已拆除。

**类型递归是前向声明需求的另一半（补充裁决动因）**：递归不只发生在函数
（相互递归 func），更大量发生在类型层——跨语句类型相互递归
（`struct A { b: *B; } struct B { a: *A; }`）与泛型参数化递归类型的
前向使用形态（`struct List[T] { next: *List[T]; }` 的跨语句引用），
无类型前向声明则这些形态在严格源码序下不可表达。与 func 对称的
"无体即声明"让语法零新增（类型无体语句重释为声明）。

**可见性提升与代码生成提升的区分（关键）**：本裁决废除的是**可见性提升**
（名字前向可见的语义效果）；N3 的 mangling 提升（emit 产物 C 形态要求模块
级无嵌套函数）是**代码生成提升**，形态归一必需，保留——语义期已按源码序
定型名字解析，N3 纯形态变换不再影响可见性。旧 sema 把两者混在一个 hoist
表里，新管线天然分离。

**动因**（用户论证）：提升原始动机是无前向声明下表达相互递归；而
comptime if/foreach 不产生作用域（臂拼接升模块级），提升预注册使
`comptime if (a>0) { comptime var a = 1; }` 成为"合法但语义异常"构造；
且 check（不预登记 var）与 exec（pass 1c 预注册）行为分裂早已存在。
撞上泛型→comptime 类型可计算后复杂度爆炸，重审后提升不是好选项。
语义期 phase_a 的源码序工作队列模型与本裁决天然对齐（实现零额外机制）。

**方案对比**：

| 方案 | 优点 | 缺点 |
|------|------|------|
| A 废除提升 + 声明/定义分离 + 显式前向声明（采纳） | 三层（check/exec/comptime）行为统一；comptime 异常构造消灭；语法零新增（var 无初值重释 + func 无体重释）；语义期模型零改动 | 依赖隐式前向引用的既有源码/测试需补声明；whitepaper 需改版（语言未发布，用户授权） |
| B 保留提升 + comptime 交互特判 | 旧源码零改动 | 特判复杂度持续增长；check/exec 分裂不修；泛型物化批次交织面失控 |
| C 保留提升 + comptime if 产生作用域 | 提升语义不动 | 违反 comptime if 拼接语义（臂语句须升模块级）；作用域边界随后与 defer/foreach 再撞 |

**实装编排（L 前置批，先于 T4 泛型物化）**：
1. **parser/lexer**：`var a;`（无类型无初值）解析错误；无体 func 正式
   解析支持（`func g(...): R;`——区分残缺容错节点，签名必需校验）；
   无体类型语句解析支持（`struct B;` / `struct B[T];` /
   `struct Array[N: usize];` / `union U;` / `enum E;` / `type A;`——
   无体 + 可选泛型参数表，区分残缺容错节点）；
2. **exec**：删 `exec_stmt_block_hoist` 整体；块执行严格源码序；无体
   func 语句 = 签名安装；无体类型语句 = 不完整类型注册（名字 + 泛型
   元数/参数壳；定义点补完，签名不一致/重复定义报错；值位置 incomplete
   type 报错）；var 声明 = TDZ 注册（TDZ 机制保留，语义重释
   为声明）；重复定义/签名一致性/首赋值校验报错；union 自引用改声明
   进入时类型壳注册（替代 pass 1a）；
3. **旧 sema/check**：check 块级预扫描的 hoistable 预登记删除（显式
   声明先行）；无体 func/类型声明登记签名；§8.15 两遍定型协议
   （`check_modvar_contains_addr`/`check_modvar_addr_is_ready` 前置
   判定通路）删除，改单遍定型；mangling 提升通道保留（产物
   形态，见上"区分"）；
4. **phase_a（新管线）**：exec-1 对无体 func 声明安装签名、无体类型
   声明安装不完整类型；comptime var 声明形态（登记类型不折叠）与定义
   形态求值分离；编译期 TDZ 检查（声明后定义前引用报错）；
5. **whitepaper**：声明/作用域章节改版（声明定义分离、严格源码序、
   前向声明含类型前向声明形态、块级提升废除；泛型不可前向声明）；
6. **测试面**：依赖隐式前向可见的 test_exec 用例补显式声明；§8.15
   用例改写（`ModuleVarAddrOfForwardReferenceIsAccepted` → 无声明报
   undeclared + 补 `var b: i32;` 声明后通过两形态；
   `ModuleVarAddrOfCyclesStayUntyped` → 互引用指针模式报 undeclared）；
   新增
   5.14 全部验收条件用例（含类型前向声明四条：B 无声明 undeclared /
   声明后通过 / 泛型无体声明报 cannot be forward declared /
   声明无定义报错）；全量绿 +
   ASAN 纪律不变。

**风险与缓解**：

| 风险 | 缓解 |
|------|------|
| 隐式前向可见依赖面摸底不全（测试大面积红） | L 批第一步 grep 摸底块提升行为依赖用例清单，逐类改写非一刀切 |
| union/struct 自引用断裂 | 类型壳注册（声明进入时）先行实装验证，再删 pass 1a |
| 无体语句与 parser 残缺容错节点 AST 同形混淆 | 语义按"块语句位无体 func/类型 = 声明"定界；残缺节点防御报错路径保留 |
| 泛型前向声明误开通用消费通道（实例化缺体崩溃） | 2026-11-30 修订：无体泛型四通道（struct/func/interface/type）语义层直接报错，不做定义补完（消费依赖地址原理见 2.10）；报错文案单测钉死 |
| 声明/定义分离后 old 链与 exec 行为短暂不一致 | L 批内 exec 与旧 sema/check 同步改（旧链自洽保持到 T12 切换） |

### 2.11 不动点内部 id 协议（2026-11-30 用户裁决）

**决策**：类型对象与函数对象是语义期演算的编译期不动点，语义期收尾建立
**不动点表**并树上引用固化为**内部 id**；归一期提升类 pass 孤立移动对象
（改表内展示名，树上 id 叶零改写）；输出期消解 id→最终展示名写回（行为
契约 delta-spec 5.15）。内部 id 与展示名分离：id 是对象身份（解析结果
固化），展示名是产物最终用名。

**动因**（用户论证）：各 pass 虽输入输出都是 AST 树，但实际是带状态重新
walk（shadow 值/作用域 push-pop/var 生死）；`Identifier("i32")` 的解析
"指 type 表中 i32 对象"本是不动点事实，却要每 pass 重建作用域重解析——
id 把"名字→对象"解析固化进树，后续 pass 零语境直查。提升场景（N2 退化/
N3 局部转全局/N4 方法全局化）展示名必变（遮罩/容器去重），id 永不变，
调用点改写问题架构性消失——closure.c 1942 行中 Scan-A/B-C/敏感名扫描/
per-site 表全是"文本名引用税"，id 化后收敛为语义性判定。既有
`$closure$M`/`$callee$M`/`List$i32` 已是 id 化雏形（内部名=展示名合一），
本决策将两者分离。不动点表为单调累积元数据（type_results 先例），非
5.10.1 所禁的流状态；反射未来也消费此表。

**协议设计（三决策均 2026-11-30 用户定夺）**：

| 决策 | 采纳方案 | 理由 |
|------|----------|------|
| id 编码形态 | **混合**：原生/具名类型原名即 id（注册表已唯一，零分配零 mangling）；复合类型 `$t$N` 序号；函数 `$f$N` 序号 | 工程量最小、树可读性最好（大部分位置即真名）；全 mangling 需 30 kind 编码表且嵌套名极长；全序号使树全失自描述 |
| $closure 协议 | **吸收为 id 体系实例**：退化函数 `$f$N`，`$env`/`$callee` 字段协议保留，展示名推迟输出期合成 | N2 是最大受益者；并行保留则函数引用双体系、N3 仍需文本匹配 |
| 批次形态 | **T7a 显式化与 id 挂载合并一批**：TYPE 槽回填即填 id 形态，字面量后缀同批 | 钩子同在 phase_a check-1 收尾、TYPE 槽是最大挂载面；避免显式化 golden 二次校准 |

**实装组件**：

1. **不动点表 `sema_fixpoint_t`**（pipeline_t 内嵌，destroy 全销毁）：
   条目 `{id 字符串（strs 驻留借用）, 对象指针（clux_type_t* /
   clux_function_t* 联合），display_name（可变）}` + id→条目查找。对象
   指针在管线全程稳定（engine 对象由 context 托管，各 pass 共用同一
   context），故值端直存指针；键端 id 字符串树载、克隆天然存活——一并
   替代 type_results 的指针键脆性。类型表与函数表分立（取号各自
   `$t$N`/`$f$N`）。取号单点：phase_a 收尾分配器（纪律同 2.6）。
2. **phase_a 收尾挂载器**：钩子在 check1_run 成功后（固化树已定型，
   type_results 已按固化树指针记录 STMT_VAR/CALL/CONSTRUCT 锚点类型）；
   遍历固化树：TYPE 槽缺失 → `sema_get_node_type` 查类型对象 →
   原名（具名/原生）或新分配 `$t$N` → 建 LITERAL_IDENTIFIER id 叶
   （synthetic loc；pa_ident_leaf 前例）回填；字面量后缀按绑定整数 kind
   拼类型名（旧 §2.8 语义，sema_clone_var_fixup/sema_render_strip_suffix
   为移植源）；函数定义名/CALL callee → `$f$N` 挂接。前向声明壳未 seal
   不挂载（值位置已被 incomplete type 拦截）。
3. **id 叶树载形态**：LITERAL_IDENTIFIER + synthetic loc，文本 = id。
   与用户源码 `$` 名区分沿用 T5 豁免通道：synthetic loc 的 `$` 豁免、
   用户源码 `$` 照报 reserved；check-2 `$ 检查面向用户源码 loc 不触发。
4. **N2 协议修订**：退化条目 = 函数对象孤立移动——表内 display_name
   改写、调用点 id 零改写；Scan-A/B-C/敏感名扫描/per-site 消歧收敛为
   id 直查；嵌套资格判定保留 AST 包含判定（结构化）。`$env` struct
   先行/callee 后随协议形态不变。
5. **N3 协议修订**：局部→全局提升仅定夺 display_name（mangling 消歧），
   树上调用点零改写。
6. **输出期消解器**（pass_output 内）：纯克隆时 id 叶 → display_name
   文本；verify 输出边界加 id 前缀残留扫描（`$t$`/`$f$` 逃逸报形态
   违约）。exec tree-walking 零感知（类型表达式按名现算，id 不进
   program_t）。

**风险与缓解**：

| 风险 | 缓解 |
|------|------|
| 挂载点清单遗漏（新 TYPE 槽形态未固化） | 语义期出口 verify 契约加"可推断位 TYPE 槽非空"扫描；遗漏即快速失败 |
| id 叶与用户 `$` 名歧义 | synthetic loc 通道区分（T5 豁免先例）；verify 输出边界残留扫描兜底 |
| 对象指针稳定性前提被破坏（未来 pass 重建 context） | 不变量写入设计文档：管线全程共用同一 context；违反即架构违约 |
| $closure 吸收后旧 golden 大面积变化 | 预期内：N2 golden 按新形态一次写就（T7a 合并批的动因）；切换批旧断言按新形态重写不移植 |

**实况修订（T7a 实施批落地回写，2026-11-30）**：

1. **函数条目键 = 结构化路径键**（非平坦名）：同名函数嵌套/遮蔽下
   "名字"不唯一，函数表条目键为定义点结构化路径（块帧串联），id 取号
   与查找均按键做；`sema_fixpoint_func_id(fp, key)` 收结构化键。
2. **块帧 `#b` 键空间隔离**：块级嵌套函数的路径键以 `#b` 帧标记串联，
   与用户名空间天然不冲突（`$`/`#` 均为用户不可写出首字符）。
3. **表载体实况 = `clux_sema_t`**（非 pipeline_t 内嵌）：fixpoint 表
   挂 `sema_fixpoint_t *fixpoint`（`sema_get_fixpoint` 取用），与
   mount_arena 同生命周期；pipeline_run 复用同 sema 时表跨 run 持久
   （幂等回归锚点：同键同 id）。
4. **verify 契约收窄**：pass 1 出口契约新增"字面量初值 var 的 TYPE 槽
   非空"扫描（`scan_var_unexplicit`）——裸解析树在 pass 1 边界即被
   拒收；后缀完整性不是 phase_a 不变量（显式类型 var 原样过界）。
5. **无体前向声明壳不挂载**：壳名保持原名（不取号不注册），其 callee
   引用点未命中绑定不改写——树文本自洽，输出期展示名兜底。
6. **挂载文本通道 = sema mount_arena**（对 2.11 组件 3 的实况修订）：
   id 叶/数值后缀文本的 loc.offset 指向文本缓冲，而 pass arena 在
   链交替中被销毁——挂载文本若投 pass 1 arena，pass 2 产树后即成
   悬空指针（实测 \xDD 垃圾输出）。故 sema 增挂 `mount_arena`
   （串号 -1 不占 pass 建/销序，sema 生命周期），phase_a/mount 的
   挂载文本一律投此通道；帧/绑定/键是 pass 内 scratch 无需迁移。

---

## 3. 数据模型变更

### 3.1 新增结构

| 结构 | 定义要点 | 所有权 |
|------|----------|--------|
| pass_ctx_t（保留，语义微调） | arena + synth_seq + engine 借用 | runner 栈上，随 pass 生灭 |
| phase_a_ctx_t | 语义期复合体上下文：编译期执行环境（clux_context_t）+ 工作队列 + 常量表 + 实例表 + 轮次计数 | 语义期生灭 |
| pipeline_t（sema 内部） | 四段编排状态 + arena 链 + final arena 槽 + 不动点表 | sema_t 内嵌，destroy 时全销毁 |
| sema_fixpoint_t | 不动点表（2.11）：id（strs 驻留）→ {对象指针, display_name}，类型/函数两表分立 | pipeline_t 内嵌，随管线销毁 |
| pass_fn | `node_t *(*)(pass_ctx_t *, node_t *)`（归一期/输出期） | 函数指针，静态链 |

### 3.2 修改结构

| 结构 | 变更 | 说明 |
|------|------|------|
| sema_t | 内部：hoist/site/clone_env 等通道字段删除 → pipeline_t | 公开 API 与对外行为不变 |
| location_t | `int synthetic` 来源标记（B0 已落地） | 0=用户源码；1=编译器合成；值拷贝语义天然传播 |
| verify 契约表 | 9 行 → 四段模型行（语义期出口 + N1..N5 + 检查期出口 + 输出期） | B0 框架不变，表行重排 |
| sema_clone_env | 删除 | 十通道容器整体消亡 |

### 3.3 删除结构

ctfe.c 直推域全体（sema_const_t/sema_ctfe_*）；site 表、per-site 解析表、
closure Scan 结构（closure_block_shadows/closure_path_shadowed）、
frame_body_block 标记、bail 语义码中与通道按名匹配相关的部分（bail
-2/-3/-4 的**诊断语义保留**，达成路径改为 N2 内结构化判定）。

---

## 4. 接口设计变更

### 4.1 新增（全为 sema 内部接口）

```c
/* pipeline.h */
node_t *pipeline_run(sema_t *sema, node_t *program);   /* 语义期→归一期→检查期 */
program_t *pipeline_output(sema_t *sema, node_t *final); /* 输出期纯克隆 */

/* 阶段边界校验（B0 已落地框架） */
bool pass_verify(int boundary_id, node_t *tree);  /* false = 形态契约违约 */

/* fixpoint.h（sema 内部，2.11 不动点表） */
/* 类型对象取 id：原生/具名原名直用，复合按固化序分配 $t$N（单点取号） */
const char *sema_fixpoint_type_id(sema_t *, clux_type_t *);
/* 函数对象取 id：$f$N（单点取号） */
const char *sema_fixpoint_func_id(sema_t *, clux_function_t *);
/* id → 展示名（提升类 pass 改写此映射，树上 id 叶零改写） */
void sema_fixpoint_set_display(sema_t *, const char *id, const char *name);
/* 输出期消解：id 叶 → 最终展示名文本（verify 含残留扫描） */
const char *sema_fixpoint_display(const sema_t *, const char *id);
```

### 4.2 不变接口（显式声明）

```c
sema_t *sema_create(engine_t *, allocator_t *out_allocator, ...);
void    sema_walk(sema_t *, node_t *program);
bool    sema_has_error(const sema_t *);
program_t *sema_emit(sema_t *);    /* 错误时 NULL 同现状 */
void    sema_destroy(sema_t *);
```

program_t（decls + strings intern）与下游消费协议零变更。

---

## 5. 流程设计

### 5.1 管线运行时序（walk + emit 内部）

```mermaid
sequenceDiagram
    participant API as sema API
    participant R as pipeline runner
    participant A as 语义期 (check-1 + exec-1)
    participant B as 归一期 N1..N5
    participant C as 检查期 (check-2)
    participant D as 输出期

    API->>R: walk(program)
    R->>A: 原树
    A->>A: 交织循环（求值/剪枝/物化/装饰器）至不动点
    A->>A: check-1 全树演算
    A-->>R: 固化树（失败则诊断已报，立即返回）
    R->>B: N1..N5 逐 pass（每 pass: 产树→verify→销毁上轮 arena）
    B-->>R: 归一树
    R->>C: 结构检查（DFA/TDZ/控制流/遮蔽）
    C-->>R: 通过（失败则诊断已报，立即返回）
    Note over R: 最终树挂 sema final arena 槽
    API->>R: emit()（has_error=false）
    R->>D: final → program_t(out_allocator)
    R->>R: 销毁最终 arena
    R-->>API: program_t
```

### 5.2 批次交付序列（开发期流程）

```mermaid
graph LR
    B0[B0 骨架 已完成] --> A1[A1 语义期地基] --> A2[A2 剪枝+装饰器] --> L[L 语言变更 声明/定义分离+废块级提升] --> A3[A3 泛型物化+不动点] --> A4[A4 check-1 全量] --> N1[N1 脱糖] --> IDX[T7a 显式化+id 固化] --> N2[N2 闭包退化] --> N3[N3 提升] --> N4[N4 方法全局化] --> N5[N5 匿名+RAII] --> C[C 检查期+输出期 端到端] --> X[切换删除收尾]
    style B0 fill:#e8f5e9
    style L fill:#fff3e0
    style X fill:#ffebee
```

- **A1 语义期地基**：exec-1 编译期执行环境 + 模块级安装驱动 + comptime var
  求值迁移（exec 替代 ctfe 直推）+ 固化树产出（AST-to-AST）。
- **A2 剪枝+装饰器**：comptime if/foreach 求值剪枝 + 装饰器求值应用。
- **L 语言变更批（2026-11-29 用户裁决，先于 A3）**：废除块级提升 →
  声明/定义分离 + 严格源码序 + 显式前向声明（delta-spec 5.14 / 本文档
  2.10）。波及 parser/exec/旧 sema-check/phase_a/whitepaper/测试面；
  完成后泛型物化（A3）在干净语义上实装。
- **A3 泛型物化**：调用点推断驱动物化 + 实例体回灌 + 不动点循环。
- **A4 check-1 全量**：check_expr/check_call_value 家族搬运 + 全树值/表达式
  检查 + 装饰器签名演算。
- **N1..N5**：归一期各批（原 S3/S5-S8 设计平移）。
- **T7a 显式化+id 固化批（2026-11-30 用户裁决，插在 N1 与 N2 之间）**：
  显式化回填与不动点 id 挂载**合并一批**（钩子同在 phase_a check-1 收尾，
  TYPE 槽是最大挂载面，避免 golden 二次校准）：不动点表基建 + TYPE 槽
  回填 id 叶 + 字面量后缀补齐 + 函数 id 挂接 + 语义期出口 verify 扩
  （可推断位 TYPE 槽非空 + 后缀完整性）（delta-spec 5.15 / 本文档 2.11）。
  N2/N3/N4 的协议（调用点零改写）以此为前提。
- **C 检查期+输出期**：check-2 结构检查半部搬运 + 输出期纯克隆 + 端到端
  集成 golden（check-1∪check-2 = 原检查集的并集验证）。
- **切换删除批**：sema_walk/emit 内部指向管线；旧产物断言全部移除重写；删
  clone.c 十通道/closure.c 兼容层/Scan-A/B-C/per-site 表/逐块预扫描/ctfe.c；
  grep 零残留；全量绿 + WSL ASAN 收尾。

每批完成标志：该批 golden 绿 + 产物无关 gtest 绿 + WSL ASAN 零泄漏。

---

## 6. 风险与缓解

| 风险 | 可能性 | 影响 | 缓解措施 |
|------|--------|------|----------|
| 语义期交织不终止（物化组合爆炸/循环实例引用） | 中 | 高 | 事实集合单调有上界的论证 + 轮次上限防御（超限 internal error）；同旧实例收敛语义 |
| 编译期执行环境与运行期 VM 状态隔离不净（安装态泄漏到运行期） | 中 | 高 | 编译期独立 clux_context 实例；切换批端到端断言运行期行为不变 |
| check-1/check-2 拆分漏检（两层并集 < 原 S4 检查集） | 中 | 高 | 两层职责表逐条映射原检查项；C 批端到端用例验证并集完整性；conformance 兜底 |
| 语义期产物不可 per-pass golden，交织回归漏检 | 中 | 中 | 整体 golden + 语义事实断言细化（常量/实例/剪枝/装饰器四类各有专项） |
| exec 复用的隐含假设（运行期副作用/IO 语义）在编译期不成立 | 中 | 中 | 编译期执行限定语义计算子集（求值/装饰器/物化）；A1 批摸清 exec 函数族的副作用清单，发现冲突向用户提出 |
| N1 退出点插入遗漏路径（break/continue/error） | 中 | 高 | 沿用现行 defer 脱糖 exit-point 算法经验；conformance defer 用例 + 专项 golden 覆盖全退出路径 |
| 归一期搬运引入回归 | 中 | 高 | 搬运而非改写；同名遮蔽既有用例保留（语义与形态无关） |
| per-pass arena 链内存峰值超旧实现 | 低 | 中 | 峰值恒 2 树；语义期原地改写+克隆交付不放大 |

---

## 7. 待解决问题

- [x] 合成 loc 编码——已定夺（2026-11-28）：location_t 加 `int synthetic`（B0 已落地）
- [x] S1-S9 线性模型 → 四段模型——已定夺（2026-11-28，本修订）：语义期复合交织 + 归一期线性 + 检查期 + 输出期
- [x] 装饰器求值落点——已定夺（2026-11-28，用户裁决）：装饰器属编译期计算（等价 comptime 展开的语法糖），语义期 exec-1 完成，exec 为唯一求值器
- [x] check-1/check-2 分界——已定夺（2026-11-28，用户裁决）：check-1=值/表达式合法性（shadow 类型计算）；check-2=宏观上下文合法性（控制流/DFA/TDZ）
- [x] 值折叠规则细节——已定夺（2026-11-29，T3 实现期验证）：可字面量化域 =
      I8..ISIZE/U8..USIZE/F32/F64/BOOL/STR（整数按类型宽度读出+
      类型名后缀、浮点 %.17g 补小数点、STR 带引号+常见转义）；其余
      （struct 构造值/func 值等）报 "cannot fold comptime constant
      '%s' to a literal"。func 值经装饰器通道消费不触发折叠（材质化
      为 CALL 节点留待 check 期解析）；引用 func 值的 comptime var
      折叠点新旧模型均报错（仅文案差异，语义等价）。
      T3 顺带实现期校正三项：①comptime if 条件真值域 = BOOL（按布尔）
      /INT（magnitude≠0）/FLOAT（≠0.0），其余报 "comptime if
      condition is not a compile-time bool, int, or float value"；
      ②装饰器局部可见性窄化：局部函数作装饰器在 exec-1（仅模块作用域）
      报 undeclared——「装饰器属编译期计算」裁决的推论；③TDZ（=
      undefined）/无初值 var：装饰器不求值不包装、节点静默消费（同旧
      exec 跳过语义）。type 级声明装饰器（func/type/struct）本批不动
      树（运行期 exec 安装天然包装），T12 切换批收编评估（2.9 沿用）。
- [x] exec 函数族的编译期副作用清单（IO/全局态）——已定夺（2026-11-30，
      T4/T5 复验收口）：exec-1 仅经 exec_node 安装 7 类声明 +
      exec_operand 求值表达式/装饰器/条件，模块级普通 var 不安装，无 IO
      通道触达；T4 新增触达仅两类（泛型实参 exec_operand 类型值演算 +
      物化体经 exec_node 安装，仍在 7 类声明通道内），T5 未再扩大——
      副作用冲突面未扩大，无冲突。T5 顺带落定两条豁免通道：①装饰器
      材质化 CALL 打 synthetic loc，check-1 modvar 编译期可知性校验对
      synthetic CALL 放行（实参递归校验），用户源码 CALL（真实 loc）
      照拒 §8.15；②物化实例名 $ 豁免改判 synthetic loc（旧 instance_bodies
      表在新管线恒空失效），用户源码 $ 名（lexer 允许 $ 作标识符后续
      字符）照报 reserved。
- [x] 块级提升 vs comptime 可计算性冲突——已定夺（2026-11-29，用户裁决，
      本修订）：废除块级提升，改为声明/定义分离 + 严格源码序 + 显式前向
      声明（var 无初值=声明必须带类型 / func 无体=声明 / 闭包经 var 类型
      标注声明 / 类型声明内自引用壳注册保留 / 无体类型语句 + 泛型参数 =
      类型前向声明 `struct B[T];`）；语言未正式发布授权
      whitepaper 变更；实装排 L 前置批（先于 A3 泛型物化）。
      动因：comptime if 不产生作用域，提升使"条件读 undefined"成为合法
      异常构造；check/exec 对 var 前向引用行为分裂早已存在。语义期
      phase_a 源码序模型与裁决天然对齐
- [x] 不动点内部 id 协议——已定夺（2026-11-30，用户裁决，本修订）：混合
      编码（原生/具名类型原名即 id + 复合 `$t$N` + 函数 `$f$N`，单点取号）；
      `$closure`/`$callee` 协议吸收为 id 体系实例（`$env` 形态保留，展示名
      推迟输出期合成）；T7a 显式化与 id 挂载合并一批（TYPE 槽回填即填 id）；
      与 5.10.1 的界定——id 是对象身份固化（引用解析结果），非按名行为匹配；
      不动点表随管线销毁，输出期消解写回展示名，program_t/exec 零感知
      （行为契约 delta-spec 5.15 / 本文档 2.11）
- [ ] B9b 断言重写分文件策略——已定夺（per-pass golden 各一文件 + 语义期整体 golden 独立文件）
- [ ] docs/sema-design.md 按四段模型全面改版——收尾批

---

## 合并检查清单

- [x] 设计决策已合并到 DESIGN.md（sema 模块重写为四段模型设计）——2026-12-01 合并入 codespec/specs/design.md（§1.2/§1.3/§2.5/§4.1/§4.5）
- [x] 数据模型变更已合并（phase_a_ctx_t 新增；clone_env/ctfe 删除）
- [x] 流程设计图已更新（架构图与主链时序）
- [x] 术语与 delta-spec 变更一致（四段模型/check-1/check-2/exec-1 归一；
      通道等历史术语退役）
- [x] 风险与缓解纳入实现批次检查表

## 约束

- 设计与 DESIGN.md 架构风格一致（分层流水线、快速失败、统一内存通道）
- 每个决策说明理由并与 delta-spec 行为契约可追溯
- 与现有系统兼容性：公开 API/program_t/下游协议零变更

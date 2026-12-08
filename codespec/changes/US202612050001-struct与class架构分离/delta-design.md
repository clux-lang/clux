# US202612050001 Design 增量设计：struct 与 class 架构分离

> 本文档描述对 DESIGN.md 的增量变更。
> 完成后需合并到全量 DESIGN.md 中。

---

## 1. 设计背景

### 1.1 设计目标

将 struct 兼职「记录」与「类」的双职责拆开：struct 纯化为数据记录
（鸭子互赋 + 平凡性生命周期），新增 class 承载不变式与行为（类型身份制 +
四钩子 + extends + pub 封装），从架构上消除鸭子 safe_cast 与生命周期
钩子的四条绕过缺口（堵漏方案只能复发）。对应 proposal F-01~F-10 与
delta-spec §5.16。

### 1.2 设计约束

1. class 维持值语义与既有序列化/内存布局（memcpy 通道照走，N5
   RAII/unwind 零波及），不引入运行期类型标志/虚表/引用语义。
2. 平凡性是编译期类型元数据——零运行期标志、值布局不变。
3. 无兼容层硬切：无存量外部代码，全量测试改写（先加后删分批，见 §2.8）。
4. 遵循既有工程纪律：type kind 枚举尾部追加不打断既有序号；「运行期机制
   降级为编译期 AST 糖」（合成钩子/构造改写均为 AST 形态产物）；每批全绿 +
   WSL ASAN 零泄漏。
5. 下游 compiler/VM 协议（program_t/字节码）变更须覆盖六层同步
   （实现/定义/测试/示例/文档/外部插件），grep 旧名零残留。

### 1.3 非目标

- 引用语义/GC/虚表/运行期多态（proposal §2.3 明确排除）。
- protected 可见性。
- struct 运算符重载。
- 泛型机制深度重构（仅适配性修改）。

---

## 2. 设计决策

### 2.1 class 引擎类型表示——新增 CLUX_TYPE_CLASS kind

**决策**：`clux_type_kind_t` 尾部追加 `CLUX_TYPE_CLASS`，class 独立
vtable（新文件 `src/engine/class.c`），**不绑 safe_cast 槽位**。

**方案对比**：

| 方案 | 优点 | 缺点 |
|------|------|------|
| 新增 kind（采纳） | 鸭子域收窄零特判（safe_cast 无槽=天然退出）；struct 纯化删三表与 class 建三表互不牵连；判 kind 处显式分支清晰 | 判等/兼容/assign 分派点需逐一加 CLASS 分支 |
| 复用 STRUCT + is_class 字段 | 布局/field 通道零改动 | safe_cast 入口须特判拒绝；「struct 删三表」与「class 要三表」在同一 vtable 上自相矛盾 |

**理由**：
- 类型身份制语义（class 退出鸭子判定）与 kind 身份天然同构——类型系统
  不变量由数据表示直接承载，而非靠检查点兜底。
- 三表（attributes/methods/subtypes）数据结构与管理代码从 struct.c
  迁移复用到 class.c（宿主换 class，结构不动）；struct.c 删除三表后
  struct_safe_cast 只看字段表。
- class 布局规则与 struct 一致（字段顺序拼接），vtable 的 field/deref/
  assign 槽位逻辑可共享（复用 struct 实现函数）。

### 2.2 平凡性——类型构造期急切推导

**决策**：type_t 新增正交字段 `trivial`（三态枚举，默认 UNKNOWN 仅
存在于推导中间态）；**seal/类型构造完成时立即递归推导并固化**。

**方案对比**：

| 方案 | 优点 | 缺点 |
|------|------|------|
| 急切推导（采纳） | 查询零递归零缓存失效问题；推导错误在类型构造点集中暴露 | 推导时机须在成员布局定型之后 |
| 惰性推导+缓存 | 字段后加不改推导 | 递归类型需 coinduction 栈（#374 方案）；缓存失效时序复杂 |

**理由**：
- 值形态互递归（`class A { var b: B; }` + `class B { var a: A; }`）
  在布局/size 计算时必然撞环报错（无限大小）——急切推导排在布局定型
  之后天然无环：能推导的类型的成员图必是 DAG（自引用只能经 `*A`，
  指针平凡）。
- 推导规则：class ⟹ 非平凡；`[N]T`/`?T`/tuple/tag union 按成员
  （变体）聚合——任一成员/变体非平凡 → 整体非平凡；cunion 因
  §5.16.4-5 禁 class 值形态而恒可判；指针/标量/slice 平凡。
  （2026-12-05 裁决修订：tag union 放开 class 值形态成员——判别信息
  使 dispose/copy 可按活跃 tag 于 is 判定链内派发变体钩子，正确性有解；
  N5 synth 对 tag union 已是逐 disposable variant is 判定链，基建已存在。）
- 检查点消费方：N5 RAII 展开（dispose/copy 谓词分流）、assign 通道
  （memcpy vs 递归）、check 构造完备性——全部编译期读 `trivial` 字段。

### 2.3 四钩子默认合成——sema 期 AST 合成

**决策**：class 声明处理语义期，无显式钩子则在固化树上**合成钩子函数
AST 节点**（逐字段递归体），与用户显式定义的钩子同形态。

**方案对比**：

| 方案 | 优点 | 缺点 |
|------|------|------|
| AST 合成（采纳） | 下游 exec/N5/VM 全链零新机制（合成体=普通函数）；「运行期机制降级为编译期 AST 糖」纪律延续；VM（另仓库）零派发实现 | 固化树 AST 膨胀 |
| exec/VM 内建派发 | 不膨胀 AST | exec 与 VM 双实现派发协议（跨仓库）；「钩子显式/合成」状态须进协议 |

**理由**：
- 合成体对全非 class 字段的行为等价优化 = 合成体本身退化为
  memcpy 调用/空体（语义在源头消除而非靠执行期识别）。
- 合成 `__init__`（默认构造）= 全字段按声明序作参数 + 逐字段赋值；
  合成 `__init_copy__`/`__assign__`/`__dispose__` = 逐字段递归
  （class 字段经其钩子，平凡区段合并 memcpy 块可由编译期平凡性信息
  在合成时直接折算）。
- 合成面仅字段（FIELD 形态成员，2026-12-05 字段/属性语法二分裁决）：
  属性（STMT_VAR 成员——`var x: T = init` 类型命名空间全局值，必须有
  初始化器）与方法不入实例布局、不入四钩子合成签名与合成体。
- 显式钩子存在则对应合成体不生成（一一定覆盖）。

### 2.4 extends——语义期 AST 展开

**决策**：extends 编译期成员迁移在**语义期**（phase_a 工作树原地修改
通道）展开——父类成员 AST 节点拼接进子类声明头部，产出只剩扩展后的
大类，N1..N5/输出期/exec 全链零感知。

**理由**：
- 语义期原地改写是既有模式（泛型实例拼接/剪枝同通道）。
- 展开规则：`class B extends A`（A 亦是 extends 链则先展开 A）→ A 的
  字段/子类型/属性前置拼接 + 方法并入（同名方法子类覆盖合法，后写者
  胜），同名属性遮罩合法（类型可不同——类型命名空间全局值重写不触
  布局，2026-12-05 裁决），同名字段/子类型报布局冲突诊断。
- 仅 `class extends class`——parser 产 `extends` 槽 AST，语义期检查
  宾语身份，struct extends / extends struct 报错。
- 无运行期父子概念：展开后树上不存在继承链信息。

### 2.5 位置构造协议——语义期改写为 `__init__` 调用

**决策**：class 位置式构造 `.C{1,2}` 在语义期改写为 `C.__init__(dst,
1, 2)` 调用形态（实参→形参→字段），构造协议错误（缺参/多参/类型不符）
在改写时诊断；具名字段构造 `.C{.x=1}` 解析层即报语法错（class 构造
槽 parser 只收位置形态）。

**理由**：
- 与四钩子合成同层同批——统一构造协议只存在于语义期，N1..N5 只见
  改写后的调用，零新增 pass。
- 合成默认构造兜底：无显式 `__init__` 的 class 自动获得全字段参数
  签名的合成构造，位置构造始终绑定成功（除非显式 `__init__` 签名
  不符）。
- struct 不受影响：保留字段构造两形态（具名/位置），无构造函数概念。

### 2.6 构造源形态二分——N5 铺平协议收窄

**决策**：**匿名构造 `.{...}` 不再铺平到位**——批F-3 四槽到位构造与
#403/#404 嵌套构造外部铺平的**匿名源路径删除**，匿名源回归 N5 匿名
具名化通道（临时物化 → `__init_copy__` 复制 → `__dispose__` 临时析构
三连）；**显式类型化 `.T{...}` 维持到位构造**（仅 `__init__` 一次，
无临时无 copy）。

**理由**：
- 判据是语法形态（匿名 vs 显式类型化），语义期树上即可区分
  （CONSTRUCT 节点有类型叶/无类型叶），N5 按此分流。
- 平凡复合铺平与否无观察差异（无钩子），实现层自由——但统一按形态
  分流可少一条平凡性分支。
- N5 现有匿名具名化通道（pass_n5_anon_raii.c）正是临时三连的实现
  骨架；修订 = 删铺平路径而非新增机制。
- **回归预警**：批F-3/#403/#404 的 golden 断言（test_sema_check/
  test_pass_n5 等）在非平凡场景下钩子序列变化（多出 `__init_copy__`
  + `__dispose__`），须逐条重写。

### 2.7 可见性——命中后报 private，仅诊断层

**决策**：
1. **诊断语义**：私有成员类外可 lookup 命中，访问时报 private 可见性
   诊断（指明成员名与宿主类型，不假装 not found）。
2. **产物处置**：可见性是编译期诊断层概念——固化树/program_t 保留
   全部成员（含私有），不做输出期过滤；下游 VM 无可见性概念，零协议
   变更；跨模块访问经同一诊断通道（sema 对导入模块的 class 同样按
   pub 判定）。

**理由**：
- 诊断信息量优先（用户拼错 pub 时提示「x 是私有的」远比「未知成员」
  可操作）。
- 输出期过滤的收益仅是防御性遮蔽，代价是 program_t 形态变更 + 下游
   VM 跨仓库协议同步 + 多 program_t 一致性问题——收益远不抵成本。
- 实现落点：sema check 通道 member access/get_member 处带访问上下文
  （当前是否在本类型体内，含 extends 迁移后同属大类的成员）判定；
  parser 产节点 `pub` 标志；`pub` 于 struct 成员、struct 无可见性概念
  → 报错。

### 2.8 硬切实施切分——先加后删分批

**决策**：四个可独立全绿的批次（对应里程碑 M1-M4 的实施化）：

| 批次 | 内容 | 全绿基线 |
|------|------|----------|
| 批1（加） | lexer/parser `class`/`extends`/`pub` + AST + unparse + 插件高亮；engine `CLUX_TYPE_CLASS` + vtable + 三表迁移复用（struct 三表暂留共存）；平凡性推导；sema 钩子合成 + extends 展开 + 构造改写 + 可见性诊断 + N5 铺平收窄 | class 全链测试新增，存量全绿 |
| 批2（迁） | 全量测试硬切改写——带方法/钩子/子类型的 struct 用例改 `class` + 按需补 `pub`；批F-3/#403/#404 非平凡 golden 重写 | 改写面全绿 |
| 批3（删） | struct 三表能力删除 + struct 成员域收窄诊断（func/attr/subtype 报错）+ interface 门禁 class 专用 + cunion 禁 class 值形态检查 + 魔法方法宿主门禁（struct 声明报错）+ FFI 声明层非平凡门禁（#424：cfunc/extern 签名 trivial 检查 + `*void` 通道） | 删除后全绿 |
| 批4（文） | 白皮书 03-declarations/§3.15/魔法方法/interface 章节回写 + spec/design 全量合并 + vscode 插件关键字定稿 | 文档收口 |

**理由**：
- 单批一刀切（class 落地+struct 删除+全量测试改写同批）改动面覆盖
  engine/sema/exec/全部测试，中途不可验证，违背每阶段全绿纪律。
- 先加后删的中间态双轨期（struct 三表与 class 共存）只在批1-批2 存在，
  批3 后消失，不构成兼容层承诺。

### 2.9 class 方法全局化——class 退化为 struct + 方法（批 3 前移，2026-12-07 裁决）

**决策**：class 不直接照搬 struct 的方法提升协议，而是**退化为
struct + 方法**——方法携带内部 id（`$f$N`）与命名空间容器名（类名限定
键 `"C.m"`），模块内天然不重复。五点改造：

1. **mount 帧化**（mount.c）：`STMT_CLASS` 与 `STMT_STRUCT` 同款帧
   （prefix=类名），方法键 `"C.m"` 跨类不撞 id；名叶换 `$f$N`；无体
   前向声明壳不挂载。批 1 的黑盒（体内零挂载）解除。
2. **member_call 固化门禁双宿主**（mnt_fix_member_call）：接收者
   unwrap 后按 kind 分派——STRUCT 走 `clux_struct_is_method`、CLASS
   走 `clux_class_is_method`；命中即固化 `c.m(args)` →
   `方法$fid(self, args)`（值接收者包 `.&` 后缀 binary）。
3. **N2 条目化豁免**（pass_n2_closure.c）：STMT_FUNC 豁免条件从
   `parent != STRUCT_MEMBERS` 扩为 `pk != STRUCT_MEMBERS &&
   pk != CLASS_MEMBER`——class 方法经 CLASS_MEMBER 包装不被条目化
   （条目化会合成裸名 callee 提升顶层，同名钩子跨类必撞 phase_c dup）。
4. **N4 解壳搬运**（pass_n4_method.c）：收集循环 switch 宿主 kind——
   STMT_STRUCT 直挂 STMT_FUNC / STMT_CLASS 经 CLASS_MEMBER 解壳
   （item->stmt=内层方法、摘除槽=包装位 idx；装饰器/PUB 随壳丢弃，
   唯一性由 `$f$N` 承载）。display 定夺 `C$m` 按键末段通用产零改。
5. **phase_c**：到达模块顶层的 class 方法走既有 dup/name 通道零特判。

**理由**：批 2 #421 前移半边落成后，两 class 同名四钩子在 N2 被误条目
化 → 合成裸名 callee 提升模块顶层 → phase_c dup 撞名报错。临时豁免
补丁被否决（用户裁决：不打零时补丁）；class 方法本就该与 struct 方法
同走「N4 全局化 + fixpoint id」通道，键带类名限定即天然唯一。

**测试纪律**：`$` 首字符不可再解析（lexer 禁 `$` 首字符），含 `$f$N`
的 golden 一律 `golden_pass(..., 1, false)`（roundtrip=false，沿用
test_fixpoint.cpp 先例）。`$f$N` 取号序：mount 先序遍历 PROGRAM，
用户方法（声明序）先于合成四钩子（__init__→__init_copy__→__assign__
→__dispose__）。

### 2.10 class 成员平铺——退化第一步：内部类型 + 属性全局化（2026-12-07 裁决）

**决策**：class 退化分两步——**第一步**先把 class 体内内部类型
（STMT_TYPE，含右值为 struct/enum/interface 形态）与属性（STMT_VAR，
var 静态成员）平铺展开到模块级；**第二步**再做 class → struct + 方法
（§2.9 已落地）。用户裁决：属性与内部类型一起平铺；**落点 = phase_a
语义期变换家族新增 ②e**（②d 之后、check-1 之前，2026-12-07 落点
修正：check-1 先于 N4，平铺放 N4 时 check-1 对类内 STMT_TYPE 已报
unknown type，不可行）。

**动机（顺序是正确性条件而非风格偏好）**：

1. §2.9 方法全局化后方法体在模块作用域解析名字，裸名内部类型解析
   不到 class 帧——类型必须先平铺且引用先改写，方法搬出前后名字定位
   才不变；
2. 现状 class 体内 STMT_TYPE 是**死路**：parser 收（`type T = struct
   {...}` 仅 is_class），check_build_class/install_methods 与
   exec_stmt_class 均 skip，engine subtype 表有查询
   （clux_class_find_subtype）无生产——补原位消费通道在方法全局化后
   注定要拆，平铺是唯一自洽路；
3. 平铺后 class 壳纯化为 FIELD + EMBED（+合成钩子方法随 §2.9 搬运），
   逐步对齐 struct 字段表形态；
4. **②e 落点的红利**：平铺+改名+引用改写完成后，check-1（模块级
   type/var 声明既有分派）、mount（`$` 合成名 mnt_is_plain_name 跳过
   挂载、类型位置零改写）、N4 方法趟、phase_c（合成名 dup 检查）
   **全部零特判**。

**平铺协议（②e，phase_a_semantic 期）**：

1. **物理搬移**：遍历 PROGRAM 直系 STMT_CLASS，收集 CLASS_MEMBER
   包装内 STMT_TYPE/STMT_VAR（同 owner idx 升序 → 倒序 erase），
   原位插到宿主 class 语句之后（保声明序；类型先于引用它的属性、
   类内声明先于模块级后续引用）。装饰器随 stmt 自身（STMT_TYPE/
   STMT_VAR 节点自带装饰器槽）搬走；CLASS_MEMBER 的 pub/PUB 槽随壳
   丢弃（模块级无类内可见性语义）。
2. **命名**：类型/属性不走 fixpoint `$f$N`（函数 id 域）；复用 `$`
   中缀合成规范——`C$T` / `C$x`（与 N3 局部提升 mangling、方法
   display `C$m` 同族，写进名字叶经 pa_ident_leaf 同协议投
   mount_arena）。用户名不含 `$`，两 class 同名 `T` →
   `A$T`/`B$T` 天然不撞 phase_c dup 检查；撞模块既有名走
   pass_synth_name 计数 mangling（`C$T$N`）。
3. **引用改写**（②e 树上就地，非 mount 帧）：以 class 为域收集
   「类内可见名 → 合成名」映射，遍历类体内全部子树（方法体/钩子体/
   字段类型/属性初始化器）——类型位置与值位置的裸名叶命中映射即
   换合成名叶；类外模块域 `C.T`/`C::T`/`C.x`/`C::x` 限定形态
   （左叶为本模块 class 名、右叶命中映射）改写为裸合成名。extends
   （②c 先行）迁入的成员随本类平铺改名，遮罩语义由名字改写承载
   （A$x/B$x 各自独立）。
4. **属性消费面修正**：check_build_class 停止把 STMT_VAR 收进字段表
   （原「FIELD/STMT_VAR 两形态」与 exec_stmt_class「属性随三表通道
   不参与字段表」的现存不一致随平铺消解——平铺后 class body 无
   STMT_VAR，仅 FIELD 走字段表；三表 attribute/subtype 表随平铺批
   退役）。属性初始化器平铺后开始受模块级 var 编译期可知性校验
   （C 规范，#292）——静态成员初始化器语义上本就该编译期可知。
5. **golden 纪律**：`C$T` 含 `$` 不可 roundtrip，沿用
   `golden_pass(..., roundtrip=false)`。

---

## 3. 数据模型变更

（本设计无数据库表；以下为类型系统/AST 数据结构变更。）

### 3.1 新增/修改结构

| 结构 | 变更 | 说明 |
|------|------|------|
| `clux_type_kind_t` | 新增 `CLUX_TYPE_CLASS`（尾部追加） | class 类型身份；独立 vtable |
| `type_t` | 新增正交字段 `trivial`（三态） | 平凡性编译期元数据；seal 时急切推导固化；零运行期标志 |
| class meta | 新增：attributes/methods/subtypes 三表 + 钩子显式/合成标记表 | 数据结构自 struct.c 迁移复用 |
| struct meta | 删除（批3）：attribute/method/subtype 三表 | struct 纯化只留字段表 |
| AST 节点 | 新增 `STMT_CLASS`/`EXPR_CLASS_DECL`；`extends` 槽（宾语表达式）；成员节点 `pub` 标志 | 两层 AST 纪律：声明本体归 expression，装饰器归 stmt 包装层 |
| 合成钩子标记 | `__init__`/`__init_copy__`/`__assign__`/`__dispose__` 显式/合成状态 | 供 sema 构造改写与 exec 派发判定递归终点 |

### 3.2 实体关系增量

```mermaid
graph LR
    CLASS[class type kind<br/>+三表+平凡性=非平凡] -->|extends 展开| BIG[语义期大类]
    STRUCT[struct type kind<br/>纯字段表] -->|字段引用| CLASS
    STRUCT --> TRIV[trivial 推导<br/>含class字段→非平凡]
    CLASS --> HK[四钩子 AST 合成]
    HK --> N5[N5 RAII 展开<br/>按平凡性分流]
```

---

## 4. 接口设计变更（模块面）

### 4.1 parser

- lexer 关键字表新增 `class`/`extends`/`pub`（keyword 分类，与
  TextMate/vscode 插件同步）。
- struct/class 成员解析共享能力开关（allow_method_member 参数）：
  struct 只收数据字段 + `...` 嵌入 struct；class 收全成员形态 + pub
  修饰解析。**禁止路径须有测试断言**。
- class 位置构造槽 parser 只收位置形态（具名字段构造语法层报错）。
- unparse + cxs.tmLanguage.json 高亮同步。

### 4.2 engine

- `src/engine/class.c`：class 类型构造（字段表 + 三表 + 钩子标记 +
  trivial=NON_TRIVIAL）；vtable 绑 field/assign/deref 等（复用 struct
  实现函数），**safe_cast 不绑**。
- struct.c：struct 保留字段表；`struct_safe_cast` 鸭子域收窄检查
  （判 kind 拒 class，含对端）。
- 平凡性推导入口：seal 布局定型后递归推导固化（批3 前对 class 字段
  的 struct 立即非平凡）。
- cunion：类型构造期拒绝 class 值形态成员（含容器嵌套任意深度
  `[N]A`/`?A` 递归检查）；`*A` 合法。tag union 放开 class 值形态变体
  （2026-12-05 裁决修订）：平凡性按变体成员聚合（任一变体非平凡 →
  整体非平凡）；dispose/copy 按活跃 tag 于 is 判定链内派发变体钩子
  （`__dispose__`/`__init_copy__`）；变体切换先析构旧活跃变体再出生
  新变体。

### 4.3 sema

- 语义期（phase_a 域内）：extends 成员迁移展开 → 四钩子 AST 合成 →
  位置构造改写 `__init__` 调用。
- check1：构造协议三谓词宿主切换（class 构造完备性）、assign 钩子链、
  class 互赋严格相等（safe_cast 域不含 class）、可见性诊断（类外
  private 报错）、构造源 class 字段槽字面直通拒绝。
- N5：铺平协议收窄（§2.6）——匿名源走临时三连，显式类型化走到位
  构造；dispose/copy 展开按 trivial 分流（平凡 memcpy 块合并、非平凡
  逐成员经钩子）。
- N4：方法全局化宿主切换（struct 方法 → class 方法）。
- output/verify：新节点 id 消解 + 形态契约表补条目。

### 4.4 exec

- method 派发/魔法方法派发宿主门禁：class 生效，struct 声明钩子/
  魔法方法报错（批3 后）。
- 泛型约束 interface 满足者判定门禁：仅 class。

---

## 5. 流程设计

### 5.1 class 声明语义期处理流程

```mermaid
flowchart TD
    A[class 声明进入语义期] --> B{extends?}
    B -->|是| C[展开父类成员至声明头部<br/>同名方法覆盖/同名字段报错]
    B -->|否| D[三表登记 + 字段表构造]
    C --> D
    D --> E[seal 布局定型]
    E --> F[trivial=NON_TRIVIAL 固定<br/>父struct字段平凡性参与]
    F --> G{钩子显式定义?}
    G -->|缺 __init__| H[合成默认构造<br/>全字段参数+逐字段赋值]
    G -->|缺 copy/assign/dispose| I[合成递归体<br/>class字段经其钩子<br/>平凡区段合并memcpy块]
    G -->|四钩子齐全| J[跳过合成]
    H --> K[固化树产出]
    I --> K
    J --> K
    K --> L[check1 可见性/构造协议/严格相等检查]
```

### 5.2 构造源形态二分执行流程（N5）

```mermaid
flowchart TD
    A[构造源节点] --> B{语法形态}
    B -->|匿名 .{...}| B2{宿主 struct 有<br/>用户 __init_copy__?}
    B2 -->|有 ANON_COPY| C[临时物化<br/>class字段槽经 __init__]
    C --> D[__init_copy__ 复制到目标位<br/>非平凡递归]
    D --> E[__dispose__ 临时析构]
    B2 -->|无 ANON_FIELDS| C2[目标位 undefined 后<br/>按声明序逐字段落位:<br/>平凡直赋/class字段钩子/<br/>非平凡struct字段 $copy$F]
    B -->|显式类型化 .T{...}| F[目标位逐槽构造<br/>class字段槽经 __init__]
    F --> G[无临时无copy 无dispose]
```

**ANON_FIELDS 按字段分流（#444 批次2，2026-12-08 裁决）**：匿名位置
构造源（元素为常量/已有值/嵌套构造，不含再嵌套匿名构造）+ struct 宿主 +
无用户 `__init_copy__` → 逐字段构造。含 class 字段的非平凡 struct 由此
接受 `.{123, .C{456}, 234}` 非平凡鸭子形态——非平凡只在具体的字段上
要求严格相等，不再整块拒绝（整块 memcpy 会绕过 class 字段钩子）。
资格不满足（元素数不匹配/嵌套匿名）落回 nonamed 具名化通道；
ANON_COPY（用户钩子三连）优先于 ANON_FIELDS。

---

## 6. 风险与缓解

| 风险 | 可能性 | 影响 | 缓解措施 |
|------|--------|------|----------|
| 批F-3/#403/#404 铺平协议修订引发 golden 大面积重写 | 高 | 中 | 批2 专项处理；非平凡场景逐条断言新钩子序列（三连）；平凡场景零变化 |
| struct 三表迁移期间双轨态引入隐蔽耦合（跨模块方法调用依赖 attributes） | 中 | 高 | 批1 即迁移数据结构（复用非复制）；批3 删除前 grep 全量审计 struct 三表隐式依赖（纪律：分批重写共享组件删除须推迟到切换批） |
| 急切平凡性推导与字段增量添加时序冲突 | 中 | 中 | 推导锚定 seal（布局定型）之后；seal 前查询一律 UNKNOWN panic（fail-fast） |
| 可见性检查与跨模块 GET_MEMBER 通道交互（跨模块类型引用走 GET_MEMBER 获取原始 type value） | 中 | 中 | 可见性判定挂在同一通道（按 pub 标志过滤类外访问），批1 补跨模块用例 |
| N4 方法全局化宿主切换遗漏 member_call 退化分支 | 中 | 中 | verify 形态契约表补条目 + test_pass_n4 golden 重写 |
| AST 膨胀（合成钩子 × class 数量） | 低 | 低 | 合成体本身就是优化结果（memcpy/空体），节点量可控 |

---

## 7. 待解决问题

- [x] 合成钩子的 loc 归属：合成节点 loc 编码方案（类推 T1 合成 loc 编码先例），诊断/黄金断言需稳定 loc。
  - #410 落地（2026-12-05）：loc 借类名 loc + `location_mark_synthetic`；符号/标识符文本投
    mount_arena（兜底 ctx->arena）+ synthetic 标记；节点本体走 channel。
- [x] extends 链深度上限与环检测（`class A extends A` 语义期报错路径）。
  - #443 收口（2026-12-08）：环检测/深度上限（`PA_EXTENDS_MAX_DEPTH=64`）/基类须有体
    定义均在 #409 已实现；真正缺口两个——①无体声明壳带 extends 走静默清槽（golden
    固化），按裁决在 **parser 层拒绝**（`class A;` 只是占位协议不携带继承信息，
    `class A extends B;` 非法，`src/parser/class.c` `;` 收尾分支 push_error），
    phase_a 静默清槽仅保留为手工树防御；②"extends chain too deep" 零测试，补
    倒序 70 类链用例（继承序与定义序相反时展开一次性下探全链才可触发；基类先
    定义时驱动按表序渐进消化，栈深恒 2 不可达——此特性已固化在测试注释）。
    测试翻转：`ForwardDeclShellDropsExtendsSlot`（golden 静默断言）→
    `RejectsExtendsOnForwardDecl`（parser 错误精断言）+ `RejectsTooDeepChain`。
    全量 3189 绿。
- [x] 批1 中「struct 三表暂留共存」期的测试形态：存量 struct 方法用例在批1 仍须绿（批2 才改写）——确认共存窗口内 N4/check 通道双宿主分派策略。
  - validation 修订落定：struct 声明门禁（func/type 成员收窄）推迟到批 3（#420/#421 收口），
    共存窗口内 N4/check 通道按 struct 现行形态双宿主分派，存量 struct 方法用例批 1 全绿不动。
- [x] `__init_copy__` 合成体在鸭子互赋通道（非平凡 struct 互赋）中的调用形态：经钩子协议（三槽到位构造）还是 memcpy 优化直通——与 §5.16.5-3 分流条款的实现细节对齐。
  - #444 批次1 收口（2026-12-08 裁决）：非平凡只在具体的字段上要求严格
    相等，宿主类型名可不同。赋值槽改写 `n5_assign_rewrite`——纯 `=`、
    两侧 name-form、左类型 STRUCT 且非平凡 → 整句改写
    `$assign$T(left.&, right.&)` 模块级合成函数调用；右类型异名时经
    鸭子判等（`n5_types_duck_equal`：字段数/声明序逐字段名+类型 equal）
    放行，改写为跨型 `$assign$<dst>$<src>`——合成体**跳过两侧宿主钩子、
    纯按字段转交**（class 字段经其 `__assign__` 全局化钩子、非平凡嵌套
    struct 递归 `$assign$`、平凡字段直赋）。DFA 置位语义由 phase_c 层1
    豁免的 `$assign$` 前缀识别承接。批次0（check-1 DFA 形态级修复）+
    批次2（ANON_FIELDS 构造源按字段分流）同批收口，全量 3198 绿 +
    WSL ASAN 零泄漏。
- [x] 插件高亮：`class`/`extends`/`pub` pattern 顺序（修饰符关键字 pattern 放 declaration 之前）+ highlight-check 断言 expected scope。
  - #415 落地核实（2026-12-08）：clux.tmLanguage.json 已含 class-declaration
    include、pub modifier、class/extends declaration pattern。

---

## 合并检查清单

- [x] §2/§3/§4 变更合并到全量 DESIGN.md（1.2 模块清单 engine/sema 职责行更新 struct/class 分工）
- [x] 三表迁移与 struct 纯化的最终态写入 DESIGN.md §2.3 engine 职责
- [x] mermaid 图表可正常渲染（两张流程图随 §4.6 并入全量 DESIGN.md）
- [x] 与 delta-spec.md §5.16 验收条件逐条对应（F-01~F-10 全覆盖）

## 约束

- 设计与 DESIGN.md 架构风格保持一致（四段模型管线、枚举尾部追加、
  运行期机制降级为编译期 AST 糖、每批全绿）。
- 每个设计决策已说明理由（§2.1~§2.8 方案对比）。
- 与现有系统兼容性：struct 平凡互赋/`...` 嵌入既有规则不变；
  值语义 memcpy 通道不变（class 一律非平凡只影响生命周期分派，
  不影响布局与值传递通道本体）。

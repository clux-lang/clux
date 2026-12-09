# sema 整体设计（四段模型归一化管线）

> 状态：定稿（2026-12-01，US202611280001 重写落地）。本文是 dev 分支 sema 的
> 权威设计。
> 前提约束来自旧版（master）的失败教训：sema 产出"混合 AST + sema 结构"，
> compiler 依赖 sema 内存对象（类型池借用指针、sema 分配的 fid、持久化作用域树、
> 符号表反向引用 AST），实践证明是灾难。本设计彻底切断该依赖。
> 架构沿革：旧"walk 资源表登记 + emit 融合克隆 ~10 通道"架构已于 T12 切换批
> 整体退役（通道间按名文本匹配、O(通道数²) 耦合是该架构不可修复的病根）；
> 现行为四段模型管线，一次性替换、无双轨。

## 1. 不变量

sema 的产物是**上下文无关的纯 AST**，且是**当前 clux 语言的子集**：

- **I1 语言子集**：sema 输出只使用现有 node kind（CLUX_NODE_*），不引入任何
  新节点类型。输出 AST 上每个节点的语义与一段合法 clux 源码一一对应
  （语义归一形：泛型已实例化、comptime 已折叠/剪枝、defer 已脱糖、
  名字已唯一化）。
- **I2 零外部依赖**：compiler 只 include `parser/`、`core/`、`diag/` 头。
  sema 的全部内存结构（作用域树、符号表、engine 对象、不动点表）在 sema
  结束时销毁，交接物只有 program_t。
- **I3 可验证纯度**：sema 输出经 `*_node_to_json` 可完整序列化，JSON 中
  不出现指针地址；回归测试在 sema 结束后销毁全部 sema/engine 状态再跑
  compiler，现存活即为纯度证明。

名字即符号表，PROGRAM 声明表即上下文——compiler 是一个普通的
clux 编译器，不需要任何 sema 提示。

**整体构型趋近 C**：sema 输出的程序模型是——顶层为唯一的函数 /
类型 / 全局变量声明集，struct 仅剩字段，方法与属性是全局函数与
全局变量，类型全部显式，名字全部唯一，控制流只剩基础语句
（if/while/for/switch/return/break/continue）。嵌套声明、推断、
糖、编译期构造全部在 sema 消化完毕。这意味着 compiler 面对的
输入与 C 编译器同构：按名取声明、按显式类型布局、按基础语句
发码，不需要任何作用域/查找/推断智能。

**所有权契约（随重写修订）**：`sema_walk` **消耗输入树**——管线各
阶段/pass 原位变换或产新树销毁旧树，walk 返回后 parser 树不可再引用；
`sema_emit` 纯克隆产出全新 program_t（out_allocator 所有权链）。
旧"原 AST 不可变"契约废止。

## 2. 四段模型总架构

sema 处理序列划分为四个阶段，阶段间 AST-to-AST 交接；归一期内部为线性
per-pass 链：

```
原树（parser 产物）
  ↓
Stage A 语义期 —— check-1 & exec-1 复合交织至不动点
  │   comptime var/if/foreach 求值与剪枝、装饰器求值应用、
  │   泛型单态化、值/表达式合法性检查（shadow 演算）、
  │   class 域变换（extends 展开/四钩子合成/位置构造改写/成员平铺）
  ↓ 语义固化树（源码形态：defer/闭包未脱糖）
Stage B 归一期 —— N1..N5 纯形态线性 per-pass（无语义计算）
  │   N1 defer→普通 func+defer 栈 LIFO 展开；foreach→索引 for
  │   N2 闭包退化 → env+callee 平面形态
  │   N3 局部提升 + mangling
  │   N4 class 方法全局化 + 类型/属性平铺 + member_call 退化
  │   N5 匿名具名化 + RAII dispose/lift/unwind（构造源二分+trivial 分流）
  ↓ 归一树
Stage C 检查期 —— check-2 全量结构检查
  │   控制流 / DFA / TDZ / 作用域树遮蔽（含 defer 退化形态全量进检）
  │   out 帧内 DFA 状态机：must-init / 写前禁读 / 签名清除 /
  │   out const 时序门 / 字段级 TDZ（US202612080001，按 callee 签名
  │   类型驱动，无按名豁免）
  ↓ 检查通过树
Stage C.5 擦除趟 —— pass_erase_out（US202612080001）
  │   out 是纯编译期标注：OUT(PTR(T))/PTR(OUT(T))/OUT(T) → PTR(T)/T、
  │   #out(a) → a.&；verify 契约：输出前零 OUT/零 #out 残留
  ↓ 擦除树
Stage D 输出期 —— 纯克隆 → program_t(out_allocator)
```

**为什么不是线性 pass 链**（2026-11-28 裁决）：check/exec/comptime/物化/
装饰器是相互依赖的交织网——exec 执行依赖 engine 上下文、check 依赖 exec
做剪枝、comptime 依赖 exec 求值、泛型单态化依赖 exec 结果，无法拆成孤立
线性阶段。旧 ctfe.c 常量直推域就是强行线性化的产物（为残缺 S1 自建的第二
套求值器）。修正为：**交织网诚实表达在语义期，形态归一线性推进在归一期**。

**三个计算体**：

- **exec-1**：语义期内的编译期执行体。exec 已包含完整的执行逻辑——exec
  函数族（`exec_operand`/`exec_apply_decorator`/`clux_context_invoke`）
  全部以 `clux_context_t *ctx` 为第一参数，语义期持有编译期执行环境即可
  直接复用。**exec 是唯一编译期求值器**。
- **check-1**：值与表达式的合法性检查——shadow 类型计算带来的结果（类型
  演算/签名交验/实参推断/类型判等/装饰器签名演算）。在语义期内执行，
  输入为源码形态固化树。
- **check-2**：宏观的上下文合法性检查——控制流、数据流分析（DFA）、TDZ、
  作用域树遮蔽。在检查期执行，输入为归一期产物树（defer 已成普通 func）。

**公开 API 映射**（签名不变，内部重接线）：

| API | 内部实现 |
|-----|-----------|
| `sema_walk(program)` | `pipeline_run`：语义期→归一期→检查期；消耗输入树；任一阶段产出诊断使 has_error=true 且管线中止返回 NULL |
| `sema_emit()` | 错误未清返回 NULL；否则 `pipeline_output` 执行输出期纯克隆输出 program_t |
| `sema_create/destroy` | 不变；最终树归 final arena 挂 sema 槽（生命周期延至 emit 消费或 destroy）；child sema 销毁悬空 module_info 陷阱已收口 |

## 3. 语义期（Stage A）：check-1 & exec-1 复合交织

语义期是一个复合引擎（phase_a.c），内部两类计算体按需互相驱动，迭代至
不动点收敛。不拆成多个线性 pass——交织依赖是语义本质。

**exec-1（编译期执行体）**：

- 持有**编译期执行环境**（基于 `clux_context_t` 独立实例，与运行期 VM
  状态隔离；管线全程共用同一 context——对象指针稳定性是 §7 不动点表的
  前提，属架构不变量）；
- **模块级安装**：模块级声明（名字/类型/函数）按源码序逐条安装进编译期
  环境（等价运行期模块加载的语义子集）——comptime 引用、装饰器表达式、
  类型位置表达式的求值依赖该名字环境；
- **求值**：comptime var 初值、comptime if 条件、comptime foreach 迭代域、
  装饰器表达式——全部走 `exec_operand` 系（任意编译期可计算表达式：函数
  调用/构造/字符串，不局限数值直推域）；
- **装饰器应用**：走 `exec_apply_decorator` 协议（求值为 func → 以被装饰
  值为唯一实参 invoke 包装；求值为标记值 → 透传）；
- 执行产出 error → 转 ERROR diag（loc 指向用户源码）→ 语义期立即中止。

**check-1（值/表达式演算，check1.c）**：算法搬运自旧 check.c 的
`check_expr`/`check_call_value` 家族（scope 树 + shadow value 演算，算法
零改写）。两种编排：

- **交织期服务演算**：泛型调用点实参推断（驱动物化）、装饰器包装签名、
  类型位置表达式演算——按需触发；
- **收敛后全树演算**：不动点收敛后对固化树全量做值/表达式合法性检查
  （普通函数体内表达式、类型标注、调用签名）。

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
收敛后：固化树深克隆 → check-1 对固化树全树演算（含 id 挂载收尾，§7）
```

- **check-1 在深克隆之后**（2026-11-30 裁决）：类型结果按固化树**节点指针**
  记录，下游 N2/N3 的 `sema_get_node_type` 查询按固化树指针命中——先克隆
  后检查使指针天然有效，无需指针重映射。
- **收敛性**：每轮产生新事实（常量/实例）严格递增且有限（源码中可物化
  组合有限）；实现加轮次上限防御（超限报 internal error）。
- **工作树**：语义期内部对输入树**原地修改**（剪枝摘除/引用折叠/实例
  拼接），收敛后深克隆产固化树交付、原树销毁——边界保持 AST-to-AST
  交接纪律，语义期内部不受"只读输入"约束。

**值折叠规则（comptime 引用点）**：可字面量化域 =
I8..ISIZE/U8..USIZE/F32/F64/BOOL/STR（整数按类型宽度读出+类型名后缀、
浮点 %.17g 补小数点、STR 带引号+常见转义）；构造折叠为 CONSTRUCT 字面量
形态；不可字面量化（func 值等无字面形态）报 "cannot fold comptime
constant '%s' to a literal"。comptime if 条件真值域 = BOOL / INT
（magnitude≠0）/ FLOAT（≠0.0），其余报 "comptime if condition is not a
compile-time bool, int, or float value"。

**泛型物化**：语义期单态化 + 不动点循环。泛型定义不进入输出；每个使用
过的参数组合物化一个具名实例（GENERICS 摘除 + 形参代换 + 自引用折叠），
实例拼接进树 + 回灌工作队列（实例内 comptime/装饰器在实例语境再处理）。
约束检查在实例绑定环境内求值（interface 结构判定 + F-bounded 支持），
约束失败即剔除实例体（单一约束诊断，不产级联二次错误）。实例化发生在
使用它的模块内；实例名在本模块 program 内唯一即可。

**装饰器（语义期完成）**：装饰器是编译期计算（等价于 comptime 展开的
语法糖），求值与应用在语义期 exec-1 完成。泛型按实例计算的装饰器随实例
物化在实例语境求值。局部函数作装饰器在 exec-1（仅模块作用域）报
undeclared——「装饰器属编译期计算」裁决的推论。TDZ（= undefined）/无初值
var：装饰器不求值不包装、节点静默消费。

**class 域变换族（语义期，US202612050001）**：class 声明在语义期经历四步
原地变换（工作树通道，与泛型实例拼接同模式），统一构造协议只存在于
语义期、N1..N5 零感知：

1. **extends 成员迁移展开（②c）**：`class B extends A` 的父类成员 AST
   拼接进子类声明头部（字段/子类型/属性前置、方法并入同名覆盖、同名字段/
   子类型报布局冲突）；仅 class extends class；展开后树上无继承链信息。
   路径栈环检测 + 深度上限 64（`PA_EXTENDS_MAX_DEPTH`）；无体声明壳带
   extends 已由 parser 层拒绝（2026-12-08 裁决：`class A;` 只是占位协议，
   继承信息只属于定义），phase_a 静默清槽仅为手工树防御。
2. **四钩子默认 AST 合成**：无显式 `__init__`/`__init_copy__`/`__assign__`/
   `__dispose__` 则在固化树上合成钩子函数 AST 节点（逐字段递归体，与用户
   定义同形态）；合成面仅 FIELD 成员；显式钩子一一覆盖。合成节点 loc 借
   类名 loc + `location_mark_synthetic`。
3. **位置构造改写**：class 位置式构造 `.C{1,2}` 改写为 `C.__init__(dst,
   1, 2)` 调用形态；构造协议错误（缺参/多参/类型不符）改写时诊断；合成
   默认构造兜底使位置构造在签名匹配时恒绑定成功。
4. **成员平铺（②e，check-1 之前）**：class 体内内部类型（STMT_TYPE）与
   属性（STMT_VAR）平铺展开到模块级（宿主 class 语句之后，保声明序）；
   复用 `$` 中缀合成规范产 `C$T`/`C$x`；类内可见名 → 合成名映射驱动树上
   就地引用改写（类型/值位置裸名叶 + 类外 `C.T`/`C.x` 限定形态）。落点在
   check-1 之前是正确性条件：方法全局化后方法体在模块作用域解析名字，
   类型必须先平铺且引用先改写；平铺后 check-1/mount/phase_c 全部零特判。
   check_build_class 的属性消费面随之收口——class body 无 STMT_VAR，仅
   FIELD 走字段表。

## 4. 归一期（Stage B）：N1..N5 纯形态线性 pass

归一期五 pass 线性编排——全部无 exec 依赖、无类型演算依赖（纯形态改写），
互相之间是真实的线性顺序依赖。每 pass 只做本 pass 的单一变换；per-pass
arena 链、synth_seq 单元隔离、verify 契约、golden 快照纪律全部在此期成立。

**N1 控制流脱糖（pass_n1_desugar.c）**：clux 中闭包与函数是同一概念
（`func` 关键字语言对象），defer 脱糖直接产出**普通局部函数**，无需任何
"合成体伪装"机制：

```
defer |捕获| ...body...
    ↓ N1
func |捕获| $defer$N(): void { ...body... }     ← 原位声明，loc 继承 defer 语句
$defer$N();                                     ← 退出点展开时插入调用
```

defer 栈机制：①脱糖时 func 对象先放在 defer 语句原位置，再登记进当前
scope 的 defer 栈（一帧 scope 一栈）；②**退出点展开 = 两层循环**——大循环
沿 scope parent 链找到跳转边界（break/continue→循环边界；return→函数
边界；块正常结尾→本帧即边界），小循环逐帧弹出 defer 栈逆序插入调用，
LIFO 语义由"栈逆序+帧从内到外"自然表达；③合成名编号 N 由展开遍历统计的
defer 总数确定（N1 独立计数器）。foreach → 索引 for：iterable 求值一次 +
var/裸名两形态（var 每轮重新定义迭代变量；裸名给既有绑定赋值）。

**N2 闭包退化（pass_n2_closure.c）**：全部函数统一退化为一等函数值结构。
协议形态（`$env` 首参与 `$callee` 字段协议保留，`$closure$...` 展示名按
§7 id 协议推迟输出期合成）：

```
func f(...): R          →  var f: $closure$f$N = .$closure$f$N{$callee = $callee$f$N}
                           struct $closure$f$N { $callee: func (*$closure$f$N) -> R; }
                           func $callee$f$N($env: *$closure$f$N, 原形参...)
```

体内捕获改写 `$env.<name>`；调用点 `f.$callee(f.&, args)`；自递归
`$env.$callee($env, args)`；模块级 env 恒只含 `$callee` 单字段。defer func
统一处理：非零捕获 → env+callee 退化；零捕获 → 协议零捕获形态。嵌套资格
= AST 包含判定（结构化，非名字前缀）。bail -2/-3/-4 的**诊断语义保留**
（-2 defer/非候选边界内引用；-3 经中间闭包跨层链；-4 按名引用容器），
达成路径改为 id 直查 + 结构化判定——Scan-A/B-C 敏感名字域、per-site 表、
敏感名扫描全部消亡。

**N3 局部提升 + mangling（pass_n3_lift.c）**：函数体内的局部类型/函数
提升到 PROGRAM 声明表（**代码生成提升**——emit 产物 C 形态要求模块级无
嵌套函数），名字加 enclosing 编码 + 尾段 id 消歧（`f$Foo$N`，嵌套递归
拼接 `f$g$Foo$N`）。调用点/引用点**零改写**——引用语义由 §7 不动点 id
承载，本 pass 只定夺表内展示名。**可见性提升已随语言变更废除**（§6），
本 pass 是纯形态变换，不影响语义期已定型的名字解析。

**N4 class 方法全局化 + 成员平铺（pass_n4_method.c）**：class 方法退化为
"struct + 方法"——方法携带内部 id（`$f$N`）与命名空间容器名（mount 帧化
`"C.m"` 键跨类不撞 id），CLASS_MEMBER 解壳搬运到模块级（装饰器/PUB 随壳
丢弃，唯一性由 `$f$N` 承载，display `C$m` 按键末段通用产零改）；class
体内内部类型（STMT_TYPE）与属性（STMT_VAR）平铺趟——`C$T`/`C$x` 合成名
（不走 `$f$N` 函数 id 域），撞模块既有名走计数 mangling（`C$T$N`）。N2
侧配套：STMT_FUNC 豁免条件含 CLASS_MEMBER 包装（class 方法不条目化——
合成裸名 callee 提升顶层会跨类撞名）。member_call 退化为函数调用——
双宿主分派（STRUCT 走 `clux_struct_is_method`、CLASS 走
`clux_class_is_method`），receiver 按方法 self 声明形态适配（`*AAA`
传 `a.&`，值形参传 `a`，const 借用形参按借用约定传）。字段访问（`a.f`）
不退化，仍是基础 member 运算。含 `$` 合成名的 golden 一律
`golden_pass(..., roundtrip=false)`（lexer 禁 `$` 首字符）。

**N5 匿名具名化 + RAII（pass_n5_anon_raii.c）**：匿名构造 `.{ ... }`
合成具名 struct（`nonamed$N`）追加到 PROGRAM，构造点 TYPE 槽回填
`nonamed$N`（属主 STMT_VAR 的 TYPE 槽不回填——construct 槽承载类型，
语言子集断言的唯一定稿豁免）；RAII 析构展开——#dispose 协议、容器析构
按 kind 展开（?T/[N]T/tag union/元组）、unwind 水位管理（return 全链/
break-continue 循环体水位/do-while continue 前插 gate/foreach 元素逐轮
析构）、合成绑定登记进 unwind 表。**构造源形态二分**（US202612050001）：
匿名 `.{...}` 不再铺平到位——回归匿名具名化通道的临时三连（临时物化 →
`__init_copy__` 复制 → `__dispose__` 临时析构）；显式类型化 `.T{...}`
维持到位构造（仅 `__init__` 一次，无临时无 copy）；判据是语法形态
（CONSTRUCT 节点有/无类型叶）。dispose/copy 展开按平凡性分流——平凡
memcpy 块合并、非平凡逐成员经钩子（type_t.trivial 编译期读取）；非平凡
struct 鸭子互赋走合成 `$copy$`/`$assign$` 递归通道。

## 5. 检查期（Stage C）：check-2 结构检查

check-2（phase_c.c）= 旧 check.c 算法的**结构检查半部**搬运输用——
作用域树构建 + 顺序遍历 + DFA/TDZ/控制流。编排要点：

1. 输入 = N5 产物树（语义已固化、形态已归一、defer 已是普通 func）；
2. **无物化/无 CTFE/无类型演算**——语义期已定型，检查期纯结构验证+诊断；
3. **逐块预扫描/frame_body_block/Scan 放行已删除**——同名遮蔽由顺序
   遍历 + 作用域树自然处理；
4. **defer func 零特判**：N1 产物就是普通局部函数，check-2 只按结构规则
   检查；唯一豁免是 `$` 检查面向**用户源码 loc**（synthetic 标记不触发，
   用户源码 `$` 禁令不变）；
5. **诊断指向用户源码**：合成节点携带原源码 loc 透传；
6. **out 义务检查**（US202612080001）：帧内 DFA 状态机（out_pending +
   field_tdz 位图 + out_const 时序锁定位）按 callee 签名类型驱动分派
   ——首参带 out 编码的调用在实参 walk 前对目标置"待写"，不按被调
   **名字**做任何豁免（旧 `pc_hook_call_mark_self` 按名特判已于批E-1
   删除）。out 全部规则在检查期收口，检查通过后由擦除趟（Stage C.5，
   `pass_erase_out`）整趟剥除 OUT 前缀与 `#out(a)`，下游输出期看到
   的类型不含 out。

**check-1 与 check-2 的防漏检论证**：值/表达式错误全部在语义期源码形态
树上由 check-1 检出；归一期变换为纯形态改写（变换语义正确性由 golden
固化 + conformance 兜底），不引入新的值语义面；check-2 对归一后形态做
结构检查，两层并集 = 原检查集。端到端集成用例验证并集完整性。

**defer 的两层检查分界**：defer 主体的值/表达式合法性（类型演算/签名）
由语义期 check-1 在源码形态上检查；defer 退化形态（普通 func + 退出点
调用）全量进入 check-2 的控制流/DFA/TDZ/作用域检查，禁止特判跳检或降级。

## 6. 声明/定义分离与严格源码序（语言语义，2026-11-29 裁决）

**废除块级提升**（exec `exec_stmt_block_hoist` 三 pass + check 块级预扫描
隐式前向可见），语言改为**声明/定义分离 + 严格源码序 + 显式前向声明**。
动因：提升与 comptime 可计算性撞车（comptime if 不产生作用域，提升使
`comptime if (a>0) { comptime var a = 1; }` 成为"合法但语义异常"构造）；
且 check 报错 / exec 放行的行为分裂早已存在。语义期源码序工作队列模型
与本裁决天然对齐。

1. **全严格源码序可见性**：任何名字只在其声明点或定义点之后可见；前向
   引用必须经显式前向声明。
2. **var 声明/定义分离**：声明 `var a: T;` 必须带类型标注（`var a;` 报
   错），注册名字与类型，值为 TDZ 未定义态；定义 `var a: T = init;` 或
   `var a = init;`（类型可推断），对已声明名字首个定义即首赋值；重复
   定义报错；声明后从未定义 → 检查期报 never defined。声明到定义之间的
   引用 = TDZ 违约（comptime 变体在语义期报编译期 TDZ）。
3. **无体 func 即前向声明**：`func g(p: T): R;` 声明名字与签名；声明后
   定义前调用合法（静态层只交验签名）；声明的 func 无定义 → 检查期报
   no definition；签名不一致报错。
4. **类型自引用豁免与类型前向声明**：struct/union/enum 声明进入时先注册
   本名字的类型壳（不完整态）——单语句内指针自引用合法（值位置报
   incomplete type）。无体类型语句即类型前向声明（`struct B;` /
   `union U;` / `enum E: i32;`（enum 必须携带底层类型）/ `type A;`）：
   声明后定义前指针位置可用；无定义报 no definition。
5. **泛型不可前向声明**（2026-11-30 裁决）：前向声明的可消费性依赖实体
   有运行时地址——func 声明可被调用消费、type 声明可被标注消费；泛型
   模板没有地址，唯一消费方式是实例化而实例化必须有体。无体泛型声明
   （struct/func/interface/type 四通道）在语义层报 "generic '%s' cannot
   be forward declared: a generic can only be consumed by instantiation,
   which requires a body"。
6. **闭包前向声明与捕获收紧**：闭包经 `var f: func |捕获表|(): R;` 类型
   标注声明。捕获保持定义点快照：捕获的名字必须在闭包定义点已定义（延迟
   捕获绑定废止）；相互捕获被 signature_equal 判等拒绝（维持）。
7. **模块级相互递归天然成立**：模块级 func 定义 = 签名安装 + 体延迟执行，
   相互递归无提升也已成立。块级相互递归必须显式声明。
8. **模块级 var 初值编译期可知性（§8.15 承接）**：初值必须是编译期可知
   表达式（形态白名单：字面量/合法名字/限定二元/`.&` 地址常量/聚合/构造）。
   **`.&` 前向引用同样要求声明先行**（"源码序在前的已声明/已定义名字"），
   旧两遍定型协议废除（声明先行 → 引用点类型恒已知 → 单遍定型）；单语句
   自引用（`var a: *i32 = a.&;`，须带类型标注）维持合法；互引用指针模式
   报 undeclared。

**可见性提升与代码生成提升的区分（关键）**：废除的是**可见性提升**
（名字前向可见的语义效果）；N3 的 mangling 提升是**代码生成提升**，
形态归一必需，保留——语义期已按源码序定型名字解析，N3 纯形态变换不再
影响可见性。旧 sema 把两者混在一个 hoist 表里，新管线天然分离。

## 7. 不动点内部 id 协议（2026-11-30 裁决）

类型对象（clux_type_t）与函数对象（clux_function_t）是语义期演算的
**编译期不动点**：语义期收尾建立**不动点表**（fixpoint.c，
`sema_fixpoint_t` 挂 sema，与 mount_arena 同生命周期）并树上引用固化为
**内部 id**；归一期提升类 pass 孤立移动对象（改表内展示名，树上 id 叶
零改写）；输出期消解 id → 最终展示名写回。**内部 id 是对象身份（解析
结果固化），展示名是产物最终用名**——两者分离。

**id 编码（混合形态）**：原生类型（i32 等）与具名类型（引擎注册表唯一：
struct/union/enum/interface/泛型实例名）**原名即 id**（零分配零
mangling）；复合类型（[N]T/[]T/*T/?T/qualifier/func 类型/tuple 等无名
复合）按首次固化序分配 `$t$N`；函数对象分配 `$f$N`。函数表条目键 =
**结构化路径键**（定义点块帧串联，块级嵌套以 `#b` 帧标记隔离——`$`/`#`
均为用户不可写出首字符）。id 一经分配永不改变、永不复用。

**挂载点（语义期收尾一次性固化，check-1 成功后）**：

- var/形参/捕获/返回的 **TYPE 槽**缺失时回填 id 叶（LITERAL_IDENTIFIER +
  synthetic loc，含推断显式化：按绑定的类型对象直查表）；
- CONSTRUCT 根 TYPE 槽（匿名构造具名化产物在语义期已产生）；
- CALL callee 与函数定义名挂函数 id；泛型实例名折叠位 = 实例名（具名 id）；
- **字面量后缀显式化同批**：无后缀整数字面量按绑定类型补类型名后缀
  （`var a = 1;` → `1i32`）。

**与 5.10.1 的界定**：不动点表是语义期单调累积的元数据（性质同
type_results），非流状态；"禁止按名匹配"禁的是**按名匹配决定放行/绕行
的行为分支**，id 是对象身份的引用固化，归一期 pass 按 id 消费语义期
元数据不属于此列。

**输出期消解**：纯克隆时 id 叶 → display_name 文本（display 优先、键
尾段回退）；verify 输出边界含 id 前缀残留扫描（`$t$`/`$f$` 叶逃逸报形态
违约）。exec tree-walking 零感知（类型表达式按名现算，id 不进 program_t）。
未 seal 的前向声明壳不挂载（值位置已由 incomplete type 拦截，树文本自洽，
输出期展示名兜底）。

## 8. 名字方案（mangling）

mangled 名只存在于 AST 的 SYMBOL 文本中。确定性、无歧义、可读，保持可
重新 parse（`$` 专属编译器合成空间，用户标识符禁 `$`，check 面向用户
源码 loc 报 reserved）。

### 8.1 泛型实例名

```
Name$arg1$arg2...        Test[i32, i32] → Test$i32$i32
```

参数段是类型的结构化渲染（复合构造受控编码 `$pT` 等，转义保证不同结构
必产生不同实例名）。同一参数组合在同一模块内只实例化一次（按 mangled
名查重，与 exec 层结构判等去重语义对齐）。

### 8.2 提升名与合成名

- **局部提升**：`f$Foo$N`（enclosing 链取最近的函数边界，尾段 id 消歧）。
- **struct 成员提升**：`Type$name`（如 `AAA$print`）。
- **匿名构造合成**：`nonamed$N`（模块内计数器）。
- **合成空间 `$` 前缀**：`$closure$f$N`、`$callee$f$N`、`$env`、
  `$defer$N`、`$iter`、`$i`；协议键 `$callee`/`$env` 落合成空间，用户
  捕获/形参名 callee/env 放行并存。

### 8.3 synth_seq：每取号单元独立计数器

每个产生合成名的计算单元持独立 synth_seq 从 0 起（取号单元 = 语义期
一个、N1..N5 各一个）；跨单元冲突由**名字语义域隔离**兜底（`$defer$N`
仅 N1 产生、`$closure$f$N`/`$callee$f$N` 仅 N2 产生、N3 mangling 独立
域、语义期合成名独立域）。理由：golden 序号稳定——上游单元取号量变化
不漂移本单元 golden；单元内幂等（同一输入重跑产出相同合成名）。

## 9. 内存与生命周期

### 9.1 per-pass arena 链

归一期每 pass 拥有独立 arena（pipeline.c 链交替协议）：pass N 从
arena_{N-1} 读树、产树写 arena_N；pass N 完成且形态校验通过后销毁
arena_{N-1}。**内存峰值恒定 2 棵树**。pass 产新树（out != cur）→ 销毁
旧 arena、接管新 arena；identity 移交 → 新 arena 空壳即弃。

- **final arena 槽**：sema 持管线最终树所在 arena 的所有权槽（管线运行
  结束不销毁最终 arena，挂 sema；重复运行先释放旧的；emit 消费后 /
  destroy 时销毁）——防产树后返回悬空指针。final 树归 final_arena 不
  消耗（生命周期延至 sema_destroy）。
- 语义期边界同样走独立 arena（固化树 arena；原树由调用方生命周期管辖，
  语义期收敛后销毁）。

### 9.2 mount_arena：树借用文本通道

树上 loc 借用的合成文本（id 叶、数值后缀、折叠字面量、泛型实例名）不可
分配在 pass 自己的 arena——pass arena 在链交替中被销毁，树上 loc 即成
悬空指针。**全部挂载文本投 sema 持有的 mount_arena**（串号 -1 不占 pass
建/销序，sema 生命周期），跨 pass 存活至输出期消解；ctx->sema 缺席时
兜底本 pass arena。pass 内 scratch（帧/绑定/键）无需迁移。

### 9.3 统一内存纪律

全部堆内存经 allocator_t 统一通道；克隆所有权感知（拥有深克隆/借用浅
拷贝，禁止 memcpy 绕过分配器通道）；每批次 WSL ASAN 全量零泄漏收尾。

### 9.4 生命周期链

```
sema_create(ctx)
    → sema_walk(program)      /* 消耗输入树；内部 pipeline_run 四段 */
    → has_error ? 渲染打印 diag 并结束
                : sema_emit() /* pipeline_output：final 树纯克隆产出
                                 program_t（out_allocator）*/
    → sema_destroy(&sema)     /* mount_arena / final arena / fixpoint 表
                                 / engine 状态全部消亡 */
    → delete_clux_context(&ctx)
    → compiler 消费 program_t（out_allocator 独立存活）
```

## 10. 阶段边界形态契约（verify.c）

阶段出口与归一期每 pass 完成后做轻量 kind 扫描（固定开销 O(树规模)）；
违约 = internal error，快速失败并命名阶段/pass。

| 边界（完成后） | 树必须满足的形态约束 |
|---|---|
| 语义期 | 无 comptime var/if/foreach 构造（求值已固化）；无未物化泛型形态；装饰器求值应用已固化；全树通过 check-1；可推断位 TYPE 槽非空（裸解析树在 pass 1 边界即被拒收） |
| N1 | 无 DEFER/FOREACH 语法节点（defer→带合成 loc 的普通 func、foreach→索引 for） |
| N2 | 闭包仅存 env+callee 平面形态 |
| N3 | 模块作用域外无局部类型/函数声明（提升项已 mangled 至模块级） |
| N4 | 无 member_call（已改写为 Type$name 自由函数调用） |
| N5 | 无匿名构造（已具名化）；RAII dispose/lift/unwind 已展开 |
| 检查期 | 树完整通过控制流/DFA/TDZ/作用域结构检查（含 defer 退化形态） |
| 输出期 | program_t 形态与下游契约一致；id 前缀残留扫描（`$t$`/`$f$` 叶逃逸报形态违约） |

## 11. 检查项清单（check-1 / check-2 分层）

| 检查项 | 机制 | 层 |
| --- | --- | --- |
| undefined name / unknown type / 内建类型名遮蔽 | scope 链 lookup 未命中 → diag | check-1 |
| void / interface 出现在值类型位置 | engine seal 门禁（既有） | check-1 |
| 表达式类型推断 | shadow 演算（engine 原语 shadow 传播） | check-1 |
| 调用签名（实参个数/类型） | `invoke` 签名校验（shadow 态，只交验签名不进被调函数体） | check-1 |
| var 初始化 / 赋值类型兼容 | `safe_cast` 结果判定 → diag | check-1 |
| 构造字段完备性 + 字段类型匹配 | 按目标类型字段表比对 | check-1 |
| if / while / 三元条件须 bool | 条件演算结果 kind 判定 | check-1 |
| return 类型匹配 | 与签名返回类型 `type_equal` | check-1 |
| 泛型约束（interface 结构判定 / F-bounded） | 实例绑定环境内求值；约束失败剔除实例体 | check-1（语义期内） |
| 装饰器表达式诊断 + 签名演算 | `check_decorator` 协议（与 exec_apply_decorator 对齐：eval-only 降级不级联、last-good 回退） | check-1 |
| 模块级 var 初值编译期可知 | §6 规则 8 形态白名单；synthetic CALL 放行（装饰器材质化），用户源码 CALL 照拒 | check-1 |
| 控制流检查（break/continue 边界等） | 结构遍历 | check-2 |
| DFA 确定性赋值（use of undefined value） | 状态演算：顺序传递/if 并集合流/循环体保守/短路右侧保守 | check-2 |
| TDZ（声明→定义区间引用） | 顺序遍历 + 声明/定义配对 | check-2 |
| 作用域树遮蔽（同名声明共存） | 顺序遍历 + 作用域树天然承载 | check-2 |
| 声明后无定义（func/var/type） | 声明/定义配对 → no definition / never defined | check-2 |
| 用户源码 `$` 禁令 | loc.synthetic==0 的 `$` 名报 reserved；合成叶豁免 | check-2 |

检查原则不变：**类型检查 = shadow 求值消费 engine 语义原语**——sema 不
重写类型规则，engine 原语在 shadow 操作数下按类型规则演算；sema 的职责
是遍历协议、error → diag 转换（不 fast-fail，本 stmt 放弃从下一 stmt
继续）、engine 没有的静态检查项。DFA 语义细节：if 两臂并集合流、循环体
赋值不提升到出口、短路右侧保守并集、捕获即拷贝按消费点检查。

## 12. 验证标准与测试基建

1. **include 扫描**：compiler 源文件只允许 `parser/`、`core/`、`diag/`
   头（脚本断言，进 CI）。
2. **纯度回归**：sema 输出后销毁全部 sema/engine 状态（sema/parser/
   context 依序），产物仍可全量遍历与序列化（ASAN 抓 use-after-free）。
3. **序列化往返**：sema 输出 to_json 不含地址（0x 形态）；JSON 重建
   等价 AST 第一版豁免，作为验收方向保留。
4. **语言子集断言**：输出 AST 中不存在 STMT_DEFER / STMT_COMPTIME_IF /
   STMT_COMPTIME_FOREACH / 泛型声明节点；STMT_VAR 与 CONSTRUCT 的 TYPE
   槽非 NULL（唯一定稿豁免：匿名构造具名化——初值是 CONSTRUCT 时类型由
   construct 的 TYPE 槽承载，属主 var 的 TYPE 槽不回填）；call 的 callee
   不再是 "." member 形态（唯一定稿豁免：N1/N2 的 `$callee` 协议调用）。
5. **golden 分层**：
   - 归一期 per-pass golden：`golden_pass(N_k, 源码) → unparse 双快照
     EXPECT_STREC 精确断言`（防 unparse fallback 掩盖漏分派），
     tests/test_pass_n1.cpp … test_pass_n5.cpp；
   - 语义期整体 golden + 语义事实断言（常量折叠值、物化实例清单、装饰器
     消费结果、剪枝决策），tests/test_phase_a.cpp；
   - 检查期诊断 golden（tests/test_phase_c.cpp）与输出期端到端 golden
     （tests/test_pass_output.cpp：final 树与产物两态一致断言）；
   - 骨架/管线独立 tests/test_pipeline.cpp。
6. **幂等回归**：同一计算单元重跑两次 unparse 一致（synth_seq 纪律守卫；
   fixpoint 表跨 run 持久——同键同 id）。
7. **产物无关安全网**：parser/engine/exec/CTFE 的 gtest + conformance
   用例集全程保绿，作为语言语义不变的回归底线。
8. **回归纪律**：每批次全量 gtest 绿 + WSL ASAN 零泄漏 + clang-format。

## 13. 源文件划分

| 文件 | 职责 |
|------|------|
| sema.c | 门面：sema_create/destroy 生命周期；sema_walk → pipeline_run、sema_emit → pipeline_output 重接线 |
| pipeline.c | 四段编排：pass 链表、arena 链交替、final arena 槽、runner 循环 |
| phase_a.c | 语义期复合体：exec-1 编译期执行环境、工作队列、不动点循环、comptime 求值/剪枝、装饰器应用、泛型物化、class 域变换（extends 展开/四钩子合成/位置构造改写/成员平铺）、固化树产出 |
| check1.c | check-1：check_expr/check_call_value 家族（shadow 演算） |
| mount.c | 不动点 id 挂载 + 显式化回填（TYPE 槽 id 叶、字面量后缀、函数 id） |
| fixpoint.c | 不动点表（id → 对象 + 展示名；类型/函数两表分立；结构化路径键） |
| pass_n1_desugar.c | N1：defer→普通 func + defer 栈 LIFO；foreach→索引 for |
| pass_n2_closure.c | N2：闭包退化 env+callee 平面形态 |
| pass_n3_lift.c | N3：局部提升 + mangling（展示名定夺，树上 id 零改写） |
| pass_n4_method.c | N4：class 方法全局化（CLASS_MEMBER 解壳）+ 类型/属性平铺 + member_call 退化 |
| pass_n5_anon_raii.c | N5：匿名具名化 + RAII dispose/lift/unwind 展开 + 构造源二分（匿名三连/类型化到位）+ trivial 分流 |
| phase_c.c | 检查期 check-2：控制流/DFA/TDZ/作用域树遮蔽 |
| pass_output.c | 输出期：id 消解 + 纯克隆 → program_t（带错守卫） |
| verify.c | 边界校验（形态契约表 + id 残留扫描） |

## 14. 架构决策记录（要点）

| 决策 | 结论 | 理由 |
|------|------|------|
| S1-S9 线性 pass 链 vs 四段模型 | 四段模型 | check/exec/comptime/物化/装饰器是交织网，线性化产出 ctfe.c 直推域这类残缺实现 |
| check-1 / check-2 分界 | 值/表达式 vs 宏观上下文 | shadow 类型计算归语义期；控制流/DFA/TDZ 归结构层，defer 已成普通 func 后检查零特判 |
| exec 复用 vs 自建求值器 | exec 是唯一编译期求值器 | exec 函数族以 ctx 为第一参数，语义期持有环境即直接复用；编译期=运行期语义一致（CTFE 哲学） |
| 融合克隆十通道 vs 归一期线性 pass | 逐 pass 单一变换 | 通道耦合 O(N²)、按名文本匹配是三次补丁的病根；per-pass golden 恢复可二分定位性 |
| 块级提升 vs 显式前向声明 | 声明/定义分离 + 严格源码序 | 提升与 comptime 可计算性撞车；check/exec 行为分裂；前向声明让语法零新增 |
| 内部 id | 混合编码（原名/id 序号），挂载与显式化同批 | 名字→对象解析固化进树；调用点改写问题架构性消失；Scan/per-site 全部收敛为 id 直查 |
| 可见性提升 vs 代码生成提升 | 分离 | 可见性随语言变更废除；N3 mangling 保留为纯形态变换 |
| synth_seq | 每取号单元独立计数器 | golden 序号稳定，上游取号量不漂移本单元 |
| 树借用文本 | mount_arena 通道 | pass arena 链交替即销毁，固化树 loc 借用文本须跨 pass 存活至输出期消解 |

# clux 编译器全量规格文档

> 对照基准快照（2026-12-01 更新，US202611280001 四段模型管线已合并）。
> 规范正文的权威来源是 docs/whitepaper/（语言规范）与 docs/sema-design.md
> （sema 实现设计）；本文件把散落规范聚合为 SDD 增量链路的统一对照基准。

# 第1章：组件定位

## 1.1 核心职责

clux 工具链（本仓库）的职责是：把 clux 源码（.cx）编译为语义正确、形态规范
的 AST 产物（program_t），移交给下游 compiler/VM（另仓库），并附带提供
CTFE 解释执行（exec）、测试（test 子命令 + conformance 用例集）、格式化与
包管理入口。

- **sema 阶段（本基准核心域）**：在 AST 上完成全部语义分析、合法性检查与
  脱糖归一化，使下游面对单一形态。
- **语言域**：类型系统（含指针/切片/数组/optional/union/enum/bitfield/
  func 泛型/interface）、类 C 值语义、单所有权 + RAII、闭包、泛型物化、
  模块系统、装饰器元编程。

## 1.2 核心输入

| 输入项 | 来源 | 说明 |
|--------|------|------|
| 源码 .cx | 用户 | lexer 输入；UTF-8；`$` 保留合成空间 |
| clux.mod | 用户/包管理 | 模块描述（含 native 段） |
| import 目标模块 | 文件系统 | walk 期解析（include 扫描） |
| ICU | 第三方 | 标识符首字符判定（u_isIDStart 排除下划线须显式补 `_`） |

## 1.3 核心输出

| 输出项 | 目的地 | 说明 |
|--------|--------|------|
| program_t | 下游 compiler/VM | 一个 module 一个；decls + strings（intern 去重） |
| 诊断 diag | 用户 | engine 托管 diag 数组；语义化错误消息；指向源码位置 |
| 可执行产物 | clux run/test | CTFE 解释执行或经下游编译 |

## 1.4 职责边界

**本仓库负责**：lexer/parser/AST、sema（检查+脱糖+emit）、engine（类型与值）、
exec（CTFE）、CLI、语言规范文档（docs/）、一致性用例集（conformance/）。

**本仓库不负责**：字节码生成与 VM 执行（下游仓库）；IDE 语义服务（vscode
插件仅语法高亮，助记符表须与 BCODE_ASM_TABLE 核对同步）。

## 1.5 核心角色

| 角色 | 职责 | 权限范围 |
|------|------|----------|
| 语言设计者 | 白皮书、sema 权威设计、验收 | docs/ 全部 |
| 编译流水线 | 阶段衔接，边界快速失败 | 不得让上游错误级联下游 |
| 下游 compiler/VM | 只消费 program_t 单一形态 | 不感知未脱糖构造 |

# 第2章：领域术语

| 术语 | 定义 | 英文 | 缩写 |
|------|------|------|------|
| 四段模型 | sema 处理架构：语义期 → 归一期 → 检查期 → 输出期 | four-stage model | - |
| 语义期 | Stage A：check-1 与 exec-1 复合交织至不动点；产语义固化树 | semantic phase | - |
| 归一期 | Stage B（N1-N5）：纯形态线性 per-pass，无语义计算 | normalization phase | - |
| 检查期 | Stage C：check-2 结构检查（控制流/DFA/TDZ/遮蔽） | verification phase | - |
| 输出期 | Stage D：id 消解 + 纯克隆输出 program_t | output phase | - |
| check-1 | 值/表达式合法性检查（shadow 类型演算），语义期内执行 | check-1 | - |
| check-2 | 宏观上下文合法性检查（控制流/DFA/TDZ/作用域遮蔽），检查期执行 | check-2 | - |
| exec-1 | 语义期内编译期执行体；exec 是唯一编译期求值器 | exec-1 | - |
| 声明/定义 | 声明引入名字与类型（值为 TDZ 未定义态）；定义绑定实体 | declaration/definition | - |
| 严格源码序 | 名字只在声明点/定义点之后可见，无跨语句预注册/提升 | strict source order | - |
| 前向声明 | 定义前显式引入名字与类型的语句（`var a: T;`/无体 func/无体类型语句） | forward declaration | - |
| 物化 | 泛型实例在语义期经 exec 真实构建 | instantiation | - |
| 脱糖 | 高层语言构造改写为下游无需感知的规范化 AST | desugaring | - |
| 退化 | 闭包转为 env struct + 自由 callee 函数的形态归一 | closure degradation | - |
| 影子值 | check 层与真值同构的类型检查用值 | shadow value | - |
| 作用域树 | 词法作用域构成的树，check 按树遍历 | scope tree | - |
| 合成空间 | `$` 前缀名字空间，用户不可进入 | synthetic namespace | - |
| synth_seq | 合成名自增序号：每取号单元单点取号、单元内幂等 | synth sequence | - |
| 内部 id/展示名 | 不动点对象的两种名字：id 是对象身份（原名或 `$t$N`/`$f$N`），永不改变；展示名是产物最终用名，输出期消解写回 | internal id / display name | - |
| 不动点表 | 语义期收尾建立的对象元数据表（id → 对象 + 展示名），随管线销毁 | fixpoint table | - |
| CTFE | 编译期函数求值，exec 的本质 | compile-time function evaluation | CTFE |
| RAII | 作用域退出自动析构（#dispose 协议 + unwind 展开） | RAII | - |
| bail | 闭包退化不可达时显式退出的语义码（-2/-3/-4） | bail code | - |
| TDZ | 暂时性死区（value 标记+首赋值清除+消费校验） | temporal dead zone | TDZ |
| 捕获表 | func 类型内嵌的闭包捕获形态（判等参与） | capture table | - |
| unwinding | break/continue/return 处按水位展开析构 | unwinding | - |

> 历史术语退役（US202611280001 切换批删除）：风格克隆（fusion clone）、通道
> （channel，emit 融合克隆的正交变换维度）、per-site 表（按引用出现点解析
> 提升项的表）、块级提升（hoisting，块内声明隐式前向可见）——均已从实现
> 中删除，仅存于历史文档。

# 第3章：角色与边界

## 3.1 核心角色

### 3.1.1 编译阶段（模块间边界）

每阶段在边界**快速失败**：lexer 只报词法错误；parser 只报语法错误；
sema walk/emit 只报语义/脱糖错误；下游只消费零诊断产物。上游有错时下游
不得产生混乱的二次错误。

### 3.1.2 模块依赖方向

core ← parser ← sema → engine → exec；sema 依赖 engine（类型判等/CTFE）
但不反向；core 头不反向依赖 parser（program.h 仅前置声明 node_t）。

## 3.2 外部系统

```mermaid
graph LR
    subgraph 本仓库
        SE[clux 工具链]
    end
    subgraph 外部
        CV[下游 compiler/VM]
        ICU[ICU]
        VS[vscode 插件]
    end
    SE -->|program_t + 字节码协议| CV
    SE -->|标识符判定| ICU
    SE -->|助记符表同步| VS
```

| 外部系统 | 接口方式 | 数据交互 | 协议 |
|----------|----------|----------|------|
| compiler/VM | program_t（C ABI） | decls + strings | 变更须六层同步、grep 旧名零残留 |
| vscode 插件 | tmLanguage.json | 助记符/关键字表 | oniguruma 验证 |

## 3.3 编译主链时序（现状）

```mermaid
sequenceDiagram
    participant CLI
    participant PAR as parser
    participant SEMA as sema(walk)
    participant EXE as exec(CTFE)
    participant EMI as sema(emit)
    participant CV as 下游

    CLI->>PAR: 解析 .cx
    PAR-->>SEMA: PROGRAM 原树
    SEMA->>SEMA: hoist 登记/类型回填
    SEMA->>EXE: 泛型物化/装饰器求值/comptime
    SEMA->>SEMA: check(名字/类型/DFA)+闭包收集
    SEMA->>EMI: 资源表齐备
    EMI->>EMI: site 表 + 融合克隆(~10 通道)
    EMI-->>CV: program_t
```

# 第4章：DFX 约束

## 4.1 性能约束

| 项 | 要求 |
|----|------|
| 字符串 append | 几何扩容，禁止精确扩容（O(n²) 退化） |
| 作用域查找 | scope 链就近命中；性能计数用数字 name + 环形槽位（热路径零查找） |
| perf 开销 | 热路径仅下标索引，每 name 固定槽位绕回 |

## 4.2 可靠性（内存）约束

| 项 | 要求 |
|----|------|
| 统一内存通道 | 全部堆内存经 allocator_t；arena 等新分配器不得私开 malloc |
| 预算保护 | allocator 跟踪 total/max bytes 超限 panic；CLUX_MEM_LIMIT 覆盖；Windows malloc 不返回 NULL 须应用层兜底 |
| 泄漏纪律 | 每批次收尾 WSL ASAN 全量回归零泄漏（PASSED 为最后一行）；死亡测试与 LSan 冲突须豁免列 |
| 容器所有权 | 容器不持有元素；持有引用元素的向量删除前须显式释放元素 |
| 生命周期陷阱 | 子 sema 销毁使 module_info 悬空；clone 用拥有深克隆/借用浅拷贝，禁止 memcpy 绕过分配器通道 |
| 句柄安全 | 句柄编码槽位+代际，释放即失效旧句柄，支持无状态查询 |

## 4.3 安全性/健壮性约束

| 项 | 要求 |
|----|------|
| NULL 回调 | 语义为"不支持"时 panic（语义化消息），不静默 fallback；OOM 在统一内存通道中也 panic |
| 错误即值 | error 是引擎级硬错误值；捕获时直接销毁子 scope 树不走 pop_scope（避免 defer 二次错误） |
| const 指针 | = 借用语义（永不释放），内部不加防御性检查，调用方保证合法输入 |
| FFI 边界 | disposable 类型禁令 |

## 4.4 可维护性约束

| 项 | 要求 |
|----|------|
| 测试基线 | 全量 gtest 绿（当前 2921）+ conformance 通过 |
| 模块拆分 | 主文件留生命周期+共享工具；expr/stmt/call 分文件；新增源文件 touch CMakeLists（禁止根目录 cmake .） |
| unparse 测试 | EXPECT_STREC 精确断言，防 fallback 掩盖漏分派 |
| golden 分层 | 归一期每 pass 单一变换 + 该 pass golden 快照；语义期单复合体 + 整体 golden + 语义事实断言（见 5.13） |
| 诊断语义化 | 错误消息描述语义问题并指向源码（合成节点透传用户源码 loc） |

## 4.5 兼容性约束

| 类型 | 要求 |
|------|------|
| 语言规范 | docs/whitepaper/ 为唯一正式文档树；vscode 高亮/白皮书/实现/测试同步 |
| 字节码协议 | 六层同步（实现/定义/测试/示例/文档/插件） |
| 语言一致性 | conformance/.cx 用 test 块自声明，作为规范的执行对照 |

# 第5章：核心能力

## 5.1 lexing/parsing

- 词法错误仅限非法 UTF-8/缺闭合引号；无效转义/空字符等产出 token 交 parser。
- 分号产生 STMT_EMPTY 占位（测试按 kind 扫描，不依赖位置断言）。
- 修饰符关键字 pattern 在被修饰 declaration 之前（tmLanguage 顺序）。

## 5.2 语义检查（check 拆层，§8）

- **check 拆分为两层**：值/表达式合法性（check-1，shadow 类型演算）在语义期
  与 exec-1 交织执行（源码形态固化树）；宏观上下文合法性（check-2：控制流/
  DFA/TDZ/作用域遮蔽）在检查期执行（归一期产物树）。defer 主体进 check-1，
  defer 退化形态进 check-2 全量结构检查（见 5.11）；诊断均指向用户源码。
- 名字解析：作用域树 + 激活符号 + 严格源码序（同名遮蔽由顺序遍历 + 作用域树
  自然处理；逐块预扫描/frame_body_block 机制已删除）。
- 类型检查：两类型判等（qualifier 静态委托、捕获表参与判等）；结构化子类型
  经复合递归泄漏防护（`*T extends *const U ⟺ T extends U` 单向门）。
- 调用交验：静态检查只交验签名，不递归进函数体。
- DFA：确定性赋值；TDZ；声明/定义配对（no definition / never defined）；
  模块级 var 初值编译期可知性校验（§8.15 形态白名单，`.&` 前向引用须声明先行）。

## 5.3 闭包与脱糖（四段模型）

- 全部脱糖在归一期线性 per-pass 完成（见 5.10）；旧"单次 emit 融合克隆
  ~10 通道按名文本匹配"架构已整体退役。
- 闭包退化协议（N2 目标形态，协议不变）：
  - `var f: $closure$f$N = .$closure$f$N{$callee = $callee$f$N}`；
  - `struct $closure$f$N { $callee: func (*$closure$f$N) -> R; }`；
  - `func $callee$f$N($env: *$closure$f$N, ...)`；体内 `$env.<name>`；
  - 调用点 `f.$callee(f.&, args)`；自递归 `$env.$callee($env, args)`。
- 形态统一：模块级函数 env 恒只含 `$callee`；owner==NULL 为正常属性；
  defer func 统一处理（非零捕获 env+callee 退化，零捕获协议零捕获形态）。
- synth_seq 每取号单元单点取号、单元内幂等；嵌套资格 AST 包含判定；
  bail -2/-3/-4 语义保留（达成路径为 id 直查 + 结构化判定）。

## 5.4 泛型（§6）

语义期物化（单态化 + 不动点循环）+ 实例体纳入检查；where 约束绑定后求值
（interface 真实构建 + 逐参判定 + 剔除）；调用点推导（实参类型合一）；参数包
绑定/展开；泛型默认值（类型/值参数）；F-bounded 约束；泛型 interface；
泛型不可前向声明（见 5.14 规则 4）。

## 5.5 RAII（§4.17）

#dispose 协议；容器析构按 kind 展开；unwind 水位管理（return 全链/
break-continue 循环体水位/do-while continue 前插 gate/foreach 元素逐轮
析构）；$ret 引用待析构绑定。

## 5.6 模块系统（M5）

modules rbtree；作用域链 global→module→closure→argument→body；
exports 为 run 阶段产出；跨模块类型引用 IMPORT→GET_MEMBER（不折叠）；方法
存 attributes（不拼符号名）。

## 5.7 装饰器

编译期计算（exec 求值，泛型按实例）；check 层诊断通道；struct 方法/FIELD/
STMT_TYPE 装饰器语义完备。

## 5.8 exec/CTFE

函数体级解释执行；TDZ；error 销毁子 scope；builtin（#typeof/#take/
#none/#some/.&/.*/deref_get 等）。

## 5.9 工具链

build/run/test/format/install/version/perf 子命令；覆盖率脚本
scripts/coverage.sh（llvm-cov）；死亡测试豁免列。

## 5.10 sema 归一化管线（四段模型）

### 5.10.1 业务规则

1. **四段顺序定死**：sema 必须按 语义期 → 归一期（N1→N2→…→N5）→ 检查期 →
   输出期 顺序执行；归一期各 pass 只做本 pass 的单一变换，禁止重排、合并或跳过；
   禁止跨阶段/跨 pass 感知（按名匹配/放行/绕行机制一律不存在）。
   - **验收条件**：对任意合法源码，诊断与产物只取决于各阶段按序执行的结果 → 无阶段间文本匹配/旁路表
   - **验收条件**：新增形态归一化特性的改动只触及对应归一期 pass 与其 golden 测试；新增语义计算特性的改动只触及语义期 → 不需要修改其他阶段

2. **AST-to-AST 树交接**：各阶段边界必须消费旧树、产出一棵新树，旧树在新树
   产出后销毁；克隆必须所有权感知（拥有深克隆/借用浅拷贝），全部堆内存经
   allocator_t 通道，禁止 memcpy 绕过分配器。
   - **验收条件**：任意阶段边界处，新树可通过 allocator 追踪完整释放、ASAN 零泄漏 → 无未追踪内存
   - **验收条件**：归一期各 pass 运行前后各 unparse 一次，输出为该 pass 期望的形态快照 → 形态可被 golden 固化

3. **语义期复合交织（check-1 & exec-1）**：语义期的语义计算由 check-1（shadow
   类型演算）与 exec-1（编译期执行）按需互相驱动，迭代至不动点（无新求值需求、
   无新物化实例）收敛。**exec 是唯一编译期求值器**——sema 不得存在第二套表达式
   求值器。
   - **验收条件**：comptime var 初值为任意编译期可计算表达式（含函数调用/构造/字符串）→ 语义期求值成功并折叠，不局限数值直推域
   - **验收条件**：语义期求值/演算失败 → ERROR 诊断指向用户源码位置，语义期立即中止 → 不进入归一期

4. **synth_seq 单点取号**：每个产生合成名的计算单元必须在自己的单一取号点分配
   合成名序号（语义期整体一个取号点；归一期每 pass 各一个）；合成名在单次编译
   单元内全局唯一；同一输入重跑产出相同合成名（单元内幂等）。
   - **验收条件**：同一计算单元对同一输入执行两次 → 合成名完全一致（EXPECT_STREC 断言）
   - **验收条件**：出现重名合成名时快速失败并报内部错误 → 不静默吞并

5. **阶段边界快速失败**：上游阶段失败时禁止进入下游阶段；归一期 pass 边界与
   各阶段出口必须校验产物形态契约（见 6.7），违约即快速失败；诊断必须指明
   失败所在的阶段/pass。
   - **验收条件**：语义期出错时归一期/检查期/输出期不执行 → 无下游二次错误
   - **验收条件**：N1 产物中仍含 defer/foreach 语法节点 → 边界校验失败，报"pass 形态违约"

6. **输出期纯克隆**：输出期只做最终树 → program_t 的纯克隆输出（含 id 消解，
   见 5.15），零其他变换；program_t 的 decls + strings（intern 去重）结构与
   下游消费协议不变。
   - **验收条件**：输出期前后 unparse 输出一致 → 无改写行为
   - **验收条件**：现有合法源码编译产物被下游正常消费 → 下游仓库零适配

7. **一次性替换无双轨**：旧融合通道与 ctfe.c 直推域已整体删除，禁止新旧双轨/
   兼容开关共存。
   - **验收条件**：git grep 旧通道标识（风格克隆十通道/closure.c 兼容层/per-site 表/Scan-A/B-C/ctfe 直推域）→ 零残留
   - **验收条件**：仓库内 sema 实现唯一 → 不存在两套可切换管线，不存在两套编译期求值器

### 5.10.2 交互流程

```mermaid
sequenceDiagram
    participant CLI
    participant API as sema 公开 API
    participant A as 语义期（check-1 & exec-1）
    participant B1 as N1 控制流脱糖
    participant B2 as N2 闭包退化
    participant B3 as N3 局部提升
    participant B4 as N4 方法全局化
    participant B5 as N5 匿名+RAII
    participant C as 检查期（check-2）
    participant D as 输出期
    participant CV as 下游 compiler/VM

    CLI->>API: walk(原树)
    API->>A: 原树
    A->>A: check-1 演算 ⇄ exec-1 执行 交织至不动点
    Note over A: comptime 求值/剪枝、装饰器应用、泛型物化、值/表达式检查
    A-->>B1: 语义固化树(旧树销毁)
    B1-->>B2: 新树(defer→普通 func；foreach→索引 for)
    B2-->>B3: 新树(全平面 env+callee)
    B3-->>B4: 新树(局部项已提升 mangled)
    B4-->>B5: 新树(member_call 已全局化)
    B5-->>C: 新树(匿名已具名+RAII 展开)
    C->>C: 控制流/DFA/TDZ/作用域结构检查
    C-->>D: 检查通过的树
    D-->>CV: program_t(纯克隆)
    Note over A,D: 任一阶段失败 → 立即返回，下游阶段不执行
```

### 5.10.3 异常场景

1. **场景：上游阶段失败级联防护**
   - **触发条件**：某阶段内部产生诊断或断言失败
   - **系统行为**：立即中止管线返回失败，后续阶段全部不执行
   - **用户感知**：诊断只含失败阶段的语义信息，无下游混乱二次错误

2. **场景：语义期交织失败**
   - **触发条件**：exec-1 编译期执行产出 error 或 check-1 演算产出真错误
   - **系统行为**：转 ERROR 诊断（指向用户源码 loc），语义期立即中止
   - **用户感知**：与运行期同文案的编译期错误（CTFE 哲学）

3. **场景：pass 形态契约违约**
   - **触发条件**：归一期 pass 产物含本 pass 应消除的构造
   - **系统行为**：边界校验快速失败，报内部一致性错误并命名 pass
   - **用户感知**：内部错误码/消息（实现 bug 类，非用户源码错误）

4. **场景：合成名冲突**
   - **触发条件**：synth_seq 产出重复合成名
   - **系统行为**：快速失败
   - **用户感知**：internal error（编号纪律违约，不可静默）

## 5.11 脱糖与 defer 全量进检

### 5.11.1 业务规则

1. **N1 产出 defer 普通 func**：N1 必须把每个 defer 脱糖为普通 **func 对象**
   （clux 中闭包与函数是同一概念——`func` 关键字语言对象），并在所属作用域全部
   退出点按 LIFO 逆序插入调用；foreach 必须脱糖为索引 for（iterable 求值一次；
   var/裸名两形态）。合成节点必须携带管线合成 loc（synthetic 标记）。
   - **验收条件**：含 defer 的源码经 N1 后，树中无 DEFER 节点、有带合成 loc 的 func 节点 → LIFO 顺序可在 golden 断言
   - **验收条件**：defer 在退出点前抛错/return 的路径 → func 仍按逆序被安排调用（语义与现行一致，conformance 固化）

2. **defer 的两层检查分界**：defer 主体的**值/表达式合法性**（类型演算/签名）
   由语义期 check-1 在源码形态上检查；defer 退化形态（普通 func + 退出点调用）
   **全量进入检查期 check-2** 的控制流/DFA/TDZ/作用域检查，禁止特判跳检或降级。
   - **验收条件**：defer 体内类型错误 → 语义期 check-1 报诊断（源码形态）
   - **验收条件**：defer 体内 TDZ 违约/未定义名/控制流违约 → 检查期 check-2 报诊断
   - **验收条件**：诊断位置指向用户源码的 defer 语句行 → loc 透传不丢失

3. **诊断指向用户源码**：检查期与归一期的输入已非用户原始形态树，但全部诊断
   必须指向用户源码位置。
   - **验收条件**：剪枝/物化/脱糖/退化路径上产生的语义诊断 → loc 落在用户源码行

### 5.11.2 异常场景

1. **场景：defer 主体检查失败**
   - **触发条件**：defer 体内存在类型不匹配（值层）或 TDZ/未定义引用（结构层）
   - **系统行为**：分别由语义期 check-1 / 检查期 check-2 按普通规则报错，管线中止
   - **用户感知**：错误消息指向源码中 defer 语句，无合成名暴露

## 5.12 残留缺口消解

1. **同层同名不同种类**：检查期必须允许同一块内不同种类的同名声明共存
   （如 struct S 与 func S），引用按种类分派。
   - **验收条件**：同块 `struct S` + `func S` → 检查通过且回归测试固化
2. **深块同名提升**：N3 提升不依赖名字扫描通道，深块同名再声明与引用正确解析。
   - **验收条件**：嵌套深块同名局部类型/函数提升后 mangled 名互不冲突 → golden 断言
3. **struct 方法体内闭包**：struct 方法体内的闭包条目必须正确进入 N2 退化与
   N3 提升链路。
   - **验收条件**：方法体内闭包捕获的产物形态完整（env+callee 平面形态）→ 下游可消费

## 5.13 测试与交付（golden 分层 + 每批次次序）

1. **归一期每 pass golden 快照**：归一期每个 pass 必须有独立 unparse golden
   测试（EXPECT_STREC 精确断言输入/输出快照，禁止 loc-text 回退掩盖漏分派）。
   - **验收条件**：破坏产物形态的改动 → 在对应 pass 的 golden 层失败，可二分定位 pass
2. **语义期整体 golden + 语义事实断言**：语义期作为复合体不设 per-pass golden，
   以整体 golden（源码 → 固化树 unparse 快照）+ 语义事实断言（常量折叠值、物化
   实例清单、装饰器消费结果）固化行为。
   - **验收条件**：comptime 折叠/if 剪枝/foreach 展开/装饰器应用/泛型物化各有整体 golden 与事实断言
3. **每批次回归纪律**：管线按批次交付（见 tasks.md），每批必须全量 gtest 绿 +
   conformance 通过 + WSL ASAN 零泄漏后才进入下一批。
   - **验收条件**：任一批次收尾三项指标齐备 → 才允许开始下一批
4. **产物断言重写**：与旧融合形态绑定的产物文本断言按新管线形态重写；与产物
   形态无关的测试（parser/engine/exec/CTFE）作为语义不变安全网保持绿。
   - **验收条件**：全部断言面向输出期产物形态 → 无断言依赖旧融合通道产物

## 5.14 声明/定义分离与严格源码序

### 5.14.1 业务规则

1. **全严格源码序可见性**：任何名字（var/func/type/union/struct/enum/interface/
   bitfield）只在其声明点或定义点之后可见；废除一切跨语句隐式前向可见机制。
   前向引用必须经显式前向声明（规则 2/3/4/5）。
   - **验收条件**：无前向声明的前向引用 → undeclared 报错，check/exec/comptime 三层行为一致
   - **验收条件**：`comptime if (a>0) { comptime var a = 1; }` → 语义期报 a 未声明

2. **var 声明/定义分离**：
   - **声明** `var a: T;`：必须有类型标注（`var a;` 报错）；注册名字与类型，
     值为 TDZ 未定义态；同名重复声明报错。comptime 变体同理。
   - **定义** `var a: T = init;` 或 `var a = init;`：定义时类型可省略（按初值
     推断）；对已声明的名字，首个定义即首赋值，推断类型须与声明类型一致；
     重复定义报错；声明后从未定义 → 检查期报 never defined。
   - **TDZ 边界**：声明到定义之间的引用 = TDZ 违约（运行期消费检查报错；
     静态侧由检查期 DFA "use of undefined value" 检出）。comptime 变体的
     同区间引用 = 语义期编译期 TDZ 报错。
   - **§8.15 收窄**：模块级 `.&` 地址常量的前向引用同样要求补前向声明——
     操作数须为源码序在前的已声明/已定义名字；check 定型为**单遍**（声明先行
     → 引用点类型恒已知）。单语句自引用维持合法——`var a: *i32 = a.&;`
     （须带类型标注）；互引用指针模式不可表达——`var a = b.&; var b = a.&;`
     中 b 在 a 的引用点未声明 → 报 undeclared。
   - **验收条件**：`var a: i32; var b = a; var a = 1;` → b 引用点报 TDZ 违约
   - **验收条件**：`var a = b.&; var b = 1;`（b 无声明）→ b 报 undeclared；
     补 `var b: i32;` 声明后 → 通过（a 单遍定型 \*i32）

3. **无体 func 即前向声明**：`func g(p: T): R;`（无函数体）声明名字与签名，
   不定义体；声明后定义前**调用合法**（静态层只交验签名）；声明的 func 无定义
   → 检查期报 no definition。局部/嵌套 func 同理。func 重复定义报错；声明签名
   与定义签名不一致报错。
   - **验收条件**：`func b(): void; func a() { b(); } func b() {}` → 通过
   - **验收条件**：`func a() { b(); } func b() { a(); }`（无声明，块级）→ a
     体内 b 报 undeclared

4. **类型自引用豁免（单语句内）与类型前向声明**：
   - **自引用豁免**：struct/union/enum 声明进入时先注册本名字的类型壳
     （不完整态）供成员引用——`struct S { next: *S; }` 指针自引用合法；值位置
     自引用报 incomplete type。
   - **类型前向声明**：无体类型语句即类型前向声明——`struct B;` / `union U;` /
     `enum E: i32;`（enum 必须携带底层类型）/ `type A;`。声明后定义前：指针
     位置可用，值位置报 incomplete type；前向声明后无定义 → 检查期报
     no definition。
   - **泛型不可前向声明**：无体泛型声明（`struct B[T];` / `func g[T](...): R;` /
     `interface I[T];` / `type A[T];`）一律在语义层报 "generic '%s' cannot be
     forward declared: a generic can only be consumed by instantiation, which
     requires a body"。
   - **验收条件**：指针自引用 struct/union → 编译通过；值位置直接自引用 →
     incomplete type 报错
   - **验收条件**：`struct A { b: *B; } struct B { a: *A; }`（B 无声明）→ a
     体内 B 报 undeclared；加 `struct B;` 前向声明 → 编译通过
   - **验收条件**：`struct B[T];`（无体泛型）→ 语义层报 cannot be forward declared

5. **闭包前向声明与捕获收紧**：闭包经 var 声明形态前向声明——
   `var f: func |捕获表|(): R;` 声明，后文 `var f = func |...| ...;` 定义。
   捕获保持定义点快照语义：捕获的名字必须在闭包定义点已定义（延迟捕获绑定
   废止）；相互捕获已被 signature_equal 判等拒绝（维持）。
   - **验收条件**：`var f = func |...| { return g(); }`（g 为后定义 var）→
     报 g 未定义；先声明 g 后定义 f 再定义 g → 通过

6. **模块级相互递归天然成立（不变式声明）**：模块级 func 定义 = 签名安装 +
   体延迟执行，模块级 func 相互递归无提升也已成立。块级相互递归必须显式声明。
   - **验收条件**：模块级 `func a() { b(); } func b() { a(); }` → 通过

### 5.14.2 异常场景

1. **场景：显式声明前的前向引用**
   - **触发条件**：语句引用了源码序后方定义的名字且无前向声明
   - **系统行为**：undeclared 报错（三层一致）
   - **用户感知**：明确指出名字未声明，提示使用前向声明

2. **场景：声明后定义前的 TDZ 引用**
   - **触发条件**：var 声明（或 comptime 声明）后、定义前引用
   - **系统行为**：comptime 于语义期报编译期 TDZ；普通 var 由检查期 DFA
     检出 use of undefined value，漏网处运行期消费检查兜底
   - **用户感知**：错误指向引用点，说明值尚未定义

3. **场景：前向声明无定义**
   - **触发条件**：func var 声明后全编译单元无定义
   - **系统行为**：检查期报 never defined / no definition
   - **用户感知**：错误指向声明点

## 5.15 不动点内部 id 协议

类型对象（clux_type_t）与函数对象（clux_function_t）是语义期演算产生的
**编译期不动点**：语义期收尾建立**不动点表**（sema 内部），树上类型/函数
引用点固化为**内部 id**；归一期提升类 pass 移动对象时展示名可变而 id 永不
变；输出期消解 id 为最终展示名写回。内部 id 与展示名分离是本协议核心。

### 5.15.1 业务规则

1. **与 5.10.1 的界定**：不动点表是语义期单调累积的元数据（性质同
   type_results），非 engine 临时状态或 sema 流状态；5.10.1 禁止的是
   "按名匹配决定放行/绕行"的行为分支，id 是**对象身份的引用固化**。
   - **验收条件**：归一期 pass 代码中不存在"名字是否命中某表则绕行/放行"
     的行为分支；id 查表仅用于引用解析
   - **验收条件**：不动点表随管线销毁，不逃逸 sema 层

2. **id 编码（混合形态）**：原生类型（i32 等）与具名类型（struct/union/enum/
   interface/泛型实例名）**原名即 id**，零分配零 mangling；复合类型（[N]T/[]T/
   *T/?T/qualifier/func 类型/tuple 等）按首次固化序分配 `$t$N`；函数对象分配
   `$f$N`。函数表条目键 = 结构化路径键（定义点块帧串联，`#b` 帧块级隔离）。
   id 一经分配**永不改变、永不复用**；取号单点（phase_a 收尾分配器）。
   - **验收条件**：同一编译单元内同一对象恒得同一 id；树克隆不改变 id
   - **验收条件**：golden 中原生/具名类型位置呈原名，仅复合/函数位呈 `$t$N`/`$f$N`

3. **挂载点（语义期收尾一次性固化，check-1 成功后）**：
   - var/形参/捕获/返回的 **TYPE 槽**缺失时回填 id 叶（含推断显式化：按绑定的
     类型对象直查表）；
   - CONSTRUCT 根 TYPE 槽（匿名构造具名化产物已在语义期产生）；
   - CALL callee 与函数定义名挂函数 id；泛型实例名折叠位 = 实例名（具名 id）；
   - **字面量后缀显式化同批**：无后缀整数字面量按绑定类型补类型名后缀
     （`var a = 1;` → `1i32`）。
   - **验收条件**：语义期出口树中 TYPE 槽非空（可推断位全覆盖）；无后缀整数
     字面量按绑定类型补齐后缀

4. **$closure 协议吸收**：`$closure$M`/`$callee$M` 旧"内部名=展示名合一"协议
   被本协议吸收——退化为函数走 `$f$N` id（孤立移动），`$env` 首参与 `$callee`
   字段协议形态保留；`$closure$...` 展示名合成推迟到输出期消解。
   - **验收条件**：N2 产物中退化函数以 `$f$N` 为 id，退化调用点零文本匹配

5. **展示名演化与孤立移动**：id→展示名映射存于不动点表；N2/N3/N4 提升类
   pass 孤立移动对象时只改表内展示名，树上 id 叶**零改写**。
   - **验收条件**：N3 提升局部函数后，调用点节点字节不变（golden 断言）

6. **输出期消解**：输出期纯克隆前/中，全部 id 叶消解为最终展示名（display
   优先、键尾段回退）；消解后产物不含任何 id 叶。
   - **验收条件**：program_t 与下游消费协议零变更（id 不出现在产物中）
   - **验收条件**：verify 输出期契约含"id 前缀残留扫描"（`$t$`/`$f$` 叶逃逸
     到输出报形态违约）

7. **前向声明壳的生命周期兼容**：未 seal 的前向声明壳（5.14 规则 4）不进入
   挂载（值位置已由 incomplete type 拦截）；定义补完后按具名类型原名 id 参与
   后续固化。

### 5.15.2 异常场景

1. **场景：id 叶逃逸到输出**
   - **触发条件**：输出期消解遗漏（新挂载点未登记消解）
   - **系统行为**：verify 形态契约快速失败
   - **用户感知**：internal error（形态违约），不产出坏 program_t

2. **场景：id 引用对象已摘除**
   - **触发条件**：语义期物化摘除后树上残留引用
   - **系统行为**：不发生——挂载发生在语义期收尾（摘除完成后），时间序天然排除
   - **用户感知**：无（结构性排除）

# 第6章：数据约束

## 6.1 命名约束（三分法规范）

| 规则 | 形态 | 示例 |
|------|------|------|
| 用户命名钩子 | `__name__` | `__dispose__` |
| 合成空间 | `$` 前缀，用户禁入（check 报错） | `$closure$f$1`、`$defer$1`、`$iter` |
| 连接消歧 | `$` 中缀 + 统一自增 id（synth_seq，**每取号单元单点取号**） | `main$aaa$1` |
| 协议键 | `protocol` 键落合成空间，同名用户标识符放行并存 | `$callee`/`$env` vs 用户 `callee`/`env` |

## 6.2 类型系统约束

| 约束 | 内容 |
|------|------|
| interface 位置限定 | 仅 extends 宾语（`T: Interface`），不可作变量/字段/参数类型 |
| 所有权编码 | 运行期零标志；type kind + type_t.ownership 正交字段 |
| 类型 seal | 全类型 seal 完整性机制；void 天然不完整防御；`*void` 替代 opaque |
| 捕获表判等 | func 类型含捕获表 → 互捕被类型判等拒绝（块级闭包互递归不支持，定稿） |

## 6.3 值语义约束（exec 视角定稿）

类 C 值语义：赋值/传参/返回/闭包捕获一律 copy；var 是唯一例外（匿名 move
具名化）；不存在引用赋值。

## 6.4 AST 约束

- 两层 AST：声明本体归 expression、装饰器归 statement 包装层。
- 语法等价构造不建独立 AST 节点（语义差异推迟到 sema）。
- children 手工维护（parent 关联/删除由调用方负责）。

## 6.5 emit 形态约束（下游契约）

| 约束 | 内容 |
|------|------|
| 单一函数形态 | 下游只面对 env+callee 形态（无真闭包/普通函数分叉） |
| 顶层形态 | 提升项已 mangled 到模块级；匿名构造已具名化 |
| 零合成残留 | 用户可见 namespace 无 `$`；剪枝/comptime 求值已固化 |
| 字符串常量 | 全部进 program strings（intern 去重，稳定借用） |

## 6.6 测试数据约束

| 约束 | 内容 |
|------|------|
| 临时文件 | CLUX_TEST_TMP_DIR（build/tmp），禁系统临时目录 |
| 产物断言 | EXPECT_STREC 精确文本对比；探针代码不入库（调研后删） |
| 回归纪律 | 每批次全量 gtest + WSL ASAN 零泄漏 + clang-format |

## 6.7 管线阶段边界形态契约

| 边界（完成后） | 树必须满足的形态约束 |
|---|---|
| 语义期 | 无 comptime var/if/foreach 构造（求值已固化）；无未物化泛型形态（实例已物化并入树）；装饰器求值应用已固化；全树通过值/表达式合法性检查（check-1） |
| N1 | 无 DEFER/FOREACH 语法节点（defer→带合成 loc 的普通 func、foreach→索引 for） |
| N2 | 闭包仅存 env+callee 平面形态（`$closure$f$N`/`$callee$f$N`/`$env`） |
| N3 | 模块作用域外无局部类型/函数声明（提升项已 mangled 至模块级） |
| N4 | 无 member_call（已改写为 Type$name 自由函数调用） |
| N5 | 无匿名构造（已具名化）；RAII dispose/lift/unwind 已展开 |
| 检查期 | 树完整通过控制流/DFA/TDZ/作用域结构检查（含 defer 退化形态；诊断已产出则管线中止） |
| 输出期 | program_t 形态与 6.5 下游契约一致（decls + strings intern）；id 前缀残留扫描（`$t$`/`$f$` 叶逃逸报形态违约） |

- **验收条件**：每个边界契约有对应 golden 快照/边界断言 → 违约即快速失败
- **验收条件**：6.5 emit 形态约束在输出期产物上逐条成立 → 下游契约不变

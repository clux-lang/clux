# clux 编译器全量规格文档

> 对照基准快照（2026-12-10 更新，US202612090001 洋葱管线（§5.18）已合并；
> US202611280001 四段模型语义不变，组织重述为洋葱层链）。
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
| 归一期 | Stage B（洋葱七层：desugar→closure→lift→method→anon→lifecycle→hoist）：纯形态线性 per-layer，无语义计算 | normalization phase | - |
| 洋葱管线 | sema 管线的层组装模型：pkg {ast, arena} 自内向外逐层流转（§5.18） | onion pipeline | - |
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
| out 限定符 | 完全类似 const/volatile 的类型限定符，表达「已分配未初始化」的静态 must-init 契约——显式 `var x: out T = undefined;` 与 `*out T` 形参必须在离场/返回前完全初始化；只在局部 var 声明与形参指针间接位合法；经成员访问递归传播；编译期标注，检查期结束后擦除 | out qualifier | - |
| TDZ | 暂时性死区——动态初始化状态轴：`var a: T = undefined;` 显式引入；四通道消解（逐字段/整体/拷贝构造/指针委托 out 参数）；读未消解报错；隐式(undefined)离场免检、显式 out 离场 must-init | temporal dead zone | TDZ |
| out 指针（\*out T） | 指向未初始化目标的指针（指针间接位限定符组合）——必写且写前禁读，函数返回前必须履行；**仅在函数形参位合法**；判等严格、extends `*T` 单向降级；编译期标注，检查期结束后擦除为 `*T` | out pointer | - |
| must-init 契约 | 显式 out 与 `*out` 形参的强制初始化义务：返回/离场前经封闭集合（`.*=` 或转传 `*out` 形参 / 逐字段+整体+拷贝构造通道）履行，全路径语义；隐式 `undefined` 免检 | must-init contract | - |
| 时序门 | out 与 const 的组合语义——未初始化时可写一次（出生），首赋值即 const 锁定点，之后禁再赋值 | timing gate | - |
| 签名清除 | 调用点向 `*out` 形参传入 TDZ 目标后，函数返回即无条件清除调用点 TDZ 标记（整体委托清整体、字段级委托只清 field_tdz 位）——零跨函数分析，只看签名；委托单通道 `x.&`（取址=TDZ 豁免+隐式 TDZ 改写门） | signature-driven TDZ clear | - |
| 捕获表 | func 类型内嵌的闭包捕获形态（判等参与） | capture table | - |
| unwinding | break/continue/return 处按水位展开析构 | unwinding | - |
| class | 带不变式与行为的复合类型：值语义 + 方法/子类型/生命周期钩子/封装性；以类型身份参与类型系统，退出鸭子判定 | class | - |
| extends | class 间编译期复用：父类成员迁移至扩展类声明头部；仅方法可覆盖，属性遮罩；无运行期父子类概念 | extends | - |
| pub | class 成员公有前缀；无前缀默认私有；无 protected；struct 无可见性 | public | - |
| 钩子默认合成 | 四生命周期钩子（\_\_init\_\_/\_\_init_copy\_\_/\_\_assign\_\_/\_\_dispose\_\_）在无显式定义时由编译器按逐字段递归语义合成；显式定义覆盖 | hook default synthesis | - |
| 平凡性 | 类型构造期推导的编译期元数据：非 class 且全部成员/元素/载荷平凡（任意嵌套深度）→ 平凡；class 一律非平凡。生命周期通道按平凡性分流——平凡 memcpy/无操作，非平凡逐成员递归经钩子（连续平凡区段可合并 memcpy 块优化） | triviality | - |
| 封装性 | class 成员的类内/类外二元可见边界；构造点经参数开放私有字段初值是唯一类外触达通道 | encapsulation | - |
| struct | 纯数据记录：仅数据字段 + `...` 嵌入 struct + 鸭子互赋；无方法/子类型/钩子/运算符重载/可见性；字段可含 class 值形态（宿主自动非平凡，生命周期走逐字段递归通道）；平凡 struct 生命周期 = memcpy/无；cunion 禁 class 值形态（`*A` 指针借用合法）；tag union 允许 class 变体（平凡性按变体聚合，dispose/copy 按活跃 tag 派发变体钩子） | struct | - |
| 形态固化 | mount 挂载期把隐式语义调用点（运算符/链族/静态调用/判等）整节点改写为普通函数调用（fixpoint id 名字叶 + 操作数前置）的行动；产物对后端零语义残留 | call-site fixation | - |
| $eq 合成函数 | sema 按需为未定义 `__eq__` 的 struct/class 合成的逐字段比较函数（合成名带 `$` 中缀，fixpoint 登记，幂等）；字段递归规则——有 `__eq__` 调钩子、无钩子递归合成、指针字段按地址比较 | synthesized $eq function | - |
| 消减 | 语义构造在进入后端前被改写为后端原生等价物的统称；特指 magic 全家在 mount 的消减（US202612140001） | elimination | - |
| 模块图 | 以入口 .cx 为根、沿 import/reexport 语句构成的有向依赖图；节点=模块，边=import/reexport 依赖；编译顺序为其拓扑序（US202612160001） | module graph | - |
| 规范路径 | 分隔符归一（统一正斜杠）、`.`/`..` 段消解后的模块文件绝对路径；模块的唯一 key（US202612160001） | canonical path | - |
| circular import | 模块图中出现环（含 reexport 边构成的环）时的诊断名；本阶段一律报错拒绝（US202612160001） | circular import | - |
| 定义方模块 | 泛型模板（或任意符号）声明所在的模块；跨模块实例化的物化体归属该模块（US202612160001） | defining module | - |
| 实例化请求 | 跨模块泛型使用点产生的（模板名+实参）二元组；由编排层路由至定义方模块的 fixpoint 机构化（US202612160001） | instantiation request | - |
| reexport | `export * from "path"` 语句；把目标模块已导出符号经本模块传递导出（US202612160001） | reexport | - |
| 会话级 modules 注册表 | 所有权归编译会话（engine context 会话拥有者）的模块注册表；同一会话内多个求值 context 共享同一张表；注册（建表项）与填充（内容写入）两阶段分离；消费者只读（US202612170001） | session-scoped modules registry | - |
| 编译档位 | build 命令的编译配置预设——debug（默认）与 release（--release），决定优化级别与调试信息；警告集两档一致（§5.28 规则 3） | build profile | - |
| 编译模式 | build 命令的产物形态——现仅 bin（可执行，默认且唯一）；cdylib/staticlib 及 `--mode` 选项随 C API 导出系统缺口暂缓另立项（§5.28 规则 4） | build mode | - |
| 致命项 | build 编译调用中强制追加、不可被 CFLAGS 覆盖的编译选项——`-std=c11` 与 cluxrt include 路径（§5.28 规则 2） | non-overridable flags | - |
| 铺平 | 参数包实例化时在语义期物化中将 rest 形参展开为 N 个具体形参的编译期变换；实例化展开（白皮书 §6.4）在 C 后端的承载形态（§5.29，US202612170004） | flattening | - |
| keep 标记 | FUNC_DECL 节点上的保活标记；三来源——用户 `[[#keep()]]`、合成/协议产生点显式打标、pub 自动打标；随 REBUILD 克隆免费传播；终态可达性分析的 root；反射消费实体打 keep 即豁免（#519 契约）（§5.30，US202612180001） | keep marker | - |
| orig 名 | FUNC_DECL 节点上穿透 mangling 的「原名」；自动附着（源码名/合成语义名）或用户 `[[#name("x")]]` 显式覆盖；unused 警告与 cbe `/* orig */` 注释的取名来源（§5.30，US202612180001） | orig name | - |
| unused（未使用） | 终态树上不可达（不在任何 keep 标记节点的引用闭包内）的函数状态；产出 warning（报 orig 名）+ cbe `__attribute__((unused))` 标注；产物保留（不剪枝）（§5.30，US202612180001） | unused | - |
| 级联抑制 | 死实体传递闭包只报根的警告纪律——A 仅被已死 B 引用时不对 A 二次警告（§5.30，US202612180001） | cascade suppression | - |
| 终态可达性分析层 | classdown 后终态树上的只读分析层：roots = keep 标记集合，函数名表 + 单遍 BFS 判 unreachable；不改树结构，仅产 warning 与 unused 标注（§5.30，US202612180001） | final-tree reachability analysis layer | - |
| decorate_func 物化趟 | sema decorate 层对声明位 func/方法装饰器的编译期应用通道——exec-1 求值 wrapper → invoke 得包装闭包值 → 自 func 值 ast 载体回溯闭包体 AST → 与被饰声明 AST 重塑为新 FUNC_DECL 重绑原名（态 a 终态）（§5.32，US202612190002） | decorate_func materialization pass | - |
| 双实体协议 | func 装饰器重塑产物两实体形态——原体改名（`$decorated$` 前缀）保体 + 新体重绑原名引用原体，防自引用死循环（§5.32，US202612190002） | dual-entity protocol | - |
| 捕获静态化门禁 | 包装闭包捕获值的编译期可知性约束（与 var 面 D1 solidify 同一约束族）——func 值→静态替换、字面量→inline、运行期值→ERROR（§5.32，US202612190002） | capture solidification gate | - |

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
| 测试基线 | 全量 gtest 绿（当前 3298）+ conformance 通过 |
| 模块拆分 | 主文件留生命周期+共享工具；expr/stmt/call 分文件；新增源文件 touch CMakeLists（禁止根目录 cmake .） |
| unparse 测试 | EXPECT_STREC 精确断言，防 fallback 掩盖漏分派 |
| golden 分层 | 归一期每层单一变换 + 层产品 golden 快照（过程验证层，1' 归因删除原则）；语义期单复合体 + 整体 golden + 语义事实断言；重构形态闸门 = 黑盒端到端语料（见 5.13） |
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
- 关键字表含 `class`/`extends`/`pub`（与 lexer keyword 表一致；标识符冲突用例回归）。
- struct 成员解析收窄：只接受数据字段与 `...` 嵌入；func 成员/属性/子类型出现 → 语法层报错。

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
- DFA：确定性赋值；TDZ；无体 func 声明定义配对（no definition）；
  模块级 var 初值编译期可知性校验（§8.15 形态白名单，`.&` 前向引用须声明先行）。

## 5.3 闭包与脱糖（四段模型）

- 全部脱糖在归一期线性 per-layer（洋葱层链，见 5.10/§5.18）完成；旧"单次 emit
  融合克隆 ~10 通道按名文本匹配"架构已整体退役。
- 闭包退化协议（closure 层目标形态，协议不变）：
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
绑定/展开；泛型不可前向声明（见 5.14 规则 4）；**实例化的 C 后端形态
按 §5.29 物化期铺平**（`...Args` rest 形参展开为 N 个 `$` 前缀具体形参，
exec 运行期 pack 绑定与 cbe 铺平通道正交）。
- **验收口径（US202612170004）**：参数包函数实例化产物同时满足 exec
  （行为不变）与 cbe（§5.29 铺平形态）两侧验收。
- **实例化归属（US202612160001）**：跨模块使用点的物化体归属**定义方
  模块**（实例化请求路由协议，详见 §5.23）；单文件时代物化体一律拼进
  当前编译单元的隐式归属作废。

## 5.5 RAII（§4.17）

#dispose 协议；容器析构按 kind 展开；unwind 水位管理（return 全链/
break-continue 循环体水位/do-while continue 前插 gate/foreach 元素逐轮
析构）；$ret 引用待析构绑定。
- **钩子宿主迁移**：生命周期钩子（四钩子）与析构展开的宿主类型为 class
  （struct 声明钩子 → 报错；class 声明钩子 → 合法且按 §5.16 合成协议生效）。
- **到位构造源形态收窄**：var/return/实参槽的到位构造源必须是显式类型化
  构造 `.T{...}`；匿名构造 `.{...}` 一律物化为匿名值走完整值语义
  （出生 `__init__` → `__init_copy__` → `__dispose__`，匿名对象的代价），
  不再铺平到位；平凡复合铺平与否无观察差异，不受此约束。

## 5.6 模块系统（M5，US202612160001 扩写）

- **多模块编译**：模块以**规范路径**为唯一 key、文件 stem 为展示名；入口
  模块展示名仍为 "main"（入口文件 stem 的特例，行为兼容）；依赖模块先于
  使用方编译（拓扑序，叶子先行）。模块图与 import 路径规则详见 §5.20。
- **exports 时机（M5 遗留裁决）**：依赖模块的符号表/导出面在**使用方
  sema 编译期之前**就绪（拓扑序保证）——「sema 编译期需查被导入符号但
  exports 在 run 后产出」的时序矛盾由**编译顺序**消除。
- **既有基建不变式保留**：modules rbtree（**归属升级为会话级共享，
  engine context 唯一拥有 + exec-1 只读共享，§5.26**）；作用域链
  global→module→closure→argument→body；跨模块类型引用
  IMPORT→GET_MEMBER（不折叠）；方法存 attributes（不拼符号名）。

## 5.7 装饰器

编译期计算（exec 求值，泛型按实例）；check 层诊断通道；class 方法 /
struct·class 字段 / STMT_TYPE 装饰器语义完备（字段元信息属 struct/class，
方法元信息属 class）。

## 5.8 exec/CTFE

函数体级解释执行；TDZ；error 销毁子 scope；builtin（#typeof/#take/
#none/#some/.&/.*/deref_get 等）。
- **行为魔法方法派发宿主为 class**：`__add__`/`__len__`/`__call__`/
  `__deref__` 等运算符/调用/内建族宿主归 class；struct 声明魔法方法 →
  报错（struct 运算全部内建）。
- **消减时序（US202612140001）**：magic 调用点在 mount 固化后进入 exec →
  exec 消费普通调用形态；运行期回退协议仅作 CTFE 兜底保留（§5.19 规则 7）。
- **`==` 钩子优先（行为级变更）**：带 `__eq__` 的 class 判等从「引擎内建
  逐字段比较（钩子被引擎槽位遮蔽）」修正为「钩子优先」→ exec 与 cbe 行为
  统一（既有观察等价断言逐例归因）。

## 5.9 工具链

build/run/test/format/install/version/perf 子命令；覆盖率脚本
scripts/coverage.sh（llvm-cov）；死亡测试豁免列。
- **build 多文件聚合（US202612160001）**：`clux build <entry.cx> --emit-c
  -o <dir>` 入口仍为单个 .cx 文件；内部按模块图（§5.20）聚合编译，输出
  每模块一对 .c/.h（§5.25——统一位于 `out/src/` 下且目录与源码同构，
  模块间 include 带 `src/` 前缀）。

## 5.10 sema 归一化管线（四段模型）

### 5.10.1 业务规则

1. **四段顺序定死**：sema 必须按 语义期 → 归一期（desugar→closure→lift→
   method→anon→lifecycle→hoist）→ 检查期 → 输出期 顺序执行（洋葱管线的层
   安装序即四段序，§5.18）；归一期各层只做本层的单一变换，禁止重排、合并或
   跳过；禁止跨阶段/跨层感知（按名匹配/放行/绕行机制一律不存在）。
   - **验收条件**：对任意合法源码，诊断与产物只取决于各阶段按序执行的结果 → 无阶段间文本匹配/旁路表
   - **验收条件**：新增形态归一化特性的改动只触及对应归一层与其 golden 测试；新增语义计算特性的改动只触及语义期 → 不需要修改其他阶段

2'. **AST-to-AST 树交接（pkg 重述）**：各层边界消费旧 pkg、产出新
   pkg，旧 pkg 在新 pkg 产出后销毁（树与块内存同灭，§5.18.1）；克隆必须
   所有权感知（拥有深克隆/借用浅拷贝），全部堆内存经 allocator_t 通道，
   禁止 memcpy 绕过分配器——全部保持。
   - **验收条件**（保持）：任意层边界 ASAN 零泄漏零悬空
   - **验收条件**（增强）：快照断言从 per-pass unparse 升级为端到端
     黑盒逐字节比对（见 5.18.4 规则 11）

3. **语义期复合交织（check-1 & exec-1）**：语义期的语义计算由 check-1（shadow
   类型演算）与 exec-1（编译期执行）按需互相驱动，迭代至不动点（无新求值需求、
   无新物化实例）收敛。**exec 是唯一编译期求值器**——sema 不得存在第二套表达式
   求值器。
   - **验收条件**：comptime var 初值为任意编译期可计算表达式（含函数调用/构造/字符串）→ 语义期求值成功并折叠，不局限数值直推域
   - **验收条件**：语义期求值/演算失败 → ERROR 诊断指向用户源码位置，语义期立即中止 → 不进入归一期

4. **synth_seq 单点取号**：每个产生合成名的计算单元必须在自己的单一取号点分配
   合成名序号（语义期整体一个取号点；归一期每层各一个）；合成名在单次编译
   单元内全局唯一；同一输入重跑产出相同合成名（单元内幂等）。
   - **验收条件**：同一计算单元对同一输入执行两次 → 合成名完全一致（EXPECT_STREC 断言）
   - **验收条件**：出现重名合成名时快速失败并报内部错误 → 不静默吞并

5'. **层边界快速失败（unwind 重述）**：上游层失败禁止进入下游层
   （§5.18.2 规则 6）；各层出口 verify 契约按层名分派（见 6.7）；诊断
   必须指明失败层名（语义化名，见 5.18.5）。
   - **验收条件**：语义期出错时归一期/检查期/输出期不执行 → 无下游二次错误
   - **验收条件**：desugar 层产物中仍含 defer/foreach 语法节点 → 边界校验失败，报"层形态违约"

6. **输出期纯克隆**：输出期只做最终树 → program_t 的纯克隆输出（含 id 消解，
   见 5.15），零其他变换；program_t 的 decls + strings（intern 去重）结构与
   下游消费协议不变。
   - **验收条件**：输出期前后 unparse 输出一致 → 无改写行为
   - **验收条件**：现有合法源码编译产物被下游正常消费 → 下游仓库零适配

7. **一次性替换无双轨**：旧融合通道与 ctfe.c 直推域已整体删除，禁止新旧双轨/
   兼容开关共存。
   - **验收条件**：git grep 旧通道标识（风格克隆十通道/closure.c 兼容层/per-site 表/Scan-A/B-C/ctfe 直推域）→ 零残留
   - **验收条件**：仓库内 sema 实现唯一 → 不存在两套可切换管线，不存在两套编译期求值器

8. **组织等价与历史归档（US202612090001 洋葱化）**：
   - **组织等价**：现行管线（线性静态表 8 pass）平移为洋葱层后，对全量
     黑盒语料输出逐字节等价（§5.18.4 规则 11）。
   - **归档 ①**：`g_pipeline` 静态表与表位 golden seam——`pipeline_run_upto
     (last_pass_id)` 表位截断、`pipeline_pass_count`/`pipeline_pass_name`
     表位族——被 install/wrap 组合（§5.18.3）取代；测试侧 golden seam
     由 `pipeline_onion_run`（层名截断签名，sema_internal.h，不对外安装）
     承载，产品头零表位残留。
   - **归档 ②**：runner 侧 identity 移交 absorb 特判（"out==cur 且 next
     有分配 → pass_arena_absorb 并入 prev" 三分支）——pkg 协议（§5.18.1
     规则 3）将原位修改的分配归属内化为层责任，特判随洋葱引擎落地删除。
   - **验收条件**：`git grep` absorb/表位族标识于产品头文件 → 零残留

9. **终态可达性分析层（US202612180001 v2）**：classdown 之后、output
   之前挂单遍可达性分析层（层表新行）；层性质为只读分析 + 诊断产出 +
   unused/orig 标注，不改树结构。其余四段模型语义不变（输出期保持纯
   克隆零变换——v1 曾修订的「输出期剪枝」已随整体回退废除）；分析层
   规则面见 §5.30。
   - **验收条件**：分析层前后树结构不变（仅新增 unused/orig 标注）→
     下游产物不受影响

### 5.10.2 交互流程

```mermaid
sequenceDiagram
    participant CLI
    participant API as sema 公开 API
    participant A as 语义期（check-1 & exec-1）
    participant B1 as desugar 层（控制流脱糖）
    participant B2 as closure 层（闭包退化）
    participant B3 as lift 层（局部提升）
    participant B4 as method 层（方法全局化）
    participant B5 as anon 层（匿名具名化）
    participant B6 as lifecycle 层（RAII/unwind 展开）
    participant B7 as hoist 层（块提升）
    participant C as 检查期（check-2）
    participant D as 输出期
    participant CV as 下游 compiler/VM

    CLI->>API: walk(原树)
    API->>A: 原树
    A->>A: check-1 演算 ⇄ exec-1 执行 交织至不动点
    Note over A: comptime 求值/剪枝、装饰器应用、泛型物化、值/表达式检查
    A-->>B1: pkg(语义固化树, 旧树销毁)
    B1-->>B2: 新 pkg(defer→普通 func；foreach→索引 for)
    B2-->>B3: 新 pkg(全平面 env+callee)
    B3-->>B4: 新 pkg(局部项已提升 mangled)
    B4-->>B5: 新 pkg(member_call 已全局化)
    B5-->>B6: 新 pkg(匿名已具名)
    B6-->>B7: 新 pkg(RAII/unwind 已展开)
    B7-->>C: 新 pkg(块提升收口)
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

3. **场景：层形态契约违约**
   - **触发条件**：归一期某层产物含本层应消除的构造
   - **系统行为**：verify 边界校验按层名分派快速失败，报内部一致性错误并命名层（语义化层名）
   - **用户感知**：内部错误码/消息（实现 bug 类，非用户源码错误）

4. **场景：合成名冲突**
   - **触发条件**：synth_seq 产出重复合成名
   - **系统行为**：快速失败
   - **用户感知**：internal error（编号纪律违约，不可静默）

## 5.11 脱糖与 defer 全量进检

### 5.11.1 业务规则

1. **desugar 层产出 defer 普通 func**：desugar 层必须把每个 defer 脱糖为普通 **func 对象**
   （clux 中闭包与函数是同一概念——`func` 关键字语言对象），并在所属作用域全部
   退出点按 LIFO 逆序插入调用；foreach 必须脱糖为索引 for（iterable 求值一次；
   var/裸名两形态）。合成节点必须携带管线合成 loc（synthetic 标记）。
   - **验收条件**：含 defer 的源码经 desugar 层后，树中无 DEFER 节点、有带合成 loc 的 func 节点 → LIFO 顺序可在 golden 断言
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
2. **深块同名提升**：lift 层提升不依赖名字扫描通道，深块同名再声明与引用正确解析。
   - **验收条件**：嵌套深块同名局部类型/函数提升后 mangled 名互不冲突 → golden 断言
3. **class 方法体内闭包**：class 方法体内的闭包条目必须正确进入 closure 层退化与
   lift 层提升链路。
   - **验收条件**：方法体内闭包捕获的产物形态完整（env+callee 平面形态）→ 下游可消费

## 5.13 测试与交付（golden 分层 + 每批次次序）

1. **白盒 golden 降级为过程验证层（1‘，US202612090001）**：归一期各层的
   unparse 快照断言（EXPECT_STREC）是过程验证层而非重构约束——按"1’归因删除"
   原则处置：真实调用点与层产品共用同一路径的白盒用例可删；层产品/机制测试
   保留。重构的形态闸门由黑盒端到端语料承担（规则 3'）。
   - **验收条件**：删除白盒 golden 冒烟例不改变黑盒判据文件 → 过程验证层可自由增删
2. **语义期整体 golden + 语义事实断言**：语义期作为复合体不设 per-layer golden，
   以整体 golden（源码 → 固化树 unparse 快照）+ 语义事实断言（常量折叠值、物化
   实例清单、装饰器消费结果）固化行为。
   - **验收条件**：comptime 折叠/if 剪枝/foreach 展开/装饰器应用/泛型物化各有整体 golden 与事实断言
3. **黑盒基线与收尾三件套（3'，US202612090001）**：重构开工条件是先冻结黑盒
   端到端语料（成功通道 + 诊断通道，判据文件入库）；每批次收尾三件套 = 全量
   gtest 绿 + WSL ASAN 零泄漏 + 黑盒判据零 diff。
   - **验收条件**：任一批次收尾三件套齐备且黑盒四判据文件零 diff → 才允许开始下一批
4. **产物断言重写**：与旧融合形态绑定的产物文本断言按新管线形态重写；与产物
   形态无关的测试（parser/engine/exec/CTFE）作为语义不变安全网保持绿。
   - **验收条件**：全部断言面向输出期产物形态 → 无断言依赖旧融合通道产物

## 5.14 声明/定义分离与严格源码序

### 5.14.1 业务规则

1. **全严格源码序可见性**：任何名字（var/func/type/union/struct/enum/interface/
   bitfield）只在其声明点或定义点之后可见；废除一切跨语句隐式前向可见机制。
   前向引用必须经显式前向声明（规则 2/3/4/5）。
   - **边界注记（2026-12-16 裁决）**：源码序约束作用于声明语句、签名与
     初始化器位置（含规则 2 的 §8.15 收窄位）；函数/方法**体**的名字解析
     面向全模块已登记签名集（模块级 func 定义 = 签名安装 + 体延迟执行，
     见规则 6）——体内引用后文模块级符号不属违约，显式前向声明在此
     形态下是可选风格而非义务。此分野对 C 输出友好：cbe 前置声明序
     按需合成 C 前向声明（§5.18 cbe 可见性映射/前置声明序）。
   - **验收条件**：无前向声明的前向引用 → undeclared 报错，check/exec/comptime 三层行为一致
   - **验收条件**：`comptime if (a>0) { comptime var a = 1; }` → 语义期报 a 未声明

2. **var 定义形态统一（原「声明/定义分离」按 2026-12-15 裁决改写）**：
   - **无初始化器语法删除**：`var a: T;` 不再支持。原「声明」语义由
     `var a: T = undefined;` 显式承接——TDZ 化定义 + 首赋值消解（TDZ 轴，
     §5.17.1 规则 6）；显式 must-init 用 `var a: out T = undefined;`
     （§5.17.1 规则 7）。
   - **定义** `var a: T = init;` 或 `var a = init;`：定义时类型可省略（按初值
     推断）；同名重复定义报错（同作用域，维持）。**never defined 检查对 var
     消亡**（无声明态即无「声明后从未定义」；func 的 no definition 检查保留）。
   - **TDZ 边界**：`undefined` 定义到首赋值之间的引用 = TDZ 违约（检查期
     DFA "use of undefined value" 检出，运行期消费检查兜底）；签名清除
     （§5.17.1 规则 9）是 TDZ 清除的显式机制之一。comptime 变体同理
     （语义期编译期 TDZ 报错）。
   - **§8.15 收窄**：模块级 `.&` 地址常量的前向引用维持单遍定型协议——
     操作数须为源码序在前的已定义名字；单语句自引用维持合法——
     `var a: *i32 = a.&;`（须带类型标注）；互引用指针模式不可表达——
     `var a = b.&; var b = a.&;` 中 b 在 a 的引用点未定义 → 报 undeclared。
   - **验收条件**：`var a: i32;` → 编译错误（无初始化器语法删除，文案引导
     用 `= undefined` 或 `= out`）。
   - **验收条件**：`var a: i32 = undefined; var b = a; a = 1;` → b 引用点报
     TDZ 违约。
   - **验收条件**：`var a = b.&; var b = 1;` 中 b 未定义 → b 报 undeclared。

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

5. **闭包前向声明与捕获收紧（2026-12-15 形态迁移）**：闭包经 var 声明形态
   前向声明——`var f: func |捕获表|(): R = undefined;`（显式 undefined 定义），
   后文首赋值 `f = func |...| ...;` 即消解。捕获保持定义点快照语义：捕获的
   名字必须在闭包定义点已定义（延迟捕获绑定废止）；相互捕获已被
   signature_equal 判等拒绝（维持）。指针模式前向声明同理——
   `var b: i32 = undefined; var a = b.&; b = 1;` 维持单遍定型协议
   （§8.15 收窄语义不变，仅形态迁移）；互引用指针模式仍不可表达。
   - **验收条件**：`var f: func |g|(): i32 = undefined; ... f = func |g| ...;`
     → 通过。
   - **验收条件**：`var b: i32 = undefined; var a = b.&; b = 1;` → 通过
     （a 单遍定型 \*i32）。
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

2. **场景：undefined 定义后首赋值前的 TDZ 引用**
   - **触发条件**：var `= undefined` 定义（或 comptime 变体）后、首赋值前引用
   - **系统行为**：comptime 于语义期报编译期 TDZ；普通 var 由检查期 DFA
     检出 use of undefined value，漏网处运行期消费检查兜底
   - **用户感知**：错误指向引用点，说明值尚未定义

3. **场景：前向声明无定义**
   - **触发条件**：func 声明后全编译单元无定义（var 无此检查——无初始化器
     语法已删除，无声明态即无 never defined）
   - **系统行为**：检查期报 no definition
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
   id 一经分配**永不改变、永不复用**；取号单点（语义期收尾分配器）。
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
   - **验收条件**：closure 层产物中退化函数以 `$f$N` 为 id，退化调用点零文本匹配

5. **展示名演化与孤立移动**：id→展示名映射存于不动点表；closure/lift/method
   等提升类层孤立移动对象时只改表内展示名，树上 id 叶**零改写**。
   - **验收条件**：lift 层提升局部函数后，调用点节点字节不变（golden 断言）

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

## 5.16 struct 与 class 架构分离

语言在声明点区分「纯数据记录」（struct）与「带不变式的类」（class）。
struct 是纯数据：只含数据字段、鸭子互赋合法；平凡 struct 生命周期 =
memcpy/无，含 class 字段的 struct 自动非平凡、生命周期走逐字段递归通道
（平凡性由类型构造期推导）。class 携带行为与不变式：方法/子类型/生命
周期钩子/封装性，以类型身份（而非字段结构）参与类型系统。

### 5.16.1 class 声明规则

1. **class 声明**：新关键字 `class` 必须声明一个复合类型，成员可含
   数据字段、属性（var 静态成员，见条款 6）、方法（func 成员）、子类型
   （嵌套类型声明）、生命周期钩子。class 必须维持值语义（赋值/传参/
   返回 = 按值复制），内存模型必须与字段顺序拼接布局一致（与 struct
   同布局规则）。
   - 验收条件：`class C { x: i32; func m() ... }` → 声明成功，`C` 值可复制传递
   - 验收条件：class 嵌套声明 + 方法调用 + 值传递 → 全链与既有值语义一致（lifecycle 层 RAII/unwind 零波及）

2. **构造协议**：class 的出生必须统一走构造函数（`__init__`）。
   - 验收条件：class 具名字段构造 `.C{.x=1, .y=2}` → 编译报错（禁止形态）
   - 验收条件：class 位置式构造 `.C{1, 2}` → 合法，语义为 `__init__` 调用（实参→形参→字段）
   - 验收条件：构造实参与 `__init__` 签名不符（缺参/多参/类型不符）→ 报签名错误

3. **默认构造合成**：class 无显式 `__init__` 时，编译器必须合成默认构造
   函数——全部字段（含私有）按声明序作参数 + 逐字段赋值；**仅字段入
   合成签名**——属性与方法不入（字段 = 实例存储，见条款 6）。私有字段
   经构造参数传入初值合法（构造点开放），构造完成后类外访问关闭。
   - 验收条件：`class C { a: i32; } ` + `.C{5}` → a=5，无显式 `__init__` 亦可构造
   - 验收条件：合成构造对私有字段的初值传入 → 合法；构造后类外读/写该私有字段 → 报可见性错误

4. **生命周期四钩子默认合成**：`__init__`/`__init_copy__`/`__assign__`/
   `__dispose__` 四钩子在无显式定义时必须全部由编译器合成；合成语义必须
   **递归**——字段为 class 时经该字段类型的对应钩子完成（不可假定字段
   不是 class）：
   - `__init_copy__` 合成 = 逐字段 copy（字段为 class 递归经其 `__init_copy__`）
   - `__assign__` 合成 = 逐字段 assign（字段为 class 递归经其 `__assign__`）
   - `__dispose__` 合成 = 逐字段 dispose（字段为 class 递归经其 `__dispose__`）
   - 验收条件：`class Outer { inner: Inner; }`（Inner 有显式 `__dispose__`）→ Outer 值析构时 Inner 的 `__dispose__` 被递归调到
   - 验收条件：合成体对全非 class 字段允许行为等价优化（copy/assign 退化 memcpy、dispose 退化无操作）——优化不得改变可观察语义
   - 验收条件：任一钩子显式定义 → 覆盖合成版本，合成体不生成

5. **显式钩子覆盖**：用户显式定义的任一钩子应当取代合成版本（如深拷贝
   `__init_copy__`、自定义资源释放 `__dispose__`）。
   - 验收条件：显式 `__init_copy__` 定义后，复制调用用户体而非逐字段合成体

6. **成员语法二分——字段与属性（2026-12-05 裁决）**：class 体内数据
   成员必须按语法形态二分：
   - **字段（实例存储）**：无 `var` 关键字，`x: i32;` 形态。每实例一份
     存储参与布局拼接；是合成 `__init__` 的全部参数与赋值目标；四钩子
     合成面仅覆盖字段。
   - **属性（类型命名空间全局值）**：`var x: i32 = 123;` 形态（类静态
     变量语义），**必须有初始化器**——无初始化器即编译报错（静态值
     无值可注册）；不占实例布局；可见性二元制（§5.16.2）同样覆盖。
   - **方法**：func 成员是一类特殊属性（函数形态成员，类型命名空间）。
   - **member_call 双形态**：`a.b()` 中 b 为方法 → 归约
     `typeof(a)::b(a.&)`（方法挂类型命名空间，接收者转指针入参）；b 为
     函数类型字段/属性 → 归约 `(a.b)()`（先取成员值再调用）。
   - 验收条件：`class C { x: i32; }` → x 为字段，入实例布局与合成 `__init__` 签名（`a: i32;` 无 var 形态）
   - 验收条件：`class C { var x: i32; }`（无初始化器）→ 编译报错（class attribute requires an initializer）
   - 验收条件：`class C { var x: i32 = 1; }` → x 为属性，经 `C::x` 访问，不占实例布局
   - **编译期实现形态（2026-12-07 裁决，退化第一步）**：属性与子类型
     在编译期平铺展开为模块级声明（合成名 `C$x`/`C$T`，`$` 中缀合成
     规范），`C::x`/`C::T` 引用改写为合成名——「类型命名空间全局值/
     嵌套类型」的语义由编译期平铺承载（设计见全量 design.md §2.10），
     源语言层访问形态不变。

### 5.16.2 封装性规则

1. **可见性二元制**：class 成员可见性必须为二元（公有/私有），以 `pub`
   前缀标记公有，无前缀默认私有；不设 protected。可见性覆盖数据字段、
   方法、子类型、属性四类成员。
   - 验收条件：类外（含其他类型方法体、模块级语句）访问无前缀成员 → 报可见性诊断
   - 验收条件：类内（方法体/钩子体）访问任意成员（含私有）→ 合法
   - 验收条件：`pub` 修饰的成员类外访问 → 合法

2. **struct 无可见性**：struct 是纯记录，全部成员公开；`pub` 于 struct
   成员必须报错。
   - 验收条件：`struct S { pub var x: i32; }` → 编译报错

3. **构造点开放条款**：合成默认构造将私有字段转为构造参数——私有字段
   的初值可以在构造点传入，这是类外触达私有字段的唯一通道（经
   `__init__` 一层赋值，保证封装性）。
   - 验收条件：类外 `.C{priv_val}` 传入私有字段初值 → 合法；后续读写 → 报可见性错误

### 5.16.3 extends 复用规则

1. **extends 声明**：新关键字 `extends`；仅允许 `class` extends `class`。
   语义为**编译期成员迁移**：父类全部成员（字段/方法/子类型/属性，含
   私有）迁移至本类声明头部。无运行期父类/子类概念——只有小类与扩展
   后的大类；class 内存模型与 struct 一致（迁移字段顺序拼接）。
   - 验收条件：`class B extends A { ... }` → B 体内可用 A 全部成员（含私有）
   - 验收条件：`struct S extends ...` 或 `class C extends 某struct` → 编译报错
   - 验收条件：`class A extends B;`（无体声明带 extends）→ parser 报错
     （声明只是占位协议，继承信息只属于定义——2026-12-08 裁决）
   - 验收条件：extends 宾语是无体前向声明壳 → 语义期报错（基类必须是有体定义）
   - 验收条件：extends 链环（`class A extends A` / 链间互指）→ 语义期报错
   - 验收条件：extends 链深度超 64 → 语义期报错（静态栈防御）

2. **方法与属性可覆盖/遮罩（2026-12-05 裁决修订）**：extends 时同名
   **方法**覆盖合法（覆盖体为扩展大类的方法）；同名**属性**（类型可
   不同）对父类形成**遮罩**——类重写语义：属性是类型命名空间全局值，
   遮罩不触实例布局，子类后写者胜；同名字段/子类型冲突必须报错
   （保证内存布局稳定）。
   - 验收条件：`class B extends A` + B 定义与 A 同名方法 → 覆盖生效
   - 验收条件：B 定义与 A 同名属性（类型可不同）→ 遮罩生效（子类属性胜，基类属性不入子类）
   - 验收条件：B 定义与 A 同名字段 → 编译报错

### 5.16.4 `...` 嵌入分野规则

1. **嵌入域**：`...` 嵌入（成员展开）适用域必须收窄：
   - struct 可在任意位置 `...` 嵌入 struct → 合法（纯展开）
   - class 可 `...` 嵌入 struct → 合法（数据复用）
   - class `...` 嵌入 class / struct `...` 嵌入 class → 必须报错
   - 验收条件：`class C { ...S; }`（S 为 struct）→ 合法，字段平铺展开
   - 验收条件：`...C`（C 为 class）于任意宿主 → 编译报错

### 5.16.5 平凡性与生命周期通道规则

1. **平凡性推导**：编译器必须在**类型构造期**为每个类型推导「平凡/
   非平凡」标志（编译期类型元数据——零运行期标志、值布局不变）：
   - 平凡 ⟺ 非 class 且全部成员/元素/载荷平凡（任意嵌套深度递归推导）
   - class 一律非平凡（即使四钩子全为合成退化——class 走类型身份制
     + 构造协议，与平凡 memcpy 通道互斥）
   - 指针、内建标量、slice 平凡
   - 验收条件：`struct S { var a: A; var n: i32; }`（A 为 class）→ 声明合法，S 递归推导为非平凡
   - 验收条件：`[N]A`/`?A`/tuple 持有 class → 合法，容器自动非平凡（无需单独禁令/规则）

2. **生命周期通道分流**：copy/assign/dispose 执行通道必须按平凡性分流：
   - 平凡类型 = memcpy/无操作（现状语义）
   - 非平凡类型 = 逐成员递归——class 成员经其对应钩子（`__init_copy__`/
     `__assign__`/`__dispose__`），非平凡容器成员递归展开，**连续平凡
     区段可合并为 memcpy 块**（优化不得改变可观察语义）
   - 验收条件：非平凡 struct 互赋 → class 字段经 `__assign__`，平凡字段 memcpy 块
   - 验收条件：`?A` 复制 → engaged 时经 `A.__init_copy__`，非 engaged 无操作
   - 验收条件：`[N]A` 析构 → 逐元素经 `A.__dispose__`

3. **鸭子互赋通道分流条款**：鸭子互赋域维持 struct↔struct（字段表判等）。
   字段表判等 ⟹ 两端字段类型逐一相同 ⟹ **两端平凡性必然一致**（平凡性
   由结构完全决定，「一端平凡一端非平凡」的组合在判等下不存在）。
   - 验收条件：平凡 struct↔struct 鸭子互赋维持现状 memcpy 语义
   - 验收条件：含 class 字段的同构 struct 互赋 → 鸭子判等通过 + 执行走非平凡递归（class 字段经钩子）

4. **鸭子构造源的 class 字段出生**：结构化构造源（匿名构造/点构造）中
   的 class 字段槽只允许两种来源——位置式构造 `.C{...}`（经 `__init__`）
   或同类型值（经 `__init_copy__`）；字面异型直通必须报错。
   - 验收条件：构造源中 class 字段槽为字面值/异型值 → 报构造协议错误（防钩子绕过缺口复发）

5. **union/cunion 域（2026-12-05 裁决修订——tag union 放开）**：
   - **tag union 允许 class 值形态成员**（含容器嵌套 `[N]A`/`?A` 任意
     深度）；class 指针形态 `*A` 同样合法。理由：tag union 携带运行时
     判别，析构/copy 时可知真正生效的负载变体——dispose/copy 按活跃
     tag 于 is 判定链内派发变体钩子（`__dispose__`/`__init_copy__`），
     正确性有解；平凡性按变体成员聚合（任一变体非平凡 → 整体非平凡）；
     非平凡 tag union 变体切换须先析构旧活跃变体再出生新变体。
   - **cunion 维持禁令**：cunion 类型构造期严格禁止 class 值形态成员
     （含容器嵌套任意深度）；`*A` 指针借用合法。理由：cunion 无判别
     信息，析构时无法确定真正生效的成员，钩子派发无正确解；非平凡
     载荷放入无判别的重叠内存语义不成立。
   - 验收条件：`cunion U { var a: A; }`（A 为 class）→ 编译报错
   - 验收条件：cunion 字段经容器嵌套 class 值形态 → 编译报错
   - 验收条件：tag union 变体为 class（含 `[N]A`/`?A` 嵌套）→ 合法，
     宿主非平凡，析构/copy is 判定链按活跃变体派发钩子
   - 验收条件：union/cunion 字段 `var a: *A;` → 合法（借用不触发钩子）

6. **构造源形态二分（匿名物化 vs 类型化到位）**：非平凡复合的构造源
   必须按语法形态二分——
   - **匿名构造 `.{...}` = 物化一个匿名值**：`var foo: T = .{ .a = .A{...} }`
     （T 为 struct、A 为 class）严格两阶段——①临时出生：class 字段槽
     `.A{...}` 经 `A.__init__`；②复制到目标位：非平凡递归，字段 a 经
     `A.__init_copy__(foo.a.&, anno.a.&)`；③临时析构：字段 a 经
     `A.__dispose__`。**这是明确的匿名对象的代价**——匿名形态的语义
     就是「造一个值再用它」，必经完整值生命周期。
   - **显式类型化构造 `.T{...}` = 目标位构造指令**：`var foo = .T{ .a = .A{...} }`
     直接在目标位逐槽构造——`.A{...}` 直接在 foo.a 位经 `A.__init__`
     出生，无中间临时，`__init_copy__`/`__dispose__` 不触发。
   - 验收条件：`var foo: T = .{ .a = .A{...} }` → 三连序列 `__init__` → `__init_copy__` → `__dispose__` 依序可观察
   - 验收条件：`var foo = .T{ .a = .A{...} }` → 仅 `__init__` 一次，`__init_copy__`/`__dispose__` 不触发
   - 平凡复合下铺平与两阶段无观察差异（无钩子），不受本条约束；实现层保持自由

7. **FFI 边界非平凡禁令 + `*void` 通道（2026-12-05 裁决）**：
   - **声明层拒绝非平凡**：`cfunc`/`extern` 函数签名的形参与返回类型
     拒绝非平凡类型（判定统一走 §5.16.5-1 trivial 推导），出现即编译
     错误。理由：C 侧无法执行 clux 的生命周期协议（析构与拷贝构造都是
     钩子派发）。**内部实现不禁止**——clux 侧 FFI 包装函数的函数体可
     操作非平凡值，公开签名必须平凡。
   - **`*void` 平凡/非平凡通道**：`*void` 本身平凡（指针恒平凡），是
     非平凡数据跨越 FFI/线程边界的显式协议——擦除类型即用户显式接管
     生命周期。堆上 class 对象协议：FFI 申请得 `*void` → `as *T` 定型
     → 手工调 `__init__`；释放反向：手工调 `__dispose__` → `as *void`
     → FFI 释放。多线程传 class 对象同理借由 `*void` 传递。
   - **disposable 谓词退休（批 3 落地，2026-12-05 裁决）**：旧
     「FFI 边界拒绝需要析构的类型」的 disposable 判定由本 trivial 门禁
     取代——非平凡 ⊇ 需析构（class 一律非平凡），disposable 谓词删除，
     统一走 §5.16.5-1 trivial 推导。
   - 验收条件：`extern cfunc f(g: Guard): void`（Guard 非平凡）→ 编译报错
   - 验收条件：`extern cfunc f(g: *Guard): void` / 形参与返回值为 `*void` → 合法
   - 验收条件：clux 侧包装函数体内操作非平凡值 → 合法（仅签名受限）

8. **构造钩子 self 门禁（2026-12-15 改写）**：`__init__`/`__init_copy__` 的
   self 形参**强制 `*out T`**（指针间接位，§5.17.1 规则 3 白名单放行）——
   出生语义 = 目标未初始化、must-init 全路径完全初始化后才能 return（履行
   封闭集合见 §5.17.1 规则 8，字段消解按 §5.17.1 规则 6 四通道）；
   `__assign__`/`__dispose__` 的 self 形参**保持 `*T`**——赋值目标已初始化/
   析构先读。**TDZ 整体赋值 = 构造语义（2026-12-15 二次裁决，不设
   assign 禁令）**：self 处于 TDZ 时 `self.* = another.*;` 派发
   `__init_copy__`（§5.17.1 规则 11 构造出生）；`__init_copy__` 内递归
   自陷是合理的用户责任。
   - 验收条件：`__init__` 声明为 `*T` self → 编译错误（类型不兼容，文案含迁移引导）
   - 验收条件：`*out T` self 上 must-init/字段消解规则生效（全字段初始化才能 return）
   - 验收条件：构造钩子内 `self.* = another.*;`（self 处于 TDZ）→ 放行，
     派发 `__init_copy__`（构造语义，无禁令）
   - 验收条件：构造钩子内 self 处于局部 TDZ 时 `g(self)`（g 形参 `*T`）→
     编译错误（局部 TDZ 不逃逸函数边界，§5.17.1 规则 9）

9. **raii 组合成产物类型化（2026-12-15 改写）**：lifecycle 层退化形
   `var a: T = undefined; T::__init__(a.&, ...)` 与构造系合成体
   （`$init$`/`$copy$`/`$copy$<dst>$<src>`）的签名与产物直接携带 out 类型，
   由类型系统放行——检查期按名前缀豁免通道维持删除。构造系合成体目标签名
   统一 `*out T`（§5.17.1 规则 11）；`$assign$`/`$dispose$` 首参保持 `*T`
   （目标已初始化）；`$tmp$` 退化 var 类型层保持 T（TDZ 由 DFA assigned
   承载）。
   - 验收条件：豁免表删除后 lifecycle 层退化形仍通过检查（类型驱动放行——
     callee 签名首参 `*out T` 时检查器在实参演算前对目标置位）
   - 验收条件：`$copy$<dst>$<src>` 合成体首参类型化，跨型按字段转交语义不变

### 5.16.6 interface 专用规则

1. **interface 约束域**：interface 必须转为 class 专用——仅 class 可作为
   泛型约束的满足者；struct 无行为可约束，自然退出。
   - 验收条件：泛型约束 `T: SomeInterface` + T 实参为 class 满足者 → 合法
   - 验收条件：struct 作为 interface 约束满足者 → 报约束不满足

### 5.16.7 生命周期递归交互流程

```mermaid
flowchart TD
    A[class 值出生] -->|位置构造| B{显式 __init__?}
    B -->|是| C[调用自定义构造]
    B -->|否| D[合成默认构造<br/>全字段参数+逐字段赋值]
    C --> E[出生完成]
    D --> E
    E --> F[复制/赋值/析构]
    F --> T{类型平凡性<br/>类型构造期推导}
    T -->|平凡| U[memcpy/无操作]
    T -->|非平凡| V[逐成员递归<br/>class成员→其对应钩子<br/>连续平凡区段合并memcpy块]
    V -->|copy| G{显式 __init_copy__?}
    G -->|否| H[合成: 逐成员递归<br/>class成员→其__init_copy__]
    V -->|assign| I{显式 __assign__?}
    I -->|否| J[合成: 逐成员递归<br/>class成员→其__assign__]
    V -->|dispose| K{显式 __dispose__?}
    K -->|否| L[合成: 逐成员递归<br/>class成员→其__dispose__]
    H --> M[可优化: 全非class成员退化memcpy]
    J --> M
    L --> N[可优化: 全非class成员退化无操作]
```

### 5.16.8 异常场景

1. **场景：具名字段构造 class**
   - 触发条件：`.C{.x=1}` 且 C 为 class
   - 系统行为：编译期拒绝
   - 用户感知：构造协议错误诊断（提示位置式构造）

2. **场景：类外访问私有成员**
   - 触发条件：member access 命中无 `pub` 前缀成员且访问点在本类型体外
   - 系统行为：编译期拒绝（sema 可见性检查通道）
   - 用户感知：可见性诊断（指明成员名与宿主类型）

3. **场景：extends 同名字段/子类型冲突**
   - 触发条件：扩展类声明与被扩展类同名的字段/子类型
   - 系统行为：编译期拒绝
   - 用户感知：布局冲突诊断（仅方法与属性可覆盖）

3a. **场景：extends 同名属性遮罩（合法形态，2026-12-05 裁决）**
   - 触发条件：扩展类声明与被扩展类同名的属性（类型可不同）
   - 系统行为：编译期放行——基类属性副本不入子类（子类后写者胜），`B::x` 解析到子类属性；基类 `A::x` 不受影响
   - 用户感知：类静态值重写语义——子类同名属性遮罩父类属性

4. **场景：`...` 嵌入 class**
   - 触发条件：`...C` 且 C 为 class（任意宿主）
   - 系统行为：编译期拒绝
   - 用户感知：嵌入域诊断

5. **场景：class 参与鸭子互赋**
   - 触发条件：class↔class 或 class↔struct 的隐式互赋
   - 系统行为：编译期拒绝（safe_cast 鸭子判定域不含 class）
   - 用户感知：类型不兼容诊断（class 赋值要求类型严格相等）

6. **场景：cunion 字段含 class 值形态**
   - 触发条件：`cunion U { var a: A; }`（A 为 class，含容器嵌套 `[N]A`/`?A` 任意深度）
   - 系统行为：编译期拒绝（cunion 域检查）
   - 用户感知：字段域诊断（提示用 `*A` 指针借用）；`var a: *A;` 合法

6a. **场景：tag union 变体为 class（合法形态）**
   - 触发条件：tag union 变体含 class 值形态（含 `[N]A`/`?A` 嵌套）
   - 系统行为：编译期放行；宿主平凡性按变体聚合（任一变体非平凡 → 整体非平凡）；dispose/copy 按活跃 tag 于 is 判定链内派发变体钩子（`__dispose__`/`__init_copy__`）；变体切换先析构旧活跃变体再出生新变体
   - 用户感知：钩子语义与 struct 含 class 字段一致——析构/复制自动按活跃变体生效

7. **场景：构造源中 class 字段字面直通**
   - 触发条件：结构化构造源中 class 字段槽为字面值/异型值（绕过 `__init__`/`__init_copy__`）
   - 系统行为：编译期拒绝（构造协议检查）
   - 用户感知：构造协议错误诊断（提示位置式构造 `.C{...}` 或经同类型值复制）

8. **场景：非平凡 struct 鸭子互赋**
   - 触发条件：字段表判等通过且含 class 字段（两端平凡性必然一致）
   - 系统行为：编译期放行；执行走非平凡递归通道——class 字段经 `__init_copy__`/`__assign__`，连续平凡区段 memcpy 块
   - 用户感知：互赋语义与平凡场景一致，钩子自动生效

9. **场景：FFI 签名含非平凡类型**
   - 触发条件：`cfunc`/`extern` 函数签名的形参或返回类型为非平凡类型
     （class 值形态、含 class 成员/变体的聚合）
   - 系统行为：编译期拒绝（声明层 trivial 门禁）；判定统一走 trivial
     正交字段，check 与 exec 两侧消息逐字一致
   - 用户感知：非平凡诊断（提示经 `*void` 通道显式接管——擦除类型即
     显式接管生命周期）；`*T`/`*void` 形态合法；clux 侧包装函数体内
     操作非平凡不受限

## 5.17 out 限定符重设计——out 与 TDZ 解耦（US202612150001）

> （原为：5.17 out 指针与 TDZ 类型化（US202612080001）——三形态协议整体推翻，
> 本章按两轴正交模型整体重写）
>
> out 从独立类型包装建模改为类似 const/volatile 的**类型限定符**（静态契约轴），
> 与 TDZ（动态状态轴）解耦。out 进关键字表维持；运行期 out 指针 = 普通指针，
> 纯编译期契约，运行期语义零变化（硬约束，擦除趟保证）。

### 5.17.1 业务规则

1. **两轴正交模型（定稿钉死）**：
   - **TDZ 轴（动态状态）**：`var a: T = undefined;` 引入 TDZ；读未消解报错
     （检查期 DFA 检出，运行期消费检查兜底）；消解通道见规则 6。
   - **out 轴（静态契约）**：out 是完全类似 const/volatile 的**限定符**，表达
     「已分配未初始化」，只约束 **must-init**——显式 `var x: out T = undefined;`
     与 `*out T` 形参必须离开作用域 / 函数返回前完全初始化。out 不承载字段
     消解语义（字段消解归 TDZ 轴）。
   - **耦合点唯一**：函数形参 `*out T`——指针指向的 TDZ 目标（TDZ 轴）+
     必须履行的初始化契约（out 轴）。调用点按签名清除 TDZ，被调方受
     must-init 约束，零跨函数分析。
   - **验收条件**：`func f(p: *out i32)` 声明通过解析且类型层可构造（qualifier 字段编码）。
   - **验收条件**：`var x: out T = undefined;` 通过解析（局部 var 位白名单放行）。

2. **访问契约三元组（维持）**：指针中缀修饰符槽承载三类正交契约——
   `*const T` 禁写 / `*volatile T` 禁优化 / `*out T` 必写且写前禁读。
   - **验收条件**：`*out` 与 `*const`/`*volatile` 解析路径一致（同一修饰符槽）。

3. **位置白名单门禁（新）**：out 限定符只在两位置合法：
   - **局部 var 声明**：`var x: out T = undefined;`（必须显式 `= undefined`）；
   - **函数形参指针间接位**：`*out T`。
   其余位置全禁止：形参直接 `out <type>`、字段位、返回值位、闭包捕获、
   容器元素位（slice/`[N]T`/tuple 元素）、out 不叠加（`out out T` 非法）。
   **判决看解析后的 type 对象**是否结构上含 out 限定符，不看源码表面语法——
   类型别名（`type P = *out i32;`）只新增作用域内可见名（Value 对象），不改变
   Type 对象，**无法洗白**，使用点按 type 对象结构判定拦截。
   - **验收条件**：`var x: out i32 = undefined;` / `func f(p: *out i32)` → 合法。
   - **验收条件**：`func f(x: out i32)` 形参直接 out → 编译错误（位置违约）。
   - **验收条件**：class/struct 字段 `f: *out i32;` / 返回值 `*out T` / 闭包捕获 → 编译错误。
   - **验收条件**：`type P = *out i32; var b: P = undefined;` → 编译错误（别名洗白拒绝，type 对象结构判定）。

4. **`*out T` 仅形参门禁（新）**：非参数场景指向 out 的指针一律禁止——
   局部定义 `var b: *out i32 = ...;` 拒绝（返回值/字段/闭包同理，规则 3）。
   理由：局部 out 指针别名复合字段后调用点整体清除无法同步清除该别名的
   静态 out 属性（需全局别名分析，违背 O(1) 约束）。
   **表达式中间态不受限**：`a.data.& : *out i32` 合法——qualifier 传播的
   自然产物，但**只能流向 out 形参**（实参位），不能落入任何存储位置。
   - **验收条件**：`var b: *out i32 = a.data.&;` → 编译错误（局部定义拒绝）。
   - **验收条件**：`f(a.data.&)`（f 形参 `*out i32`）→ 合法（中间态流向形参）。

5. **qualifier 传播（新）**：out 经成员访问递归传播，机制同 const vtable
   field 槽位委托（§5.16.5 先例）：
   `t: out T ⟹ t.a: out i32 ⟹ t.a.&: *out i32`（嵌套 `t.a.b` 同理）。
   传播**不放松读检查**：读未初始化字段仍报 TDZ 错（两轴正交——out 传播
   是静态契约传导，TDZ 读检查独立生效）。`#out` 内建的职责由三条规则联合
   覆盖：①传播使 `t.a.&` 天然类型匹配；②取地址 = TDZ 豁免行为（`.&` 不算
   DFA 读消费）；③隐式 TDZ 改写门兜底（规则 9）。
   - **验收条件**：`t: out T = undefined;` 下 `t.a.&` 推断为 `*out <字段类型>`。
   - **验收条件**：`t.a` 在字段 TDZ 未消解时被读 → 编译错误（传播不放行读）。

6. **TDZ 消解四通道收口（新）**：复合类型 TDZ 消解通道封闭为四种：
   ①逐字段赋值；②整体赋值；③拷贝构造；④**指针委托给 out 参数**。
   委托支持两级粒度，粒度跟着委托目标走，可定位子目标自然递归：
   - **整体委托**：`f(x.&)`（f 形参 `*out T`）→ 清除 x 的整体 TDZ；
   - **字段级委托**：`f(x.data.&)`（f 形参 `*out F`）→ 只清 `x.data` 的
     field_tdz 位，其余字段不受影响。
   - **验收条件**：`f(x.data.&)` 后读 x 的其它未消解字段 → 编译错误（只清目标位）。
   - **验收条件**：`f(x.&)` 后读 x → 合法（整体消解）。

7. **显式 out 与隐式 TDZ 不等价（新）**：
   - **隐式 TDZ** `var x: T = undefined;`：离场**免检**（未初始化离开作用域
     放行），但读未消解仍报错；
   - **显式 out** `var x: out T = undefined;`：离场未初始化**拒绝**
     （must-init），判定按全路径语义（与检查期 DFA 确定性赋值同粒度：
     if/else 双分支都初始化才算；循环体内赋值不算；do-while 首轮算）。
   - **验收条件**：`var x: T = undefined;`（无 out）函数结束未初始化 → 放行。
   - **验收条件**：`var x: out i32 = undefined;` return 前未初始化 → 编译错误。
   - **验收条件**：`if c { x = 1; } else { x = 2; }`（x 显式 out）→ 合法
     （全路径履行）。

8. **must-init 履行契约（保留，封闭集合）**：持有 `*out T` 形参的函数返回前
   必须履行，履行方式封闭为两种：①`p.* = v` 直接赋值；②转传给另一个
   `*out` 形参。存容器/存字段/返回等逃逸形态**不算履行**。
   - **验收条件**：函数 return 前既未 `.*=` 也未转传 → 编译错误 must-init 诊断。
   - **验收条件**：`p.* = v` 后再读 `p.*` 合法（先赋值后读）。
   - **验收条件**：`p.*` 在履行前被读 → 编译错误（写前禁读）。

9. **签名清除与单通道委托（保留+改写+二次裁决强化）**：调用点向 `*out` 形参传入 TDZ
   目标 → 函数返回后调用点**无条件清除** TDZ/字段 TDZ 标记（只看签名，零
   跨函数分析）；签名不匹配（TDZ 地址传普通 `*T` 形参）→ 拦截。
   **局部 TDZ 逃逸门（2026-12-15 二次裁决）**：**局部 TDZ 是函数局部状态**，
   不允许逃逸函数边界——`*T` 形参契约 = **非 TDZ** 值地址；`*out T` 形参
   契约 = TDZ **或**非 TDZ 值地址（接收时整体视为 TDZ 传入、义务转移），
   即 TDZ 值地址的**唯一合法逃逸通道**。拒接面覆盖一切局部 TDZ 源：普通
   undefined 变量、复合未消解字段、**构造钩子内处于局部 TDZ 的 self**。
   逃逸门的外在表现钉死三条（2026-12-15 补充裁决）：
   ① 局部 TDZ **不允许 return**——return 是读语义，TDZ 值离场的这条通道
   同样被拒（TDZ 读检查拦截，无需新检查）；
   ② 局部 TDZ 参数传递**视作完全 TDZ**——传 `*out T` 即整体视为 TDZ
   传入、义务转移（接收方帧 assigned=0 起步）；
   ③ `=` 派发 `__init_copy__` 还是 `$assign$` 取决于赋值目标**当前**是否
   处于 TDZ（规则 11 构造语义派发）。
   `#out` 内建删除，委托**单通道**收口为 `x.&`：
   - **取地址 = TDZ 豁免**：`.&` 不算 DFA 读消费（地址转交非值读取）；
   - **隐式 TDZ 改写门**：隐式 TDZ 变量的 `*T` 地址（`var a: T = undefined; a.data.&`）
     经 `*T → *out T` 改写门放行并按签名清除。
   - **验收条件**：`var x: T = undefined; f(x.&);`（f 形参 `*out T`）→ 返回后
     x 的 TDZ 清除，读 x 合法。
   - **验收条件**：`f(a.data.&)` 字段级签名清除见规则 6。
   - **验收条件**：任意局部 TDZ 值地址（`undefined` 变量/未消解字段/构造钩子
     内局部 TDZ 的 self）传给普通 `*T` 形参 → 编译错误。
   - **验收条件**：构造钩子内 self 处于局部 TDZ 时 `g(self)`（g 形参 `*T`）→
     编译错误；`g(self)`（g 形参 `*out T`）→ 合法（整体视为 TDZ 传入）。
   - **验收条件**：`var x: T = undefined; return x;` → 编译错误（局部 TDZ
     不允许 return，读语义拒绝）。

10. **兼容单向门（收口为一套）**：类型兼容运算只保留一套单向门——
    **`*out T` extends `*T`**（已履行/已消解的 out 指针降级放行，读合法）；
    判等对 out 限定符严格。旧双向门中的重写门语义由规则 9 的隐式 TDZ 改写
    门（实参位特设）承接；单向吸收（`out *T` → `*out T`）随 `out *T` 形态
    删除而消亡。
    - **验收条件**：`*out T` 实参传 `*T` 形参 → 合法（降级门）。
    - **验收条件**：`*out i32` 与 `*i32` 类型判等 → 不等（判等严格）。

11. **生命周期合成体签名统一（改写）**：
    - `$init$`/`$copy$` 目标签名 `*out T`（写入未初始化目标——出生语义）；
    - `$assign$`/`$dispose$` 保持 `*T`（目标已初始化：赋值先析构旧值、析构先读）；
    - **TDZ 整体赋值 = 构造语义（2026-12-15 二次裁决，替代原「构造 assign
      禁令」，不设该检查）**：赋值目标处于 TDZ 时 `=` 派发 `__init_copy__`
      （构造出生），根本不进 `$assign$`；目标离开 TDZ（字段全赋值/整体消解）
      后 `=` 派发 `$assign$`，语义正确——不存在 UB。`__init_copy__` 内再写
      `self.* = another.*;` → 无限递归 = **合理的用户责任**，编译器不防。
      **整体派发判定看整体 TDZ 状态（规则 9 表现②的交互，2026-12-15 补充）**：
      `*out T` 形参/显式 out 接收时**整体视为 TDZ**，部分字段赋值（如
      `self.a = 123`）只清对应 field_tdz 位、**不把整体带出 TDZ**（离开 TDZ
      须字段全赋值/整体消解）——其后的 `self.* = another.*` 仍按整体 TDZ
      派发 `__init_copy__`。
    - **验收条件**：构造钩子签名 `self: *out T` → 合法；声明为 `*T` → 编译错误。
    - **验收条件**：构造钩子内 `self.* = another.*;`（self 处于 TDZ）→ 放行，
      派发 `__init_copy__`（构造语义）。
    - **验收条件**：`__init_copy__` 内 `self.* = another.*;` → 放行（无限递归
      用户责任，编译器不做禁令检查）。
    - **验收条件**：`func __init__(self: *out A, another: *A)` 内
      `self.a = 123; self.* = another.*;` → `self.* =` 仍派发 `__init_copy__`
      （部分字段赋值不把整体带出 TDZ，整体派发按接收时整体 TDZ 判定）。

12. **out const 时序门（保留）**：`*out const T` 合法。语义：未初始化时可写
    一次（out 出生契约），**首次赋值即 const 锁定点**，之后 const 契约生效
    禁再赋值（const = 出生后禁再赋值）。
    - **验收条件**：`*out const i32` 形参 `p`：`p.* = 1;` 合法（出生+锁定）；
      再 `p.* = 2;` → 报错（已锁 const）。

13. **析构与 DFA（定稿钉死）+ drop 留口**：
    - **undefined 变量不析构**：无论是否 out，编译期 DFA 判定「从未初始化 →
      跳过析构」；显式 out 变量完全初始化后正常析构；
    - **out 保证析构必执行**：must-init 检查保证初始化必发生 → 不走跳过分支；
    - **drop 留口（P1，不实现）**：未来 drop 语义让变量析构后重新进入 TDZ
      （非 out）——现有 DFA / 析构插入实现保持该结构可行性，不设障碍。
    - **验收条件**：`var x: T = undefined;` 从未赋值离场 → 析构跳过（ASAN 无
      泄漏、无对未初始化值的 dispose 调用）。
    - **验收条件**：显式 out 变量完全初始化后离场 → 析构执行。

14. **编译期标注擦除（保留+适配）**：out 限定符标注是**编译期标注**——仅
    检查期存活，DFA 检查结束后**擦除完全取消**：检查后产物（类型表回填/
    签名/输出期类型）零 out 残留。`#out` 语法节点随内建删除而消失（不再有
    `#out(a)` → `a.&` 擦除映射）。这是「运行期零变化」硬约束的编译期延伸。
    - **验收条件**：检查完成后产物类型零 out 残留（输出期类型文本与无标注
      版本一致）。

### 5.17.2 交互流程

```mermaid
sequenceDiagram
    participant 调用方 as 调用方函数帧
    participant Check as 检查期（check-2 DFA）
    participant 被调方 as 被调方函数帧

    调用方->>Check: TDZ 变量取址 x.& → *out T（取址=TDZ 豁免）
    Check->>Check: 签名交验：*out 形参收 *out 实参<br/>（隐式 TDZ *T→*out T 改写门放行）
    调用方->>被调方: f(x.&)——义务转移（单通道）
    activate 被调方
    被调方->>Check: 帧内 DFA：*out 形参未履行态（out_pending）
    被调方->>被调方: p.* = v（履行）或转传 *out 形参
    Check->>Check: return 前校验：all-paths 履行？
    被调方-->>调用方: 返回
    deactivate 被调方
    Check->>调用方: 签名驱动：无条件清除 x 的 TDZ 标记<br/>（字段级委托只清 field_tdz 位）
    调用方->>Check: 读 x → 合法（TDZ 轴已消解）
```

```mermaid
stateDiagram-v2
    state "TDZ 轴（动态状态）" as tdz {
        [*] --> TDZ: var x: T = undefined（隐式）/ var x: out T = undefined（显式）
        TDZ --> Initialized: 逐字段赋值
        TDZ --> Initialized: 整体赋值
        TDZ --> Initialized: 拷贝构造
        TDZ --> Initialized: 指针委托 out 参数返回（签名清除）
    }
    state "out 轴（静态契约）" as outaxis {
        [*] --> MustInit: 显式 out / *out T 形参
        MustInit --> Fulfilled: 全路径初始化确认
        Fulfilled --> Fulfilled: 离场放行
        MustInit --> 拒绝: 离场未初始化（仅显式 out）
    }
    Initialized --> ConstLocked: 仅 *out const T——首赋值即锁定
    ConstLocked --> ConstLocked: 禁再赋值
```

### 5.17.3 异常场景

1. **场景：must-init 未履行即 return**
   - **触发条件**：`*out T` 形参或显式 out 变量在某条控制流路径上未初始化
   - **系统行为**：检查期 DFA 报 must-init 诊断
   - **用户感知**：`out target 'p' must be initialized before return (assign p.* or pass to another *out parameter)`

2. **场景：写前禁读违约**
   - **触发条件**：`*out` 目标在履行前被解引用读 / TDZ 字段未消解被读
   - **系统行为**：检查期报 use-before-init 诊断（qualifier 传播不放松）
   - **用户感知**：`cannot read out target before initialization`

3. **场景：TDZ 地址进普通指针通道（局部 TDZ 逃逸门）**
   - **触发条件**：任意局部 TDZ 值地址（`undefined` 起底变量/复合未消解字段/
     构造钩子内处于局部 TDZ 的 self）传给 `*T` 形参
   - **系统行为**：检查期签名交验拒绝（局部 TDZ 是函数局部状态，不逃逸边界）
   - **用户感知**：`cannot pass address of uninitialized value to *T parameter (expected *out T)`

4. **场景：非参数场景 out 指针**
   - **触发条件**：局部定义 `var b: *out i32 = ...;` / 字段 / 返回值 / 闭包捕获
   - **系统行为**：检查期位置门禁拒绝（type 对象结构判定）
   - **用户感知**：`'*out T' is only allowed as a function parameter type (alias does not bypass: resolved type is *out T)`

5. **场景：别名洗白**
   - **触发条件**：`type P = *out i32;` 后 `var b: P = ...;`
   - **系统行为**：使用点解析 type 对象后结构判定拒绝（别名定义本身合法）
   - **用户感知**：同场景 4（错误指向使用点，注明解析后类型）

6. **场景：out const 二次赋值**
   - **触发条件**：`*out const T` 首赋值（锁定）后再次赋值
   - **系统行为**：检查期报 const 违约
   - **用户感知**：`cannot assign to const target after initialization`

7. **场景：`__init_copy__` 内递归自陷（用户责任，不设禁令）**
   - **触发条件**：`__init_copy__` 钩子体内 `self.* = another.*;`（self 处于
     TDZ，按构造语义再次派发 `__init_copy__`）；含部分字段赋值后变体——
     `self.a = 123; self.* = another.*;`（接收即整体 TDZ，部分消解不改变
     整体派发判定，仍派发 `__init_copy__`）
   - **系统行为**：**放行**（2026-12-15 二次裁决：TDZ 整体赋值=构造语义，
     无限递归是合理的用户责任，编译器不做禁令检查）
   - **用户感知**：无编译期诊断；运行期递归由用户自负

8. **场景：位置违约**
   - **触发条件**：out 出现在形参直接位/字段位/返回值位/容器元素位/out 叠加
   - **系统行为**：检查期报位置违约诊断
   - **用户感知**：`out is not allowed in this position`

## 5.18 sema 洋葱管线组合协议（US202612090001）

> 四段语义全保留，执行组织重述为**真运行时洋葱管线**：20 层嵌套调用链
> （安装序 = 四段序；2026-12-14 #547 classdown 转写层并入后由 19 层扩为
> 20 层），层间传递**所有权包 pkg**（`{ast, arena}`），
> install/wrap/fixpoint 组合 API 落地开闭原则（§5.10 组织等价验收绑定）。

### 5.18.1 所有权包（pkg）

1. **规则：pkg = 树 + 产出块内存的不可分所有权包**
   洋葱层之间传递的必须是 pkg（`{ast, arena}`）：ast 与产出该 ast 的
   全部块内存绑定，同进同出、同生同死。
   - **验收条件**：层边界处 ast 存活 ⟹ 其 arena 未销毁（ASAN 零悬空访问）
   - **验收条件**：pkg 被消费（如 do_rebuild 重建）⟹ 旧 pkg 整体销毁（树随块内存同灭，ASAN 零泄漏）

2. **禁止项：层间传递裸 ast**
   任何洋葱实现禁止脱离 arena 单独交接 ast 指针；`free(in_ast)`
   的语义是销毁整个 pkg，禁止逐节点销毁树（产物树永不逐节点销毁的
   既有纪律保持）。
   - **验收条件**：全量测试 + WSL ASAN 零泄漏；原位修改层（identity 形态）的新增分配登记进本层 arena 并随包传出 → 无"扩容块随层销毁致树上悬空"（旧 absorb 特判根除）

3. **规则：pkg 全所有权转移**
   pkg 作为层的输入传入即所有权转移给该层；作为返回值传出即所有权
   交出。层内可自由处置：直传（do_nothing）、原位修改、重建
   （do_rebuild：clone + 旧包销毁）、或吞掉并报错。
   - **验收条件**：do_nothing / 原位修改 / do_rebuild 三形态各有端到端用例
   - **验收条件**：层返回 NULL pkg ⟹ 调用链 unwind 逐层销毁各自持有包 → 无 unwind 泄漏

### 5.18.2 洋葱层协议

4. **规则：嵌套调用链执行模型**
   sema 管线必须是真运行时洋葱：每层 `layer(ctx, in_pkg, next)`，
   层体 = before 处理 → `next(ctx, pkg)` 进入内层 → after 处理 →
   返回。next 是栈游标（层描述子数组 + 下标，禁止闭包链）。
   - **验收条件**：执行序等价于安装序的前 before 段递归下行、after 段逆序回栈 → 端到端快照与线性执行等价
   - **验收条件**：嵌套深度 = 安装层数（每层一帧）→ 无额外堆分配构造调用链

5. **规则：同一管线上下文**
   单次管线运行使用同一份管线级共享状态：跨层持久的表
   （type_results / mount_arena / final_arena / dfa 状态等）必须是
   该状态的显式字段（`pipe_ctx_t`），禁止以 sema 隐式借用通道承载层间协议
   （sema 退化为诊断/类型表引擎借用）。
   - **验收条件**：层实现只经 ctx 显式字段读写跨层状态 → 无层私挖 sema 内部字段的协议依赖
   - **验收条件**：重复运行管线（同 sema 复跑）先清理旧轮状态 → 无跨轮残留（type_results 轮入口清空既有纪律保持）

6. **规则：层边界 verify 契约按层挂**
   每层必须有自己的产物形态契约（verify），契约按层名分派；
   wrap 合成层继承被包裹层的契约；违反契约快速失败并指明层名。
   - **验收条件**：层产物含本层应消除的构造 → verify 失败，诊断指名层
   - **验收条件**：任一层失败（返回 NULL 或 verify 违约）⟹ unwind 逐层快速失败，下游不执行，无级联补报（既有"已报错不级联"纪律保持）

### 5.18.3 组合 API（install / wrap / fixpoint）

> 实现符号名为 `onion_install` / `onion_wrap` / `onion_fixpoint_begin` /
> `onion_fixpoint_end`（onion.h 引擎命名空间），行为契约如下：

7. **规则：install 尾装**
   install 向管线尾部追加一个层；已有层实现零改动。
   - **验收条件**：新增变换 = install 一行 → 既有层源文件零 diff；有端到端用例证明

8. **规则：wrap 套皮**
   wrap 对已装层包裹前置/后置处理，生成合成层（before + 内层 +
   after）；被包裹层实现零改动。
   - **验收条件**：为既有层添加前置/后置 = wrap 一行 → 被包裹层源文件零 diff；有端到端用例证明
   - **验收条件**：wrap 合成层继承被包裹层 verify 契约 → 产物违约仍精确指名

9. **规则：fixpoint 一等机制**
   fixpoint 把一段内层栈标记为循环体：整段重复执行至收敛（收敛谓词由
   ctx 侧信号判定）或达轮上限。泛型物化循环必须迁移其上，禁止在层内
   私写 while(round) 循环承载可复用不动点。
   - **验收条件**：不收敛输入达轮上限 → 报收敛失败诊断（既有 PA_MAX_ROUNDS 语义保持）
   - **验收条件**：fixpoint 段每轮产物经层边界协议（pkg 转移 + verify）→ 无轮间泄漏

### 5.18.4 端到端黑盒测试协议

10. **规则：黑盒用例形态与稳定性分级**
    端到端用例 = 源码字符串进 → 归一化源码字符串出（成功路径，逐
    字节断言）；失败路径逐条断言 diag {级别, 文本, 行:列}。
    - **验收条件**：归一化输出为**稳定契约**——任何重组（洋葱化/拆层/改名）不得使其漂移；漂移即真回归
    - **验收条件**：diag 断言为**亚稳定**——结构调整导致的诊断位置/顺序合理变化，经逐条归因（位移但仍指向同一错误源码位置）后调整用例并记录归因；错误消失或指向错误位置才是回归
    - **验收条件**：黑盒用例集与 sema 内部实现结构解耦 → 洋葱化/拆层/改名三批全程零改动通过（diag 位移的归因调整除外）

11. **规则：安全网先行**
    每个重组批次必须在批0 黑盒基线全绿的前提下开工；平移批的验收 =
    全部黑盒快照逐字节等价。
    - **验收条件**：平移批收尾时黑盒用例较基线零 diff 通过
    - **验收条件**：后续批次各自收尾时黑盒用例较前批零 diff 通过

### 5.18.5 语义化命名

12. **规则：变换语义命名**
    层名必须描述变换语义（命名映射表由 DESIGN.md 定稿），禁止
    沿用实现批次编号体系（check1/phase_a/pass_n1..n5/phase_c）。改名后
    旧名在代码 / 测试 / docs / 全量 SPEC + DESIGN 全域零残留。
    - **验收条件**：`git grep` 旧名（check1/phase_a/pass_n1_desugar 等）→ 零残留
    - **验收条件**：诊断文本中出现的层名与新命名一致 → 无旧名出现在任何用户可见输出

### 5.18.6 异常场景

1. **场景：unwind 失败清理**
   - **触发条件**：任一层返回 NULL 或 verify 违约
   - **系统行为**：调用链逐层返回失败，每层销毁自己栈帧上的 pkg；
     已报错的层不级联补报
   - **用户感知**：诊断只含首个失败层的语义信息

2. **场景：fixpoint 不收敛**
   - **触发条件**：内层栈循环达轮上限仍未收敛
   - **系统行为**：报收敛失败诊断（含轮上限），管线中止
   - **用户感知**：明确的"物化未收敛"错误，非栈溢出/死等

3. **场景：原位修改层的分配归属**
   - **触发条件**：before 段对输入树原位修改触发容器扩容等新分配
   - **系统行为**：新分配登记进本层 arena，随 pkg 传入内层并最终
     随产物包传出
   - **用户感知**：无（正确性由 ASAN 守护）

## 5.19 mount 形态空白补齐——magic 调用点完全消减（US202612140001）

### 5.19.1 业务规则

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

### 5.19.2 交互流程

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

### 5.19.3 异常场景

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
   - **系统行为**：固化通道遇泛型形态保持原样；**rest 形参/参数包实例化的
     铺平通道已按 §5.29 收口**，剩余未物化泛型仍由 cbe 侧按既有白名单拒绝
   - **用户感知**：既有 cbe 白名单拒绝诊断


### 5.20 模块图与 import 路径规则（US202612160001）

#### 5.20.1 业务规则

1. **import 路径规则——仅显式相对路径 + 项目根逃逸禁令**：import 路径字符串
   必须以 `./` 或 `../` 开头；路径基准为**导入文件所在目录**；自动补全
   `.cx` 扩展名。**安全边界——项目根约束**：项目根按**两级判定协议**确定
   ——无 `clux.mod` 时，编译器执行（工作）目录即项目根（与输出目录 out
   对应）；引入 `clux.mod` 后，`clux.mod` 所在目录即项目根（`clux.mod`
   仅作根定位锚点，**不作模块发现**——与规则 5 禁止项不冲突）。任何
   import 路径经 `..` 段消解（规范路径归一）后**不得逃逸出项目根**——
   多级 `../` 攀爬越界、绝对路径一律拒绝，报 import 路径逃逸诊断
   （报错引导，不静默尝试）。
   - **验收条件**：`import shapes from "./lib/shapes"`（导入文件同目录下
     `lib/shapes.cx` 存在）→ 解析成功
   - **验收条件**：`import shapes from "../lib/shapes"`（父目录 `lib/shapes.cx`
     存在且仍在项目根内）→ 解析成功
   - **验收条件**：裸名 `import shapes from "shapes"`、绝对路径
     `import x from "C:/lib/x"`、包名式 `import x from "std/io"` → 报
     import 路径形态非法诊断（报错引导，不静默尝试）
   - **验收条件**：位于 `lib/` 的文件 `import x from "../../outside"`
     （`..` 段消解后越出项目根）→ 报路径逃逸诊断，拒绝加载项目根外
     任何文件
   - **验收条件**：`clux build cmd/main.cx`（无 clux.mod，执行目录为根）→
     main.cx 中 `import x from "../x"`（消解为执行目录根下 `x.cx`）合法；
     `import y from "../../y"`（`..` 段消解后越出执行目录）→ 报逃逸诊断
     拒绝编译

2. **模块图构建**：编译以入口 .cx 为根，沿 import 语句 DFS 解析并加载依赖
   文件，构建模块有向图；模块以**规范路径**为唯一 key，文件 stem 为展示名；
   编译顺序为拓扑序（叶子模块先于使用方编译）；**模块注册在图构建后早期
   全量完成（§5.26 规则 2），内容填充随拓扑序 pipeline 进行**。
   - **验收条件**：入口 main.cx import "./lib/shapes" → 模块图含两个节点，
     shapes 先于 main 编译
   - **验收条件**：图构建完成后、任一模块 pipeline 前全部模块名已注册
     进共享表（US202612170001）
   - **验收条件**：`./lib/x.cx` 与 `./lib/../lib/x.cx` 解析到同一模块（规范
     路径归一，Windows/POSIX 分隔符统一）

3. **循环 import 拒绝**：模块图中出现环（a import b 且 b import a，含经
   reexport 构成的环）→ 报 `circular import` 诊断并拒绝编译；**禁止栈溢出
   或死循环**。
   - **验收条件**：a.cx ↔ b.cx 互相 import → 报 circular import 诊断
     （含环路径 a → b → a），非崩溃

4. **文件缺失诊断**：import 目标文件不存在 → 报明确诊断，含 **import 站点
   位置回溯链**（从入口到失败站点的完整 import 链）。
   - **验收条件**：`import shapes from "./lib/missing"` 且该文件不存在 →
     诊断含 import 语句位置与解析后的目标路径

5. **禁止项——无清单文件发现**：模块发现**完全由 import 语句驱动**；禁止读取
   `clux.mod` 或任何清单/配置文件发现模块；禁止支持外部依赖/三方件（import
   仅可指向本仓库/本目录内文件）。
   - **验收条件**：目录中存在未被 import 的 .cx 文件 → 该文件不参与编译

6. **禁止项——增量/动态**：每次全量编译全部依赖模块；无模块级缓存/指纹；
   无动态加载（dlopen）语义，import 全部静态链接。
   - **验收条件**：重复编译两次同一入口 → 两次均完整编译全部模块

#### 5.20.2 交互流程

```mermaid
flowchart TD
    A[入口 main.cx] --> B[clean DFS import 扫描]
    B -->|路径非法形态| E1[import 路径诊断 拒绝]
    B -->|文件缺失| E2[缺文件诊断+回溯链 拒绝]
    B -->|访问中节点命中| E3[circular import 诊断 拒绝]
    B --> C[模块图就绪]
    C --> D[拓扑排序 叶子先行]
    D --> F[逐模块 parser→sema→emit]
```

#### 5.20.3 异常场景

1. **循环 import**
   - **触发条件**：DFS 中命中「访问中」状态节点
   - **系统行为**：快速失败，输出环路径诊断
   - **用户感知**：`circular import: a -> b -> a`（含位置）
2. **import 路径非法形态**
   - **触发条件**：路径不以 `./`/`../` 开头
   - **系统行为**：诊断拒绝，不尝试裸名/绝对路径解析
   - **用户感知**：import 路径形态非法诊断（引导使用相对路径）
3. **import 目标文件缺失/不可读**
   - **触发条件**：补全 `.cx` 后文件不存在
   - **系统行为**：诊断拒绝，含 import 站点回溯链
   - **用户感知**：module not found 诊断（含目标路径与站点位置）
4. **import 路径逃逸项目根**
   - **触发条件**：import 路径经 `..` 段消解后越出项目根（多级 `../` 攀爬
     越界），或为绝对路径
   - **系统行为**：诊断拒绝，不静默尝试解析项目根外文件（项目根两级判定：
     无 `clux.mod` 时=编译器执行目录，引入后=`clux.mod` 所在目录）
   - **用户感知**：import path escapes project root 诊断（含消解后路径）

### 5.21 导出可见性与跨模块符号解析（US202612160001）

#### 5.21.1 业务规则

1. **六类导出符号**：`export` 可修饰六类声明——struct、class、func、
   type alias、var、interface；被导出符号经 `mod::name` 链可被导入模块
   消费（类型引用/函数调用/变量读取/类型别名使用/interface 约束引用）。
   - **验收条件**：`export struct Point` + `shapes::Point` 跨模块类型
     引用 → 通过
   - **验收条件**：`export func scale` + `shapes::scale(...)` 跨模块调用
     → 通过
   - **验收条件**：`export var version` + `shapes::version` 跨模块变量
     读取 → 通过
   - **验收条件**：`export type Pair = [2]i32` + `shapes::Pair` 跨模块
     类型别名使用 → 通过

2. **class 整体导出**：`export class` 导出时，class 的**属性与方法随类型
   对象整体导出**（属性/方法经类型对象 attributes 携带；导出标志经
   classdown 转写原样保序）。
   - **验收条件**：`export class Counter` + 导入方 `shapes::Counter{}`
     构造 + 实例方法调用 + 属性访问全链路 → 通过

3. **interface 导出与跨模块泛型约束**：`export interface` 可被导入方在
   泛型约束位置引用（`T extends shapes::Shape`），约束判定按既有
   interface 协议执行。
   - **验收条件**：导入方泛型约束 `T extends shapes::Shape` 引用被导出
     interface → 约束判定按既有协议执行

4. **未导出符号不可见**：未经 `export` 修饰的符号，导入方经 `mod::`
   访问 → 报不可见诊断（跨模块可见性以 export 标志为准，禁止裸名兜底
   泄漏）。
   - **验收条件**：shapes.cx 中非导出 `func helper` + main 中
     `shapes::helper(...)` → 报符号不可见诊断

5. **exported 符号语义完整性**：跨模块消费的导出符号，其语义（类型、
   签名、生命周期、RAII、const 正确性等）与同模块消费一致——import 不
   改变符号行为，仅改变可见范围。
   - **验收条件**：`shapes::Point` 在 main 中的构造/析构/赋值行为与
     shapes 模块内使用一致

6. **禁止项——跨模块可见性旁路**：禁止任何绕过 export 标志获得被导入
   模块符号的通道（flowcheck 裸名兜底登记对外部符号**不再放行**）。
   - **验收条件**：仅 import 而未导出的符号以裸名在 main 出现 → 报
     未定义符号诊断

#### 5.21.2 交互流程

```mermaid
sequenceDiagram
    participant Main as main.cx（使用方）
    participant Sema as sema（拓扑序编译）
    participant Shapes as shapes.cx（定义方）

    Shapes->>Sema: 先编译（叶子）→ 符号表/exports 就绪
    Sema->>Main: 后编译（使用方）
    Main->>Sema: mod::name 引用
    Sema->>Sema: 查被导入模块导出表
    alt 符号已导出
        Sema-->>Main: 绑定成功（类型/签名/值完整语义）
    else 符号未导出
        Sema-->>Main: 不可见诊断
    end
```

> 注：该时序同时落地 M5 遗留问题的裁决——**依赖模块先于使用方编译**（拓扑
> 序），被导入符号表在使用方 sema 编译期已就绪，消除「exports 在 run 后
> 产出导致编译期查不到」的时序矛盾。

#### 5.21.3 异常场景

1. **未导出符号经 `mod::` 访问**
   - **触发条件**：符号存在但无 export 标志
   - **系统行为**：诊断拒绝
   - **用户感知**：symbol not exported 诊断（含定义位置提示）

### 5.22 reexport 传递闭包（US202612160001）

#### 5.22.1 业务规则

1. **reexport 传递导入**：`export * from "./path"` 将目标模块的**全部已
   导出符号**经本模块传递导出；使用方 import 本模块后可访问上游导出
   （多级链式传递构成传递闭包）。
   - **验收条件**：mid.cx 含 `export * from "./leaf"`，main import mid →
     main 经 mid 的 alias 访问 leaf 的导出符号 → 通过

2. **同款路径规则与环检测**：reexport 路径规则与 import 一致（仅显式相对
   路径，§5.20 规则 1）；reexport 参与同一模块图（§5.20 规则 2）与循环
   检测（§5.20 规则 3）——经 reexport 构成的环同样报 circular import。
   - **验收条件**：a reexport b、b import a → 报 circular import

3. **只传递已导出符号**：reexport 只传递目标模块 export 标志修饰的符号；
   目标模块的私有符号不因 `export *` 泄漏。
   - **验收条件**：leaf.cx 的非导出符号经 mid `export *` 后在 main 访问
     → 仍报不可见诊断

#### 5.22.2 异常场景

1. **reexport 目标文件缺失/路径非法**
   - **触发条件/行为**：与 import 同款诊断（§5.20.3）
   - **用户感知**：同 §5.20.3

### 5.23 泛型实例化归属——定义方模块物化（US202612160001）

#### 5.23.1 业务规则

1. **实例化请求路由**：跨模块泛型使用点（如 main 中 `shapes::Box[i32]`）
   产生实例化请求（模板名 + 实参），请求**发回定义方模块的管线**（shapes），
   由其 fixpoint 机构化并纳入**定义方模块自身**。
   - **验收条件**：main 消费 `shapes::Box[i32]` → 物化实例出现在 shapes
     模块的符号命名空间中（非 main）

2. **物化体归属协议**：物化实例归属定义方 module 的 namespace/exports
   协议——随定义方模块导出、参与其析构、被 cbe 渲染进定义方输出；使用方
   仅保留引用。
   - **验收条件**：`shapes::Box[i32]` 的 cbe 输出渲染在 shapes.c（定义方），
     main.c 只保留引用

3. **同模块实例化不变**：定义方模块内部的泛型实例化行为与现状一致（本
   规则只改变**跨模块**使用点的归属）。
   - **验收条件**：shapes 模块内自用 `Box[i32]` → 物化体仍在 shapes
     （行为与单文件时代一致）

4. **exec CTFE 通道同归属**：exec 侧泛型实例化（CTFE 兜底通道）产生的
   实例同样归属定义方模块（禁止实例进使用方 context）。
   - **验收条件**：exec CTFE 泛型实例化跨模块触发 → 实例登记于定义方模块

#### 5.23.2 交互流程

```mermaid
sequenceDiagram
    participant Main as main（使用方）
    participant Route as 实例化路由
    participant Shapes as shapes（定义方）

    Main->>Route: shapes::Box[i32] 使用点
    Route->>Shapes: 实例化请求（模板名+实参）
    Shapes->>Shapes: fixpoint 机构化
    Shapes-->>Route: 物化实例（归属 shapes）
    Route-->>Main: 实例引用（main 不持有物化体）
```

#### 5.23.3 异常场景

1. **使用方残留物化**
   - **触发条件**：实现回归（物化体拼进使用方树）
   - **系统行为**：验收用例（物化归属断言）失败拦截
   - **用户感知**：cbe 输出实例化体出现在使用方 .c → 测试失败

### 5.24 exec 跨模块导出物消费（US202612160001）

#### 5.24.1 业务规则

1. **exec 定位——CTFE 与函数级工具**：exec 是类型级/函数级对象的解释
   执行工具（CTFE）；exec **只消费模块导入的内容**（已注册的其它模块
   导出物），**不关心 import**——import/reexport 模块级语句由模块编排
   层消解，不进入 exec。
   - **验收条件**：exec 求值含 `A::b` 跨模块调用的函数体 → 经已注册
     导出物求值成功

2. **导出物注册先行 + 表会话级共享**：模块编排层把被导入模块的导出物
   注册进 context modules 表**先于**使用方 exec 求值；exec（含 exec-1
   求值环境）经 `A::b` 路径消费已注册导出物——modules 表为编译会话级
   共享表（§5.26），exec-1 与 engine context 查询**同一张表**，消费
   通道零改动。
   - **验收条件**：main exec 期调用 `shapes::scale(...)` → 从 shapes
     模块注册表取得函数值并调用
   - **验收条件**：exec-1 求值 `comptime var x = shapes::scale(2);` →
     从共享表命中 shapes 模块，经 exports 门禁取得 scale 函数值，
     编译期完成计算（e2e 真值断言）

3. **维持设计决定——模块级语句不做 exec 分派**：STMT_IMPORT/
   STMT_REEXPORT 的 exec 分派槽维持 NULL（既有设计决定：模块级语句不
   做 exec 分派）；本 story **不新增**模块级语句的 exec 分派。
   - **验收条件**：exec 分派表模块级语句槽位仍为 NULL → 现状保持

#### 5.24.2 异常场景

1. **exec 期引用未注册导出物**
   - **触发条件**：编排层未注册或符号未导出
   - **系统行为**：按既有未定义符号路径诊断
   - **用户感知**：undefined symbol 诊断

### 5.25 cbe 多模块输出（US202612160001）

#### 5.25.1 业务规则

1. **每模块一对 .c/.h，out/src 下与源码目录同构**：`--emit-c` 输出目录中，
   每个参与编译的模块各产出一个 .c 文件与配套 .h 文件；**模块产物统一位于
   `out/src/` 之下**（与 `out/runtime/` 及未来 `out/deps/` 隔离——延续存量
   单文件 `out/src/<name>.c+.h` 布局）；**`out/src/` 内部目录结构与源码
   .cx 文件目录同构**（main.cx → out/src/main.c + main.h；
   ./lib/shapes.cx → out/src/lib/shapes.c + lib/shapes.h）；include 处理
   与相互链接交给 cc，编译器不做链接。
   - **验收条件**：`clux build main.cx --emit-c -o out` 且 main import
     ./lib/shapes → out/src 下存在 main.c，out/src/lib 下存在 shapes.c
     与 shapes.h
   - **验收条件**：全部 .c 经 cc 编译链接后运行，结果正确

1a. **模块间 include 从 import 镜像翻译，统一 `src/` 前缀**：使用方模块的
   .c/.h 中对被导入模块头文件的引用由 import 路径镜像翻译而来，路径以
   `src/` 为前缀——a（main.cx）import b（`import b from "./lib/b"`）→
   a 的产物翻译为 `#include "src/lib/b.h"`；cc 编译时只需
   `-I<out>` 即可完成全部依赖查找。
   - **验收条件**：main.c/main.h 中 `#include "src/lib/b.h"` 形态正确，
     cc 仅凭 `-Iout` 编译链接成功（不依赖其它 include 搜索路径）

2. **跨模块符号消歧**：跨模块同名符号经 naming 模块前缀消歧（既有
   `cbe_naming_module_symbol` 基建），双模块零符号冲突。
   - **验收条件**：main 与 shapes 各有同名 `helper` 函数 → cbe 输出
     两符号经模块前缀消歧，cc 链接零冲突

3. **class 方法渲染归属**：跨模块消费的 class 方法渲染在定义方 .c，
   使用方仅引用（与 §5.23 物化归属一致）。
   - **验收条件**：`shapes::Counter` 的方法体渲染在 out/src/lib/shapes.c
     （定义方目录同构路径），out/src/main.c 仅引用

4. **单文件特例兼容**：模块图为单节点（入口无 import）时，输出形态与
   现有单文件 --emit-c 行为兼容。
   - **验收条件**：单文件程序 emit 输出与改动前等价（既有 e2e
     01-entry~04-magic 零回归）

> **批次验收范围注记（US202612160001，2026-12-16 裁决；2026-12-17 收口）**：
> 本批次以 DT 单测验收覆盖落盘路径/include 文本/naming 消歧断言；上述
> 验收条件中的「cc 编译链接运行」「-Iout 编译链接」原为随 FFI（printf
> 通道）/test 子命令立项后以 e2e 门禁收口的规格终态——**已由
> US202612170002（§5.27 规则 7）的多模块 FFI printf e2e 门禁收口**。

### 5.26 modules 表会话级共享（US202612170001）

#### 5.26.1 业务规则

1. **会话唯一拥有者**：modules 注册表所有权归**编译会话**——由 engine
   context（会话拥有者）创建并唯一持有；同一会话内任意数量求值 context
   （exec-1 等）经共享接口引用**同一张表**，不复制、不逐条镜像。
   - **验收条件**：engine context 与 exec-1 各自调用
     `clux_context_get_module(ctx, "shapes")` → 返回**同一个**
     `clux_module_t*`（指针相等）
   - **验收条件**：exec-1 中 `A::b` 消费链
     （`expr.c` → `clux_context_get_module` → `exec_module_member`）
     → 命中 engine context 注册的模块，经 exports 门禁取得借用值，零改动

2. **早期全量注册——注册与填充两阶段**：模块**注册**（向 modules 表
   create_module 建立名字→模块映射）必须发生在编排层**图构建完成后、
   任何模块 pipeline 启动前**，按模块图全量一次性完成；模块**内容填充**
   （exports/scope/符号登记）仍按拓扑序在使用方 sema 之前完成（§5.24
   规则 2 时序约束不变）。
   - **验收条件**：图构建后任意时刻（含任一模块 sema/exec 中）经
     `A::b` 解析任意已入图模块名 → 名字可解析（值未填充时按既有
     未定义符号路径诊断，不因缺注册而 miss）
   - **验收条件**：同 stem 撞名（a/util.cx 与 b/util.cx）→ 仍报
     duplicate module name 诊断拒绝，报出时机不晚于注册前移前

3. **释放恰一次——dispose 分叉**：会话销毁时模块对象与 modules 表
   由**拥有者（engine context）恰好释放一次**；共享者（exec-1）销毁时
   只解绑自身对表的引用，**不触碰** modules 表内容与 module 对象。
   - **验收条件**：exec-1 销毁（含 `pass_semantic_abort` 与正常退出
     两路径）后 engine context 继续消费模块导出物 → 无 UAF
   - **验收条件**：engine context 销毁后无模块对象泄漏 → ASAN 零泄漏

4. **exec-1 只读防护**：exec-1（非拥有者 context）上调用
   `clux_context_create_module` 必须立即 panic（fail-fast，不静默、
   不降级、不返回 NULL）。
   - **验收条件**：exec-1 上 create_module → panic，消息为英文且语义
     化（指明只读共享 context 禁止注册模块）
   - **验收条件**：engine context 上 create_module → 行为不变

5. **禁止项——exec-1 写模块面**：显式不变式——exec-1 **永不写**
   modules 表（无插入/删除/替换）且**永不写** module 对象的 exports /
   scope（无导出登记、无符号写入）。
   - **验收条件**：exec-1 全生命周期内 modules 表条目集合与各 module
     对象 exports/scope 的写操作数 = 0（断言固化）
   - **验收条件**：跨模块泛型实例化登记仍走 genv/编排层
     `clux_module_declare` 通道 → 本 story 不改该通道，exec-1 无直写

#### 5.26.2 交互流程

```mermaid
sequenceDiagram
    participant OC as orchestrate 编排层
    participant EC as engine context(拥有者)
    participant E1 as exec-1(共享者)
    participant PL as 各模块 pipeline

    OC->>OC: module_graph_build(图构建)
    OC->>EC: 图构建后早期全量 create_module(注册)
    loop 拓扑序逐模块
        OC->>PL: pipeline_run(内容填充: exports/scope)
    end
    PL->>E1: exec-1 创建(semantic.c)
    E1->>EC: share_modules(接共享表, owns_modules=false)
    E1->>E1: comptime var = A::b(查 ctx->modules 命中)
    E1-->>E1: 销毁: 只解绑, 不释放模块
    EC-->>EC: 会话销毁: dispose 恰一次
```

#### 5.26.3 异常场景

1. **场景：exec-1 上注册模块（编程错误）**
   - **触发条件**：exec-1 环境调用 create_module
   - **系统行为**：立即 panic（fail-fast）
   - **用户感知**：英文 panic 消息（read-only shared context cannot
     register modules 类语义）

2. **场景：注册撞名**
   - **触发条件**：早期全量注册时同 stem 模块名二次注册
     （a/util.cx 与 b/util.cx）
   - **系统行为**：报 duplicate module name 诊断拒绝编译
   - **用户感知**：duplicate module name 诊断（维持 §5.20 既有口径）

3. **场景：共享表悬空（防御性，协议禁止）**
   - **触发条件**：engine context 先于 exec-1 销毁
   - **系统行为**：协议禁止（生命周期包含关系由 semantic.c 创建/
     销毁序保证：exec-1 在 engine context 存活期内创建并先销毁）
   - **用户感知**：不适用（不允许出现）

### 5.27 FFI extern C 消费通道与 variadic 语义（US202612170002）

#### 5.27.1 业务规则

1. **cbe extern 三声明渲染**：`--emit-c` 产物对三类 extern 声明的
   C 表示如下——
   - `extern cfunc <lib>::<name>(params): ret;` → 自渲染 C extern 函数
     原型（按签名逐位渲染，**零 include 依赖**——cbe 自渲染原型，
     C 中自渲染原型自包含合法）；
   - `extern var <lib>::<name>: type;` → 渲染 C extern 变量声明；
   - `extern lib <alias> from "<path>";` → **产物零渲染**（纯 clux 侧
     登记语句，供 cfunc/var 限定名解析与 `*`/具名形态区分）；
   - 调用点/引用点直 call/直引用（经 flowcheck 外部符号登记解析）。
   - **验收条件**：`clux build probe.cx --emit-c`（probe 含三类 extern
     声明 + cfunc 调用点）→ 产出合法 C11，cc -std=c11 -Wall -Wextra
     -Werror 零警告编译通过
   - **验收条件**：产物 .c 中存在自渲染 extern 原型/变量声明，且不含
     任何由 extern 声明引入的 `#include`

2. **原型定长类型渲染与声明冲突隔离不变式**：clux 无 `int` 等无指明
   长度的 C 类型，FFI 原型一律渲染定长类型（`i32 → int32_t`）。
   **产物 .c 的 include 链永不出现标准库 IO 头**——`cluxrt.h` 只引
   stdbool/stddef/stdint 三个无冲突基础头，stdio/stdlib/string 仅在
   `cluxrt.c` 翻译单元内。自渲染原型与 libc 系统头原型构造性不同现，
   声明冲突被排除。
   - **验收条件**：`extern cfunc libc::printf(fmt: str, ...): i32;` 的
     产物含 `extern int32_t printf(const char *fmt, ...);` 原型，
     产物翻译单元 include 链零标准库 IO 头
   - **验收条件**：`cluxrt.h` include 链仅为 stdbool/stddef/stdint
     （契约固化；标准库 IO 头仅出现在 cluxrt.c）

3. **匿名 variadic `...` 语义收口**（两个新增显式 check 层检查）：
   - (a) 匿名 `...` **仅允许出现在 extern cfunc 形参表**——普通 func
     形参表中的孤立 `...` 由 check 层显式拒绝（拒绝前移为显式
     variadic 门禁，非「parameter pack requires a name」参数包语境）；
   - (b) `...` **仅允许尾位**。
   - 具名 `...args: Args` 属模板 Rest 语法通道，不受本条约束。
   - **验收条件**：`func f(a: i32, ...)` → check 层编译报错（显式
     variadic 门禁文案）
   - **验收条件**：`extern cfunc f(fmt: str, ..., n: i32): i32;`
     （非尾位）→ check 层编译报错
   - **验收条件**：`func pack[T, ...Args](a: T, rest: ...Args)` →
     行为不变（模板 Rest 通道零回归）

4. **variadic 调用点签名交验**：variadic extern cfunc 调用按「定参
   逐位类型交验 + 超额实参放行」收口——定参（`...` 前的形参）逐位
   类型检查不放松；超额实参（越过定参的实参）放行不做逐位交验。
   - **验收条件**：`printf("x", 1, 2)`（定参 1 个、实参 3 个）→ 放行
   - **验收条件**：定参位类型不匹配（如 `printf(42, ...)`）→ 编译报错

5. **FFI trivial 门禁行为不变 + `...` 位豁免**：trivial 门禁
   （§5.16 规则 7）行为不变——非平凡类型照旧拒绝、str/指针照旧放行；
   `...` 无类型，不参与 trivial 逐位检查（豁免确认，非新检查）。
   - **验收条件**：既有 FFI trivial 测试零回归
   - **验收条件**：`extern cfunc libc::printf(fmt: str, ...): i32;`
     → `...` 位放行

6. **e2e/cbe 门禁 `run_stdout` 协议**：用例 README 新增机器可读行
   `run_stdout=<text>`——运行输出断言，与 `run_exit=<N>` 并列可同时
   声明；驱动脚本按 序（emit → golden diff → cc → 运行断言）
   执行，stdout **剥除末尾单个换行后**须逐字节等于声明值（尾换行
   规约：声明值不含尾换行，printf 不自动补换行，用例自行控制；
   Windows 文本模式 `\r\n` 行尾视作单个换行）。
   - **验收条件**：声明 `run_exit=0` + `run_stdout=hello` 的用例：
     运行输出 `hello`（或 `hello\n`）→ 全绿；输出偏差 → 门禁失败
   - **验收条件**：run_stdout 断言稳定（避免平台相关格式符）

7. **多模块 FFI printf e2e 用例**：e2e/cbe 新增多模块用例——main.cx
   import 辅助模块 + `extern lib libc from "*";` +
   `extern cfunc libc::printf(fmt: str, ...): i32;` + 运行输出断言。
   printf 按本 story 原则经 extern 声明得到，非引用 stdio.h。
   - **验收条件**：新用例全绿（golden diff + cc 零警告 + 运行输出
     断言）；既有 01-entry~04-magic 用例零回归
   - 注记（US202612170003 追加）：build 命令（§5.28）落地后，本 e2e
     门禁（scripts/cbe_e2e.sh 独立 shell 管线）作为 golden diff 防回归
     闸门的地位**不变**；build 命令冒烟门禁（bin 可运行）为并行的补充
     验收通道，两者互不替代。追加验收条件：build 批次提交不得修改
     scripts/cbe_e2e.sh 的判定逻辑与既有用例语义

8. **`[export] extern` 导出方向显式拒绝**：本需求仅做 clux 消费 C
   方向；`[export] extern cfunc/var`（port 包形态）进 cbe 时**显式
   拒绝**。parser 侧 export 是同 kind 子节点标志（`[export] extern`
   与普通 extern 共享 STMT_EXTERN_CFUNC/VAR），白名单按 kind 放行
   不区分该标志，故拒绝须按 export 子节点判别。
   - **验收条件**：`[export] extern cfunc libc::printf(fmt: str,
     ...): i32;` 进 `--emit-c` → cbe 报错（拒绝诊断），不放行渲染
   - **验收条件**：普通（无 `[export]`）extern 三声明照常放行

#### 5.27.2 交互流程

```mermaid
sequenceDiagram
    participant U as clux 用户
    participant CBE as cbe (transform/printer)
    participant CC as cc 编译器
    participant E2E as e2e 门禁 (cbe_e2e.sh)

    U->>CBE: clux build main.cx --emit-c
    Note over CBE: extern lib → 零渲染（登记）<br/>extern cfunc → 自渲染 int32_t 原型<br/>extern var → 渲染 extern 变量声明
    CBE-->>U: out/src/*.c/.h（include 链零标准库 IO 头）
    U->>CC: cc -std=c11 -Iout out/src/*.c runtime/cluxrt.c
    CC-->>U: 可执行文件（printf 经 libc 符号链接）
    E2E->>E2E: emit → golden diff → cc → run_exit/run_stdout 断言
```

#### 5.27.3 异常场景

1. **`...` 出现在普通 func 形参表**
   - **触发条件**：`func f(a: i32, ...)` 声明
   - **系统行为**：check 层显式拒绝（新增门禁，报错文案为 variadic 语境）
   - **用户感知**：编译错误：anonymous variadic '...' is only allowed
     in extern cfunc parameter lists

2. **`...` 非尾位**
   - **触发条件**：`extern cfunc f(fmt: str, ..., n: i32): i32;`
   - **系统行为**：check 层显式拒绝（新增门禁）
   - **用户感知**：编译错误：variadic '...' must be the last parameter

3. **FFI 签名非平凡类型**
   - **触发条件**：既有 §5.16 规则 7 门禁面
   - **系统行为**：照旧拒绝（行为不变）
   - **用户感知**：既有 FFI non-trivial 诊断

4. **`[export] extern` 进 cbe**
   - **触发条件**：`[export] extern cfunc/var` 声明的源执行 `--emit-c`
   - **系统行为**：cbe 显式拒绝（规则 8，按 export 子节点判别，
     不受白名单 kind 放行影响）
   - **用户感知**：编译错误：export extern declarations are not
     supported by the C backend

### 5.28 build 命令与端到端编译管线（US202612170003）

> 承接：§5.16（emit-c 选项）、§5.25（C 后端验收注记）、§5.26（modules 会话
> 级化）、§5.27（FFI extern C 消费通道与 e2e 门禁）。本节将 e2e 门禁已验证的
> "emit→cc→链接→运行" shell 原型内化为 `clux build` 产品路径。

#### 5.28.1 业务规则

1. **编译工具链嗅探**：build 编译阶段必须按下述顺序确定 C 编译器——`CC`
   环境变量（若设置且可执行）＞ `clang` ＞ `gcc` ＞ `cc`。归档工具嗅探
   （`AR` ＞ `llvm-ar` ＞ `ar`）随 staticlib 库模式一并暂缓另立项
   （2026-12-17 裁决，见规则 4 暂缓注记）。
   - **验收条件**：`CC=<path>` 指向合法编译器 → build 使用该编译器
   - **验收条件**：无 `CC` 且 `clang` 在 PATH → 使用 `clang`
   - **验收条件**：全部候选不可用 → build 失败并报明确英文诊断，列出全部
     已尝试候选与 `CC`/`AR` 覆盖提示（如 `no C compiler found: tried
     clang, gcc, cc (set CC to override)`），退出码非 0
   - **验收条件**：`CC` 指向的路径不可执行 → 同上诊断形态（不静默回退到
     PATH 嗅探）

2. **编译选项组装协议**：build 必须在编译调用中强制追加致命项——
   `-std=c11` 与 cluxrt include 路径（`-I<out>`）；`CFLAGS` 环境变量的
   内容被尊重并以追加方式并入（优化级别、`-g` 等可自定义），但**不得**
   覆盖致命项。
   - **验收条件**：`CFLAGS="-std=c99"` 时编译命令仍以 C11 语义编译
     （致命项后置生效）
   - **验收条件**：`CFLAGS="-O3"` 时该优化级别生效（档位默认值被用户
     显式覆盖）
   - **验收条件**：`CFLAGS` 含空格/多 flag 原样拆分并入，不破坏致命项

3. **编译档位**：build 必须提供两档——默认 **debug** 档（`-g -O0 -Wall
   -Wextra`，不含 `-Werror`）；`--release` 切 **release** 档（`-O2`，
   警告集与 debug 档一致）。
   - **验收条件**：默认调用 → 编译命令含 `-g -O0 -Wall -Wextra`、不含
     `-Werror`
   - **验收条件**：`--release` → 编译命令含 `-O2`、不含 `-Werror`
   - **禁止项**：build 默认值不得引入 `-Werror`——零警告标准归 e2e 门禁
     （§5.27 规则 7），不进用户日常 build

4. **编译模式**：本 story build 仅支持 **bin** 模式（默认且唯一，不注册
   `--mode` 选项）；`cdylib`/`staticlib` 库模式及 `--mode` 选项**整体暂缓
   另立项**（2026-12-17 用户裁决）。
   - **验收条件**：bin（默认）→ 链接产出可执行文件 `<stem>`（Windows 宿主
     自动 `.exe` 后缀），产物可运行
   - **暂缓依据**：库模式验收"产物可被第三方 C 程序链接消费"的前置缺口
     =C API 导出系统——cfunc 函数定义（cbe 现状拒绝）、裸名导出（clux 名
     与编译后名一致；现状 C 符号统一模块前缀）、符号冲突检查、extern "C"
     类 C 链接关键字均未支持；现状下库产物可链接但不构成真正 C API
   - **暂缓注记**：库模式恢复时须闭环原禁止项——`cdylib`/`staticlib`
     模式不生成 `main` 跳板调用（入口函数按普通导出函数处理，经 cbe 入口
     参数化 gen_entry=false）

5. **多模块聚合**：build 必须基于 orchestrate 模块图聚合入口 `.cx` 的
   import 闭包——闭包内全部模块 emit 到同一 `<out>/src/`（
   `<out>/src/<词干>.c|.h` 同构布局，§5.24 布局契约）后整批编译链接；
   `cluxrt` 必须以单份参与链接（`<out>/runtime/cluxrt.{c,h}` 落盘副本或
   源码树 runtime，二选一经设计定夺，规格只约束"单份、include 契约不破"
   ）。
   - **验收条件**：入口含 `import`（含 FFI extern 声明，§5.27 形态）→
     一条 `clux build main.cx` 产出含全部依赖的可执行文件
   - **验证条件**：import 目标缺失/循环 → orchestrate 既有诊断（§5.24
     四类快速失败）原样透传，build 不重复诊断
   - **验收条件**：`--emit-c` 行为零变动（单文件/既有语义不变）

6. **产物与中间产物约定**：`--output`（默认 `./out`）为目录，承载 C 产物
   （`src/`、`runtime/`）与最终二进制产物；**C 中间产物默认保留**——
   编译失败时已完成产物不清理（便于诊断重跑）。
   - **验收条件**：build 成功 → `<out>` 下 C 产物与二进制产物并存
   - **验收条件**：编译失败 → `<out>/src/` 已 emit 的产物保留
   - **验收条件**：`--output` 指向不存在目录 → 按需创建（与 cbe_emit_program
     既有行为对齐），创建失败报英文诊断

7. **诊断通道与快速失败**：sema/cbe 诊断存在时必须杜绝进入编译调用
   （沿 §5.16 emit-c 既有先例全量打印后返回）；编译/链接/归档失败必须
   原样透传子进程 stderr 并附加 clux 侧一行定位（失败阶段与翻译单元）；
   cbe known deferred face（模板/metadata，§5.21 分类）报错文本 build 侧
   **零改写**只透传。
   - **验收条件**：源含 sema 错误 → 无任何编译器调用发生
   - **验收条件**：源触发 cbe deferred face → 报错文本与 `--emit-c` 通道
     逐字节一致
   - **验收条件**：翻译单元编译失败 → stderr 含编译器原始输出 + clux
     定位行，退出码非 0

8. **嗅探风格保护**：嗅探到 MSVC 风格编译器（`cl`/`clang-cl`/`CC` 指向
   MSVC 目标三元组）时必须显式拒绝（英文诊断 `MSVC-style compilers are
   not supported yet`），**禁止**误用 GCC 风格 flag 调用。
   - **验收条件**：`CC=cl` → 拒绝诊断，无编译调用
   - **验收条件**：`CC=<gcc 形态>` → 正常使用

#### 5.28.2 交互流程

```mermaid
sequenceDiagram
    participant User as 用户
    participant CLI as clux build
    participant Graph as orchestrate 模块图
    participant CBE as cbe_emit_program
    participant TC as 工具链嗅探
    participant CC as C 编译器/ar

    User->>CLI: clux build main.cx [--release] [-o DIR]
    activate CLI
    CLI->>Graph: 构建 import 闭包
    Graph-->>CLI: 模块序列（缺失/循环→既有诊断透传，终止）
    CLI->>CBE: 全闭包 emit 到 <out>/src
    CBE-->>CLI: src/*.c|.h + runtime/（诊断→打印，终止）
    CLI->>TC: CC 环境变量 + PATH 嗅探
    TC-->>CLI: 编译器/归档工具（全失败→诊断，终止）
    CLI->>CC: cc -std=c11 -I<out> [档位] [CFLAGS] <out>/src/*.c <out>/runtime/cluxrt.c
    CC-->>CLI: 产物（失败→stderr 透传 + 定位行，终止）
    CLI-->>User: 产物路径 + 退出码 0
    deactivate CLI
```

#### 5.28.3 异常场景

1. **场景：工具链嗅探全失败**
   - **触发条件**：`CC` 未设置或不可执行，且 PATH 无 clang/gcc/cc
   - **系统行为**：build 在 emit 之后、编译调用之前快速失败
   - **用户感知**：`error: no C compiler found: tried clang, gcc, cc (set CC to override)`，退出码非 0

2. **场景：编译失败**
   - **触发条件**：翻译单元或链接阶段编译器报错
   - **系统行为**：透传编译器 stderr + clux 侧定位行；`<out>` 已有产物保留
   - **用户感知**：编译器原始诊断 + clux 定位行，退出码非 0

3. **场景：MSVC 风格编译器被嗅探命中**
   - **触发条件**：`CC=cl` 或 PATH 仅含 MSVC 形态工具
   - **系统行为**：显式拒绝，不发起 GCC 风格调用
   - **用户感知**：MSVC 未支持诊断，退出码非 0

4. **场景：`--mode` 选项未注册（库模式暂缓）**
   - **触发条件**：用户传入 `--mode`（cdylib/staticlib 连同 C API 导出
     系统另立项，本 story 不注册该选项）
   - **系统行为**：选项解析层按未知选项既有惯例报错（不进入 emit 编排）
   - **用户感知**：未知选项英文诊断，退出码非 0

> REMOVED（US202612170003）：build 命令 `--keep-c` flag——§5.28 规则 6
> 确定 C 中间产物默认保留后，"编译后保留 C"成为默认行为，flag 冗余删除。
> 迁移路径：该 flag 原为已注册未消费占位（无行为），全量 SPEC 此前未
> 记载，命令文档（README/白皮书）随实现批同步清理。

### 5.29 参数包与 rest 形参 cbe 铺平通道（US202612170004）

#### 5.29.1 业务规则

1. **物化期铺平**：带 `...Args` 值参数包的泛型函数实例化时，rest 形参
   **必须**在语义期物化（单态化）中展开为 N 个具体形参——形参名为
   `<原名>$<下标>`（`$` 前缀合成名走既有名字合成三分法规范），类型为
   包实参逐位对应的具体类型。物化体中**禁止**残留 EXPR_TUPLE /
   EXPR_REST 节点。
   - **验收条件**：`func pack_count[...Args](tag: str, args: ...Args): u64`
     实例化为 `pack_count$i32$str(tag, args$0: i32, args$1: str)` →
     物化体经 cbe 冻结白名单（#529）全量校验通过，零白名单改动
   - **验收条件**：exec 路径（运行期 pack 绑定）行为零变动，
     既有非参数包泛型物化零变动

2. **`#len(rest)` 折叠**：物化体内对 rest 形参的 `#len` **必须**折叠为
   包元素个数 N 的字面量（编译期常量）。
   - **验收条件**：`return #len(args);` 在 2 元素实例中 → `return 2;`

3. **常量下标折叠**：物化体内 `args[<编译期整型常量>]` **必须**折叠为
   对应铺平形参 `args$<下标>` 的直接引用。
   - **验收条件**：`args[0]` → `args$0` 形参引用（C 产物为裸形参名）
   - **验收条件**：下标越界（≥N 或负值）→ check 层既有数组越界语义
     适用或编译期拒绝，禁止静默产出错误 C

4. **禁止项——动态下标**：物化体内对铺平 rest 形参的**非常量下标**
   访问**禁止**——异构包逐元素类型不同，不存在统一 C 降级。
   - **验收条件**：`args[i]`（i 为运行期变量）→ check 层显式报错，
     语义化英文诊断（含 rest 形参名与「编译期常量下标」引导），
     不得静默通过或产出错误 C

5. **调用点直传**：使用点折叠（generic_fold_sites）后调用点为 N 实参
   顺位直传，与铺平形参表一一对应——**无需**运行期 pack 装配。
   - **验收条件**：`pack_count[i32, str]("t", 1, "x")` → C 产物中为
     `pack_count$i32$str("t", 1, "x")` 三实参直接调用

6. **探针门禁收口**：06-generics.cx cbe 探针由 deferred 转 OK 后，
   conformance 登记（kDeferredFaces）**必须**移除该条目；探针全绿
   并维持 cbe 段报告语义（白名单拒绝即 FAIL）。
   - **验收条件**：`CbeConformanceGate*` 全绿，06-generics CBE OK，
     kDeferredFaces 仅余 09-metadata 条目
   - **终态注记（US202612190001）**：09-metadata 条目按 §5.31 规则 6
     收口——func/方法装饰器面为 known deferred face 终态登记（态 b），
     expect_diag 与实际诊断文本精确同步；探针判定通道（strstr 失配→
     FAIL 即 unexpected face）语义不变

7. **e2e 黑盒**：build_smoke/e2e **必须**含参数包泛型用例，覆盖
   build → cc → run 的运行输出断言（`run_stdout` 协议）。
   - **验收条件**：e2e 用例（参数包泛型 + `#len` 消费）运行输出
     与声明逐字节一致

#### 5.29.2 交互流程

```mermaid
sequenceDiagram
    participant U as clux 用户
    participant S as sema 物化（inst_materialize）
    participant C as cbe（validate/transform/printer）
    participant CC as cc 编译器

    U->>S: pack_count[i32, str]("t", 1, "x")
    S->>S: 类型实参包收口 EXPR_TUPLE（既有）
    S->>S: rest 形参铺平 args$0/args$1 + #len/常量下标折叠
    S-->>C: 物化体（无 TUPLE/REST 节点）
    C->>C: 冻结白名单校验（零改动，自然通过）
    C->>CC: emit C 产物（N 形参 + N 实参直传）
    CC-->>U: 可执行文件（运行输出可断言）
```

#### 5.29.3 异常场景

1. **场景：rest 形参动态下标**
   - **触发条件**：物化体内 `args[i]`，i 为运行期变量
   - **系统行为**：check 层显式拒绝（规则 4）
   - **用户感知**：语义化英文错误，指名 rest 形参与常量下标要求

2. **场景：铺平后发现非法节点**
   - **触发条件**：物化体仍含 TUPLE/REST 节点（协议回归）
   - **系统行为**：cbe 冻结白名单既有拒绝诊断
   - **用户感知**：既有白名单错误文本（回归信号，非新诊断）

3. **场景：零包实参实例**
   - **触发条件**：`pack_count[]("t")` 形态（包为空）
   - **系统行为**：铺平为零个附加形参（合法退化）；`#len(args)` → 0
   - **用户感知**：无（按既有空包语义）

> 术语（新增）：**铺平（flattening）**——参数包实例化时在语义期物化中
> 将 rest 形参展开为 N 个具体形参的编译期变换；实例化展开（白皮书 §6.4）
> 在 C 后端的承载形态。

## 5.30 sema unused 治理（终态可达性分析，US202612180001 v2）

### 5.30.1 业务规则

1. **keep 标记（`[[#keep()]]`）**：编译期内建 `#keep` 作函数装饰器使用
   （`[[#keep()]]`，`#name(arg,...)` 文法必带实参括号，空参合法），在
   装饰器消费点被拦截并转译为被装饰 FUNC_DECL 节点上的 **keep 标记**；
   求值为空，不进入 exec-1 求值通道。
   - **语义**：keep 标记 = 豁免 unused 警告 + 作为可达性分析的 root
     （其引用闭包全部保活——闭包内函数零 unused 警告）
   - **验收条件**：`[[#keep()]]` 装饰的函数 → 零 unused 警告；其引用的
     传递闭包函数 → 零 unused 警告
   - **验收条件**：keep 标记在产物树（classdown 后终态树）上仍存在
     （随所有 REBUILD 层克隆传播，零逐层登记接线）

2. **orig 标记（`[[#name("xxx")]]`）**：编译期内建 `#name` 作函数装饰器
   使用（实参必须是字符串字面量），在装饰器消费点被拦截并转译为被装饰
   FUNC_DECL 节点上的 **orig 名**——穿透 mangling 的「原名」，用户显式
   标注优先于一切自动附着。
   - **语义**：unused 警告报 orig 名；cbe 为非原名函数渲染
     `/* orig: xxx */` 注释
   - **验收条件**：`[[#name("foo")]]` + 函数 unused → warning 报 `foo`
   - **验收条件**：实参非字符串字面量 → 英文 error

3. **orig 名自动附着**：未经用户 `[[#name()]]` 标注的函数按以下优先级
   附 orig 名：
   - 源码函数：parse/install 后自动附**源码名**（post-mount 名叶已
     mangled 为 `$f$N` 形态，此时不附则分析期只能报 mangled 名）
   - 合成函数：合成点附**语义名**（如 defer 语义名、钩子语义名）
   - **验收条件**：未显式标注的 mangled 函数 unused → warning 报
     orig 名（非 mangled 名）
   - **验收条件**：orig 名随节点克隆与 keep 标记同通道传播

4. **标记落 AST（信息承载不变式）**：keep 标记与 orig 名落 AST 节点，
   随管线所有 REBUILD 层的节点克隆**免费传播**——禁止外部侧表登记、
   禁止 `$` 前缀/synthetic loc 启发式判别可达性豁免。
   - **验收条件**：`git grep` 分析趟实现 → roots 只认节点 keep 标记，
     无实体名/形态/loc 启发式特判分支

5. **合成点/pub 打标清单**：以下产生点**必须**在其产物 FUNC_DECL 节点
   上显式打 keep 标记（打标清单核对表，遗漏即分析层误报）：
   - `pub`/`export` 函数（公开 API 面）
   - main 入口协议函数与 cluxrt_entry 链
   - class 生命周期四钩子合成体（`__init__`/`__init_copy__`/`__dispose__`/
     `__eq__` 等 classhook 产物）
   - defer func 合成体、`$copy`/`$assign` 合成体
   - 闭包退化物（n2 产物）
   - **验收条件**：上述五类实体即使字面无调用点 → 零 unused 警告
     （豁免完备性回归测试固化）

6. **终态可达性分析层**：classdown 之后、output 之前的**终态树**上
   挂单遍可达性分析层：
   - 树形态：类 C 形态——comptime 已展开、class 已转写、魔法派发已固化
     直调、闭包已退化，无早期形态歧义
   - roots = 终态树上全部 keep 标记节点集合（用户标记 + 合成点/pub/
     入口链打标；编译态消费不保活——exec-1/comptime 求值是安装期消费，
     终态树按产物真实引用判定）
   - 可达性算法：函数名表 + 单遍 BFS；**不剪枝**——不可达 FUNC_DECL
     产出英文 warning（报 orig 名，级联抑制：死闭包只报根）+ 在节点上
     产 unused 标注供 cbe 渲染
   - **验收条件**：不可达且无 keep 标记的手写函数 → 恰好一条 warning
     （英文，报 orig 名），编译退出码与产物结构不受影响
   - **验收条件**：A 仅被已死 B 引用 → 只报根 B 一条 warning（级联抑制）；
     死互递归对按源码序取根，不死循环
   - **验收条件**：带 error 的编译单元 → 分析层跳过（带错免检，错树上
     不产噪音警告）

7. **不剪枝（产物保留）**：unused 函数**保留**在 exec/cbe 产物中；
   分析层不修改树结构（只读分析 + warning + unused 标注）；exec 路径
   行为与故事前完全一致；死代码物理剔除由链接器
   （-ffunction-sections/--gc-sections）或后续 story 接手。
   - **验收条件**：unused 函数编译前后产物树结构不变（仅多 unused 标注）
   - **验收条件**：test 孤儿（#536）保持挂起——本 story 不含孤儿清扫，
     分析层零 test 特判

8. **cbe 标注渲染**：cbe 消费分析层产出：
   - unused 函数渲染 `__attribute__((unused))`（下游 cc 编译零警告）
   - 非原名函数（orig 名 ≠ 渲染名）渲染 `/* orig: xxx */` 原名注释
   - **验收条件**：含 unused 函数的 C 产物经 cc 编译 → 零 unused 警告
   - **验收条件**：mangled 函数的 C 产物含 `/* orig */` 注释

9. **warning 诊断通道**：启用 diag 引擎既有 WARNING 级枚举——unused
   警告不阻断编译、不计入 has_error、不拦截产物；渲染前缀 `warning`
   （level_name 通道）；文案一律英文（含 orig 名 + 引导动作：清理或
   `[[#keep()]]` 保留）。
   - **验收条件**：has_error 只数 ERROR 级；管线既有 has_error 门语义
     不变

10. **反射留口契约（#519 前置）**：静态反射消费函数实体时对相应节点打
    keep 标记即豁免 unused 警告——keep 标记 = 唯一豁免通道；反射实现
    不触碰分析层，分析层不感知反射。
    - **验收条件**：设计文档（DESIGN.md 对应章节）固化本契约

### 5.30.2 交互流程

```mermaid
sequenceDiagram
    participant U as 用户源码
    participant S as sema（洋葱管线）
    participant M as 标记（keep/orig 落节点）
    participant A as 终态可达性分析层（classdown 后）
    participant C as cbe

    U->>S: [[#keep()]] / [[#name("x")]] 装饰函数
    S->>M: 装饰器消费点拦截 → 节点标记落位
    Note over S,M: 合成点/pub/入口链在产生点显式打 keep<br/>orig 名 parse/install 后自动附着<br/>标记随 REBUILD 层克隆免费传播
    S->>A: 终态树（类 C 形态：无 comptime/class/魔法派发/闭包）
    A->>M: roots = keep 标记集合
    A-->>A: 函数名表 + 单遍 BFS<br/>不可达 → warning（orig 名，级联抑制）+ unused 标注<br/>带错免检；不剪枝
    S->>C: 产物树（结构不变，含标注）
    C-->>C: __attribute__((unused)) + /* orig: xxx */ 渲染<br/>cc 零警告
```

### 5.30.3 异常场景

1. **场景：带错二次诊断防护**
   - **触发条件**：编译单元已产出 error
   - **系统行为**：终态可达性分析层跳过（带错免检，错树不可判可达）
   - **用户感知**：诊断流中只见原始 error，无错树上派生的 unused 噪音

2. **场景：死实体闭包含环**
   - **触发条件**：互相引用且整体无外部引用的函数对/组（死互递归）
   - **系统行为**：BFS 天然收敛；传递闭包整体识别为死，按源码序取根报
     一条 warning
   - **用户感知**：一条 warning（根的 orig 名）；产物保留（不剪枝）

3. **场景：合成点漏打标（防线）**
   - **触发条件**：新增合成实体产生点未按清单 5 打 keep 标记
   - **系统行为**：分析层对该合成体报 unused 警告（误报可观测）
   - **用户感知**：豁免面回归测试在合入前抓漏（打标清单核对表验收）

## 5.31 装饰器 C 通道（US202612190001）

### 5.31.1 业务规则

1. **被饰模块级 var 的 CTFE 折叠**：普通 var 装饰器经语义期材质化
   （US202612090001 表位 2 decorate 层）产出 synthetic CALL 初始化器
   后，cbe 通道**必须**在编译期对该初始化器求值折叠——求值语义与
   exec-1 同源（同一求值环境），折叠结果为字面量时落 C 静态初始化器。
   - **验收条件**：`[[twice]] var decorated_var: i32 = 21;` → C 产物
     `static int32_t <sym> = 42;`（`twice` 为 comptime func，装饰即
     编译期函数调用语义）
   - **验收条件**：折叠值与 exec 运行期取值一致（同源求值保证，
     e2e 黑盒断言）

2. **非可折叠初始化器拒绝**：synthetic CALL 初始化器依赖运行期值
   或求值失败时，cbe **必须**显式拒绝——语义化英文诊断（含被饰
   变量名与「编译期常量初始化器」引导），**禁止**静默产出不可编译
   或语义错误的 C。
   - **验收条件**：非可折叠形态（如初始化器引用运行期函数返回值）
     → cbe 报错且错误文本含变量名；产物落盘不发生

3. **func/方法装饰器终态（态 a：编译期应用收编）**：函数级/方法级
   声明装饰器经 decorate_func 物化趟（§5.32）在 sema 出树前编译期
   应用完毕——cbe 通道消费的是重塑后 FUNC_DECL 产物，**不再遭遇**
   func 装饰器；transform tr_func 的专用诊断降级为**不可达防御位**
   （保留诊断代码，语义为不变式破坏信号而非「不支持」声明；
   US202612190002 态 a 升位）。
   - **验收条件**：09-metadata.cx / e2e 用例 func 装饰器经 cbe 黑盒
     编译运行通过，输出断言内容（非 expect_diag 拒绝态）
   - **验收条件**：防御位保留且仅在不变式破坏时可达（白盒注入残留
     节点断言诊断触发）

4. **出树零装饰器残留不变式（var 面 + func/方法面）**：decorate 层
   既有契约（var 装饰器节点全消费、材质化进 VALUE 槽）维持，**扩面**
   覆盖 func/方法装饰器（§5.32 规则 4）——cbe validate/transform 对
   两面零额外放行需求，出树零 DECORATOR 节点挂接于 var/func/方法
   声明即白名单自然通过（#529 白名单不变式维持）。
   - **验收条件**：`[[twice]] var` 与 `[[add100]] func` 两面经白名单
     校验零 decorator 拦截
   - **验收条件**：若 transform 防御位对材质化后形态误拦，摘除防御位
     并保白名单不动

5. **comptime func 渲染形态**：模块级 comptime func 的 C 产物形态
   与被饰 var 折叠通道自洽——折叠通道消费的 comptime func 无运行期
   引用时从 C 产物剥离（不渲染对应 C 函数），**禁止**产出
   cc -Wunused-function 警告。
   - **验收条件**：09-metadata.cx C 产物 cc -std=c11 -Wall -Wextra
     零警告（含装饰器依赖的 comptime func 消亡路径）
   - **注记**：clux 自身 reach 层（§5.30）对编译期消费的 comptime
     func 发 `never used` WARNING 属编译器警告通道，不阻塞 build
     （`[[#keep()]]` 可消警），与 cc 警告无关

6. **探针门禁终态**：kDeferredFaces **移除** 09-metadata.cx 登记
   条目（func/method decorator 项随态 a 落地消解，US202612190002
   规则 3 升位）——`CbeConformanceGate` 回全绿；缓议面清单保留
   其余条目，unexpected face 判定通道（strstr 失配→FAIL）回归
   语义不变。
   - **验收条件**：`CbeConformanceGate*` 全绿（09-metadata.cx 不再
     出现在 kDeferredFaces）；其余 deferred face 条目回归零扰动

7. **反射面归属注记**：语言级反射（Meta.\*/Kind.variant_\* 全家，
   09-metadata.cx test 块内全部断言）**不在本 story 范围**——
   check 跳过 test 块体 + cbe 擦除 test 块（#T3.1）维持不变，
   反射实现独立立项。
   - **验收条件**：09-metadata.cx 反射断言的管线行为零变动
     （pipeline 零错误 + cbe 零可见）

### 5.31.2 交互流程

```mermaid
sequenceDiagram
    participant U as clux 用户
    participant S as sema decorate 层
    participant CE as cbe 折叠通道
    participant CC as cc 编译器

    U->>S: [[twice]] var decorated_var: i32 = 21;
    S->>S: decorate_var 材质化（既有）
    S-->>CE: STMT_VAR(VALUE=synthetic CALL(twice, 21))
    CE->>CE: CTFE 折叠（exec-1 同源求值）
    alt 折叠成功
        CE->>CC: static int32_t sym = 42;
        CC-->>U: 产物可编译运行（decorated_var ≡ 42）
    else 非可折叠
        CE-->>U: 语义化英文报错（含变量名）
    end
```

### 5.31.3 异常场景

1. **场景：被饰 var 初始化器非编译期可知**
   - **触发条件**：装饰器材质化后的 synthetic CALL 依赖运行期值
   - **系统行为**：cbe 显式拒绝（规则 2）
   - **用户感知**：英文错误，含变量名与「编译期常量初始化器」引导

2. **场景：func 装饰器遇 cbe（不可达防御）**
   - **触发条件**：transform tr_func 防御位遭遇 func 装饰器（仅不变
     式破坏时可触发，态 a 后正常编译流不可达）
   - **系统行为**：防御位诊断拒绝（降级为不变式回归信号，规则 3）
   - **用户感知**：防御位英文诊断（CI 可见）

3. **场景：装饰器求值本身报错**
   - **触发条件**：装饰器表达式 exec-1 求值产出 error
   - **系统行为**：sema 层既有拒绝（decorate_var 求值 error → ERROR
     diag 中止，US202612090001 既有），cbe 不触达
   - **用户感知**：既有 sema 诊断（零新诊断）

## 5.32 decorate_func 物化趟（func/方法装饰器编译期应用收编·态 a）

### 5.32.1 业务规则

1. **声明位 func/方法装饰器编译期应用**：函数级/方法级声明位装饰器
   **必须**在语义期 decorate 层编译期应用收编（态 a 终态）——装饰器
   表达式在 exec-1（同源求值环境）单次求值得 wrapper，以被饰函数值
   为实参应用（invoke）wrapper 得包装闭包值 w，自 w 静态回溯闭包体
   AST 片段，与被饰声明 AST 重塑为新 FUNC_DECL 并重绑原名。
   - **验收条件**：`[[add100]] func raw(x: i32) -> i32 { ... }` →
     出树后树中含重塑产物（原体改名实体 + 新体重绑原名），调用点
     `raw(5)` 语义 ≡ 包装后调用（e2e 黑盒断言输出）
   - **验收条件**：class 成员方法装饰器经 sema 全局化后同通道收编
     （方法面与顶层 func 面同一物化协议）
   - **验收条件**：同一函数/方法多装饰器按源序正确叠放
     （`[[a]][[b]] fn f` ≡ `a(b(f))` 应用序，e2e 断言）

   - **适用域**：模块级 func、函数体内局部 func 与 class 成员方法
     （声明位）——局部面与模块级同一物化协议（T0.7 裁决 2026-12-19：
     被饰函数值经 declare_named=false 求值创建，只做签名求值+挂 ast，
     不依赖运行期局部帧；与局部泛型实例化「依赖局部环境的 comptime」
     同构）。装饰器表达式/包装捕获依赖运行期局部值时经捕获静态化
     门禁拒绝（规则 3 同一约束族，异常场景 4）。泛型函数
     （func_template，STMT_FUNC 带泛型形参）声明位装饰器同不在物化
     域（T0.6 裁决：func_template 值非 func 值、捕获静态化无保证，
     沿 P14「泛型按实例计算」语义另行裁决）——显式拒绝（英文诊断）

2. **双实体协议（防自引用死循环）**：重塑产物**必须**为双实体形态——
   被饰函数原体改名保留（合成空间名），新体重绑原名且对原体的引用
   显式指向改名后实体。**禁止**产出新体对自身（原名引用）的循环
   定义形态。
   - **验收条件**：新体重塑体内部引用被饰原函数处指向改名实体，
     不指向新体自身（白盒 golden 断言树形态）
   - **验收条件**：`[[log]] func f` 内部递归调用 `f(...)` 时递归
     语义正确（T0.3 实证协议：递归引用叶零改写，递归调用经 check-1
     名字解析天然走新体=包装后版本，逐层新体→原体交替，e2e 断言
     可终止且与态 b 基线输出零 diff）

3. **捕获静态化门禁**：包装闭包值 w 的捕获值**必须**编译期可知，
   分流处置——func 值捕获→静态替换为对应声明的引用形态；字面量
   捕获→inline 进重塑产物；运行期值捕获→**ERROR**（英文诊断，含
   被饰函数名与「compile-time known」引导），**禁止**静默产出半
   重塑树（PASS_IN_PLACE 失败自毁契约）。
   - **验收条件**：捕获含运行期值（如模块级运行期 var 引用）→
     sema 报错且编译中止，错误文本含被饰函数名（英文）
   - **验收条件**：捕获为 func 值/字面量时重塑正确落地
     （e2e 黑盒输出断言）

4. **出树零 func 装饰器残留不变式**：decorate 层出树后全树**必须**
   零 STMT_FUNC 装饰器残留（对齐 §5.31 规则 4 var 面）——func/方法
   装饰器节点全消费，下游层（classflat 及之后）与 cbe 不得再遭遇
   func 装饰器。
   - **验收条件**：含 func/方法装饰器的源经管线后，出树节点扫描
     零 DECORATOR 挂接于 STMT_FUNC/方法声明（白盒断言）
   - **验收条件**：e2e 全量零回归（var 面零扰动，黑盒零 diff）

### 5.32.2 交互流程

```mermaid
sequenceDiagram
    participant U as clux 用户
    participant S as sema decorate 层
    participant E as exec-1 求值环境
    participant T as 出树（下游层/cbe）

    U->>S: [[add100]] func raw(x: i32) -> i32 {...}
    S->>E: 求值装饰器表达式 add100
    E-->>S: wrapper（func 值）
    S->>E: invoke wrapper(源函数值 raw)
    E-->>S: 包装闭包值 w
    S->>S: 回溯 w 的闭包体 AST（func 值 ast 载体）
    alt 捕获全部编译期可知
        S->>S: 双实体重塑：原体改名保体 + 新体重绑原名（捕获静态替换）
        S-->>T: 出树（零 func 装饰器残留）
        T-->>U: 调用点语义 ≡ 包装后调用（exec/cbe 双端一致）
    else 捕获含运行期值
        S-->>U: ERROR（英文，含函数名与 compile-time known 引导）
    end
```

### 5.32.3 异常场景

1. **场景：包装闭包捕获含运行期值**
   - **触发条件**：decorator 返回的包装闭包捕获了运行期才可知的量
   - **系统行为**：sema decorate 层 ERROR 并销毁输入树（门禁规则 3）
   - **用户感知**：英文错误，含被饰函数名与「compile-time known」引导

2. **场景：装饰器表达式求值失败**
   - **触发条件**：装饰器表达式 exec-1 求值产出 error
   - **系统行为**：sema 层既有拒绝通道（与 var 面同构），零新诊断
   - **用户感知**：既有 sema 诊断

3. **场景：下游遭遇 func 装饰器残留（不变式破坏）**
   - **触发条件**：cbe transform tr_func 防御位遭遇 func 装饰器
     （理论上不可达）
   - **系统行为**：防御性诊断拒绝（降级为不可达防御位，遭遇即暴露
     不变式破坏，不静默吞过）
   - **用户感知**：防御位英文诊断（不变式回归信号，CI 可见）

4. **场景：局部面 func 装饰器捕获依赖运行期局部值**
   - **触发条件**：函数体内声明位使用 func 装饰器，且装饰器表达式
     求值或包装闭包捕获依赖该函数运行期才可知的局部值
     （`fn f() { var n = ...; [[wrap(n)]] func helper() {...} }`）
   - **系统行为**：sema decorate 层对局部面与模块级走同一物化通道
     （T0.7 裁决：被饰函数值求值=签名求值+挂 ast，不依赖运行期局部
     帧）；装饰器表达式/包装捕获命中运行期局部值时经捕获静态化门禁
     ERROR（规则 3 同一约束族），失败自毁树
   - **用户感知**：英文错误，含被饰函数名与「compile-time known」
     引导（与规则 3 门禁同族，非局部面一刀切拒绝）

# 第6章：数据约束

## 6.1 命名约束（三分法规范）

| 规则 | 形态 | 示例 |
|------|------|------|
| 用户命名钩子 | `__name__` | `__dispose__` |
| 合成空间 | `$` 前缀，用户禁入（check 报错） | `$closure$f$1`、`$defer$1`、`$iter` |
| 连接消歧 | `$` 中缀 + 统一自增 id（synth_seq，**每取号单元单点取号**） | `main$aaa$1` |
| 协议键 | `protocol` 键落合成空间，同名用户标识符放行并存 | `$callee`/`$env` vs 用户 `callee`/`env` |
| 装饰器原体改名 | `$decorated$` 前缀合成空间名（用户禁入语义同 `$` 前缀），双实体协议原体保体标识 | `$decorated$raw` |

**约束**：改名后实体名落合成空间，check 层沿用 `$` 报错语义（用户
不可显式引用）；`[[#keep()]]`/`[[#name()]]` 标记协议（§5.30）对改名
实体的适用性沿用既有 keep/orig 面语义。

## 6.2 类型系统约束

| 约束 | 内容 |
|------|------|
| interface 位置限定 | 仅 extends 宾语（`T: Interface`），不可作变量/字段/参数类型 |
| interface 约束域 | 仅 class 可作为泛型约束满足者；struct 无行为可约束，报约束不满足 |
| 所有权编码 | 运行期零标志；type kind + type_t.ownership 正交字段 |
| out 限定符 | 类型限定符（与 const/volatile 同层正交）：`*out T` 形参指针间接位 + 显式 `var x: out T = undefined;` must-init 契约；qualifier 传播经成员访问递归；判等严格、extends `*T` 单向降级；编译期标注，检查期结束后擦除（§6.8） |
| 类型 seal | 全类型 seal 完整性机制；void 天然不完整防御；`*void` 替代 opaque |
| 捕获表判等 | func 类型含捕获表 → 互捕被类型判等拒绝（块级闭包互递归不支持，定稿） |
| class 类型身份 | class 以声明身份参与判等/赋值/传参；字段表结构相似不产生任何隐式转换（构造函数/复制构造为唯一出生与复制通道） |
| 鸭子互赋域 | struct↔struct（字段表判等 + 鸭子互赋通道不变）；class 与任何类型（含另一 class）赋值必须类型严格相等（指针场景上行转换除外） |
| 四钩子合成标记 | class 类型携带「钩子显式/合成」状态，供 exec 派发与 sema 检查判定递归终点（合成体对全非 class 字段可退化） |
| 平凡性标志 | 类型构造期推导平凡/非平凡标志（非 class 且全成员/元素/载荷平凡 → 平凡，任意嵌套深度递归；class 一律非平凡）；copy/assign/dispose 通道按平凡性分流——平凡退化 memcpy/无操作，非平凡逐成员递归经钩子；cunion 禁 class 值形态（`*A` 合法）；tag union 允许 class 变体，平凡性按变体成员聚合 |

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
| desugar 层 | 无 DEFER/FOREACH 语法节点（defer→带合成 loc 的普通 func、foreach→索引 for） |
| closure 层 | 闭包仅存 env+callee 平面形态（`$closure$f$N`/`$callee$f$N`/`$env`） |
| lift 层 | 模块作用域外无局部类型/函数声明（提升项已 mangled 至模块级） |
| method 层 | 无 member_call（已改写为 Type$name 自由函数调用） |
| anon 层 | 无匿名构造（已具名化） |
| lifecycle 层 | RAII dispose/unwind 已展开 |
| hoist 层 | 块级提升项已收口（提升链完整性） |
| 检查期（typecheck 层） | 树完整通过值层复核 |
| 检查期（flowcheck 层） | 树完整通过控制流/DFA/TDZ/作用域结构检查（含 defer 退化形态；诊断已产出则管线中止） |
| erase_out 层 | 零 out 限定符残留——type 对象 out 标注位已清（qualifier 编码，`*out T`→`*T`）（US202612150001 编译期标注擦除） |
| classdown 层 | 零 class 四 kind 残留（STMT_CLASS/EXPR_CLASS_DECL/CLASS_MEMBERS/CLASS_MEMBER 已转写为 struct 宿主同构形态——#547 class 纯化：sema 结束时 class 退化为 struct + function，字段集仅 FIELD + STRUCT_EMBED 存活（`...T;` 嵌入成员 AST 原样保留），下游 cbe 零 class 可见） |
| 输出期 | program_t 形态与 6.5 下游契约一致（decls + strings intern）；id 前缀残留扫描（`$t$`/`$f$` 叶逃逸报形态违约）；零 magic 派发形态残余——钩子宿主上的二元/一元运算符已固化为调用、`::` 方法调用已固化（无 receiver 前置）、`==`/`!=` 对复合类型已折叠（`__eq__` 调用或 `$eq` 合成调用）、index/slice/assign/deref 钩子链已固化（US202612140001） |

- **验收条件**：每个边界契约有对应 golden 快照/边界断言 → 违约即快速失败
- **验收条件**：6.5 emit 形态约束在输出期产物上逐条成立 → 下游契约不变

## 6.8 out 类型限定约束（US202612150001）

> （原为：6.8 out 类型修饰约束（US202612080001）——全文按两轴正交模型改写）

1. **qualifier 正交字段（原为：CLUX_TYPE_OUT 包装 kind 三形态编码）**：
   out 落类型层 **qualifier 正交字段**（与 const/volatile/ownership 同层正交，
   参照 ownership 先例），非独立包装 kind。`*out T` = 指针 kind + 目标类型
   带 out 限定符字段；判等对 out 严格（`*out i32` ≠ `*i32`）。
2. **兼容运算（原为：四向偏序表）**：类型兼容运算仅一套单向门
   `*out T` extends `*T`；递归点单向门防复合泄漏（unwrap 比较，维持）。
3. **帧内状态**：`*out` 形参的未履行/已履行状态（out_pending）与字段级
   TDZ 位图（field_tdz）是**函数帧内 DFA 状态**，不入类型编码（类型签名恒定）。
4. **编译期标注擦除**：out 限定符标注仅检查期存活；检查期产物树上零 out
   残留是管线边界形态契约（§6.7 检查期边界之后加验）。`#out` 语法节点
   随内建删除消失，擦除趟仅处理 out 限定符标注。
5. **判定复杂度约束**：out 位置/结构判定 O(1)（qualifier 字段/结构检查），
   不引入别名分析（`*out T` 仅形参合法从根上消除别名追踪需求）。
6. **运行期零变化**：擦除后 out 指针即普通指针，exec 引擎层零感知（硬约束）。

## 6.9 模块标识（US202612160001）

1. **模块 key**：规范路径（Windows/POSIX 分隔符统一归一；大小写 Windows
   容忍但不依赖）——全编译会话内唯一。
2. **模块名**：文件 stem（展示/诊断用）；入口模块 "main" 为兼容特例。
3. **import alias**：import 语句声明的别名，使用方模块内引用被导入模块的
   唯一入口。
4. **exports 产出时机（修订）**：依赖模块完整编译（含导出面产出）先于
   使用方 sema（原为：exports 为 run 阶段产出，使用方编译期不可查——
   M5 遗留时序矛盾由拓扑编译顺序消除，§5.6 规则 2）。

## 6.10 诊断分级约束（US202612180001）

1. **级别枚举**：diag 分 ERROR/WARNING/NOTE 三级（引擎既有枚举，
   US202612180001 启用 WARNING 级的首个生产消费面）。
2. **阻断语义**：`has_error` 只数 ERROR 级——WARNING/NOTE 不阻断
   编译、不计入 has_error、不拦截产物；管线各级 has_error 门
   （检查期入口门/输出门）语义不变。
3. **渲染前缀**：WARNING 渲染首行前缀 `warning`（level_name 通道，
   Rust 风格诊断块复用 core/error 渲染）。
4. **警告语言**：新增警告文案一律英文（存量中文治理另有专项）。

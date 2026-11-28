# clux 编译器全量规格文档

> 对照基准快照（2026-11-28，dev 分支 @ c7df4e4）。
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
| 提升 | 块内声明登记入 hoist 表并改名到模块级 | hoisting | - |
| 物化 | 泛型实例在 walk 期经 exec 真实构建 | instantiation | - |
| 脱糖 | 高层语言构造改写为下游无需感知的规范化 AST | desugaring | - |
| 退化 | 闭包转为 env struct + 自由 callee 函数的形态归一 | closure degradation | - |
| 影子值 | check 层与真值同构的类型检查用值 | shadow value | - |
| 作用域树 | 词法作用域构成的树，check 按树遍历 | scope tree | - |
| 风格克隆 | emit 对原树的一次融合克隆，携带多通道改名环境 | fusion clone | - |
| 通道 | emit 克隆中一个正交变换维度（renames/closures/…） | channel | - |
| 合成空间 | `$` 前缀名字空间，用户不可进入 | synthetic namespace | - |
| synth_seq | 合成名自增序号（全局单调，walk/emit 共用） | synth sequence | - |
| per-site 表 | 按引用出现点（叶指针）解析提升项的表 | per-site resolve table | - |
| CTFE | 编译期函数求值，exec 的本质 | compile-time function evaluation | CTFE |
| RAII | 作用域退出自动析构（#dispose 协议 + unwind 展开） | RAII | - |
| bail | 闭包退化不可达时显式退出的语义码（-2/-3/-4） | bail code | - |
| TDZ | 暂时性死区（value 标记+首赋值清除+消费校验） | temporal dead zone | TDZ |
| 捕获表 | func 类型内嵌的闭包捕获形态（判等参与） | capture table | - |
| unwinding | break/continue/return 处按水位展开析构 | unwinding | - |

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
| 测试基线 | 全量 gtest 绿（当前 2822）+ conformance 通过 |
| 模块拆分 | 主文件留生命周期+共享工具；expr/stmt/call 分文件；新增源文件 touch CMakeLists（禁止根目录 cmake .） |
| unparse 测试 | EXPECT_STREC 精确断言，防 fallback 掩盖漏分派 |
| 双 emit 禁令 | expect_sema_text 单 emit（synth_seq 不幂等） |
| 诊断语义化 | 错误消息描述语义问题并指向源码；重复扫描即重复诊断（装饰器求值随扫描走） |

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

## 5.2 语义检查（check，§8）

- 名字解析：作用域树 + 激活符号；同层同名提升声明逐块预扫描（块 scope），
  函数体直下声明帧入口登记跳过二次扫描（frame_body_block 标记）。
- 类型检查：两类型判等（qualifier 静态委托、捕获表参与判等）；结构化子类型
  经复合递归泄漏防护（`*T extends *const U ⟺ T extends U` 单向门）。
- 调用交验：静态检查只交验签名，不递归进函数体。
- DFA：确定性赋值；TDZ；模块级 var 前向引用编译期可知性校验（C 规范）。

## 5.3 闭包与脱糖（现状形态，US202611280001 改造域）

- 全部脱糖在单次 emit 融合克隆内完成（~10 通道：renames/instants/consts/
  prunes/anons/methods/closures/dispose/lift/unwind），通道间靠名字文本匹配。
- 闭包退化协议（P3 批次 2 后）：
  - `var f: $closure$f$N = .$closure$f$N{$callee = $callee$f$N}`；
  - `struct $closure$f$N { $callee: func (*$closure$f$N) -> R; }`；
  - `func $callee$f$N($env: *$closure$f$N, ...)`；体内 `$env.<name>`；
  - 调用点 `f.$callee(f.&, args)`；自递归 `$env.$callee($env, args)`。
- 形态统一：模块级函数 env 恒只含 `$callee`；owner==NULL 为正常属性。
- 合成名统一自增 id（synth_seq 全局单调）；嵌套资格 AST 包含判定；
  bail -2/-3/-4。
- 已知结构性问题：通道耦合 O(N²)、命名文本匹配、非幂等 emit——归一化管线
  重排（P1-P9）为目标态，见 US202611280001。

## 5.4 泛型（§6）

walk 期物化 + 实例体纳入检查；where 约束绑定后求值（interface 真实构建 +
逐参判定 + 剔除）；调用点推导（实参类型合一）；参数包绑定/展开；泛型默认值
（类型/值参数）；F-bounded 约束；泛型 interface。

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

# 第6章：数据约束

## 6.1 命名约束（三分法规范）

| 规则 | 形态 | 示例 |
|------|------|------|
| 用户命名钩子 | `__name__` | `__dispose__` |
| 合成空间 | `$` 前缀，用户禁入（check 报错） | `$closure$f$1`、`$defer$1`、`$iter` |
| 连接消歧 | `$` 中缀 + 统一自增 id（synth_seq，walk/emit 共用序号流） | `main$aaa$1` |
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

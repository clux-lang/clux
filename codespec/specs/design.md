# clux 编译器全量设计文档

> 对照基准快照（2026-11-28，dev 分支 @ c7df4e4）。本文件是
> US202611280001-sema归一化管线重排 及后续增量设计的全量设计基线。
> 权威规范：docs/whitepaper/（语言规范）+ docs/sema-design.md（sema 阶段权威设计）。

## 1. 系统架构总览

### 1.1 架构模式

clux 是一门系统级语言（类 C 值语义 + RAII + 闭包 + 泛型 + 模块），其工具链为
**分层编译流水线**架构——每阶段在边界快速失败，不让上游错误级联到下游：

```
源码(.cx) → lexer → parser(AST) → sema(语义分析+脱糖) → program_t → compiler/VM(另仓库)
                                      ↘ exec(CTFE 解释执行，sema 内部消费)
```

关键架构决策：

| 决策 | 内容 |
|------|------|
| 纯 AST 产物 | sema 全程操作 AST（node_t），不建 IR；产物 program_t 为中性交接物 |
| 两层 AST | 声明本体归 expression（EXPR_FUNC_DECL 等），装饰器归 statement 包装层 |
| 作用域树 + shadow 执行 | check 层先建词法作用域树，再用 shadow 值按树遍历做类型检查，scope 管理与检查分离 |
| 单所有权 + type kind 编码所有权 | 运行期零标志；所有权先由 type kind 后由 type_t.ownership 正交字段编码 |
| 统一内存通道 | 全部堆内存经 allocator_t（arena 等新分配器块内存也须走 allocator），保证泄露检测完整性 |
| 运行期机制降级为编译期 AST 糖 | defer 等运行期隐式控制流在 sema 改写为编译期 AST 语法糖，下游零感知 |
| 名字合成三分法 | `__name__` 钩子 / `$` 前缀合成空间 / `$` 中缀连接消歧；check 层对 `$` 报错 |

### 1.2 模块清单

| 模块 | 核心职责 | 依赖模块 | 关键组件 |
|------|----------|----------|----------|
| core | 基础设施：分配器/容器/错误/位置/程序交接物 | ICU(第三方) | allocator, vec, rbtree, string, program_t, error, perf |
| parser | lexer + 递归下降解析 + AST 节点 + unparse 序列化 | core | parser, lexer, node_*, unparse |
| sema | 语义分析 + 全部脱糖 + 合法性检查 + emit 克隆 | core, parser, engine | sema, check, closure, clone, lift, dispose, ctfe, render |
| engine | 类型系统 + 值 + 作用域 + 模块（解释执行基座） | core | type, value, scope, struct, func, template, module, interface |
| exec | CTFE 解释执行（walk/物化/装饰器/泛型约束求值） | core, parser, engine | exec, expr, stmt, call, generic, literal, builtin |
| cmd | CLI 子命令 | core, parser, sema | clux build/run/test/format/install/version/perf |

源文件分拆纪律：主文件留生命周期+共享工具，expr/stmt/call 分文件，
CMake `aux_source_directory` 按目录收集（新增源文件须 touch CMakeLists 触发重扫）。

### 1.3 系统架构图

```mermaid
graph TB
    subgraph cmd 层
        CLI[clux CLI: build/run/test/format]
    end

    subgraph parser 层
        LEX[lexer]
        PAR[parser 递归下降]
        AST[node_t AST 60+ 节点类型]
        UNP[unparse 序列化]
    end

    subgraph sema 层
        WALK[sema_walk 提升+回填+物化+检查]
        DEG[脱糖通道 ~10 个]
        EMIT[sema_emit 融合克隆]
    end

    subgraph exec 层(CTFE)
        EXE[解释执行: expr/stmt/call/generic]
    end

    subgraph engine 层
        TY[type_t 类型系统]
        VAL[value_t + scope 树]
        MOD[modules rbtree]
    end

    subgraph core 层
        ALLOC[allocator_t 统一内存通道]
        CONT[vec/rbtree/string]
        PROG[program_t 中性交接物]
    end

    CLI --> PAR --> LEX
    PAR --> AST
    AST --> WALK --> DEG --> EMIT
    WALK --> EXE
    EXE --> TY
    EXE --> VAL
    EXE --> MOD
    EMIT --> PROG
    PROG --> OUTC[下游 compiler/VM（另仓库）]
    ALLOC -.统一分配.-> TY & VAL & AST & PROG
```

## 2. 模块设计

### 2.1 core

#### 2.1.1 模块职责

- `allocator`：统一内存通道。跟踪 total/max bytes，超预算 panic（`CLUX_MEM_LIMIT`
  覆盖）；Windows malloc 不返回 NULL 须应用层兜底。
- `vec`/`rbtree`/`hash`：容器。**容器不持有元素所有权**——delete 只释放自身，
  set/erase 返回被替换/删除的元素；key 由调用方提供。
- `string`：字符串。append 必须几何扩容（精确扩容退化 O(n²)）。
- `program`：sema → compiler 中性交接物。一个 module 一个 program_t
  （decls 顶层声明集 + strings 常量字符串表 intern 去重）；内存全部来自构造时
  传入的 allocator，所有权归调用方。
- `error`/`location`/`position`/`perf`/`json`/`cmdline`：错误、源码定位、
  性能计数（数字 name + 环形槽位）、序列化、命令行解析。

#### 2.1.2 容器两约定（跨模块契约）

1. **容器不持有元素所有权**：vec/rbtree 无 own 参数。持有引用元素的向量在
   删除时须显式释放元素（闭包退化批次1曾因此泄漏）。
2. **同键多语义分桶**：索引按粗键（hash/kind）映射桶容器，桶内判别用调用方
   谓词（children 类型表 kind 分桶即此模式）。

### 2.2 parser

#### 2.2.1 模块职责

lexer 产出 token（**lexer 层不报语义错误**——仅非法 UTF-8/缺闭合引号产出
CLUX_TOKEN_ERROR，无效转义等产出正常 token 交 parser）；parser 为递归下降，
read 函数契约：调用方备好 token，失败 push_error 后仍返回可安全释放的不完整
节点，token 访问器须 NULL 保护。

#### 2.2.2 AST 分层

- 声明本体（EXPR_FUNC_DECL/EXPR_STRUCT_DECL/EXPR_ENUM_DECL 等）进
  parser_read_expr_value；装饰器只在 STMT 包装层。
- children 手工维护：parent 关联/删除由调用方负责，children 兼作数组与 map
  （具名 children 下标即字段名）。
- 序列化：unparse.h/unparse.c（AST→文本）。**注意其 fallback 会掩盖漏分派的
  kind**（loc-text 回退输出"看似正确"原文），测试须用 EXPECT_STREC 精确断言。

#### 2.2.3 解析约束

- 闭合定界符也是运算符时按低一层优先级解析（defer 的 `|` 用 xor 层，
  implements 的 `&` 用 postfix 层）。
- 类型位置表达式解析必须避开 assign 层（TYPE/CONSTRAINT 槽用 ternary 层，
  否则吞掉 `= default`）。
- 同构语法用能力开关共享解析函数（allow_X 参数 + 公共前瞻 API）。

### 2.3 engine

#### 2.3.1 模块职责

类型系统与值系统，是 check（shadow 值）与 exec（真值）的共同基座。

- `type`：类型对象。正交属性提取（同一语义属性跨 kind 重复时提取为 type_t
  正交字段，消除组合爆炸）；qualifier（const/volatile）静态委托 vtable 转发；
  判等含捕获表（func 类型）。
- `value` + `scope`：scope 统一所有权——vars 做名称借用映射、owned 向量管
  生命周期；value_clone 自动 track；操作数栈只放借用引用（exec 零生命周期
  代码）；符号 is_active 定义点激活（lookup 跳过未激活符号，处理 var x=x+1）。
- `struct`：attribute/method/subtype 三张表；字段表判等（鸭子类型互赋）；
  指针向下兼容隐式转换（字段前缀兼容）。
- `template`/`interface_type`：模板（参数表+AST 载体）与 interface 类型
  （仅 extends 宾语——只能出现在约束位置 `T: Interface`，不可作变量/字段/
  参数类型）。
- `module`：modules rbtree + current_module + 作用域链
  global→module→closure→argument→body。
- `diag`：engine 托管 diag 数组（错误收集基础设施）。

### 2.4 exec（CTFE）

- exec 边界在函数体，本质是 CTFE：模块级语句（import/reexport/extern 等）
  不做 exec 分派，槽位 NULL 是设计决定。
- 静态检查函数调用只交验签名——调用点不递归进函数体，交验参数后直接产出
  return_type 的 shadow value。
- 泛型显式实例化（func/struct/type 模板 + 下标实例化入口）、约束检查
  （interface 真实构建 + 逐参判定）、调用点推导（callee 实参类型合一）。
- TDZ 机制（value 标记 + 首赋值清除 + 消费校验）。
- error 是引擎级硬错误值：捕获时直接销毁子 scope 树不走 pop_scope，
  避免 defer 二次错误。

### 2.5 sema（本次重构的核心模块）

#### 2.5.1 模块职责

权威设计 docs/sema-design.md。纯 AST 产物 + 语义回填：输入 parser 的
PROGRAM 树，输出 program_t（emit 克隆后的规范形态树）。内部三段式：
**walk → 资源表 → 逆向编排（emit）**。

#### 2.5.2 源文件划分

| 文件 | 职责 |
|------|------|
| sema.c | 生命周期、walk（提升/回填/物化触发）、hoist 登记表、site 表、emit 主循环 |
| check.c | 语义合法性检查（名字解析+类型检查+DFA，§8） |
| closure.c | 闭包退化（收集/嵌套判定/合成名/改写） |
| clone.c | 树克隆执行器（融合消费 ~10 通道的 renames 环境上下文） |
| lift.c | 提升（struct 成员/方法退化等 lift 通道） |
| dispose.c | RAII 析构展开（unwind 活跃栈/水位管理） |
| ctfe.c | comptime 求值接入 |
| render.c | 合成名渲染 |

#### 2.5.3 现行 emit 融合克隆架构（改造对象）

walk 在一棵**从不修改的原树**上登记资源表；emit 对原树做**一次融合克隆**，
克隆环境（sema_clone_env）携带 ~10 个正交通道，通道间靠**名字文本匹配**通信：

| 通道 | 内容 |
|------|------|
| renames | 提升项 mangled 改名（per-site 解析表 + 文本匹配兜底） |
| instants | 泛型实例化名回填 |
| consts | 常量回填 |
| prunes | comptime if 剪枝 / 剪除节点 |
| anons | 匿名构造具名化 |
| methods | struct 成员方法退化 |
| closures | 闭包退化（合成 $closure/$callee 声明+定义点+调用点改写） |
| dispose | RAII 析构展开 |
| lift | 临时提升模块 |
| unwind | unwind 活跃栈 + 水位管理（break/continue/return 展开） |

已知结构性问题（US202611280001 的动机）：通道间靠名字文本匹配互相感知，
新增语义须修 3~4 个通道，复杂度 O(通道数²)；近三批闭包退化补丁
（synth_seq 双取号、Scan-A/B/C 敏感名字域、per-site 表、check 逐块预扫描）
全是该病根的症状。

#### 2.5.4 闭包退化协议（现状，P3 批次 2 后）

```
var f: $closure$f$N = .$closure$f$N{$callee = $callee$f$N}
struct $closure$f$N { $callee: func (*$closure$f$N) -> R; }
func $callee$f$N($env: *$closure$f$N, 原形参...)
```

- 体内捕获改写 `$env.<name>`；调用点 `f.$callee(f.&, args)`；自递归
  `$env.$callee($env, args)`。
- 形态统一：所有函数（含模块级零捕获）统一走 env+callee 协议，模块级 env
  恒只含 `$callee` 单字段。
- 合成名统一自增 id（sema->synth_seq 全局单调，walk 期与 emit 期共用同一
  序号流）；**emit 对 synth_seq 不幂等**（重复 sema_emit 模块级条目二次取号）。
- 嵌套资格：AST 指针包含判定（closure_find_container），非名字前缀。
- 同名遮蔽三通道：check 逐块预扫描（frame_body_block 标记防装饰器重复
  求值）、per-site 解析表（模块级退化条目不跳过 site walk）、闭包 Scan
  结构化放行（closure_block_shadows/closure_path_shadowed）。
- bail 语义：-2 defer/非候选边界内引用；-3 经中间闭包跨层链；-4 按名引用
  容器。三条 diag 均真实。

#### 2.5.5 sema API（§7 定稿）

```c
sema_t *sema_create(engine_t *, allocator_t *out_allocator, ...);
void sema_walk(sema_t *, node_t *program);   /* 提升+回填+物化+检查 */
bool sema_has_error(const sema_t *);
program_t *sema_emit(sema_t *);              /* 融合克隆输出 */
void sema_destroy(sema_t *);
```

#### 2.5.6 初始化与运行

1. cmd 层创建 engine + sema（out_allocator 与 engine 无关）。
2. `sema_walk(program)`：按语句序遍历，逐条触发——hoist 登记表（同 owner
   同名 → ambiguous 错误）、类型表回填、泛型物化（exec 真实构建实例）、
   装饰器求值、check 合法性检查、闭包收集。
3. `sema_emit()`：site 表构建（sema_site_build）→ emit 主循环融合克隆 →
   program_set_decls 交接。
4. 生命周期：`sema_destroy(child)` 会释放 types vec 而 module_info 仍借用
   ——子 sema 销毁使 module_info 悬空，编译器读垃圾 len 致无限分配（已知
   陷阱，调用方负责顺序）。

### 2.6 cmd

CLI 子命令各一文件（build/run/test/format/install/version/perf）。
test 子命令跑仓库内 gtest 套件（tests/，当前基线 2822 绿）+ conformance/
自声明用例集。

## 3. 数据模型

### 3.1 实体关系

```mermaid
graph LR
    SRC[源码 .cx] -->|lexer| TOK[token]
    TOK -->|parser| AST[node_t AST]
    AST -->|sema walk 原树| TABLES[资源表: hoist/types/synth/site/closures]
    AST -->|sema emit 融合克隆| PROG[program_t]
    PROG --> CV[virtual 下游 compiler/VM]
    AST -->|exec CTFE| VAL[value_t/scope]
    TY[type_t] --> VAL
    MOD[module] --> VAL
```

### 3.2 核心数据结构

| 结构 | 定义 | 所有权要点 |
|------|------|-----------|
| node_t | AST 节点（60+ kind，children 兼作数组与 map） | parent/删除手工维护 |
| type_t | 类型对象（kind + ownership 正交字段） | engine types vec 持有 |
| value_t | 值（本体归 scope，栈上只放借用引用） | scope owned 向量管生命周期 |
| scope_t | 作用域（vars 借用映射 + owned 向量） | pop_scope 批量释放 |
| program_t | sema→compiler 交接物（decls + strings） | allocator 来自 out_allocator |
| sema_clone_env | emit 克隆环境（~10 通道上下文） | emit 期栈上生命周期 |

### 3.3 名字方案（mangling，§3）

- 提升项：`prefix$原名$N`（N 取自 synth_seq）。
- 合成空间 `$` 前缀：`$closure$f$N`、`$callee$f$N`、`$env`、`$defer$N`、
  `$iter`、`$i`；用户标识符禁止 `$`（check 层报错）。
- 协议键 `$callee`/`$env` 落合成空间，用户捕获/形参名 callee/env 放行并存。

## 4. 关键技术方案

### 4.1 泛型物化

walk 期物化（exec 真实构建实例）+ 实例体纳入检查通道；绑定后求值 where
约束（interface 真实构建 + 逐参判定 + 剔除）；调用点推导（callee 实参类型
合一）；参数包（绑定/展开/实例化）；F-bounded 约束。

### 4.2 RAII（§4.17）

- 析构糖：#dispose 装饰器协议；容器析构谓词按 kind 展开（?T/[N]T/tag union/
  元组）；synth 合成名 mangling；FFI 边界 disposable 禁令。
- unwind 展开：return 展开到全链 unwind；break/continue 展开到循环体水位；
  do-while continue 前插 gate；foreach 元素逐轮析构。
- $ret 引用待析构绑定形态。

### 4.3 装饰器

编译期计算（struct 方法装饰器 + 泛型按实例计算，exec 求值）+ check 层
检查通道（decorator 表达式诊断）。装饰器求值随 check 扫描走——重复扫描即
重复诊断。

### 4.4 模块系统（M5）

modules rbtree + current_module 切换 + 作用域链 global→module→closure→
argument→body；exports 为 run 阶段产出；跨模块类型引用走 IMPORT→GET_MEMBER
获取原始 type value（不折叠）；跨模块方法调用方法存 attributes 不拼符号名。

### 4.5 测试基建

- gtest（tests/，2822 用例），expect_sema_text 断言 unparse 产物文本。
- **expect_sema_text 不得双 emit**（synth_seq 不幂等，id 漂移）。
- WSL ASAN 纪律：`external_symbolizer_path=/usr/bin/addr2line`，
  PASSED 为最后一行即零泄漏；每次收尾必跑。
- conformance/ 自声明用例集（.cx + test 块，规范的执行对照）。
- 测试临时文件统一 CLUX_TEST_TMP_DIR（build/tmp），禁系统临时目录。

## 5. 部署架构

单仓自举构建：CMake 3.14+，C11 + C++20（测试）；第三方仅 ICU（源码子目录）
+ GoogleTest（FetchContent）。产物：clux CLI（Windows/WSL 双端验证）。
下游 compiler/VM 独立仓库，经 program_t 与字节码协议衔接——协议变更须覆盖
实现/定义/测试/示例/文档/外部插件六层，grep 旧名零残留为完成标准。

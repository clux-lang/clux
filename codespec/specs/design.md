# clux 编译器全量设计文档

> 对照基准快照（2026-12-01 更新，US202611280001 四段模型管线已合并）。
> 本文件是后续增量设计的全量设计基线。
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
| struct/class 架构分离 | struct 纯数据记录（鸭子互赋 + 平凡生命周期）；class 类型身份制 + 四钩子 + extends + pub 封装；平凡性类型构造期推导分流生命周期通道（§4.6） |

### 1.2 模块清单

| 模块 | 核心职责 | 依赖模块 | 关键组件 |
|------|----------|----------|----------|
| core | 基础设施：分配器/容器/错误/位置/程序交接物 | ICU(第三方) | allocator, vec, rbtree, string, program_t, error, perf |
| parser | lexer + 递归下降解析 + AST 节点 + unparse 序列化 | core | parser, lexer, node_*, unparse |
| sema | 语义分析 + 全部脱糖 + 合法性检查 + 纯克隆输出（四段模型管线） | core, parser, engine | sema, pipeline, phase_a, check1, mount, fixpoint, pass_n1..n5, phase_c, pass_output, verify |
| engine | 类型系统 + 值 + 作用域 + 模块（解释执行基座） | core | type, value, scope, struct, class, func, template, module, interface |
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

    subgraph sema 层(四段模型管线)
        PIPE[pipeline 四段编排 + verify 边界校验]
        PHA[phase_a 语义期: check-1⇄exec-1 交织至不动点]
        NRM[归一期 N1..N5 纯形态线性 per-pass]
        PHC[phase_c 检查期: check-2 结构检查]
        OUTP[pass_output 输出期: id 消解+纯克隆]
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
    AST --> PIPE
    PIPE --> PHA --> NRM --> PHC --> OUTP
    PHA --> EXE
    EXE --> TY
    EXE --> VAL
    EXE --> MOD
    OUTP --> PROG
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
- `struct`：纯数据记录——字段表 + `...` 嵌入；字段表判等（鸭子类型互赋，
  判 kind 拒 class 含对端）；指针向下兼容隐式转换（字段前缀兼容）。
- `class`（`src/engine/class.c`）：类型身份制——attributes/methods/subtypes
  三表 + 四钩子显式/合成标记 + trivial=NON_TRIVIAL；vtable 复用 struct 实现
  函数（field/deref/assign），**safe_cast 不绑**（鸭子域天然退出）。
- 平凡性推导：type_t 正交字段 `trivial`（三态，UNKNOWN 仅推导中间态），
  seal 布局定型后急切递归推导固化；seal 前查询一律 UNKNOWN panic
  （fail-fast）。推导规则：class ⟹ 非平凡；`[N]T`/`?T`/tuple/tag union
  按成员（变体）聚合；指针/标量/slice 平凡。
- cunion：类型构造期拒绝 class 值形态成员（含容器嵌套任意深度递归检查，
  `*A` 合法）；tag union 放开 class 值形态变体——dispose/copy 按活跃 tag
  于 is 判定链内派发变体钩子，变体切换先析构旧活跃变体。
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

### 2.5 sema（四段模型管线，US202611280001 重写落地）

#### 2.5.1 模块职责

权威设计 docs/sema-design.md。纯 AST 产物：输入 parser 的 PROGRAM 树
（**sema_walk 消耗输入树**），输出 program_t（输出期纯克隆的规范形态树）。
内部四段模型：**语义期（check-1 & exec-1 复合交织至不动点）→ 归一期
（N1..N5 纯形态线性 per-pass）→ 检查期（check-2 结构检查）→ 输出期
（id 消解 + 纯克隆）**。三个计算体：

- **exec-1**：语义期内的编译期执行体（基于 clux_context_t 独立实例），
  **exec 是唯一编译期求值器**——comptime var/if/foreach 求值、装饰器求值
  应用、泛型单态化全走 exec 函数族。
- **check-1**：值/表达式合法性检查（check_expr/check_call_value 家族，
  scope 树 + shadow value 演算）——源码形态固化树上执行。
- **check-2**：宏观上下文合法性检查——控制流/DFA/TDZ/作用域遮蔽，归一期
  产物树上执行，defer 退化形态零特判全量进检。

#### 2.5.2 源文件划分

| 文件 | 职责 |
|------|------|
| sema.c | 门面：生命周期；sema_walk → pipeline_run、sema_emit → pipeline_output 重接线 |
| pipeline.c | 四段编排：pass 链表、arena 链交替、final arena 槽、runner 循环 |
| phase_a.c | 语义期复合体：exec-1 环境、工作队列、不动点循环、comptime 求值/剪枝、装饰器应用、泛型物化、固化树产出；class 域变换：extends 成员迁移展开 → 四钩子 AST 合成 → 位置构造改写 `__init__` 调用 → 成员平铺（内部类型/属性全局化 ②e，`C$T`/`C$x` 合成名 + 引用改写） |
| check1.c | check-1：check_expr/check_call_value 家族（shadow 演算） |
| mount.c | 不动点 id 挂载 + 显式化回填（TYPE 槽 id 叶、字面量后缀、函数 id） |
| fixpoint.c | 不动点表（id → 对象 + 展示名；类型/函数两表分立；结构化路径键） |
| pass_n1_desugar.c | N1：defer→普通 func + defer 栈 LIFO；foreach→索引 for |
| pass_n2_closure.c | N2：闭包退化 env+callee 平面形态 |
| pass_n3_lift.c | N3：局部提升 + mangling（展示名定夺，树上 id 零改写） |
| pass_n4_method.c | N4：class 方法全局化（CLASS_MEMBER 解壳，`$f$N` id + `C.m` 键） + member_call 退化（双宿主分派：STRUCT/CLASS 各自 is_method） |
| pass_n5_anon_raii.c | N5：匿名具名化 + RAII dispose/lift/unwind 展开；构造源形态二分——匿名 `.{...}` 不铺平走临时三连（物化 → __init_copy__ → __dispose__），显式类型化 `.T{...}` 维持到位构造；dispose/copy 按 trivial 分流（平凡 memcpy 块合并、非平凡逐成员经钩子） |
| phase_c.c | 检查期 check-2：控制流/DFA/TDZ/作用域树遮蔽；out 义务检查（must-init/写前禁读/签名清除/out const 时序门，类型驱动——phase_c 按名豁免通道已于 US202612080001 批E-1 删除） |
| pass_erase_out.c | 擦除趟（表位 8，检查期后/输出前）：OUT 类型前缀剥除 + `#out(a)` 改写回 `a.&`——编译期标注擦除，检查后产物零 OUT/零 #out 残留 |
| pass_output.c | 输出期：id 消解 + 纯克隆 → program_t（带错守卫） |
| verify.c | 边界校验（形态契约表 + id 残留扫描） |

#### 2.5.3 闭包退化协议（N2 目标形态）

```
var f: $closure$f$N = .$closure$f$N{$callee = $callee$f$N}
struct $closure$f$N { $callee: func (*$closure$f$N) -> R; }
func $callee$f$N($env: *$closure$f$N, 原形参...)
```

- 体内捕获改写 `$env.<name>`；调用点 `f.$callee(f.&, args)`；自递归
  `$env.$callee($env, args)`。
- 形态统一：所有函数（含模块级零捕获）统一走 env+callee 协议，模块级 env
  恒只含 `$callee` 单字段。
- synth_seq 每取号单元独立计数器（语义期一个、N1..N5 各一），单元内幂等；
  跨单元冲突由名字语义域隔离兜底。
- 嵌套资格：AST 指针包含判定，非名字前缀。
- bail 语义码保留：-2 defer/非候选边界内引用；-3 经中间闭包跨层链；
  -4 按名引用容器——达成路径为 id 直查 + 结构化判定（敏感名字域扫描/
  per-site 表已删除）。

#### 2.5.4 不动点内部 id 协议

类型对象与函数对象是语义期演算的编译期不动点：语义期收尾（check-1 成功后）
建立不动点表，树上引用固化为内部 id——原生/具名类型**原名即 id**，复合类型
`$t$N`，函数 `$f$N`（函数表条目键 = 结构化路径键，`#b` 块帧隔离）。归一期
提升类 pass 孤立移动对象（改表内展示名，树上 id 叶零改写）；输出期消解
id → 最终展示名写回，verify 扫描 `$t$`/`$f$` 残留。挂载点：TYPE 槽 id 叶
回填（含推断显式化）、CONSTRUCT 根、CALL callee/函数定义名、无后缀整数
字面量按绑定类型补齐后缀。

#### 2.5.5 sema API（签名不变，内部重接线）

```c
sema_t *sema_create(engine_t *, allocator_t *out_allocator, ...);
void sema_walk(sema_t *, node_t *program);   /* 消耗输入树；pipeline_run 四段 */
bool sema_has_error(const sema_t *);
program_t *sema_emit(sema_t *);              /* pipeline_output：id 消解+纯克隆 */
void sema_destroy(sema_t *);
```

#### 2.5.6 内存与运行时序

1. cmd 层创建 engine + sema（out_allocator 与 engine 无关）。
2. `sema_walk(program)`：
   - 语义期：工作树原地修改（剪枝/引用折叠/实例拼接），收敛后深克隆产
     固化树、原树销毁；check-1 在深克隆后全树演算（类型结果按固化树
     节点指针记录）。
   - 归一期：per-pass arena 链交替——pass N 从 arena_{N-1} 读树、产树写
     arena_N，完成后销毁 arena_{N-1}，**内存峰值恒定 2 棵树**；每 pass
     出口 verify 形态契约校验。
   - 检查期：check-2 结构检查；输出期：纯克隆 program_t。
3. **mount_arena**：树上 loc 借用的合成文本（id 叶、后缀、折叠字面量、
   实例名）挂 sema 持有的 mount_arena（跨 pass 存活至输出期消解），
   不分配在 pass 自己的 arena。
4. **final arena 槽**：管线最终树的 arena 挂 sema（生命周期延至 emit
   消费或 destroy），防产树后悬空。
5. 生命周期：`sema_destroy(child)` 已收口——module_info 悬空陷阱不再存在。

### 2.6 cmd

CLI 子命令各一文件（build/run/test/format/install/version/perf）。
test 子命令跑仓库内 gtest 套件（tests/，struct/class 架构分离收口基线
3188 绿）+ conformance/ 自声明用例集。

## 3. 数据模型

### 3.1 实体关系

```mermaid
graph LR
    SRC[源码 .cx] -->|lexer| TOK[token]
    TOK -->|parser| AST[node_t AST]
    AST -->|语义期 check-1⇄exec-1| FIX[固化树 + 不动点表 id]
    FIX -->|归一期 N1..N5 线性克隆| NRM[归一树]
    NRM -->|检查期 check-2| CHK[检查通过树]
    CHK -->|输出期 id 消解+纯克隆| PROG[program_t]
    PROG --> CV[virtual 下游 compiler/VM]
    AST -->|exec CTFE| VAL[value_t/scope]
    TY[type_t] --> VAL
    MOD[module] --> VAL
```

### 3.2 核心数据结构

| 结构 | 定义 | 所有权要点 |
|------|------|-----------|
| node_t | AST 节点（60+ kind，children 兼作数组与 map） | parent/删除手工维护 |
| type_t | 类型对象（kind + ownership + trivial 正交字段） | engine types vec 持有；trivial 三态，seal 时急切推导固化；CLUX_TYPE_OUT 包装 kind（1 子类型，位置决定通道；判等严格递归，clone/size/align 透传 wrapped——运行期值与 wrapped 同构） |
| pc_bind 帧条目 | 检查期 DFA 绑定（phase_c）：assigned 置位标志 + field_tdz 字段级 TDZ 位图 + out_const 时序锁定位 | 函数帧内生命周期，退出帧即消失；`*out` 形参入帧 assigned=0（out_pending），履行/签名清除置位 |
| value_t | 值（本体归 scope，栈上只放借用引用） | scope owned 向量管生命周期 |
| scope_t | 作用域（vars 借用映射 + owned 向量） | pop_scope 批量释放 |
| program_t | sema→compiler 交接物（decls + strings） | allocator 来自 out_allocator |
| sema_fixpoint_t | 不动点表（id → 类型/函数对象 + 展示名；结构化路径键） | 挂 sema，随管线销毁，不逃逸 |
| pass_ctx | 归一期 per-pass 上下文（树 + arena + synth_seq） | per-pass arena 链交替，峰值恒 2 树 |

### 3.3 名字方案（mangling，§3）

- **内部 id / 展示名分离**：类型/函数树上引用固化为内部 id（原生/具名类型
  原名直用；复合类型 `$t$N`；函数 `$f$N` 结构化路径键），归一期孤立移动
  零改写；输出期消解为最终展示名。
- 泛型实例名：`Name$arg1$arg2...`（参数段结构化渲染，同组合单实例）。
- 提升名：局部 `f$Foo$N`（enclosing 链 + 尾段 id 消歧）；struct 成员
  `Type$name`；匿名构造 `nonamed$N`。
- 合成空间 `$` 前缀：`$closure$f$N`、`$callee$f$N`、`$env`、`$defer$N`、
  `$iter`、`$i`；用户标识符禁止 `$`（check 面向用户源码 loc 报 reserved）。
- 协议键 `$callee`/`$env` 落合成空间，用户捕获/形参名 callee/env 放行并存。
- synth_seq：每取号单元独立计数器（golden 序号稳定，上游取号量不漂移
  本单元）。

## 4. 关键技术方案

### 4.1 泛型物化

语义期物化（单态化 + 不动点循环：check-1 推断实参 → 物化实例体 → 拼接
进树 + 回灌工作队列）+ 实例体纳入检查；绑定后求值 where 约束（interface
真实构建 + 逐参判定 + 剔除）；调用点推导（callee 实参类型合一）；参数包
（绑定/展开/实例化）；F-bounded 约束；泛型不可前向声明（实例化必须有体）。
实例名 mangled 去重，同参数组合同模块只实例化一次。

### 4.2 RAII（§4.17）

- 析构糖：#dispose 装饰器协议；容器析构谓词按 kind 展开（?T/[N]T/tag union/
  元组——tag union 放开 class 值形态变体，按活跃 tag 于 is 判定链内派发变体
  钩子）；synth 合成名 mangling；FFI 边界非平凡门禁（trivial 统一，disposable
  谓词已退休；`*void` 平凡/非平凡通道——堆造三步/多线程传递）。
- unwind 展开：return 展开到全链 unwind；break/continue 展开到循环体水位；
  do-while continue 前插 gate；foreach 元素逐轮析构。
- $ret 引用待析构绑定形态。
- 构造源形态二分（N5 匿名具名化通道）：匿名 `.{...}` 不铺平——临时物化 →
  `__init_copy__` 复制 → `__dispose__` 临时析构三连；显式类型化 `.T{...}`
  维持到位构造（仅 `__init__` 一次，无临时无 copy）。判据是语法形态
  （CONSTRUCT 节点有/无类型叶），平凡复合实现层自由但统一按形态分流。

### 4.3 装饰器

编译期计算（class 方法装饰器 + struct·class 字段/STMT_TYPE 装饰器 + 泛型按
实例计算，exec 求值）+ check 层检查通道（decorator 表达式诊断）。装饰器求值
随 check 扫描走——重复扫描即重复诊断。

### 4.4 模块系统（M5）

modules rbtree + current_module 切换 + 作用域链 global→module→closure→
argument→body；exports 为 run 阶段产出；跨模块类型引用走 IMPORT→GET_MEMBER
获取原始 type value（不折叠）；跨模块方法调用方法存 attributes 不拼符号名。

### 4.5 测试基建

- gtest（tests/，struct/class 架构分离收口基线 3188 用例），
  expect_sema_text 断言 unparse 产物文本。
- golden 分层：归一期 per-pass golden（test_pass_n1..n5.cpp，EXPECT_STREC
  精确断言防 unparse fallback 掩盖漏分派）+ 语义期整体 golden/语义事实断言
  （test_phase_a.cpp）+ 检查期诊断 golden（test_phase_c.cpp）+ 输出期端到端
  golden（test_pass_output.cpp）+ 管线骨架（test_pipeline.cpp）。
- 幂等回归：同一计算单元重跑两次 unparse 一致（synth_seq 纪律守卫）。
- WSL ASAN 纪律：`external_symbolizer_path=/usr/bin/addr2line`，
  PASSED 为最后一行即零泄漏；每次收尾必跑。
- conformance/ 自声明用例集（.cx + test 块，规范的执行对照）；纯度回归
  （sema 输出后销毁全部 sema/engine 状态产物仍可遍历序列化）。
- 测试临时文件统一 CLUX_TEST_TMP_DIR（build/tmp），禁系统临时目录。
- golden roundtrip 纪律：含 `$` 合成名（`$f$N`/`C$T` 等，lexer 禁 `$` 首字符
  不可再解析）的 golden 一律 `golden_pass(..., roundtrip=false)`。

### 4.6 struct 与 class 架构分离（US202612050001）

struct 兼职「记录」与「类」的双职责拆开：struct 纯化为数据记录（鸭子互赋 +
平凡生命周期），class 承载不变式与行为（类型身份制 + 四钩子 + extends + pub
封装），从架构上消除鸭子 safe_cast 与生命周期钩子的绕过缺口。

#### 4.6.1 十条设计决策

| # | 决策 | 要点 |
|---|------|------|
| 1 | 新增 `CLUX_TYPE_CLASS` kind | 尾部追加；独立 vtable（class.c）；**safe_cast 不绑**（鸭子域天然退出）；field/deref/assign 槽复用 struct 实现函数 |
| 2 | 平凡性急切推导 | type_t 正交字段 `trivial` 三态，seal 布局定型后递归推导固化；class ⟹ 非平凡，复合按成员聚合 |
| 3 | 四钩子 sema 期 AST 合成 | 无显式钩子则在固化树上合成 AST 节点（与用户定义同形态）；合成面仅 FIELD 成员；显式钩子一一覆盖 |
| 4 | extends 语义期 AST 展开 | 父类成员拼接进子类声明头部；仅 class extends class；展开后树上无继承链信息 |
| 5 | 位置构造改写 `__init__` 调用 | `.C{1,2}` 语义期改写 `C.__init__(dst, 1, 2)`；构造协议错误改写时诊断；具名字段构造语法层报错 |
| 6 | 构造源形态二分（N5 收窄） | 匿名 `.{...}` 不铺平走临时三连；显式类型化 `.T{...}` 到位构造 |
| 7 | 可见性命中后报 private | 仅诊断层——产物不过滤，固化树/program_t 保留全部成员，下游 VM 零感知 |
| 8 | 硬切四批（加/迁/删/文） | 先加后删分批，每批全绿 + ASAN 零泄漏；双轨期仅批1-2 存在 |
| 9 | class 方法全局化 | 退化为 struct+方法：mount 帧化（`C.m` 键 + `$f$N` id）、N2 CLASS_MEMBER 条目化豁免、N4 解壳搬运、phase_c 零特判 |
| 10 | class 成员平铺 | 内部类型（STMT_TYPE）与属性（STMT_VAR）平铺到模块级（phase_a ②e，check-1 之前）；`C$T`/`C$x` 中缀合成名 + 树上引用改写 |

#### 4.6.2 class 声明语义期处理流程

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

#### 4.6.3 构造源形态二分执行流程（N5）

```mermaid
flowchart TD
    A[构造源节点] --> B{语法形态}
    B -->|匿名 .{...}| C[临时物化<br/>class字段槽经 __init__]
    C --> D[__init_copy__ 复制到目标位<br/>非平凡递归]
    D --> E[__dispose__ 临时析构]
    B -->|显式类型化 .T{...}| F[目标位逐槽构造<br/>class字段槽经 __init__]
    F --> G[无临时无copy 无dispose]
```

#### 4.6.4 开放项

- extends 链深度上限与环检测（`class A extends A` 语义期报错路径）。
- `__init_copy__` 合成体在鸭子互赋通道（非平凡 struct 互赋）中的调用形态：
  经钩子协议还是 memcpy 优化直通——与 §5.16.5-3 分流条款的实现细节对齐。

### 4.7 out 指针与 TDZ 类型化（US202612080001）

初始化状态升格为类型系统属性：`CLUX_TYPE_OUT` 包装 kind 编码 out 通道
（三形态：`out T` 值类型 / `*out T`=PTR(OUT(T)) 整体通道 / `out *T`=OUT(PTR(T))
义务通道），check-1 契约（must-init/写前禁读/签名清除/out const 时序门）由
类型驱动；phase_c 按名前缀豁免表与层1 调用点特判已删除（批E-1），N5 合成
产物直接类型化（仅构造系 `$copy$` 首参带 OUT；`$assign$`/`$dispose$` 保持
`*T`；`$tmp$` 保持 T——TDZ 由 DFA assigned 承载）。规格全文见
codespec/specs/spec.md §5.17 + §6.8。

#### 4.7.1 设计决策（六项）

| # | 决策 | 要点 |
|---|------|------|
| 1 | 包装 kind 编码 | `CLUX_TYPE_OUT` 枚举尾部追加（同 const/volatile 先例）；**位置决定通道**——out 外=指针义务/内=目标状态；统一传播语义 `OUT(X)`=「X 的内容须经出生通道」 |
| 2 | 判等严格 + 兼容四向表 | type_equal 对 OUT 严格（OUT(T)≠T）；safe/assign 兼容运算实现降级门（`*out T`→`*T`）/重写门（`*T`→`*out T`）/单向吸收（`out *T`→`*out T`）/拒绝（反向与 `*T`→`out *T`）；递归点单向门防复合泄漏（const 协变同款事故预防） |
| 3 | 帧内 DFA 状态机 | `*out` 形参未履行/已履行状态进检查期帧表（`assigned=0` 同构通道），不入类型编码（签名恒定）；all-paths 履行复用现有确定性赋值汇合框架（if/else 取交、循环体不传播、do-while 首轮直落）——`out_pending` 就是 `assigned=0` 的 out 语义翻版，汇合/循环规则零新设计 |
| 4 | 签名清除落点 | 调用点实参为 TDZ 目标且形参含 OUT 时，调用后消费序列点直接清除 TDZ 登记（帧表置位/字段 TDZ 位图清除）；只看签名零函数体回溯；实参双轨（`x.&` 取址 / `#out(x)` 显式委托）同落点——擦除像相同（决策 6）故清除落点天然唯一；清除须同时落 check-1 与 phase_c 两层（各自独立上报） |
| 5 | N5 产物类型化与特判删除分批 | 特判删除依赖类型化先行（切换批纪律）；验收闸门=「先加类型、跑绿、再删特判、再跑绿」；`$` 前缀 DFA 通用豁免保留（`$f$N`/`$closure$N` 协议名），仅删 out 语义承载部分 |
| 6 | `#out` 内建 + 编译期标注擦除 | 双通道：`x.&`（语义纯度）与 `#out(x)`（显式委托，操作数不算 DFA 读消费、AST 标记即清除触发点零回溯推断）；**擦除同构**是双通道合法性根基——`out *T`/`*out T` 擦除后都是 `*T`，`#out(a)` 擦除后就是 `a.&`；擦除趟独立 pass（检查期后/输出前，管线第 8 pass），检查后产物零 OUT/零 #out 残留 |

#### 4.7.2 *out 形参帧内生命周期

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

落地批次序：批A 类型层 OUT kind+判等 → 批B lexer/parser out 关键字+两位置
→ 批C check-1 契约（帧状态机/四向表/#out/签名清除/out const 时序门）→
批D 切换批（构造钩子 self 门禁硬切 `out *T` + N5 产物类型化 + 测试面同批
改写）→ 批E 擦除趟 → 特判删除 → 文档收口。每批全量绿 + WSL ASAN 零泄漏；
收口基线 3258 绿（批A-D 3252 + 擦除趟 6 新例；特判删除零新例零回归）。

## 5. 部署架构

单仓自举构建：CMake 3.14+，C11 + C++20（测试）；第三方仅 ICU（源码子目录）
+ GoogleTest（FetchContent）。产物：clux CLI（Windows/WSL 双端验证）。
下游 compiler/VM 独立仓库，经 program_t 与字节码协议衔接——协议变更须覆盖
实现/定义/测试/示例/文档/外部插件六层，grep 旧名零残留为完成标准。

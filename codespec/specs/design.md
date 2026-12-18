# clux 编译器全量设计文档

> 对照基准快照（2026-12-10 更新，US202612090001 洋葱管线已合并：
> §2.5 sema 按洋葱模型重述，层映射/拆层终态/onion.h API/pkg 数据模型落地。
> 2026-12-14 #547 classdown 转写层并入：十九层扩为二十层）。
> US202611280001 四段模型语义不变，层安装序即四段序。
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
| sema | 语义分析 + 全部脱糖 + 合法性检查 + 纯克隆输出（洋葱管线，层安装序即四段序） | core, parser, engine | sema, onion, pipeline, semantic 组（install/instantiate/comptime/decorate/classext/classhook/classflat/solidify）, typecheck 组, raii 组（anon/lifecycle/hoist）, flowcheck 组, erase_out, classdown, output, verify |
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

    subgraph sema 层(洋葱管线, 层安装序即四段序)
        PIPE[pipeline 装配点: 层安装 + pipe_ctx 构造]
        ONI[onion 引擎: pkg 交接 + 栈游标 + fixpoint]
        SEM[语义期: fixpoint 段 install+instantiate → comptime..solidify 六线性层 + typecheck]
        NRM[归一期: desugar→closure→lift→method→anon→lifecycle→hoist 七层]
        PHC[检查期: flowcheck + erase_out 两层]
        OUTP[output 输出期: id 消解+纯克隆]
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
    PIPE --> ONI --> SEM --> NRM --> PHC --> OUTP
    SEM --> EXE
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

### 2.5 sema（洋葱管线，US202612090001 重组落地）

#### 2.5.1 模块职责

权威设计 docs/sema-design.md。纯 AST 产物：输入 parser 的 PROGRAM 树
（**sema_walk 消耗输入树**），输出 program_t（输出期纯克隆的规范形态树）。
内部为**洋葱管线**（SPEC §5.18 十二规则）：pkg=`{ast, arena}` 所有权包
层间交接，嵌套调用链执行模型（before → next → after，栈游标驱动），
install/wrap/fixpoint 组合 API，**层安装序即四段序**（语义期→归一期→
检查期→输出期）。三个计算体：

- **exec-1**：语义期内的编译期执行体（基于 clux_context_t 独立实例），
  **exec 是唯一编译期求值器**——comptime var/if/foreach 求值、装饰器求值
  应用、泛型单态化全走 exec 函数族。
- **check-1（typecheck 层）**：值/表达式合法性检查（check_expr/
  check_call_value 家族，scope 树 + shadow value 演算）——源码形态固化
  树上执行。
- **check-2（flowcheck 层）**：宏观上下文合法性检查——控制流/DFA/TDZ/
  作用域遮蔽，归一期产物树上执行，defer 退化形态零特判全量进检。

**引擎三文件分立**（单一职责，层安装序列是四段模型唯一事实描述）：

| 文件 | 职责 |
|------|------|
| onion.c | 引擎本体：pkg 协议、栈游标、层描述子、install/wrap/fixpoint |
| pipeline.c | 装配点：层安装（安装序=四段序的可读证明）+ 管线级 pipe_ctx 构造 |
| verify.c | 按层名的边界形态契约（分派键=层名字符串）+ id 残留扫描 |

#### 2.5.2 二十二层映射表（层名=文件名=变换语义，纯语义短名；US202612180001 并入 unused/prune 后扩为 22 层）

| # | 层名 | 组 | 变换语义 |
|---|------|----|----------|
| 1 | install | semantic | 安装段：声明入 exec-1 + comptime var 求值（fixpoint 段内，round=1 跑源前缀） |
| 2 | instantiate | semantic | 泛型收集→物化→拼体（fixpoint 段内每轮；**唯一置收敛信号层**） |
| 3 | comptime | semantic | 全树 comptime if/foreach 剪枝展开 |
| 4 | decorate | semantic | 装饰器求值应用 |
| 5 | classext | semantic | class extends 成员迁移展开 |
| 6 | classhook | semantic | class 四钩子 AST 合成 + 构造门禁 |
| 7 | classflat | semantic | class 成员平铺 + 引用改写 |
| 8 | solidify | semantic | 固化树深克隆 + mount 挂载（do_rebuild 规范用例：clone 新包→旧包销毁）；mount 含 magic 形态空白补齐——五类 magic 调用点（二元/一元运算符、`::` 静态调用、类型判等折叠、index/slice/assign/deref 链）整节点固化（§4.8，US202612140001） |
| 9 | typecheck | semantic | check-1 shadow 演算（单遍，拆文件不拆层） |
| 10 | desugar | normalization | defer→func、foreach→for 脱糖 |
| 11 | closure | normalization | 闭包退化 env+callee |
| 12 | lift | normalization | 函数级局部提升 + mangling |
| 13 | method | normalization | class 方法全局化 + member_call 退化 |
| 14 | anon | normalization | 匿名具名化 + anon/dispose/copy/assign 函数合成 |
| 15 | lifecycle | normalization | 构造源二分（lc_*）+ assign 改写 + dispose 调用退化 |
| 16 | hoist | normalization | $tmp 临时提升 + unwind 展开 + 循环降维 |
| 17 | flowcheck | verification | check-2 控制流/DFA/TDZ/遮蔽（单遍，拆文件不拆层） |
| 18 | erase_out | verification | out qualifier 编译期标注擦除（检查期后/输出前，US202612150001） |
| 19 | unused | verification | check-3：读引用登记表算活根可达闭包 → 死闭包报根 warning + 活函数未读形参 warning/discard 插入；级联抑制；带错 identity 直通（US202612180001 §4.13） |
| 20 | classdown | classdown | class→struct 固化后机械转写（整树重建，纯 AST 变换零语义计算；sema 结束时 class 退化为 struct + function，下游 cbe 零 class 可见；engine 的 CLUX_TYPE_CLASS/vtable/三表永续保留供 exec-1） |
| 21 | prune | output | 读引用登记表剔除死实体（只摘 children 指针不逐节点销毁）；类型不剪；带错 identity 直通（US202612180001 §4.13） |
| 22 | output | output | id 消解 + 纯克隆 → program_t（剪枝前置于纯克隆，见 §5.30 规则 7） |

#### 2.5.3 拆层终态与组织纪律

**变换单元拆层、检查单元拆文件**（check-1/check-2 单遍演算语义不可分——
scope 活性依赖遍历序，多遍破坏 scope 生命周期假设）：

- **semantic 组**：fixpoint 段装 install + instantiate（PA_MAX_ROUNDS 语义
  保持，安装游标跨轮续跑升 ctx 显式字段 install_cursor）；收敛后六个线性层
  按依赖序 comptime → decorate → classext → classhook → classflat →
  solidify；typecheck 独立成层收尾。typecheck 组拆五文件：typecheck.c
  （入口+骨架）+ typecheck_type.c（类型环境）+ typecheck_magic.c（magic
  派发）+ typecheck_call.c（call/member/out 门/构造协议）+
  typecheck_modvar.c（模块 var+泛型约束）。
- **raii 组**：n5 单趟交织拆为三趟线性层，每层独立 scan，用 verify 边界换
  可组合性：anon → lifecycle → hoist（趟序是**语义序而非任意序**——anon
  的输出契约被 lifecycle 反向依赖（消费删除），hoist 的登记豁免规则依赖
  lifecycle 的退化产物形态；verify 分别覆盖三出口契约）。共用服务下沉
  raii_service.c（类型求值/render/mangle/登记与合成器，非层）。
  flowcheck 组拆四文件：flowcheck.c + flowcheck_dfa.c + flowcheck_out.c
  + flowcheck_walk.c。
- **verification 组收尾 + output 组首层（US202612180001）**：unused 层
  （erase_out 之后、classdown 之前，表位 19）承载 check-3——读引用登记表
  算活根可达闭包（warning + 形参 discard 微变换），实施按「检查单元拆文件」
  拆 unused.c；prune 层（classdown 之后、output 之前，表位 21）为 output
  组首层，读登记表剪除死实体（§4.13）。
- **归档（REMOVED）**：`g_pipeline[8]` 静态表与 runner 循环删除（onion_t
  安装期动态构造取代）；runner 侧 absorb 三分支特判删除（原位修改层的
  分配归属内化为层责任——before 段新分配登记进本层 arena 随包传出）；
  表位族 `pipeline_run_upto(last_pass_id)`/`pipeline_pass_count`/
  `pipeline_pass_name` 自产品头删除（测试 golden seam 由
  `pipeline_onion_run`（层名截断签名，sema_internal.h，不对外安装）
  承载）。

#### 2.5.4 闭包退化协议（closure 层目标形态）

```
var f: $closure$f$N = .$closure$f$N{$callee = $callee$f$N}
struct $closure$f$N { $callee: func (*$closure$f$N) -> R; }
func $callee$f$N($env: *$closure$f$N, 原形参...)
```

- 体内捕获改写 `$env.<name>`；调用点 `f.$callee(f.&, args)`；自递归
  `$env.$callee($env, args)`。
- 形态统一：所有函数（含模块级零捕获）统一走 env+callee 协议，模块级 env
  恒只含 `$callee` 单字段。
- synth_seq 每取号单元独立计数器（语义期一个、归一期各层各一），单元内
  幂等；跨单元冲突由名字语义域隔离兜底。
- 嵌套资格：AST 指针包含判定，非名字前缀。
- bail 语义码保留：-2 defer/非候选边界内引用；-3 经中间闭包跨层链；
  -4 按名引用容器——达成路径为 id 直查 + 结构化判定（敏感名字域扫描/
  per-site 表已删除）。

#### 2.5.5 管线上下文 pipe_ctx_t

跨层持久状态收拢为管线级显式字段（单次运行一份，原 sema 隐式借用通道
退化；sema_t 退化为诊断通道 + 类型表引擎借用）：

```c
struct pipe_ctx_t {
    allocator_t *alloc;              /* 借用 engine ctx allocator */
    sema_t      *sema;               /* 借用：diag 收集 + types 引擎 */
    arena_t     *mount_arena;        /* 合成文本挂载（跨层至输出期消解） */
    arena_t     *final_arena_slot;   /* 末层产物 arena 槽 */
    vec_t       *type_results;       /* 类型结果表（轮入口清空） */
    sema_fixpoint_t fixpoint;        /* 不动点表（类型/函数分立，值字段） */
    bool         fixpoint_pending;   /* 收敛信号（仅 instantiate 置位） */
    int          fixpoint_round;
    size_t       install_cursor;     /* 语义期安装游标（跨轮续跑） */
    synth_seq_t  seq;                /* 单点取号（按单元独立） */
    dfa 三件组    dfa_entries/dfa_frames/dfa_marks;  /* flowcheck 帧表 */
    size_t       pipeline_run_seq;   /* 轮次序号 */
    use_registry_t use_registry;     /* 引用登记表（unused 检查读 / prune 剪除，§4.13） */
};
```

层只经 ctx 显式字段读写跨层状态；字段以现状实有借用通道为准逐项迁移，
不新增发明。

#### 2.5.6 onion.h API（组合 API，SPEC §5.18.3）

```c
/* 引擎生命周期 */
onion_t *onion_create(allocator_t *);
void     onion_destroy(onion_t *);

/* 组合 API */
void onion_install(onion_t *, const char *name, layer_fn fn);   /* 尾装 */
void onion_wrap(onion_t *, const char *target, const char *name,
                layer_hook_t before, layer_hook_t after);        /* 套皮，继承 verify */
void onion_fixpoint_begin(onion_t *, const char *label,
                          int max_rounds, converge_fn converge); /* 段开始 */
void onion_fixpoint_end(onion_t *);                              /* 段结束 */

/* 执行 */
pkg_t    onion_run(onion_t *, pipe_ctx_t *, pkg_t in);
pkg_t    onion_call_next(layer_next_t *, pkg_t);   /* 层内前进唯一原语 */
pkg_t    onion_pkg_destroy(pipe_ctx_t *, pkg_t);   /* 包整体销毁 */
pkg_t    onion_run_upto(onion_t *, pipe_ctx_t *, pkg_t, const char *layer_name);

/* 层签名 */
typedef pkg_t (*layer_fn)(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next);
typedef pkg_t (*layer_hook_t)(pipe_ctx_t *, pkg_t);   /* wrap 的 before/after */
typedef bool  (*converge_fn)(pipe_ctx_t *);           /* fixpoint 收敛谓词 */
```

`onion_wrap` 合成层继承内层 verify 契约（引擎复制绑定时挂同层名契约）；
fixpoint 段以 FIXPOINT_BEGIN/END 哨兵条目实现（运行时遇 begin 记录回跳点、
遇 end 调收敛谓词，未收敛回跳重走段内层）。

#### 2.5.7 洋葱执行与 unwind 流程

一次运行：`sema_walk → onion_run(in_pkg)`，游标逐层下行（before 段递归
下行、after 段逆序回栈），嵌套深度=安装层数，每层一帧，无额外堆分配；
末层产物 arena 挂 final_arena_slot。

失败 unwind：任一层返回 PKG_NULL 或 verify 违约——该层先销毁自己持有的
pkg，立即返回 PKG_NULL；外层收到 PKG_NULL：销毁自己持有 pkg → 直传失败
（跳过 next 与 after 变换体）→ 逐层出栈；首个失败层已报错的不级联补报；
fixpoint 段内失败同样出段中止。下游段（检查期/输出期）不执行。

#### 2.5.8 不动点内部 id 协议

类型对象与函数对象是语义期演算的编译期不动点：语义期收尾（check-1 成功后）
建立不动点表，树上引用固化为内部 id——原生/具名类型**原名即 id**，复合类型
`$t$N`，函数 `$f$N`（函数表条目键 = 结构化路径键，`#b` 块帧隔离）。归一期
提升类层孤立移动对象（改表内展示名，树上 id 叶零改写）；输出期消解
id → 最终展示名写回，verify 扫描 `$t$`/`$f$` 残留。挂载点：TYPE 槽 id 叶
回填（含推断显式化）、CONSTRUCT 根、CALL callee/函数定义名、无后缀整数
字面量按绑定类型补齐后缀。

magic 固化键协议增量（US202612140001，不变式新增非结构变更）：
`"C.__add__"` 等点号键（钩子名即成员名，同 `"C.m"` mnt_fix_member_call
先例）承载 magic 钩子调用点/本体同号；`"C.__eq__"`/`"C.__call__"` 判等/
调用钩子（`__call__` 已有 mnt_fix_value_call 先例）；`$eq` 合成函数键
承载无钩子类型判等按需合成体（fixpoint 幂等登记，同类型只合成一次）。

#### 2.5.9 sema API（签名不变，内部重接线）

```c
sema_t *sema_create(engine_t *, allocator_t *out_allocator, ...);
void sema_walk(sema_t *, node_t *program);   /* 消耗输入树；onion_run */
bool sema_has_error(const sema_t *);
program_t *sema_emit(sema_t *);              /* 输出期：id 消解+纯克隆 */
void sema_destroy(sema_t *);
```

#### 2.5.10 内存与运行时序

1. cmd 层创建 engine + sema（out_allocator 与 engine 无关）。
2. `sema_walk(program)`：pipeline.c 构造 pipe_ctx + onion 装配（安装序即
   四段序），onion_run 按 pkg 协议逐层流转。
   - **pkg 内存纪律**：原位修改层 before 段新分配登记进本层 arena（即
     in_pkg.arena）随包传出；重建层（do_rebuild）clone 进新 arena →
     产出 out_pkg → 销毁 in_pkg（旧树随旧 arena 同灭）。产物树**永不
     逐节点销毁**（包整体销毁即树随 arena 同灭）。
3. **mount_arena**：树上 loc 借用的合成文本（id 叶、后缀、折叠字面量、
   实例名）挂 ctx.mount_arena（跨层存活至输出期消解）。
4. **final arena 槽**：末层（output）产物包的 arena 挂 ctx.final_arena_slot
   （生命周期延至 emit 消费或 sema_destroy），防产树后悬空。
5. 生命周期：`sema_destroy(child)` 已收口——module_info 悬空陷阱不再存在。

### 2.6 cmd

CLI 子命令各一文件（build/run/test/format/install/version/perf）。
test 子命令跑仓库内 gtest 套件（tests/，洋葱管线 T3.3 收口基线
3298 绿）+ conformance/ 自声明用例集。

## 3. 数据模型

### 3.1 实体关系

```mermaid
graph LR
    SRC[源码 .cx] -->|lexer| TOK[token]
    TOK -->|parser| AST[node_t AST]
    AST -->|语义期 typecheck⇄instantiate| FIX[固化树 + 不动点表 id]
    FIX -->|归一期 desugar→closure→lift→method→anon→lifecycle→hoist 七层链| NRM[归一树]
    NRM -->|检查期 flowcheck + erase_out| CHK[检查通过树]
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
| type_t | 类型对象（kind + ownership + trivial 正交字段） | engine types vec 持有；trivial 三态，seal 时急切推导固化；out 限定符走 qualifier 正交字段（is_out 独立 bool，与 const/volatile/ownership 同层正交，US202612150001；判等严格参与比较，clone 携带传播） |
| pc_bind 帧条目 | 检查期 DFA 绑定（flowcheck 层）：assigned 置位标志 + field_tdz 字段级 TDZ 位图 + out_const 时序锁定位 | 函数帧内生命周期，退出帧即消失；TDZ 动态轴（`= undefined` 引入→消解）与 out 静态契约分轴承载——out 静态契约由类型层 qualifier 承载，帧内只管履行 DFA（`*out` 形参入帧 assigned=0（out_pending），履行/签名清除置位） |
| value_t | 值（本体归 scope，栈上只放借用引用） | scope owned 向量管生命周期 |
| scope_t | 作用域（vars 借用映射 + owned 向量） | pop_scope 批量释放 |
| program_t | sema→compiler 交接物（decls + strings） | allocator 来自 out_allocator |
| sema_fixpoint_t | 不动点表（id → 类型/函数对象 + 展示名；结构化路径键） | 挂 sema，随管线销毁，不逃逸 |
| pkg_t | 洋葱管线层间流转包 `{ast, arena}` | 按值传递即所有权转移；PKG_NULL 表失败；free(in) = 包整体销毁（产物树随 arena 同灭） |
| layer_desc_t | 安装表条目 | kind ∈ {SIMPLE, WRAP 合成, FIXPOINT_BEGIN, FIXPOINT_END}；name 为 verify 分派键与诊断指名源 |
| layer_next_t | wrap 合成层的下游调用柄 | `{layer, next_fn}` 对；call_next 驱动续接 |
| onion_t | 洋葱引擎 | pkg 栈 + 游标 + install 表；层本体零状态（per-run 状态全在 pipe_ctx，入口清空） |
| pipe_ctx | per-run 管线上下文（alloc/sema 借用 + mount_arena + final_arena_slot + type_results + fixpoint 字段 + dfa 三件组 + pipeline_run_seq） | 挂 sema；按节点指针为键的状态跨 run 须轮入口清空（§2.5.5） |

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
- 构造源形态二分（anon/lifecycle 层通道）：匿名 `.{...}` 不铺平——临时物化 →
  `__init_copy__` 复制 → `__dispose__` 临时析构三连；显式类型化 `.T{...}`
  维持到位构造（仅 `__init__` 一次，无临时无 copy）。判据是语法形态
  （CONSTRUCT 节点有/无类型叶），平凡复合实现层自由但统一按形态分流。

### 4.3 装饰器

编译期计算（class 方法装饰器 + struct·class 字段/STMT_TYPE 装饰器 + 泛型按
实例计算，exec 求值）+ check 层检查通道（decorator 表达式诊断）。装饰器求值
随 check 扫描走——重复扫描即重复诊断。

### 4.4 模块系统（M5，US202612160001 扩写；US202612170001 会话级化）

modules rbtree + current_module 切换 + 作用域链 global→module→closure→
argument→body；依赖模块的 exports/globals 面在**使用方 sema 编译期之前**
就绪（拓扑序编译消除 M5 遗留的「exports 为 run 阶段产出、编译期不可查」
时序矛盾，§4.9 编排协议）；跨模块类型引用走 IMPORT→GET_MEMBER
获取原始 type value（不折叠）；跨模块方法调用方法存 attributes 不拼符号名。
多文件聚合（模块图/编排/路由/多模块输出）设计详见 §4.9。

**modules 表会话级共享（US202612170001）**：`clux_context_t` 新增
`owns_modules` 布尔字段（创建时 true）——modules 表所有权归编译会话
（engine context 唯一拥有）；`clux_context_share_modules(dst, src)` 使
exec-1 借用同一张表（`owns_modules=false`）；`delete_clux_context` 的
modules 销毁段按归属分叉（拥有者恰释放一次，共享者只解绑不触碰表内容）；
`clux_context_create_module` 在非拥有者 context 上 panic（只读防护，
fail-fast）。消费链 `A::b`（expr.c → `clux_context_get_module` →
`exec_module_member`）零改动。该修订显式推翻 US202612160001 T1.1 裁决①
「context 层维持 name 协议不动」的最小扰动约束——推翻范围收敛于
context.c 内部字段与 dispose 路径，rbtree key 协议、`clux_module_t`
结构、`create_module`/`get_module` 签名均不动（2026-12-17 用户裁决）。
规格全文见 spec.md §5.26；增量设计全文见 codespec/changes/
US202612170001-modules表会话级化/delta-design.md。

### 4.5 测试基建

- gtest（tests/，洋葱管线 T3.3 收口基线 3298 用例），
  expect_sema_text 断言 unparse 产物文本。
- golden 分层（语义短名文件 = 层名）：归一期 per-layer golden
  （test_desugar.cpp/test_closure.cpp/test_lift.cpp/test_method.cpp/
  test_raii.cpp，EXPECT_STREC 精确断言防 unparse fallback 掩盖漏分派）+
  语义期整体 golden/语义事实断言（test_semantic.cpp）+ 检查期诊断 golden
  （test_flowcheck.cpp）+ 输出期端到端 golden（test_output.cpp）+
  黑盒 e2e（test_sema_e2e*.cpp）+ 引擎三层（test_onion.cpp/
  test_pipeline.cpp/test_sema.cpp）。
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
| 6 | 构造源形态二分（lifecycle 层收窄） | 匿名 `.{...}` 不铺平走临时三连；显式类型化 `.T{...}` 到位构造 |
| 7 | 可见性命中后报 private | 仅诊断层——产物不过滤，固化树/program_t 保留全部成员，下游 VM 零感知 |
| 8 | 硬切四批（加/迁/删/文） | 先加后删分批，每批全绿 + ASAN 零泄漏；双轨期仅批1-2 存在 |
| 9 | class 方法全局化 | 退化为 struct+方法：mount 帧化（`C.m` 键 + `$f$N` id）、closure 层 CLASS_MEMBER 条目化豁免、method 层解壳搬运、flowcheck 零特判 |
| 10 | class 成员平铺 | 内部类型（STMT_TYPE）与属性（STMT_VAR）平铺到模块级（classflat 层，typecheck 之前）；`C$T`/`C$x` 中缀合成名 + 树上引用改写 |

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
    K --> L[typecheck 可见性/构造协议/严格相等检查]
```

#### 4.6.3 构造源形态二分执行流程（lifecycle 层）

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

### 4.7 out 限定符重设计——out 与 TDZ 解耦（US202612150001）

> （原为：4.7 out 指针与 TDZ 类型化（US202612080001）——三形态协议整体推翻，
> 按两轴正交模型整章重写，2026-12-15 裁决。）

out 是完全类似 const/volatile 的**类型限定符**（静态契约轴），TDZ 是动态
初始化状态轴——两轴正交。旧三形态（`out T` 值类型 / `out *T` 义务通道 /
`#out` 内建）整体删除；out 落 type_t qualifier 正交字段
（`t->is_out` 独立 bool，与 const/volatile/ownership 同层正交）；`*out T`
仅形参指针间接位 + 显式 `var x: out T = undefined;` 局部 var 两处合法；
qualifier 传播经成员访问递归；TDZ 四通道消解 + 签名清除单通道（`x.&`）；
显式 out 与隐式 TDZ 不等价；生命周期合成体签名统一（构造系 `*out T`）；
编译期标注检查期结束后擦除，运行期零变化（exec 引擎层零感知）。
规格全文见 codespec/specs/spec.md §5.17 + §6.8。

#### 4.7.1 设计决策（七项）

| # | 决策 | 要点 |
|---|------|------|
| 1 | 类型层 qualifier 正交字段 | 删除 CLUX_TYPE_OUT 包装 kind 及其 vtable/注册链路；out 落 type_t qualifier 正交字段（`t->qualifiers` 位或独立 bool，与 ownership 字段同款先例）；`*out T` = 指针 kind + 目标类型携带 out 限定符；判等对 out 严格（`*out i32` ≠ `*i32`）；clone/size/align 透传不再需要（无包装层）；qualifier 字段编码形态定夺（M1-1 落地）：独立 bool 字段（type_t.is_out，accessor 对 clux_type_is_out_qualified/mark_out_qualified），置位仅发生在 PTR 类型对象（`*out T`，clux_type_get_out_ptr_type 构造并 mark） |
| 2 | 兼容运算单向门收口 | 只保留一套单向门——**`*out T` extends `*T`**（降级放行）；判等对 out 严格；旧四向表随三形态删除消亡；重写门语义收窄为「隐式 TDZ `*T → *out T` 改写门」（实参位特设，决策 5）；递归点单向门 + unwrap 比较防复合递归泄漏（维持既有防泄漏先例） |
| 3 | 位置白名单 type 对象结构判定 | out 位置合法性判决在类型解析完成后的 type 对象上做结构检查（qualifier 字段存在性 + 所处位置类别），不在 lexer/parser 词法层预判；别名（`type P = *out i32;`）只新增可见名不改变 Type 对象——使用点解析后按结构判定，天然拒绝洗白；O(1) 判定、零别名分析 |
| 4 | qualifier 传播：const vtable field 槽位委托同款 | out 经成员访问递归传播：`t: out T ⟹ t.a: out i32 ⟹ t.a.&: *out i32`；机制复用 const vtable field 槽位委托先例（§5.16.5）；取地址（`.&`）产 `*out <字段类型>`；传播不放松读检查（两轴正交） |
| 5 | 签名清除单通道 `x.&` + 隐式 TDZ 改写门 | **`#out` 内建删除**（EXPR_BUILTIN out 分支、`#out(a) → a.&` 擦除映射、双轨并存全部移除）；取地址 = TDZ 豁免（`.&` 不算 DFA 读消费）；隐式 TDZ 变量的 `*T` 地址在实参位经 `*T → *out T` 改写门放行并按签名清除，其余位置维持拦截（改写点定夺（M2-1 落地）：check-1 实参演算前置借用——typecheck.c check_implicit_tdz_out_slot 在实参 walk 时借形参类型（sema->addr_of_out_slot 槽），签名清除维持 check-2 调用返回无条件清除）；签名清除只看签名零跨函数分析；整体委托清整体 TDZ、字段级委托只清 field_tdz 位（两级粒度） |
| 6 | 生命周期合成体目标签名分化 + TDZ 整体赋值=构造语义 + 局部 TDZ 逃逸门 | `$init$`/`$copy$` 目标签名 `*out T`（出生语义）；`$assign$`/`$dispose$` 保持 `*T`；`__init__`/`__init_copy__` self 强制 `*out T`，`__assign__`/`__dispose__` self 保持 `*T`；**TDZ 整体赋值 = 构造语义**（赋值目标处于 TDZ 时 `=` 派发 `__init_copy__`，目标离开 TDZ 后派发 `$assign$`——不存在 UB 不设禁令；整体派发判定看整体 TDZ 状态，部分字段赋值只清 field_tdz 位不把整体带出 TDZ）；**局部 TDZ 逃逸门**：局部 TDZ 是函数局部状态不允许逃逸函数边界——`*T` = 非 TDZ 值地址、`*out T` = TDZ 或非 TDZ 值地址（TDZ 值地址的唯一合法逃逸通道）；flowcheck 签名交验拒绝 TDZ 值地址传 `*T` 形参；按名前缀豁免表保持删除态（lifecycle 层退化形由类型驱动放行） |
| 7 | 擦除趟 qualifier 标注照擦 | erase 趟（§2.5.2 表位 18）语义为「**out qualifier 标注擦除**」：检查期存活、DFA 检查结束后擦除，检查后产物（类型表回填/签名/输出期类型）零 out 残留；`#out` 语法节点随内建删除而消失；§6.7 检查期边界之后加验（管线边界形态契约）；运行期零变化硬约束的编译期延伸 |

#### 4.7.2 out 委托全链路（检查期数据流）

```mermaid
sequenceDiagram
    participant Src as 源码 (var x: out T = undefined;)
    participant Parser as parser（白名单两位置）
    participant Sema1 as check-1 typecheck<br/>（qualifier 字段/传播/位置门禁）
    participant Sema2 as check-2 flowcheck<br/>（DFA/签名清除/must-init）
    participant Erase as erase 趟（qualifier 擦除）

    Src->>Parser: 解析 out（type 对象带 qualifier 字段）
    Parser->>Sema1: 位置门禁：type 对象结构判定<br/>（别名洗白拒绝）
    Sema1->>Sema1: qualifier 传播：x.& : *out T<br/>（field 槽位委托）
    Sema1->>Sema2: 调用点 f(x.&)：签名交验<br/>（隐式 TDZ 改写门/取址豁免）
    Sema2->>Sema2: 被调方帧：out_pending →<br/>p.* = v 履行 / 转传（全路径校验）
    Sema2->>Sema2: 返回：按签名无条件清除<br/>调用点 TDZ（整体/field_tdz 位）
    Sema2->>Erase: DFA 完成 → out qualifier 标注擦除
    Erase-->>Src: 产物零 out 残留（普通 *T / T）
```

#### 4.7.3 TDZ 四通道消解与两级粒度委托

```mermaid
stateDiagram-v2
    state "field_tdz 位图 / assigned" as dfa {
        [*] --> TDZ: = undefined（显式 out 或隐式）
        TDZ --> Cleared: ①逐字段赋值（逐位清）
        TDZ --> Cleared: ②整体赋值（全位清）
        TDZ --> Cleared: ③拷贝构造（位图继承源状态）
        TDZ --> Cleared: ④委托 f(x.&)/f(x.data.&)
        note right of ④
            整体委托：清 x 全部位
            字段级委托：只清 x.data 位
            粒度跟着委托目标走
        end note
    }
```

落地里程碑序（替换原批 A~E）：M1 类型层+parser/check 切换（F-01~F-07 含
旧形态删除）→ M2 TDZ 消解+生命周期+擦除（F-08~F-12）→ M3 收口
（F-13~F-15 drop 留口核查/conformance/文档链）。每里程碑全量绿 + WSL ASAN
零泄漏；M1/M2 已收口（2026-12-15），M3 收口中。

### 4.8 mount 形态空白补齐——magic 调用点完全消减（US202612140001）

class+magic 程序可走 cbe：magic 钩子宿主上的全部隐式语义调用点在
mount 挂载期（solidify 层）**整节点固化**为普通函数调用（fixpoint id
名字叶 + 操作数前置），树上零 magic 派发形态残余——后端（cbe/exec）只
消费普通调用与名字叶，cbe 源码零改动（#529 冻结白名单零触碰）。规格
全文见 codespec/specs/spec.md §5.19；exec 运行期回退协议
（exec_magic_*_view 族）原样保留仅作 CTFE 兜底。

#### 4.8.1 设计决策（五项）

| # | 决策 | 要点 |
|---|------|------|
| 1 | mount 整节点替换 EXPR_CALL（路径 B） | 五类调用点统一落 mount；与四先例协议统一（mnt_fix_member_call/mnt_fix_value_call/$str TYPE 槽/PTR_MEMBER 替换）；cbe 零感知零改动是采纳依据（路径 A printer 感知渲染/路径 C cbe 复刻派发均违反后端零感知原则） |
| 2 | magic 二元/一元固化（F-01） | mnt_value EXPR_BINARY 分支追加固化段，判别次序 $str → magic → ptr_member（三候选前置取型，类型锚点取于替换前）；判据逐字对齐 magic.c:452/497（unwrap 后 CLASS + 15 二元/3 一元钩子映射 + EQ/NE 共用 `__eq__` NE 取反）；**无 const 矩阵分叉**（binary view 不走 magic_select_hook）;self 值接收者/rhs 非 PTR 包 `.&`，指针原样；合成钩子名（含 `$`）不固化 |
| 3 | `::` 静态调用固化（F-02） | 放开 mnt_fix_member_call 的 `"."` 文本判别——`"::"` 左叶为 class 名且方法在册改写 `"C.m"` 键 id 叶普通调用；**receiver 不前置**（静态方法无 self）；`Type::attr` 属性侧仍走 classflat |
| 4 | 类型判等编译期折叠（F-03） | `==`/`!=` 对复合类型：有 `__eq__` 固化钩子调用；无钩子按需合成 `$eq` 逐字段比较函数（签名 `(self: *const T, o: *const T) -> bool`；标量原生==/str 走 $str/指针按地址比较/复合递归——防环天然成立；fixpoint 幂等登记）；**行为级变更**：带 `__eq__` 的 class 判等从引擎内建逐字段（钩子被遮蔽）修正为钩子优先，exec/cbe 双路径统一 |
| 5 | 链族固化（F-05）+ 测试基建（F-04） | index/slice/assign/deref 按 exec 协议固化；链族引入 **const 矩阵**（magic_select_hook 对齐：const 接收者仅认 `__const_*__` fallback）；slice hi 缺省固化时展开 `__len__` 调用；`__assign__` 消解为 void 语义；三层测试面=管线驱动 golden + 03-magic.cx 顶层消费函数 + e2e/cbe/04-magic 黑盒 |

#### 4.8.2 固化判别次序（mnt_value EXPR_BINARY 分支）

```mermaid
flowchart TD
    B[EXPR_BINARY 进入 mnt_value] --> T[三候选并行前置取型<br/>left/right 类型取于替换前]
    T --> S{left unwrap 后 STR?}
    S -- 是 --> STR[$str TYPE 槽回填<br/>既有批 22]
    S -- 否 --> M{op 命中钩子映射<br/>且 CLASS 且钩子在册?}
    M -- 是 --> FIX[整节点替换 EXPR_CALL<br/>callee=C.__x__ id 叶<br/>self 值接收者包 .& / rhs 非 PTR 包 .&<br/>NE 外包 ! / EQ 无 __eq__ 走 $eq 合成]
    M -- 否 --> P{op == '.' 且 left unwrap PTR?}
    P -- 是 --> PM[替换 PTR_MEMBER<br/>既有批 31]
    P -- 否 --> KEEP[保持原生 binary]
```

全管线固化工件流：typecheck（第 9 层）对 left 节点登记类型 → mount
固化产 EXPR_CALL + id 叶（$eq 合成体挂模块级声明）→ lift/method 层零
新感知 → verify 扫 `$t$`/`$f$` 残照常（$eq 合成名不误报）→
classdown/output 照常（固化产物无 class 概念）。

#### 4.8.3 树形态契约

固化工件全部为白名单在册形态：EXPR_CALL、名字叶、`.&` 后缀 binary、
prefix `!` 包装、PTR_MEMBER（既有）。无新增节点 kind、无新增 TYPE 槽
协议。

#### 4.8.4 落地批次与风险

五批落地（M1 运算符+静态调用 → M2 判等折叠+链固化 → M3 测试基建），
收口 3391 绿 + WSL ASAN 零泄漏 + cbe 零改动门禁。核心风险：固化判据与
exec 漂移（映射表/const 矩阵/取址协议三处最险，exec 63 用例回归 +
golden 钉死）；`==` 行为级变更破裂断言（逐例归因纪律）；$eq 递归不
终止（指针地址比较天然防环 + 幂等判重）；类型锚点悬空（前置取型纪律 +
ASAN）。

### 4.9 import 多文件聚合（US202612160001）

以入口 .cx 为根沿 import/reexport 语句构建模块图（DFS + 拓扑序），编排器
按拓扑序逐模块装配 pipeline，跨模块符号经 context modules 表单通道解析，
泛型实例化请求路由回定义方模块物化，cbe 按模块逐对输出 .c/.h 至
`out/src/` 下与源码目录同构。规格全文见 codespec/specs/spec.md
§5.20~§5.25；增量设计全文见 codespec/changes/US202612160001-import多文件聚合/delta-design.md。

#### 4.9.1 设计决策（六项）

| # | 决策 | 要点 |
|---|------|------|
| 1 | 模块图构建器落点：src/module/ 新目录（graph.h/.c） | 编译期模块图（路径解析/DFS/拓扑排序/import 站点回溯）与 engine/module.c 运行时模块对象（globals/exports/scope）同名不同层物理分离；放 core 引入对 parser 的反向依赖，放 cmd 无法被 run/test 子命令复用 |
| 2 | import 扫描：完整 parse 一次 + AST 缓存 | 每文件只 parse 一次，AST 按模块缓存于图节点，拓扑序后 sema 直接消费；import 站点位置（诊断回溯链）天然来自 AST；轻量 token 扫描有二次解析与两套路径漂移风险 |
| 3 | 编排架构：独立编排器（src/module/orchestrate.c）驱动 pipeline | pipeline_run 保持单模块职责与签名零改动；编排器按拓扑序逐模块装配调用；模块级关注点（图/环检测/路由）与单模块内关注点正交；pipeline 兜底路径（sema->module 空仍创建）保留，单模块直调用例零改动 |
| 4 | 跨模块符号解析：context modules 表单通道 | 可见性（exports 名表）与符号值都从 context modules rbtree 查——与 exec 消费同一通道（`A::b` 走 GET_MEMBER），单一事实源；IMPORT→GET_MEMBER 不折叠的 M5 不变式直接复用 |
| 5 | 泛型实例化路由：编排器中转 | 跨模块使用点收集请求（模板名+实参+定位）→ 编排器转交定义方 pipeline 增量重跑（fixpoint 物化）→ 物化体归属定义方模块，引用回填使用方；exec CTFE 通道同归属；sema 保持模块内纯粹 |
| 6 | cbe 多模块输出：out/src 目录同构 + include `src/` 前缀 | 每模块一对 .c/.h 落 `out/src/` 下与源码目录同构（main.cx→out/src/main.c；lib/shapes.cx→out/src/lib/shapes.c）；模块间 include 从 import 镜像翻译统一 `src/` 前缀，cc 仅凭 `-I<out>` 完成全部查找；与 out/runtime/ 及未来 out/deps/ 隔离；cluxrt 复制幂等恰一份；单文件特例与存量行为完全等价 |

#### 4.9.2 项目根两级判定协议

无 `clux.mod` 时项目根=编译器执行（工作）目录（与输出目录 out 对应）；
引入 `clux.mod` 后=其所在目录（仅作根定位锚点，不作模块发现）。任何
import 路径经 `..` 段消解后不得逃逸项目根——越界/绝对路径/裸名一律
拒绝并报诊断（报错引导，不静默尝试）。

#### 4.9.3 编译时序（拓扑序裁决；US202612170001 注册前移）

```mermaid
sequenceDiagram
    participant O as 编排器（orchestrate）
    participant L as 叶子模块（shapes）
    participant M as 使用方模块（main）

    O->>O: 模块图构建（DFS+环检测+拓扑排序）
    O->>O: 早期全量 create_module 注册（图构建后、pipeline 前，US202612170001）
    O->>L: 逐模块装配 pipeline_run（叶子先行）
    L->>L: parse 缓存消费 → sema → 模块级语句执行
    L-->>O: exports/globals 就绪（填充 context modules 共享表）
    O->>M: 使用方 pipeline_run（此时 exports 已是既有事实）
    M->>M: mod::name 经 modules 表解析绑定（exec-1 经 share_modules 同表）
    M-->>O: 实例化请求（跨模块泛型使用点）
    O->>L: 路由至定义方 fixpoint 增量物化（归属定义方）
    O->>O: 每模块 cbe_emit_program（out/src 同构落盘）
```

**注册与填充两阶段（US202612170001）**：模块注册（向 modules 表
create_module 建立名字→模块映射）在图构建完成后、任何 pipeline 启动前
按模块图全量一次性完成；内容填充（exports/scope/符号登记）仍按拓扑序
在使用方 sema 之前完成——任何时刻全模块名可解析，`A::b` 不因使用方
先于依赖方注册而 miss。

#### 4.9.4 风险与缓解

- pipeline 装配协议回归（模块预创建覆盖单模块直调路径）→ pipeline 兜底
  分支保留 + 既有直调用例零改动验证；
- 多模块物化体归属漂移（拼进使用方树）→ DT 断言「实例化体渲染在定义方
  .c」拦截；
- cluxrt 多模块重复复制 → 落点固定+同源，幂等覆写终态恰一份（T3.1 裁决
  零改动）；
- exec-1 隔离 context 下跨模块 CTFE 消费（跨 context 借用）→ **已收口
  （US202612170001-modules表会话级化，2026-12-17）**：modules 表会话级化
  为 engine context 唯一拥有、exec-1 经 `clux_context_share_modules`
  借用同一表；e2e 真值用例（`comptime var x = shapes::scale(2)` 固化值 4）
  全链路验收，详见 codespec/changes/US202612170001-modules表会话级化/
  四文档链。

### 4.10 FFI extern C 消费通道与 variadic 语义（US202612170002）

clux → C 的函数消费通道：cbe extern 三声明渲染 + variadic 语义收口，
以 printf 输出断言收口 #598 多模块 e2e 正向门禁。

**extern 三声明渲染落位**：cbe 白名单（`va_kind_allowed`）追加
STMT_EXTERN_LIB/CFUNC/VAR 三 kind 放行 + 渲染分支分层——`extern lib`
**零渲染**（transform 主循环跳过，纯 clux 侧登记）；`extern cfunc`
声明方模块 `.c` 自渲染**自包含 extern 原型**（含 variadic `...`；
不进 .h——extern 声明是模块内部消费，不构成导出面）；`extern var`
渲染 `extern <type> <name>;`。符号名消解：`libc::printf` → C 符号直名
`printf`（lib alias 不进符号名）；类型复用 printer_type 既有定长映射
（`i32 → int32_t`、`str → const char *`）。原型渲染进声明方 .c 的
方案对比（.h 共享 vs .c 自包含）取后者——自包含、不污染导出面、与
调用点同翻译单元天然合法。

**调用点直连**：复用 flowcheck 外部符号登记既有通道，cbe 调用点渲染
直名调用（`printf("x", 1)`），无跳板无包装（extern cfunc 是 C ABI
直连非 clux env-first 约定，cc 链接期消解——`from "*"` 即 libc 默认链接）。

**variadic 两个 check 层门禁**：统一落位 check 层形参表遍历（与 FFI
trivial 门禁同层）——(1) 孤立 `...` 仅允许 extern cfunc 形参表（普通
func 报 `anonymous variadic '...' is only allowed in extern cfunc
parameter lists`）；(2) `...` 仅允许尾位（报 `variadic '...' must be
the last parameter`）。具名 `...args: Args` 有类型载体走模板 Rest
参数包通道，AST 形态天然区分（孤立 rest 无类型子节点），零改动。
拒绝点前移 check 层与快速失败原则一致。

**variadic 调用点交验分流**：typecheck 按 callee 签名分流——签名尾参
为孤立 rest 时定参逐位类型检查照旧 + 超额实参放行（超额位不做逐位
交验；C varargs 语义，与 C 编译器对变参调用行为一致）。

**`[export] extern` cbe 显式拒绝**：parser 侧 export 是同 kind 子节点
标志（`[export] extern` 与普通 extern 共享 STMT_EXTERN_CFUNC/VAR），
白名单按 kind 放行不区分——拒绝判别按 export 子节点标志（getter
非 NULL 即拒，报 `export extern declarations are not supported by
the C backend`）；普通 extern getter 为 NULL 照常放行。

**隔离不变式（cluxrt.h 契约）**：`runtime/cluxrt.h` 只引
`<stdbool.h>`/`<stddef.h>`/`<stdint.h>` 三个 freestanding 头，标准库
IO 头（stdio/stdlib/string）只允许出现在 `cluxrt.c` 翻译单元——生成
产物 include 链零标准库 IO 头，自渲染原型与 libc 系统头原型构造性
不同现，声明冲突被排除（FFI 原型一律定长类型渲染）。

**e2e `run_stdout` 协议**：scripts/cbe_e2e.sh 机器可读行
`run_stdout=<text>`（与 run_exit 可并列）——驱动脚本运行捕获 stdout，
剥除末尾单个换行（Windows `\r\n` 行尾视作单个换行）后与声明值逐字节
比对；先断言输出再断言退出码；声明值避免平台相关格式符保门禁确定性。

**多模块 e2e 门禁形态（#598 收口）**：用例目录全部 `*.cx` 各经 CLI
emit 到同一 `<out>`（布局同构 `<out>/src/<词干>.c|.h`）→ golden 逐字节
diff → 每翻译单元 cc 严格 C11 零警告 → 全部翻译单元 + cluxrt 链接
运行 → run_stdout/run_exit 断言。门禁用例 05-ffi-printf（import include
镜像 + extern printf + 双翻译单元链接运行）。

#### 4.10.1 流程

```mermaid
sequenceDiagram
    participant P as parser
    participant S as check/sema
    participant CB as cbe
    participant CC as cc

    P->>S: STMT_EXTERN_CFUNC(lib::name, params, ret)
    Note over S: trivial 门禁（既有）<br/>+ variadic 两新检查（仅 cfunc/仅尾位）<br/>+ flowcheck 符号登记（既有）
    S->>CB: 白名单放行 + transform（export 子节点判别拒绝）
    Note over CB: extern lib 零渲染<br/>cfunc 自渲染原型进声明方 .c<br/>调用点直名渲染
    CB->>CC: out/src/*.c（零标准库 IO 头）
    Note over CC: cc 链接期消解符号<br/>（from "*" = libc 默认链接）
```

#### 4.10.2 风险与缓解

- extern 符号与产物内 clux 符号同名冲突（低/中）：C 侧兼容重复声明合法；
  naming 模块前缀隔离 clux 侧符号。
- variadic 检查误伤模板参数包（中/高）：检查点仅针对孤立 rest（无类型
  子节点），AST 形态天然区分；#227 参数包回归测试守门。
- printf 输出平台差异（中/中）：run_stdout 断言值避免平台格式符；
  golden/run_stdout 断言值固定。
- run_stdout 尾换行规约歧义（中/低）：声明值不含尾换行，比对剥除实际
  输出末尾单个换行（`\r\n` 视作单个换行）。

### 4.11 build 命令与端到端编译管线（US202612170003）

#### 4.11.1 设计目标与约束

将 e2e 门禁已验证的 "emit→cc→链接→运行" shell 原型（scripts/cbe_e2e.sh
五步门禁）内化为 `clux build` 产品路径：多模块聚合 emit（orchestrate 模块
图）→ 工具链嗅探（CC 环境变量 + PATH 候选）→ 选项组装（致命项后置 +
CFLAGS 追加 + 档位）→ bin 编译链接 → 产物落 `<out>`（cdylib/staticlib
库模式整体暂缓另立项——2026-12-17 用户裁决，C API 导出系统缺口前置）。
全程快速失败：sema 诊断绝不进编译调用，子进程 stderr 原样透传。

设计约束：`--emit-c` 既有语义零变动（build 是其上叠加）；e2e 门禁
（cbe_e2e.sh）零改动（build 冒烟门禁为并行补充通道）；cbe deferred face
报错文本零改写只透传；新代码报错/打印一律英文；架构分离——子命令各一
文件（src/cmd 布局延续）。

非目标：MSVC 支持（显式拒绝）、交叉编译、`clux run`/`clux test` 语义、
并行编译、lockfile。

#### 4.11.2 子进程执行机制：自建 spawn 双实现（禁止 system()）

子进程（嗅探探测、编译）统一走自建轻量 spawn 抽象层——POSIX 侧
`posix_spawnp` + `waitpid` 取 `WEXITSTATUS`，Windows 侧 `CreateProcessW` +
`GetExitCodeProcess`。**禁止 `system()`**（2026-12-17 用户裁决）。

理由：spec §5.28 规则 1 要求"CC 指向不可执行路径"给出精确诊断且不静默
回退——需把**启动失败**（程序不存在/权限拒绝，ENOENT/EACCES/
ERROR_FILE_*）与**子进程运行失败**（编译器自报错误，非零退出码）两类
失败分开；system() 经 shell 把两者混在同一个退出码里。argv 数组直传零
shell——引号问题收敛为 Windows 侧单个 CRT 转义 join 函数
（`toolchain_join_argv_windows`：反斜杠加倍 + 引号转义 + 结尾反斜杠
处理），顺带消除 cmd.exe 元字符解释风险。探针 stdout 经
`posix_spawn_file_actions` dup2 空设备 / `STARTF_USESTDHANDLES` + NUL
句柄重定向（版本文本噪声不污染终端）；编译期 stderr 不重定向恒透传——
两类语义一个开关（`silence_stdout`）。

**实现教训（T3 修复固化）**：POSIX 侧必须用 `posix_spawnp` 而非
`posix_spawn`——裸名候选（cc/gcc/clang）须经 PATH 查找（execvp 语义）；
`posix_spawn` 只接受含斜杠路径，裸名一律 ENOENT 被探针当"不可用"吞掉，
WSL 下三候选全灭报 no C compiler found。Windows 侧 `CreateProcessW`
（应用名传 NULL）自带标准搜索序含 PATH，无此坑。

#### 4.11.3 工具链嗅探层：名字判别先行 + `--version` 探测

嗅探顺序 CC 环境变量（若设置且可用）＞ clang ＞ gcc ＞ cc（AR 嗅探随库
模式暂缓）。候选可用性 = 实际运行 `<候选> --version`（spawn 启动成功且
退出码 0 判可用；启动失败 = "不可执行"判别信号）。相对 access(X_OK)
（Windows 下语义近似无效）与 which/where 解析（多一层子进程），实跑探测
跨平台统一且顺带验证可执行。CC 显式设置但探测失败 → 直接按规则 1 报错，
**不静默回退** PATH 嗅探。MSVC 判别在探测**之前**按名字短路两级：候选
基名（basename 去后缀）全等 `cl`/`clang-cl` → 拒绝；CC 值含 `msvc`
三元组子串 → 同一拒绝诊断 `MSVC-style compilers are not supported yet`。

候选名不预先解析为绝对路径——PATH 查找交给各平台 spawn 的原生语义
（posix_spawnp / CreateProcessW 搜索序），与用户终端行为一致；CC 值含
路径分隔符时按原样传入 spawn（启动失败错误码即"不可执行"）。

嗅探结果结构体（toolchain.h）：`toolchain_t { char *cc_path; bool
is_windows; }`——cc_path 拷贝自环境变量或候选名；is_windows 由
`#if defined(_WIN32)` 注入，控制产物后缀。

#### 4.11.4 cluxrt 单份形态：`<out>/runtime/` 落盘副本

多模块聚合 emit 时，cluxrt 以 `cbe_emit_program` 落盘的
`<out>/runtime/cluxrt.{c,h}` 副本参与编译链接；不直引源码树
runtime/cluxrt.c。理由：`cbe_emit_program` 既有行为即产出自包含目录
（§5.24 布局契约）——每次调用都写 runtime 副本，多模块循环调用天然幂等
（同内容覆盖写），单份语义由"循环 N 次 + 覆盖写"构造保证，零新代码；
与 e2e 门禁形态逐字对齐。编译输入集合 = `<out>/src/*.c`（全部模块翻译
单元逐个显式列出，不用通配符）+ `<out>/runtime/cluxrt.c`。

#### 4.11.5 选项组装：致命项后置覆盖策略

argv 顺序固定为——`<cc> [模式前置项] [档位项] <CFLAGS 拆分项> <致命项>
<-o 目标> <输入集合>`。致命项（`-std=c11`、`-I<out>`）固定置于 CFLAGS
之后，依赖 GCC/Clang"后项覆盖前项"语义构造不可覆盖性——零解析，不需要
理解/过滤 CFLAGS 内容，纯顺序构造（`CFLAGS="-std=c99"` 在前、
`-std=c11` 在后 → C11 生效）。CFLAGS 按空白拆分追加（不支持引号内嵌
空格，首版收窄）。档位：debug → `-g -O0 -Wall -Wextra`；release →
`-O2 -Wall -Wextra`；**永远不含 `-Werror`**（规则 3 禁止项）。`-o` 目标
Windows 显带 `.exe` 后缀（posix 无后缀）。

#### 4.11.6 bin 链接分派 + 入口协议归一化 + env 首参 ABI

bin 单命令直出（编译+链接一体，编译器自行驱动链接）——与 e2e 原型一致，
最短路径。库模式（cdylib/staticlib + `--mode` + AR 嗅探 + staticlib 两
阶段归档）随 C API 导出系统缺口（cfunc 函数定义/裸名导出/符号冲突检查/
extern "C" 关键字四件套）整体暂缓另立项；恢复时 `cbe_emit_program` 入口
参数化 gen_entry=false（库模式不生成 main 跳板）。

**入口协议归一化 + 全函数 env 首参 ABI**（2026-12-17 用户裁决）：
1. **cluxrt 拥有 env**：`cluxrt_env_t` 不透明运行期环境（struct 定义私有
   于 cluxrt.c）——cluxrt 的 C main 创建 env → `int32_t
   cluxrt_entry(cluxrt_env_t *env)` → destroy，返回值透传退出码；未来
   运行期特性挂 env 扩展，入口 ABI 不再变。
2. **全函数 env 首参**：cbe 生成的一切函数 C 签名首参统一
   `cluxrt_env_t *env`，调用点逐层透传；闭包 captured `$env` 顺移第二参；
   **cfunc 豁免**（extern cfunc 是 C ABI 边界不注入 env）。
3. **main 零特例**：入口特例签名门禁删除，main 按普通导出函数渲染；
   入口唯一感知点是**名字**——存在名为 main 的 export 函数时，跳板以
   固定调用形态按名代理（`return <prefix>_main(env, args);`，args 经
   env 访问器构造）；签名不合法由固定调用形态天然拒绝（C 编译器报错经
   stderr 透传）。
4. `--emit-c` clux 级语义零变动，但生成 C 产物全量携带 env 首参——白盒
   golden 与 e2e golden 属预期全量更新（cbe_e2e.sh 脚本本身零改动，
   golden 文件同步）。

#### 4.11.7 文件布局与接口边界

`src/cmd/build.c` 保留（flag 解析 + emit_c 既有路径 + build 管线驱动
编排），新增 `src/cmd/toolchain.{c,h}` 承载工具链层全量逻辑；不建
src/toolchain/ 新目录（单文件对不建目录，CMake 零变更）。

```c
/* toolchain.h —— 工具链层：与 CLI flag 解析彻底解耦 */
bool toolchain_probe(allocator_t *a, toolchain_t *tc, char **err_msg);
void toolchain_build_compile_cmd(const toolchain_t *tc,
                                 const build_compile_cfg_t *cfg,
                                 vec_t *argv /* 出参，借用 */);
bool toolchain_spawn(const toolchain_t *tc, vec_t *argv /* 借用 */,
                     bool silence_stdout, const char *stage_desc,
                     char **err_msg);
```

`build_compile_cfg_t`：`{ mode; release; out_dir; stem; src_files;
cflags_env; }`——全部借用指针，toolchain 层零所有权。错误通道：
`char **err_msg` 出参（allocator 分配，调用方释放）；管线级错误无 AST
锚点，不含位置信息。

`build.c` 侧驱动序列（build_run）：① module_orchestrate（失败透传
context 既有诊断）；② 逐 program cbe_emit_program 到同一 `<out>`（诊断
存在则全量打印后返回，杜绝编译调用）；③ toolchain_probe；④ bin 单命令
编译链接（build_compile_cmd + spawn）；⑤ 打印产物路径退出码 0。
`--output` 目录按需创建沿用 cbe_emit_program 既有行为。

#### 4.11.8 测试基建：白盒纯函数单测 + build 冒烟门禁

两级测试：①toolchain 层白盒单测（tests/test_toolchain.cpp +
test_build_cmd.cpp）——命令组装/嗅探顺序/MSVC 拒绝/诊断文案/Windows CRT
转义 join 全部纯函数断言，零真实子进程依赖，双端稳定；②冒烟门禁
（scripts/build_smoke.sh）——真实 `clux build` bin 模式 + 产物运行验收
（用例语料 e2e/build/<case>/，README 机器可读期望行 run_exit/run_stdout，
协议同 §5.27.1 规则 6），与 cbe_e2e.sh 互不替代、后者零改动。

#### 4.11.9 流程：build 主流程（bin 路径）

```mermaid
sequenceDiagram
    participant U as 用户
    participant B as cmd_build/build_run
    participant O as module_orchestrate
    participant CB as cbe_emit_program
    participant T as toolchain 层
    participant CC as cc 子进程

    U->>B: clux build main.cx [--release|-o]
    B->>B: 选项解析
    B->>O: orchestrate(entry_path)
    alt 图构建失败
        O-->>B: context 既有诊断（透传）
        B-->>U: 退出码非 0
    end
    O-->>B: programs（拓扑序）
    loop 每模块
        B->>CB: emit_program(prog, out_dir)
        alt 诊断非空
            B-->>U: 全量打印诊断,退出码非 0
        end
    end
    B->>T: toolchain_probe
    alt 嗅探失败/MSVC 命中
        T-->>B: err_msg
        B-->>U: 英文诊断,退出码非 0
    end
    B->>T: build_compile_cmd + toolchain_spawn
    T->>CC: spawn([cc, 档位, CFLAGS 拆分项, 致命项, -o 产物, 输入集])
    alt 编译/链接失败
        CC-->>U: stderr 原样透传
        T-->>B: 定位行(阶段+翻译单元)
        B-->>U: 退出码非 0
    end
    B-->>U: 产物路径,退出码 0
```

#### 4.11.10 风险与缓解

| 风险 | 可能性 | 影响 | 缓解措施 |
|------|--------|------|----------|
| Windows CreateProcess lpCommandLine CRT 转义（空格路径/尾反斜杠） | 高 | 高（参数被吃导致编译调用静默失败） | 转义收敛 spawn 层单点 join；白盒单测断言拼装结果；argv 内部表示平台无关；不经 cmd.exe 元字符解释整体消除 |
| 嗅探探测在受污染 PATH 下命中损坏编译器 | 中 | 中 | spawn 启动失败与退出码失败两类可辨；`--version` 实跑探测自身即过滤"存在但坏"；CC 显式设置优先且不回退 |
| cbe_emit_program 循环调用对 runtime 副本覆盖写竞态 | 低 | 低 | 单线程串行循环，覆盖写幂等；冒烟门禁覆盖验证 |
| MSVC 误判 | 低 | 中 | 基名判别 basename 去后缀全等比较，不做子串匹配 |
| CFLAGS 含带引号内嵌空格参数拆分错误 | 中 | 低 | 首版文档注记不支持（简单空白拆分）；致命项后置保证核心语义不受拆分影响 |
| 全函数 env 首参 ABI 变更渲染点遗漏 | 中 | 高（漏点=编译失败或 env 断链） | ABI 变更收敛单批一次切换；白盒 golden 全量对照抓漏点；e2e 门禁（真编译+运行）终验；cfunc 边界显式豁免测试 |
| POSIX 裸名候选 PATH 查找失效 | 已发生→已修 | 高（全部候选不可用） | posix_spawnp 替代 posix_spawn（4.11.2 实现教训）；WSL 冒烟门禁双端守门 |

### 4.12 参数包与 rest 形参物化铺平（US202612170004）

#### 4.12.1 设计目标与约束

打通 `...Args` 值参数包泛型函数的 cbe 通道：实例物化体中 rest 形参铺平
为 N 个 `$` 前缀具体形参、体内消费（`#len`/常量下标）编译期折叠、
动态下标显式拒绝——使 06-generics.cx 探针 CBE OK、kDeferredFaces
漂移收口、e2e 黑盒补用例。落点：`src/sema/semantic.c`（泛型物化协议）
与测试基建，**cbe 白名单零改动**（#529 冻结不变式）。

核心约束：① 靠物化体无 TUPLE/REST 节点自然通过白名单，而非放行
tuple；② 后端零感知（与 §4.8 magic 消减同构——cbe 只看普通形参/
标识符/字面量，铺平与折叠全部在 sema 物化期完成）；③ exec 正交——
exec 运行期 pack 绑定（#227）通道不动，exec 与 cbe 共享同一物化体
与折叠调用点；④ 合成名三分法——`args$0` 走既有 `$` 前缀合成通道，
不进用户命名空间；⑤ 幂等性——inst_materialize 靠 `materialized`
标记 + `sema->materialized_names` 跨 run 防重，铺平在克隆时一次性
完成，天然幂等。

#### 4.12.2 设计决策（三项）

1. **铺平位置——sema 物化期（inst 克隆链）**：`inst_clone` 克隆形参表
   时，rest 形参（EXPR_REST）命中 owned_pack 收口的 TUPLE 实参
   （`generic_instance_t.owned_pack`，L1282 收口，铺平唯一数据源，
   destroy 既有释放不动）→ 不再克隆 REST 节点，改按 TUPLE 元素逐个
   经 `inst_flatten_rest_param` 合成具体形参 `args$<i>: <第 i 元素类型>`
   （类型节点 = 元素类型 clone，与既有类型实参代换同构）。备选方案
   对比：cbe transform 侧展开违反后端零感知（§4.8 先例全是 sema 侧
   固化）；元组值通道（C struct 表示）需 tuple C 表示并动白名单，
   面最大。exec 与 cbe 消费同一物化体 + 同一折叠调用点——`args$0/
   args$1` 顺位形参与调用点 N 实参直传对 exec 也成立，铺平统一双
   后端视图。未识别的 rest 消费形态保持原样克隆（交通用克隆协议），
   由 check 层既有报错或白名单拒绝兜底，不静默改写。
2. **动态下标拒绝落点——check 层**：物化期只做确定性改写，**拒绝是
   检查行为**（与「lexer 层不报语义错误」纪律一致）：物化期在
   `inst_env_t` 记录本实例铺平形参表（`flattened` 瞬时表，克隆期构建、
   随 menv 栈生命周期），检查遇 `args[expr]`（expr 非整型常量、base
   命中铺平表）报英文诊断 `rest parameter '%s' requires a
   compile-time constant index`。诊断锚点在检查通道才能带使用点位置；
   若检查漏拦，cbe 白名单对残留 TUPLE/REST 的既有拒绝仍兜底。
3. **调用点——维持既有折叠，零协议变更**：`generic_fold_sites`
   折叠协议不动——调用点已折叠为实例名普通调用（N 实参），与铺平后
   N 形参顺位一一对应；调用点签名交验按展开后的 N 形参表逐位检查，
   超额/缺失走既有 arity 诊断。

#### 4.12.3 流程：参数包物化铺平时序

```mermaid
sequenceDiagram
    participant Site as 调用点 pack_count[i32,str](...)
    participant Reg as 实例登记（owned_pack 收口）
    participant Mat as inst_materialize
    participant Clone as inst_clone（铺平钩子）
    participant Chk as check 通道
    participant Cbe as cbe 白名单/渲染

    Site->>Reg: 类型实参超出 positional → owned_pack TUPLE
    Reg->>Mat: 收敛循环取未物化实例
    Mat->>Clone: 克隆定义（形参表 + 体）
    Clone->>Clone: rest 形参 → args$0/args$1（类型=TUPLE 元素克隆）
    Clone->>Clone: #len(args)→2 / args[0]→args$0
    Clone-->>Chk: 物化体（无 TUPLE/REST）+ 铺平表
    Chk->>Chk: 动态下标拒绝（非常量 → 诊断）
    Chk-->>Cbe: 检查通过的物化体
    Cbe-->>Cbe: 白名单自然通过 → N 形参/N 实参渲染
```

#### 4.12.4 风险与缓解

| 风险 | 可能性 | 影响 | 缓解措施 |
|------|--------|------|----------|
| inst_clone 形参表结构改写破坏既有非参数包物化 | 中 | 高 | 分流仅对 rest 形参 + TUPLE 实参组合生效；既有物化 golden 全量回归；非参数包路径走原克隆分支零变动 |
| exec 侧对物化体形参数的隐式依赖（arity 变更） | 中 | 高 | exec 按名绑定 + 顺位实参——N 形参对 N 实参等价；06-generics.cx exec 探针 + 全量 exec 测试守门 |
| rest 形态长尾（整体传参/嵌套包/解构）克隆出非法树 | 中 | 中 | 未识别形态保持原样克隆 + check/白名单双兜底；不静默改写 |
| 跨 run 幂等（编排器复跑） | 低 | 高 | materialized 标记既有机制覆盖；跨模块参数包显式拒绝维持 |
| kDeferredFaces 移除时序（探针未绿先移登记） | 低 | 低 | 实现批内同批收口：探针 CBE OK 与登记移除同一提交 |

规格全文见 SPEC.md §5.29；增量设计全文见 codespec/changes/
US202612170004-cbe参数包与rest形参实例化通道/delta-design.md。

### 4.13 sema 侧 unused 治理与输出期剪枝（US202612180001）

#### 4.13.1 设计目标与约束

落地 sema 侧 unused 治理与输出期剪枝（SPEC §5.30）：引用登记表
基建（per-entity 引用状态表 + 登记谓词 API，为 #519 静态反射预留
登记通道——反射可达 = 登记引用 = 免剪枝）、unused 检查趟（死实体
英文 warning 不阻断；活函数未读形参 warning + 体内自动插
`_ = <param>;`；死闭包级联抑制只报根；豁免面五类零误报）、输出期
剪枝趟（登记表零引用且无豁免的实体剔除；类型不剪；带错免剪；test
孤儿经通道语义自然消解——剪枝零 test 特判）。

硬约束：剪枝判定单点化（unused 检查与剪枝只读登记表，禁止按名/
形态/通道的散落可达性特判含 test 特判）；登记谓词 API 签名稳定
（反射实现未来只调登记 API 即可改变剪枝行为，剪枝实现不感知反射）；
带错免检免剪（任一层产出 ERROR 后 unused 与 prune 跳过）；pkg 内存
纪律不破坏（产物树永不逐节点销毁）。

#### 4.13.2 设计决策（D1-D10）

| # | 决策 | 要点 |
|---|------|------|
| D1 | 登记表挂 pipe_ctx | `pipe_ctx_t.uses`（per-run 单份），`pipeline_onion_run` 入口构造、收尾销毁——挂 sema 会重蹈 type_results 跨 run 残留覆辙 |
| D2 | 实体键 = 不动点 id | check-1 后 id 叶跨 REBUILD 层稳定（提升层只改展示名、classdown 不改 id）；形参键 = 函数 id + 形参名组合；node 指针/展示名均不可用 |
| D3 | 层表扩展 | unused 层（表位 17，erase_out 后 classdown 前，IN_PLACE——discard 插入避开 erase_out 擦除扫描且被 classdown 转写携带）；prune 层（表位 19，classdown 后 output 前，IN_PLACE——转写后最终实体形态才是剪枝判定对象）；文档层表 20→22 层（§2.5.2） |
| D4 | 登记点清单 | 登记谓词 API 是唯一写入通道；来源分散各层（下表） |
| D5 | prune 剔除形态 | 只摘 PROGRAM children 挂载指针，不调 delete_node——子树内存随包 arena 批量释放（逐节点 delete 构成双重释放） |
| D6 | 级联抑制 | 活根可达闭包：登记即建出边，worklist BFS 自活根（exempt 位 ∪ referrer=NULL 边目标）传播 reachable（O(V+E)，死互递归环天然安全）；死集合按源码序报根 + 沿死内部边传播抑制标记（含环闭包只报首个）；计算收在 unused 层，prune 只读 used 位零语义计算 |
| D7 | test 入口忽略 | `pipeline_onion_run` 入口（pkg 构造前，树为 parser 外树）扫描丢弃顶层 STMT_TEST——引用不进登记表 → 仅被 test 引用的实体自然 unused → 随 prune 剪除（孤儿清扫）；cbe validate.c 擦除分支保留为防御；`clux test` 契约：入口前把 test 块翻译为 `export func`（导出即 used），实现另立项 |
| D8 | 带错门 | unused 与 prune 层入口各查 `clux_context_diag_has_error`——命中即 identity 直通；两道门而非一道（段间可能产生新 ERROR） |
| D9 | WARNING 通道 | 复用既有 diag 三级枚举与渲染通道零新建：`CLUX_DIAG_WARNING` 登记、`clux_diag_to_string` level_name 产 `warning` 前缀、has_error 只数 ERROR 天然不阻断；文案英文含实体名 + 引导动作 |
| D10 | 反射留口契约 | 登记谓词 API 签名即 #519 契约接口：反射消费实体元信息时经 `use_mark_use`（或 `use_mark_exempt` 带 USE_EXEMPT_REFLECT）登记即免剪枝；反射不触碰 unused/prune 层，剪枝不感知反射 |

D4 登记点清单（登记谓词 API 的全部写入来源）：

| 登记点 | 层 | 动作 |
|--------|----|------|
| pub/export 声明 | install | `use_mark_exempt`（EXPORT）——声明入 exec-1 时见导出修饰即标 |
| main 入口 | install | `use_mark_exempt`（ENTRY）——按名代理协议（US202612170003）安装扫描按名标记 |
| comptime var/init 求值引用 | install | init AST 求值前标识扫描登记引用边（防 exec-1 求值通道引用漏登记导致误剪）；模块级 var（普通+comptime）init 内全部名字叶登记为模块级活根引用（`use_mark_use` referrer=NULL） |
| 装饰器函数体 | decorate | `use_mark_exempt`（DECORATOR）——装饰器函数与被装饰原函数双双登记 |
| 合成钩子 | classhook | `use_mark_exempt`（MAGIC）——四钩子默认合成 + 用户手写钩子（钩子名成员按名豁免，派发运行期按形态寻址） |
| magic 固化点 | solidify（mount） | mnt_fix_* 固化钩子调用点时 `use_mark_use` |
| 调用点/名字解析 | typecheck | `use_mark_use`（referrer=当前函数 id，callee=被解析实体 id）——check_call_value/名字解析逐引用登记，主消费面 |
| 形参读 | typecheck | `use_mark_param`——体内名字解析到形参即登记 |
| $eq 判等折叠消费 | typecheck | `use_mark_use`——按需合成体消费点登记 |
| 合成函数入表 | anon/lifecycle | 合成函数创建时建实体项；被消费（dispose/assign 调用退化点）时 `use_mark_use` |
| hoist $-callee 消费 | hoist | `use_mark_use`——hoist_use_scan 扫描 $-callee 调用形态登记消费边；binary callee（EXPR_CALL 叶为二元 `.` 派发，如 `$defer$N.$callee($defer$N.&)` 退化形态）深挖 base 叶登记，防漏登记误剪 |
| 反射消费（未来） | #519 | `use_mark_use`/`use_mark_exempt`(REFLECT)——本 story 仅固化 API |

#### 4.13.3 use_registry 数据结构与 API（include/sema/use_registry.h）

```c
typedef enum {
    USE_EXEMPT_EXPORT    = 1 << 0, /* pub/export——install 标记 */
    USE_EXEMPT_ENTRY     = 1 << 1, /* main 入口——install 标记 */
    USE_EXEMPT_MAGIC     = 1 << 2, /* 魔法派发链钩子——classhook/mount */
    USE_EXEMPT_DECORATOR = 1 << 3, /* 装饰器求值体——decorate */
    USE_EXEMPT_REFLECT   = 1 << 4, /* 反射登记——#519 消费点 */
} use_exempt_kind_t;

use_registry_t *use_registry_create(allocator_t *channel);
void use_registry_destroy(use_registry_t **reg);

/* 登记谓词 API：编译期感知实体引用的单一通道（#519 契约，签名稳定） */
int  use_mark_use(use_registry_t *reg, const char *referrer_id,
                  const char *entity_id);   /* 登记即建引用边；referrer
                                              NULL=模块级/init 引用（活根
                                              候选）；O(1) 幂等（set 语义） */
int  use_mark_exempt(use_registry_t *reg, const char *entity_id,
                     use_exempt_kind_t kind);
int  use_mark_param(use_registry_t *reg, const char *func_id,
                    const char *param);

/* 剪枝判定唯一输入（unused/prune 层只读） */
bool use_query_reachable(const use_registry_t *reg, const char *entity_id);
bool use_query_param_read(const use_registry_t *reg, const char *func_id,
                          const char *param);
```

内部结构（接口不变式）：entity 表 id → 条目（exempt 位图、出边集合、
形参读集合、源码序、reachable 位）；闭包计算在 unused 层首次调
`use_registry_finalize`（worklist BFS），此后 reachable 位只读——
prune 层直接查。块内存经构造传入的 allocator 统一通道分配。

层入口（pipeline.h）：`pass_unused`（表位 17——finalize 可达闭包 +
死闭包按源码序报根 warning + reachable 函数未读形参 warning/插入
discard；带错 identity 直通）、`pass_prune`（表位 19——剔除
unreachable 实体，摘指针随 arena 回收；类型不剪；id 叶零改写；带错
identity 直通）。verify 契约（verify.c 表扩两行）：

- unused 后：函数体首可含 `_ = <param>;` discard 语句（#368 通道）；
  无新增 ERROR 级诊断；带错入口 identity 直通不留残留。
- prune 后：used=false 实体从 PROGRAM children 消失；类型声明
  （STMT_TYPE/ENUM/UNION/STRUCT/INTERFACE）计数与剪前一致；树上
  id 叶零变化。

诊断样例（英文，实体名 + 引导动作）：

```
warning: function 'foo' is never used
  note: remove it, or reference it explicitly to keep it
warning: parameter 'flags' of function 'bar' is never read
  note: discard inserted: `_ = flags;` at the top of the body
```

#### 4.13.4 登记与剪枝全链路时序

```mermaid
sequenceDiagram
    participant CLI as cmd（build/run）
    participant P as pipeline_onion_run
    participant S as 洋葱层群（语义期/归一期）
    participant R as 引用登记表（pipe_ctx.uses）
    participant U as unused 层（表位 17）
    participant C as classdown 层（表位 18）
    participant PR as prune 层（表位 19）
    participant O as pass_output（独立入口）

    CLI->>P: walk(program)
    Note over P: 入口扫描丢弃顶层 STMT_TEST
    P->>R: use_registry_create（per-run 单份）
    P->>S: onion_run（pkg 逐层）
    Note over S,R: install：export/main/comptime-init 登记<br/>decorate：装饰器豁免 + 原函数登记<br/>classhook：钩子豁免<br/>typecheck：调用点/名字/形参逐引用登记<br/>solidify：magic 固化点登记<br/>anon/lifecycle：合成体登记 + 退化调用点登记<br/>hoist：$-callee 消费登记
    S->>U: 树 + 登记表（检查期收尾）
    alt has_error
        U-->>U: 带错 identity 直通（免检）
    else
        U->>R: finalize（活根可达闭包，worklist BFS）
        U-->>U: 死闭包按源码序报根（warning）<br/>活函数未读形参 warning + 首插 `_ = param;`
    end
    U->>C: class→struct 机械转写（语义不变）
    C->>PR: 转写后树
    alt has_error
        PR-->>PR: 带错 identity 直通（免剪）
    else
        PR->>R: query reachable（只读）
        PR-->>PR: 剔除 unreachable 实体（摘指针随 arena 回收）<br/>类型不剪；id 叶零改写
    end
    PR->>O: 纯克隆 → program_t（id 消解，零感知剪枝）
    P-->>R: destroy（随 run 收尾）
    CLI->>CLI: build_print_diags——warning 级全量渲染（不阻断）
```

级联抑制步骤（unused 层 finalize 内）：活根集合 = exempt 位图非零
实体 ∪ 模块级引用边目标 → BFS 传播 reachable → 死集合按源码序排序 →
逐死实体未抑制者报根并沿死内部出边传播抑制标记 → reachable 函数 ×
未读形参 warning + discard 插入（合成函数 $ 前缀静默不报；死函数形参
与函数闭包同殁不报不插）。幂等不变式：登记点集合固定 + set 语义 +
BFS 确定性——同源码复跑登记表状态与结果完全一致（§5.30 规则 1 验收）。

#### 4.13.5 风险与缓解

| 风险 | 可能性 | 影响 | 缓解措施 |
|------|--------|------|----------|
| exec-1/comptime 求值通道引用漏登记 → 活函数误剪 | 中 | 高 | install 层 init AST 求值前标识扫描登记；e2e 黑盒全量回归 + conformance「已使用实体产物逐字节不变」断言 |
| 归一期改写点漏登记 → 合成体误剪 | 中 | 高 | 合成/改写层登记纪律（D4）+ 白盒 golden 合成保留面断言 |
| prune 逐节点销毁违反 pkg 内存纪律 → double-free | 低 | 高 | D5 硬规则：只摘 children 指针；WSL ASAN 全量验证 |
| 死误报噪音（豁免面遗漏——新形态运行期派发） | 中 | 中 | 豁免面五类白盒回归固化；出现真实需求再立项豁免注解 |
| WARNING 渲染首现（level_name 通道从未走量） | 低 | 低 | 冒烟构造 unused 源码断言 `warning:` 前缀 + 退出码 0 + 产物落盘 |
| 与 orchestrator 跨模块路由交互 | 低 | 中 | 多模块 e2e 回归（依赖模块 test 块同样忽略——build 语义统一） |

规格全文见 SPEC.md §5.30；增量设计全文见 codespec/changes/
US202612180001-sema侧unused治理与静态反射感知剪枝/delta-design.md。

## 5. 部署架构

单仓自举构建：CMake 3.14+，C11 + C++20（测试）；第三方仅 ICU（源码子目录）
+ GoogleTest（FetchContent）。产物：clux CLI（Windows/WSL 双端验证）。
下游 compiler/VM 独立仓库，经 program_t 与字节码协议衔接——协议变更须覆盖
实现/定义/测试/示例/文档/外部插件六层，grep 旧名零残留为完成标准。

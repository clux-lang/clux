# US202612090001 Design 增量设计

> 本文档描述对全量 DESIGN.md 的增量变更。基于 delta-spec.md（§5.18 洋葱
> 管线组合协议）与 proposal.md（F-01~F-10、九项用户裁决）生成；完成后合并
> 回全量 DESIGN.md。对照基线：docs/sema-design.md + 全量 design.md §2.5。
> 拆层切面经 2026-12-09 函数级代码审计定稿（8 层 → 19 层，见 §2.6/§2.7）。

---

## 1. 设计背景

### 1.1 设计目标

将 sema 线性静态表管线（`g_pipeline[8]` + runner 循环 + arena 链交替 +
runner 侧 absorb 特判）重组为**真运行时洋葱管线**：

1. pkg=`{ast, arena}` 所有权包层间交接（同进同出）
2. 嵌套调用链执行模型（before → next → after，栈游标驱动）
3. install/wrap/fixpoint 组合 API（开闭原则落点）
4. 跨层状态显式化（sema 隐式借用通道退化为管线 ctx 显式字段）
5. 大 pass 拆层 + 语义化命名（批2/批3）

### 1.2 设计约束

1. **快照等价**：批1 平移后全量黑盒语料输出逐字节等价（delta-spec 5.10
   MODIFIED 组织等价验收）。
2. **产物树永不逐节点销毁**（既有纪律）；全部堆内存经 allocator_t 通道。
3. 四段语义全保留：安装序即四段序（语义期→归一期→检查期→输出期）。
4. synth_seq 单点取号、type_results 轮入口清空、PA_MAX_ROUNDS、
   已报错不级联——全部既有纪律原样保持。
5. sema API 对外签名不变（sema_create/walk/has_error/emit/destroy）。
6. 每批收尾：全量 gtest 绿 + conformance + WSL ASAN 零泄漏 + 黑盒较前批
   零 diff。

### 1.3 非目标

- 泛型调用点结构性合一（下一 US）
- 诊断架构治理（黑盒 diag 断言形态升级在批0 落地，诊断文本治理不在范围）
- 性能优化；exec 层改动；per-pass golden 的等价迁移证明（白盒降级为
  过程验证，delta-spec 5.13 MODIFIED）

---

## 2. 设计决策

### 2.1 洋葱引擎代码组织——三文件分立

**决策**：`onion.c`（引擎：pkg/栈游标/层描述子/install/wrap/fixpoint）+
`pipeline.c`（装配点：层安装 + 管线级 ctx 构造）+ `verify.c`（按层名
契约，分派键改造）。

**方案对比**：

| 方案 | 优点 | 缺点 |
|------|------|------|
| 三文件分立（采纳） | 引擎/装配/契约各一文件单一职责；装配点即"安装序=四段序"的可读证明 | 文件数 +1 |
| pipeline.c 整体重写 | 文件数不变 | 单文件承载引擎+装配双职责，继续膨胀 |
| 引擎入 sema.c | 门面即引擎 | 门面被引擎实现细节污染 |

**理由**：pipeline.c 现承担装配+arena 链+runner 三职责正是本次要拆的
病灶；三文件分立使「层安装序列」（pipeline.c）成为四段模型的唯一事实
描述，与引擎实现（onion.c）解耦。

### 2.2 层签名与 pkg 协议

**决策**：pkg 按值传递（两个指针的小结构，语义即所有权转移）；层返回
`PKG_NULL`（`{NULL, NULL}`）表示失败。

**方案对比**：

| 方案 | 优点 | 缺点 |
|------|------|------|
| pkg 按值进出（采纳） | 传入即转移、返回即交出，与用户裁决伪代码形态一一对应；零间接层 | 结构拷贝（两指针，可忽略） |
| pkg_t * 指针传递 | 可 NULL 表失败 | 所有权语义含混（谁释放 pkg 本体？）；增加无谓堆对象 |
| ast + arena 双参数 | 零新类型 | 裸 ast 交接正是 5.18.1 规则 2 禁止项 |

**理由**：按值 pkg 把所有权协议编码进类型系统可见面——`pkg_t` 无引用
计数、无共享，函数签名即生命周期文档。失败路径统一 `PKG_NULL`，
unwind 语义单一。

**pkg 内存纪律**（5.18.1 内化）：

- 原位修改层：before 段新分配（容器扩容等）登记进**本层 arena**（即
  in_pkg.arena），随包传出——runner 侧 absorb 特判（三分支）就此删除，
  分配归属内化为层责任。
- 重建层（do_rebuild）：clone 进**新 arena** → 产出 out_pkg → 销毁
  in_pkg（旧树随旧 arena 同灭）。
- 末层（output）产物包的 arena 挂入 ctx.final_arena_slot，生命周期延至
  emit 消费或 sema_destroy（既有 final arena 槽语义保持）。

### 2.3 栈游标 next 与层描述子

**决策**：next 是 `{layers 数组基址, count, 下一层下标, ctx}` 四字段
游标；`onion_call_next(next, pkg)` 为唯一前进原语；游标耗尽（链尾）返回
in_pkg 直传。

**方案对比**：

| 方案 | 优点 | 缺点 |
|------|------|------|
| 栈游标（采纳） | next 是栈帧上值，嵌套深度=安装层数；禁闭包链达成 5.18.2 规则 4；层描述子可 inspect（verify 按名分派、诊断指名层） | 层序固定于安装序 |
| 闭包链（每层捕获 next 闭包） | 理论灵活 | 违反 5.18.2 规则 4（禁止闭包链）；堆分配构造调用链 |
| 大 switch 状态机 | 零递归 | 非嵌套调用链，before/after 段需手工栈模拟 |

**理由**：栈游标是用户裁决（next 为栈游标）的直接落地；层描述子数组
同时是安装记录、verify 分派源、诊断指名数据源——一表三用。

**wrap 合成层**：`onion_wrap(target, name, before, after)` 在安装表中
将被包裹层条目替换为合成条目（内层 fn 被 before/after 夹心），合成层
**继承内层 verify 契约**（引擎复制绑定时挂同层名契约，违约诊断指合成
层名）。before/after 形态 `pkg_t (*)(pipe_ctx_t *, pkg_t)`。

### 2.4 fixpoint 一等机制

**决策**：安装序列支持段标记——`onion_fixpoint_begin(label,
max_rounds)` / `onion_fixpoint_end()` 在层描述子数组中插入
FIXPOINT_BEGIN/FIXPOINT_END 哨兵条目；运行时 next 游标进入 begin 哨兵
时引擎记录回跳点，抵达 end 哨兵时调 ctx 侧收敛谓词 `bool
(*converge)(pipe_ctx_t *)`：未收敛回跳重走段内层（每轮产物经 pkg 转移
+ verify），收敛或达轮上限出段；达上限未收敛报收敛失败诊断（PA_MAX_ROUNDS
语义保持，max_rounds 由安装点给出）。

**方案对比**：

| 方案 | 优点 | 缺点 |
|------|------|------|
| 哨兵条目 + 引擎回跳（采纳） | 段内层就是普通层（pkg/verify 协议全适用）；段嵌套自然支持（回跳点栈）；泛型物化循环升格为声明式 | 引擎实现 +回跳分支 |
| 循环体打包为复合层对象 | 段边界显式 | 段内层失去独立层身份（verify 按层名分派被破坏） |
| 保留层内 while(round) | 零新机制 | 违反 5.18.3 规则 9（禁层内私写循环承载可复用不动点） |

**理由**：泛型物化（genv.round 循环）迁移为：install + instantiate 两
层装进 fixpoint 段，**instantiate 是唯一置收敛信号（ctx.fixpoint_pending）
的层**，禁止其他层私改该字段；收敛谓词读 ctx 显式字段；不动点内部 id
协议（5.15）与循环机制分离保持。

### 2.5 管线上下文显式化

**决策**：现行 `pass_ctx_t` 演进为管线级 `pipe_ctx_t`（单次运行一份），
跨层持久状态收拢为显式字段；`sema_t` 退化为诊断通道 + 类型表引擎借用。

```c
struct pipe_ctx_t {
    allocator_t *alloc;
    sema_t      *sema;            /* 借用：diag 收集 + types 引擎 */
    /* —— 跨层显式字段（原 sema 隐式借用通道收拢）—— */
    arena_t     *mount_arena;     /* 合成文本挂载（跨层至输出期消解） */
    arena_t     *final_arena_slot;/* 末层产物 arena 槽 */
    type_results_t type_results;  /* 轮入口清空（既有纪律保持） */
    sema_fixpoint_t *fixpoint;    /* 不动点表（类型/函数分立保持） */
    /* —— fixpoint 段运行信号 —— */
    bool         fixpoint_pending;/* 收敛谓词数据源（仅 instantiate 置位） */
    int          fixpoint_round;
    /* —— 语义期安装游标（install/instantiate 交织状态）—— */
    size_t       install_cursor;  /* 跨轮续跑的源前缀游标（原 genv.idx） */
    /* —— 取号器组（synth_seq 单点取号保持，按单元独立）—— */
    synth_seq_t  seq;             /* 语义期/各归一层独立计数器 */
    /* —— 检查期状态 —— */
    dfa_state_t  dfa;             /* flowcheck 帧表 */
};
```

**理由**：5.18.2 规则 5 要求层只经 ctx 显式字段读写跨层状态；字段清单
以现状代码实有借用通道为准（mount_arena/final_arena/type_results/
fixpoint/dfa/install 游标），批1 平移期逐项迁移，不新增发明。

**T1.2 实码核对（2026-12-09，§7 待办 2 就地收口）**：类型已定稿
`pipe_ctx_t`（pass_ctx.h，原 pass_ctx_t 改名；per-pass 过渡字段
pass_id/arena/synth_seq 保留至 T1.3/batch2 退场）。清单与实码出入勘正：
`type_results` 实码为 `vec_t *`（sema_type_result_t* 条目表），非内嵌值
结构；`fixpoint` 实码为 `sema_fixpoint_t` 值字段（sema_t 内），非指针；
`dfa` 实码为三件组 `dfa_entries(vec)/dfa_frames(size_t)/dfa_marks(vec)`
加 `locate_exempt` 豁免位，非单一 dfa_state_t；`fixpoint_pending` 现状
无持久位——收敛信号是 pa_materialize_pending 的 `*again` 出参（本轮
有新物化=未收敛），T2.1 fixpoint 段化时落成 ctx 持久位；
`fixpoint_round` 现状为 genv.round（phase_a 局部）；`install_cursor`
现状为 phase_a 安装段局部 `idx`，T2.0 ctx 化；`alloc` 取 engine ctx
allocator 借用；`seq` 现 per-pass synth_seq（T1.3 后单点取号保持按单元
独立）。数据搬家按 tasks.md 依赖图逐任务进行，不在本批一次完成。

### 2.6 语义化命名映射表（5.18.5 定稿，含拆层终态 19 层）

命名风格：**纯语义短名**（层名=文件名=变换语义；无 pass_/sema_ 前缀，
sema 文件目录本身就是命名空间）。用户裁决 2026-12-09。

**现有 8 pass → 19 层完整映射**：

| 新层名 | 源自 | 变换语义 | 证据（现函数族） |
|--------|------|----------|------------------|
| install | phase_a | 安装段：声明入 exec-1 + comptime var 求值（round=1 源前缀） | phase_a_is_comptime_var/sweep（phase_a.c:101-539） |
| instantiate | phase_a | 泛型收集→物化→拼体（每轮；唯一置收敛信号层） | pa_generic_*/pa_def_collect/pa_materialize（825-1880） |
| comptime | phase_a | 全树 comptime if/foreach 剪枝展开 | phase_a_resolve_if/expand_foreach/fold_children（217-283/1883） |
| decorate | phase_a | 装饰器求值应用 | phase_a_decorate_var（345） |
| classext | phase_a | class extends 成员迁移展开 | pa_ext_*（1986-2319） |
| classhook | phase_a | class 四钩子 AST 合成 + 构造门禁 | pa_hook_*/phase_a_gate_ctor_hooks/synth_class_hooks（2320-2911） |
| classflat | phase_a | class 成员平铺 + 引用改写 | pa_lift_*/phase_a_lift_class_members（2912-3918） |
| solidify | phase_a | 固化树深克隆 + mount 挂载（do_rebuild 形态） | phase_a_clone_pending/clone_tree/render_*（540-796） |
| typecheck | check1 | check-1 shadow 演算（单遍，拆文件不拆层） | check_expr/check_stmt 家族 |
| desugar | n1 | defer→func、foreach→for 脱糖 | 原样平移 |
| closure | n2 | 闭包退化 env+callee | 原样平移 |
| lift | n3 | 函数级局部提升 + mangling | 原样平移 |
| method | n4 | class 方法全局化 + member_call 退化 | 原样平移 |
| anon | n5 | 匿名具名化 + anon/dispose/copy/assign 函数合成 | n5_scan_anons/n5_synth_anon/n5_synth_copy_assign |
| lifecycle | n5 | 构造源二分（lc_*）+ assign 改写 + dispose 调用退化 | n5_lc_*/n5_assign_rewrite/n5_desugar_dispose（2461-4358/4414-5066） |
| hoist | n5 | $tmp 临时提升 + unwind 展开 + 循环降维 | n5_lift_*/n5_emit_unwind/lower_*（1229-2256） |
| flowcheck | phase_c | check-2 控制流/DFA/TDZ/遮蔽（单遍，拆文件不拆层） | pc_walk_* 家族 |
| erase_out | erase_out | OUT 编译期标注擦除 | 名不变 |
| output | output | id 消解 + 纯克隆 | 名不变 |

旧名（check1/phase_a/pass_n1..n5/phase_c）在代码/测试/docs/全量
SPEC+DESIGN 全域 `git grep` 零残留（批3 验收）。

### 2.7 现状 pass 职责审计与拆层方案（代码审计定稿 2026-12-09）

**决策**：变换单元拆层、检查单元拆文件（check1 单遍 shadow 演算语义
不可分——scope 活性依赖遍历序，多遍会破坏 scope 生命周期假设；用户
裁决 2026-12-09）。

#### 2.7.1 职责审计

| pass | 行数 | 单一职责？ | 审计结论 |
|------|------|-----------|----------|
| phase_a | 4299 | ❌ | 6 职责混杂：泛型物化(~1060)/extends 展开(~330)/四钩子合成(~590)/成员平铺(~1000)/comptime+装饰器(~440)/固化克隆+挂载(~260)；且 check1 被其内部调用非独立管线体 |
| check1 | 5465 | ⚠️ | 语义单一但含 7 域：类型环境构建(~860)/magic 派发(~710)/call+member 检查(~480)/表达式演算(check_expr 800 行单函数)/语句检查(check_stmt 450 行单函数)/模块 var+泛型约束(~570)/帧 DFA(~190) |
| n1/n2/n3/n4 | 647/1183/371/345 | ✅ | 职责单一，原样平移为单层 |
| n5 | 5941 | ❌ | 5 职责交织在 n5_clone 单趟：lc 生命周期计划(~1900)/临时提升+unwind+循环降维(~1030)/assign 改写(650 行单函数)/类型求值服务(~750)/合成(~700) |
| phase_c | 2671 | ⚠️ | 语义单一（单遍 DFA）但含 4 域：帧表+DFA 框架(~290)/out 义务(~500)/字段 TDZ(~140)/walk(~1320) |
| erase_out/output | 172/187 | ✅ | 合理 |

两个结构性问题：① **check1 不是管线 pass**（被 phase_a 内部调用）——
批1 平移时即解放为独立层；② **phase_a 安装游标跨轮续跑**（`idx` 持久
游标 + comptime if 拼接进 prog）是拆层最深的耦合点。

#### 2.7.2 拆层终态（批2/3 后层序）

```text
语义期   [fixpoint: install, instantiate]   ← PA_MAX_ROUNDS 段
         comptime decorate classext classhook classflat solidify
         typecheck
归一期   desugar closure lift method anon lifecycle hoist
检查期   flowcheck erase_out
输出期   output
```

- **semantic 组**：fixpoint 段装 install + instantiate（安装游标在
  round=1 跑源前缀、物化每轮收集→拼体→再循环）；收敛后 6 个线性层按
  依赖序：comptime（全树剪枝，fold_children 现位）→ decorate →
  classext → classhook → classflat → solidify（do_rebuild 规范用例：
  clone 新包→旧包销毁）；typecheck 独立成层收尾。
- **raii 组**：n5_clone 单趟交织拆为 3 趟线性层，每层独立 scan，用
  verify 边界换可组合性：anon → lifecycle → hoist。
- **typecheck 组**（拆文件不拆层）：typecheck.c（入口+check_stmt/
  check_expr 骨架）+ typecheck_type.c（类型环境构建）+
  typecheck_magic.c（magic 派发）+ typecheck_call.c（call/member/out
  门/构造协议）+ typecheck_modvar.c（模块 var+泛型约束）。
- **flowcheck 组**（拆文件不拆层）：flowcheck.c（入口）+
  flowcheck_dfa.c（帧表+DFA 框架）+ flowcheck_out.c（out 义务）+
  flowcheck_walk.c（walk 家族）。

#### 2.7.3 拆层风险与处置

| 风险 | 依据 | 处置 |
|------|------|------|
| 安装游标跨轮续跑 | phase_a.c:3953/3979 `idx` 持久游标 + comptime if 拼接进 prog | 游标升为 ctx 显式字段 install_cursor（§2.5），pkg 交接保留"游标即状态"语义 |
| n5 单趟交织 | lc 计划在 clone 时逐 stmt 规划；assign/dispose 依赖 hook 表与类型求值 | anon→lifecycle→hoist 每层独立 scan；类型求值服务（n5_type_*/n5_expr_type ~750 行）下沉为共享服务函数（非层，raii 组共用） |
| typecheck 独立化 | 现被 phase_a 内部调用 | 批1 平移期即出列独立层（批1 只平移、批2 才拆文件） |
| solidify 的 do_rebuild | 固化克隆销毁原树 | pkg 协议天然匹配（clone→新包→旧包销毁），作 do_rebuild 规范用例配端到端测试 |
| 命名撞车 | n3 lift（函数级提升）与 n5 临时提升同词 | n3 保持 lift；n5 临时提升层定名 hoist |

### 2.7.4 raii 三趟正交性复核（§7 待办 3 就地收口，2026-12-09）

T2.3-a 逐项审读 pass_n5_anon_raii.c（5941 行）单趟交织点，
anon→lifecycle→hoist 三趟切面的可正交化结论：**可正交，带 2 项
归因处置**（下表 R1/R2）。各趟独立 scan、树为唯一通道、verify 按
层挂契约。

| # | 交织点 | 现实现（单趟） | 三趟处置 | 结论 |
|---|--------|----------------|----------|------|
| 1 | 匿名源识别 | EXPR_CONSTRUCT TYPE 槽 NULL，克隆期回填 nonamed$N | anon 趟回填后，lifecycle/hoist 全部「TYPE 槽 NULL」判定改「TYPE 槽名字 nonamed$ 前缀」 | 可正交：合成名用户不可书写（check 层 $ 报错），前缀判定不可伪造 |
| 2 | ANON_FIELDS 整槽消费跳过空壳合成 | consumed 标记 → n5 收尾跳过 struct nonamed$N 合成 | anon 趟已合成 → lifecycle 趟消费整槽后**按名删除** PROGRAM 尾部同名空壳 struct | **R1 归因**：lifecycle 须回溯删除 anon 合成物——层职责单向依赖（lifecycle 消费 anon 输出），verify 边界记明 |
| 3 | ANON_FIELDS 资格拒绝内嵌匿名（平凡字段不吃匿名构造源） | TYPE 槽 NULL 拒绝 | 同 #1 改 nonamed$ 前缀拒绝（不处理则 anon 回填后误放行，黑盒 diff） | 可正交 |
| 4 | unwind 统一栈（defer 摘除重发/disposable 登记/块尾与 exit 水位展开） | 遍历期登记 + 同递归展开 | hoist 趟重扫树重建 stack/binds/marks：$defer$N var、disposable var 按 $ 前缀与类型谓词重新发现；lc 趟合成 var（$tmp$init$N/$src$init$N）按树位置自然进入登记序 | 可正交：登记序=语句树序，两趟等价 |
| 5 | dispose/copy/assign 三表合成收尾 | n5 入口收尾追加：disposes（登记序）→ copies → assigns | hoist 趟（末趟）统一收尾：① 自身 unwind/循环降维登记类型；② 树上 callee 以 $dispose$/$copy$/$assign$ 前缀的调用点经实参类型重放（binds+n5_expr_type）重发现；追加序保持 dispose→copy→assign | 可正交：mangle 确定性+类型重放可逆；若改由 lifecycle 追加 copy/assign 会破坏输出序（copy 先于 dispose → 黑盒 diff），故收尾必须独占在末趟 |
| 6 | lc 退化目标位 var 的 unwind 豁免（return 槽 $tmp 所有权随 return 流出不登记） | 构造期显式选择：目标位 var 不 push stack | hoist 趟形态判定：**$ 合成名 var 且名被本函数 return 值槽名字叶引用 → 跳过 unwind 登记**；用户名不豁免（return 引用的用户 var 照常登记并走 $ret 物化） | **R2 归因**：构造期显式语义改为形态重判定，依赖 $ 合成名不可伪造性与 return 值槽名字叶形态；实参中转 $tmp$init$N（不被 return 引用）不被豁免，登记保持 |
| 7 | ret 退化与 $ret 物化顺序 | ret_degenerate 显式跳过物化（钩子调用即物化） | lc 趟先行退化，hoist 趟见 return 值=$ 合成名（经 #6 豁免不在 unwind 栈）→ unwind_return_captures 不命中 → 不物化 | 可正交（依赖 #6 同一规则） |
| 8 | lc 退化内嵌临时提升（构造字段内临时根武装克隆） | lc emit 时 lift_active 武装克隆内联捕获，提升 var 前、析构追加调用后 | lc 趟不再捕获——嵌套临时根留在钩子实参树中，hoist 趟语句槽武装克隆捕获，插入位（var 前/析构后）位置等价 | 可正交 |
| 9 | 循环降维（cond/update 临时根 → for(;;)+gate） | 单趟遍历内自持 | hoist 趟独立自洽（类型重放判定临时根） | 可正交 |
| 10 | #dispose 脱糖（表达式槽替换） | 查 binds（遍历建立的名字→类型栈） | lifecycle 趟自建 binds（形参/var 遍历入栈）：各趟入口重建，binds 不跨趟 | 可正交（服务化后纯函数） |
| 11 | hook 表/类型求值依赖 | n5_env_t 内单趟构建 | T2.3-b 服务下沉（n5_type_*/n5_expr_type/render/mangle/登记表），三趟各自入口重建 | 可正交（设计既定） |

**R1/R2 为不完全正交点归因**：三趟不是独立可重排的组合——anon 的
输出契约被 lifecycle 反向依赖（消费删除），hoist 的登记豁免规则依赖
lifecycle 的退化产物形态。趟序 anon→lifecycle→hoist 是**语义序而
非任意序**，verify 按层挂契约时应分别覆盖：anon 出口「TYPE 槽零 NULL
+ nonamed$ 声明存在」、lifecycle 出口「退化形态幂等 + 空壳回收」、
hoist 出口「unwind 邻接契约 + 三表齐备」。

实现分层（T2.3-b/c 对应）：
- raii_service.c：类型求值（n5_type_eval/n5_expr_type）/文本节点
  构造/render/mangle/hook 扫描/dispose|copy|assign 登记与合成器；
- raii_anon.c：scan_anons + 回填 + struct 合成（自洽）；
- raii_lifecycle.c：lc 六 kind 退化（var/arg/ret/field 四槽）+
  assign 改写 + #dispose 脱糖 + R1 空壳回收；
- raii_hoist.c：lift 家族 + unwind 展开 + 循环降维 + R2 豁免规则 +
  三表收尾。

### 2.8 批0 端到端黑盒基建

**决策**：新建 `tests/test_sema_e2e.cpp` + `tests/sema_e2e.h` 基建，
两条通道：

```c
/* 成功路径：源码字符串进 → 归一化源码字符串出，逐字节断言（稳定契约） */
void e2e_expect_src(golden_env_t *env, const char *src, const char *expect);

/* 失败路径：源码字符串进 → 逐条断言 diag {级别, 文本, 行:列}（亚稳定） */
typedef struct { clux_diag_level_t level; const char *text;
                 int line; int col; } e2e_diag_t;
void e2e_expect_diag(golden_env_t *env, const char *src,
                     const e2e_diag_t *diags, int count);
```

实现路径：源码 → parser → sema 全管线（walk + emit）→ 输出 program
树序列化（复用输出期 unparse 通道）→ 文本比对；diag 从 context 托管
diags 向量逐条断言（clux_diag_get_error 借用 clux_error_t 取位置+消息）。

语料来源：81 处既有 golden/test_error 引用提炼（test_phase_a 35 /
test_sema_check 22 / test_pipeline 10 / test_pass_n5 7 / 其余 7 处），
覆盖面：comptime 折叠、if 剪枝、foreach 展开、装饰器、泛型物化、闭包
退化、defer、RAII 展开、class 变换、out/TDZ、错误诊断全景。批0 产出
为**纯黑盒语料集**——不 import sema 内部头、不引用 pass 名、断言只含
源码文本与 diag。

### 2.9 批1 平移策略

**决策**：8 现行 pass 一对一平移为 8 洋葱层（层体薄壳包裹现有 pass_fn
调用）+ **check1 解放为第 9 层**（从 phase_a 内部调用改为管线层）；
pipeline.c 装配点按四段序 install；runner 侧 absorb 三分支与 arena
链管理删除（pkg 协议接管）；`pipeline_run_upto(last_pass_id)` 表位
截断语义保留至批3（测试侧 golden seam 依赖），实现改为按层名截断的
调试接口 `onion_run_upto(const char *layer_name)`。

**平移等价保持**：

- 层体 before 段调用现行 pass_fn（树变换原实现不动），after 段空——
  before 段递归下行序即现行线性序，快照逐字节等价可保。check1 解放时
  保证调用点位与 phase_a 现调用点等价（固化树产出后、mount 挂载前）。
- per-pass arena 链交替语义内化进各层：重建层自建新 arena + 销毁旧包；
  identity 层新分配并入本层 arena（原 absorb 分支语义，归属内化）。
- 批1 期间层名暂用旧名（check1 等），批3 才改名——改名与机制切换分离，
  每步黑盒零 diff 单独验收。批1 结束即 9 层（8 平移 + typecheck
  解放），批2 拆层到 19 层终态（§2.7.2）。

---

## 3. 数据模型变更

（C 项目，无表结构；以结构体变更表述）

### 3.1 新增结构

#### include/sema/onion.h

| 结构 | 定义 | 所有权要点 |
|------|------|-----------|
| `pkg_t` | `{node_t *ast; arena_t *arena;}` | 按值传递即所有权转移；`PKG_NULL` 表失败；free(in) = 包整体销毁（树随 arena 同灭，禁逐节点销毁） |
| `layer_desc_t` | `{const char *name; layer_kind_t kind; layer_fn fn; verify_fn verify; fixpoint 参数}` | 安装表条目；kind ∈ {SIMPLE, WRAP 合成, FIXPOINT_BEGIN, FIXPOINT_END}；name 为 verify 分派键与诊断指名源 |
| `layer_next_t` | `{const layer_desc_t *layers; int count; int index; pipe_ctx_t *ctx;}` | 栈帧值，层内有效，禁逃逸 |
| `onion_t` | 不透明（layer_desc 动态数组 + allocator） | 挂 sema，随管线销毁 |

### 3.2 修改结构

| 结构 | 原形态 | 新形态 | 说明 |
|------|--------|--------|------|
| `pass_ctx_t` | per-pass 上下文（树+arena+synth_seq） | `pipe_ctx_t` 管线级共享上下文（§2.5 字段清单） | per-pass 三件套职责由 pkg 承载 |
| `g_pipeline[8]` 静态表 | 编译期固定 `{id,name,fn}` | 删除；onion_t 安装期动态构造 | REMOVED 1 落地 |
| `g_pass_verify[]` | 按 pass_id 分派 | `g_layer_verify[]` 按层名字符串分派 | 6.7 契约重述落地 |

---

## 4. 接口设计变更

### 4.1 新增接口（include/sema/onion.h）

```c
/* 引擎生命周期 */
onion_t *onion_create(allocator_t *);
void     onion_destroy(onion_t *);

/* 组合 API（5.18.3） */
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

/* 调试（批1-3 过渡期 golden seam，批3 后评估迁移） */
pkg_t    onion_run_upto(onion_t *, pipe_ctx_t *, pkg_t in, const char *layer_name);
```

**层签名**：

```c
typedef pkg_t (*layer_fn)(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next);
typedef pkg_t (*layer_hook_t)(pipe_ctx_t *, pkg_t);   /* wrap 的 before/after */
typedef bool  (*converge_fn)(pipe_ctx_t *);           /* fixpoint 收敛谓词 */
```

### 4.2 修改接口

| 接口 | 变更 | 说明 |
|------|------|------|
| `sema_walk / sema_emit` | 内部重接线 onion_run；签名不变 | 门面零破坏 |
| `pass_verify(out)` → `layer_verify(name, out)` | 分派键 pass_id → 层名 | verify.c 表改造 |
| `pipeline_run_upto(last_pass_id)` → `onion_run_upto(layer_name)` | 表位 → 点名 | 批3 后产品头文件零残留评估 |

---

## 5. 流程设计

### 5.1 洋葱一次运行（成功路径）

```mermaid
sequenceDiagram
    participant S as sema_walk
    participant O as onion_run
    participant L1 as desugar 层
    participant L2 as closure 层
    participant LN as output 末层

    S->>O: in_pkg(parser 产树)
    O->>L1: in_pkg（游标 index=0）
    L1->>L1: before 变换（原位/重建）
    L1->>L2: onion_call_next(mid_pkg)
    L2->>L2: before 变换
    L2->>LN: onion_call_next(mid_pkg)
    LN->>LN: verify(自己层名) + id 消解+纯克隆
    LN-->>L2: out_pkg
    L2-->>L1: out_pkg（after 段空）
    L1-->>O: out_pkg
    O-->>S: out_pkg（arena 挂 final_arena_slot）
```

**嵌套深度 = 安装层数**，每层一帧，无额外堆分配；before 段递归下行、
after 段逆序回栈（5.18.2 规则 4 执行序等价）。

### 5.2 失败 unwind

任一层返回 `PKG_NULL` 或 verify 违约：该层先销毁自己持有的 pkg，立即
返回 PKG_NULL；外层收到 PKG_NULL：销毁自己持有 pkg → 直传失败（跳过
next 与 after 的变换体）→ 逐层出栈。首个失败层已报错的不再级联补报
（诊断只含首个失败层语义信息）。onion_run 收到 PKG_NULL 后中止并向上
返回失败，下游段（检查期/输出期）不执行（5.10 规则 5' 保持）；fixpoint
段内失败同样出段中止，轮计数不重置。

```mermaid
flowchart TD
    A[层返回 PKG_NULL / verify 违约] --> B[本层销毁持有 pkg]
    B --> C[返回 PKG_NULL 至外层]
    C --> D{外层有 pkg?}
    D -->|是| E[销毁后直传 PKG_NULL<br/>跳过 next/after]
    D -->|链首| F[onion_run 失败返回<br/>has_error = true]
    E --> C
```

### 5.3 批次落地流程

| 批次 | 内容 | 验收 |
|------|------|------|
| 批0 | e2e 基建 + 语料集（§2.8） | 黑盒基线全绿（此为后续批次开工前置） |
| 批1 | onion.c 引擎 + 8 pass 平移 + typecheck 解放（8→9 层）+ absorb/arena链删除 + pipe_ctx 显式化 | 黑盒较批0 零 diff；全量绿 + ASAN |
| 批2 | §2.7.2 拆层落地（9→19 层：semantic 组 fixpoint 段 + 6 线性层、raii 组 3 层；typecheck/flowcheck 拆文件） | 黑盒较批1 零 diff；全量绿 + ASAN |
| 批3 | 命名映射迁移（§2.6 十九层名）+ run_upto 评估迁移 + 白盒 golden 归因收口 + 全文档同步 | git grep 旧名零残留；黑盒较批2 零 diff |

批0 语料提炼顺序：先成功路径（81 处 golden 中可端到端化者），再失败
路径（test_error 系 diag 断言）；语料不足的语义角落（如内部 id 协议纯
中间态）不强凑黑盒——白盒 per-pass golden 在批1-2 期间作为过程验证保持。

---

## 6. 风险与缓解

| 风险 | 可能性 | 影响 | 缓解措施 |
|------|--------|------|----------|
| 批1 平移期 identity 层分配归属内化引入悬空/泄漏（absorb 语义重写） | 中 | 高 | 原位修改新用例三形态（do_nothing/原位/rebuild）各配 ASAN 专项；WSL ASAN 每步收尾必跑 |
| 嵌套调用链语义期栈深（fixpoint 段 × 层数） | 低 | 中 | 深度=安装层数+fixpoint 轮数的栈帧量，实测树深远小于 AST 递归深度；极端用例冒烟 |
| verify 按层名分派漏挂（层名拼写漂移） | 中 | 中 | layer_desc 的 name 与契约表键同源编译期字符串；verify 缺失时快速失败（缺契约=违约） |
| 黑盒语料覆盖不足致重组期真回归漏网 | 中 | 高 | 批0 语料从 81 处既有断言全量提炼 + conformance 套件双保险；批2 各拆层切面补专项语料 |
| 批2 安装游标交织拆层破坏物化收敛语义 | 中 | 高 | 游标升 ctx 显式字段；instantiate 唯一置收敛信号；批2 每层切面带 golden 对照（§2.7.3） |
| n5 单趟拆三趟后 scan 重复引入形态漂移 | 中 | 中 | 每层独立 scan 后 verify 边界收口；黑盒 zero-diff 验收绑定 |
| 白盒 golden 81 处引用在批3 改名期大面积改写引入误删 | 中 | 中 | 逐条归因记录（delta-spec 5.13 规则 1'）；删改与黑盒零 diff 验收绑定 |

---

## 7. 待解决问题

- [x] ~~semantic 组拆层切面~~ 已定稿（§2.6/§2.7.2：fixpoint 段
  install+instantiate + comptime/decorate/classext/classhook/classflat/
  solidify 六线性层 + typecheck 独立层，2026-12-09 代码审计）
- [x] ~~raii 组拆层切面~~ 已定稿（§2.7.2：anon/lifecycle/hoist 三趟
  线性层；类型求值服务下沉共享函数；n5 临时提升定名 hoist 避与 lift
  撞名，2026-12-09）
- [x] ~~onion_run_upto 测试侧迁移评估~~ 已收口（T3.2/#478，
  2026-12-10）：测试**直调** onion_run_upto 不可行——19 层装配 +
  fixpoint 段 + 入口承载 arena + final_arena 收尾是 pipeline_onion_run
  私有状态机，测试侧双份装配会与产品入口漂移且拒绝其私有契约。裁决
  **golden seam 收编**：pipeline_onion_run 从 static 升格导出、签名
  表位→层名（last_layer 为 g_pipeline 层名，NULL = 全量走 onion_run、
  点名走 onion_run_upto；未知名装配前对层表校验拒绝，诊断
  "unknown pipeline layer %s"，不消耗树），声明落 sema_internal.h
  （不对外安装；该声明是头内唯一被 C++ 直调的符号，符号级条件
  extern "C"）。测试面 209 处迁移（golden_pass 136 + 直调 73：表位
  int → 层名字符串，Python 字符串/注释感知扫描器一次落盘）；表位族
  pipeline_run_upto/pass_count/pass_name 自产品头 pipeline.h 删除，
  产品头零残留达成（delta-spec REMOVED #1 归档）。验收：3299 绿 +
  黑盒 4 判据文件零 diff。
- [x] ~~pipe_ctx_t 最终字段清单~~ 已核对（T1.2/#466 逐项以实码为准
  勘正 §2.5：type_results=vec_t*/fixpoint 值字段/dfa 三件组/
  fixpoint_pending 无持久位（materialize 出参）/round+install_cursor
  在 phase_a 局部；类型已定稿 pass_ctx.h，数据搬家随 T1.3/T2.0/T2.1/
  T2.5 逐任务，2026-12-09）
- [x] ~~raii 组三层的趟序依赖复核~~ 已收口（§2.7.4 复核表 11 项：
  可正交 + R1 空壳回溯删除/R2 return 引用豁免两项归因，趟序为语义
  序，2026-12-09 T2.3-a）

---

## 合并检查清单

- [x] 数据模型变更（pkg_t/layer_desc_t/pipe_ctx_t）合并至 DESIGN.md 第 3 节
- [x] 接口设计变更（onion.h API）合并至 DESIGN.md 第 4 节
- [x] 流程设计（洋葱执行/unwind/批次）合并至 DESIGN.md 第 5 节
- [x] 命名映射表（§2.6 十九层）与拆层方案（§2.7 审计+终态+风险）合并至
      DESIGN.md §2.5 sema 模块
- [x] 全量合并与 SDD 收口在批3 文档同步批执行（批0-3 收尾基线 3260 绿 +
  ASAN 零泄漏起步）

## 约束

- 设计与 DESIGN.md 架构风格一致（C11 不透明类型、统一内存通道、快速失败）
- 每个决策附理由与方案对比
- 与 delta-spec.md 12 条规则一一可追溯（pkg 协议 ↔ 5.18.1；栈游标/ctx/
  verify ↔ 5.18.2；组合 API ↔ 5.18.3；黑盒 ↔ 5.18.4；命名 ↔ 5.18.5）

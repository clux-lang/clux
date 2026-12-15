# US202612150001 任务清单

> 本文档作为 AI Agent（CodeAgent / Cursor）的输入，拆解为可执行的开发任务。
> 每个任务具体到文件/模块级别。
>
> 业务规则参考：`delta-spec.md`（新 §5.17 十四条规则、REMOVED R1~R5、§5.14/§5.16.5/§6.8）
> 技术设计参考：`delta-design.md`（§2 七项决策 / §5 流程图 / §2.6 二次+补充裁决）
> 改写对象基线：US202612080001 批 A~E 落地产物（CLUX_TYPE_OUT kind、#out 内建、
> 兼容四向表、双轨签名清除、擦除趟）——本 story 的改写对象清单（不依赖其存活）
> 硬约束：运行期零变化（exec 引擎零感知）；编译期标注擦除（检查后产物零 out 残留）；
> 判等对 out 严格 / 兼容仅 `*out T extends *T` 单向门；位置判定 O(1) 不引入别名分析；
> 每任务独立可验证；新诊断文案一律英文。

---

## M1：类型层 qualifier 化 + parser/check 切换（F-01~F-07，硬切批）

- [x] **M1-1 类型层：OUT 包装 kind 删除 + qualifier 正交字段（F-01；design 决策 2.1/2.2）**
  - `include/engine/interface.h`：删除 `CLUX_TYPE_OUT` 枚举（序号回收按编译期处理，
    需 grep 全部消费点零残留）
  - `src/engine/out.c` + `include/engine/out.h`：整体删除（包装 kind 的
    intern/unwrap/vtable 静态委托全套）；out 语义迁移目标——`type_t` 增设
    **qualifier 正交字段**（与 const/volatile/ownership 同层，编码形态按现有
    qualifier 布局定夺：位标志 vs 独立 bool，design §7 待解决问题 1，起手定夺）
  - `src/engine/type.c`：判等对 out 严格参与比较（`*out i32` ≠ `*i32`）；
    clone 携带 out 传播；derive_trivial 适配（qualifier 字段透传，无包装层）
  - 类型 name 文本：`*out T` = 指针 kind + 目标带 out 限定符的既有命名通道
    （`*out i32`），`out T` 值文本在局部 var 声明位产出；unparse 文本同步
  - `src/sema/typecheck*.c`（check-1 兼容运算，US202612090001 洋葱重组后
    typecheck 组实现文件）：四向表（降级/重写/单向吸收/双向拒绝）整体删除，
    收口为单一 `*out T extends *T` 单向门；递归点单向门 + unwrap 比较维持
    （防复合递归泄漏先例）；重写门收窄为「隐式 TDZ `*T → *out T` 实参位
    改写门」（M2-1 落地，本任务先删旧通道）
  - 验收：qualifier 字段构造/判等/clone 单测；`*out T` extends `*T` 正例 +
    `*T` → `*out T` 拒绝负例；grep `CLUX_TYPE_OUT`/`clux_type_is_out`/
    `clux_type_get_out_base` 零残留；全量测试零回归
- [x] **M1-2 parser 面：两位置白名单 + 旧语法硬切删除（F-02/F-03/F-04/F-06 前半；spec §5.14/规则 3）**
  - `src/parser/`（lexer 关键字表维持 out；解析路径收窄）：
    - 合法两位置：局部 var 声明类型位 `var x: out T = undefined;`（必须显式
      `= undefined`）+ 指针中缀修饰符槽 `*out T`（与 `*const`/`*volatile`
      同槽——访问契约三元组维持）
    - **删除**：形参直接 `out <type>` 解析路径（REMOVED R4）、`out *T`
      整体级指针形态（REMOVED R1）、`out out T` 叠加、`var x: T;`
      无初始化器解析路径（REMOVED R5，unparse/roundtrip 同步收窄；
      never defined 检查对 var 随之消亡，func 保留）
    - **删除**：`#out` 内建（lexer `#out`、parser builtin 分支、unparse
      `#out(a)` 形态，REMOVED R3）
  - 无初始化器引导诊断：`var a: T;` → 英文文案引导用 `= undefined` 或
    `= out`（spec §5.14 验收条件）
  - 位置违约报错在本任务只做 parser 可判的早期形态（容器元素位等）；
    别名洗白拒绝在 M1-3 检查层（判决看 type 对象，不看词法）
  - `syntaxes/clux.tmLanguage.json`（vscode 仓库）：out pattern 维持修饰符
    家族；`#out` 内建 pattern 删除；highlight-check 断言同步
  - 验收：两位置解析正例 + 删除形态负例（报错文案断言）；
    round-trip golden 新形态断言；旧形态用例清除清单化（F-14 前半：
    三形态/`#out`/形参 out/无初始化器系用例删除或改写，逐例归因）
- [x] **M1-3 check-1 位置门禁：type 对象结构判定（F-02/F-07；design 决策 2.3；spec 规则 3/4）**
  - `src/sema/typecheck*.c`（类型解析完成后检查点）：
    - 位置白名单结构判定：解析后 type 对象含 out 限定符时，合法位置仅
      局部 var 声明 + 形参类型（指针间接位）；其余位置（形参直接位/
      字段位/返回值位/闭包捕获/容器元素位）拒绝
    - **别名洗白拒绝**：`type P = *out i32; var b: P = ...;` ——使用点解析
      到 type 对象后结构判定（resolve 后 ≡ `*out i32` → 非形参位拒绝）；
      别名定义本身合法
    - **局部 out 指针拒绝**：`var b: *out i32 = ...;` 非参数场景一律拒绝；
      表达式中间态 `a.data.& : *out i32` 合法但只能流向 out 形参（实参位），
      落地绑定到存储位置即拒绝
    - 诊断文案（spec §5.17.3 场景 4/5）：`'*out T' is only allowed as a
      function parameter type (alias does not bypass: resolved type is *out T)`
      / `out is not allowed in this position`
  - 验收：spec 规则 3 四组验收条件全落（合法两位置/形参直接 out 拒/
    字段/返回值/闭包拒/别名洗白拒）；规则 4 验收两条件
    （局部定义拒、中间态流向形参合法）
- [x] **M1-4 qualifier 传播：field 槽位委托同款（F-05；design 决策 2.4；spec 规则 5）**
  - `src/engine/type.c`（成员访问类型演算）+ `src/sema/typecheck*.c`：
    base 类型带 out 限定符时沿成员访问递归传导——`t: out T ⟹ t.a: out i32
    ⟹ t.a.&: *out i32`（嵌套 `t.a.b` 同理）；机制复用 const vtable field
    槽位委托先例（const receiver member access 缺口先例同通道）
  - 传播**不放松读检查**：读未初始化字段仍报 TDZ 错（两轴正交——
    out 传播是静态契约传导，TDZ 读检查独立生效）
  - 验收：`t.a.&` 推断为 `*out <字段类型>` 正例；`t.a` 字段 TDZ 未消解
    被读 → 编译错误（传播不放行读）
- [x] **M1-5 M1 收口：旧用例清除复验 + 全量绿（F-14 前半收口）**
  - M1-2 的旧用例清除清单复验（三形态/`#out`/形参 out/无初始化器 grep 零残留）
  - 新门禁用例（别名洗白拒绝/局部 out 指针拒绝/两位置合法）全绿
  - 验收：全量 gtest 绿（基线随 M1-2 清除后重定）；无初始化器删除对
    单遍定型/闭包前向声明语义的回归用例（spec §5.14 规则 2 验收：
    闭包 `var f: func |g|(): i32 = undefined;` / 指针模式
    `var b: i32 = undefined; var a = b.&; b = 1;` → 通过）

## M2：TDZ 消解 + 生命周期 + 擦除（F-08~F-12）

- [x] **M2-1 TDZ 四通道 + 签名清除单通道 + 两级粒度委托（F-08；design 决策 2.5；spec 规则 6/9）**
  - `src/sema/flowcheck*.c`（check-2 帧内 DFA）+ `src/sema/typecheck*.c`
    （实参演算点，双层落点沿批 C-3 先例：置位在实参 walk/演算前）：
    - 四通道消解收口：①逐字段赋值（field_tdz 逐位清）②整体赋值（全位清）
      ③拷贝构造 ④指针委托 out 参数（签名清除）；field_tdz 位图通道改写
      （OUT 包装 kind 消亡后的字段全集起底）
    - **委托两级粒度**：整体委托 `f(x.&)` 清 x 整体 TDZ；字段级委托
      `f(x.data.&)` 只清 `x.data` 的 field_tdz 位（粒度跟委托目标走，
      可定位子目标自然递归）
    - **单通道 `x.&`**：取地址 = TDZ 豁免（`.&` 不算 DFA 读消费）；
      隐式 TDZ 改写门——隐式 TDZ 变量的 `*T` 地址（`var a: T = undefined;
      a.data.&`）实参位经 `*T → *out T` 改写门放行并按签名清除；
      改写点落 check-1 实参演算还是 check-2 签名交验与现有实现位对齐
      （design §7 待解决问题 2，任务内定夺）
    - 签名清除维持「只看签名、零跨函数分析、调用返回无条件清除」
  - 验收：spec 规则 6 两验收（字段级委托只清目标位、整体委托消解整体）+
    规则 9 验收前两条（隐式 TDZ `f(x.&)` 返回后读合法等）
- [x] **M2-2 must-init 全路径 + out_pending 改写 + 局部 TDZ 逃逸门（F-09/F-10 逃逸门；spec 规则 7/8/9）**
  - `src/sema/flowcheck*.c`：
    - out_pending 按 qualifier 模型改写：`*out` 形参入帧 assigned=0；
      履行封闭集合（`p.* = v` / 转传 `*out` 形参）维持；all-paths 语义
      （if/else 双分支都算、循环体不算、do-while 首轮算）
    - **显式 out 与隐式 TDZ 不等价**：隐式离场免检；显式
      `var x: out T = undefined;` 离场未初始化拒绝（must-init 诊断，
      spec 场景 1 文案）
    - 写前禁读维持（`p.*` 履行前读 → `cannot read out target before
      initialization`）
    - **局部 TDZ 逃逸门（2026-12-15 二次+补充裁决）**：`*T` 形参契约 =
      非 TDZ 值地址——任意局部 TDZ 源（undefined 变量/复合未消解字段/
      构造钩子内局部 TDZ 的 self）传 `*T` → 拒绝
      （`cannot pass address of uninitialized value to *T parameter
      (expected *out T)`，变量名插值沿批 C-2 勘误②先例）；`*out T` 形参 =
      TDZ 或非 TDZ（接收即整体视为 TDZ 传入、义务转移，接收方帧
      assigned=0 起步）；检查落 flowcheck 签名交验通道（pc_out_call_guard
      后继位，零新增状态机）
    - 局部 TDZ 不允许 return：走既有 TDZ 读检查天然拦截（零新检查），
      测试固化（`var x: T = undefined; return x;` → 编译错误）
  - 验收：spec 规则 7 三验收 + 规则 8 三验收 + 规则 9 逃逸门四验收
- [x] **M2-3 生命周期合成体：签名统一 + TDZ 整体赋值=构造语义（F-10；design 决策 2.6；spec 规则 11/§5.16.5）**
  - `src/sema/`（N5 合成 + 钩子门禁）：
    - 合成体签名：`$init$`/`$copy$`/`$copy$<dst>$<src>` 目标签名 `*out T`；
      `$assign$`/`$dispose$` 首参保持 `*T`；`$tmp$` 退化 var 类型保持 T
    - 构造钩子 self 门禁硬切：`__init__`/`__init_copy__` self 从 `out *T`
      强制改为 `*out T`（源级 `*T` self 拒绝、迁移引导文案；#419 单提交
      模式——门禁与测试面互锁同批）；`__assign__`/`__dispose__` 保持 `*T`
    - **TDZ 整体赋值 = 构造语义（不设禁令）**：赋值目标处于 TDZ 时 `=` 派发
      `__init_copy__`（构造出生，不进 `$assign$`）；目标离开 TDZ（字段全
      赋值/整体消解）后派发 `$assign$`；`__init_copy__` 内递归自陷放行
      （用户责任，无禁令检查）
    - **②③交互（四次裁决）**：整体派发判定看**整体 TDZ 状态**——`*out T`
      接收即整体 TDZ，部分字段赋值（`self.a = 123`）只清 field_tdz 位、
      不把整体带出 TDZ，其后 `self.* = another.*` 仍派发 `__init_copy__`
      （flowcheck 整体派发按「field_tdz 全位清零/整体消解」判离场）
    - 按名前缀豁免表保持删除态：lifecycle 退化形由类型驱动放行
      （callee 签名首参 `*out T` 时检查器实参演算前置位）
  - 验收：spec 规则 11 四验收全落（含 `self.a = 123; self.* = another.*;`
      → 仍派发 `__init_copy__`）；golden 断言派发目标（构造 vs 赋值）；
      与 n5_assign_rewrite/批 C-4 交互回归用例（design §6 风险表）
- [x] **M2-4 out const 时序门 + erase 趟适配（F-11/F-12；design 决策 2.7；spec 规则 12/14）**
  - `src/sema/flowcheck*.c`：out const 时序门按 qualifier 模型适配
    （`*out const T` 首赋值即锁定，再赋值报
    `cannot assign to const target after initialization`；行为不回退）
  - `src/sema/erase_out.c`（表位 18，US202612090001 重组后层表对齐）：
    擦除对象从「OUT 包装节点 + `#out(a)` → `a.&` 改写」改为「out qualifier
    标注清位」；`#out` 语法节点已随 M1-2 消失（无映射）；verify 契约：
    检查完成后产物（类型表回填/签名/输出期类型）零 out 残留
    （§6.7 检查期边界之后加验）
  - 验收：spec 规则 12 验收（`p.* = 1` 合法 + 再赋值拒）+ 规则 14 验收
    （擦除后输出期类型文本与无标注版本一致）；erase_out 既有测试套适配
    后全绿
- [x] **M2-5 新用例补齐 + M2 收口（F-14 后半）**
  - 新用例全清单：qualifier 传播 / 委托两级粒度 / 别名洗白拒绝 /
    局部 out 指针拒绝 / TDZ 整体赋值派发 `__init_copy__`（含部分字段
    赋值变体）/ 局部 TDZ 逃逸门（undefined 变量/未消解字段/构造钩子
    self 三源）/ return 拒绝 / 显式 out vs 隐式 TDZ 离场分野
  - 验收：全量 gtest 绿 + WSL ASAN 零泄漏 + e2e 黑盒零 diff；
    delta-spec §5.17 验收条件全映射复核（一正一负）
  - 实现补缺（2026-12-15）：规则10 降级门在 check 侧落地——
    typecheck_call.c 新增 `check_out_downgrade_ok`（*out T 实参传
    *T 形参放行，base 严格判等窄门，不泛化 extends），接入
    check_call_value/check_member_call_value/check_magic_call_value
    三处实参交验；新用例 5 条（构造钩子 self 三源逃逸门正负 +
    整体/字段两种消解后降级 + base 失配窄门负例），全量 3404 绿、
    WSL ASAN 零泄漏、e2e 黑盒 4/4 PASS

## M3：收口（F-13~F-15）

- [x] **M3-1 drop 留口核查（F-13；spec 规则 13）**
  - DFA/析构插入实现核查：undefined 变量不析构（DFA 从未初始化→跳过）、
    显式 out 完全初始化后正常析构、跳过分支结构不硬编码「一次性」假设
    （「析构后重入 TDZ（非 out）」保持结构可行性）；只核查+测试固化，不实现 drop
  - 验收：spec 规则 13 两验收（ASAN 无泄漏、无对未初始化值的 dispose 调用；
    显式 out 初始化后析构执行）
  - **实现记录（2026-12-15）**：核查实证三缺口——① hoist(14) 合成的块尾
    dispose 调用被 M2-2 逃逸门误判 TDZ 逃逸（undefined 初始化变量直接不可
    编译）；② 即便豁免诊断，产物仍对从未初始化值执行 dispose；③ 层序上
    hoist 早于 flowcheck 无法消费 DFA 结果。修正：flowcheck(15) 生产
    dead 表 → erase_out(16) 剪除——
    a) flowcheck_bind_t 新增单调 `ever` 位（snapshot/restore/merge 不触碰，
       9 处 assigned 置位点同步置位）：离场点 `!assigned && !ever` ⟺
       全路径从未初始化；maybe-assigned（assigned=0 且 ever=1）保留 dispose
       （drop 留口政策：任一路径赋过即析构，跳过分支的运行期风险由语言
       文档化，留待 drop 落地时消解）；
    b) call_guard dispose 调用判别双通道（`$dispose$` 文本前缀 + fixpoint
       key 尾段 `__dispose__`，覆盖有/无钩子两合成形态）：逃逸门豁免
       （`!assign_fixup && !dispose_call`）+ 目标 never-assigned 时 CALL
       节点入 sema 级 dead_disposes 表（sema_create/destroy/轮入口
       sema_clear_type_results 三处生命周期，沿 out_gate_nodes 模式防
       节点指针地址复用假命中）；
    c) erase_out 克隆 STMT_BLOCK 时按 dead 表剪除对应 STMT_EXPR（指针
       比对，语句列表位置无关语义，剪除安全）。
  - 核查③结论：dispose 发射为栈序+逆序 unwind，无「一次性」假设；析构后
    重入 TDZ 再离场仍会再插 dispose，drop 结构可行性成立。
  - 测试固化：test_erase_out.cpp 三用例经擦除趟出口 unparse 断言——
    DeadDisposeOfNeverAssignedIsPruned（验收①：产物无 `$dispose$D(x.&)`
    调用形；N5 合成包装定义不随剪除，断言按调用形非裸子串）/
    InitializedVarKeepsDispose（验收②）/BranchAssignedVarKeepsDispose
    （ever 单调位分野固化）；CLI 黑盒冒烟 m31a/m31b/m31c（C 产物调用
    有无双向核实）；全量 3407 绿 + WSL e2e 4/4 + WSL ASAN 零泄漏。
- [x] **M3-2 conformance 逐例归因（F-14 收口面）**
  - conformance 语料中旧形态（三形态/`#out`/形参 out/无初始化器）逐例
    归因改写；产出归因清单（design §7 待解决问题 3）
  - 验收：conformance 全绿
  - **归因清单（2026-12-15 收口，design §7 待解决问题 3 交付）**：
    旧形态改写实际发生在 M1-2 硬切批（commit 64ed981），语料级改写面
    经 M3-2 复核确认共 5 处，其余旧形态（`#out` 内建调用、形参直接
    `out <type>`、无初始化器 `var x: T;`、`out out T`）在 conformance
    语料中从未出现，零改写归因：
    | # | 文件:行 | 旧形态 | 新形态 | 归因 |
    |---|---------|--------|--------|------|
    | 1 | 03-declarations.cx:31 | `__init__(self: out *Counter, ...)` | `__init__(self: *out Counter, ...)` | REMOVED R1 整体级 `out *T` → 指针中缀修饰符槽 `*out T`（构造钩子 self 新签名为 M2-3 门禁硬切面） |
    | 2 | 03-magic.cx:203 | `__init__(self: out *Counter, ...)` | `__init__(self: *out Counter, ...)` | 同 #1 |
    | 3 | 03-magic.cx:330 | `__init__(self: out *Mover, ...)` | `__init__(self: *out Mover, ...)` | 同 #1 |
    | 4 | 03-magic.cx:335 | `__init_copy__(self: out *Mover, ...)` | `__init_copy__(self: *out Mover, ...)` | 同 #1（__init_copy__ 目标签名随合成体签名统一） |
    | 5 | 03-magic.cx:395 | `__init__(self: out *PtrHold, ...)` | `__init__(self: *out PtrHold, ...)` | 同 #1 |
    - 零残留复核：`#out` / `out \*`（整体级）/ 形参直接位 `out <type>` /
      无初始化器 `var x: T;` 四类 pattern 全语料 grep 零命中；
      `= undefined` 初始化器唯一命中（01-lexical.cx:104）已是新合法形态
    - 门禁验证：CbeConformanceGate.ParseAndPipelineClean PASS（parse +
      pipeline 零错误；cbe 段 06-generics/09-metadata 两缓议面命中
      预期诊断，与 out 无关，维持 #518/#519 立项态）；08-modules/lib
      依赖模块同步零残留
- [x] **M3-3 文档链同步（F-15）**
  - `docs/` 白皮书：out/TDZ/生命周期钩子章节按两轴正交改述
    （02-types 修饰符家族、03-declarations 钩子签名 `*out T` + var
    undefined 迁移、05-expressions 删 `#out` 条目）
  - `codespec/specs/spec.md` + `design.md`：delta-spec/delta-design 合并
    全量（§5.17 整章替换、§5.14/§5.16.5/§6.8、术语表；design §4.7 整章、
    §2.5.2 表位 18、§3.2 type_t/pc_bind 行、M1~M3 批次序替换批 A~E）
  - vscode 插件文档/关键字表面终验（`#out` 零残留）
  - 验收：SDD 五文档链 validation 通过；grep `#out`/`CLUX_TYPE_OUT`/
    `out \*`（整体级形态）全仓零残留
  - **实现记录（2026-12-15 收口）**：
    - **spec.md 合并**（delta 合并检查清单全落地）：术语表（增 out 限定符
      条目；改 TDZ/must-init/时序门/签名清除；删字段级 TDZ 指针、`#out`
      内建条目）→ §5.14 规则 2「var 定义形态统一」（无初始化器语法删除
      /never defined 对 var 消亡/TDZ 边界）+ 规则 5（闭包前向声明
      `= undefined` 迁移）+ 5.14.2 场景 2/3 触发条件同步 → §5.16.5 条款 8
      （构造钩子 self `*out T` + TDZ 整体赋值=构造语义派发 `__init_copy__`）
      + 条款 9（raii 产物 `*out T` 统一）→ §5.17 整章替换（十四规则 +
      5.17.2 两 mermaid 图 + 5.17.3 八异常场景）→ §5.2 DFA 概览行 + §6.2
      类型系统约束表 + §6.7 erase_out 行 + §6.8 全文替换（qualifier 正交
      字段六条）。修复中定位两处隐藏残留（§5.2「never defined」行、
      §6.2「out 修饰维度」行）。
    - **design.md 合并**：§2.5.2 表位 18（OUT 标注擦除 → out qualifier
      标注擦除）→ §3.2 type_t 行（CLUX_TYPE_OUT 包装 kind → is_out
      qualifier 正交字段）+ pc_bind 行（TDZ 动态轴/out 静态契约分轴
      表述）→ §4.7 整章重写（七项决策含 M1-1/M2-1 定夺注记 + 4.7.2
      sequenceDiagram + 4.7.3 TDZ 四通道 stateDiagram + M1~M3 里程碑序
      替换批 A~E）。
    - **docs/sema-design.md**：层表 18 行 + erase_out 层描述
      （US202612080001 → US202612150001，qualifier 位清零口径）+ verify
      表行 + 文件清单行四处同步。
    - **whitepaper 三文件**：02-types §2.3 修饰符示例 + §2.14 整节重写
      （两轴正交/两合法位置/传播/单向门/封闭位置集/qualifier 擦除）；
      03-declarations 钩子签名 `out *T` → `*out T` 全量（含 Fatal[T]
      泛型示例）；05-expressions §5.15 删 `#out(x)` 条目与说明。
    - **vscode 终验**：本仓无 TextMate/插件资产（插件在外部仓库）；
      全仓 grep `#out`/`CLUX_TYPE_OUT` 残留全部为墓碑注释/残留断言
      （描述删除事件的合法注记），`out \*` 整体级形态在 spec/design/
      whitepaper/sema-design 文档面零残留；src 内命中均为 R3 范围
      排除的注释文本。
    - 验收：grep 终验通过；validation 待走 sdd-validation 技能
      （五文档链一致性验证，story 收口最后一步）。

---

## 任务依赖关系

```text
M1-1（类型层硬切）→ M1-2（parser 硬切）→ M1-3（位置门禁）→ M1-4（传播）→ M1-5（M1 收口）
    ↓
M2-1（四通道+签名清除）→ M2-2（must-init+逃逸门）→ M2-3（合成体+构造语义派发）→ M2-4（时序门+erase）→ M2-5（M2 收口）
    ↓
M3-1（drop 留口核查）→ M3-2（conformance 归因）→ M3-3（文档链同步）
```

- M1-1/M1-2 破坏性硬切先行（proposal：编译器一次性切换，无兼容期）；
  包装 kind 与旧语法删除后旧用例即红，M1-2 内同批清除（先开发后分析
  失败用例纪律——预期失败清单化再逐例归因）
- M2-3 self 门禁硬切与 golden/测试面改写同批不可拆（#419 模式）
- M2-1/M2-2 的双层落点（typecheck + flowcheck）沿批 C-3 勘误①先例

## 回滚方案

- M1-1/M1-2：硬切批（包装 kind/旧语法删除 + 用例清除互锁），revert 需
  连同用例清除一起回滚
- M1-3/M1-4：增量（新门禁/传播通道），单任务 revert 即回滚
- M2-1~M2-4：增量改写（DFA 通道按 qualifier 模型重铺），逐批可 revert；
  M2-3 门禁+测试面互锁批除外
- M3：纯核查/文档，无回滚风险

## 验证方法

- 每任务：`cmake --build build --target clux_test && ./build/clux_test`
  （基线 3391 绿起步；M1-2 用例清除后基线重定，零回归收口）
- M2-5/M3 收口：WSL ASAN
  `ASAN_OPTIONS=external_symbolizer_path=/usr/bin/addr2line:detect_leaks=1 ./build-asan/clux_test`
  零泄漏；e2e 黑盒零 diff
- delta-spec §5.17 验收条件全映射：规则 1/2 随 M1-1/M1-2；规则 3/4 随
  M1-3；规则 5 随 M1-4；规则 6/9 随 M2-1；规则 7/8 随 M2-2；规则 11 随
  M2-3；规则 10 随 M1-1/M2-1；规则 12/14 随 M2-4；规则 13 随 M3-1；
  §5.14 随 M1-2/M1-5；§5.16.5 随 M2-3

## AI Agent 执行指引

1. **按顺序执行**：M1→M2→M3 严格串行；里程碑内按任务序
2. **参考文档**：业务规则 `delta-spec.md`；技术设计 `delta-design.md`；
   全量 `codespec/specs/spec.md`/`design.md`；改写基线 US202612080001
   tasks.md 收口记录（落点勘误承接：诊断双层落点/varname 插值/$callee
   形态）
3. **代码规范**：项目现有风格；新诊断文案一律英文；测试临时文件落
   `build/tmp`；golden 断言 roundtrip=false 纪律
4. **测试覆盖**：14 条规则验收条件全映射（见验证方法），每验收条件
   至少一正一负
5. **提交粒度**：每任务一次提交（M1-2 硬切含用例清除、M2-3 门禁+测试
   面单提交）；提交身份 aserjoker；提交须用户授权

## 约束

- 运行期零变化（exec 引擎零感知）是硬约束
- 编译期标注擦除是硬约束：out qualifier 仅 typecheck/flowcheck 检查期
  存活，DFA 结束后清位，检查后产物零 out 残留
- 判等对 out 严格 / 兼容仅 `*out T extends *T` 单向门（防递归泄漏）
- 位置判定 O(1)：不引入别名分析（`*out T` 仅形参合法从根上消除）
- 局部 TDZ 逃逸门三条外在表现零新增状态机（return 走既有 TDZ 读检查；
  整体 TDZ 接收；派发按目标当前 TDZ 状态）
- M1-2/M2-3 硬切批与测试面改写不可拆分

# US202612080001 任务清单

> 本文档作为 AI Agent（CodeAgent / Cursor）的输入，拆解为可执行的开发任务。
> 每个任务具体到文件/模块级别。
>
> 业务规则参考：`delta-spec.md`（§5.17 规则 1-12）
> 技术设计参考：`delta-design.md`（§2 六项决策 / §5.2 切换批次序）
> 硬约束：运行期零变化（exec/VM 零感知）；编译期标注擦除（检查后产物零 OUT/零 #out 残留）；判等严格/兼容单向；每批独立可验证；特判删除必须最后。

---

## 批A：类型层 OUT kind + 判等

- [x] **A-1 kind 追加与 vtable**（已收口：3201 绿 = 基线 3198 + 新增 3 测试）
  - `include/engine/interface.h`：枚举尾部追加 `CLUX_TYPE_OUT`（不打断既有序号，注释注明三形态与位置决定通道）✅
  - `src/engine/type.c`（包装 kind 注册处）：vtable 槽位——判等严格递归（child equal，OUT(T) ≠ T）、clone/assign 透明包装、size/align 透传 wrapped ✅
  - 验收：OUT 包装构造/判等/clone/size 单测全绿；既有 3198 用例零回归（新 kind 不进任何既有分派路径）✅
- [x] **A-2 内部 API + unparse 文本**
  - 落地为独立 `src/engine/out.c` + `include/engine/out.h`（不并入 qualifier 通道——unwrap/is_const 不穿透 OUT，判等严格边界不稀释；delta-design §4.1 的 `sema_type_register` 通道名勘误：实际构造通道是桶去重 intern，同 `clux_type_get_qualified_type` 模式）：`clux_type_get_out_type()`、`clux_type_is_out()`、`clux_type_get_out_base()`、`clux_type_out_unwrap()`；`type.c` derive_trivial 补 OUT case（平凡性透传，fail-fast 防护）✅
  - 类型 name 文本定形：构造器内 `"out %s"`（`out i32` / `out *i32` / PTR 侧 `*out i32`），精确断言已落 ✅
  - **偏差注记**：`src/parser/unparse.c` 的 OUT 展示序是 AST 符号驱动（`up_sym_is`），批A 无 parser 产物可挂——**延至批B 与 out 关键字解析同批落地**（round-trip golden 三形态断言随批B 验收）→ 已随 B-1 落地（`OutTypePrefix` 四形态 golden 绿）✅
  - 验收：API 单测（OutTypeMetaAndInterning/OutTypeEqualAndExtends/OutTypeTrivialPassThrough）全绿 ✅

## 批B：lexer/parser out 关键字 + 两位置

- [x] **B-1 关键字与两位置解析**
  - `src/lexer/lexer.c`（keyword 表）：`out` 进表（Token 分类对 parser 下游影响——keyword/identifier 漂移会让 parser 静默匹配失败）
  - `src/parser/`：指针类型表达式前缀位 `*out T` + var 声明类型位 `out T` / `out *T` 解析；类型位置解析避开 assign 层（ternary 层先例）；out-position 诊断（字段位/容器元素位/`out out T` 拒绝）✅（实际落点 `src/parser/lexer.c` 非 tasks 原文路径；read_out 挂 parser_read_expr_type 值层链 out 位，元素位门禁 slice/array/tuple 三处就地报错，统一文案 `out is not allowed in this position`）
  - 验收：`*out T`/`out *T`/`out T` 三形态解析单测 + out-position 负例诊断文案断言 ✅（ExpressionOutTest 11 例 + StmtVarTest 2 例 + UnparseTest OutTypePrefix 4 形态 golden；3215 全绿）
- [x] **B-2 TextMate/vscode 同步**
  - `D:\projects\clux-vscode\syntaxes\cxs.tmLanguage.json`：out 关键字 pattern（修饰符 pattern 放被修饰 declaration 之前）✅（勘误：clux 源码语法文件实为 `syntaxes/clux.tmLanguage.json`，cxs.tmLanguage.json 是字节汇编语法；out 落点 modifier-keywords 家族 `\b(const|volatile|own|ref|fatal|weak|share|out)\b`——declaration pattern 只吞关键字+名字，类型位 out 无遮蔽冲突，无需前移）
  - `D:\projects\clux-vscode\scripts\` highlight-check：expected scope 断言 ✅（样例三形态 `out i32`/`out *i32`/`*out i32` + 专项断言块 out → storage.modifier.clux）
  - 验收：oniguruma 引擎冒烟通过 ✅（19 项断言全 OK，含 out 专项）

## 批C：check-1 契约（按契约拆 4 任务，八用例随各任务落地）

- [x] **C-1 帧内 DFA 状态机**
  - `src/sema/phase_c.c`：`*out` 形参入帧 `assigned=0`（out_pending）；`.*=` 履行/转传 `*out` 形参置位；pending 态解引用读报 use-before-init；all-paths 汇合复用现有确定性赋值框架（if/else 取交、循环体不传播、do-while 首轮直落）；return 汇合点 must-init 校验 ✅（勘误：转传置位挪 C-3 签名清除批承担，见 C-3）
  - 新增 `field_tdz` 位图（`out *T` 目标逐字段消除；`...` 嵌入/extends 展开后字段全集起底，对齐 5.16.3/5.16.4）✅（复用 FIELD 复合条目通道，帧内 DFA 下标运作）
  - 配套落地：`src/engine/out.c` OUT vtable 静态委托全套（参照 qualifier view 转发——值形态与 base 同构）；`src/sema/check1.c` check_type_eval `out` 前缀分支 + check_safe_cast_gap OUT 目标吸收 base 值（写通道显式门）；`src/exec/expr.c` exec 侧 out 类型前缀独立分支（构造器签名无 ctx 不进 k_type_prefix_ops 表）
  - 验收：用例3（写前禁读/先赋值后读合法）、用例4（must-init）、用例6（全字段消除才能 return）正/负例 ✅（12 用例：DerefWriteThenRead/DerefReadBeforeFulfill/DerefCompoundAssignReadsBeforeFulfill/MustInitOnReturn/FulfilledNoMustInit/IfElseBothFulfill/IfOneArm/WhileBody/DoWhile/OutPtrField* 3 例，3227 绿+ASAN 零泄漏）
- [x] **C-2 兼容四向表 + #out 内建** ✅（2026-12-08 收口：3236 绿 + WSL ASAN 零泄漏，9 用例）
  - `src/sema/check1.c`（safe/assign 兼容运算）：降级门（equal(PTR(OUT(T)), PTR(T)) 之外放行 OUT 剥离）、重写门（PTR(T)→PTR(OUT(T))）、单向吸收（OUT(PTR(T))→PTR(OUT(T))）、拒绝（PTR(OUT(T))→OUT(PTR(T))、PTR(T)→OUT(PTR(T))）；递归点单向门
  - `#out` 内建（2026-12-08 裁决，delta-design §2.6）：lexer `#out`（`#` 内建位，与 out 关键字零冲突——out 只在类型位）；parser 沿 `#take`/`#len` 先例解析，接受可定位表达式（名字叶/成员访问 `#out(a.b)`）；check 期产 `*out T`（x: out T 直通 / x: T 重写门语义）；**操作数不算 DFA 读消费**（委托是地址转交非值读取——内建通道零特判豁免 TDZ 名字消费检查）
  - `tdz-to-plain-ptr` 诊断（用例1）
  - **勘误①（落点）**：诊断实际落 `src/sema/phase_c.c` 的 `pc_out_call_guard`（DFA 状态驱动层）而非 check1.c——check-1 兼容四向表按类型驱动放行 `*T`→`*T`（#out 重写门加冕后判等匹配），"操作数 TDZ 未赋值"这一状态约束只有 phase_c 帧内 DFA 可见，与 tdz 消费检查分层（类型驱动放行 / 状态驱动拦截）设计一致
  - **勘误②（文案）**：诊断文案带变量名插值 `"cannot pass address of uninitialized value 'x' to *T parameter (expected *out T)"`（delta-spec 5.17.3 场景3 模板无名字——名字插值符合错误消息语义化规范，白皮书 §1）
  - **勘误③（callee 形态）**：模块级函数调用在 phase_c 视角的 callee 是 N2 闭包协议形态 `$f$N.$callee`（EXPR_BINARY：left=fixpoint id 叶、symbol='.'、right='$callee'）而非名字叶；`pc_callee_def_name` 双形态提取（名字叶 / $callee 形态取 left）；且 N2 退化后模块级函数是 `var $f$N = <闭包>` STMT_VAR 形态（VALUE 通道），Phase 1 登记时回填 `decl`（初始化器 EXPR_FUNC_DECL），guard 判定统一收敛到 `decl kind == EXPR_FUNC_DECL`（覆盖 STMT_FUNC/STMT_VAR 两通道）
  - 验收：用例1（TDZ 地址传 `*T` 拒）、用例5（`*T` self 不兼容）、用例8（`out *T` 被 `*out T` 吸收）正/负例 + 递归泄漏负例（`*T` 经容器递归进 `out *T` 位拒绝）+ `#out(x)` 不触发 use-before-assignment（TDZ 变量直接委托）✅（OutBuiltinTdzToPlainPtrRejected/OutArgGate* 三例/OutBuiltinSmoke/OutBuiltinExempt 不触发 use-before-assignment 等 9 例）
- [x] **C-3 签名清除（双轨实参）** ✅（2026-12-09 收口：3242 绿 + WSL ASAN 零泄漏，6 用例）
  - `src/sema/check1.c`（调用表达式实参交验点）：调用点实参为 TDZ 目标且形参含 OUT 时，调用后消费序列点直接清除 TDZ 登记（帧表 assigned 置位/字段 TDZ 位图清除）；只看签名，零函数体回溯
  - 实参形态双轨（delta-design §2.4）：`x.&`（取址通道，重写门放行）与 `#out(x)`（显式委托内建）——同落点，识别各别（`#out` AST 标记 vs `.&` 回溯推断）；转传 `*out` 形参的履行置位在本批落地（C-1 勘误移交项）
  - **勘误①（双层落点）**：签名清除须**同时**落 check-1（`check1.c` 的 `check_out_signature_clear`，实参演算前置位 check-1 DFA 条目）与 phase_c（`phase_c.c` guard 的 `*out` 形参分支，置位帧表条目）——"use before assignment" 在两层 DFA 各自独立上报，单清一层另一层仍拦截（首版只落 phase_c 时用例2 在 check-1 层双报 7:6/8:17 两处）。时序即解法双层同款：置位都在**实参 walk/演算前**执行，`x.&` 的 left 叶消费检查到时已见 assigned=1，无需豁免机制
  - **勘误②（转传轨形态收敛）**：转传履行（`h(q: *out T)` 内 `g(q)` 裸名转传）只有 phase_c 帧表层涉及（must-init/deref 读检查归 phase_c；check-1 不给形参注册 DFA 条目天然无报错），落点在 phase_c guard `*out` 分支内按 bare 标志分流——裸名仅当 target 自身是 out_param 条目才置位（转传履行），普通值裸传 *out 是类型层错误不置位；取址/委托两轨对帧内普通 TDZ 条目置位（签名清除）。模块表条目不动（帧内执行不改模块时序）
  - **勘误③（字段 TDZ 位图未展开）**：本批只做帧表 assigned 置位，`field_tdz` 位图清除（签名清除目标为复合类型时的逐字段消除）未实现——批C-1 的 field_tdz 通道以 `.*=` 履行为唯一消除源，八用例不含该场景，随批D 门禁切换按需补齐
  - 验收：用例2（签名清除）正例（`f(x.&)` 与 `f(#out(x))` 双轨同效——OutSignatureClearAddrOfTrackClean/OutSignatureClearOutBuiltinTrackClean）+ 负例对照（OutSignatureClearPlainPtrAddrOfStillRejected：同 TDZ 传 plain `*T` 仍被 DFA 天然拦截，T12-修② 分工确认）+ 转传履行（OutTransmitFulfillmentMustInitClean/OutTransmitFulfillmentDerefReadClean：must-init 通过 + 转传后解引用读合法）+ 序列化 golden（UnparseTest.OutArgDualTrackCall：`f(x.&)`/`f(#out(x))` round-trip 保形）✅
- [x] **C-4 out const 时序门 + TDZ 整体赋值=构造语义** ✅（2026-12-09 收口：3248 绿 + WSL ASAN 零泄漏，6 用例）
  - **out const 时序门（落点勘误）**：`*out const T` 形参门不在 check-1——check-1 不给形参注册 DFA 条目（同 C-3 勘误②），时序态归 phase_c 帧表：`pc_bind_t` 增设 `out_const` 位（前缀链 `*`→`out`→`const` 第三层判定，`pc_param_type_is_out_const_ptr`），首履行即 const 锁定点；二次履行由 `pc_out_deref_fulfill` 拒绝，文案 `cannot assign to const target after initialization`（delta-spec 5.17.3 场景4）
  - **局部 const TDZ 零改动天然工作**：`var a: const i32 = undefined;` 首赋值由 check-1 既有 TDZ 豁免探针（`target_tdz`）放行并置位；再赋值走既有 const 静态拒绝 `cannot assign to a value of type 'const i32'`（白皮书 §3.15 文案）——本批只补测试固化，不改 check1.c
  - **TDZ 整体赋值=构造语义（帧表层）**：`p.* = v`（含 `self.* = another.*`）整体赋值时，phase_c `pc_out_deref_fulfill` 按宿主前缀 `<base>.` 全量置位 FIELD 条目——钩子帧 self 与 `out *T` 义务通道同款；普通局部无 FIELD 条目天然 no-op。部分字段赋值不触发整体消除，return 终态仍报字段级 TDZ（负例固化）
  - **运行期零变化（硬约束达成）**：class `__init_copy__` 出生 / 非平凡 `$copy$` / 平凡 memcpy 由运行期既有 TDZ 首赋值旁路天然保障（TDZ 值零初始化 + 首赋值 memcpy 覆写不经 `__assign__` 派发 → 绝不 `__assign__`/`__dispose__` 旧值）——engine/exec 零改动
  - **勘误①（范围收缩）**：`out *const T`（字段级 const）时序门无 delta-spec 验收条件，本批不做，随批D 按需补齐（同 C-3 勘误③先例）
  - 验收：用例7 `var a: const i32 = undefined;` 首赋值合法/再赋值拒 + `*out const T` 履行/再履行 + 整体赋值消全部字段 TDZ + 部分赋值仍欠字段 ✅（OutConstLocalFirstAssignClean/OutConstLocalReassignRejected/OutConstParamFulfillClean/OutConstParamRefulfillRejected/OutWholeAssignClearsAllFieldTdz/OutPartialFieldAssignStillNeedsAllFields）

## 批D：切换批（单次提交：门禁硬切 + N5 类型化 + 测试面改写）

- [x] **D-1 构造钩子 self 门禁硬切 + N5 产物类型化（2026-12-09 裁决勘误：范围从"四钩子"收缩为"构造钩子"）**
  - `src/sema/`（钩子 self 参数检查）：**仅** `__init__`/`__init_copy__` self 强制 `out *T`（源级 `*T` self 拒绝，tdz-to-plain-ptr 文案引导迁移，沿 #419 模式）；`__assign__`/`__dispose__` self **保持 `*T`**（写前禁读+全字段消除的 out 义务语义对读改写/先读后析构不成立；且 phase_c 按类型登记的字段 TDZ 帧会对它们误报）
  - `src/sema/`（N5 合成）：**仅构造系** `$copy$T`/`$copy$<dst>$<src>` 签名首参带 OUT；`$assign$T`/`$assign$<dst>$<src>`/`$dispose$T` 首参保持 `*T`（目标已初始化）；`$tmp$` 退化 var 声明类型**保持 T**（TDZ 由 DFA assigned 标志承载；带 OUT 则 `$tmp.&`=`*out T` 对合成 self 无放行通道，须扩判等/四向表——零新通道原则下勘误删除）
  - 测试面同批改写：`__init__`/`__init_copy__` self 相关全部用例 + golden 重生成（synthetic loc 通道不变，仅类型文本变化）
  - 旧门禁保持绿的前提下 N5 类型化产物先跑绿 → 同一提交内完成门禁硬切（不可分：门禁与测试面互锁）
  - 验收：单次提交；全量绿 + WSL ASAN 零泄漏；错误消息含迁移引导
  - **收口记录（2026-12-09）**：门禁落 `phase_a_gate_ctor_hooks`（phase_a.c:2578），文案三断言（hook 名/类名/迁移引导）+ 值形态拒绝 + `__init_copy__` 拒绝 + `__assign__`/`__dispose__` `*T` 反证共 4 例进 test_phase_a.cpp；golden 批量改写 3 文件 65+ 处（模式校验全通过零 rejected，混入零真 bug）；类型化后位置构造经 out 通道消费（`var x = undefined; $f$2(x.&, n)`，与 NestedArgThreeLevelsForm3Desugar 同构）；全量 3252 绿（3248 基线 + 4 新例）+ WSL ASAN 零泄漏

## 批E：特判删除 + 标注擦除 + 全量收口 + 文档合并

- [x] **E-0 OUT/#out 编译期标注擦除趟（delta-design §2.6 裁决）**
  - 擦除落点：phase_c（DFA 检查）之后、输出之前——独立擦除 pass
  - 擦除映射：`OUT(PTR(T))`→`PTR(T)`、`PTR(OUT(T))`→`PTR(T)`、`#out(a)` AST 改写回 `a.&`、var 声明 `out T`→`T`（初始化态已由帧表承载）
  - 验收：检查完成后产物零 OUT/零 #out 残留——类型表回填/签名/unparse 输出/golden 与无标注版本一致；`f(#out(x))` 与 `f(x.&)` 擦除后 unparse 文本相同（擦除同构断言，双通道合法性验收）
  - **收口记录（2026-12-09）**：擦除趟落 `pass_erase_out.c`（表位 8，phase_c 后/输出前），管线表 7→8 pass、verify 契约表 9 行（第 8 行 `verify_erase_out_exit` 扫描 BINARY-out 前缀 + EXPR_BUILTIN-#out 两形态残留，输出期占位挪第 9 行）；擦除实现＝out 前缀节点剥除＋`#out(a)` 改写回 `a.&`（合成 `.&` 符号叶，mount_arena + location_mark_synthetic）＋其余纯克隆保留下标（n2_deep 协议）；测试 `tests/test_erase_out.cpp` 6 例——擦除同构四组 pairwise（参数 *out T/out *T 双形态、局部 var out T、模块级 *out var、`#out(x)`↔`x.&` 调用改写）+ 残留断言（"#out"/" out "/"*out " 零命中）+ `pass_verify(8)` 契约负例 + 完整链 roundtrip 幂等；测试基建三协议沉淀：同源码独立 env（防 out 签名降级跨轮残留假失败）、两 env 存活到比较完成后销毁（unparse 文本归各自 allocator）、roundtrip 走 `pipeline_run`+`pipeline_output` 且取模块级 var 源码（N2 退化产物保留 `$closure$` 协议名不可再解析）；test_pipeline.cpp 断言同步（pass 数 8、表位 9/10）；全量 3258 绿（3252 基线 + 6 新例）+ WSL ASAN 零泄漏 + clang-format
- [x] **E-1 phase_c 特判删除**
  - `src/sema/phase_c.c:455`：层1 调用点豁免（N5 退化形 `var a: T = undefined; T::__init__(a.&,...)`）删除——类型驱动继续放行
  - `src/sema/phase_c.c:694-713`：`$assign$`/`$copy$`/`$tmp$` 前缀豁免表删除；`$` 前缀 DFA 豁免保留通用合成名检查 `$f$N`/`$closure$N`，仅删 out 语义承载部分
  - 前置验收闸门：豁免放行的合法用例由类型驱动继续放行（先加类型、跑绿、再删特判、再跑绿）
  - 验收：全量绿 + ASAN 零泄漏；grep `tmp$`/`copy$`/`assign$` 豁免残留为零
  - **收口记录（2026-12-09）**：旧 :455/:694-713 两处经 #438 合并后已收拢为单一 `pc_hook_call_mark_self`（callee 名字匹配：$f$N id→fixpoint key 尾段 ∈ {__init__, __init_copy__} + $copy$/$assign$ 直名前缀），整函数删除 + EXPR_CALL walk 调用点删除 + 层1 注释改写为类型驱动描述；承接通道 = 既有 `pc_out_call_guard` 按 callee 签名分派（首参 `out *T` 走 is_out_ptr 置位 / `*out T` 走 ptr_out 目标消除），批D 产物类型化后 `__init__`/`__init_copy__`/`$copy$` 合成体首参均带 out 编码、`$tmp$` 由 pc_reference 通用 $ 前缀豁免承载——零新通道；删除后全量 3258 绿一次通过（无一处用例依赖按名豁免，前置闸门达成）+ WSL ASAN 零泄漏 + clang-format；grep `tmp$`/`copy$`/`assign$` 代码零豁免残留（余下命中均为注释描述）
- [x] **E-2 文档收口**
  - `docs/` 白皮书：out 指针/访问契约三元组/时序门/#out 内建/编译期标注擦除原则章节回写
  - `codespec/specs/spec.md` + `design.md`：delta-spec/delta-design 合并全量（spec §5.17 + §6.6；design 新 §4.7 + §3 kind/帧表）
  - vscode 插件文档同步
  - 验收：SDD 五文档链 validation 通过
  - **收口记录（2026-12-09）**：白皮书四处——02-types.md §2.3 类型修饰"const/volatile"扩为含 out 三元组（三形态文法 + 编译期标注注记）+ 文末新 §2.14 out 指针与 TDZ 类型化（三形态/访问契约三元组表/out const 时序门/兼容偏序四向/封闭位置集/编译期标注擦除）；03-declarations.md 钩子签名表 `__init__`/`__init_copy__` self 改 `out *T` + `__dispose__`/`__assign__` 行加"保持 *T"注记 + §3.15.5a 层1"调用点豁免"改写为类型驱动（callee 签名首参 out 编码置位，按名豁免已删）+ 全部示例签名同步（含 Fatal[T] 的 assign 保持 *T 注记）；05-expressions.md §5.15 内建清单加 `#out(x)`（重写 *out T、不算 DFA 读消费、擦除回 a.&）；sema-design.md 管线图 Stage C 补 out 帧内 DFA 状态机 + 新增 Stage C.5 擦除趟（pass_erase_out）+ §5 检查期编排第 6 条 out 义务检查（类型驱动承接，批E-1 特判删除注记）；spec.md 合并 7 处（术语表 6 行新增 + §5.14.1 TDZ 边界补类型表达 + §5.16.5 条款 8/9 + 新 §5.17 整节十二规则/状态机/异常场景 + §6.2 out 修饰行 + §6.7 擦除边界行 + 新 §6.8 数据约束）——delta-spec 原 §6.6 编号因全量 6.6/6.7 已占顺延为 §6.8；design.md 合并 3 处（§2.5.2 源文件表补 pass_erase_out.c 行 + phase_c.c 行更新、§3.2 补 OUT kind/pc_bind 帧条目、新 §4.7 out 指针与 TDZ 类型化六决策+状态机+批次序，基线 3258 绿）；vscode 面：clux-vscode 无 README 等文档面，`out` 关键字已在 B-2 落入 syntaxes/clux.tmLanguage.json 修饰符 pattern（:220），无残余同步项；顺手勘误 pass_n5_anon_raii.c :4410 过时注释（$assign$ 按名豁免→pc_out_call_guard 签名类型驱动承接）；validation 收口见 validation.md

---

## 任务依赖关系

```text
批A（类型层）→ 批B（lexer/parser）→ 批C（check-1 四任务，C-1~C-4 按序但可分别提交）
    ↓
批D（切换批，单次提交：门禁硬切 + N5 类型化 + 测试面改写 + golden 重生成）
    ↓
批E（E-0 标注擦除趟 → E-1 特判删除 → E-2 文档收口；E-1 以"豁免用例类型驱动放行"为前置）
```

## 回滚方案

- 批A-C：增量非替换（双轨期——新类型通道与既有 TDZ 行为并存），单批 revert 即回滚，无共享组件删除
- 批D：单提交 revert 即同时回滚门禁+测试面（二者互锁，不可拆分回滚）
- 批E：特判删除独立提交，revert 后回到"类型驱动+特判双保险"态（类型通道仍在）

## 验证方法

- 每批：`cmake --build build --target clux_test -j 8 && ./build/clux_test`（基线 3198 绿零回归）
- 批D/E 收口：WSL ASAN `ASAN_OPTIONS=external_symbolizer_path=/usr/bin/addr2line:detect_leaks=1 ./build-asan/clux_test` 零泄漏
- 八用例（delta-spec §5.17 验收条件全映射）：1/3/4/5/6/8 随 C-1/C-2；2 随 C-3；7 随 C-4；全量在批D 门禁切换后复验

## AI Agent 执行指引

1. **按顺序执行**：批间严格串行；批C 内 C-1→C-2→C-3→C-4 按序
2. **参考文档**：业务规则 `delta-spec.md`；技术设计 `delta-design.md`；全量 `codespec/specs/spec.md`/`design.md`
3. **代码规范**：项目现有风格；错误消息语义化（诊断文案见 delta-design §3.3）
4. **测试覆盖**：11 条业务规则 × 八用例全映射，每用例至少一正一负
5. **提交粒度**：每任务一次提交（批D 例外：单次提交）；提交身份 aserjoker；提交须用户授权

## 约束

- 运行期零变化（exec/VM 零感知）是硬约束
- 编译期标注擦除是硬约束（运行期零变化的编译期延伸）：out 修饰与 #out 仅
  check-1/phase_c 检查期存活，DFA 结束后擦除完全取消，检查后产物零残留
- 判等严格/兼容单向是硬约束（防递归泄漏）
- 特判删除必须最后（依赖 N5 类型化先行）
- 批D 门禁硬切与测试面改写不可拆分（#419 成熟模式）

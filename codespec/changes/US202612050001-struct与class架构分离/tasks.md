# US202612050001 任务清单：struct 与 class 架构分离

> 本文档作为 AI Agent（CodeAgent / Cursor）的输入，拆解为可执行的开发任务。
> 任务编号延续既有任务链（#406 起）。每批收尾须全量 gtest 绿 + WSL ASAN 零泄漏
> + clang-format 清洁。批次结构对应 delta-design.md §2.8「先加后删分批」。

---

## 批 1：class 全链能力（struct 三表共存窗口）

### #406 lexer/parser：`class`/`extends`/`pub` 关键字与声明解析

- [ ] lexer 关键字表新增 `class`/`extends`/`pub`（src/parser/lexer 关键字表），标识符冲突用例回归
- [ ] AST：新增 `STMT_CLASS`/`EXPR_CLASS_DECL` 节点 kind（两层 AST 纪律：声明本体归 expression，stmt 包装层）；成员节点 `pub` 标志；`extends` 槽（宾语表达式）
- [ ] parser：class 声明解析（全成员形态 + pub 修饰）；struct/class 成员解析共享能力开关（allow_method_member 参数，同构语法能力开关模式）；struct 只收数据字段 + `...` 嵌入（批 1 暂不报错，批 3 收门禁）
- [x] class 位置构造槽 parser 只收位置形态：`.C{.x=1}` 具名字段构造语法层报错
  - 修订（#406 实现时定稿）：parser 无符号表，无法区分宾语是 class 还是 struct，
    语法层报错不可实现；`.C{.x=1}` 具名字段构造的拒绝由 #411 语义期承接
  - 修订（2026-12-05 字段/属性语法二分裁决）：class 侧 var 成员（属性）必须带
    初始化器——`class C { var x: T; }` 报 "class attribute requires an
    initializer"（静态值无值可注册）；字段为无 var 形态 `x: i32;`（FIELD
    节点），unparse 输出无 var；struct 侧解析零变化
- [x] unparse 序列化 + round-trip 测试（EXPECT_STREC 精确断言，防 fallback 掩盖漏分派）
- [x] 验收：delta-spec §5.16.1-1（声明成功/值传递）、§5.16.1-2（具名字段构造报错）、5.1 MODIFIED（关键字分类）
- 测试：tests/test_statement.cpp 新增 StmtClassTest 用例组（15 例）、
  tests/test_unparse.cpp 新增 class round-trip 精确断言（5 例）

### #407 engine：`CLUX_TYPE_CLASS` 类型 + class.c + 三表迁移复用

- [x] `clux_type_kind_t` 尾部追加 `CLUX_TYPE_CLASS`（不打断既有序号）
- [x] 新增 `src/engine/class.c` + `include/engine/class.h`：class 类型构造（字段表 + attributes/methods/subtypes 三表 + 钩子显式/合成标记）；注意 CMake GLOB 需 touch CMakeLists.txt（禁止根目录 `cmake .`）
- [x] class vtable：绑 field/assign/deref（复用 struct 实现函数，布局规则一致）；**safe_cast 槽位不绑**（鸭子域收窄零特判）
  - 修订（#407 实现时定稿）：vtable 绑 eq/ne/field/type_equal（身份制 `self == other`）
    /delete_meta；safe_cast 与 type_extends 不绑——extends 是编译期 AST 展开（#409），
    运行期无父子类概念；未绑槽经 type.c 兜底语义天然拒绝
- [x] 三表数据结构与管理代码自 struct.c 迁移复用（宿主换 class，结构不动；struct 侧批 1 暂留共存）
  - 修订（#407 实现时定稿）：struct 的 deferred 壳通道（capacity/fields_owned/
    alias_placeholder）不迁移——5.14 前向声明是 struct 专属，class 值形态自引用
    布局期撞环只能经 `*A`，壳构造即字段完整（clux_type_seal 即时定局）
- [x] struct 字段可引用 class 类型值形态（`a: A`/`[N]A`/`?A`）；class 指针 `*A` 全场景合法
- [x] 验收：delta-spec §3.2 受影响设计 engine 行、§6.2 数据约束（class 类型身份制）
- 测试：tests/test_engine.cpp（或既有 struct 测试文件旁）ClassMeta/Vtable/字段引用用例
  - 落地：ClassTypeMetaAndTables / ClassIdentityExcludesDuckAndExtends /
    StructFieldsMayReferenceClassValueForms（3118 绿，基线 3115 + 3）

### #408 engine：平凡性推导（trivial 正交字段 + seal 后急切推导）

- [x] `type_t` 新增正交字段 `trivial`（三态：UNKNOWN/TRIVIAL/NON_TRIVIAL，默认 UNKNOWN 仅推导中间态）
- [x] 推导入口：seal/布局定型后立即递归推导固化；规则：class ⟹ NON_TRIVIAL；`[N]T`/`?T`/tuple/cunion 按成员聚合；指针/标量/slice ⟹ TRIVIAL；struct 含 class 字段 ⟹ NON_TRIVIAL
- [x] seal 前查询一律 panic（fail-fast，纪律：NULL 回调语义为"不支持"时 panic）
- [x] 值形态互递归在布局期必撞环报错（推导点天然无环——自引用只能经 `*A`，指针平凡）；补环报错用例
- [x] 验收：delta-spec §5.16.5-1（`struct S { var a: A; var n: i32; }` 合法且 S 非平凡；`[N]A`/`?A`/tuple 自动非平凡）
- 修订（#408 实现时定稿）：推导挂在 clux_type_seal 尾部按 kind 分派（type.c 内直连各类型公开成员 API，无 vtable 新协议）；聚合面补齐 qualifier/union（设计只列 [N]T/?T/tuple/cunion，qualifier 与 base 同物、union 含非平凡 struct 成员时同样非平凡）；engine 层互递归值形态在构造点即无法完成（构造需子类型先 seal 已固化），环报错由"seal 前查询 panic"承接，死亡测试用 deferred 壳固化；测试 2 例（矩阵 + 查询 panic），3120 绿
- 测试：平凡性推导矩阵用例（标量/指针/容器嵌套/class 字段/多深度）

### #409 sema 语义期：extends 成员迁移展开

- [x] phase_a 域内 extends 展开：父类成员 AST 拼接进子类声明头部（语义期工作树原地修改既有通道）；extends 链先展开父类再拼接（②c 段：②b 泛型不动点后、③ comptime var 摘除前；CLASS_MEMBER 包装深克隆前插，pub 随包装保留）
- [x] 仅 `class extends class`：宾语身份检查（struct extends / extends struct 报错）（"only class extends class is allowed"）
- [x] 同名方法覆盖合法（子类体后写者胜）；同名字段/属性/子类型报布局冲突诊断（仅方法可覆盖）（双 STMT_FUNC 跳过基类副本；其余同名组合 "only methods can be overridden"）
- [x] extends 环检测（`class A extends A` / 链环报错）——delta-design §7 待解决问题落地（展开路径名字栈，静态 64 深上限）
- [x] 展开后树上无继承链信息（N1..N5/输出零感知——补 verify 形态契约不新增条目为准）（递归展开毕清 EXTENDS 槽；mount STMT_CLASS 黑盒体内零挂载）
- [x] 验收：delta-spec §5.16.3-1/2（B 体内用 A 全部成员含私有；同名方法覆盖生效；同名字段冲突报错；struct extends 报错）
- 测试：tests/test_phase_a.cpp extends 展开 golden + 冲突/环诊断用例（PhaseAExtendsTest 6 + PhaseAExtendsErrorTest 9，全量 3135 绿）

> #409 修订注记（2026-12-05）：
> ① 域范围 = 语义顶层（comptime if 拼接后的 prog children），嵌套 class 不在批 1 处理面；
> ② 声明名表一次预收集（后定义基类天然支持），lookup 两遍——有体 class 定义优先、首匹配回退；
> ③ 泛型 class 两端拒绝（派生端/基类端同文案 "extends on generic class"）；extends 宾语限本模块简单名（带实参实例化形态报 "simple class name"）；
> ④ 无体前向声明壳仅清槽零迁移（§5.14 壳语义）；基类无体（仅前向声明）报 "base class has no body"；
> ⑤ 深拷贝非转移：基类保持独立完整类；
> ⑥ mount：mnt_visit STMT_CLASS return 0 黑盒（成员方法非模块级函数，$f$N 会错占内部 id 空间）——#410/#412 接入后按需开窗。
> ⑦ 同名属性遮罩（2026-12-05 裁决）：extends 同名双属性（STMT_VAR）合法——
>   基类副本跳过（子类后写者胜，类型可不同，类静态值重写语义）；冲突域
>   收窄为同名字段/子类型，诊断文案改 "only methods and attributes can be
>   overridden"（双 STMT_FUNC / 双 STMT_VAR 同名均跳过基类副本）。

### #410 sema 语义期：四钩子默认 AST 合成

- [x] class 声明语义期处理：无显式 `__init__` 合成默认构造（全字段含私有按声明序作参数 + 逐字段赋值）；无显式 `__init_copy__`/`__assign__`/`__dispose__` 合成递归体
- [x] 合成语义递归：class 字段经其对应钩子；全非 class 字段行为等价优化（copy/assign 退化 memcpy、dispose 退化空体）——优化在合成体源头折算
- [x] 显式定义覆盖（对应合成体不生成）
- [x] 合成钩子 loc 编码方案（类推 T1 合成 loc 先例，delta-design §7 落地）
- [x] 验收：delta-spec §5.16.1-3/4/5（`.C{5}` 无显式 __init__ 可构造私有字段初值构造点开放；Outer 值析构递归调 Inner.__dispose__；显式 __init_copy__ 覆盖合成）
- 测试：test_phase_a.cpp 合成 golden（默认构造/递归析构/显式覆盖三组）

> **#410 修订注记（2026-12-05 实现落地）**：
> - 实现落点：phase_a.c ②d 段 `phase_a_synth_class_hooks`，接线在 ②c extends 展开之后、
>   ③ comptime var 摘除之前——②c 迁入的继承方法已在 body，天然按"显式定义覆盖"跳过对应合成体。
> - 四钩子合成形态：`__init__(self: *C, f: T, ...) : void { self.f = f; ... }`；
>   `__init_copy__/__assign__` 同体 `self.f = o.f;`；`__dispose__` 仅 class 值字段产生
>   `#dispose(self.f);`，全非 class 字段合成空体（优化源头折算，非运行期判型）。
> - 类值字段判定：字段类型 LITERAL_IDENTIFIER 命中顶层非泛型 STMT_CLASS 名表；带 generics 的
>   class 本体不参与合成（实例体合成留后续批次）；无体前向声明壳跳过。
> - 合成 loc/text 协议：loc 借类名 loc + `location_mark_synthetic`；符号/标识符文本投
>   mount_arena（兜底 ctx->arena）+ synthetic 标记（delta-design §7-1 方案落地）。
> - 显式判定扫 body CLASS_MEMBER→STMT_FUNC 的 func_decl 名 ∈ 四钩子名集合。
> - 勘误（2026-12-05 字段/属性语法二分裁决）：合成面收窄为仅 FIELD 形态成员——
>   `pa_hook_field_type` 与字段循环 kind 过滤均只认 CLUX_NODE_FIELD；属性
>   （STMT_VAR 成员，类静态值）不占实例布局、不入四钩子合成签名/合成体。
>   class 体内 `var x: T;`（无初始化器）由 parser 报
>   "class attribute requires an initializer"（#406 批内门禁）。
> - 字段循环按 kind ∈ {FIELD, STMT_VAR} 过滤——修复中曾发现 copy/assign 误把已合成钩子方法
>   当字段产出 `self.__init__ = o.__init__;` 污染行，golden 精确断言（EXPECT_STREC）当场抓获。
> - 测试面：PhaseAExtendsTest 6 组期望更新（带体 class 均含合成钩子块）+ 新增
>   PhaseAHookSynthTest 3 组（默认构造/递归析构 `#dispose(self.inner);`/显式 __init_copy__ 覆盖）；
>   全量 3138 绿（基线 3135 + 3）。

### #411 sema 语义期：位置构造改写 `__init__` 调用

- [x] `.C{1,2}` 语义期改写为 `C.__init__(dst, 1, 2)` 调用形态（实参→形参→字段）——dst 物化归 #413 N5 槽位通道（开 class 门禁），本任务落 check 层协议诊断
- [x] 构造协议错误在改写时诊断：缺参/多参/类型不符按 `__init__` 签名报错（含签名错误文案）
- [x] 构造源 class 字段槽字面异型直通拒绝（只允许 `.C{...}` 经 `__init__` 或同类型值经 `__init_copy__`）
- [x] struct 不受影响：字段构造两形态原样保留
- [x] 验收：delta-spec §5.16.1-2（位置构造合法、签名不符报错）、§5.16.5-4（字面直通报错）、§5.16.8-7
- 测试：test_sema_check.cpp 构造协议用例组 8 例（Positional/TooFew/TooMany/ArgTypeMismatch/InnerConstruct/SameTypeValue/NamedFields/FieldSlotLiteral）

> **#411 修订注记（2026-12-05 实现落地）**：
> - 实现落点：check1.c `check_class_init_protocol`——`.C{...}` 构造点按合成 `__init__`
>   签名交验（pcount-1 期待实参），缺参/多参/类型不符报构造签名诊断；具名元素与
>   `__init__` 互斥报错后 named_rejected gate 跳过收尾个数检查（避免双报）。
> - dst 物化改写归 #413 N5 槽位通道（开 class 门禁后落地），本任务收口 check 层协议。
> - class 字段槽字面异型直通拒绝文案："class field of type 'P' must be initialized by
>   positional construction 'P{...}' or a same-type value"（§5.16.5-4）。
> - 连带通道（class 进 exec-1/phase_c 必经基建）：① src/exec/stmt.c `exec_stmt_class`
>   ——exec-1 CTFE 模块级 class 注册通道（字段类型 exec_operand_type 求值一次定局+
>   即时 seal；无体前向声明壳静默跳过交检查期声明/定义分离终态，与 struct 的
>   deferred shell+complete 协议不同）；② phase_a_is_decl_stmt 白名单补 STMT_CLASS；
>   ③ exec.c 分派表 STMT_CLASS 槽位接线；④ phase_c.c 模块名表补 declare/walk 双 case
>   （Phase 1 pc_bind_name/pc_dup_or_complete PC_CHAN_TYPE 通道；Phase 2 成员 FIELD/
>   STMT_VAR 走 pc_walk_type，方法/钩子体 N4 已全局化防御跳过）。
> - 回归修复：ExecNodeAllKindsDispatch synthetic_skip 补 STMT_CLASS（槽位非 NULL 后
>   合成空节点走业务分支）；无体壳静默跳过恢复 ForwardDeclShellDropsExtendsSlot
>   golden 与 RejectsBaseWithoutBody 的 extends 通道首条诊断。
> - 全量 3146 绿（基线 3138 + 构造协议用例组 8）。

### #412 check1：可见性诊断 + class 严格相等

- [x] 成员节点 pub 标志消费：check1 member access/get_member 通道带访问上下文（当前是否在本类型体内，含 extends 迁移后同属大类的成员）判定；类外访问私有 → private 可见性诊断（命中后报 private，指明成员名与宿主类型，不假装 not found）
  - 修订注记：pub 名单装 engine 类型（clux_class_meta_t 尾部追加 pub_names/pub_count/pub_block/pub_installed，与 struct meta 前 10 字段前缀兼容）→ 跨模块共享天然成立；三判定点接线 check_field_value（"."）/check_member_value（"::"）/check_member_call_value（obj.m() 糖，receiver 放宽 CLASS）；类内上下文经 sema->current_class_type 留缝（恒 NULL=类外，方法体检查通道接入后设置）；空名单也安装（全私有类判定生效）；struct_attr/get_member 放宽 CLASS 使 class 方法经 attr shadow 签名全链可用
- [x] `pub` 于 struct 成员报错；struct 无可见性概念
  - 修订注记：parser 天然拒绝，StructMemberPubPrefixIsRejectedByParser 固化（parse 错误非空断言）
- [x] class 互赋严格相等：class↔class / class↔struct 赋值不走鸭子判定（safe_cast 域收窄 struct↔struct，对端含 class 即拒绝）；指针上行转换除外
  - 修订注记：#407 身份制（class_type_equal 纯身份 + safe_cast=NULL）已天然完成，本项仅测试固化（class↔class/class→struct/struct→class 三拒绝 + struct↔struct 鸭子回归）
- [x] 跨模块可见性：sema 对导入模块 class 同样按 pub 判定（GET_MEMBER 通道挂判定）；补跨模块用例
  - 修订注记：判定归一化（visibility API 读类型自带的 pub 名单，类型对象跨模块共享）即覆盖；"::" 通道用例以同通道形态覆盖，独立跨模块用例并入批 2 改写面（批 1 不引入 import 基建）
- [x] 验收：delta-spec §5.16.2-1/2/3（类外无前缀成员报诊断；类内含钩子体合法；`pub` 类外访问合法；`struct S { pub var x; }` 报错）；§6.2 鸭子域收窄（class 字段表一致仍报不兼容）
  - 修订注记：构造点开放条款天然成立——位置构造走 EXPR_CONSTRUCT 独立节点（gate 不挂构造通道），N5 `__init__` 物化在检查之后；合成四钩子 PUB=NULL（私有），类外显式调用报 private 合理，ClassAllPrivateMemberOutsideClassIsReported 固化
- 测试：test_sema_check.cpp Visibility 用例组 + 跨模块用例
  - 已落地：Visibility 组 6 用例（私有/公有字段、私有/公有方法、全私有类 __init__、struct pub 挡板）+ 严格相等组 4 用例；全量 3156 绿（基线 3146 + 10 新）

### #413 N5：铺平协议收窄（匿名源删铺平回归临时三连）

- [x] 批F-3 四槽到位构造 + #403/#404 嵌套构造外部铺平的**匿名源路径删除**：匿名 `.{...}` 回归 N5 匿名具名化通道（临时物化 → `__init_copy__` 复制 → `__dispose__` 临时析构三连）
  - 修订注记：form 4 匿名源改三连（`$src$init$N` 临时物化 + `$tmp$init$N` 目标位 + `__init_copy__($tmp.&, $src.&)`，src_ptr 形参 `.&` 包裹、param_type=目标类型）；旧「匿名异型源 + 单参 `__init__` 中转铺平」即被删路径——异型匿名隐式构造能力按 L141 权威表述**有意删除**（无 `__init_copy__` 的匿名源 form 0 原样穿过，零退化零诊断，静默现状留 #417 兜底观察）
- [x] 显式类型化 `.T{...}` 维持到位构造（仅 `__init__` 一次）；N5 按构造源语法形态分流（CONSTRUCT 节点有无类型叶）
  - 修订注记：`n5_lc_construct_form` 匿名源（TYPE 槽 NULL）只验 `__init_copy__`，不再前置 `__init__` 门禁；显式类型化（TYPE 槽==type）维持 form 3 `__init__` unpack 单发
- [x] RAII dispose/copy 展开按 trivial 分流：平凡 memcpy 块（连续平凡区段可合并）、非平凡逐成员经钩子（`?A` 复制 engaged 经 `__init_copy__`、`[N]A` 析构逐元素经 `__dispose__`）
  - 修订注记：trivial 分流维持 #408 既有实现（正交字段急切推导），本任务零改动；class 门禁放开收窄实现——`n5_type_needs_dispose` CLASS 分支要求 `__dispose__` 钩子在 N5 钩子表可见；批 1 class 四钩子为 class 体内成员未全局化（`$f$N` 形态钩子表查不到）→ 保守直通（零登记零合成零破坏，class "pipeline out of memory" 崩溃即此根因修复），全局化批次钩子可见即自动开门；`n5_synth_dispose` 补 CLASS 分支（仅钩子直调、无字段递归——class 析构=`__dispose__` 钩子体全权，批 1 不可达、防未来崩）
- [x] 平凡复合铺平与否无观察差异不受约束（统一按形态分流实现）
- [x] 验收：delta-spec §5.16.5-2/3/6（非平凡 struct 互赋 class 字段经 __assign__；匿名源三连依序可观察；显式类型化仅 __init__ 一次）；5.5 MODIFIED-2（到位构造源形态收窄）
- 测试：**tests/test_pass_n5.cpp 有未提交改动，开工前确认基线**；非平凡场景钩子序列断言（三连/单发）；平凡场景零变化回归
  - 已落地：三槽 form 4 golden 重写为三连（arg：`$src`/`$tmp` 双 unwind 块尾析构；ret：`$src` unwind 析构先于 `return $tmp`、`$tmp` 所有权随 return 流出不登记；field：`$tmp`→`$src`→`$dispose$Outer(o.&)` unwind 序）+ form 3 单发对照用例（`LifecycleConstructArgForm3SingleDesugar`：显式类型化仅 `__init__` 一次、目标位名 `$tmp$N` 走 clone 提升通道）；`LifecycleConstructForm4VarAccepted` 旧异型场景维持 p402 静默穿过回归；全量 3157 绿（基线 3156 + 1 新）
- 风险预警：批F-3/#403/#404 的 test_sema_check/test_pass_n5 非平凡 golden 逐条重写（本任务内预处理，不等到批 2）
  - 已处置：本任务仅重写 test_pass_n5 三槽 golden；test_sema_check 无受影响用例（class 门禁修复后 SemaCheckTest.Class* 组恢复全绿）

### #414 engine/sema：cunion 禁 class 值形态 + tag union 放开 + `...` 嵌入分野

> **2026-12-05 裁决修订**：tag union 放开 class 值形态成员（理由：判别信息使
> 析构/copy 可知真正生效的负载变体——按活跃 tag 于 is 判定链内派发变体钩子
> （`__dispose__`/`__init_copy__`），正确性有解；N5 synth 对 tag union 已是
> 逐 disposable variant is 判定链，基建已存在）；cunion 维持禁令（无判别，
> 钩子派发无正确解）。tag union 平凡性按变体成员聚合（任一变体非平凡 →
> 整体非平凡）；变体切换先析构旧活跃变体再出生新变体。

- [x] cunion 类型构造期拒绝 class 值形态成员（含容器嵌套 `[N]A`/`?A` 任意深度递归检查）；诊断提示 `*A` 指针借用
- [x] tag union 放开 class 值形态变体：trivial 推导按变体成员聚合（engine #408 补齐——现行把 tag union 当恒可判）；N5 is 判定链对 class 变体派发钩子验证；变体切换先析构语义
- [x] `...` 嵌入域门禁：class `...` 嵌入 class / struct `...` 嵌入 class 报错；class `...` 嵌入 struct / struct `...` 嵌入 struct 合法
- [x] 时序边界（validation 修订）：本任务**仅落地不杀存量用例的域检查**（cunion 禁域与 `...` 嵌入分野——存量不含 class 值形态/嵌 class，批 1 全绿不受影响）；interface struct 满足者拒绝与 struct 魔法方法声明报错**移至批 3**（#420/#421 收口），因存量 struct 魔法方法/interface 用例在批 2 才改写，提前报错违背批 1 每任务全绿
- [x] 验收：delta-spec §5.16.4-1、§5.16.5-5、§5.16.8-4/6
- 测试：域检查用例组（嵌入分野/union 域）

> **#414 实现注记（2026-12-05）**：双侧门禁落地——check1.c（check_build_union/
> check_build_struct/check_build_class）与 exec（exec_expr_union_impl/
> exec_stmt_class/exec_expr_struct_decl）消息逐字一致。cunion 禁 class 值形态
> 复用 #408 trivial 正交字段递归推导（`[N]A`/`?A` 任意深度经 ARRAY→
> member_trivial/OPTIONAL→member_trivial 覆盖）。注：source 级测试的 cunion
> 诊断走 exec 通道快速失败循环（`&& !fail`），一个 cunion 只报首个非平凡成员，
> 测试按单错误用例拆分。`...` 嵌入域门禁仅加 gate（sema 层不做嵌入展开，
> 展开/冲突判定留后续批）。顺手修 #409 遗留泄漏：pa_ext_expand 前向声明壳
> 路径 `goto done` 跳过 base_name 释放，改 `goto done_name`（WSL ASAN 全量
> 零泄漏验证）。

### #415 vscode 插件 + 周边同步

- [x] clux.tmLanguage.json：`class`/`extends`/`pub` 关键字 pattern（修饰符关键字 pattern 放被修饰 declaration 之前）；对照 keyword 表核对补漏
    - 勘误：原文「cxs.tmLanguage.json」系笔误——class/extends/pub 是 clux 源语言关键字，实际落点 `clux.tmLanguage.json`（cxs 是字节码文本语言）
    - 对照 lexer.c keywords[] 42 项全量核对：补 class/interface/bitfield/type 声明 pattern + pub（visibility-modifier，置声明前）+ foreach/of/static_assert（control）+ implements（cast）+ none（literal）；清退退役残留 nil（#16/#17 淘汰）与 opaque（#139 以 *void 替代）；primitive 补 isize
- [x] highlight-check 断言 expected scope 防回归（oniguruma 引擎验证）——新增 class 族断言块（class/extends/implements/pub/interface/type/bitfield/foreach/of/static_assert），声明断言用逐 token 精确匹配避免同行 func 关键字 join 污染
- [x] AST 节点落地五层清单核对——node.h 9 处 kind / node_stmt_class.c 等 4 节点文件 / class.c 解析 / statement.c 包装 + unparse.c 7 处分派 / test_statement 15 + test_unparse 4 + test_phase_a 3 测试，#406 批 1 已完整落地，零改动
- [x] 验收：插件高亮冒烟全绿（18 OK 行，oniguruma 引擎）
    - 插件仓库提交：5219802 feat(syntax)（clux.tmLanguage.json + highlight-check.js）；另 2dd2ecf sync(struct-members) 提交前批次遗留的 cxs 助记符表同步
    - 本任务主仓库无代码改动，免构建/ASAN

**批 1 收尾**：全量 gtest 绿 + WSL ASAN 零泄漏（external_symbolizer_path=/usr/bin/addr2line）+ clang-format。

---

## 批 2：全量测试硬切改写（按测试文件分组）

### #421p class 方法全局化前移批（2026-12-07 裁决，已落地）

> **来源**：#421 前移半边（commit 253891a）落成后暴露 src 缺陷——两 class
> 同名四钩子被 N2 误条目化 → 合成裸名 callee 提升模块顶层 → phase_c dup
> 撞名。用户裁决：不打零时补丁；**class 退化为 struct + 方法**，方法带
> 内部 id（`$f$N`）+ 命名空间容器名（键 `"C.m"`），模块内天然唯一。

- [x] mount：`STMT_CLASS` 帧（prefix=类名，批 1 黑盒解除）——方法键 `"C.m"` 跨类不撞 id，名叶换 `$f$N`
- [x] mnt_fix_member_call 双宿主门禁：STRUCT 走 `clux_struct_is_method` / CLASS 走 `clux_class_is_method`，命中固化 `c.m(args)` → `方法$fid(self, args)`
- [x] N2 豁免扩 `pk != CLASS_MEMBER`（class 方法不条目化，豁免根因修复）
- [x] N4 收集循环 switch 宿主 kind：STMT_CLASS 经 CLASS_MEMBER 解壳搬运（连壳摘除，唯一性由 `$f$N` 承载）；display `C$m` 零改
- [x] phase_c 失实注释修正（class 同守「方法体由 N4 全局化」律）
- [x] 测试：test_phase_a.cpp 10 例 golden 按实际输出换 `$f$N` + roundtrip=false（`$` 不可再解析纪律）；test_phase_c.cpp 新增 `TwoClassesSameNameMethodsAndHooksAreClean` 正式回归（原缺陷最小复现：两 class 同名方法+钩子全管线零诊断 + `$f$1`/`$f$6` id 固化断言）
- [x] 验收：全量 3173 绿 + WSL ASAN 零泄漏 + clang-format；SDD delta-design §2.9 回写
- **解阻**：#416 残余批F Lifecycle 9 例（依赖 class 钩子全局化）切换解除阻塞

### #421q class 成员平铺批——退化第一步（2026-12-07 裁决：属性一起平铺；落点修正 = phase_a ②e）

> **来源**：用户裁决 class 退化分两步——第一步先把内部类型/内部结构体
> 平铺展开，第二步再做 class → struct + method（§2.9/#421p 已落地）。
> 调研佐证：class 体内 STMT_TYPE 现状是死路（parser 收、check/exec 全
> skip、subtype 表有查询无生产）；平铺是方法全局化的前置正确性条件
> （方法体搬出后在模块作用域解析名字）。属性（STMT_VAR）随第一步
> 一起平铺为模块级 var。**落点修正**：check-1 先于 N4（②c→②d→
> check-1→mount→…→N4），N4 平铺救不回 check-1 的 unknown type；
> 用户确认为 phase_a 语义期变换家族新增 ②e（②d 之后、check-1 之前）。
> check-1/mount/N4/phase_c 全零特判。

- [x] ②e 平铺（phase_a）：遍历 PROGRAM 直系 STMT_CLASS，CLASS_MEMBER 内 STMT_TYPE/STMT_VAR 收集（owner+idx 倒序 erase），**正序前插宿主 class 语句位之前**（check-1 模块级 declare-before-use 要求产品在类字段引用前就位）；装饰器/名字随 STMT 本体搬走、pub 随壳转 EXPORT 槽保公开性（wrapper 摘槽后释放防 double-free）；名字叶换合成名 `C$T`/`C$x`（pa_ident_leaf 同协议投 mount_arena，set_name 后旧名叶显式释放），撞名走 pass_synth_name mangling
- [x] ②e 引用改写：**收窄定稿**——类型位置裸名叶（phase_a_is_name_form，值绑定不遮蔽类型位置）+ `C.T`/`C::T`（类型位置）/`C.x`/`C::x`（值位置）限定形态整体替换为裸合成名；值位置裸名属性引用留后续批（需完整作用域遮蔽分析）；泛型类跳过（对齐 ②d）；块级类型命名空间遮蔽预扫描（STMT_TYPE 等局部声明整块遮蔽，保守不细分声明点前后）；extends（②c 先行）迁入成员随本类平铺；**换叶收口**：全部 rep 写回槽统一 pa_lift_swap_child（set 后释放被替换旧子树——④ 步限定二元整体换叶的 36 处/2112B LSan 泄漏由此关闭；accessor 型 set 同协议 get-old→set→delete）
- [x] check_build_class 停止把 STMT_VAR 收进字段表（消解与 exec「属性不参与字段表」的现存不一致；三表 attribute/subtype 表随平铺退役；属性初始化器开始受模块级 var 编译期可知性校验）
- [x] exec_stmt_class 注释/消费面同步（STMT_TYPE/STMT_VAR 平铺后不再出现于 class body）
- [x] 测试：平铺 golden 三例（roundtrip=false 纪律）——LiftsInnerTypeAndAttrBeforeHostClass（平铺+pub→export）/ RewritesQualifiedReferencesInPlace（C.T/C.x/C::x 改写）/ ManglesSecondSameNameAttrOnCollision（撞名 C$x$1）；两 class 同名防撞由全局冲突域基线+used 表覆盖
- [x] 验收：全量绿（3176）+ WSL ASAN 零泄漏（SUMMARY=0，PASSED 末行）+ clang-format；SDD delta-design §2.10 回写见 #428
- 已知限制（记档）：内部类型/属性引用宿主类自身（如 `var v: C = ...`）不可解——平铺后 C 在成员声明点之后声明的循环；模块级非 var 位置（参数默认值等）裸属性名不改写

### #416 magic 系测试改写（struct→class）

- [x] tests/ 中魔法方法用例（MagicCall/MagicLen/MagicAssign/运算符/`__deref__`/`__index__`/`__slice__` 系）宿主 struct 改 `class` + 按需补 `pub`——check 侧 48 例（31c326f）+ exec 侧 63 例（782d614，新增 exec_class_decl_of 两阶段建类基建：begin_class_type→create_type_value→exec_func_decl_value→install_class_tables）
- [x] `#400 前缀` 相关批 D/E/F 用例同步——批 D/E（__call__/#len）已含 Magic 系切完；批F Lifecycle 矩阵 11 例中 2 例已切（LifecycleConstructNamedFieldsWithHookIsReported / exec 侧 LifecycleImplicitInitHookBodyExecutes），其余 9 例批 3 钩子全局化落地后完成归因切换（2026-12-07）：**6 例硬切 class**（TDZ 三例 ①②③ + ④ProgramChecksClean 补 `.Res{ 1 }` 位置参 + ⑥ConservativePassthrough + ⑦ThreeSlot 改 `.Outer{ .Res{ n }, n }` 位置构造形态）；**3 例协议归因保留 struct**（⑤ImplicitInit form 2 名字源隐式构造：`check_implicit_init_hit` 谓词 STRUCT 单宿主且「check 放行 ⊆ N5 退化」须 engine/check1/N5 三处联动扩展，属独立能力批，#420 前须裁决 class 是否保留 form 2；⑧NoTargetLeak/⑨Form4Field：class 按 §5.16.1-2 禁具名字段构造，gap 泄漏与匿名源场景在 class 协议下结构性不可表达，随 #420 struct 删除批一并处置）。**src 真 bug 修复**：phase_c `pc_collect_struct_fields` 双宿主化（class 经 CLASS_MEMBER 解包收 FIELD 字段名入层2/3 钩子帧字段表——修复前 class `__init__` 体 TDZ 诊断静默失效）；⑧ 例源按层3 新能力补 `self.v = n`（裸 return 不赋值在 class 下被正确报告）
- [x] 验收：该组全绿（3172）；指针不自动派发语义用例（0a18a67 回退）保持 class 本体裁决

### #417 RAII/N5 系测试改写

- [x] RAII/dispose/unwind 用例（P1-P3 系）、生命周期钩子用例、四槽构造用例宿主 struct 改 `class`
  - 实现缺口先行：`sema_type_needs_dispose` 谓词补 `CLUX_TYPE_CLASS`（class 复用 struct 三表 `clux_struct_*`）——§4.17 三处禁令（模块级 var/cunion 成员/FFI 边界）对 class + `__dispose__` 原先静默失效，修复后同语义拒绝
  - #410 合成 `__init__` 误伤 form4 三连修复 + check_class_init_protocol 加 anon_slot 参数（匿名槽 named 元素按 class 字段表判别）；form4 三槽 golden 写回，form4-var 保留 struct 观察锚
  - test_pass_n5：form3/Nested 9 例 + form4 三槽切 class；Form4VarAccepted/LifecyclePassthroughWithoutHook/LifecycleFieldPassthrough/ImplicitInit 保留 struct 并注记
  - test_sema L744 复合测试拆分裁决：module-level var 段切 class（`RaiiRejectsModuleLevelDisposableVar`，初始化器须位置构造 `.Res{1}`——`__init__` 存在禁具名字段构造）；cunion 段保留 struct（`RaiiRejectsCunionDisposableField`）——class 值形态成员被 #414/#415 域门禁在 phase_a exec-1 全树求值先报 non-trivial（fast-fail 于 ⑦ check-1 之前），check-1 期 §4.17 诊断无法同源断言，class 侧由 #414 用例覆盖
  - test_sema L821 FFI 例切 class；test_phase_a 钩子用例扫描确认已全 class 无欠账
- [x] 批F-3/#403/#404 非平凡 golden 逐条重写（如 #413 未覆盖残余）：匿名源三连序列断言
  - 无 #413 未覆盖残余：三连 golden 已在 #413/#431 批次收口，本批复核零残留
- [x] 验收：test_pass_n5.cpp/test_phase_a.cpp RAII golden 全绿
  - 全量 3177 绿（基线 3176 + L744 拆分净增 1）；WSL ASAN 零泄漏；clang-format 三文件

### #418 sema/check/接口系测试改写

- [x] test_sema_check.cpp 构造/assign/鸭子互赋用例：带钩子/方法 struct 用例改 class；**四条绕过缺口用例改写为「class 场景报类型错误」**（proposal US-02 验收）
- [x] interface 用例、`...` 嵌入用例、struct-members 一等公民重构面用例改写
- [x] conformance/ 自声明用例集同步（.cx + test 块）
- [x] 验收：该组全绿；US-02 绕过链消失断言成立
  > **实现缺口两处随批修复（2026-12-07）**：
  > ① `check_class_install_methods` 签名求值 report 0→1——class 方法按设计不走
  > exec-1 声明期通道（exec_stmt_class：方法/钩子不入 exec 值层），struct 侧由
  > exec-1 检查的「签名中类型声明先于使用」职责由 install 承担（register 循环
  > 时序等价）；AliasInMagicSignatureRequiresDeclarationBeforeUse 切 check 层
  > 消息 `undeclared type 'SA'`。
  > ② `check1_run` class 方法体循环设置 `current_class_type`（检查完恢复）——
  > #412 可见性门的类内留缝原依赖该字段，但全库无赋值点（批前 check-1 不 walk
  > 类方法体故无害）；本批方法体纳入后类内 `self.x` 误报 private，批3测试
  > Lifecycle/MagicAssign 两例暴露。
  > 测试适配一处：MagicAssignNotUsedForCompoundAssign `__add__` 返回体具名字段
  >构造 `.CA{...}` 改 `i32` 返回（class 有 `__init__` 时具名字段构造被拒系
  > #411/#413 既定协议，非本批回归）。全量 3177 绿 + WSL ASAN 零泄漏。

### #419 exec/引擎/管线系测试改写 + 存量扫描清零

- [x] test_exec.cpp/test_engine.cpp/test_pipeline.cpp 等带 func 成员 struct 用例改 class
- [x] grep 扫描 `struct.*func|__init__|__dispose__` 等组合在 struct 声明中的残留——**零残留为完成标准**
- [x] 验收：**全量 gtest 绿**（全库）；此为批 2 收尾硬标准

**#419 收口归因（2026-12-07 完成）**：

- test_exec / test_engine / test_pipeline 三文件经精确多行扫描器
  （struct 声明块内含 func 成员/生命周期钩子/运算符钩子组合）**零命中**
  ——#421/#422/#423/#431/#432/#433 各批已消化完毕，本项无遗留。
- 残留扫描全库结果（awk 结构化扫描，FILENAME:FNR 精确定位）：
  - **tests/*.cpp 共 28 处**，全部为已裁决保留项（见下），**可改写残留为零**：
    - test_pass_n5.cpp 15 处：#417/#432 批裁决保留（值语义 self
      `func __init__(self: Plain, ...)` 为 struct 通道专属，class 定稿为
      钩子必须指针 self + #410 四钩子合成；保守直通面/嵌套 RAII 递归
      依赖 struct 通道行为），注记均在各例注释在位。
    - test_pass_n2.cpp:179 / test_pass_n3.cpp:62 / test_pass_n4.cpp 六例：
      本批补齐「批 2 #419 归因」注记——锁定 N2/N4 **struct 方法通道**
      （条目化豁免、方法搬运、"S.m" 结构化键定夺）现行输出；class 方法
      全局化采用「容器名+id」命名协议（#425 裁决），已由 #426/#427 的
      class golden 独立覆盖。随 #420 struct 删除批一并处置。
    - test_sema.cpp:778 / test_sema_check.cpp:4263/4436/4483 四处：
      cunion disposable 禁令 struct 观察位 + form 2 隐式构造四槽 +
      具名字段构造/匿名源形态——#417 批裁决保留，注记在位。
  - **conformance/ 共 18 处**（03-declarations×4、03-magic×9、
    04-statements×1、06-generics×1、09-metadata×2、11-testing×1）：
    自声明语言 conformance 快照，struct+func 语法现行合法且套件通过；
    按「分批重写共享组件删除须推迟到切换批」纪律，随批 3 #420
    struct 收死时一并切 class（届时 struct+func 报错，conformance
    必须同步切换）。
  - examples/ 无命中。
- 验收：全量 gtest 3177 绿 + WSL ASAN 零泄漏 + clang-format。

**批 2 收尾**：全量绿 + ASAN + format。✅（2026-12-07 达成，批 2 收官）

---

## 批 3：struct 三表删除 + 门禁收口

### #420 struct 三表能力删除

- [x] struct.c 删除 attribute/method/subtype 三表语义（字段表保留）；struct meta 纯化
- [x] grep 全量审计 struct 三表隐式依赖（纪律：分批重写共享组件删除须推迟到切换批——本批即切换批）：跨模块方法调用 attributes 依赖、N4 全局化、member_call 退化分支逐点核查
- [x] struct 声明出现 func 成员/属性/子类型 → 语法/语义层报错（parser 能力开关收死 + check 通道双保险）
- [x] struct 钩子声明报错（生命周期钩子宿主仅 class）；struct 运算符重载声明报错
- [x] struct 运算全部内建维持（魔法方法派发面 class 独占确认）
- [x] 验收：delta-spec REMOVED 三项（三表能力/运算符重载/鸭子参与 class）；5.5 MODIFIED-1（struct 声明钩子报错）
- 测试：struct 纯化负面用例组（func 成员/pub/钩子/重载全报错）

> **#420 实现注记（2026-12-08 收口）**：
> - **三表物理删除**：struct.c attribute/method/subtype 通道删除，共用三表
>   类型迁 class.h 改名 `clux_class_*`（engine/class.c 独占宿主）；exec 侧
>   `exec_expr_struct_decl_impl` 的 pass C attribute/method 收集段删除
>   （expr.c -177 行）；context.c 双宿主装表通道收敛为 class 单宿主。
> - **门禁文案**：parser `read_member` 能力开关收死（struct 走
>   `allow_method_member=false`），裸/带装饰器 func→"struct cannot
>   declare methods; use 'class'"、var→"struct cannot declare
>   attributes; use 'class'"（仍解析整段保错误恢复）；struct extends →
>   "cannot extend '%s': only class extends class is allowed"（phase_a）。
> - **mount 帧保留理由**：`mnt_visit` 的 STMT_STRUCT 帧不再产出 "S.m"
>   方法键（struct 无方法表），但保留帧本身作 children 遍历前缀限定与
>   过渡期防御——`mnt_fix_member_call` 宿主判定收死为 CLASS-only
>   （镜像 exec_magic_is_host）。
> - **check/N5 谓词源对齐三修复**（改写测试时暴露的真 bug）：
>   ① phase_a.c `pa_hook_ptr_type` 合成指针类型改为渲染 "*B" 文本
>   （原来挂空导致 N5 帧内改写读不出基类型）；② phase_c.c
>   `pc_hook_member_split` synthetic 守卫拔除（class 成员平铺趟产出的
>   synthetic id 叶被误拦）；③ check1.c `check_implicit_init_hit` 加严：
>   `param_count==2` 且恰一值参 + `clux_type_equal(source, 值形参)`
>   判据（原宽松谓词使 class 宿主下 form 2 名字源隐式构造假放行）。
> - **context.c kind 措辞参数化**：`struct_fields_valid`/
>   `struct_tables_valid` 加首参 kind，class 侧装表校验失败不再误报
>   "struct 'X' ..."（class/struct 两侧复用同一校验函数）。
> - **零残留清单**：`clux_struct_attr|clux_struct_method|clux_struct_subtype|
>   struct_is_method|struct_get_attr|install_struct_tables` 等旧名 grep
>   src/include 零命中；测试面 56 失败用例四类归因全收口
>   （A 33 宿主切 class / B 6 golden 退化展开 / C 13 两阶段
>   `exec_class_decl_of` 通道 / D 2 归因豁免），全量 3176 绿。
> - **flaky 处置（生产修复）**：`RerunKeepsSameText` 第 2 轮 ~3% 假失败
>   （`var x: i32` 错误标注）根因 = 类型结果表（§8.5）按节点指针为键、
>   跨 `pipeline_run_upto` 复跑残留 + 新树节点 malloc 地址复用假命中
>   `mnt_var_fixup` 兜底。修复：`sema_clear_type_results` +
>   `pipeline_run_seq` 轮入口清表（清入口不清出口，轮后查询不受影响）；
>   300 次循环零失败验证。
> - **留后续批次注记**：(a) class subtype 三表非法输入暂无校验通道
>   （`install_class_tables` 不收 subtypes，类型级 install 纯拷贝）——
>   #421 门禁终态核查已过，落点随 #424 FFI 非平凡门禁批定夺
>   （trivial 谓词统一后 subtype 表只服务 extends 链，非法输入
>   = check1 可见性诊断域）；(b) `clux_class_decls_equal` 已裁决删除
>   （2026-12-07 裁决②，#421 实现注记录归档）。
> - **负面用例组**：sema 层 struct extends 拒绝已有（test_phase_a.cpp
>   L1339）；parser 层 6 条负面用例补齐（test_expression.cpp struct 纯度
>   门禁专区）：裸/装饰器 func、裸/装饰器 var、cfunc、`__init__` 钩子
>   ——各恰 1 条错误 + 恢复后成员共存断言（按 kind 扫描，零位置断言）。
>   终态全量 **3182/3182 PASSED**。

### #421 exec 派发宿主收口 + 门禁终态确认

> **#421 范围收窄注记（2026-12-07 裁决）**：宿主门禁的 **class 生效半边**
> 已前移至批 2 开头落地——magic/member 派发通道（exec/magic.c、exec/call.c、
> exec/expr.c construct、check1.c check_magic_*）宿主判定从 STRUCT-only 放宽为
> STRUCT|CLASS 双宿主，class 值构造通道（clux_context_create_class）同批落成；
> check 侧 ClassMagic* 四用例（__deref__ 链/__add__/__slice__+__len__/#len）固化。
> 本任务收窄为 **struct 拒绝半边 + 终态核查**。

> **#421 实现注记（2026-12-08 收口）**：
> - **门禁终态核查**（三项全过）：①struct 宿主拒绝——struct 纯度门禁在
>   parser 层（#420 负面 6 例：裸/装饰器 func、var、cfunc、`__init__` 钩子
>   一律报错）+ engine 层 struct 声明无 method/attribute/subtype 通道
>   （三表已删，共存分支随删除消失）；②泛型约束 interface 满足者 struct
>   拒绝——满足判定走 class 三表 extends 链，struct 无表必然不满足；
>   ③鸭子域收窄 = struct↔struct 字段表判等（含 class 字段对端拒绝，
>   #414 门禁 + 本批递归通道双保险）。
> - **非平凡 struct 互赋递归通道落地**（裁决① 2026-12-07）：N5 为非平凡
>   struct 合成 `$copy$T`/`$assign$T` 模块级函数（与 `$dispose$T` 同构，
>   mode 参数化基建 n5_life_mode_t 三模式）。var 槽命中 N5_LC_SYNTH_COPY
>   退化、assign 槽 STMT_EXPR(EXPR_ASSIGN) 顶层改写 `$assign$T(l.&, r.&)`。
>   合成体内：class 字段走全局化钩子直调 `$f$N(self.f.&, o.f.&)`（与
>   var 槽 golden 行为一致，register 递归跳过 COPY/ASSIGN 的 CLASS 字段
>   防死代码 `$copy$C`/`$assign$C`）；非平凡嵌套 struct 递归
>   `$<mode>$F(self.f.&, o.f.&)`；平凡字段 `self.f = o.f` 直赋（STMT_EXPR
>   包装）。phase_c 层1 豁免：`$copy$`/`$assign$` 前缀直名识别跳过
>   fixpoint 查找。
> - **`clux_class_decls_equal` 删除**（裁决② 2026-12-07）：生产零调用方
>   死代码，engine/class.h/class.c 声明+定义+test_engine.cpp 测试同步删。
> - **测试**：golden 4 用例（主用例 var+assign 槽全链断言 + 幂等 2 轮 /
>   平凡 struct 负例零追加 / assign 右值非 name-form 不改写 / 嵌套递归
>   Inner→Outer 登记序）。合成体实跑暴露并修复三真 bug：钩子指针形参
>   缺 `.&` 包裹、平凡赋值裸 node 触发 unparse loc-text 残句回退、
>   register 递归漏跳 CLASS 字段产出死代码包装体。
> - **exec 端到端记待办**：source→pipeline→exec 全模块运行通道不存在
>   （`clux run` 占位未实现；模块级 var 初始化器限编译期可知=#292），
>   且 exec_stmt_func 单遍动态注册 + N5 合成体附加 PROGRAM 尾 = 模块级
>   调用点必然先于合成体注册（当前语言面不可达，非 bug）。手工 AST
>   复刻合成体调用链等于重新实现 N5，测试价值低。harness 留待 `clux run`
>   落地批次（入口 main 语义）一并建立。
> - 终态全量 **3186/3186 PASSED**（基线 3182 + 本批 4 例）+ WSL ASAN
>   重建后 **3186 零泄漏 PASSED**。

- [x] method 派发/魔法方法派发宿主门禁终态：struct 声明一律报错（若 #414 已实现共存窗口报错，本任务核查终态 + 删共存分支）
- [x] 泛型约束 interface 满足者终态：struct 拒绝
- [x] 鸭子互赋域终态确认：`struct_safe_cast` 对端含 class 拒绝；鸭子域 = struct↔struct 字段表判等；非平凡（含 class 字段）struct 互赋执行走递归通道（class 字段经钩子、平凡区段 memcpy 块）
- [x] 验收：proposal US-01 验收全条目（含平凡/非平凡鸭子互赋分流断言）
- 测试：test_sema_check.cpp 鸭子域收窄终态用例 + 非平凡鸭子互赋执行断言（递归通道断言落 test_pass_n5.cpp golden 四用例）

### #424 FFI 声明层非平凡门禁 + `*void` 通道（2026-12-05 裁决）

> **2026-12-05 裁决**：FFI 函数声明层（`cfunc`/`extern` 签名）拒绝非平凡
> 类型形参/返回值——判定统一走 #408 trivial 正交字段（与 cunion 门禁
> 同一谓词）；**内部实现不禁止**（clux 侧包装函数体内可操作非平凡，公开
> 签名必须平凡）。`*void`（指针恒平凡）是非平凡数据跨 FFI/线程边界的
> 显式通道：堆上 class 对象 = FFI 申请 `*void` → `as *T` → 手工调
> `__init__`；释放反向 `__dispose__` → `as *void` → FFI free；多线程传
> class 同理经 `*void`。旧条款「FFI 边界拒绝需要析构的类型」（白皮书
> §4.17.6/P2c）被本裁决收窄为非平凡超集。

- [x] check 层 cfunc/extern 签名门禁：形参与返回类型 `!clux_type_is_trivial` → 报错（诊断提示 `*void`/`*T` 通道）；check1 与 exec 两侧消息逐字一致（沿用 #414 双侧模式）
- [x] disposable 谓词删除统一 trivial（2026-12-05 裁决：平凡性标志取代 disposable）：非平凡 ⊇ 需析构（class 一律非平凡），check1.c §4.17 谓词与 pass_n5_anon_raii.c 同构谓词统一改走 `!clux_type_is_trivial`，重复 disposable 分支删除
- [x] 白皮书 §3.13/§4.17.6/§5.11 已按裁决改版（本批已回写），实现落地后核对验收用例与文档无漂移
- [x] 验收：delta-spec 5.16.5-7 三条验收条件
- 测试：`extern cfunc f(g: Guard): void` 报错 / `*Guard`/`*void` 合法 / 包装函数体内操作非平凡合法

> **#424 实现注记**：
> - check1.c FFI 三处门禁（cfunc 形参/返回 rtype/extern var）统一改走
>   `!clux_type_is_trivial`，消息统一为 "FFI boundary rejects non-trivial
>   type '%s': C ABI cannot move clux objects; pass '*%s' or use the '*void'
>   channel instead"；cunion 成员 disposable 分支与模块级 var 禁令同批统一
>   trivial；`sema_type_needs_dispose` 谓词删除（零残留）。
> - **exec 单侧归因**：exec 分派表 STMT_EXTERN_CFUNC/STMT_EXTERN_VAR 为
>   NULL（exec 边界在函数体，#133 架构），FFI 门禁天然只在 check1 一侧；
>   "两侧消息一致"仅在 cunion 域门禁成立（check1 vs exec/expr.c 同文案）。
> - **N5 合成谓词保留裁决**：pass_n5_anon_raii.c 的
>   `n5_type_needs_dispose` 不改 trivial——它与 N5 hooks 登记表配对
>   （合成体定义与调用点必须一致），换 trivial 会给未登记钩子的非平凡
>   类型生成悬空的 `$dispose$T` 调用。任务原文"同构谓词统一改走"的
>   实际落点仅限 check1.c 诊断面。
> - **void 短路修复**：`clux_type_is_trivial` 入口对 CLUX_TYPE_VOID 直接
>   返回 true——void 永不 seal（#133 不完整类型），但 FFI 返回类型等
>   签名位置消费此判定，须绕过 seal 前置契约。
> - 测试面：RaiiRejectsModuleLevelNonTrivialVar / RaiiFfiBoundaryRejectsNonTrivialTypes（改写）+ RaiiFfiPointerChannelAllowsBorrowedNonTrivial /
>   RaiiFfiWrapperBodyAllowsNonTrivialOps（新增），全量 3188 绿。

**批 3 收尾**：全量绿 + ASAN + format。

---

## 批 4：文档回写收口

### #422 白皮书章节回写

- [x] docs/whitepaper/03-declarations：struct 声明删 method/attribute/subtype 成员语法；新增 class/extends/pub 完整章节；`...` 嵌入规则收窄
- [x] 白皮书 §3.15 生命周期钩子：宿主 struct → class；鸭子互赋域收窄条款；到位构造源形态收窄（修订批F-3 铺平协议叙述）
- [x] 白皮书魔法方法章节：宿主归 class；interface 章节：仅约束 class
- [x] 验收：文档与 delta-spec 5.16 逐条对应无漂移

> **实现注记（批4收口）**：回写覆盖 9 个白皮书文件——
> 01-lexical §1.4 关键字表（补 class/pub，字母序重排）；02-types §2.13
> （class 类型身份判等 + 平凡性类型构造期推导段）；03-declarations
> §3.5/§3.5.1/§3.5.2/§3.15（struct 纯数据 + class 章节 + §3.15 钩子宿主
> 全量 class 化 + 构造源形态二分）；04-statements §4.2/§4.17（魔法赋值
> 宿主 class 化 + V 示例位置式构造 + disposable 谓词术语退休为非平凡）；
> 05-expressions §5.9/§5.10/§5.11（魔法方法宿主 class + 匿名构造物化
> 三连 + class 字段槽出生受限 + *void 通道对齐 §4.17.6）；06-generics
> §6.5/§6.8/§6.9（约束满足域仅 class + Box/File 示例 class 化与位置式
> 构造）；09-metadata 全节（装饰器位置 + 字段属 struct/class、方法属
> class + get_method_metadata 示例）；11-testing（mock_method 类型级
> 替换 class 方法）。delta-spec 5.16.1-8 + MODIFIED 5.1/5.5/5.8/6.2 +
> REMOVED 三项逐条对照零漂移；示例自违反自查完成（class 具名字段构造
> /前缀 & 均已修正）。

### #423 SDD 全量合并 + conformance 收口

- [x] delta-spec.md 合并回 codespec/specs/spec.md（ADDED 5.16 + MODIFIED 5.1/5.5/5.8/6.2 + REMOVED 三项 + 术语表同步）
- [x] delta-design.md 合并回 codespec/specs/design.md（模块清单 engine/sema 职责行 + §2/§3/§4）
- [x] docs/sema-design.md 受影响章节（钩子合成/构造改写/铺平收窄落点）同步
- [x] 里程碑收口验证：全量 gtest 绿（M4 完成标志：全量绿 + ASAN 零泄漏 + format 清洁）
- [x] 记忆回写：项目记忆更新（架构分离落地决议 + class 四批结构终态）

> **实现注记（#423 收口）**：
> - spec.md——§5.16 全节插入（5.16.1-5.16.8 标题降一级适配全量结构）；
>   MODIFIED 5.1（关键字表 + struct 成员收窄）/5.5（钩子宿主 + 到位构造
>   收窄）/5.7（装饰器宿主 class 方法 + struct·class 字段）/5.8（魔法方法
>   class 宿主）/5.12 条款3（class 方法体闭包）；REMOVED 残留清理两处；
>   术语表 7 行；§6.2 表 5 行。
> - design.md——§1.1 决策表加架构分离行 + §1.2 engine 组件加 class；
>   §2.3 struct 纯化改写 + class/平凡性/cunion 域三行；§2.5.2 源文件表
>   phase_a/N4/N5 行更新；§3.2 type_t 补 trivial；§4.2 RAII（trivial 门禁
>   + 构造源二分）；§4.3 装饰器宿主；新增 §4.6 架构分离章（十决策表 +
>   两张 mermaid + 2 开放项）；基线数字 2921→3188（§2.6/§4.5）。
> - sema-design.md——§2 架构图 Stage A/B 行更新；§3 新增 class 域变换族
>   四步（extends ②c/钩子合成/位置构造改写/成员平铺 ②e）；§4 N4 改写
>   （方法全局化 + 平铺趟 + N2 豁免 + 双宿主）、N5 补构造源二分 + trivial
>   分流；§13 源文件表三行同步；"struct 方法"术语零残留。
> - 验证：Windows 3188 绿 + WSL ASAN 3188 绿零泄漏（PASSED 末行）；改动
>   全为 markdown 零 C 代码，format 无波及面。
> - delta-spec/delta-design 合并检查清单全勾；delta-design §7 插件高亮项
>   经 grep 核实已由 #415 落地（勾选 + 注记）；开放项余 2（extends 链环
>   检测、__init_copy__ 鸭子互赋调用形态）。

### #444 非平凡鸭子互赋 + 构造源按字段分流（2026-12-08 用户裁决）

> **裁决原**：关于 memcpy 绕过 class 的问题，当结构体内有非平凡的
> class 时，应该退化为其他地址段 memcpy + class 字段走正确性的钩子，
> 实际上非平凡只是在具体的字段上要求严格相等，例如
> `struct A { a: i32; b: T; c: i32; };` 其中 T 是类，那么他自然可以接受
> `.{123, .T{}, 234}` 这种非平凡鸭子类型而不是直接拒绝（逐字段赋值）。

- [x] #444a 批次前置：全管线冒烟（check+exec）实证 duck 构造/互赋今日行为
- [x] #444 批次0：check-1 DFA 形态级修复（src/sema/check1.c，前置）
- [x] #444 批次1：非平凡鸭子互赋——n5_assign_rewrite 赋值槽改写 +
  n5_types_duck_equal 鸭子判等 + 跨型 `$assign$<dst>$<src>` 合成体
  （跳过宿主钩子纯字段转交，src/sema/pass_n5_anon_raii.c）
- [x] #444 批次2：构造源按字段分流——匿名位置源 ANON_FIELDS 逐字段
  构造（undefined 起底 + 平凡直赋 + class 字段 `__init_copy__` 转交 +
  非平凡 struct 字段 `$copy$F`；ANON_COPY 用户钩子三连优先）
- [x] 测试：三冒烟 expect 固化 + 具名位置构造负例（P9 mixed 拒绝基线）
  + 幂等复跑用例 + 两资格拒绝负例（元素数不匹配/嵌套匿名落 nonamed）
- [x] 文档回写：白皮书 03-declarations §3.5（跨型鸭子互赋条款）+
  §3.15（按字段分流 + 钩子选择表加匿名位置源行）；delta-spec
  5.16.5-3/-6 增补；delta-design §5.2 mermaid + §7 开放项勾选

> **实现注记（#444 收口，2026-12-08）**：
> - 批次1 改写门槛：纯 `=`（复合赋值不改写）、两侧 name-form、左类型
>   STRUCT 且非平凡；右类型异名经鸭子判等放行改写跨型
>   `$assign$<dst>$<src>(left.&, right.&)`。DFA 置位由 phase_c 层1
>   豁免的 `$assign$` 前缀承接；kind 换 EXPR_CALL 单遍封口（幂等）。
> - 批次2 资格：匿名位置源元素为常量/已有值/嵌套构造（不含再嵌套
>   匿名）；不满足落既有 nonamed 具名化通道。具名位置构造
>   `.T{...}`（无 `__init__` struct）维持 P9 mixed 拒绝（设计现状，
>   负例固化）。
> - 验证：Windows 全量 3198 绿（基线 3192 + 6 新例）+ WSL ASAN 3198
>   零泄漏（PASSED 末行）+ clang-format 清洁。
> - 落点：src/sema/check1.c + pass_n5_anon_raii.c +
>   tests/test_pass_n5.cpp + test_phase_c.cpp。

---

## 任务依赖关系

```text
批1: #406(parser) → #407(engine) → #408(trivial) → #409/#410/#411(语义期三任务, 依赖#407/#408)
                                      #412(check1, 依赖#406/#409) → #413(N5收窄) → #414(域门禁) → #415(插件)
批2: #416 → #417 → #418 → #419   (依赖批1全绿；组间可部分并行，#419 收全量)
批3: #420 → #421                  (依赖批2完成)
批4: #422 → #423                  (依赖批3完成；#423 为全局收口)
```

- 关键路径：#406 → #407 → #408 → #409/#410 → #412 → #413 → 批2 → #420 → #422
- 可并行：#411 与 #409/#410（同层语义期，改写点不同）；#415 独立于 #412-#414

## AI Agent 执行指引

1. **按顺序执行**：遵循依赖关系；批内任务按编号序推进。
2. **参考文档**：业务规则 `delta-spec.md`（§5.16 编号在任务验收栏引用）；技术设计 `delta-design.md`（§2.1-2.8 决策编号）；全量 `codespec/specs/spec.md` + `design.md`。
3. **工作区预警**：当前 git 工作区有未提交改动（src/sema/check1.c、pass_n5_anon_raii.c、test_pass_n5.cpp、test_sema_check.cpp）——批F 收口批（0d14f3b）相关，开工前与用户确认提交或基线。
4. **每批收尾硬标准**：全量 gtest 绿 + WSL ASAN 零泄漏 + clang-format 清洁；提交粒度 = 单任务一提交（沿用既有 feat(sema)!/fix(exec)! 风格）。
5. **构建纪律**：新增源文件（class.c）须 touch CMakeLists.txt + `cmake -B build`；禁止根目录 `cmake .`；禁止 `--clean-first`。
6. **测试纪律**：测试临时文件用 CLUX_TEST_TMP_DIR（build/tmp）；unparse 断言用 EXPECT_STREC 防回退掩盖；死亡测试注意 LSan 豁免先例。

## 约束

- 任务粒度 0.5-2 天/任务；每任务具体到文件级（已标注）。
- 每个任务验收标准引用 delta-spec 条款编号（可追溯性）。
- 每条业务规则至少一个测试用例（§5.16.1-5.16.8 验收条件全覆盖于批 1 任务）。
- 共存窗口纪律：批 1-批 2 期间 struct 三表与 class 双轨仅是实施中间态，不构成兼容层承诺；批 3 终态 = struct 无三表无钩子无重载。

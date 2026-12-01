# US202611280001 任务清单（sema 归一化管线重排）

> 本文档作为 AI Agent 的输入，拆解为可执行的开发任务。
> 行为契约依据：delta-spec.md（四段模型 5.10-5.13、6.7 阶段边界形态契约表）。
> 技术设计依据：delta-design.md（四段模型设计决策，唯一权威设计输入）。
> 现有 sema（单遍融合 emit 克隆 + ~10 通道）当作不存在完全重写；一次性替换无双轨。
>
> **架构修订（2026-11-28 用户裁决）**：原 S1-S9 线性 pass 链推翻，改为四段模型——
> 语义期（check-1 & exec-1 复合交织至不动点）→ 归一期（N1..N5 纯形态线性
> per-pass）→ 检查期（check-2 结构检查）→ 输出期（纯克隆）。批次序列相应重排；
> T1 骨架批成果（runner/pass_ctx/verify/golden/synthetic loc）机制全部保留复用。

---

## 通用验收标准（每批必过，下文不重复）

1. 该批 golden/语义事实断言测试绿（EXPECT_STREC 精确断言，禁止 loc-text 回退）
2. 产物无关 gtest 全程保绿：tests/test_parser*.cpp、test_engine*.cpp、test_exec*.cpp
3. WSL ASAN 零泄漏：`wsl bash -c "cd /mnt/d/projects/clux && ASAN_OPTIONS=external_symbolizer_path=/usr/bin/addr2line:detect_leaks=1 ./build-asan/clux_test"`
4. 构建：`cmake --build build -j 8`；新增源文件后 `touch CMakeLists.txt && cmake -B build`（禁止根目录 `cmake .`）
5. 每批一次独立提交（提交身份 aserjoker，**提交需用户明示**）——即天然回滚点

## 通用纪律（每批遵守）

- 全部堆内存经 allocator_t 统一通道；arena 的块内存同样经 allocator_t 分配
- 所有权感知 clone：拥有深克隆/借用浅拷贝，禁止 memcpy
- synth_seq 每取号单元独立计数器从 0 起，单元内单函数取号
- **exec 是唯一编译期求值器**：语义计算复用 exec 函数族，禁止自建表达式求值器
- 阶段/pass 返回失败 = 诊断已报，runner 立即中止并命名阶段/pass
- 旧产物文本断言不作兼容约束（切换批全部重写）；中间批次不动 test_sema*/test_purity 既有断言
- **架构矛盾处置纪律**：实现期发现架构级矛盾（阶段拆分与依赖现实冲突、
  出现为迁就架构而产生的残缺/重复实现等结构性症状）时，**重新审视整体模型，
  而非局部重排打补丁**；设计方案可以被推倒，只要论证新方案更准确或更优——
  推翻须以代码证据论证并经用户裁决，SDD 文档（delta-spec/delta-design/
  tasks/proposal）同步修订确认后再实施（本 US 四段模型修订即该纪律的实践）
- 工作流：AI 逐批实现，用户纠正设计（不写原型）；重型命令串行执行

---

## T1（B0）骨架批 ✅ 已完成（commit bb0da2b）

pipeline runner、pass_ctx、pass_arena、verify 契约框架、9 个 identity pass
占位、synthetic loc 标记、golden helper、test_pipeline.cpp、child sema 销毁
悬空 module_info 收口。**机制全部保留复用**；g_pipeline 编排表与 pass 文件
命名按四段模型在后续批重排（identity 占位文件随对应批替换/改名）。

## T2（A1）语义期地基：exec-1 编译期执行环境 + comptime var 求值迁移

**目标**：语义期引擎骨架落地——编译期执行环境 + 模块级安装驱动 + comptime
var 求值走 exec（替代 ctfe.c 直推域）+ 固化树 AST-to-AST 产出。

- [ ] pipeline 编排适配四段模型：g_pipeline 表重排（语义期→N1..N5→检查期→输出期位）；pass 文件按新命名规划（phase_a / pass_n1..n5 / phase_c / output）；runner 支持"段"级编排（语义期/检查期为复合体入口，接口形态实现期定夺，保持失败即返）
- [ ] 实现 `src/sema/phase_a.c` 骨架：phase_a_ctx_t（编译期执行环境 clux_context_t + 工作队列 + 常量表 + 轮次计数）+ 工作树原地修改 + 收敛后深克隆产固化树
- [ ] exec-1 编译期执行环境：独立 clux_context_t 实例（与运行期 VM 隔离）；**exec 函数族编译期副作用清单摸底**（IO/全局态，delta-design 待解决问题 6），发现冲突向用户提出
- [ ] 模块级安装驱动：模块级声明（名字/类型/函数）按源码序逐条安装进编译期环境（comptime 引用/装饰器表达式的求值依赖）
- [ ] comptime var 求值迁移：exec_operand 求值（支持函数调用/构造/字符串——超数值直推域）→ 常量事实入表 → 引用点折叠（值折叠规则按 delta-design 2.2，不可字面量化报错文案实现期验证）→ 定义标删
- [ ] verify 契约表按 delta-spec 6.7 重排（语义期出口/N1..N5/检查期/输出期行）；本批填语义期出口契约的 comptime var 部分
- [ ] sema final arena 槽落地（delta-design 2.5）：产树后不悬空
- [ ] 新增 `tests/test_phase_a.cpp`：语义期整体 golden（comptime var 折叠：数值/布尔/字符串/构造/函数调用初值）+ 常量事实断言 + 幂等回归
- [ ] ~~ctfe.c 直推域删除~~ → **挪至 T12 切换批执行**（2026-11-28 修订）：调研证实旧 sema 的
  const_defs/prune 收集器直接调 sema_ctfe_eval，本批删除将迫使旧链路切 exec-1，其中
  lookup 失败文案（"use of undeclared identifier"≠旧断言 "'y' is not a comptime
  value"）与模块级 var 安装边界（普通 var 入 exec-1 环境会让 `comptime var X = y`
  语义翻转为求值成功）双重违反"中间批次旧 sema 完整可用 + test_sema* 断言保绿"纪律。
  本批 phase_a 走 exec-1 求值，ctfe.c 原样保留供旧通道，T12 随旧链路整体退役删除。

**验收**：comptime var 折叠 golden 绿（含超直推域用例）+ 产物无关 gtest 绿 + ASAN 零泄漏。

## T3（A2）语义期：comptime if/foreach 剪枝 + 装饰器求值应用

- [ ] comptime if：exec-1 求条件（任意编译期表达式）→ 剪枝决策（else-if 链递归；假臂无 else 整条摘除；条件求值 error → ERROR diag 中止）
- [ ] comptime foreach：exec-1 求迭代域（tuple 字面）→ 逐元素展开（迭代变量挂起态替换）；iterable 不可求值/迭代变量形态违约 → ERROR diag（沿用现行诊断文案）
- [ ] 装饰器求值应用（非泛型）：exec_apply_decorator 协议——求值为 func → clux_context_invoke 包装改写；标记值 → 透传消费；求值 error → ERROR diag 中止
- [ ] 值折叠规则实现期校正回写 delta-design（关闭待解决问题 5）
- [ ] tests/test_phase_a.cpp 扩展：if 剪枝/foreach 展开/装饰器应用 整体 golden + 事实断言 + 幂等回归
- [ ] verify 语义期出口契约补全（无 comptime if/foreach 构造）

## L（语言变更批）声明/定义分离 + 废除块级提升

**依据**：delta-spec 5.14（行为契约）/ delta-design 2.10（设计决策）。
2026-11-29 用户裁决授权突破"语言语义不变"约束一次；**前置批**（T3 与 T4 之间），
完成后泛型物化（T4）在干净语义上实装。实装前先 grep 摸底块提升行为的全部依赖
用例清单（conformance + gtest），形成改写面清单后再动手。

- [ ] **parser/lexer**：`var a;`（无类型无初值）解析报错；无体 func
  （`func g(...): R;`）正式支持为前向声明（语法零新增）；**无体类型语句**
  正式支持为类型前向声明（`struct B;` / `union U;` / `enum E: i32;` /
  `type A;`——无体形态，区分残缺容错节点；enum 前向声明必须携带底层
  类型（底层类型是签名一部分，2026-11-29 定夺））；泛型语法形态照旧
  解析，无体泛型声明在 exec 语义层报错（泛型不可前向声明，2026-11-30
  修订）；comptime 变体同步
- [ ] **exec**：删除 `exec_stmt_block_hoist` 整体（pass 1a union shell /
  1b func 预定义+延迟捕获绑定 / 1c var TDZ 预注册）；无体 func = 签名安装、
  体延迟执行；无体类型语句 = 不完整类型注册（名字 + 未定局壳，
  定义点补完，重复定义报错；声明后定义前值位置报
  incomplete type，指针位置放行）；无体泛型（struct/func/interface/type
  四通道）语义层报 "cannot be forward declared"（泛型不可前向声明，
  2026-11-30 修订）；var 声明 = TDZ 注册语义重释（声明到
  定义之间引用 = TDZ 违约）；union/struct 自引用改"声明语句内名字壳
  预注册"（单语句内非跨语句）
- [ ] **旧 sema/check**：删除 check.c 块级预扫描 hoistable 预登记
  （闭包体/comptime 块豁免随之消亡）；无体 func/类型声明登记签名；
  **§8.15 收窄**：删两遍定型协议（`check_modvar_contains_addr`/
  `check_modvar_addr_is_ready`），`.&` 操作数改"源码序在前的已声明/
  已定义名字"，单遍定型；互引用指针模式报 undeclared；单语句自引用
  `var a: *i32 = a.&;`（带标注）维持合法；
  mangling 提升（代码生成提升）保留——可见性提升与代码生成提升二分，
  旧 hoist 表混载的可见性语义效果废除
- [ ] **phase_a**：无体 func 声明安装签名、无体类型声明安装不完整类型
  进 exec-1 环境；comptime var 声明/定义分离（声明登记类型不折叠，
  定义点求值折叠）；编译期 TDZ 检查（声明后定义前引用 comptime var →
  ERROR diag）
- [ ] **whitepaper**：变量声明/函数声明/类型声明章节按 5.14 改版
  （声明/定义分离、严格源码序、显式前向声明含类型前向声明形态
  （泛型不可前向声明）、闭包经 `var f: func |捕获表|(): R;` 前向声明）
- [ ] **测试面**：块提升既有用例按新语义改写（前向引用 → 报错期望；
  相互递归用例 → 加显式前向声明）；§8.15 用例改写
  （`ModuleVarAddrOfForwardReferenceIsAccepted` → 无声明报 undeclared +
  补 `var b: i32;` 声明后通过两形态；`ModuleVarAddrOfCyclesStayUntyped`
  → 互引用指针模式报 undeclared）；conformance 对应用例同步；
  新增 5.14 六条规则验收用例（含三异常场景：显式声明前前向引用 /
  声明后定义前 TDZ 引用 / 前向声明无定义 + 类型前向声明四条：B 无声明
  undeclared / 加声明通过 / 无体泛型报 cannot be forward declared /
  声明无定义报错）
- [ ] 模块级相互递归天然成立不变式固化用例（func 定义 = 签名安装 + 体延迟）

**验收**：全量 gtest 绿 + conformance 绿 + WSL ASAN 零泄漏 + whitepaper 与实现一致。

## T4（A3）语义期：泛型单态化 + 不动点循环

- [ ] 泛型调用点物化：check-1 服务演算（实参推断）→ 实例体物化拼接进树 → 实例体回灌工作队列（实例内 comptime/装饰器在实例语境再处理）
- [ ] 泛型按实例计算的装饰器随实例物化求值（装饰器 exec 通道同 T3）
- [ ] 不动点循环：轮次扫描收敛判定（无新常量/无新实例/无新决策）+ 轮次上限防御（超限 internal error）
- [ ] 语义期 synth_seq 独立取号域落地（物化实例名等合成名）
- [ ] tests/test_phase_a.cpp 扩展：物化 golden（含实例装饰器/实例 comptime/参数包与默认值沿用旧语义）+ 不动点收敛事实断言（实例清单）+ 幂等回归
- [ ] verify 语义期出口契约补全（无未物化泛型形态）

## T5（A4）语义期：check-1 全树值/表达式检查

- [ ] check.c 算法**搬运**（check_expr/check_call_value 家族：scope 树 + shadow value 演算 + 两类型判等，算法零改写）——编排为不动点收敛后的全树演算
- [ ] 装饰器签名演算保留（check_decorator 协议：包装后类型供名字登记）
- [ ] 诊断指向用户源码（源码形态固化树上，loc 天然用户态）
- [ ] tests/test_phase_a.cpp 扩展：类型不匹配/签名违约/未定义名诊断 golden；既有 check 语义用例（产物形态无关半部）保绿
- [ ] eval 失败诊断归类验证收尾（delta-design 待解决问题 5/6 关闭状态回写）

## T6（N1）控制流脱糖

- [ ] 实现 `src/sema/pass_n1_desugar.c`：
  - defer → `func |捕获| $defer$N(): void {...}` 普通局部函数（原位声明，loc 继承 defer 语句 + synthetic 标记）
  - scope defer 栈：一帧 scope 一栈；脱糖对象先放原位置、再登记进当前 scope 的 defer 栈
  - 退出点展开两层循环：大循环沿 scope parent 链到跳转边界（break/continue→循环边界；return→函数边界；块正常结尾→本帧即边界）；小循环逐帧弹栈逆序插入调用；N 由两层循环统计 defer 总数取号
  - 沿用现行 defer exit-point 定位算法经验（退出点静态可达、无需 hoisting）
  - foreach → 索引 for（iterable 求值一次 + var/裸名两形态）
- [ ] verify 填 N1 契约：N1 后无 DEFER/FOREACH 节点
- [ ] 新增 `tests/test_pass_n1.cpp`：defer golden 覆盖全退出路径（正常结尾/break/continue/return/嵌套 scope LIFO）+ foreach golden 两形态 + 幂等回归
- [ ] conformance defer 语义用例保绿作安全网

## T7a 显式化 + 不动点 id 固化批（2026-11-30 用户裁决，先于 T7）

行为契约 delta-spec 5.15 / 设计 delta-design 2.11。钩子在 phase_a check-1 成功后（固化树已定型，type_results 锚点已就位）。

- [ ] 实现 `src/sema/fixpoint.c`（+ `include/sema/fixpoint.h`）：不动点表基建——类型/函数两表分立、单点取号（`$t$N`/`$f$N`，原生/具名类型原名直用零分配）、id→{对象指针, display_name}、set_display 改写通道；挂 pipeline_t，destroy 全销毁
- [ ] phase_a 收尾挂载器：遍历固化树——var/形参/捕获/返回/CONSTRUCT 根的 TYPE 槽缺失时按 `sema_get_node_type` 查类型对象 → id 叶（LITERAL_IDENTIFIER + synthetic loc，pa_ident_leaf 前例）回填；函数定义名/CALL callee 挂 `$f$N`；字面量后缀补齐（无后缀整数字面量按绑定类型拼类型名，旧 §2.8/sema_clone_var_fixup/sema_render_strip_suffix 为移植源）；前向声明壳未 seal 不挂载
- [ ] verify 扩语义期出口契约：可推断位 TYPE 槽非空 + 无后缀整数字面量补齐 + id 单调唯一（同一对象恒同一 id）
- [ ] 新增 `tests/test_fixpoint.cpp`：id 分配/原名直用/同对象同 id/克隆存活断言 + 语义期出口 golden（TYPE 槽 id 叶 + 字面量后缀形态）
- [ ] 幂等回归：重复运行管线 id 稳定

## T7（N2）闭包退化

- [ ] 实现 `src/sema/pass_n2_closure.c`：
  - 协议吸收为 id 体系实例（delta-spec 5.15 规则 4）：退化函数走 `$f$N`（孤立移动，只改表内 display_name，调用点 id 零改写）；`$env` 首参与 `$callee` 字段协议形态保留；非零捕获 → env+callee 退化；零捕获 → 协议零捕获形态（模块级 env 恒只含 `$callee`）；含 defer func
  - Scan-A/B-C/敏感名扫描/per-site 消歧收敛为 id 直查；嵌套资格判定保留 AST 包含判定（结构化）
- [ ] **F-12 缺口修复（挂靠本批）**：struct 方法体内闭包条目
- [ ] verify 填 N2 契约：N2 后无嵌套闭包形态（全平面函数）
- [ ] 新增 `tests/test_pass_n2.cpp`：退化 golden（非零/零捕获/defer func 退化/嵌套跨层捕获）+ F-12 修复 golden + 幂等回归
- [ ] closure.c 退化算法重写完成后本批**不删**（切换批统一删除）

## T8（N3）局部提升 + mangling

- [ ] 实现 `src/sema/pass_n3_lift.c`：局部 decl 提升到模块层 + mangling（`原名$N` 独立语义域）；与退化零交互（无 Scan-A/B-C/per-site 表/按名匹配）
- [ ] **F-12 缺口修复（挂靠本批）**：深块同名提升
- [ ] verify 填 N3 契约：N3 后模块外无局部 decl
- [ ] 新增 `tests/test_pass_n3.cpp`：提升 golden（同层同名消歧/深块同名）+ mangling 稳定性 golden + 幂等回归

## T9（N4）struct 方法全局化

- [ ] 实现 `src/sema/pass_n4_method.c`：member_call → `Type$name` 自由函数全局化
- [ ] verify 填 N4 契约：N4 后无 member_call 方法形态
- [ ] 新增 `tests/test_pass_n4.cpp`：方法全局化 golden（含指针接收者/跨模块方法调用既有语义保绿）

## T10（N5）匿名具名化 + RAII 展开

- [ ] 实现 `src/sema/pass_n5_anon_raii.c`：匿名具名化 + RAII dispose/lift/unwind 展开（return 全链水位/break-continue 循环体水位/do-while continue gate/foreach 元素逐轮析构——对照既有 RAII 协议设计决议）
- [ ] verify 填 N5 契约：N5 后无匿名形态、RAII 已展开为显式析构序列
- [ ] 新增 `tests/test_pass_n5.cpp`：RAII golden 覆盖全路径 + 匿名具名化 golden + 幂等回归

## T11（C）检查期 check-2 + 输出期 + 端到端集成

- [ ] 实现 `src/sema/phase_c.c`：check.c 结构检查半部**搬运**（作用域树构建 + 顺序遍历 + DFA/TDZ/控制流），编排重写：
  - 输入 = N5 产物树（语义已固化、形态已归一、defer 已是普通 func）
  - 删除逐块预扫描/frame_body_block/Scan 放行；同名遮蔽由顺序遍历 + 作用域树自然处理（**F-12：同层同名不同种类**随删自然修复，golden 体现）
  - defer func 零特判：唯一豁免是 `$` 检查面向用户源码 loc（synthetic 标记不触发）
  - 诊断指向用户源码（合成节点携带原源码 loc 透传）
- [ ] 实现 `src/sema/pass_output.c`：输出期纯克隆 final 树 → program_t（内存来自 out_allocator）+ **id 消解器**（id 叶 → 不动点表最终展示名写回，delta-spec 5.15 规则 6）；完成后按 final arena 槽契约销毁
- [ ] verify 填检查期/输出期契约（按 6.7 表）+ 输出边界 id 前缀残留扫描（`$t$`/`$f$` 叶逃逸报形态违约）
- [ ] **check-1 ∪ check-2 = 原检查集的并集验证**：端到端用例逐条映射原检查项（delta-design 2.4 防漏检论证落地）
- [ ] 新增 `tests/test_phase_c.cpp` + `tests/test_output.cpp`：结构检查诊断 golden + 端到端 golden（源码 → 全管线 → program_t 形态断言，覆盖 defer/闭包/泛型/RAII 全特性组合样本）
- [ ] program_t 数据结构与下游消费协议零变更验证
- [ ] bail -2/-3/-4 诊断语义保留验证（达成路径为 N2 结构化判定）

## T12 切换删除批：重接线 + 断言重写 + 删旧通道

**前置**：T1-T11 全部完成。本批一次性切换，破坏性大，严格按序执行。

- [x] `src/sema/sema.c` 门面重接线：sema_walk → pipeline_run(语义期→归一期→检查期)；sema_emit → pipeline_output(输出期)（错误未清返回 NULL 同现状）；sema_create/destroy 不变
- [x] 旧产物断言全部移除重写（**以设计为准绳，不移植旧期望**）：tests/test_sema*.cpp、tests/test_purity.cpp 中 expect_sema_text 期望 → 按输出期产物新形态重写；测试文件按功能内聚重组
- [x] 运行期 exec 的 decl 装饰器应用通道收编评估：语义期已消费的装饰器通道去留（随融合通道一并评估，发现语义冲突向用户提出）——定案非问题：exec 装饰器通道只消费运行期装饰器，与语义期通道正交
- [x] 删除旧通道文件/结构：src/sema/clone.c 十通道、closure.c 兼容层、check.c（算法已拆入 phase_a/phase_c）、lift.c、dispose.c、render.c 按语义归入新文件后删除；Scan-A/B/C、per-site 表、逐块预扫描、frame_body_block、bail 按名匹配语义码、ctfe.c（A1 已删则验证零残留）
- [x] `git grep` 零残留验证：clone_env、per-site、Scan-A/B/C、逐块预扫描、sema_ctfe、`$closure$`/`$callee$` 旧协议名（已被 `$f$N` 内部 id 吸收）等旧术语在 src/ 下零命中
- [x] 全量绿：新断言全量 gtest + conformance 语义用例（2921 tests Windows 全绿）
- [x] WSL ASAN 收尾零泄漏（全量）（2921 tests WSL ASAN 零泄漏）

T12 补充记录（2026-12-01）：
- 乱码 bug 修复：phase_a 四处树借用文本（折叠字面量 ×2、泛型实例名 ×2）原落 pass arena，链交替销毁后 loc 悬空 → unparse 读 freed 堆块（нннн 乱码）。修复 = pa_text_arena helper 统一投 mount_arena（pass_synth_name 同款协议）。回归锚点：PassOutputTest.ComptimeFoldAndGenericMaterializationGolden（final 树 + 产物双态精确断言）。
- SemaPurityTest 按新契约重写：nonamed var TYPE 槽豁免（N5 定稿——construct TYPE 承载）；"." member call 放行 $callee 协议（N1/N2 定稿终态）。
- clang-format 全部新增/修改源文件；format 后重建重跑全量绿。

## T13 文档收尾批

- [x] docs/sema-design.md 按四段模型全面改版（架构章节 + check-1/check-2 分工 + 语义期交织机制）——全量重写为 14 章权威设计（2026-12-01）
- [x] 合并 delta-spec.md → 全量 SPEC.md；合并 delta-design.md → 全量 DESIGN.md（合并检查清单逐项打勾）——codespec/specs/spec.md（新增 5.10-5.15/6.7、术语表改版、3.3 图替换、4.4 双 emit 禁令删除、5.2/5.3 重写、6.1 synth_seq 行、基线 2921）；codespec/specs/design.md（§1.2/§1.3/§2.5 四段模型重写、§3.1-3.3/§4.1/§4.5 同步）；两份 delta 合并检查清单全部打勾
- [x] 旧通道术语在 docs/ 下清理（通道等历史术语退役）——grep 验证：whitepaper 零残留（"没有块级提升"否定式表述为 L 批改版产物）；sema-design.md 仅存历史沿革/决策对比语境（有意保留）

---

## 任务依赖关系

```text
T1 (B0 骨架 ✅)
    ↓
T2 (A1 语义期地基) → T3 (A2 剪枝+装饰器) → L (语言变更 声明/定义分离+废块级提升) → T4 (A3 物化+不动点) → T5 (A4 check-1)
    ↓
T6 (N1 脱糖) → T7a (显式化+id 固化) → T7 (N2 闭包退化) → T8 (N3 提升) → T9 (N4 方法) → T10 (N5 匿名+RAII)
    ↓
T11 (C 检查期 + 输出期 端到端)
    ↓
T12 (切换删除，前置 T1-T11 全部完成)
    ↓
T13 (文档收尾)
```

严格串行，无并行任务。T12 为关键路径唯一破坏性节点。

## AI Agent 执行指引

1. **按序执行**：T2→T13 严格串行；每批 = 完整实现 + 该批新写 golden 用例 + ASAN 周期
2. **参考文档**：行为契约 `delta-spec.md`（尤其 6.7 契约表 + check-1/check-2 分界）；技术设计 `delta-design.md`（唯一权威，尤其 2.2 语义期交织机制）；全量基准 `codespec/specs/{spec,design}.md`；语义参考 `docs/sema-design.md` §2
3. **设计纠正优先**：实现期发现设计与实际冲突（如值折叠域、exec 副作用、装饰器运行期通道收编），**向用户提出纠正方案，不自行改设计**
4. **每批提交**：该批验收三项全过后请求用户明示提交（aserjoker），提交即回滚点
5. **测试纪律**（delta-spec 5.13）：归一期 per-pass golden 双快照；语义期整体 golden + 语义事实断言；每取号单元幂等回归；产物无关 gtest 全程保绿
6. **exec 唯一求值器纪律**：任何批中发现"绕开 exec 自建表达式求值"的实现冲动，视为架构违约，停下复核

## 回滚方案

- 每批一次独立提交：回滚 = `git revert` 单批提交，不影响已完成批次
- T12 前旧 sema 完整可用（新管线只新增文件 + 占位/独立测试入口），随时可放弃
- T12 切换批若失败：revert T12 提交即回到"新管线完整 + 旧 sema 接线"状态，无半切换态

## 验证方法（总）

- 每批：该批 golden 绿 + 产物无关 gtest 绿 + WSL ASAN 零泄漏
- T11 后：端到端 program_t 契约断言 + check 并集完整性验证
- T12 后：git grep 旧通道零残留 + 全量 gtest 绿 + conformance 绿 + ASAN 收尾
- 全程：sema 公开 API 签名与 program_t 下游协议零变更

## 约束

- 语言语义不变：whitepaper 零变更、conformance 通过——**例外（2026-11-29 用户授权突破一次）**：L 批废除块级提升，改为声明/定义分离 + 严格源码序 + 显式前向声明，whitepaper 对应章节随 L 批改版（行为契约 delta-spec 5.14、设计 delta-design 2.10）
- 不做新语义功能（captured disposable unwind 等不在范围）
- 不留兼容开关/双轨（开发期新旧共存仅为 T12 前脚手架）
- 性能/内存峰值与旧实现同数量级（arena 峰值恒 2 树；语义期原地改写+克隆交付）

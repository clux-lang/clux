# US202611280001 任务清单（sema 归一化管线重排）

> 本文档作为 AI Agent 的输入，拆解为可执行的开发任务。
> 行为契约依据：delta-spec.md（5.10-5.13、6.7 pass 边界形态契约表）。
> 技术设计依据：delta-design.md（八项设计决策，唯一权威设计输入）。
> 现有 sema（单遍融合 emit 克隆 + ~10 通道）当作不存在完全重写；一次性替换无双轨。

---

## 通用验收标准（每批必过，下文不重复）

1. 该批 per-pass golden 测试绿（输入/输出双快照，EXPECT_STREC 精确断言）
2. 产物无关 gtest 全程保绿：tests/test_parser*.cpp、test_engine*.cpp、test_exec*.cpp
3. WSL ASAN 零泄漏：`wsl bash -c "cd /mnt/d/projects/clux && ASAN_OPTIONS=external_symbolizer_path=/usr/bin/addr2line:detect_leaks=1 ./build-asan/clux_test"`
4. 构建：`cmake --build build -j 8`；新增源文件后 `touch src/CMakeLists.txt && cmake -B build`（禁止根目录 `cmake .`）
5. 每批一次独立提交（提交身份 aserjoker，**提交需用户明示**）——即天然回滚点

## 通用纪律（每批遵守）

- 全部堆内存经 allocator_t 统一通道；per-pass arena 的块内存同样经 allocator_t 分配
- 所有权感知 clone：拥有深克隆/借用浅拷贝，禁止 memcpy
- synth_seq 每 pass 独立计数器从 0 起，pass 内单函数取号
- pass 返回 NULL = 失败（诊断已报），runner 立即中止并命名 pass
- 旧产物文本断言不作兼容约束（B9b 全部重写）；中间批次不动 test_sema*/test_purity 既有断言
- 工作流：AI 逐批实现，用户纠正设计（不写原型）；重型命令串行执行

---

## T1（B0）骨架批：管线 runner + verify 框架 + golden 测试基建

**目标**：S1-S9 管线骨架跑通 identity 链，per-pass 测试可直调 pass 内部 API。

- [ ] 新增 `src/sema/pipeline.c/.h`：pipeline_run（pass 链编排、arena 链管理、失败即返）、pipeline_output（S9 入口占位）
- [ ] 新增 `src/sema/pass_ctx.h`：pass_ctx_t（arena + synth_seq + engine/diag 借用 + 合成名渲染工具）
- [ ] 新增 `src/sema/verify.c/.h`：pass_verify(pass_id, tree) 形态契约校验框架（契约表按 delta-spec 6.7 建表，先建 S1-S9 全表框架，各 pass 细则随对应批填入）
- [ ] 新增 `src/sema/pass_s1_comptime.c` … `pass_s9_output.c` 共 9 个文件：本批全部为 identity 占位（读入树→产树到本 pass arena）
- [ ] **定夺合成 loc 编码**（delta-design 待解决问题 1）：复用 location_t 加来源标记 vs 最小 flag 位——实现前先向用户汇报方案再落地
- [ ] child sema 销毁悬空 module_info 陷阱收口（`sema_destroy(child)` 释放 types vec 但 module_info 仍借用的既有 bug）
- [ ] 新增 `tests/test_pipeline.cpp`：骨架单测——runner 走通 identity 链、arena 链交替/销毁、失败快速失败路径、pass_ctx synth_seq 隔离
- [ ] 新增 golden 测试 helper（测试 seam）：`golden_pass(S_k, 源码) → EXPECT_STREC(unparse(in)) / EXPECT_STREC(unparse(out))` 双快照
- [ ] `touch src/CMakeLists.txt && cmake -B build`

**验收**：identity 链全通 golden helper 冒烟 + 产物无关 gtest 绿 + ASAN 零泄漏 + 合成 loc 定夺结果回写 delta-design 3.2（关闭待解决问题 1）。

## T2（B1）S1 comptime 求值/剪枝

- [ ] 实现 `src/sema/pass_s1_comptime.c`：comptime var/if/foreach 求值与剪枝（=旧 P1 语义，exec CTFE 复用）
- [ ] 非泛型装饰器求值落点进 S1（delta-design 2.7 默认方案；实现期若发现与设计冲突，向用户提出纠正）
- [ ] eval 失败诊断归类验证（delta-design 待解决问题 2）
- [ ] verify 填入 S1 契约：S1 后无 AST_COMPTIME 系节点
- [ ] 新增 `tests/test_pass_s1.cpp`：per-pass golden（comptime var 折叠/if 剪枝/foreach 展开/装饰器求值）+ 幂等回归（同 pass 重跑两次 unparse 一致）+ 边界形态断言

## T3（B2）S2 泛型物化

- [ ] 实现 `src/sema/pass_s2_comptime` 之外的 `pass_s2_materialize.c`：泛型物化，依赖 S1 常量
- [ ] 泛型按实例计算的装饰器在 S2 随实例构建求值；非泛型装饰器 golden 单独覆盖
- [ ] verify 填入 S2 契约：S2 后无泛型未物化形态
- [ ] 新增 `tests/test_pass_s2.cpp`：物化 golden + 泛型实例装饰器专项 golden + 幂等回归

## T4（B3）S3 控制流脱糖

- [ ] 实现 `src/sema/pass_s3_desugar.c`：
  - defer → `func |捕获| $名字$N(): void {...}` 普通局部函数（原位声明，loc 继承 defer 语句；名字实现自选落合成空间）
  - scope defer 栈：一帧 scope 一栈；脱糖对象先放原位置、再登记进当前 scope 的 defer 栈
  - 退出点展开两层循环：大循环沿 scope parent 链到跳转边界（break/continue→循环边界；return→函数边界；块正常结尾→本帧即边界）；小循环逐帧弹栈逆序插入调用；N 由两层循环统计 defer 总数取号
  - 沿用现行 defer exit-point 定位算法经验（退出点静态可达、无需 hoisting）
  - foreach → 索引 for（iterable 求值一次 + var/裸名两形态）
- [ ] verify 填入 S3 契约：S3 后无 DEFER/FOREACH 节点
- [ ] 新增 `tests/test_pass_s3.cpp`：defer golden 覆盖全退出路径（正常结尾/break/continue/return/嵌套 scope LIFO）+ foreach golden 两形态 + 幂等回归
- [ ] conformance defer 语义用例保绿作安全网

## T5（B4）S4 check：算法沿用、编排重写

- [ ] 新增 `src/sema/pass_s4_check.c`：check.c 算法**搬运**（作用域树/shadow 值/DFA/两类型判等），重写编排：
  - 输入 = S3 产物树（comptime 固化/泛型物化/defer 已是 func）
  - 物化触发/装饰器求值不在 check（已归 S1/S2），只留装饰器表达式诊断通道
  - 删除逐块预扫描/frame_body_block/Scan 放行；同名遮蔽由顺序遍历 + 作用域树自然处理
  - defer func 零特判：唯一豁免是 `$` 检查面向用户源码 loc（合成节点带合成 loc 不触发，用户源码 `$` 禁令不变）
  - 诊断指向用户源码（合成节点携带原源码 loc 透传）
- [ ] **F-12 缺口修复（挂靠本批）**：同层同名不同种类、深块同名提升——删预扫描后自然修复，golden 体现修复后形态；既有同名遮蔽用例（语义与形态无关）保留保绿
- [ ] verify 填入 S4 契约：S4 后无未解析名字形态（按 6.7 表）
- [ ] 新增 `tests/test_pass_s4.cpp`：check 通过/诊断 golden（含 defer func 视角零特判、`$` 豁免通道）+ F-12 两缺口修复 golden
- [ ] bail -2/-3/-4 诊断语义保留（达成路径改为后续 S5 结构化判定，本批不动）

## T6（B5）S5 闭包退化

- [ ] 实现 `src/sema/pass_s5_closure.c`：
  - 协议沿用：`$closure$f$N`/`$callee$f$N`/`$env` 首参；非零捕获 → env+callee 退化；零捕获 → 协议零捕获形态（模块级 env 恒只含 `$callee`）；含 defer func
  - 每 pass 独立计数器 + 名字语义域隔离（`$closure$`/`$callee$` 仅 S5 产生）；verify 加合成名重名扫描，重名快速失败
- [ ] **F-12 缺口修复（挂靠本批）**：struct 方法体内闭包条目
- [ ] verify 填入 S5 契约：S5 后无嵌套闭包形态（全平面函数）
- [ ] 新增 `tests/test_pass_s5.cpp`：退化 golden（非零/零捕获/defer func 退化/嵌套跨层捕获）+ F-12 修复 golden + 幂等回归
- [ ] closure.c 退化算法重写完成后本批**不删**（B9b 统一删除）

## T7（B6）S6 局部提升 + mangling

- [ ] 实现 `src/sema/pass_s6_lift.c`：局部 decl 提升到模块层 + mangling（`原名$N` 独立语义域）；与退化零交互（新架构无 Scan-A/B/C/per-site 表/按名匹配）
- [ ] verify 填入 S6 契约：S6 后模块外无局部 decl
- [ ] 新增 `tests/test_pass_s6.cpp`：提升 golden（同层同名消歧/深块同名）+ mangling 稳定性 golden + 幂等回归

## T8（B7）S7 struct 方法全局化

- [ ] 实现 `src/sema/pass_s7_method.c`：member_call → `Type$name` 自由函数全局化
- [ ] verify 填入 S7 契约：S7 后无 member_call 方法形态（按 6.7 表）
- [ ] 新增 `tests/test_pass_s7.cpp`：方法全局化 golden（含指针接收者/跨模块方法调用既有语义保绿）

## T9（B8）S8 匿名具名化 + RAII 展开

- [ ] 实现 `src/sema/pass_s8_anon_raii.c`：匿名具名化 + RAII dispose/lift/unwind 展开（return 全链水位/break-continue 循环体水位/do-while continue gate/foreach 元素逐轮析构——对照既有 RAII 协议设计决议）
- [ ] verify 填入 S8 契约：S8 后无匿名形态、RAII 已展开为显式析构序列
- [ ] 新增 `tests/test_pass_s8.cpp`：RAII golden 覆盖全路径（return/break/continue/do-while gate/foreach 逐轮）+ 匿名具名化 golden + 幂等回归

## T10（B9a）S9 纯克隆输出 + 端到端集成

- [ ] 实现 `src/sema/pass_s9_output.c`：S9 纯克隆（零变换）final 树 → program_t（内存来自 out_allocator）；完成后销毁最终 arena
- [ ] verify 填入 S9 契约：产物合 delta-spec 6.5 契约（decls + strings intern）
- [ ] 新增 `tests/test_pass_s9.cpp`：端到端 golden——源码 → S1..S9 → program_t 形态断言（覆盖 defer/闭包/泛型/RAII 全特性组合样本）
- [ ] program_t 数据结构与下游消费协议零变更验证

## T11（B9b）切换删除批：重接线 + 断言重写 + 删旧通道

**前置**：T1-T10 全部完成。本批一次性切换，破坏性大，严格按序执行。

- [ ] `src/sema/sema.c` 门面重接线：sema_walk → pipeline_run(S1..S8)；sema_emit → pipeline_output(S9)（错误未清返回 NULL 同现状）；sema_create/destroy 不变
- [ ] 旧产物断言全部移除重写（**以设计为准绳，不移植旧期望**）：tests/test_sema*.cpp、tests/test_purity.cpp 中 expect_sema_text 期望 → 按 S9 产物新形态重写；测试文件按功能内聚重组（不保留庞大单文件）
- [ ] 删除旧通道文件/结构：src/sema/clone.c 十通道、closure.c 兼容层、check.c（算法已搬入 pass_s4）、lift.c、dispose.c、render.c 按语义归入新 pass 后删除；Scan-A/B/C、per-site 表、逐块预扫描、frame_body_block、bail 按名匹配语义码
- [ ] `git grep` 零残留验证：clone_env、per-site、Scan-A/B/C、逐块预扫描等旧术语在 src/ 下零命中
- [ ] 全量绿：新断言全量 gtest + conformance 语义用例
- [ ] WSL ASAN 收尾零泄漏（全量）

## T12 文档收尾批

- [ ] docs/sema-design.md 按 S1-S9 管线全面改版（章节结构见 delta-design 待解决问题 4）
- [ ] 合并 delta-spec.md → 全量 SPEC.md；合并 delta-design.md → 全量 DESIGN.md（合并检查清单逐项打勾）
- [ ] 旧通道术语在 docs/ 下清理（通道等历史术语退役）

---

## 任务依赖关系

```text
T1 (B0 骨架)
    ↓
T2 (B1 S1) → T3 (B2 S2) → T4 (B3 S3) → T5 (B4 S4) → T6 (B5 S5)
    → T7 (B6 S6) → T8 (B7 S7) → T9 (B8 S8) → T10 (B9a S9)
    ↓
T11 (B9b 切换删除，前置 T1-T10 全部完成)
    ↓
T12 (文档收尾)
```

严格串行，无并行任务。T11 为关键路径唯一破坏性节点。

## AI Agent 执行指引

1. **按序执行**：T1→T12 严格串行；每批 = 完整实现 + 该批新写 golden 用例 + ASAN 周期
2. **参考文档**：行为契约 `delta-spec.md`（尤其 6.7 契约表）；技术设计 `delta-design.md`（唯一权威）；全量基准 `codespec/specs/{spec,design}.md`；语义参考 `docs/sema-design.md` §2
3. **设计纠正优先**：实现期发现设计与实际冲突（如 2.7 装饰器落点、合成 loc 编码），**向用户提出纠正方案，不自行改设计**
4. **每批提交**：该批验收三项全过后请求用户明示提交（aserjoker），提交即回滚点
5. **测试纪律**（delta-spec 5.13）：golden 双快照 + EXPECT_STREC 精确断言（防 unparse fallback 掩盖漏分派）；每 pass 幂等回归；产物无关 gtest 全程保绿

## 回滚方案

- 每批一次独立提交：回滚 = `git revert` 单批提交，不影响已完成批次
- T11 前（T1-T10）旧 sema 完整可用（新管线只新增文件 + identity 占位），随时可放弃
- T11 切换批若失败：revert T11 提交即回到"新管线完整 + 旧 sema 接线"状态，无半切换态

## 验证方法（总）

- 每批：该批 golden 绿 + 产物无关 gtest 绿 + WSL ASAN 零泄漏
- T10 后：端到端 program_t 契约断言
- T11 后：git grep 旧通道零残留 + 全量 gtest 绿 + conformance 绿 + ASAN 收尾
- 全程：sema 公开 API 签名与 program_t 下游协议零变更

## 约束

- 语言语义不变：whitepaper 零变更、conformance 通过
- 不做新语义功能（captured disposable unwind 等不在范围）
- 不留兼容开关/双轨（开发期新旧共存仅为 T11 前脚手架）
- 性能/内存峰值与旧实现同数量级（per-pass arena 链峰值恒 2 树）

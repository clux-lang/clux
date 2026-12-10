# US202612090001 任务清单

> 本文档作为 AI Agent 的输入，拆解为可执行的开发任务。基于
> delta-design.md（§5.3 批次流程 / §2.6 十九层映射 / §2.7 拆层终态）
> 与 delta-spec.md（§5.18 十二规则）生成。
>
> **粒度裁决**（2026-12-09 用户三项裁决）：
> 1. 小步逐提交——每任务一次提交 + 全量 gtest 绿，续接提交序号 #462
> 2. WSL ASAN 每批收尾必跑（批内小步只跑本地全量 gtest + 黑盒零 diff）
> 3. 批2 拆层按层组串行：semantic 组 → raii 组 → 检查组拆文件
>
> **通用验收三件套**（每任务收口）：
> - 构建零警告 + 全量 gtest 绿（基线 3260 起）
> - 黑盒 e2e 语料较前一任务零 diff（批0 基建完成后生效）
> - clang-format
>
> **批收口附加**：WSL ASAN 零泄漏 + conformance + 黑盒较前批零 diff。

---

## 依赖总览

```text
批0（黑盒基建，前置闸门）
  ├─ T0.1 e2e 双通道基建
  ├─ T0.2 成功路径语料提炼 ──→ 依赖 T0.1
  └─ T0.3 失败路径 diag 语料 ──→ 依赖 T0.1
批1（洋葱平移 8→9 层）──→ 依赖批0 全部
  ├─ T1.1 onion.c 引擎 + 引擎单测
  ├─ T1.2 pipe_ctx_t 显式化
  ├─ T1.3 八 pass 薄壳平移 ──→ 依赖 T1.1/T1.2
  ├─ T1.4 typecheck 解放第 9 层 ──→ 依赖 T1.3
  ├─ T1.5 absorb/arena 链删除 ──→ 依赖 T1.4
  ├─ T1.6 run_upto 点名截断切换 ──→ 依赖 T1.5
  └─ T1.7 批1 收口（黑盒较批0 零 diff + ASAN）
批2（拆层 9→19 层）──→ 依赖批1
  ├─ T2.0 安装游标 install_cursor ctx 化（前置）
  ├─ T2.1 semantic 组：fixpoint 段装 install+instantiate
  ├─ T2.2 semantic 组：comptime/decorate/classext/classhook/classflat/solidify 六线性层
  ├─ T2.3 raii 组：anon/lifecycle/hoist 三趟拆层
  ├─ T2.4 typecheck 拆 5 实现文件（不拆层）
  ├─ T2.5 flowcheck 拆 4 实现文件（不拆层）
  └─ T2.6 批2 收口（黑盒较批1 零 diff + ASAN + raii 趟序复核闭合）
批3（命名迁移与收口）──→ 依赖批2
  ├─ T3.1 十九层旧名→新名迁移
  ├─ T3.2 run_upto 测试侧迁移评估
  ├─ T3.3 白盒 golden 归因收口
  ├─ T3.4 全文档同步 + delta 合并回全量 SPEC/DESIGN
  └─ T3.5 批3 收口（git grep 旧名零残留 + 黑盒零 diff + ASAN）
```

---

## 批0：端到端黑盒基建

### T0.1 e2e 双通道基建（#462）

- [x] 新建 `tests/sema_e2e.h`：
  - `void e2e_expect_src(golden_env_t *env, const char *src, const char *expect);`
    （成功路径：源码 → parser → sema walk+emit → unparse 序列化 → 逐字节断言）
  - `typedef struct { clux_diag_level_t level; const char *text; int line; int col; } e2e_diag_t;`
  - `void e2e_expect_diag(golden_env_t *env, const char *src, const e2e_diag_t *diags, int count);`
    （失败路径：diag 向量逐条 {级别, 文本, 行:列} 断言）
- [x] 新建 `tests/test_sema_e2e.cpp` 接入 gtest（先带 1-2 条冒烟用例走通通道）
- [x] 纯黑盒纪律：不 import sema 内部头、不引用 pass 名（delta-spec 5.18.4）
- **验收**：通道跑通；全量绿；CMake GLOB 识别（touch CMakeLists 触发重扫）
- **依赖**：无　**参考**：delta-design §2.8

### T0.2 成功路径语料提炼（#463）

- [x] 从 81 处既有 golden/test_error 引用提炼可端到端化语料（test_phase_a 35 /
  test_sema_check 22 / test_pipeline 10 / test_pass_n5 7 / 其余 7）
- [x] 覆盖面：comptime 折叠 / if 剪枝 / foreach 展开 / 装饰器 / 泛型物化 /
  闭包退化 / defer / RAII 展开 / class 变换 / out/TDZ
- [x] 每条语料经 e2e_expect_src 固化为逐字节断言
- **验收**：全部语料绿；此即后续所有批次的黑盒基线（快照登记）
- **依赖**：T0.1　**参考**：delta-design §2.8、§5.3 批0

### T0.3 失败路径 diag 语料提炼（#464）

- [x] test_error 系用例改写为 e2e_expect_diag 亚稳定断言（diag 分级：文本
  可变需登记，位置结构稳定）
- [x] 覆盖：类型不匹配 / TDZ / out 义务 / 可见性 / 泛型约束等诊断全景
- [x] 语料不足的语义角落（内部 id 协议纯中间态）不强凑黑盒——保持白盒
  过程验证（delta-design §5.3 批0 注记）
- **验收**：黑盒基线全绿（含 diag 通道）；**批0 收口：WSL ASAN 零泄漏**
- **依赖**：T0.1　**参考**：delta-spec 5.18.4、delta-design §2.8

---

## 批1：洋葱平移（8 pass + typecheck 解放 → 9 层）

### T1.1 洋葱引擎 onion.c（#465）

- [x] 新建 `include/sema/onion.h`：pkg_t / layer_desc_t / layer_next_t /
  onion_t 不透明 + PKG_NULL（delta-design §3.1/§4.1 完整签名）
- [x] 新建 `src/sema/onion.c`：onion_create/destroy/install/wrap/
  fixpoint_begin/fixpoint_end/run/call_next/pkg_destroy
  - wrap 合成层继承内层 verify 契约（§2.3）
  - fixpoint 哨兵条目 + 回跳栈 + 收敛谓词（§2.4）
  - 失败 unwind：层返回 PKG_NULL → 销毁持有 pkg → 逐层出栈（§5.2）
- [x] 新建 `tests/test_onion.cpp` 引擎级单测：pkg 交接 / next 游标耗尽
  直传 / wrap 夹心序 / fixpoint 回跳与轮上限 / unwind 自清
- **验收**：引擎单测绿 + 全量绿（管线尚未切换，零行为影响）
- **依赖**：批0　**参考**：delta-spec 5.18.1/5.18.2/5.18.3；delta-design §2.1-2.4

### T1.2 pipe_ctx_t 显式化（#466）

- [x] pass_ctx_t 演进为管线级 pipe_ctx_t（§2.5 字段清单：alloc/sema 借用/
  mount_arena/final_arena_slot/type_results/fixpoint/fixpoint_pending/
  fixpoint_round/install_cursor/seq/dfa）
- [x] 逐字段以现状实有借用通道核对迁移，不新增发明（§7 待办 2 就地收口：
  清单若有出入以实码为准回写 delta-design）
- **验收**：全量绿 + 黑盒较前零 diff
- **依赖**：批0　**参考**：delta-design §2.5

### T1.3 八 pass 薄壳平移（#467）

- [x] 层体薄壳包裹现有 pass_fn：before 段调原实现，after 段空——递归下行
  序即现行线性序，快照逐字节等价（§2.9）
- [x] `pipeline.c` 装配点重写：按四段序 onion_install 八层（批1 暂用旧名）
- [x] per-pass arena 链交替语义内化进层：原位层新分配入本层 arena、
  重建层 clone 新包销毁旧包（pkg 协议接管，run_upto 仍走旧签名过渡）
- [x] sema_walk/emit 内部重接线 onion_run，对外签名不变
- **验收**：全量绿 + 黑盒较批0 零 diff（**快照等价硬闸**，delta-design §1.2 约束 1）
- **依赖**：T1.1/T1.2　**参考**：delta-spec 5.10 规则 2'；delta-design §2.9

### T1.4 typecheck 解放第 9 层（#468）

- [x] check1 从 phase_a 内部调用出列为管线第 9 层（T5 编排遗留形态解除）
- [x] 调用点位等价：固化树产出后、mount 挂载前（§2.9 平移等价保持）
- **验收**：全量绿 + 黑盒零 diff；层描述子表 9 条目
- **依赖**：T1.3　**参考**：delta-design §2.7.1 结构性问题①、§2.9

### T1.5 absorb 特判与 arena 链删除（#469）

- [x] runner 侧 identity 三分支 absorb 特判删除（REMOVED 落地）
- [x] per-pass arena 链管理代码删除（pkg 内存纪律已内化进层）
- **验收**：全量绿 + 黑盒零 diff；WSL ASAN 逐任务预跑一次（absorb 语义
  重写是 §6 风险 1 悬空/泄漏高风险点，不待批尾）
- **依赖**：T1.4　**参考**：delta-spec REMOVED；delta-design §2.2/§6 风险 1

### T1.6 run_upto 点名截断切换（#470）

- [x] pipeline_run_upto(last_pass_id) 表位语义 → onion_run_upto(layer_name)
  点名调试接口（测试侧 golden seam 平移，签名语义变化逐测试归因）
- **验收**：全量绿 + 黑盒零 diff
- **依赖**：T1.5　**参考**：delta-design §2.9、§4.2

### T1.7 批1 收口（#470 收尾提交）

- [x] WSL ASAN 零泄漏 + conformance + 黑盒较批0 零 diff 终验
  （3299 绿全量含 conformance 断言；ASAN PASSED 末行；批0 语料
  2a3a147..HEAD 零改动）
- [x] 层描述子：9 条目（8 平移 + typecheck）；层名暂旧名（批3 改名）
- **验收**：批1 三指标齐（delta-design §5.3 批1 行）
- **依赖**：T1.6

---

## 批2：拆层（9 → 19 层，按层组串行）

### T2.0 安装游标 install_cursor ctx 化（#471，前置）

- [x] phase_a 安装段跨轮续跑游标（原 genv.idx，phase_a.c:3953/3979）升为
  ctx.install_cursor 显式字段——拆层最深耦合点先行解除（§2.7.3 风险 1）
- [x] pkg 交接保留"游标即状态"语义；instantiate 定为唯一置
  ctx.fixpoint_pending 的层，其他层禁改（§2.4）
- **验收**：全量绿 + 黑盒较批1 零 diff
- **依赖**：批1　**参考**：delta-design §2.5/§2.7.3

### T2.1 semantic 组：fixpoint 段 + install/instantiate 两层（#472）

- [x] phase_a 安装段拆出 install 层（声明入 exec-1 + comptime var 求值）
  与 instantiate 层（泛型收集→物化→拼体），装入 fixpoint 段
  （PA_MAX_ROUNDS 由安装点给出，收敛谓词读 ctx.fixpoint_pending）
- [x] comptime if 拼接进 prog 的交织路径随 install 层迁移（§2.7.1 耦合点）
- **验收**：全量绿 + 黑盒零 diff；层表 10 条目（含 fixpoint 哨兵）
  ——口径偏差：实装 13 物理条目（fixpoint 哨兵 ×2 + install +
  instantiate + 残段 phase_a + 8 平移层）/ 11 可执行层；残段保留为
  独立层对 T2.2 拆六层最干净，以 §2.7.2 终态 19 可执行层为准
  （沿 T2.0 先例记偏差）。附带引擎修复：onion_fixpoint_round 收敛
  分支 `return cur` → `return onion_call_next(next, cur)` 续走段外
  下游层——T1.1 测试拓扑 END 恒为末层未覆盖该缺陷
- **依赖**：T2.0　**参考**：delta-design §2.4/§2.7.2 semantic 组

### T2.2 semantic 组：六线性层拆出（#473）

- [x] phase_a 其余职责按依赖序拆 6 层：comptime（全树剪枝）→ decorate →
  classext（extends 展开 pa_ext_*）→ classhook（四钩子合成 pa_hook_*）→
  classflat（成员平铺 pa_lift_*）→ solidify（固化克隆 clone/render，
  do_rebuild 规范用例配端到端测试）
- [x] 每层独立成文件 + verify 按层名挂契约（缺契约=违约快速失败）
- **验收**：全量绿 + 黑盒零 diff；层表 15 条目；phase_a.c 消解 ✅
  （2026-12-09，3299 绿；偏差：runner 编排数 14 物理条目——计划所记
  "15 条目"实为含输出期表位的 verify 契约表行数 15，run_upto 映射
  9→14 与 pass_verify id 上限 15 已按此分野对齐；src/sema/phase_a.c
  重命名为 semantic.c 消解，六新层文件落地）
- **依赖**：T2.1　**参考**：delta-design §2.6 映射表、§2.7.3

### T2.3 raii 组：anon/lifecycle/hoist 三趟拆层（#474）

- [x] n5 单趟交织拆三趟线性层，每层独立 scan：anon（匿名具名化+合成）→
  lifecycle（lc 构造源计划+assign 改写+dispose 退化）→ hoist（$tmp 提升
  + unwind 展开 + 循环降维）✅（2026-12-09 T2.3-c：raii_anon.c 表位12
  IN_PLACE / raii_lifecycle.c 表位13 REBUILD / raii_hoist.c 表位14 REBUILD，
  层表 17 条目；槽位构造源物化归 lifecycle 趟 $tmp$init$N 域，hoist 经
  tmp_init_consumer 直通；batch F-3 class CONSTRUCT 提升统一 undefined +
  __init__ 到位对）
- [x] n5_type_*/n5_expr_type（~750 行）类型求值服务下沉为 raii 组共享
  服务函数（非层）✅（2026-12-09 T2.3-b：n5_service 下沉）
- [x] **趟序依赖复核**（delta-design §7 待办 3 就地收口）：anon→lifecycle→hoist
  正交性逐项验证——lc 计划依赖 hook 表/类型求值时序，若不满足记录归因
  并回写 delta-design ✅（2026-12-09 T2.3-a：§2.7.4 复核表 11 项收口，
  可正交 + R1 空壳回溯删除 / R2 return 引用豁免两项归因，三表收尾
  独占末趟 hoist）
- **验收**：全量绿 + 黑盒零 diff；层表 17 条目；n5 源文件消解
- **依赖**：T2.2　**参考**：delta-design §2.7.2 raii 组、§2.7.3 风险 2、§6

### T2.4 typecheck 拆 5 实现文件（#475，不拆层）

- [x] check1.c 拆：typecheck.c（入口+check_stmt/check_expr 骨架）+
  typecheck_type.c（类型环境构建）+ typecheck_magic.c（magic 派发）+
  typecheck_call.c（call/member/out 门/构造协议）+ typecheck_modvar.c
  （模块 var+泛型约束）✅（2026-12-09 T2.4：94 函数五文件切割，static
  升格 + typecheck_internal.h 集中声明，pass_typecheck 归 typecheck.c 尾）
- [x] 单遍 shadow 演算语义不动（拆文件不拆层，用户裁决 2026-12-09）
  ✅（2026-12-09 T2.4：全量 3299 绿两连 + 黑盒零 diff）
- **验收**：全量绿 + 黑盒零 diff；单层身份保持（层表条目数不变）
- **依赖**：T2.3　**参考**：delta-design §2.7.2 typecheck 组

### T2.5 flowcheck 拆 4 实现文件（#476，不拆层）

- [x] phase_c.c 拆：flowcheck.c（入口）+ flowcheck_dfa.c（帧表+DFA 框架）+
  flowcheck_out.c（out 义务）+ flowcheck_walk.c（walk 家族）
  ✅（2026-12-10 T2.5：拆文件不拆层——49 static 升格 external 集中
  flowcheck_internal.h，g_pc_builtin_types 留 dfa 保持 static，pc_out_host_t
  自函数流摘出升格 internal.h；walk 前向声明块丢弃由 internal.h 承担）
- [x] 单遍 DFA 语义不动
  ✅（2026-12-10 T2.5：零 diff 验证——黑盒判据 test_sema_e2e_src.cpp/
  sema_e2e.h 四文件零改动；全量 3299 绿两连 + 构建 0 warning）
- **验收**：全量绿 + 黑盒零 diff
- **依赖**：T2.4　**参考**：delta-design §2.7.2 flowcheck 组

### T2.6 批2 收口（#476 收尾提交）

- [x] 层表 19 条目终态核对（§2.7.2 层序图）；WSL ASAN + conformance +
  黑盒较批1 零 diff 终验
  （19 = fixpoint 段 2 层 + 层表 16 条目 + output 直调；3299 绿全量含
  conformance 断言；ASAN PASSED 末行零泄漏——修复段层失败通道 parser
  树泄漏：pkg_t 增 ext_ast 外树标志（onion.h/onion.c/pipeline.c/
  semantic.c 四处），phase_a_pkg_drop 按旧前提「arena 恒 NULL」二分在
  T2.2 入口承载 arena 后吞掉外树即泄漏根因；修复统一覆盖 pass_shell
  各失败路径 + onion 引擎防御路径（fixpoint 轮上限/边界违约/快照 OOM），
  REBUILD 层入口与 pass 失败两处摘标防悬垂。修前基线全量 SUMMARY
  73744/1259 → 归零；黑盒 4 判据文件零 diff）
- [x] raii 趟序复核结论回写 delta-design §7
  （待办 3 已于 T2.3-a 就地收口：§7 条目勾选 + §2.7.4 复核表 11 项）
- **验收**：批2 三指标齐 ✅
- **依赖**：T2.5

---

## 批3：命名迁移与全量收口

### T3.1 十九层旧名→新名迁移（#477）

- [x] 代码/测试按 §2.6 映射表改名：install/instantiate/comptime/decorate/
  classext/classhook/classflat/solidify/typecheck（批1 已用）/desugar/
  closure/lift/method/anon/lifecycle/hoist/flowcheck/erase_out/output
- [x] 层名=语义短名（无 pass_/sema_ 前缀，§2.6 定稿）；verify 契约表键
  同步（分派键由 pass_id 已切层名）；诊断指名同步
- **验收**：全量绿 + 黑盒较批2 零 diff
- **依赖**：批2　**参考**：delta-spec 5.18.5；delta-design §2.6

### T3.2 run_upto 测试侧迁移评估（#478）

- [x] onion_run_upto 测试侧 golden seam 逐条归因（delta-spec 5.13 规则 1'）
  后迁移或收编；产品头文件零残留评估（delta-design §4.2）——裁决收编：
  pipeline_onion_run 升格层名签名出口（sema_internal.h），测试直调
  onion_run_upto 不可行；209 处迁移 + 表位族产品头退役（2026-12-10）
- **验收**：全量绿 + 黑盒零 diff；评估结论落 delta-design §7
- **依赖**：T3.1　**参考**：delta-design §7 待办 1

### T3.3 白盒 golden 归因收口（#479）

- [x] 81 处白盒 per-pass golden 引用（现存量 210 处：golden_pass 138 +
  pipeline_onion_run 直调 72）逐条归因：可黑盒化者已在批0 #462 迁入
  e2e 语料（12 src + 10 diag 主题，黑盒冻结不再新增）；过程验证
  使命完成者删除——test_pipeline golden 冒烟（helper 链路冒烟，
  路径由 136 处真实调用点覆盖，删除零覆盖损失）；其余 208 处归因
  保留（层产品/机制测试，e2e 不承中间形态断言）。删改逐条登记
  （§6 风险 5，清单落档 t3.3-whitebox-golden-attribution.md）
- **验收**：全量绿（3299→3298：-1 冒烟例）+ 黑盒零 diff ✅；归因
  清单落档 ✅（2026-12-10）
- **依赖**：T3.2　**参考**：delta-spec 5.13 规则 1'/3'

### T3.4 全文档同步 + delta 合并（#480）

- [x] delta-spec.md 合并回全量 SPEC.md（§5.18 十二规则 + 5.10/5.13 修订
  + REMOVED 归档）；delta-design.md 按 §合并检查清单 合并回 DESIGN.md
- [x] docs/sema-design.md 按洋葱模型改版；vscode 插件/周边如有 pass 名
  引用同步（对照 experience：字节码协议变更跨仓库同步清单模式）
- **验收**：文档链一致；全量绿
- **依赖**：T3.3

### T3.5 批3 收口（#480 收尾提交）

- [x] `git grep`（代码/测试/docs/全量 SPEC+DESIGN）旧名
  check1/phase_a/pass_n1..n5/phase_c **零残留**（delta-design §2.6 验收）
  （2026-12-10 终验：五旧名全域零残留；pass_output/pass_erase_out 为
  现行层入口函数名不在退役清单；spec.md §5.18.5 规则 12 禁令文本
  两处豁免——历史归档注记语境；codespec/changes/ 历史 SDD 归档豁免）
- [x] WSL ASAN + conformance + 黑盒较批2 零 diff 终验；SDD 收口
  （2026-12-10：WSL ASAN 3298 绿 PASSED 末行零泄漏；conformance
  断言内嵌全量 gtest（#423 口径）；黑盒判据四文件批2 收口 791724e
  →HEAD 零改动）
- **验收**：US202612090001 全收口（四批三指标全绿）
- **依赖**：T3.4

---

## AI Agent 执行指引

1. **按序执行**：批0→批1→批2→批3 硬序；批内任务按依赖图，仅批0 的
   T0.2/T0.3 可并行
2. **参考文档**：业务规则 delta-spec.md（§5.18 十二规则可逐条追溯）；
   技术设计 delta-design.md（§2 决策含理由与对比、§2.6/§2.7 拆层定稿）
3. **每批收尾必跑**：`wsl -e bash -lc "cd /mnt/d/projects/clux && cmake
   --build build-asan --target clux_test -j 8 && ASAN_OPTIONS=
   external_symbolizer_path=/usr/bin/addr2line:detect_leaks=1
   ./build-asan/clux_test"`（PASSED 为最后一行即零泄漏）
4. **黑盒零 diff 是硬闸**：批1 起每任务与前一任务语料输出比对；
   出现 diff 即停止推进、逐字节归因（允许修正断言的仅限 diag 亚稳定通道）
5. **提交纪律**：每任务一次提交（aserjoker 身份），消息格式对齐既有：
   `feat(sema)!: #NNN 洋葱管线——任务名（N 绿+ASAN 零泄漏）`
6. **失败处置**：先读错误、修根因；黑盒 diff 怀疑深层原因时按记忆纪律
   （错误基础上重新设计而非反复修复）升级处理

## 回滚方案

- 小步逐提交，单任务失败 `git revert` 单提交即回退
- 批间零 diff 硬闸：任一批黑盒出现不可归因 diff，整批回滚到上一批收口提交
- 批0 语料基线（T0.2 快照登记）是全部后续比对的锚点，永不删改

## 约束

- 任务粒度 0.5-2 天；每任务具体到文件级
- 产物树永不逐节点销毁；全部堆内存经 allocator_t 通道（delta-design §1.2）
- sema API 对外签名不变（sema_create/walk/has_error/emit/destroy）
- synth_seq 单点取号、type_results 轮入口清空、PA_MAX_ROUNDS、已报错
  不级联——既有纪律原样保持

# US202612180001 任务清单（v2 重设计）

> 本文档作为 AI Agent（CodeAgent / Cursor）的输入，拆解为可执行的开发任务。
> 每个任务应具体到文件/模块级别。
>
> **v2 注记（2026-12-19）**：v1 任务清单（use_registry 基建 / 七层登记
> 接线 / unused+prune 双层 / test 入口忽略）所列任务曾全部完成并合入，
> 后随整体回退（8a251f6）作废——v1 完成标记不具参考价值。本文按 v2
> 设计（AST 标记 + 终态可达性分析 + 不剪枝）重写，全部任务重新开放。

---

## 0. T0 批——标记存储形态定夺（delta-design D2 候选 A/B 裁决）

- [x] **T0.1 裸 vec 索引消费面审计**（2026-12-19 完成，结论：定候选 B）
  - grep 全引擎按裸下标/循环消费 FUNC_DECL children 的代码点：
    **零裸下标消费点**（槽常量 grep 全为具名访问器形态；inst_clone/
    check_type_eval 复核无遗漏）；树克隆器仅三处（desugar_clone/
    inst_clone/po_clone），均为逐槽 verbatim 克隆 → 具名槽标记免费传播
  - 候选 A（node 级字段）破坏面：node_t 零 per-kind 字段先例 + 三克隆
    器需显式补拷贝 + 全 kind 节点内存膨胀；候选 B 破坏面：unparse/JSON
    均具名渲染，新槽静默跳过——非破坏
  - 定夺形态：FUNC_DECL 追加两具名槽（KEEP=7 存原 EXPR_BUILTIN 节点 /
    ORIG_NAME=8 存 LITERAL_STRING，CHILDREN_SIZE 7→9，零新增 node kind）
  - 审计证据表 + 签名已回填 delta-design §2.2（T0.1 结论）/ §3.1

## 1. T1 批——keep/orig 标记基建 + warning 通道（proposal M1）

- [x] **T1.1 标记存储实现（T0 定夺：候选 B——FUNC_DECL 两具名槽）**
  （2026-12-19 完成）
  - `node_func_decl.h/.c`：`ANNOTATION_KEEP=7`（原 EXPR_BUILTIN 节点）/
    `ORIG_NAME=8`（LITERAL_STRING）两槽 + 访问器，CHILDREN_SIZE 7→9
    （签名见 delta-design §3.1）；克隆传播零接线（三克隆器逐槽
    verbatim 自动携带）
  - 白盒单测：FuncDeclMarkerSlots（默认 NULL/往返/槽位不串扰/
    children size == CHILDREN_SIZE）+ FuncDeclMarkerSlotsSurviveClone
    （children-verbatim 克隆机制级传播断言）
  - 验收通过：目标 4/4 绿 + 全量 ctest 3522/3522 绿（189s）+ 构建
    零警告 + clang-format；构造器单点核查（create_node 唯一走
    create_func_decl_node）
- [x] **T1.2 `[[#keep()]]`/`[[#name()]]` 装饰器拦截**
  - `src/sema/semantic.c` decorate 段：装饰器求值前识别 EXPR_BUILTIN
    ——`keep` → 落 keep 标记 + 删装饰器节点；`name` → 实参字符串字面量
    校验（非字面量英文 error）→ 落 orig 覆盖 + 删节点（两内建不进
    exec-1 求值通道）
  - 非函数目标（var 等）报英文 error「marker applies to functions
    only」（待解决问题 #3 核实判别点）
  - 白盒单测：两内建源码级落标 golden + 错误面（非字面量实参/非函数
    目标/未知内建名沿用既有诊断）
  - 验收：`[[#keep()]]`/`[[#name("x")]]` 经 run_upto("decorate") 出树
    标记断言绿
- [x] **T1.3 orig 名自动附着 + pub/入口打标**
  - install 段：FUNC_DECL 入树自动附源码名 orig（用户显式标注短路）；
    pub/export 函数 + main 入口协议函数打 keep 标记
  - 白盒单测：mangling 前后 orig 名保留断言（lift 后名叶 `$f$N` 而
    orig 为源码名）；pub/main 豁免断言
  - 验收：lift 后树上每个 FUNC_DECL 有 orig 名
- [x] **T1.4 合成点打标清单接线（delta-design D4 核对表）**
  - classhook（四钩子合成体+用户钩子）、desugar/N1（defer func）、
    lifecycle（$copy/$assign）、closure/N2（闭包退化物）四层合成点：
    产物 FUNC_DECL 打 keep 标记 + 附语义名 orig
  - 白盒单测：六面（pub/main/classhook/defer/$copy$assign/closure）
    合成产物零 unused 警告断言（T2 分析层落地后自然验收；本批先断言
    标记在终态树存在——run_upto("classdown") 出树标记断言）
  - 验收：六面标记在 classdown 后树上不丢（per-pass 传播断言的第一
    个消费面）
- [x] **T1.5 WARNING 通道接线 + 冒烟**
  - 冒烟断言：构造含 CLUX_DIAG_WARNING 的 context → `clux_diag_to_string`
    断言 `warning:` 首行前缀；`clux_context_diag_has_error` 对纯
    WARNING context 返回 false
  - 验收：既有全量测试零回归

## 2. T2 批——reach 终态可达性分析层（proposal M2）

- [x] **T2.1 终态树引用形态调研**（2026-12-19 完成）
  - classdown 后终态树上函数引用形态清单：名字叶调用/取地址
    （.&）/函数值传递/协议点跳板（cluxrt_entry 链）——reach 层边建法
    覆盖面定夺（delta-design 待解决问题 #2）
  - 产出：引用形态→边建法对照表回填 delta-design §5.2（新增
    §5.2.1——五形态对照表 + 名表构建规则）；关键事实修正：mount
    换 id 叶先于 reach（mount_ids 于 typecheck 层尾，typecheck.c:
    2368），reach 扫树时函数引用是 `$f$N` id 叶体系而非源码名叶
  - 方法调用补充形态（s.m 固化）与两观察项归因（$eq 按需合成
    恒被引用无需补标；flowcheck $copy *out DFA 缺口记 flowcheck
    层域）同录 §5.2.1
  - 验收：每形态一个白盒断言用例设计（对照表末列，T2.3 golden
    四面承接）
- [x] **T2.2 reach 层骨架 + 层表接入**（2026-12-19 完成）
  - 新建 `src/sema/reach.c`（pass_reach + shell_reach）；
    `src/sema/pipeline.c` g_pipeline 插 `{18,"reach",PASS_IN_PLACE}`，
    后续层顺移；`include/sema/pipeline.h` 追加声明；`src/sema/verify.c`
    契约表扩一行（只读不变式：树结构零变化）
  - 带错门：入口 `clux_context_diag_has_error` → identity 直通
  - 白盒层表数字迁移：test_pipeline 表位断言归因（先开发后归因纪律）
  - 验收：全量绿（3544/3544）；onion_run_upto 层名校验域覆盖新层名
    （test_pipeline RunUptoLayerName 增 "reach" 点名断言；契约表行
    18→19，循环上界 17→18）
- [x] **T2.3 reach 层实装（roots BFS + warning + 级联 + 标注）**
  - `src/sema/reach.c` 实装：函数名表 + 引用邻接表（单遍扫树）→
    roots = keep 标记集合 → worklist BFS 传播 reachable → 不可达
    集合按源码序报根（英文 warning：orig 名 + 引导动作「remove it,
    or keep it explicitly with [[#keep()]]」）→ 不可达根落 unused
    标注；**不剪枝**（树结构零变化）
  - 白盒 golden 四面：警告面（未引用且未 keep 的手写函数恰一条
    warning，退出码与产物结构不受影响）/ keep 面（`[[#keep()]]` 函数
    及其引用闭包零警告 + 豁免六面零误报）/ 级联面（A 仅被死 B 引用
    只报 B；死互递归环报源码序首个）/ 只读面（reach 前后树 unparse
    零 diff——不含标注元数据时结构 identical）
  - 带错免检断言：带 ERROR 的编译单元 warning 数为 0
  - 验收：四面 golden 绿；has_error 不计 WARNING（退出码 0）

## 3. T3 批——cbe 标注渲染（proposal M3）

- [x] **T3.1 cbe attribute + orig 注释渲染**
  - `src/cbe/`（transform/printer）：unused 标注函数渲染
    `__attribute__((unused))` 前缀；非原名函数（orig ≠ 渲染名）渲染
    `/* orig: xxx */` 行注释
  - 白盒单测：C 产物文本断言（attribute 位置/注释形态）
  - e2e 断言：含 unused 函数的 C 产物经 cc 编译零警告；产物含
    orig 注释
  - 验收：conformance/e2e 零回归
- [x] **T3.2 全量归因收口**
  - conformance 语料逐例归因（unused warning 新增扰动面：诊断 golden
    断言逐例核对）
  - e2e 黑盒全量 + WSL ASAN 全量 + 构建零警告 + clang-format
  - 验收：全量绿 + ASAN 零泄漏
  - 收口记录（2026-12-19）：Windows ctest 3552 绿（1 例 BuildCmdTest
    并行 flaky 单例复跑绿，非回归）；WSL ASAN 3551 PASSED + 1
    SKIPPED（EntryModulesLinkAndRun WSL 条件跳过）零泄漏；e2e 黑盒
    7/7 PASS（含 07-unused）；conformance 探针（has_error 判据）全绿。
    warning 归因四类：①magic_consume_* 等顶层非 test 消费函数 8 条
    = 正确警告（本身无人调用）；②泛型魔法模板物化
    （Pair.__add__[U]）；③类型判等编译期折叠（AlwaysEq.__eq__）；
    ④帧外 __call__ 渲染期固化（Ticker.__call__）。②③④为 AST 可达性
    分析固有消费盲区，非 reach 缺陷——细节与裁决待定项见
    delta-design §7。

## 4. T4 批——文档链与收口（proposal M4）

- [x] **T4.1 白皮书章节**：`[[#keep()]]`/`[[#name()]]` 双内建语法语义 +
  warning 诊断面 + unused 治理语义 + keep 标记豁免契约（#519 对接面）
  - 落点：docs/whitepaper/09-metadata.md §9.12（9.12.1 #keep 豁免保活 /
    9.12.2 #name 原名标注 / 9.12.3 终态可达性分析与 cbe 渲染 /
    9.12.4 keep 豁免契约）
- [x] **T4.2 合并 delta-spec.md 到全量 SPEC.md**（§5.30 新增 + 6.10 +
  术语五条 + 层表名同步）
  - 落点：SPEC.md §5.30 全文（十规则 + mermaid + 三异常）/ §5.10.1
    规则 9（reach 层位）/ §6.10 诊断分级约束 / 术语表五行
- [x] **T4.3 合并 delta-design.md 到全量 DESIGN.md**（D1-D10 决策 +
  层表 21 层 + reach 层条目 + 反射契约）
  - 落点：DESIGN.md §2.5.2 二十一层映射表（reach #20，output 顺移
    #21）+ 头部注记 + §4.13（D1-D10 决策表 + reach 算法 + 三类消费
    盲区裁决待定 + D9 反射留口契约固化为 #519 对接面唯一描述）
- [x] **T4.4 收口提交推送**（逐个 sha push）+ 关闭对应立项条目
  （#536 test 孤儿保持挂起不关闭）

## 5. 验证

- [x] 每批收口：Windows 全量 ctest 绿 + 构建零警告 + clang-format
- [x] T3.2：conformance + e2e 黑盒 + WSL ASAN 零泄漏
- [x] 验收条件核对：delta-spec §5.30 每条规则的验收条件至少一个测试
  断言承载（规则 1 keep 豁免+闭包保活 / 规则 2-3 orig 覆盖与附着 /
  规则 4 零特判 grep / 规则 5 豁免六面 / 规则 6 warning+级联+带错免检
  / 规则 7 不剪枝 + 树零变化 / 规则 8 cbe attribute+注释+cc 零警告 /
  规则 9 WARNING 不阻断 / 规则 10 keep 契约入文档）
- [x] D10 per-pass 标记传播断言：每个 REBUILD 层入树带标 → 出树带标

---

## 任务依赖关系

```text
T0.1 形态审计定夺
        ↓
T1.1 标记存储 ──→ T1.2 内建拦截 ──→ T1.3 orig 附着+pub/入口打标
                                        ↓
                                  T1.4 合成点打标（四层）
                                        ↓
T1.5 WARNING 通道（可与 T1.1-T1.4 并行）
        ↓
T2.1 引用形态调研 ──→ T2.2 reach 骨架 ──→ T2.3 reach 实装
                                              ↓
                                   T3.1 cbe 渲染 ──→ T3.2 全量归因
                                                          ↓
                                                    T4 文档链 + 收口
```

## AI Agent 执行指引

1. **按顺序执行**：遵循上述依赖关系；T1.4 打标面分散在四个层文件，
   逐点打标后立即跑 run_upto("classdown") 标记断言
2. **参考文档**：
   - 业务规则参考：`delta-spec.md`（§5.30 十条规则）
   - 技术设计参考：`delta-design.md`（D1-D10 决策 + 打标清单 +
     算法步骤）
   - 全量规格参考：`codespec/specs/spec.md`；全量设计参考：
     `codespec/specs/design.md`
3. **代码规范**：遵循项目现有 C 风格（新代码报错/警告一律英文）；
   const 指针=借用；容器 key 由调用方提供
4. **测试纪律**：先开发后分析失败用例——golden 表位/诊断断言扰动
   逐例归因，不拿存量用例当实现闸门
5. **提交粒度**：每批一提交（可再按任务拆分），逐个 sha push
6. **回滚方案**：每批独立提交可单独 revert；reach 层带错门 identity
   直通即天然关闭态——紧急回滚只需摘 g_pipeline 表条目；不剪枝裁决
   下无产物破坏风险面

## 约束

- 任务粒度 0.5-2 天/项；T1.4 最大（可按合成点再拆半天粒度）
- 每个任务具体到文件级（上表已列）
- 明确任务依赖关系（上图）
- 每个任务有明确验收标准（上表「验收」行）
- keep 标记单点化是硬约束（roots 唯一输入；#519 契约）——reach 实现
  内不得出现实体名/形态/loc 特判
- 不剪枝硬约束：reach 层与全部批次不修改树结构（仅节点元数据标注）

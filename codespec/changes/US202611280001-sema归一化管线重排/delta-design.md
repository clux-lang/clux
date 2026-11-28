# US202611280001 Design 增量设计（sema 归一化管线重排）

> 对照基准：codespec/specs/design.md（全量基准）+ 本 US delta-spec.md（行为契约）。
> 定位：现有 sema（单遍融合 emit 克隆 + ~10 通道）完全重写为 S1-S9 归一化管线；
> 一次性切换删除，无双轨。本文档是 AI 逐 pass 实现的唯一权威设计输入。
> 完成后需合并到全量 DESIGN.md 中。

---

## 1. 设计背景

### 1.1 设计目标

1. sema 内部架构整体替换为 S1-S9 逐级归一管线：每 pass 一次克隆、一个变换、
   一个取号点、一份 golden 快照。
2. 消除通道耦合：新增语义只触及对应 pass + 其 golden 测试（US-01）。
3. 语言语义不变：whitepaper 零变更；产物形态与下游消费协议（program_t、
   6.5 约束）不变。
4. 公开 API 签名不变：`sema_create/walk/emit/has_error/destroy` 原样。

### 1.2 设计约束

1. **用例以设计为准绳**：旧产物文本断言（test_sema*/test_purity 的
   expect_sema_text 期望）全部移除重写，不作兼容约束；产物无关 gtest
   （parser/engine/exec/CTFE）全程保绿，作为语言语义不变的安全网。
2. 内存纪律：全部堆内存经 allocator_t 统一通道；所有权感知 clone 禁 memcpy；
   每批次 WSL ASAN 零泄漏。
3. pass 边界快速失败；诊断命名失败 pass。
4. 性能/内存峰值与旧实现同数量级。
5. 每批次 = 一个 pass：完整实现 + 该 pass 新写用例 + ASAN 周期。

### 1.3 非目标

- 不改语言语义/语法（whitepaper 零变更）。
- 不动 parser/engine/exec（仅消费既有 API；check 算法沿用属"搬运"非"改造"）。
- 不做新语义功能（captured disposable unwind 等不在范围）。
- 不保留任何兼容开关/双轨（开发期新旧共存仅为切换批之前的脚手架）。

---

## 2. 设计决策

### 2.1 批次序列与骨架先行

**决策**：三段式序列——①骨架批 → ②S1..S9 每 pass 一批 → ③切换删除批收尾。

**方案对比**：

| 方案 | 优点 | 缺点 |
|------|------|------|
| A 骨架→逐 pass→切换收尾（采纳） | 每 pass 独立可测（golden）；产物无关 gtest 全程保绿；切换批一次完成断言重写+删除 | 开发期新旧代码短暂共存（仅脚手架） |
| B 骨架先行立即切换（identity pass） | 无共存期 | 中间批次 test_sema 大面积红、无 check 可用，可测性差 |
| C 两大段两次切换 | 折中 | 两次断言重写，工作量翻倍 |

**批次定义**：

| 批次 | 交付内容 | 完成标志 |
|------|----------|----------|
| B0 骨架 | pipeline runner、pass_ctx、边界校验框架、per-pass 测试基建（golden helper） | runner 走通 identity 链；骨架单测绿 |
| B1..B8 | S1..S8 各一批：实现 + per-pass golden 用例 + ASAN | 该批 golden 绿 + 产物无关 gtest 绿 |
| B9a | S9 纯克隆输出 + 全链集成用例（端到端 golden） | 端到端产物符合 6.5 契约 |
| B9b 切换删除 | sema_walk/emit 内部指向管线；**旧产物断言全部移除重写（以设计为准绳）**；删 clone.c 十通道/closure.c 兼容层/Scan-A/B/C/per-site 表/逐块预扫描 | git grep 零残留 + 全量绿 + ASAN 零泄漏 |

**理由**：用户定调"用例以设计为准绳而非旧用例"——旧断言在切换批统一重写，
中间批次不背兼容包袱；产物无关 gtest 保证语言语义回归安全网始终在。

### 2.2 管线骨架与文件布局

**决策**：sema 内新增管线目录级文件组，runner + 每 pass 一文件：

| 文件 | 职责 |
|------|------|
| pipeline.c/.h | runner：pass 链编排、arena 链管理、边界校验触发、失败即返 |
| pass_ctx.h | pass 上下文（arena/synth_seq/engine/diag/合成名渲染） |
| pass_s1_comptime.c … pass_s9_output.c | 每 pass 单一变换（9 个文件） |
| verify.c | pass 边界形态契约校验（按 delta-spec 6.7） |

- 旧文件处置：check.c 算法搬运进 pass_s4_check.c 后删除；closure.c 退化
  算法重写进 pass_s5_closure.c 后删除；clone.c/lift.c/dispose.c/render.c
  按语义归入新 pass 文件后删除。sema.c 保留生命周期 + API 门面。
- CMake aux_source_directory 自动收集（新增文件须 touch CMakeLists 触发重扫）。

**pass 统一接口**：

```c
typedef struct pass_ctx {
    allocator_t *arena;   /* 本 pass 产树 arena（块内存经 allocator_t 通道） */
    uint32_t synth_seq;   /* 本 pass 独立计数器——唯一的取号点 */
    engine_t *engine;     /* S1/S2/S4 消费（CTFE/类型判等） */
    /* diag 经 engine 托管通道；合成名渲染工具内联于此 */
} pass_ctx_t;

/* 约定：读入树只读，产树全部分配于 ctx->arena；
   返回 NULL = 该 pass 失败（诊断已报），runner 立即中止 */
typedef node_t *(*pass_fn)(pass_ctx_t *ctx, node_t *tree_in);
```

**公开 API 映射**（签名不变，内部重接线）：

| API | 新内部实现 |
|-----|-----------|
| sema_walk(program) | pipeline_run 执行 S1-S8；S4 诊断使 has_error=true 且管线中止 |
| sema_emit() | 错误未清时返回 NULL（同现状）；否则执行 S9 纯克隆输出 program_t |
| sema_create/destroy | 不变；child sema 销毁悬空 module_info 陷阱一并收口（B0 处理） |

### 2.3 AST-to-AST 树交接：per-pass arena 链

**决策**：每 pass 拥有独立 arena；pass N 从 arena_{N-1} 读树、产树写
arena_N；pass N 完成且形态校验通过后销毁 arena_{N-1}。内存峰值恒定为
**2 棵树**。S9 从最终 arena 克隆进 program_t（内存来自 out_allocator），
管线结束后销毁最终 arena。

**方案对比**：

| 方案 | 优点 | 缺点 |
|------|------|------|
| A per-pass arena 链（采纳） | 峰值恒定 2 树；批量释放 O(1)；节点分配 bump-pointer 快 | 单树内存略增（对齐/粒度） |
| B 节点级 node_delete 递归释放 | 精确无放大 | 每节点双遍历开销；大树下性能预算吃紧 |

**纪律**：arena 的块内存必须经 allocator_t 分配（统一内存通道，保住 ASAN
泄露检测完整性）；clone 所有权感知（拥有深克隆/借用浅拷贝），禁 memcpy。

### 2.4 synth_seq：每 pass 独立计数器

**决策**：每个 pass_ctx 持独立 synth_seq 从 0 起，pass 内单函数取号；
跨 pass 冲突由**名字语义域隔离**兜底：`$defer$N` 仅 S3 产生、
`$closure$f$N`/`$callee$f$N` 仅 S5 产生、S6 mangling（`原名$N`）独立域。

**理由**：golden 序号稳定——上游 pass 取号量变化不漂移本 pass golden；
全局单调计数器会让 pass 间 golden 级联漂移。
**验收映射**：delta-spec 5.10.1 规则 3（pass 内幂等、重名快速失败）。

### 2.5 S3 控制流脱糖：defer = 普通 func 对象

**决策**：clux 中闭包与函数是同一概念（`func` 关键字语言对象），defer
脱糖直接产出**普通局部函数**，无需任何"合成体伪装"机制。**脱糖后的名字
不重要**——实现自选合适的合成名（`$defer$N` 仅为下文示意），落合成空间即可：

```
defer |捕获| ...body...
    ↓ S3
func |捕获| $defer$N(): void { ...body... }     ← 原位声明，loc 继承 defer 语句
$defer$N();                                     ← 退出点展开时插入调用
```

**defer 栈机制（S3 内部数据结构）**：

1. 脱糖时把 func 对象**先放在 defer 语句原位置**，然后将其登记进**当前
   scope 的 defer 栈**（scope 上维护 defer 栈，一帧 scope 一栈）。
2. **退出点展开 = 两层循环**：
   - **大循环**：从当前作用域沿 scope parent 链一路找到该跳转的边界——
     break/continue → 对应循环边界；return → 函数边界；块正常结尾 →
     本帧即边界（最简情形，仅一轮）。
   - **小循环**：逐帧弹出该 scope 上的 defer 栈，逆序插入调用语句。
   - LIFO 语义由"栈逆序 + 帧从内到外"自然表达，无需 hoisting（func 定义
     恒在全部退出点之前）。
3. **合成名编号 N**：由两层循环统计的 defer 总数确定——展开遍历中计数
   即取号，天然保证函数内唯一（S3 pass 独立计数器纪律的具象落地）。

- **check 零特判**：S4 视角下 defer func 就是一个普通局部函数，check 不
  感知 defer 曾存在。唯一豁免：check 的 `$` 报错面向**用户源码 loc**——
  合成名字节点带管线合成 loc，不触发 `$` 检查；用户源码 `$` 禁令不变。
- foreach → 索引 for：iterable 求值一次 + var/裸名两形态（沿用现行语义，
  golden 固化）。
- S5 闭包退化统一处理其捕获：非零捕获 → env+callee 退化；零捕获 → 协议
  零捕获形态（模块级 env 恒只含 `$callee`）。

### 2.6 S4 check：算法沿用、编排重写

**决策**：作用域树/shadow 值/DFA/两类型判等（engine 依赖）等**检查算法
直接搬运沿用**——病根在 emit 通道不在检查算法；重写的是编排：

1. 输入 = S3 产物树（comptime 已固化、泛型已物化、defer 已是 func）；
2. 物化触发/装饰器求值从 check 中拆出，归 S1/S2（见 2.7）；
3. 删除逐块预扫描/frame_body_block/Scan 放行——同名遮蔽由顺序遍历 +
   作用域树自然处理（delta-spec 5.2 MODIFIED）；
4. defer func 零特判（仅 loc 面向的 `$` 豁免通道，见 2.5）；
5. 诊断指向用户源码（合成节点携带原源码 loc 透传；delta-spec 5.11.1 规则 3）。

### 2.7 装饰器求值落点（默认方案，实现期可纠正）

**决策**：非泛型装饰器在 S1 求值（comptime 域）；泛型按实例计算的装饰器
在 S2 求值（物化域，随实例构建）；S4 只保留装饰器表达式诊断通道。
**理由**：装饰器是编译期计算且改写 decl 形态，必须在 check 之前定型；
现行"随 check 扫描走"是融合架构的时序倒挂产物。

### 2.8 边界校验与快速失败

**决策**：verify.c 实现 delta-spec 6.7 形态契约表——每 pass 完成后做轻量
kind 扫描（如 S3 后无 DEFER/FOREACH 节点、S5 后无嵌套闭包形态、S6 后
模块外无局部 decl）。违约 = internal error，快速失败并命名 pass。
校验为固定开销 O(树规模)，与 pass 本身同数量级，不构成性能问题。

### 2.9 测试基建

**决策**：

1. per-pass golden：`golden_pass(S_k, 源码) → EXPECT_STREC(unparse(in)) /
   EXPECT_STREC(unparse(out))`——输入输出双快照、精确断言（防 unparse
   fallback 掩盖漏分派）；测试直调 pass 内部 API（B0 提供 seam）。
   测试文件按功能内聚组织（用户定夺，validation 后定稿）：per-pass golden
   各一文件（tests/test_pass_s1.cpp … test_pass_s9.cpp），不建庞大单文件；
   骨架测试独立 tests/test_pipeline.cpp；B9b 时旧 test_sema*.cpp 按测试
   目标内聚重组（见 7 待解决问题第 3 条，已提前关闭）。
2. 幂等回归：同一 pass 重跑两次 unparse 一致（synth_seq 纪律的守卫测试）。
3. 旧产物断言（test_sema*/test_purity 的 expect_sema_text）在 B9b 全部
   移除，按 S9 产物新形态全部重写——**以设计为准绳，不移植旧期望**。
4. 产物无关 gtest（parser/engine/exec）+ conformance 语义用例全程保绿。

---

## 3. 数据模型变更

### 3.1 新增结构

| 结构 | 定义要点 | 所有权 |
|------|----------|--------|
| pass_ctx_t | arena + synth_seq（每 pass 独立）+ engine/diag 借用 | runner 栈上，随 pass 生灭 |
| pipeline_t（sema 内部） | pass 链表 + arena 链（cur/next 交替）+ 当前 pass id | sema_t 内嵌，destroy 时全销毁 |
| pass_fn | `node_t *(*)(pass_ctx_t *, node_t *)` | 函数指针，静态链 |

### 3.2 修改结构

| 结构 | 变更 | 说明 |
|------|------|------|
| sema_t | 内部：hoist/site/clone_env 等通道字段删除 → pipeline_t | 公开 API 与对外行为不变 |
| location_t | 新增 `int synthetic` 来源标记字段 + `location_mark_synthetic`/`location_is_synthetic` API（B0 定夺，2026-11-28） | 0=用户源码（create_node 已 memset loc，默认零无初始化遗漏）；1=编译器合成。值拷贝语义天然传播——`node_set_location(dst, node_get_location(src))` 是全部克隆通道的标准做法，合成标记随之零改动零遗漏流转，无"每个 pass 显式传播 flag 漏一处即 S4 误报"的静默漂移风险。错误消息面向用户源码位置不受影响（filename/begin/end 照旧） |
| node_t | loc 语义扩展：合成节点 loc 的 synthetic=1（区分用户源码 loc，供 `$` 检查豁免） | 编码载体定夺为 location_t 来源标记（见上行），node_t 零改动 |
| sema_clone_env | 删除 | 十通道容器整体消亡 |

### 3.3 删除结构

site 表、per-site 解析表、closure Scan 结构（closure_block_shadows/
closure_path_shadowed）、frame_body_block 标记、bail 语义码中与通道按名
匹配相关的部分（bail -2/-3/-4 的**诊断语义保留**，达成路径改为 S5 内
结构化判定）。

---

## 4. 接口设计变更

### 4.1 新增（全为 sema 内部接口，头文件 sema/internal 或同层）

```c
/* pipeline.h */
node_t *pipeline_run(sema_t *sema, node_t *program);   /* S1..S8 */
program_t *pipeline_output(sema_t *sema, node_t *final); /* S9 纯克隆 */

/* pass 边界校验 */
bool pass_verify(int pass_id, node_t *tree);  /* false = 形态契约违约 */
```

### 4.2 不变接口（显式声明）

```c
sema_t *sema_create(engine_t *, allocator_t *out_allocator, ...);
void    sema_walk(sema_t *, node_t *program);
bool    sema_has_error(const sema_t *);
program_t *sema_emit(sema_t *);    /* 错误时 NULL 同现状 */
void    sema_destroy(sema_t *);
```

program_t（decls + strings intern）与下游消费协议零变更。

---

## 5. 流程设计

### 5.1 管线运行时序（walk + emit 内部）

```mermaid
sequenceDiagram
    participant API as sema API
    participant R as pipeline runner
    participant A as arena 链
    participant PK as pass S_k
    participant V as verify

    API->>R: walk(program)
    R->>A: 惰性创建 arena_k
    R->>PK: ctx(arena_k, synth_seq=0) + 树(在 arena_{k-1})
    PK-->>R: 新树(arena_k) / NULL=失败
    alt 成功
        R->>V: pass_verify(S_k, 新树)
        V-->>R: 通过 → 销毁 arena_{k-1}，进入 S_{k+1}
    else 失败/违约
        R-->>API: 立即返回（诊断已命名 pass）
    end
    Note over R: S1..S8 重复上述循环
    API->>R: emit()（has_error=false）
    R->>PK: S9 纯克隆 final→program_t(out_allocator)
    R->>A: 销毁最终 arena
    R-->>API: program_t
```

### 5.2 批次交付序列（开发期流程）

```mermaid
graph LR
    B0[B0 骨架+测试基建] --> B1[B1 S1 comptime] --> B2[B2 S2 泛型物化] --> B3[B3 S3 控制流脱糖] --> B4[B4 S4 check] --> B5[B5 S5 闭包退化] --> B6[B6 S6 局部提升] --> B7[B7 S7 方法全局化] --> B8[B8 S8 匿名+RAII] --> B9a[B9a S9 输出+端到端] --> B9b[B9b 切换删除收尾]
    style B0 fill:#e8f5e9
    style B9b fill:#ffebee
```

每批完成标志：该批 golden 绿 + 产物无关 gtest 绿 + WSL ASAN 零泄漏。
B9b 完成标志：grep 旧通道零残留 + 全量绿（新断言）+ ASAN 收尾。

---

## 6. 风险与缓解

| 风险 | 可能性 | 影响 | 缓解措施 |
|------|--------|------|----------|
| 中间批次无完整 check，per-pass golden 可能漏检语义回归 | 高 | 中 | B9a 端到端集成 + 产物无关 gtest 全程保绿；B9b 后全量 conformance 语义用例兜底 |
| S3 退出点插入遗漏路径（break/continue/error）导致 defer 语义偏差 | 中 | 高 | 沿用现行 defer 脱糖的 exit-point 定位算法（成熟经验）；conformance defer 用例 + 专项 golden 覆盖全退出路径 |
| check 算法搬运引入回归 | 中 | 高 | 搬运而非改写；同名遮蔽既有用例在 B4 批保留（其语义与形态无关） |
| per-pass arena 链内存峰值超旧实现 | 低 | 中 | 峰值恒 2 树 + 单树略增，远小于旧实现 clone_env+资源表常驻；B0 加峰值观测 |
| 装饰器求值前移（2.7 默认方案）与泛型实例耦合踩坑 | 中 | 中 | 标注为实现期可纠正；B2 批先跑通非泛型装饰器，泛型按实例装饰器单独 golden |
| synth_seq 语义域隔离出现跨域撞名 | 低 | 高 | verify 增加重名扫描（合成名字典）；重名快速失败（delta-spec 5.10.3 场景 3） |

---

## 7. 待解决问题

- [x] 合成 loc 的具体编码（复用 location_t 加来源标记 vs 最小 flag 位）——已定夺（2026-11-28）：location_t 加 `int synthetic` 来源标记，见 3.2（理由：值拷贝天然传播，克隆通道零遗漏；create_node 已 memset 默认 0=用户源码）
- [ ] S1 comptime 剪枝与 exec CTFE 的交互细节（eval 失败的诊断归类）——B1 批实现时验证
- [x] B9b 断言重写的分文件策略（test_sema*.cpp 重组为 per-pass 测试文件）——已定夺（2.9 第 1 条：按功能内聚，per-pass golden 各一文件）
- [ ] docs/sema-design.md 按 S1-S9 全面改版的章节结构——M5 收尾批

---

## 合并检查清单

- [ ] 设计决策已合并到 DESIGN.md（2.5 sema 模块重写为管线设计）
- [ ] 数据模型变更已合并（pipeline_t/pass_ctx_t 新增；clone_env 删除）
- [ ] 流程设计图已更新（架构图与主链时序）
- [ ] 术语与 delta-spec 变更一致（通道等历史术语退役）
- [ ] 风险与缓解纳入实现批次检查表

## 约束

- 设计与 DESIGN.md 架构风格一致（分层流水线、快速失败、统一内存通道）
- 每个决策说明理由并与 delta-spec 行为契约可追溯
- 与现有系统兼容性：公开 API/program_t/下游协议零变更

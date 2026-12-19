# US202612180001 Design 增量设计

> 本文档描述对 DESIGN.md 的增量变更。
> 完成后需合并到全量 DESIGN.md 中。
>
> **v2 重写注记（2026-12-19）**：v1 设计（D1-D10：use_registry 侧表 +
> unused/prune 双层 + test 入口忽略）随实现整体回退（8a251f6），全部
> 作废。v2 核心反转：豁免/身份信息**落 AST 节点标记**随 REBUILD 克隆
> 免费传播，分析后移至 classdown 后终态树；不剪枝。本文按 v2 重写。

---

## 1. 设计背景

### 1.1 设计目标

落地 sema 侧 unused 治理（SPEC §5.30 v2）：

1. **keep/orig 双内建标记**：`[[#keep()]]`（保活 + 可达性 root）与
   `[[#name("x")]]`（穿透 mangling 的原名）两装饰器内建——消费点拦截
   落 FUNC_DECL 节点标记；orig 名 parse/install 后自动附着；合成点/
   pub/入口链产生点显式打 keep 标记。
2. **终态可达性分析层**：classdown 之后、output 之前的终态树（类 C
   形态：无 comptime/class/魔法派发/闭包退化物）上单遍可达性分析：
   roots = keep 标记集合；不可达 FUNC_DECL → 英文 warning（报 orig 名，
   级联抑制）+ 节点 unused 标注。
3. **cbe 标注渲染**：unused 函数渲染 `__attribute__((unused))`（cc 零
   警告）；非原名函数渲染 `/* orig: xxx */` 注释。
4. **不剪枝**：产物结构不变；exec 路径与故事前完全一致；死代码物理
   剔除交链接器（-ffunction-sections/--gc-sections）或后续 story。

### 1.2 v1 病灶归因（为什么推倒重设计）

v1 的可达性/豁免信息存放在外部侧表（use_registry），带来三个不可修
的结构性矛盾：

- **逐层登记接线**：信息不在节点上，每层 REBUILD 后都需人为维护登记
  与新树的对应——登记点清单（v1 D4 表）越列越长，每层都是漏登记
  风险点。
- **分析被迫前移**：一旦 AST 经过 mangling（lift/method）与合成混入，
  「编译器生成 vs 用户手写」不可判别，分析必须前移到信息未长全的
  早期阶段——而早期 exec-1 求值通道、后续层引用改写都还不可见。
- **豁免面启发式**：`$` 前缀判断合成、synthetic loc 判断来源——启发
  式越补越漏，每次新语法/新合成点都要回头补登记。

v2 把信息放回产生点（节点标记），随克隆免费传播（零接线），分析推迟
到信息完备期（终态树）——三个矛盾同时消失。

### 1.3 设计约束

1. **roots 单点化**：分析层 roots 只认节点 keep 标记集合——禁止实体
   名/形态/loc/通道的散落可达性特判。
2. **标记随克隆免费传播**：任何 REBUILD 层对含标记节点的克隆必须
   携带标记——这是「标记落 AST」的自然推论，也是零逐层接线的实现
   前提；实现期须审计 children 布局与裸 vec 索引消费面。
3. WARNING 级复用既有 diag 枚举（ERROR/WARNING/NOTE 三级已定义），
   不新建通道；has_error 只数 ERROR 级的语义不变。
4. **不剪枝**：分析层只读树 + 打 unused 标注，不改树结构；输出期保持
   纯克隆零变换（§5.10 规则 6 不触碰）。
5. 带错免检：任一层产出 ERROR 后，分析层跳过。
6. 全量编译时间增幅可忽略：标记随克隆零额外拷贝；分析线性收敛
   （worklist BFS，无不动点循环）。

### 1.4 非目标

- 剪枝/死代码物理剔除（链接器或后续 story 接手）。
- #536 test 孤儿清扫（随剪枝移出，保持挂起；分析层零 test 特判）。
- `clux test` 子命令实现。
- 静态反射实现本身（#519——本 story 只固化「keep 标记 = 豁免」契约）。
- 模块级 var/形参/类型/字段的 unused 治理；lint 豁免注解机制
  （`[[#keep()]]` 已覆盖保留意图）。

---

## 2. 设计决策

### 2.1 D1：两内建语义与消费拦截——`[[#keep()]]` / `[[#name("x")]]`

**决策**：`#keep`/`#name` 走既有内建文法（`#name(arg,...)`，必带
实参括号，空参合法——`src/parser/builtin.c` 现成，零 parser 改动），
作函数装饰器（`[[...]]` 装饰器表达式通道，`src/parser/decorator.c`
现成）使用：

```clux
[[#keep()]] func helper() { ... }        // 保活：豁免 unused + 可达性 root
[[#name("legacy_api")]] func $mangled$3() { ... }  // 原名覆盖
```

**消费拦截**（sema decorate 段）：装饰器求值应用前识别 EXPR_BUILTIN
节点——名字为 `keep` → 在被装饰 FUNC_DECL 上落 keep 标记、装饰器节点
删除；名字为 `name` → 实参必须是字符串字面量（否则英文 error），落
orig 名覆盖标记、装饰器节点删除。两内建**不进 exec-1 求值通道**——
它们是编译期标记语法，不是可求值的内建函数（区别于 `#len` 等）。

**背景**：decorate_var（`src/sema/semantic.c`）现行 var 装饰器语义是
「表达式经 exec-1 求值，func 值→CALL 链式包装」——若不拦截，`#keep()`
会进求值通道报「内建无实现」错。必须在求值前识别消费。

**方案对比**：

| 方案 | 优点 | 缺点 |
|------|------|------|
| A. decorate 段求值前拦截（采纳） | 复用装饰器表达式通道与 STMT_FUNC 壳位，零 parser 改动；拦截点唯一（decorate 一处） | 需与既有装饰器检查（check 端 P15 通道）协调诊断 |
| B. parser 层直接落标记 | 更早 | parser 不承载语义（分层纪律：装饰器属 stmt 包装层，语义归 sema）；`[[expr]]` 任意表达式在 parser 层无法判定 `expr` 是否 `#keep` 调用形态以外的等价物 |
| C. 新语法 `[[keep]]`（无括号） | 更简 | 违反 `#name(arg,...)` 既有文法（必带括号）；需改 parser |

**理由**：A 零 parser 改动、拦截点单点、与既有装饰器两阶段（检查 +
求值应用）架构对齐。

### 2.2 D2：标记存储形态——实现期 T1 定夺（两候选）

**决策**：keep 位与 orig 名两种承载候选，实现期 T1 按「裸 vec 索引
消费面审计」结果定夺：

| 候选 | 形态 | 优点 | 风险/义务 |
|------|------|------|-----------|
| A. node 级字段 | `node_t` 追加 keep 位（或位图槽）+ orig 名指针 | 克隆/遍历零协议变化；读写 O(1) | node_t 膨胀（全部节点承担两函数专属字段）；序列化/unparse 需感知新字段位 |
| B. 具名槽 annotation 子节点 | FUNC_DECL children 追加具名槽（如 `annotate`）挂标记节点 | children 协议内自洽（具名 children 下标即字段名）；随既有 children 克隆路径免费传播，REBUILD 层零感知 | **children 槽位协议变更破坏面**：须 grep 裸 vec 索引消费面（`children 布局变更破坏面清单`经验：泛型物化链与 check_type_eval 是盲区）；全部按 children 下标/循环消费 FUNC_DECL 的代码点须核 |

**不变式（两候选共同）**：标记必须随节点克隆传播——候选 A 挂在节点
本体天然传播；候选 B 挂具名子节点随 children 克隆传播。**验收**：
白盒测试对每个 REBUILD 层断言「入树带标记 → 出树对应克隆带标记」
（per-pass golden 补标记断言）。

**理由**：这是实现细节而非架构决策，但破坏面差异大（B 触碰全引擎
children 消费协议），按「先审计后定夺」纪律留给 T1，两候选的语义
边界本文锁定。

**T0.1 审计结论（2026-12-19，定夺：候选 B）**：

| 审计面 | 证据 | 结论 |
|--------|------|------|
| 裸 vec 索引消费面 | grep 全引擎 `CLUX_EXPR_FUNC_DECL_*` 槽常量：仅 `node_func_decl.c` 访问器实现 + `semantic.c` classflat_slot_type 一处，全为具名形态；**零裸下标消费点**（泛型物化链 inst_clone / check_type_eval 均复核在内） | B 的「槽位协议破坏面」实为空集——既定纪律「具名 children 下标即字段名」已被全量遵守 |
| 树克隆通道 | 仅三个树克隆器：`desugar_clone`（desugar.c:585）、`inst_clone`（semantic.c:2325）、`po_clone`（output.c:137）——均为 kind+loc+children 逐槽 verbatim 克隆（NULL 槽保留下标），无任何 per-kind 字段拷贝通道 | B 标记随 children **免费自动传播**（v2 命门零接线）；A 需三处克隆器显式补字段拷贝，且未来新增克隆层须记得同步 |
| node_t 结构 | `node_t` 完全通用（kind+children+location+parent），**零 per-kind 字段先例** | A 将为两函数专属信息引入全新存储维度，破坏「children 兼作 array 与 map」既定语言 |
| unparse/JSON | unparse FUNC_DECL（unparse.c:471）与 func_decl_node_to_json（node_func_decl.c:66）均经具名访问器渲染，未命名的槽静默跳过 | B 追加槽对序列化面**非破坏**（标记属引擎内部信息，本就不参与 round-trip 文本） |
| 内存 | A 对全部节点加位+指针（每节点约 16B × 全 kind）；B 仅标记节点付槽位开销 | B 显著占优 |

**定夺形态（候选 B 细化）**：`node_func_decl.h` 追加两具名槽——

```c
#define CLUX_EXPR_FUNC_DECL_ANNOTATION_KEEP 7 /* [[#keep()]] 原 EXPR_BUILTIN 节点，NULL=未标记 */
#define CLUX_EXPR_FUNC_DECL_ORIG_NAME 8       /* LITERAL_STRING 节点，NULL=未附着 */
#define CLUX_EXPR_FUNC_DECL_CHILDREN_SIZE 9   /* 7→9 */
```

- KEEP 槽存用户 `[[#keep()]]` 装饰器的**原 EXPR_BUILTIN 节点**（原样
  搬入：presence 即 keep 位，loc 供诊断定位）；拦截点从 STMT_FUNC
  装饰器变长尾（closure 逐装饰器访问器复制面，closure.c:557）**搬
  入 FUNC_DECL 固定槽**，绕开变长区。
- ORIG_NAME 槽统一存 **LITERAL_STRING 节点**或 NULL：用户
  `[[#name("x")]]` 由拦截器抽取实参字符串字面量节点搬入；合成点/
  install 自动附着（D3）合成 LITERAL_STRING——用户与自动附着同构，
  reach/cbe 只见字符串。
- **零新增 node kind**（复用 EXPR_BUILTIN/LITERAL_STRING，规避
  「AST 节点落地五层清单」全套落地义务）。
- 重复标记（两个 keep / 两个 name）→ ERROR（英文文案）。

### 2.3 D3：orig 名自动附着——parse/install 附源码名，合成点附语义名

**决策**：orig 名三优先级（高→低）：

1. 用户 `[[#name("x")]]` 显式覆盖；
2. 合成点产生时附**语义名**（defer 语义名、钩子语义名、closure 语义
   名——由合成点在创建 FUNC_DECL 时显式提供）；
3. parse/install 后对 FUNC_DECL 自动附**源码名**（此时名叶仍是用户
   源码名；post-mount/lift 后名叶被 mangle 为 `$f$N` 形态——不在此
   时附着则分析期与 cbe 只能显示 mangled 名）。

**实现要点**：附着动作在 install 段对每个入树 FUNC_DECL 做一遍
（用户显式标注不覆盖——拦截时按优先级短路）；合成点在各自的创建
路径上提供语义名（classhook 四钩子/defer func/$copy/$assign/closure
退化物——打标清单 D4 对应行顺带附名）。

**验收**：lift（mangling）后树上每个 FUNC_DECL 都有 orig 名；白盒
golden 断言 `[[#name("foo")]]` > 合成语义名 > 源码名优先级序。

### 2.4 D4：keep 打标清单——合成/协议点显式打标（核对表）

**决策**：以下产生点在其产物 FUNC_DECL 节点上**显式打 keep 标记**
（漏打即分析层误报，以核对表验收——豁免完备性的唯一保证）：

| # | 打标点 | 层 | 说明 |
|---|--------|----|------|
| 1 | `pub`/`export` 函数 | install | pub = API 面，自动打标（导出即公开可达） |
| 2 | main 入口协议函数 + cluxrt_entry 链 | install / cbe 跳板 | 入口协议（US202612170003 按名代理）——树上 main 代理函数打标 |
| 3 | classhook 四钩子合成体（`__init__`/`__init_copy__`/`__dispose__`/`__eq__` 等） | classhook | 合成钩子 + 用户手写钩子成员一并打标（classdown 转写后标记随克隆传播） |
| 4 | defer func 合成体 | desugar（N1） | defer→func 对象产物 |
| 5 | `$copy`/`$assign` 合成体 | lifecycle | 非平凡递归通道产物 |
| 6 | 闭包退化物 | closure（N2） | 退化合成函数。**不恒补 keep**（T2.3 收紧）：KEEP 标记经 D10 克隆协议从原 FUNC_DECL 继承，仅用户 keep 的闭包退化物豁免——被引用的普通退化闭包天然经挂载点引用边保活。退化 var 自挂载名（var 名与 `$callee` 值共用同一 id 叶）在 reach 层做同名抑制（suppress），不产生伪种子 |
| 7 | 用户 `[[#keep()]]` | decorate | D1 拦截落标 |

**注意**：keep 标记是「豁免 + root」双语义——打标清单上的实体即使
字面无调用点也零警告；其引用闭包经 BFS 保活。**编译态消费（exec-1/
comptime 求值）不打标不保活**：求值是安装期消费不遗留产物引用，终态
树按产物真实引用判定（裁决 15）。

**方案对比**（为什么不用豁免位图区分「纯豁免」与「root」）：

| 方案 | 优点 | 缺点 |
|------|------|------|
| A. 单一 keep 位（采纳） | 语义单点（keep = 豁免 = root）；实现最小 | 「豁免但不作为 root」的场景当前不存在（豁免面全部天然是 root 合理——pub/入口/合成协议点的引用闭包都应保活） |
| B. keep/exempt 两位 | 可表达「豁免不保活引用闭包」 | 当前无此需求；两位语义差异带来分析层复杂度与文档负担 |

### 2.5 D5：终态可达性分析层——层表 classdown 后新层 `reach`

**决策**：g_pipeline 层表 classdown 之后、output 之前插入一条新层：

| 表位 | 层名 | 组 | 形态 | 变换语义 |
|------|------|----|------|----------|
| 18 | reach | liveness | IN_PLACE | 只读分析：函数名表 + roots（keep 标记集合）单遍 BFS；不可达 FUNC_DECL → warning（orig 名，级联报根）+ 节点 unused 标注；带错 identity 直通 |

（v1 曾在表位 17/19 插 idle unused/prune 双层——已回退；现表恢复
原 20 层，本 story 只增一层，classdown 保持表位 17 后 reach 为 18、
后续层顺移，文档层表 20 → 21。）

**落点理由**（classdown 后、output 前）：

- **classdown 前**：树上仍有 class 形态（classhook 钩子转写前）、
  magic 派发尚未全部固化——引用边不可靠（v1 被迫靠登记表前置的原因）。
- **classdown 后**：类 C 终态——comptime 已展开、class→struct 已转写
  （标记随克隆传播到转写产物）、magic 已固化直调（solidify 批次 M2
  完成）、闭包已退化（N2）、mangling 已完成（N3/N4）——函数引用边
  就是树上的名字事实，可达性退化为「函数名表 + BFS」。
- **output 前**：分析产出（unused 标注）随 pass_output 纯克隆进
  program_t，cbe 可消费；warning 在产物固化前发出。

**方案对比**：

| 方案 | 优点 | 缺点 |
|------|------|------|
| A. classdown 后独立层（采纳） | 信息完备期做分析（v2 核心裁决）；分析只读不改树，verify 契约简单 | 新层一条 |
| B. 并入 classdown 尾部 | 零新层 | 机械转写 × 可达性分析两类性质不同的变换叠加，违反单层单变换纪律 |
| C. 并入 pass_output 头部 | 就近产物 | 输出期纯克隆零变换职责被污染；warning 与标注混入克隆代码 |

**verify 契约**（verify.c 表扩一行）：reach 后——树上节点结构与
reach 前一致（只读不变式，仅节点新增 unused/keep/orig 元数据断言可
用）；带错入口 identity 直通。

**算法**（reach 层内）：

1. 扫描树建函数名表（mangled 名 → FUNC_DECL 节点）与引用邻接表
   （函数体内名字叶引用 → 边）。
2. roots = keep 标记节点集合。
3. worklist BFS 自 roots 沿边传播 reachable（O(V+E)，死互递归环
   天然安全——不可达环整体不入队）。
4. 不可达 FUNC_DECL 集合按源码序遍历：未抑制者报一条 warning
   （orig 名）——自根沿不可达内部边传播抑制标记（级联只报根，
   含环闭包按源码序取首）。
5. 不可达根节点落 unused 标注（供 cbe 渲染 attribute）。

### 2.6 D6：不剪枝——产物保留，cbe attribute 标注

**决策**：reach 层只读 + 标注，零剔除；unused 函数完整保留在
exec/cbe 产物。

**cbe 渲染**（消费 reach 产出标注）：

- unused 函数定义渲染 `__attribute__((unused))` 前缀——下游 `cc`
  编译零 `-Wunused-function` 警告；
- 非原名函数（orig 名 ≠ 渲染名）渲染 `/* orig: xxx */` 行注释——
  mangled 名旁标人类可读名。

**方案对比**（剪 vs 不剪）：

| 方案 | 优点 | 缺点 |
|------|------|------|
| A. 不剪 + attribute（采纳，用户裁决） | exec 路径与故事前行为完全一致（零产物破坏风险）；cbe 产物 cc 零警告；实现面小（无剔除/无 verify 结构断言） | 死代码留产物；链接期需 -ffunction-sections/--gc-sections 剔除 |
| B. reach 层顺带剪除 | 产物精简 | 剪除是高破坏性动作（v1 教训）；exec/cbe/测试三面产物断言全要归因；本 story 语义收益（警告）不依赖剪除 |

**理由**：本 story 的业务价值是「死代码可观测」——警告 + 标注已达成；
剪除是「产物精简」诉求，可由链接器或后续 story 低风险接手。

### 2.7 D7：WARNING 通道零接线启用

**决策**：复用既有 diag 三级枚举与渲染通道（与 v1 设计同款，v1 实现
已回退但设计仍有效）：

- 登记：`clux_context_diag(ctx->engine, CLUX_DIAG_WARNING, loc, ...)`——
  context.c 通用级别人口现成。
- 渲染：cmd/build.c `build_print_diags` 全量遍历 diags 不过滤级别，
  `clux_diag_to_string` 的 level_name 通道产出 `warning` 首行前缀。
- 阻断语义：`clux_context_diag_has_error` 只数 ERROR 级——warning
  天然不阻断不拦截产物。
- 文案：英文（新代码报错/警告一律英文纪律），报 orig 名 + 引导动作。

诊断样例：

```
warning: function 'foo' is never used
  note: remove it, or keep it explicitly with [[#keep()]]
```

### 2.8 D8：带错免检门

**决策**：reach 层入口查 `clux_context_diag_has_error(ctx->engine)`——
命中即 identity 直通（不报 warning、不落标注）。错树不可判可达
（引用链不完整），免检避免噪音。pipeline_output 入口既有 has_error
守卫语义不变。

### 2.9 D9：反射留口契约——keep 标记即通道

**决策**：`[[#keep()]]` 的节点标记就是 #519 反射的对接面——反射实现
在编译期消费实体时对相应节点打 keep 标记即豁免 unused 警告。反射实现
不触碰 reach 层；reach 层不感知反射。

**方案对比**（v1 use_registry API vs v2 标记）：

| 方案 | 优点 | 缺点 |
|------|------|------|
| A. keep 标记（v2 采纳） | 零专用 API 表面；与用户语法同构（反射消费 = 编译器替用户打 keep）；标记传播/分析全链路免费复用 | 反射实现需接触 AST 节点（对反射实现而言天然成立——反射本来就在编译期操作语义信息） |
| B. use_registry 登记 API（v1） | API 边界清晰 | 侧表方案已整体回退；多一套与标记体系并行的豁免通道 |

### 2.10 D10：标记克隆传播审计——REBUILD 层全量断言

**决策**：标记传播是 v2 的命门——实现期 T1-T2 须：

1. ~~**裸 vec 索引消费面审计**（若 D2 选候选 B）~~：T0.1 已完成
   （2026-12-19）——全引擎**零裸下标消费点**（泛型物化链/check_type_eval
   复核在内），证据表见 §2.2。
2. **per-pass 传播断言**：白盒测试对每个 REBUILD 层构造带
   keep/orig/unused 标记的入树，断言出树对应克隆节点标记不丢
   （`per-run 状态须轮入口清空`同类教训：靠约定不靠测试的传播链
   必漏）。
3. **合成点打标核对表**（D4 表）固化为测试：合成产物零 unused 警告
   断言（classhook/defer/$copy/$assign/closure/入口链六面）。

---

## 3. 数据模型变更

### 3.1 标记形态（D2 已定夺：候选 B——FUNC_DECL 两具名槽）

```c
/* include/parser/node_func_decl.h */
#define CLUX_EXPR_FUNC_DECL_ANNOTATION_KEEP 7
#define CLUX_EXPR_FUNC_DECL_ORIG_NAME 8
#define CLUX_EXPR_FUNC_DECL_CHILDREN_SIZE 9 /* 原 7 */

void func_decl_node_set_annotation_keep(node_t *self, node_t *keep_marker);
node_t *func_decl_node_get_annotation_keep(node_t *self); /* NULL=未标记 */
void func_decl_node_set_orig_name(node_t *self, node_t *str_literal);
node_t *func_decl_node_get_orig_name(node_t *self); /* NULL=未附着 */
```

- KEEP 槽：`[[#keep()]]` 原 EXPR_BUILTIN 节点（presence 即豁免位，
  loc 供 warning 定位）；ORIG_NAME 槽：LITERAL_STRING 节点（用户
  `[[#name("x")]` 实参与合成点/install 自动附着的统一承载）。
- 零裸下标消费面 + 三克隆器逐槽 verbatim + unparse/JSON 具名渲染
  ——审计证据见 §2.2 T0.1 结论表。
- unused **标注**不占树槽：reach 层（IN_PLACE 只读）在层内以
  节点指针键 hash 表承载 `unused` 判定结果，cbe 消费后随层释放；
  树上不落第三标记（不剪枝语义下产物无需回写）。

### 3.2 层表变更：g_pipeline 追加 reach 条目

**文件**：`src/sema/pipeline.c`

```c
static const pass_slot_t g_pipeline[] = {
    /* 1..17 不变（comptime..classdown） */
    {18, "reach", PASS_IN_PLACE, pass_reach, shell_reach},
    /* 后续层顺移 */
};
```

新层文件：`src/sema/reach.c`（IN_PLACE 只读分析 + 标注 + warning；
架构分离纪律：分析层独立文件）。

---

## 4. 接口设计变更

### 4.1 新增接口

```c
/* reach（表位 18，liveness 组）：终态可达性分析层。
   只读分析：函数名表 + roots（keep 标记集合）单遍 BFS；
   不可达 FUNC_DECL → warning（orig 名，级联报根）+ unused 标注；
   不剪枝（树结构零变化）；带错 identity 直通。 */
node_t *pass_reach(pipe_ctx_t *ctx, node_t *tree_in);
```

装饰器内建拦截（decorate 段内部函数，或 sema 内建消费点扩展）：

```c
/* 装饰器求值前识别 #keep/#name 内建：落标 + 删装饰器节点。
   返回 true 表示已消费（不进 exec-1 求值通道）。 */
bool sema_consume_marker_builtin(pipe_ctx_t *ctx, node_t *decorator,
                                 node_t *target_decl);
```

### 4.2 修改接口

| 接口/落点 | 变更 | 说明 |
|-----------|------|------|
| decorate 段（semantic.c） | 装饰器求值应用前拦截两内建 | D1 |
| install 段 | FUNC_DECL orig 名自动附着 + pub 打标 | D3/D4 |
| 合成点（classhook/desugar/lifecycle/closure） | 产物打 keep 标 + 附语义名 | D4 |
| verify 契约表（verify.c） | 追加 reach 行 | D5 |
| cbe（transform/printer） | attribute + orig 注释渲染 | D6 |

---

## 5. 流程设计

### 5.1 标记流与分析全链路时序

```mermaid
sequenceDiagram
    participant U as 用户源码
    participant I as install 段
    participant D as decorate 段
    participant M as 洋葱层群（归一期 REBUILD）
    participant R as reach 层（classdown 后）
    participant O as pass_output
    participant C as cbe

    U->>I: [[#keep()]] / [[#name("x")]] 装饰函数；pub 函数
    I->>I: FUNC_DECL orig 名自动附着（源码名）<br/>pub 函数 keep 打标<br/>main 入口链打标
    I->>D: 装饰器节点进 decorate
    D->>D: 求值前拦截 #keep/#name<br/>→ 节点标记落位 + 装饰器节点删除
    D->>M: 含标记树逐层 REBUILD
    Note over M: classhook/desugar/lifecycle/closure 合成点打 keep + 附语义名<br/>标记随克隆免费传播（D10 断言）
    M->>R: 终态树（类 C 形态：无 comptime/class/magic 派发/闭包）
    alt has_error
        R-->>R: 带错 identity 直通（免检）
    else
        R->>R: 函数名表 + roots（keep 集合）BFS<br/>不可达 → warning（orig 名，级联报根）+ unused 标注<br/>不剪枝
    end
    R->>O: 纯克隆 → program_t（含 keep/orig/unused 标注）
    O->>C: cbe 消费标注
    C-->>C: __attribute__((unused)) + /* orig: xxx */ 渲染<br/>cc 零警告
```

### 5.2 级联抑制算法步骤（reach 层内）

1. 函数名表 + 引用邻接表（单遍扫树）。
2. roots = keep 标记节点集合；worklist BFS 传播 reachable（O(V+E)，
   环安全）。
3. 不可达集合按源码序排序。
4. 逐不可达实体：未抑制者取根 → 报一条 warning（orig 名）→ 自根沿
   不可达内部边传播抑制标记。
5. 不可达根节点落 unused 标注。

**幂等不变式**：复跑零漂移——标记是节点态（确定性）、BFS 确定性、
源码序确定。

### 5.2.1 终态树引用形态→边建法对照表（T2.1 调研定夺，2026-12-19）

**前置事实修正**：语义期收尾挂载器 mount（`mount_ids` 于 typecheck
层尾调用，typecheck.c:2368）在 reach（表位 18）**之前**已把值位置
函数引用换为 id 叶（「CALL callee 及全部值位置裸名叶按作用域栈解析
命中函数绑定 → 换 id 叶」，mount.c:12-14）。因此 reach 扫树时函数
引用形态是 **`$f$N` id 叶体系**，非源码名叶体系；$ 保留字保证 id
文本与源码名零碰撞。早段「reach 扫树时引用仍是名字叶」的推断作废，
本表为定夺版。

**名表构建规则**：键 = 有体 FUNC_DECL 的 NAME 叶文本（不动点 id
协议保证模块级唯一）；实体 = 有体 FUNC_DECL（无体前向声明壳跳过
——非消费实体）；引用判定 = 全树任意名形叶（SYMBOL /
LITERAL_IDENTIFIER、零孩子）文本精确命中名表键，不限 CALLEE 槽位；
FUNC_DECL 自身 NAME 槽除外（自环无意义）。

| # | 引用形态 | 终态树 AST 形态（证据） | 边建法 | 白盒断言用例设计 |
|---|----------|------------------------|--------|------------------|
| 1 | 名字叶调用 | `EXPR_CALL`，callee = `$f$N` id 叶；FUNC_DECL NAME 槽同名 id 叶（FixpointMountTest golden：定义名 `$f$1`/callee 同名） | callee 叶文本 == 名表键，精确匹配 | `func g(): i32 { return 1; }` + main 内 `return g();` → g 零 warning；反例：声明未定义的 `cb()` 引用不换叶（ForwardDeclNotMounted golden），无体壳非实体不分析、其引用叶不建边 |
| 2 | 取地址 `.&` | `EXPR_BINARY(".&", id 叶, NULL)` 后缀无右叶（test_cbe.cpp:1019 make_binary(".&", ident, nullptr)；test_closure golden `$f$2.&`） | `.&` 左叶按值位置名叶同规则命中名表 | main 内 `var p = g.&;` → g 经左叶边可达，零 warning |
| 3 | 函数值传递 | 值位置裸名叶（var 初值/实参/闭包 `$callee` 字段值）——mount T12 修①已换 id 叶（golden `var fp = $f$1;`，局部遮蔽 `var q = h;` 不换）；cbe transform.c:357 `$callee` 消费同形态 | 全树名形叶文本命中名表即建边（不限槽位） | 高阶 `func run(f: func(): i32): i32 { return f(); }` + main 内 `run(g)` → g 经实参名叶边可达，零 warning |
| 4 | 协议点跳板（cluxrt_entry 链） | **终态树零 AST 节点**——跳板由 cbe printer 生成 C 文本（printer.c:1107-1131），`<prefix>_main` 引用不经树 | **无**——main 可达性完全由 install 段 keep 标记承载（D4 表 #2，T1.3） | `func main(): i32 { return 0; }` 零 warning（T2.3 keep 面复用 pub/main 豁免断言） |
| 5 | 方法调用（补充形态） | `s.m(args)` mount 期固化为普通调用：callee 换方法 id 叶（同 "S.m" 键幂等取号）+ receiver 前置首参（mount.c:20-28）；method 趟全局化后方法 FUNC_DECL 名叶同为该 id | 与 #1 同规则（id 叶精确匹配） | struct 方法 + main 内 `s.m()` → 方法零 warning |

**遮蔽安全性**：mount 对命中变量/形参/捕获遮蔽的裸名不换叶
（保持源码名），源码名与 `$` id 键零碰撞 → 遮蔽物永不误建边；
先声明后定义场景引用叶统一按绑定 id 换叶（定义挂载取号），
与 NAME 槽一致。

**观察项归因**（调研副产物记录）：
- **$eq 按需合成**（mount.c:546-575，#546 批 3）：typecheck 尾追加
  的有体 FUNC_DECL，无 orig/keep 标记（晚于 install sweep）；但
  「本比较点整节点固化为普通调用」——合成点即引用点，合成体恒被
  引用，reach 边天然成立，**无需补 D4 核对表**。T2.3 可加含 `==`
  的 class 用例断言零 warning 兜底。
- **flowcheck 对 N5 $copy 合成体 `self.c.&` 转传 `*out` 履约 DFA
  缺口**：flowcheck 层域问题（与 reach 无关），记录为 flowcheck
  独立立项候选，不在本 US 范围。

---

## 6. 风险与缓解

| 风险 | 可能性 | 影响 | 缓解措施 |
|------|--------|------|----------|
| REBUILD 层克隆丢标记（v2 命门） | 中 | 高 | D10 per-pass 传播断言（每层 golden 补标记断言）；候选 B 时裸 vec 索引消费面审计 |
| 合成点漏打 keep → 分析层误报 | 中 | 中 | D4 核对表固化为测试（六面豁免断言）；误报表层可观测（warning），不破坏产物 |
| 分析层引用边漏建（终态树上引用形态超出名字叶范围——如取地址、函数值传递） | 中 | 高 | 终态树形态核对：T2.1 已完成五形态调研（§5.2.1 对照表——mount 换 id 叶先于 reach，$id 体系精确匹配）；e2e/conformance 全量回归 |
| orig 名附着点晚于 mangling → 报 mangled 名 | 低 | 低 | D3 附着时机锁定 install 段（mangling 前）；白盒断言 |
| cbe attribute 渲染位置不兼容（老 cc 不识别 attribute） | 低 | 低 | cbe 目标 C 编译器已按主流 cc（gcc/clang/msvc 豁免路径已有先例）；e2e cc 零警告断言 |
| WARNING 渲染首现（level_name 通道从未走量） | 低 | 低 | M1 冒烟断言 `warning:` 前缀 + 退出码 0 |

---

## 7. 待解决问题

- [x] D2 标记存储形态定夺（候选 A vs B）——T0.1 审计完成
      （2026-12-19）：定候选 B，两具名槽签名已回填 §3.1，审计证据
      见 §2.2 T0.1 结论表。
- [x] 终态树引用形态调研：函数值传递/取地址/协议点跳板等非名字叶
      引用形态在 reach 层的边建法——T2.1 完成（2026-12-19）：
      五形态对照表 + 名表构建规则回填 §5.2.1；关键事实修正——
      mount 换 id 叶先于 reach，引用体系为 `$f$N` id 叶。
- [ ] `[[#keep()]]`/`[[#name()]]` 用于 var/非函数实体时的诊断形态
      （本轮仅函数面——预计「marker applies to functions only」
      英文 error；实现期核实装饰器目标判别点）。
- [ ] 跨模块场景：import 消费侧对导出模块实体的 unused 语义——
      pub 打标天然豁免导出实体（keep 集合含全部 pub）；非导出实体不
      跨模块可见，天然无跨模块引用边。多模块 e2e 实证。
- [ ] AST 可达性分析的固有消费盲区（T3.2 conformance 归因发现，
      2026-12-19）——三类终态树上零引用边但语义上被消费的形态会产生
      unused warning 误报，属 AST 分析的语义边界而非 reach 实现缺陷：
      1. **泛型魔法模板物化**（Pair.__add__[U]）：消费走 solidify
         物化实例，模板本体树留而无人引用 → 误报；
      2. **类型判等编译期折叠**（AlwaysEq.__eq__）：`assert(a==b)`
         批3通道折成常量，树上零引用边 → 误报；
      3. **帧外 __call__ 渲染期固化**（Ticker.__call__）：test 块内
         `t()` 的 __call__ 在 cbe 渲染期固化，AST 不可见 → 误报
         （对照 Adder.__call__ 帧内固化有边、不报）。
      裁决待定：豁免面扩展（消费方合成点打 keep，T1.4 模式推广）
      vs 接受噪音（warning 不阻断门禁）。三类盲区实体均为 conformance
      语料消费函数，不影响 CbeConformanceGate（has_error 判据）全绿。

---

## 合并检查清单

- [ ] §2 设计决策（D1-D10）合并至全量 DESIGN.md 新增章节
      「unused 治理——AST 标记与终态可达性分析（US202612180001 v2）」
- [ ] 层表 20 层 → 21 层（reach 18，后续顺移）
- [ ] 反射留口契约（D9）固化——#519 对接面唯一描述
- [ ] mermaid 图表可正常渲染
- [ ] 白皮书同步章节（M4 文档批）

## 约束

- 设计与 DESIGN.md 架构风格一致：洋葱层表纪律（层名=文件名=变换
  语义）、pkg 内存纪律、children 协议、allocator 统一通道
- 每个设计决策有理由与备选对比（D1-D10）
- keep 标记单点化是硬约束（roots 唯一输入；#519 契约）
- 不剪枝裁决贯穿：reach 只读 + 标注，产物结构零变化
- 与 delta-spec §5.30 十条规则逐条可追溯（规则 1↔D1、规则 2-3↔D1/D3、
  规则 4↔D2/D10、规则 5↔D4、规则 6↔D5、规则 7↔D6、规则 8↔D6、
  规则 9↔D7/D8、规则 10↔D9）

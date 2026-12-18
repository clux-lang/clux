# US202612180001 Design 增量设计

> 本文档描述对 DESIGN.md 的增量变更。
> 完成后需合并到全量 DESIGN.md 中。

---

## 1. 设计背景

### 1.1 设计目标

落地 sema 侧 unused 治理与输出期剪枝（SPEC §5.30）：

1. **引用登记表基建**：per-entity 引用状态表 + 登记谓词 API——编译期
   感知实体引用的单一通道，剪枝判定唯一输入；为 #519 静态反射预留
   登记通道（反射可达 = 登记引用 = 免剪枝）。
2. **unused 检查趟**：手写未使用函数/全局 var → 英文 warning（不阻断、
   不计 has_error）；活函数未读形参 → warning + 体内自动插
   `_ = <param>;`；死闭包级联抑制（只报根）；豁免面五类零误报。
3. **输出期剪枝趟**：登记表零引用且无豁免的实体从产物树剔除（手写+
   合成静默；类型不剪；带错免剪）——test 孤儿经通道语义自然消解
   （剪枝零 test 特判），exec/cbe 共享同一剪枝后产物。
4. **test 块忽略前移**：build/run 路径 sema 入口忽略顶层 test 块
   （#529 cbe 擦除趟退化为防御），孤儿在引用登记层自然浮现。

### 1.2 设计约束

1. **剪枝判定单点化**：unused 检查与剪枝只读登记表——禁止剪枝趟内
   按名/形态/通道的散落可达性特判（含 test 特判）。
2. **登记谓词 API 签名稳定**：反射实现（#519）未来只调登记 API 即可
   改变剪枝行为，剪枝实现不感知反射。
3. WARNING 级复用既有 diag 枚举（ERROR/WARNING/NOTE 三级已定义），
   不新建通道；has_error 只数 ERROR 级的语义不变。
4. 全量编译时间增幅可忽略：逐引用登记 O(1)，死闭包传播线性收敛
   （worklist，无不动点循环）。
5. 带错免检免剪：任一层产出 ERROR 后，unused 与 prune 趟跳过。
6. pkg 内存纪律不破坏：产物树永不逐节点销毁（见 2.4 决策 D5）。

### 1.3 非目标

- `clux test` 子命令实现（本 story 固化 test→export func 翻译契约，
  实现+运行/报告链另立项）。
- 静态反射实现本身（#519 metadata 失败面——只留登记通道）。
- 类型/字段/enum 成员/import 的 unused 治理；lint 豁免注解
  （`[[allow(unused)]]` 类机制）。
- cbe 侧独立剪枝（cbe 消费剪枝后产物，validate.c 既有擦除分支保留
  为防御）。

---

## 2. 设计决策

### 2.1 D1：登记表挂 pipe_ctx（per-run 单份）

**决策**：`use_registry_t` 作为 `pipe_ctx_t` 新显式字段 `uses`，
`pipeline_onion_run` 入口构造、收尾销毁——层群经 ctx 显式字段读写
（§5.18.2 规则 5 纪律）。

**背景**：登记状态的消费者跨段分布——语义期/归一期各层写（登记引用），
检查期 unused 层读写（算闭包+报 Warning），输出期 prune 层只读（剪枝）。
必须全层可见且与单次管线运行同生命周期。

**方案对比**：

| 方案 | 优点 | 缺点 |
|------|------|------|
| A. pipe_ctx 显式字段（采纳） | per-run 生命周期天然对齐；跨 run 零漂移；层间传递走既有纪律 | pipe_ctx 再增一字段 |
| B. 挂 sema_t | sema 是跨层既有借用通道 | sema 跨多次 walk 存活——per-run 状态挂 sema 需入口清空，重蹈 type_results 跨 run 残留+地址复用假命中的覆辙 |
| C. 不落表，剪枝趟内扫描树自行判可达 | 零新结构 | 直接违反裁决 8（登记表是唯一输入）与反射留口契约 |

**理由**：pipe_ctx 已是单次运行一份的跨层状态容器（install_cursor/
fixpoint 组先例）；登记表语义就是 per-run（同一源码复跑登记表状态
一致是 §5.30 规则 1 的验收条件），per-run 容器装 per-run 状态。

### 2.2 D2：实体键 = 不动点 id（非 node 指针）

**决策**：函数/全局 var 的登记键 = 实体不动点 id（原生/具名原名即 id，
合成 `$f$N`/`$eq` 等结构化路径键）；形参键 = 函数 id + 形参名组合
（`<func_id>` + 形参标识），形参无独立 id。

**背景**：登记发生在 typecheck（check-1，固化树上），消费发生在
unused 层（erase_out 后）与 prune 层（classdown 后）——中间隔着
desugar/closure/lifecycle/hoist/classdown 等 REBUILD 层的整树重建，
AST 节点指针在这些层克隆后全部失效。

**方案对比**：

| 方案 | 优点 | 缺点 |
|------|------|------|
| A. 不动点 id（采纳） | check-1 后树上 id 叶跨层稳定（§2.5.8 协议：提升类层只改表内展示名，id 叶零改写；classdown 机械转写不改 id）；prune 天然与 output 期 id 消解协议同键 | 需经 fixpoint 表取 id，登记点多一次查表 |
| B. AST 节点指针 | 登记点无需查表 | solidify/classdown REBUILD 克隆后指针失效——错剪/漏剪；且重蹈「按指针为键的管线状态」历史坑 |
| C. 实体展示名字符串 | 直观 | 归一期 mangling 改展示名（lift/method 全局化），名字不稳定 |

**理由**：不动点 id 是本引擎为「跨层实体同一性」专门设计的稳定键；
登记表键选型必须与 id 协议对齐，否则 prune 层（classdown 后）无法
按同一键回查。

### 2.3 D3：层表扩展——unused 层（表位 17，verification 组收尾）+ prune 层（表位 19，output 组首层）

**决策**：g_pipeline 表插入两条新层，classdown 顺移：

| 表位 | 层名 | 组 | 形态 | 变换语义 |
|------|------|----|------|----------|
| 17 | unused | verification | IN_PLACE | check-3：读登记表算活根可达闭包 → 死闭包报根 warning + 活函数未读形参 warning/discard 插入；带错 identity 直通 |
| 18 | classdown | classdown | REBUILD | （自 17 顺移，语义不变） |
| 19 | prune | output | IN_PLACE | 读登记表剔除死实体（只摘 children 指针不逐节点销毁）；类型不剪；带错 identity 直通 |

文档层表（§2.5.2）自 20 层扩为 22 层（unused 19 / classdown 20 /
prune 21 / output 22）。

**背景**：unused 检查是检查期动作（warning + 形参 discard 微变换），
输出期前完成；prune 是输出段首动作（output 纯克隆零感知——pass_output
零改动，剪枝在独立层完成）。

**方案对比**（unused 层落点）：

| 方案 | 优点 | 缺点 |
|------|------|------|
| A. erase_out 之后、classdown 之前（采纳） | 检查期段完整收尾（flowcheck→erase_out→unused）；discard 插入语句避开 erase_out 擦除扫描交互；形参 discard 在 classdown 机械转写前插入即被转写携带 | 层表位数字迁移（测试 golden 归因） |
| B. flowcheck 之前 | discard 语句可被 flowcheck DFA 复核 | `_ = param;` 无控制流/DFA 面，复核无收益；且 flowcheck 报错场景下 unused 会被带错门跳过，顺序反而耦合 |
| C. 并入 pass_output 头部 | 零新层 | 输出期纯克隆职责被污染（违反 §5.10 规则 6 修订后的「剪枝→纯克隆」两动作分立形态）；无独立 verify 边界 |

**方案对比**（prune 层落点）：

| 方案 | 优点 | 缺点 |
|------|------|------|
| A. classdown 之后独立层（采纳） | 变换单元拆层纪律；classdown 机械转写后实体形态最终化（class→struct 转写产生的最终函数实体）才是剪枝判定对象；output 层（pipeline_output 独立入口）零改动 | 新层一条 |
| B. 并入 classdown 尾部 | 零新层 | 职责混合（机械转写 × 引用语义计算两类变换叠加，违反单层单变换纪律） |
| C. 剪除动作放 pass_output 内 | 就近 id 消解 | 破坏输出期零感知；cbe/exec 消费协议测试失去独立剪枝边界 |

**理由**：洋葱层表的设计纪律是「变换单元拆层」——unused（检查+微变换）
与 prune（产物剔除）是两个独立变换单元，各有独立 verify 契约；
classdown 在剪枝前的必要性：class 钩子经 classdown 转写为 struct 函数
后的最终实体形态才是登记表消费面（classhook 期按钩子名登记豁免，
转写后 id 保留——键同构）。

**verify 契约**（verify.c 表扩两行）：

- unused 后：树上函数体首可含 `_ = <param>;` discard 语句（#368 通道）；
  无新增 ERROR 级诊断；带错入口 identity 直通不留残留。
- prune 后：登记表 used=false 实体从 PROGRAM children 消失；类型声明
  （STMT_TYPE/STMT_ENUM/STMT_UNION/STMT_STRUCT/STMT_INTERFACE）计数
  与剪前一致（类型不剪）；树上 id 叶零变化（剪枝零改写）。

### 2.4 D4：登记点清单——登记谓词 API 是唯一写入通道

**决策**：全部登记/豁免经 use_registry API 写入，来源分散在各层：

| 登记点 | 层 | 动作 |
|--------|----|------|
| pub/export 声明 | install | `use_mark_exempt`（USE_EXEMPT_EXPORT）——声明入 exec-1 时见导出修饰即标 |
| main 入口 | install | `use_mark_exempt`（USE_EXEMPT_ENTRY）——按名代理协议（US202612170003），安装扫描时按名标记 |
| comptime var/init 求值引用 | install | init AST 求值前标识扫描登记引用边（防 exec-1 求值通道引用漏登记导致误剪——见风险 1）；模块级 var（普通+comptime）init 内全部名字叶登记为模块级活根引用（`use_mark_use` referrer=NULL） |
| 装饰器函数体 | decorate | `use_mark_exempt`（USE_EXEMPT_DECORATOR）——装饰器应用时装饰器函数与被装饰原函数双双登记 |
| 合成钩子 | classhook | `use_mark_exempt`（USE_EXEMPT_MAGIC）——四钩子默认合成 + 用户手写钩子（钩子名成员按名豁免，派发是运行期按形态寻址） |
| magic 固化点 | solidify（mount） | mnt_fix_* 固化钩子调用点时 `use_mark_use`（被固化实体登记引用） |
| 调用点/名字解析 | typecheck（check-1 五文件） | `use_mark_use`（referrer=当前函数 id，callee=被解析实体 id）；check_call_value/check 名字解析逐引用登记——登记谓词 API 的主消费面 |
| 形参读 | typecheck | `use_mark_param`——函数体内名字解析到形参即登记 |
| $eq 判等折叠消费 | typecheck | `use_mark_use`——按需合成体消费点登记 |
| 合成函数入表 | anon/lifecycle | 合成函数创建时登记表建实体项；合成体被消费（dispose/assign 调用退化点）时 `use_mark_use` |
| hoist $-callee 消费 | hoist | `use_mark_use`——hoist_use_scan 扫描 $-callee 调用形态登记消费边；binary callee（EXPR_CALL 叶为二元 `.` 派发，如 `$defer$N.$callee($defer$N.&)` 退化形态）深挖 base 叶登记，防漏登记误剪 |
| 反射消费（未来） | #519 | `use_mark_use`/`use_mark_exempt`（USE_EXEMPT_REFLECT）——本 story 仅固化 API，反射实现另立项 |

**理由**：单点化的本质是「检查与剪枝不写表只读表」——表的内容由各
产生引用/豁免事实的层经统一 API 写入。登记 O(1)（哈希槽位寻址）；
重复登记幂等（set 语义，复跑状态一致）。

### 2.5 D5：prune 剔除形态——只摘 children 指针，不逐节点销毁

**决策**：prune 层 IN_PASS_IN_PLACE 原位剔除——从 PROGRAM children
移除死实体声明节点的挂载指针，**不调 delete_node**；被剔除子树内存
随包 arena 批量释放回收。

**背景**：pkg 内存纪律（pipeline.h 注释：产物树永不逐节点销毁——包
整体销毁即树随 arena 同灭）。classdown（REBUILD）产物树的全部节点
经 work arena 分配，逐节点 delete 与 arena 批释放构成双重释放。

**理由**：剔除语义是「从产物消失」（下游零可见），不是「内存立即
回收」——arena 生命周期管理已覆盖后者。泄漏检测按分配块不按 AST
节点，无检测盲区。

### 2.6 D6：级联抑制算法——活根可达闭包，unused 层内单遍计算

**决策**：unused 层内完成全部计算（prune 只读结果）：

1. **建边**：登记表在 `use_mark_use(referrer, callee)` 时同时维护
   出边表（entity → 引用集合）——登记即建边，无独立建边遍。
2. **活根**：exempt 位非零的实体集合（五类豁免面）。
3. **可达传播**：worklist BFS 自活根沿出边传播 reachable——
   O(V+E) 线性收敛；死互递归环天然安全（不可达环整体不入队，
   不死循环）。
4. **死集合**：登记表实体 − reachable。
5. **级联报根**：死集合按源码序遍历；对每个未抑制的死实体取为
   根报一条 warning，并自根沿**死内部边**传播抑制标记（闭包内
   二次出现不报）——含环闭包整体只报源码序首个。
6. **形参面**：reachable 函数的未读形参 → warning + 体内首插
   `_ = <param>;`（手写；合成函数静默插不报）；死函数的形参
   不报不插（函数整体已报/已剪，级联抑制精神）。
7. **手写/合成判别**：$ 前缀合成名（名字合成三分法）判合成
   ——合成实体零 warning 静默剪除。

**理由**：可达闭包模型统一覆盖三条规则——「未被引用即 unused」
（规则 3）是「不可达」的平凡情形；「级联抑制」（规则 5）是
可达传递性的直接推论；「死闭包按源码序报根」只需死集合内二遍
BFS。避免引入独立传递闭包计算（无不动点循环，符合 DFX P1）。
计算收在 unused 层而非 prune 层：warning 是检查期职责，prune
保持零语义计算纯剔除（读 used 位即可剪）。

### 2.7 D7：test 块入口忽略——pipeline_onion_run 入口扫描丢弃

**决策**：`pipeline_onion_run` 入口（program 校验后、pkg 构造前）
扫描顶层 STMT_TEST 丢弃。此时树为 parser 外树（ext_ast=true，
未进任何 arena），逐节点 delete_node 安全。orchestrator 跨模块
路由同走本入口——忽略对全部 build/run 模块统一生效。

**背景与理由**：

- 语义前移的落点取「引用产生的最早上游」：test 块不进入管线，
  其内部引用根本不发生 → 不进登记表 → 仅被 test 引用的函数
  自然 unused → 随 prune 剪除。零 test 特判（prune 实现无
  STMT_TEST 分支）。
- cbe validate.c:235 既有擦除分支保留为防御（注释更新：语义已
  前移 sema 入口，此处兜底）——#529 冻结白名单不变式零触碰。
- test 路径契约：`clux test` 实现时（另立项）在 sema 入口前把
  顶层 test 块翻译改写为 `export func`——导出即 used，其引用的
  函数自然登记保留可执行。本 story 在入口注释与设计文档固化
  此契约。

### 2.8 D8：带错免检免剪门

**决策**：unused 层与 prune 层入口各查 `clux_context_diag_has_error
(ctx->engine)`——命中即 identity 直通（不报 Warning、不插 discard、
不剪枝）。pipeline_output 入口既有 has_error 守卫语义不变。

**理由**：错树不可判可达（错实体的引用链不完整，剪除错实体产生
二次噪音）；复用 §5.18.2 规则 6 带错纪律。两道门而非一道：
unused 与 prune 分属两段，段间可能产生新 ERROR（classdown 报错
场景下 prune 仍需门）。

### 2.9 D9：WARNING 通道零接线启用

**决策**：复用既有 diag 三级枚举与渲染通道，零新建：

- 登记：`clux_context_diag(ctx->engine, CLUX_DIAG_WARNING, loc, ...)`——
  context.c 通用级别人口现成。
- 渲染：cmd/build.c `build_print_diags` 已全量遍历 diags 不过滤级别，
  `clux_diag_to_string` 的 level_name 通道产出 `warning` 首行前缀
  ——M1 只需冒烟断言渲染前缀。
- 阻断语义：`clux_context_diag_has_error` 只数 ERROR 级
  （context.c:2823）——warning 天然不阻断不拦截产物，语义已成立。
- 文案：英文，含实体名 + 引导动作（清理或显式 discard）。

### 2.10 D10：反射留口契约固化

**决策**：use_registry 登记谓词 API 签名即 #519 契约接口（见 §4.1）——
静态反射在编译期感知并消费函数/类型实体元信息时，经
`use_mark_use`（或 `use_mark_exempt` 带 USE_EXEMPT_REFLECT）登记引用，
实体即免剪枝。反射实现不触碰 unused/prune 层；剪枝实现不感知反射。

---

## 3. 数据模型变更

### 3.1 新增数据结构：use_registry_t

**新文件**：`include/sema/use_registry.h` + `src/sema/use_registry.c`

（模块拆分纪律：登记表是独立职责单元——建表/登记/查询/闭包计算/
报根排序，非任何既有层的附属；实现文件含登记谓词 API + 可达闭包
计算 + 级联报根三服务，unused/prune 层文件只是层薄壳。）

```c
/* include/sema/use_registry.h */
typedef struct use_registry_t use_registry_t;

typedef enum {
    USE_EXEMPT_EXPORT    = 1 << 0, /* pub/export——install 标记 */
    USE_EXEMPT_ENTRY     = 1 << 1, /* main 入口——install 标记 */
    USE_EXEMPT_MAGIC     = 1 << 2, /* 魔法派发链钩子——classhook/mount */
    USE_EXEMPT_DECORATOR = 1 << 3, /* 装饰器求值体——decorate */
    USE_EXEMPT_REFLECT   = 1 << 4, /* 反射登记——#519 消费点 */
} use_exempt_kind_t;

use_registry_t *use_registry_create(allocator_t *channel);
void use_registry_destroy(use_registry_t **reg);

/* ---- 登记谓词 API：编译期感知实体引用的单一通道（#519 契约，
       签名稳定——剪枝判定单点化的承载接口） ---- */
/* 引用登记：referrer 引用了 entity_id（登记即建引用边，级联抑制
   的边来源）；referrer 为 NULL 表示模块级/init 引用（活根候选）。
   单次 O(1)，重复登记幂等（set 语义）。 */
int use_mark_use(use_registry_t *reg, const char *referrer_id,
                 const char *entity_id);
/* 豁免登记：entity 属豁免面（活根）；多 kind 可叠加。 */
int use_mark_exempt(use_registry_t *reg, const char *entity_id,
                    use_exempt_kind_t kind);
/* 形参读登记：func_id 函数体内读取形参 param。 */
int use_mark_param(use_registry_t *reg, const char *func_id,
                   const char *param);

/* ---- 剪枝判定唯一输入（unused/prune 层只读） ---- */
bool use_query_reachable(const use_registry_t *reg, const char *entity_id);
bool use_query_param_read(const use_registry_t *reg, const char *func_id,
                          const char *param);
```

内部结构（实现细节，接口不变式）：

- `entity 表`：id → 条目（哈希槽位寻址，key 由调用方提供——容器
  key 纪律）。条目含：exempt 位图、出边集合（被引用实体 id 列表）、
  形参读集合、源码序、reachable 结果位。
- 闭包计算在 unused 层首次调 `use_registry_finalize(reg)`（worklist
  BFS，见 2.6 D6）后 reachable 位只读——prune 层直接查。

**内存通道**：表内全部块内存经构造传入的 allocator_t 统一通道
分配（engine ctx allocator），泄漏检测完整性保持；destroy 单点回收。

### 3.2 修改数据结构：pipe_ctx_t 追加 uses 字段

**文件**：`include/sema/pass_ctx.h`

| 字段 | 类型 | 说明 |
|------|------|------|
| uses（新增） | `use_registry_t *` | 引用登记表（per-run 单份）：pipeline_onion_run 入口 create，收尾 destroy；层群经 ctx 显式字段读写（D1） |

构造点：`pipeline_onion_run` 中 `memset(&ctx,…)` 后随 engine/sema
一并装配；`pass_semantic_abort` 无涉（uses 无跨轮态，直接 destroy）。

### 3.3 层表变更：g_pipeline 追加条目 + classdown 表位顺移

**文件**：`src/sema/pipeline.c`

```c
static const pass_slot_t g_pipeline[] = {
    /* 1..16 不变（comptime..erase_out） */
    {17, "unused",  PASS_IN_PLACE, pass_unused,  shell_unused},
    {18, "classdown", PASS_REBUILD, pass_classdown, shell_classdown},
    {19, "prune",   PASS_IN_PLACE, pass_prune,   shell_prune},
};
```

新层文件：`src/sema/unused.c` + `src/sema/prune.c`（架构分离纪律：
检查趟与剪枝趟分立文件）。onion 装配循环零改动（表驱动自动覆盖）；
run_upto 层名校验域随之覆盖新层名。

---

## 4. 接口设计变更

### 4.1 新增接口

use_registry 登记谓词 API（3.1 节完整签名——反射留口契约接口，
#519 实现方唯一对接面）。

新层入口（pipeline.h 追加声明）：

```c
/* unused（表位 17，verification 组收尾）：读登记表——活根可达闭包
   计算 + 死闭包按源码序报根（英文 warning，含实体名与引导动作）+
   reachable 函数未读形参 warning + 体内首插 `_ = <param>;`（手写；
   合成静默）；带错 identity 直通。 */
node_t *pass_unused(pipe_ctx_t *ctx, node_t *tree_in);
/* prune（表位 19，output 组首层）：读登记表剔除 unreachable 实体
   （只摘 children 指针不逐节点销毁，随 arena 批回收）；类型不剪；
   id 叶零改写；带错 identity 直通。 */
node_t *pass_prune(pipe_ctx_t *ctx, node_t *tree_in);
```

诊断样例（英文，语义化：实体名 + 引导动作）：

```
warning: function 'foo' is never used
  note: remove it, or reference it explicitly to keep it
warning: parameter 'flags' of function 'bar' is never read
  note: discard inserted: `_ = flags;` at the top of the body
```

### 4.2 修改接口

| 接口 | 变更 | 说明 |
|------|------|------|
| `pipeline_onion_run`（pipeline.c 内部） | 入口追加顶层 STMT_TEST 扫描丢弃 | build/run 路径通道语义（D7）；测试路径契约注释固化 |
| cbe `cbe_entry_trip`（validate.c） | 注释更新 | test 擦除分支保留为防御（语义已前移 sema 入口），行为零变化 |
| verify 契约表（verify.c） | 追加 unused/prune 两行 | 见 2.3 D3 verify 契约 |
| `pipe_ctx_t`（pass_ctx.h） | 追加 uses 字段 | 见 3.2 |

---

## 5. 流程设计

### 5.1 登记与剪枝全链路时序

```mermaid
sequenceDiagram
    participant CLI as cmd（build/run）
    participant P as pipeline_onion_run
    participant S as 洋葱层群（语义期/归一期）
    participant R as 引用登记表（pipe_ctx.uses）
    participant U as unused 层（表位 17）
    participant C as classdown 层（表位 18）
    participant PR as prune 层（表位 19）
    participant O as pass_output（独立入口）

    CLI->>P: walk(program)
    Note over P: 入口扫描丢弃顶层 STMT_TEST<br/>（#529 语义前移；test→export func 契约另立项）
    P->>R: use_registry_create（per-run 单份）
    P->>S: onion_run（pkg 逐层）
    Note over S,R: install：export/main/comptime-init 登记<br/>decorate：装饰器豁免 + 原函数登记<br/>classhook：钩子豁免<br/>typecheck：调用点/名字/形参逐引用登记（O(1)）<br/>solidify：magic 固化点登记<br/>anon/lifecycle：合成体登记 + 退化调用点登记
    S->>U: 树 + 登记表（检查期收尾）
    alt has_error
        U-->>U: 带错 identity 直通（免检）
    else
        U->>R: finalize（活根可达闭包，worklist BFS）
        U-->>U: 死闭包按源码序报根（warning）<br/>活函数未读形参 warning + 首插 `_ = param;`
    end
    U->>C: class→struct 机械转写（语义不变）
    C->>PR: 转写后树
    alt has_error
        PR-->>PR: 带错 identity 直通（免剪）
    else
        PR->>R: query reachable（只读）
        PR-->>PR: 剔除 unreachable 实体（摘指针随 arena 回收）<br/>类型不剪；id 叶零改写
    end
    PR->>O: 纯克隆 → program_t（id 消解，零感知剪枝）
    P-->>R: destroy（随 run 收尾）
    CLI->>CLI: build_print_diags——warning 级全量渲染（不阻断）
```

### 5.2 级联抑制算法步骤（unused 层 finalize 内）

1. 活根集合 = exempt 位图非零实体 ∪ 模块级引用边目标（referrer 为
   NULL 的登记）。
2. worklist 自活根 BFS 沿出边传播 reachable（O(V+E)，环安全）。
3. 死集合 = 已登记实体 − reachable，按源码序排序。
4. 逐死实体：未抑制者取为根 → 报一条 warning → 自根沿死内部出边
   BFS 传播抑制标记（同闭包后续实体不再报）。
5. reachable 函数 × 未读形参 → warning + discard 插入；合成函数
   （$ 前缀）静默插不报；死函数形参与函数闭包同殁（不报不插）。

**幂等不变式**：同一源码复跑——登记点集合固定、set 语义登记、
BFS 确定性——登记表状态与 reachable/抑制结果完全一致（§5.30
规则 1 验收）。

### 5.3 test 通道语义（零专门剪枝逻辑）

```mermaid
flowchart LR
    A[build/run 路径] --> B[sema 入口忽略 test 块<br/>引用不登记]
    B --> C[仅被 test 引用的实体<br/>自然 unreachable]
    C --> D[prune 剪除<br/>C 产物零孤儿]
    E[test 路径（另立项）] --> F[入口前翻译 test 块<br/>为 export func]
    F --> G[导出即 used<br/>引用实体登记保留可执行]
```

prune 实现无 STMT_TEST 分支（`git grep` 可验证的验收条件）。

---

## 6. 风险与缓解

| 风险 | 可能性 | 影响 | 缓解措施 |
|------|--------|------|----------|
| exec-1/comptime 求值通道引用漏登记 → 活函数被误剪（产物破坏级） | 中 | 高 | install 层 init AST 求值前标识扫描登记（D4 表第 3 行）；e2e 黑盒语料全量回归 + conformance「已使用实体产物逐字节不变」断言 |
| 归一期改写点（closure/method/lifecycle 调用点退化）漏登记 → 合成体误剪 | 中 | 高 | 合成/改写层登记纪律（D4）+ 白盒 golden：合成保留面断言（dispose/copy/assign 已消费合成体在产物中不消失） |
| prune 逐节点销毁违反 pkg 内存纪律 → double-free | 低 | 高 | D5 硬规则：只摘 children 指针；WSL ASAN 全量验证 |
| 死误报噪音（豁免面遗漏——新形态的运行期派发） | 中 | 中 | 豁免面五类白盒回归固化；出现真实需求再立项豁免注解（proposal §2.4） |
| 层表位数字迁移扰动白盒 golden（17→18 classdown 等） | 高 | 低 | 先开发后分析失败用例纪律：golden 逐例归因更新表位断言 |
| WARNING 渲染首现（level_name 通道从未走量） | 低 | 低 | M1 冒烟：构造 unused 源码断言 `warning:` 前缀 + 编译退出码 0 + 产物落盘 |
| 与 orchestrator 跨模块路由交互（test 忽略对依赖模块统一生效的预期确认） | 低 | 中 | 多模块 e2e 回归（依赖模块 test 块同样忽略——build 语义统一） |

---

## 7. 待解决问题

- [ ] 形参 discard 插入点的形参保有标识：unused 层位于 lift（mangling）
      之后——形参名是否被 lift/method 改写需实现期核实；若被改写，
      形参键（函数 id + 形参名）登记取 check-1 期原名，插入时经表
      内映射回查（登记表条目存原名+现名对）。
- [ ] comptime init 标识扫描粒度：整 init AST 标识收集登记（采纳默认）
      vs exec 分派点挂钩——实现期按 exec-1 通道结构定夺，白盒断言
      comptime 调用的函数不误剪。
- [ ] 跨模块场景：import 侧消费对导出模块实体的登记语义——
      export 豁免面天然覆盖导出实体；非导出实体被跨模块引用的
      形态核对（多模块编译语义下引用登记表是 per-module per-run，
      import 消费在消费模块侧登记）。实现期以多模块 e2e 实证。
- [ ] 形参无默认读的形态核对：形参只出现在 `_ = param` 自身、
      装饰器形参（`func |f|` 捕获表）等边角的读判定边界。

---

## 合并检查清单

- [x] §2 设计决策（D1-D10）合并至全量 DESIGN.md 新增 §4.13
      「unused 治理与静态反射感知剪枝（US202612180001）」
- [x] §2.5.2 层表 20 层 → 22 层（unused 19 / classdown 20 / prune 21 /
      output 22）
- [x] §2.5.5 pipe_ctx_t 字段表追加 uses 行
- [x] use_registry API（§3.1/4.1）合并至 §2.5.6 API 域
- [x] 反射留口契约（D10 + API 签名）固化——#519 对接面唯一描述
- [x] mermaid 图表可正常渲染
- [x] 白皮书同步章节（M4 文档批：诊断 warning 面 + 剪枝语义）

## 约束

- 设计与 DESIGN.md 架构风格一致：洋葱层表纪律（层名=文件名=变换
  语义）、pkg 内存纪律、id 协议、allocator 统一通道
- 每个设计决策有理由与备选对比（D1-D10）
- 登记谓词 API 签名稳定是硬约束（反射留口契约，#519 前置）
- 与 delta-spec §5.30 九条规则逐条可追溯（规则 1↔D1/D4、规则 2↔D4/
  D6、规则 3↔D9、规则 4↔D6.6、规则 5↔D6、规则 6↔D4、规则 7↔D3/D5、
  规则 8↔D7、规则 9↔D10）

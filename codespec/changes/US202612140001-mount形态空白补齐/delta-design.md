# US202612140001 Design 增量设计

> 本文档描述对 DESIGN.md 的增量变更。
> 完成后需合并到全量 DESIGN.md 中。

---

## 1. 设计背景

### 1.1 设计目标

使 class+magic 程序可走 cbe：magic 钩子宿主上的全部隐式语义调用点
（二元/一元运算符、`::` 静态方法调用、`__call__`、index/slice/assign/
deref 链、类型判等）在 mount 挂载期**整节点固化**为普通函数调用
（fixpoint id 名字叶 + 操作数前置），树上零 magic 派发形态残余——
后端（cbe/exec）只消费普通调用与名字叶，cbe 源码（src/cbe/）零改动。

### 1.2 设计约束

1. **后端零感知**（proposal 架构原则）：产物必须是 #529 冻结白名单在册
   形态（EXPR_CALL/名字叶/PTR_MEMBER 等）；禁止引入 printer/transform
   感知协议（TYPE 槽判别渲染属路径 A，已否决）。
2. **固化判据与 exec 回退判据逐字对齐**：判别次序（内建优先、宿主
   unwrap、钩子在册）必须与 `exec_magic_*_view` 族（src/exec/magic.c）
   完全一致，否则 exec/固化产物双路径行为分叉。权威锚点：
   - 二元：magic.c:452 `exec_magic_binary_view`——`magic_unwrap` +
     `exec_magic_is_host` + `magic_binary_hook`（EQ/NE→`__eq__` 共用，
     NE 经 `CLUX_OP_LNOT` 取反）+ 比较族 `magic_require_bool`；
     **无 const 矩阵分叉**（binary view 不走 `magic_select_hook`）。
   - 一元：magic.c:497 `exec_magic_prefix_view`——`magic_prefix_hook`
     （`__neg__`/`__bnot__`/`__not__`，一元 `+` 派发不存在）。
   - 链族 const 矩阵：magic.c:73 `magic_select_hook`（prefer/fallback
     钩子名对；const 接收者仅认 fallback，仅有 prefer 报丢 const）。
3. **类型锚点纪律**：`sema_get_node_type` 键是**原节点指针**
   （mount.c:394-395/403 既有注释）——类型必须取于整节点替换前；
   同一 EXPR_BINARY 分支内多个改写候选（$str/magic/ptr_member）共享
   前置取型，替换后不得回读。
4. **fixpoint 键协议沿先例**：键格式与 `mnt_fix_member_call`
   （mount.c:1122 `mnt_join_key(C, m)` → `"C.m"` 点号键）同源；
   `sema_fixpoint_func_id` 幂等——先遇调用点后遇本体同号。
5. **check 层合法性校验保留独占**：签名交验（含比较族 bool 强制、
   const 丢权拒绝）归 check 层既有 `check_magic_*` 家族；mount 只做
   渲染期固化，不重复报错。
6. **exec 运行期回退协议保留**：`exec_magic_*_view` 族原样保留，仅作
   固化漏网形态（CTFE 中间形态、诊断路径）的兜底，不承担正式派发。

### 1.3 非目标

- 泛型/模板形态（挂 #518）；metadata/反射（挂 #519）；unused 治理与
  test 块孤儿清扫（挂 #536）。
- exec 运行期回退协议的删除或重构（保留即为终态）。
- extends 泛型场景编译期消减（extends 判定归语义期既有通道，本 story
  不触碰）。
- cbe 模块（src/cbe/）任何改动——零改动本身是验收条件。

---

## 2. 设计决策

### 2.1 固化通道与形态：mount 整节点替换 EXPR_CALL（路径 B）

**决策**：全部五类 magic 调用点的固化统一落 **mount 挂载**（第 8 层
solidify 内，`mnt_env_t` 通道），产物为 EXPR_CALL（callee = fixpoint
id 名字叶；操作数按 exec 传参协议前置），树上原 binary/subscript/
slice 节点整体消亡。

**背景**：mount 是输出期挂载层（clone 树上的渲染期改写），已有四条
同协议先例——成员方法调用 `mnt_fix_member_call`（mount.c:1070）、
`__call__` 调用值 `mnt_fix_value_call`（mount.c:1172）、`$str` 判等
TYPE 槽（mount.c:438-448）、指针接收者 PTR_MEMBER 节点替换
（mount.c:454-475）。

**方案对比**：

| 方案 | 优点 | 缺点 |
|------|------|------|
| B：mount 整节点→EXPR_CALL（采纳） | cbe 零改动零感知；产物全部在白名单在册；与四先例协议统一 | mount 单层承载面扩大（按调用点 kind 分文件可解） |
| A：binary TYPE 槽判别 + cbe printer 感知渲染 | mount 改动小 | printer 感知协议违反后端零感知原则；白名单需扩；固化语义泄漏进后端 |
| C：exec 运行期派发保持 + cbe 复刻派发协议 | 无 sema 改动 | cbe 需完整复刻 magic 派发（const 矩阵/钩子查找），违反 #529 冻结 |

**理由**：用户裁决（2026-12-14）——架构原则"sema 完全消减、后端只看
普通函数调用+全局变量访问，与 C 对齐"；路径 B 是唯一满足该原则的方案。

### 2.2 F-01：magic 二元/一元运算符固化（mnt_value EXPR_BINARY 分支）

**决策**：在 `mnt_value` EXPR_BINARY 分支追加固化段，判别次序：
`$str` 先判（既有）→ **magic 钩子判（新增）** → ptr_member（既有）。
三元候选在同一分支内并行取型、次序裁决，防互踩。

**固化判据**（逐字对齐 magic.c:452/497，无 const 矩阵分叉）：

1. 左操作数（一元：唯一操作数）类型 `clux_type_unwrap` 后（OUT 链再
   `clux_type_out_unwrap`，沿既有批 28 教训）kind == CLASS；
2. 运算符命中钩子映射表且 `clux_class_is_method(type, hook)` 在册；
3. 合成钩子名（含 `$`）不固化（沿 :1098 先例——本体不挂载）。

**钩子映射表**（exec 权威源 magic.c:358-423 的 mount 侧镜像常量表）：

| op 形态 | 钩子 |
|---------|------|
| `+ - * / %` | `__add__ __sub__ __mul__ __div__ __mod__` |
| `& \| ^ << >>` | `__and__ __or__ __xor__ __shl__ __shr__` |
| `== !=` | 共用 `__eq__`（NE 产物再包逻辑非） |
| `< <= > >=` | `__lt__ __le__ __gt__ __ge__` |
| 一元 `- ~ !` | `__neg__ __bnot__ __not__` |
| 一元 `+` | 无映射，保持原生 |

**固化产物**：

- callee：`sema_fixpoint_func_id(fp, "C.__add__")`（`mnt_join_key` 点号
  键，同 mnt_fix_member_call:1128 协议）id 名字叶；
- self 前置首参：值接收者包 `.&` 后缀 binary（无右叶，符号 `.&`），
  指针接收者原样——与 magic_invoke_hook（magic.c:132-134）取址协议
  一致；
- rhs 前置次参：非 PTR 形态包 `.&`（exec 侧 `clux_context_ref` 的
  编译期等价物；PTR 原样直传，对齐 magic.c:470 判别）；
- `!=` 产物：`__eq__` 调用节点外包一元 `!`（prefix 节点）；
- 比较族 bool 强制：固化不做运行期校验——check 层 `check_magic_*`
   既有签名交验独占（delta-spec 异常场景 1）。

**理由**：判据与 exec 逐字对齐是双路径行为一致性的唯一保证；const
矩阵在 binary view 不存在，mount 侧不引入（引入即分叉）。

### 2.3 F-02：`::` 静态方法调用固化（mnt_fix_member_call 判别放开）

**决策**：放开 mount.c:1082 的 `"."` 文本判别——`"::"` 且左叶为 class
名、右叶方法在册时，callee 改写为 `"C.m"` 键 id 叶普通调用；
**receiver 不前置**（纯静态调用，无 self），与 `"."` 分支在 self_arg
组装处分叉。

**背景**：`Type::method(args)` 与 `obj.method(args)` 的 callee 同为
binary（左叶/右叶/符号 `::` vs `.`）；`Type::attr` 属性访问仍走
classflat 既有通道（semantic.c classflat_qualify），本决策只开方法
调用半边。

**理由**：静态方法无 receiver 语义（self 不存在），前置即伪造签名；
不前置是唯一正确产物，且 cbe 消费零特判。

### 2.4 F-03：类型判等编译期折叠（`__eq__` 优先 + `$eq` 按需合成）

**决策**：`==`/`!=` 且左操作数类型 unwrap 后为 CLASS/STRUCT 复合时：

1. **有 `__eq__`** → 固化为 `__eq__` 钩子调用（§2.2 协议，EQ/NE 共用
   + NE 取反）；
2. **无 `__eq__`** → sema **按需合成 `$eq` 逐字段比较函数**并固化
   调用点为该函数调用。

**$eq 合成函数协议**：

- 签名形态：`(self: *const T, o: *const T) -> bool`（与 conformance
  03-magic.cx:240 语料 `__eq__` 签名同构）；
- 合成名带 `$` 中缀（名字合成三分法规范），精确形式（展示名/键名）
  按实现批定夺，fixpoint 登记**幂等**——同类型重复判等点只合成一次；
- 合成体逐字段比较：
  - 标量/bool 字段：原生 `==`；
  - str 字段：走既有 `$str` TYPE 槽判等通道（内容比较语义）；
  - 指针字段：按**地址比较**（与引擎逐字段比较的指针语义一致）；
  - 复合字段递归同规则：字段类型有 `__eq__` 调其钩子、无钩子递归合成
    该字段类型的 `$eq`、指针字段地址比较（递归类型天然防环——指针
    字段不递归展开）；
- 合成函数体作为模块级函数声明挂载进树（后续层零感知——check 对
  合成名 `$` 放行既有先例）。

**行为级变更**：带 `__eq__` 的 class 的 `==` 从「exec 引擎槽位先行 +
class_eq 内建逐字段比较（钩子被遮蔽）」修正为「钩子优先」——固化
前移使 exec 消费同一调用形态，遮蔽在源头消除。既有断言逐例归因
（先开发后分析失败用例纪律）。

**理由**：用户裁决（2026-12-14）——`__eq__` 权威语义钩子优先；
无钩子逐字段是引擎既有语义的编译期等价物，折叠后 exec/cbe 双路径
行为统一。

### 2.5 F-05：index/slice/assign/deref 链固化

**决策**：四形态调用点按 exec 协议固化为对应钩子普通调用：

| 形态 | exec 权威源（magic.c） | 固化产物 |
|------|------------------------|----------|
| `v[i]`（EXPR_SUBSCRIPT） | :276 `exec_magic_index_view` | `__index__(v,&,i,..)` 调用；const 接收者认 `__const_index__` fallback |
| `a[lo:hi]`（EXPR_SLICE） | :319 `exec_magic_slice_view` | `__slice__(a,&,lo,hi,..)` 调用；hi 缺省**固化时展开**为 `__len__` 调用 |
| `a = b` 左值带 `__assign__` | assign 协议（exec 侧） | 赋值槽整节点改写 `__assign__(a,&,b,..)` 调用语句，void 语义（值位置缺席） |
| `p.*` / member miss | :237 `exec_magic_deref_once` | `__deref__(p,..)` 调用；const 认 `__const_deref__` |

链族判据引入 **const 矩阵**（magic.c:73 `magic_select_hook` 逐字对齐）：
const 接收者仅认 fallback 钩子，仅有非 const 版不固化（保持原形态，
check 层既有丢 const 诊断收口）；非 const 接收者优先 prefer、缺则
降级 fallback。

**理由**：链族与运算符族的差异仅在 const 矩阵与缺省参数展开
（slice hi）；固化时展开 `__len__` 使产物零隐式协议。

### 2.6 F-04：测试基建

**决策**：三层测试面：

1. **管线驱动用例**（tests/test_cbe.cpp 新模式）：源码经全管线后对
   mount 产物树直接断言（`Num$__add__(a, b)` 调用形态等 golden），
   非手工 AST——覆盖固化形态本身；
2. **03-magic.cx 顶层消费函数**：顶层非 test 块消费函数使 magic 渲染
   覆盖脱离 test 块擦除盲区（#529 转写趟引入 cbe 的 test 块擦除导致
   conformance 渲染覆盖为零）；
3. **e2e/cbe/04-magic 黑盒**：class+magic 语料经 `build --emit-c` →
   `cc -std=c11 -Wall -Wextra` 零错误零警告 + 运行输出断言（exec 路径
   与 cbe 路径行为一致）。

---

## 3. 数据模型变更

无数据库表变更（编译器项目）。AST/fixpoint 协议增量：

### 3.1 fixpoint 函数表键增量（不变式新增，非结构变更）

| 键模式 | 语义 | 先例 |
|--------|------|------|
| `"C.__add__"` …（`.` 点号键，钩子名即成员名） | magic 钩子调用点/本体同号 | `"C.m"`（mnt_fix_member_call:1128） |
| `"C.__eq__"`/`"C.__call__"` | 判等/调用钩子 | `__call__` 已有（mnt_fix_value_call:1198） |
| `$eq` 合成函数键 | 无钩子类型判等合成体 | 实现批定精确形式 |

### 3.2 树形态契约（SPEC §6.7 修订的技术承载）

固化工件全部为白名单在册形态：EXPR_CALL、名字叶、`.&` 后缀 binary、
prefix `!` 包装、PTR_MEMBER（既有）。无新增节点 kind、无新增 TYPE 槽
协议。

---

## 4. 接口设计变更

无公开 API 变更。内部新增（src/sema/mount.c 或按 §7 拆分）：

```c
/* 二元/一元钩子名映射（exec magic.c 静态表的 mount 侧镜像） */
static const char *mnt_binary_hook(const char *op);   /* "+","==",...→钩子名/NULL */
static const char *mnt_prefix_hook(const char *op);   /* "-","~","!"→钩子名/NULL */

/* 固化主入口（mnt_value EXPR_BINARY 分支调用，次序在 $str 之后） */
static node_t *mnt_fix_magic_binary(mnt_env_t *m, node_t *node);  /* 返回替换节点或 NULL 保持原形态 */

/* mnt_fix_member_call 扩展："::" 分支（receiver 不前置） */
/* $eq 合成器（F-03；幂等，fixpoint 登记判重） */
static const char *mnt_synthesize_eq(mnt_env_t *m, clux_type_t *type);
```

判据镜像不 exec 头文件复用（exec static 表），mount 侧独立常量表 +
对照测试钉死（映射表漂移=双路径分叉风险最高点，测试断言两表逐项相等
不可行——跨目标编译——以 exec 既有 63 用例回归兜底 + golden 覆盖）。

---

## 5. 流程设计

### 5.1 mount 值位置固化判别次序（EXPR_BINARY 分支）

```mermaid
flowchart TD
    B[EXPR_BINARY 进入 mnt_value] --> T[三候选并行前置取型<br/>left/right 类型取于替换前]
    T --> S{left unwrap 后 STR?}
    S -- 是 --> STR[$str TYPE 槽回填<br/>既有批 22]
    S -- 否 --> M{op 命中钩子映射<br/>且 CLASS 且钩子在册?}
    M -- 是 --> FIX[整节点替换 EXPR_CALL<br/>callee=C.__x__ id 叶<br/>self 值接收者包 .& / rhs 非 PTR 包 .&<br/>NE 外包 ! / EQ 无 __eq__ 走 $eq 合成]
    M -- 否 --> P{op == '.' 且 left unwrap PTR?}
    P -- 是 --> PM[替换 PTR_MEMBER<br/>既有批 31]
    P -- 否 --> KEEP[保持原生 binary]
```

**流程说明**：

1. 三候选（$str/magic/ptr_member）互斥性天然成立（STR/CLASS/PTR 三
   kind 不相交）；取型一次共享，防替换后悬空锚点。
2. 固化替换后原 binary 三槽清空归 pass arena（mnt_value 替换协议，
   既有 :471 先例）。

### 5.2 全管线固化工件流（delta-spec §5.19.2 时序的技术展开）

1. typecheck（第 9 层）已对 left 节点登记类型 → mount 取型命中；
2. mount 固化产 EXPR_CALL + id 叶（$eq 合成体挂模块级声明）；
3. lift/method 层照常处理 id 叶（零新感知）；
4. verify 扫 `$t$`/`$f$` 残照常（$eq 合成名非 `$t$/$f$` 形态，不误报）；
5. classdown（19 层）/output（20 层）照常——固化产物无 class 概念。

---

## 6. 风险与缓解

| 风险 | 可能性 | 影响 | 缓解措施 |
|------|--------|------|----------|
| 固化判据与 exec 漂移（映射表/const 矩阵/取址协议三处最险） | 中 | 高 | 判据逐字对齐 + exec 63 用例全绿回归 + 管线 golden 钉死各形态；漂移即双路径行为分叉 |
| `==` 行为级变更破坏既有断言 | 高 | 中 | 先开发后分析失败用例纪律：逐例归因（更新断言或修真 bug）；exec/cbe 一致性由 e2e 04-magic 兜底 |
| $eq 合成体递归不终止（递归类型） | 低 | 高 | 指针字段按地址比较天然防环（不展开指向目标）；合成登记幂等判重 |
| mount 单层承载面膨胀（binary 分支 150 行 → 预计 +300） | 高 | 低 | 固化逻辑拆独立文件（mnt_fix_magic.c 之类），mount.c 主分派保持瘦壳 |
| 类型锚点取于替换后（悬空） | 低 | 高 | 前置取型纪律 + ASAN 全量扫描（WSL 收口流程） |
| 合成钩子名/`$` 名固化误伤（本体不挂载形态被固化） | 中 | 中 | 沿 :1098 先例——含 `$` 钩子名跳过固化 |

---

## 7. 待解决问题

- [ ] `$eq` 合成函数的精确合成名（展示名/fixpoint 键名）与挂载位置——实现批定夺（delta-spec 规则 5 已留"设计期定"口）
- [ ] 固化逻辑文件拆分边界（独立 mnt_fix_magic.c vs mount.c 内 static）——批 1 实装时按分支体量定
- [ ] slice hi 缺省展开的 `__len__` 调用形态（const 矩阵是否适用 `__len__`——exec 协议单钩子无 fallback，固化同构即可）
- [ ] `__assign__` 赋值槽改写与既有 n5_assign_rewrite 通道（批 #447）的职责边界核查——批 4 前调研确认非重叠

---

## 合并检查清单

- [x] 设计决策已添加到 DESIGN.md 第 2 节（§2.5.2 表 mount 行注释扩展）
- [x] fixpoint 键协议增量已合并到 §2.5.8
- [x] 树形态契约（§3.2）已合并到全量 DESIGN.md 数据模型节
- [x] 流程设计已合并到 DESIGN.md 第 5 节
- [x] mermaid 图表可正常渲染

## 约束

- 设计要与 DESIGN.md 的架构风格保持一致（洋葱管线/层语义/白名单形态词汇）
- 每个设计决策要说明理由
- 考虑与现有系统的兼容性（exec 回退协议/check 层校验/verify 扫描三通道均不破坏）

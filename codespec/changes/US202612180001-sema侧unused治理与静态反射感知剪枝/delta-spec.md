# US202612180001 Spec 增量设计

> 本文档描述对 SPEC.md 的增量变更，使用 ADDED/MODIFIED/REMOVED 标记。
> 完成后需合并到全量 SPEC.md 中。
>
> **v2 重写注记（2026-12-19）**：v1 增量（use_registry 引用登记表 +
> 输出期剪枝 + 形参 discard + test 通道语义）随实现整体回退（8a251f6），
> 全部作废；本文按 v2 重设计改写——AST 节点标记（keep/orig 两内建）+
> classdown 后终态可达性分析 + 不剪枝（cbe attribute 标注）+ 仅函数面。

---

## ADDED Requirements

### 5.30 sema unused 治理（终态可达性分析，US202612180001 v2）

#### 5.30.1 业务规则

1. **keep 标记（`[[#keep()]]`）**：编译期内建 `#keep` 作函数装饰器使用
   （`[[#keep()]]`，`#name(arg,...)` 文法必带实参括号，空参合法），在
   装饰器消费点被拦截并转译为被装饰 FUNC_DECL 节点上的 **keep 标记**；
   求值为空，不进入 exec-1 求值通道。
   - **语义**：keep 标记 = 豁免 unused 警告 + 作为可达性分析的 root
     （其引用闭包全部保活——闭包内函数零 unused 警告）
   - **验收条件**：`[[#keep()]]` 装饰的函数 → 零 unused 警告；其引用的
     传递闭包函数 → 零 unused 警告
   - **验收条件**：keep 标记在产物树（classdown 后终态树）上仍存在
     （随所有 REBUILD 层克隆传播，零逐层登记接线）

2. **orig 标记（`[[#name("xxx")]]`）**：编译期内建 `#name` 作函数装饰器
   使用（实参必须是字符串字面量），在装饰器消费点被拦截并转译为被装饰
   FUNC_DECL 节点上的 **orig 名**——穿透 mangling 的「原名」，用户显式
   标注优先于一切自动附着。
   - **语义**：unused 警告报 orig 名；cbe 为非原名函数渲染
     `/* orig: xxx */` 注释
   - **验收条件**：`[[#name("foo")]]` + 函数 unused → warning 报 `foo`
   - **验收条件**：实参非字符串字面量 → 英文 error

3. **orig 名自动附着**：未经用户 `[[#name()]]` 标注的函数按以下优先级
   附 orig 名：
   - 源码函数：parse/install 后自动附**源码名**（post-mount 名叶已
     mangled 为 `$f$N` 形态，此时不附则分析期只能报 mangled 名）
   - 合成函数：合成点附**语义名**（如 defer 语义名、钩子语义名）
   - **验收条件**：未显式标注的 mangled 函数 unused → warning 报
     orig 名（非 mangled 名）
   - **验收条件**：orig 名随节点克隆与 keep 标记同通道传播

4. **标记落 AST（信息承载不变式）**：keep 标记与 orig 名落 AST 节点，
   随管线所有 REBUILD 层的节点克隆**免费传播**——禁止外部侧表登记、
   禁止 `$` 前缀/synthetic loc 启发式判别可达性豁免。
   - **验收条件**：`git grep` 分析趟实现 → roots 只认节点 keep 标记，
     无实体名/形态/loc 启发式特判分支

5. **合成点/pub 打标清单**：以下产生点**必须**在其产物 FUNC_DECL 节点
   上显式打 keep 标记（打标清单核对表，遗漏即分析层误报）：
   - `pub`/`export` 函数（公开 API 面）
   - main 入口协议函数与 cluxrt_entry 链
   - class 生命周期四钩子合成体（`__init__`/`__init_copy__`/`__dispose__`/
     `__eq__` 等 classhook 产物）
   - defer func 合成体、`$copy`/`$assign` 合成体
   - 闭包退化物（n2 产物）
   - **验收条件**：上述五类实体即使字面无调用点 → 零 unused 警告
     （豁免完备性回归测试固化）

6. **终态可达性分析层**：classdown 之后、output 之前的**终态树**上
   挂单遍可达性分析层：
   - 树形态：类 C 形态——comptime 已展开、class 已转写、魔法派发已固化
     直调、闭包已退化，无早期形态歧义
   - roots = 终态树上全部 keep 标记节点集合（用户标记 + 合成点/pub/
     入口链打标；编译态消费不保活——exec-1/comptime 求值是安装期消费，
     终态树按产物真实引用判定）
   - 可达性算法：函数名表 + 单遍 BFS；**不剪枝**——不可达 FUNC_DECL
     产出英文 warning（报 orig 名，级联抑制：死闭包只报根）+ 在节点上
     产 unused 标注供 cbe 渲染
   - **验收条件**：不可达且无 keep 标记的手写函数 → 恰好一条 warning
     （英文，报 orig 名），编译退出码与产物结构不受影响
   - **验收条件**：A 仅被已死 B 引用 → 只报根 B 一条 warning（级联抑制）；
     死互递归对按源码序取根，不死循环
   - **验收条件**：带 error 的编译单元 → 分析层跳过（带错免检，错树上
     不产噪音警告）

7. **不剪枝（产物保留）**：unused 函数**保留**在 exec/cbe 产物中；
   分析层不修改树结构（只读分析 + warning + unused 标注）；exec 路径
   行为与故事前完全一致；死代码物理剔除由链接器
   （-ffunction-sections/--gc-sections）或后续 story 接手。
   - **验收条件**：unused 函数编译前后产物树结构不变（仅多 unused 标注）
   - **验收条件**：test 孤儿（#536）保持挂起——本 story 不含孤儿清扫，
     分析层零 test 特判

8. **cbe 标注渲染**：cbe 消费分析层产出：
   - unused 函数渲染 `__attribute__((unused))`（下游 cc 编译零警告）
   - 非原名函数（orig 名 ≠ 渲染名）渲染 `/* orig: xxx */` 原名注释
   - **验收条件**：含 unused 函数的 C 产物经 cc 编译 → 零 unused 警告
   - **验收条件**：mangled 函数的 C 产物含 `/* orig */` 注释

9. **warning 诊断通道**：启用 diag 引擎既有 WARNING 级枚举——unused
   警告不阻断编译、不计入 has_error、不拦截产物；渲染前缀 `warning`
   （level_name 通道）；文案一律英文（含 orig 名 + 引导动作：清理或
   `[[#keep()]]` 保留）。
   - **验收条件**：has_error 只数 ERROR 级；管线既有 has_error 门语义
     不变

10. **反射留口契约（#519 前置）**：静态反射消费函数实体时对相应节点打
    keep 标记即豁免 unused 警告——keep 标记 = 唯一豁免通道；反射实现
    不触碰分析层，分析层不感知反射。
    - **验收条件**：设计文档（DESIGN.md 对应章节）固化本契约

#### 5.30.2 交互流程

```mermaid
sequenceDiagram
    participant U as 用户源码
    participant S as sema（洋葱管线）
    participant M as 标记（keep/orig 落节点）
    participant A as 终态可达性分析层（classdown 后）
    participant C as cbe

    U->>S: [[#keep()]] / [[#name("x")]] 装饰函数
    S->>M: 装饰器消费点拦截 → 节点标记落位
    Note over S,M: 合成点/pub/入口链在产生点显式打 keep<br/>orig 名 parse/install 后自动附着<br/>标记随 REBUILD 层克隆免费传播
    S->>A: 终态树（类 C 形态：无 comptime/class/魔法派发/闭包）
    A->>M: roots = keep 标记集合
    A-->>A: 函数名表 + 单遍 BFS<br/>不可达 → warning（orig 名，级联抑制）+ unused 标注<br/>带错免检；不剪枝
    S->>C: 产物树（结构不变，含标注）
    C-->>C: __attribute__((unused)) + /* orig: xxx */ 渲染<br/>cc 零警告
```

#### 5.30.3 异常场景

1. **场景：带错二次诊断防护**
   - **触发条件**：编译单元已产出 error
   - **系统行为**：终态可达性分析层跳过（带错免检，错树不可判可达）
   - **用户感知**：诊断流中只见原始 error，无错树上派生的 unused 噪音

2. **场景：死实体闭包含环**
   - **触发条件**：互相引用且整体无外部引用的函数对/组（死互递归）
   - **系统行为**：BFS 天然收敛；传递闭包整体识别为死，按源码序取根报
     一条 warning
   - **用户感知**：一条 warning（根的 orig 名）；产物保留（不剪枝）

3. **场景：合成点漏打标（防线）**
   - **触发条件**：新增合成实体产生点未按清单 5 打 keep 标记
   - **系统行为**：分析层对该合成体报 unused 警告（误报可观测）
   - **用户感知**：豁免面回归测试在合入前抓漏（打标清单核对表验收）

## MODIFIED Requirements

### 5.10 sema 归一化管线（四段模型）——层表追加

终态可达性分析层挂 classdown 之后、output 之前（层表新行），层性质为
只读分析 + 诊断产出 + unused/orig 标注，不改树结构。其余四段模型语义
不变（输出期保持纯克隆零变换——v1 曾修订的「输出期剪枝」已随整体回退
废除，本 story 不再触碰规则 6）。

---

## REMOVED Requirements

无（v1 的 §5.30 曾定义 use_registry/剪枝/形参 discard/test 通道语义，
该增量在合并前已随实现整体回退，全量 SPEC.md 从未合入，无需 REMOVED 条目）。

---

## 数据约束变更

### ADDED

#### 6.10 诊断分级约束（US202612180001）

1. **级别枚举**：diag 分 ERROR/WARNING/NOTE 三级（引擎既有枚举，
   本 story 启用 WARNING 级的首个生产消费面）。
2. **阻断语义**：`has_error` 只数 ERROR 级——WARNING/NOTE 不阻断
   编译、不计入 has_error、不拦截产物；管线各级 has_error 门
   （检查期入口门/输出门）语义不变。
3. **渲染前缀**：WARNING 渲染首行前缀 `warning`（level_name 通道，
   Rust 风格诊断块复用 core/error 渲染）。
4. **警告语言**：新增警告文案一律英文（存量中文治理另有专项）。

---

## 术语变更

### ADDED

**keep 标记**
: FUNC_DECL 节点上的保活标记；三来源——用户 `[[#keep()]]`、合成/协议
  产生点显式打标、pub 自动打标；随 REBUILD 克隆免费传播；终态可达性
  分析的 root；反射消费实体打 keep 即豁免（#519 契约）。

**orig 名**
: FUNC_DECL 节点上穿透 mangling 的「原名」；自动附着（源码名/合成语义
  名）或用户 `[[#name("x")]]` 显式覆盖；unused 警告与 cbe `/* orig */`
  注释的取名来源。

**unused（未使用）**
: 终态树上不可达（不在任何 keep 标记节点的引用闭包内）的函数状态；
  产出 warning（报 orig 名）+ cbe `__attribute__((unused))` 标注；
  产物保留（不剪枝）。

**级联抑制（cascade suppression）**
: 死实体传递闭包只报根的警告纪律——A 仅被已死 B 引用时不对 A 二次警告。

**终态可达性分析层**
: classdown 后终态树上的只读分析层：roots = keep 标记集合，函数名表 +
  单遍 BFS 判 unreachable；不改树结构，仅产 warning 与 unused 标注。

### MODIFIED

无。

---

## 合并检查清单

- [ ] ADDED §5.30 合并至全量 SPEC.md（§5.29 之后）
- [ ] ADDED 6.10 合并至第6章（6.9 之后）
- [ ] 术语表追加五条（keep 标记/orig 名/unused/级联抑制/终态可达性分析层）
- [ ] mermaid 图表可正常渲染
- [ ] 5.10 层表追加行（classdown 后分析层）在 DESIGN 侧同步

## 约束

- 规格可验证：每条规则均有触发场景 → 预期行为
- roots 单点化不变式贯穿全部规则（keep 标记集合是唯一输入）
- 分析层零 test 特判、零实体名特判（#536 保持挂起）
- 不剪枝裁决贯穿：产物结构不变，仅新增标注与诊断
- `[[#keep()]]`/`[[#name()]]` 语法零 parser 改动（复用既有装饰器与
  `#name(arg,...)` 内建文法）

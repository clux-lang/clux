# US202612190002 decorate_func 物化趟 Spec 增量设计

> 本文档描述对 SPEC.md 的增量变更，使用 ADDED/MODIFIED/REMOVED 标记。
> 完成后需合并到全量 SPEC.md 中。

---

## ADDED Requirements

### 5.32 decorate_func 物化趟（func/方法装饰器编译期应用收编·态 a）

#### 5.32.1 业务规则

1. **声明位 func/方法装饰器编译期应用**：函数级/方法级声明位装饰器
   **必须**在语义期 decorate 层编译期应用收编（态 a 终态）——装饰器
   表达式在 exec-1（同源求值环境）单次求值得 wrapper，以被饰函数值
   为实参应用（invoke）wrapper 得包装闭包值 w，自 w 静态回溯闭包体
   AST 片段，与被饰声明 AST 重塑为新 FUNC_DECL 并重绑原名。
   - **验收条件**：`[[add100]] func raw(x: i32) -> i32 { ... }` →
     出树后树中含重塑产物（原体改名实体 + 新体重绑原名），调用点
     `raw(5)` 语义 ≡ 包装后调用（e2e 黑盒断言输出）
   - **验收条件**：class 成员方法装饰器经 sema 全局化后同通道收编
     （方法面与顶层 func 面同一物化协议）
   - **验收条件**：同一函数/方法多装饰器按源序正确叠放
     （`[[a]][[b]] fn f` ≡ `a(b(f))` 应用序，e2e 断言）

   - **适用域**：模块级 func、函数体内局部 func 与 class 成员方法
     （声明位）——局部面与模块级同一物化协议（T0.7 裁决 2026-12-19：
     被饰函数值经 declare_named=false 求值创建，只做签名求值+挂 ast，
     不依赖运行期局部帧；与局部泛型实例化「依赖局部环境的 comptime」
     同构）。装饰器表达式/包装捕获依赖运行期局部值时经捕获静态化
     门禁拒绝（规则 3 同一约束族，异常场景 4）。泛型函数
     （func_template，STMT_FUNC 带泛型形参）声明位装饰器同不在物化
     域（T0.6 裁决：func_template 值非 func 值、捕获静态化无保证，
     沿 P14「泛型按实例计算」语义另行裁决）——显式拒绝（英文诊断）

2. **双实体协议（防自引用死循环）**：重塑产物**必须**为双实体形态——
   被饰函数原体改名保留（合成空间名），新体重绑原名且对原体的引用
   显式指向改名后实体。**禁止**产出新体对自身（原名引用）的循环
   定义形态。
   - **验收条件**：新体重塑体内部引用被饰原函数处指向改名实体，
     不指向新体自身（白盒 golden 断言树形态）
   - **验收条件**：`[[log]] func f` 内部递归调用 `f(...)` 时递归
     语义正确（T0.3 实证协议：递归引用叶零改写，递归调用经 check-1
     名字解析天然走新体=包装后版本，逐层新体→原体交替，e2e 断言
     可终止且与态 b 基线输出零 diff）

3. **捕获静态化门禁**：包装闭包值 w 的捕获值**必须**编译期可知，
   分流处置——func 值捕获→静态替换为对应声明的引用形态；字面量
   捕获→inline 进重塑产物；运行期值捕获→**ERROR**（英文诊断，含
   被饰函数名与「compile-time known」引导），**禁止**静默产出半
   重塑树（PASS_IN_PLACE 失败自毁契约）。
   - **验收条件**：捕获含运行期值（如模块级运行期 var 引用）→
     sema 报错且编译中止，错误文本含被饰函数名（英文）
   - **验收条件**：捕获为 func 值/字面量时重塑正确落地
     （e2e 黑盒输出断言）

4. **出树零 func 装饰器残留不变式**：decorate 层出树后全树**必须**
   零 STMT_FUNC 装饰器残留（对齐 §5.31 规则 4 var 面）——func/方法
   装饰器节点全消费，下游层（classflat 及之后）与 cbe 不得再遭遇
   func 装饰器。
   - **验收条件**：含 func/方法装饰器的源经管线后，出树节点扫描
     零 DECORATOR 挂接于 STMT_FUNC/方法声明（白盒断言）
   - **验收条件**：e2e 全量零回归（var 面零扰动，黑盒零 diff）

#### 5.32.2 交互流程

```mermaid
sequenceDiagram
    participant U as clux 用户
    participant S as sema decorate 层
    participant E as exec-1 求值环境
    participant T as 出树（下游层/cbe）

    U->>S: [[add100]] func raw(x: i32) -> i32 {...}
    S->>E: 求值装饰器表达式 add100
    E-->>S: wrapper（func 值）
    S->>E: invoke wrapper(源函数值 raw)
    E-->>S: 包装闭包值 w
    S->>S: 回溯 w 的闭包体 AST（func 值 ast 载体）
    alt 捕获全部编译期可知
        S->>S: 双实体重塑：原体改名保体 + 新体重绑原名（捕获静态替换）
        S-->>T: 出树（零 func 装饰器残留）
        T-->>U: 调用点语义 ≡ 包装后调用（exec/cbe 双端一致）
    else 捕获含运行期值
        S-->>U: ERROR（英文，含函数名与 compile-time known 引导）
    end
```

#### 5.32.3 异常场景

1. **场景：包装闭包捕获含运行期值**
   - **触发条件**：decorator 返回的包装闭包捕获了运行期才可知的量
   - **系统行为**：sema decorate 层 ERROR 并销毁输入树（门禁规则 3）
   - **用户感知**：英文错误，含被饰函数名与「compile-time known」引导

2. **场景：装饰器表达式求值失败**
   - **触发条件**：装饰器表达式 exec-1 求值产出 error
   - **系统行为**：sema 层既有拒绝通道（与 var 面同构），零新诊断
   - **用户感知**：既有 sema 诊断

3. **场景：下游遭遇 func 装饰器残留（不变式破坏）**
   - **触发条件**：cbe transform tr_func 防御位遭遇 func 装饰器
     （理论上不可达）
   - **系统行为**：防御性诊断拒绝（降级为不可达防御位，遭遇即暴露
     不变式破坏，不静默吞过）
   - **用户感知**：防御位英文诊断（不变式回归信号，CI 可见）

4. **场景：局部面 func 装饰器捕获依赖运行期局部值**
   - **触发条件**：函数体内声明位使用 func 装饰器，且装饰器表达式
     求值或包装闭包捕获依赖该函数运行期才可知的局部值
     （`fn f() { var n = ...; [[wrap(n)]] func helper() {...} }`）
   - **系统行为**：sema decorate 层对局部面与模块级走同一物化通道
     （T0.7 裁决：被饰函数值求值=签名求值+挂 ast，不依赖运行期局部
     帧）；装饰器表达式/包装捕获命中运行期局部值时经捕获静态化门禁
     ERROR（规则 3 同一约束族），失败自毁树
   - **用户感知**：英文错误，含被饰函数名与「compile-time known」
     引导（与规则 3 门禁同族，非局部面一刀切拒绝）

## MODIFIED Requirements

### 5.31 装饰器 C 通道（US202612190001）

#### 5.31.1 业务规则（§5.31 规则 3 修改）

3. **func/方法装饰器终态（态 a：编译期应用收编）**：函数级/方法级
   声明装饰器经 decorate_func 物化趟（§5.32）在 sema 出树前编译期
   应用完毕——cbe 通道消费的是重塑后 FUNC_DECL 产物，**不再遭遇**
   func 装饰器；transform tr_func 的专用诊断降级为**不可达防御位**
   （保留诊断代码，语义为不变式破坏信号而非「不支持」声明）。
   ← (原为：态 b 语义化拒绝——过渡态，cbe 诊断
   「func/method decorator is not supported by the C backend…」，
   kDeferredFaces 登记挂起)
   - **验收条件**：09-metadata.cx func 装饰器用例经 cbe 黑盒编译运
     行通过，输出断言内容（非 expect_diag 拒绝态）
   - **验收条件**：防御位保留且仅在不变式破坏时可达（白盒注入残留
     节点断言诊断触发）

#### 5.31.1 业务规则（§5.31 规则 4 修改）

4. **出树零装饰器残留不变式（var 面 + func/方法面）**：decorate 层
   既有契约（var 装饰器节点全消费、材质化进 VALUE 槽）维持，**扩面**
   覆盖 func/方法装饰器（§5.32 规则 4）——cbe validate/transform 对
   两面零额外放行需求，出树零 DECORATOR 节点挂接于 var/func/方法
   声明即白名单自然通过（#529 白名单不变式维持）。
   ← (原为：仅 var 面出树零残留不变式)
   - **验收条件**：`[[twice]] var` 与 `[[add100]] func` 两面经白名单
     校验零 decorator 拦截

#### 5.31.1 业务规则（§5.31 规则 6 修改）

6. **探针门禁终态**：kDeferredFaces **移除** 09-metadata.cx 登记
   条目（func/method decorator 项随态 a 落地消解）——CbeConformanceGate
   回全绿；缓议面清单保留其余条目，unexpected face 判定通道
   （strstr 失配→FAIL）回归语义不变。
   ← (原为：kDeferredFaces 对 09-metadata.cx 的登记为态 b 终态，
   唯一条目 `{"09-metadata.cx", "func/method decorator", …}`，
   expect_diag 以专用诊断文本命中)
   - **验收条件**：`CbeConformanceGate*` 全绿（09-metadata.cx 不再
     出现在 kDeferredFaces）；其余 deferred face 条目回归零扰动

#### 5.31.3 异常场景（异常场景 2 修改）

2. **场景：func 装饰器遇 cbe（不可达防御）**
   - **触发条件**：transform tr_func 防御位遭遇 func 装饰器（仅不变
     式破坏时可触发）
   - **系统行为**：防御位诊断拒绝（异常场景降级为不变式回归信号）
   - **用户感知**：防御位英文诊断
   ← (原为：态 b 拒绝态——cbe 诊断「not supported…」，kDeferredFaces
   登记同步)

---

## REMOVED Requirements

（无整条删除——态 b 条款以 MODIFIED 形式升位，kDeferredFaces 登记
条目随规则 6 修改摘除）

---

## 数据约束变更

### ADDED

#### 6.1（命名约束表追加一行）

| 规则 | 形态 | 示例 |
|------|------|------|
| 装饰器原体改名 | `$decorated$` 前缀合成空间名（用户禁入语义同 `$` 前缀），双实体协议原体保体标识 | `$decorated$raw` |

**约束**：改名后实体名落合成空间，check 层沿用 `$` 报错语义（用户
不可显式引用）；`[[#keep()]]`/`[[#name()]]` 标记协议（§5.30）对改名
实体的适用性沿用既有 keep/orig 面语义。

---

## 术语变更

### ADDED

**decorate_func 物化趟**
: sema decorate 层对声明位 func/方法装饰器的编译期应用通道——exec-1
  求值 wrapper → invoke 得包装闭包值 → 自 func 值 ast 载体回溯闭包体
  AST → 与被饰声明 AST 重塑为新 FUNC_DECL 重绑原名（态 a 终态）。

**双实体协议**
: 重塑产物两实体形态——原体改名（`$decorated$` 前缀）保体 + 新体重
  绑原名引用原体，防自引用死循环。

**捕获静态化门禁**
: 包装闭包捕获值的编译期可知性约束（与 var 面 D1 solidify 同一约束
  族）——func 值→静态替换、字面量→inline、运行期值→ERROR。

### MODIFIED

**态 b（func/方法装饰器语义化拒绝）**
: [已废止的过渡态称谓] ← (原为：func/方法装饰器 cbe 通道终态——
  语义化拒绝 + kDeferredFaces 登记挂起)。态 a 落地后该称谓仅在
  历史文档链（US202612190001 归档）中出现。

---

## 合并检查清单

- [x] ADDED §5.32 已添加为新章节
- [x] MODIFIED §5.31 规则 3/4/6 + 异常场景 2 已替换原有内容
- [x] REMOVED 无整条删除（kDeferredFaces 条目随规则 6 摘除）
- [x] 章节编号已重新整理（5.32 追加于 5.31 之后）
- [x] mermaid 图表可正常渲染

## 约束
- 规格要可验证、无歧义
- 每条规格必须有明确的验收标准
- 引用 SPEC.md 时要标注具体章节
- 不涉及技术实现细节（那是设计阶段的事）

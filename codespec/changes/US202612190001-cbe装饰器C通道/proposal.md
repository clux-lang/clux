# US202612190001 cbe装饰器C通道 需求澄清

## 1. 背景与动机

### 1.1 现状痛点

conformance 语料 `conformance/09-metadata.cx` 是 12 个语料中最后一个
cbe 探针 FAIL 的缓议面（#519 立项，kDeferredFaces 现存唯一登记）：

```
$ build/clux_test.exe --gtest_filter='CbeConformanceGate*'
09-metadata.cx ... CBE FAIL (known deferred face — backlog: metadata:
  decorator initializer / reflection C channel)
err[0]: construct 'decorator' is outside the frozen C-backend whitelist
  --> 09-metadata.cx:21:2
```

失败链条（2026-12-19 调研实证，黑盒探针+代码双侧）：

1. cbe 入口冻结白名单（`src/cbe/validate.c`，#529 裁决「非必要不修改」）
   拒绝 `decorator` 构造 → 拦截点 `09-metadata.cx:21:2`，即
   `[[add100]] func raw(x: i32): i32` 的函数装饰器；
2. sema decorate 层（`src/sema/decorate.c`，US202612090001 表位 2）只
   材质化**普通 var 装饰器**——`[[twice]] var decorated_var: i32 = 21`
   的 VALUE 槽被改写为 synthetic `CALL(twice, 21)`，装饰器节点全部
   消费，出树零 var 装饰器残留（`src/sema/semantic.c:453-522`
   decorate_var：func 值→VALUE 槽调用链改写、标记值→透传、TDZ→静默
   消费）；
3. **func/type 级声明装饰器「本批不动树」**（decorate.c:444-451 头注，
   US202612090001 delta-design 2.9「切换批收编」）——出树中
   `[[add100]] func raw` 的装饰器列表残留 = 白名单拦截根源；
4. 方法装饰器 `[[add100m[T]]] func get`（class Decorated 成员）同属
   func 级，class 成员位残留。

cbe 全部装饰器拦截点（10 处，transform 防御位 + 白名单前置位）：

| 文件 | 行 | 拦截位 |
|------|----|--------|
| src/cbe/transform.c | 83-84 / 398-400 | decorated function / decorated variable |
| src/cbe/transform_stmt.c | 36-37 | decorated variable definition |
| src/cbe/transform_type.c | 123-124 / 160-165 / 195-196 / 245-246 / 265-266 / 308-309 / 383-384 | decorated field / 通用 decorator_count / struct / type alias / union / enum / bitfield |

### 1.2 调研实证（2026-12-19，黑盒+代码双侧）

- **var 装饰器材质化已就绪**：`[[twice]] var decorated_var` 出树形态 =
  STMT_VAR(VALUE=synthetic CALL(twice, 21))，装饰器节点 0 残留；
  synthetic CALL 标记（location_mark_synthetic）供 typecheck 区分
  材质化形态与用户源码 CALL（US202612090001 delta-design 问题 5）。
- **模块级 var C 静态初始化器约束**：printer.c pr_module_vars
  （`src/cbe/printer.c:631`）把模块级 var 渲为 C 文件作用域
  `static T sym = <initializer>;`，初始化器 pr_expr_min 直接渲表达式
  ——synthetic CALL 非地址常量，C 编译必拒。**裁决点 ①**：
  CTFE 编译期折叠（decorated_var≡42，exec-1 已算过）vs 运行期静态
  初始化函数。
- **func 装饰器语义 = 运行期包装**：exec 阶段 add100 包装 raw
  （`raw(5) == 105`）；cbe 侧需在 C 产物复现包装语义。**裁决点 ②**：
  白名单直接放行后按「函数定义渲包装结果」不可行（装饰器是 comptime
  func 值调用，C 无对应物）——候选：编译期应用（exec-1 求值装饰器
  得到包装后函数体，物化回树）vs 缓议拒绝（cbe 明确报
  unsupported）。
- **方法装饰器同理**：`[[add100m]] func get` 装饰器为泛型 comptime
  func，实例化后按实例计算（P14 语义）。
- **反射全链未实现，且对 cbe 不可见**：`Meta.name/kind/size/align`、
  `field_count/field_name(i)/field_type(i)`、`method_count/
  method_type(name)`、`attribute_count/attribute_type(i)`、
  `Kind.variant_count/variant_name/variant_value` 在 src/ 零实现
  （grep 实证）；09-metadata.cx 反射断言 100% 在 test 块内——
  check 跳过 test 块体（pipeline 零错误天然成立）+ cbe 擦除 test 块
  （#529/#T3.1）→ **反射不构成 cbe 可见失败面**。
- **comptime func 渲染现状**：顶层 comptime func（twice/plus1/add100/
  add100m[T]）在 cbe 现有通道的形态需设计批实证（模块级 var 渲段
  跳过 comptime 标记位，但 comptime **func** 是否进 C 产物待核）。

### 1.3 设计基准（本 story 的取舍）

- **var 装饰器面（本 story 收口）**：材质化已就绪，cbe 侧只需对
  synthetic CALL 初始化器给出 C 合法形态——倾向 CTFE 折叠通道
  （exec-1 同源计算，值级常量落静态初始化器）；白名单对 decorator
  放行的前提是出树零 DECORATOR 节点（var 面天然满足）。
- **func/方法装饰器面（本 story 裁决）**：两个终态候选——
  (a) 编译期应用收编（decorate 层扩展把包装结果物化回树，cbe 渲
  包装后函数体，09-metadata 全绿）；(b) cbe 明确拒绝 + kDeferredFaces
  登记 09-metadata 为长期 known face。设计批实证 exec 包装形态与
  物化成本后定夺。
- **反射面（本 story 不做）**：语言级反射是 exec/check 大工程且
  cbe 不可见，独立立项；本 story 只收口装饰器面。
- **白名单改动最小化**：#529 冻结白名单「非必要不修改」裁决维持；
  若 func 装饰器走编译期应用（出树零残留）则白名单零改动自然放行；
  若走拒绝终态则白名单不动、拦截文案即最终诊断。

### 1.4 业务驱动

- 09-metadata.cx cbe 探针从 known deferred face 收敛（CBE OK 或
  终态登记一致），conformance 缓议面清单清零或显式终态化；
- clux build 链路对装饰器语法完整可用（var 面）；func 装饰器面
  给出明确终态（可用或语义化拒绝）；
- 清偿 #519 积压：metadata 失败面两路（装饰器初始化器 + 反射）均有
  明确归宿。

## 2. 变更内容

### 2.1 功能清单

| 功能ID | 功能名称 | 优先级 | 说明 |
|--------|----------|--------|------|
| F-01 | 模块级被饰 var CTFE 折叠通道 | P0 | synthetic CALL 初始化器编译期求值折叠为字面量（exec-1 同源语义），落 C 静态初始化器；非可折叠形态报语义化英文错误（不得静默产出非法 C） |
| F-02 | var 装饰器面 cbe 放行 | P0 | validate/transform 对出树 var 面放行（var 装饰器出树零残留，理论天然放行——设计批实证后若有防御位误拦则摘除）；09-metadata var 装饰器行 C 产出正确 |
| F-03 | func/方法装饰器终态裁决与实现 | P0 | 设计批实证 exec 包装形态后定夺：(a) 编译期应用收编——decorate 层扩展、包装结果物化回树、cbe 渲包装后函数体；或 (b) cbe 明确拒绝——语义化英文错误 + kDeferredFaces 终态登记。两态必居其一，消除 unexpected face 风险 |
| F-04 | 探针与门禁收口 | P0 | tests/test_cbe_conformance.cpp kDeferredFaces 按终态更新（全绿则移除登记；拒绝终态则 expect_diag 对齐最终诊断文本）；e2e/black-box 黑盒用例按终态补齐 |
| F-05 | 文档链同步 | P1 | 白皮书第 9 章装饰器章节增补 C 后端形态注记；全量 SPEC/DESIGN 合并；#519/#518 系注记随终态更新 |

### 2.2 用户故事

**目标用户**：clux 语言使用者（系统程序员），需要带装饰器的声明经
`clux build` 产出可编译运行的 C 产物，或得到语义化的明确拒绝。

**US-01**：作为 clux 用户，我希望声明 `[[twice]] var decorated_var:
i32 = 21;` 后 `clux build` 产出的 C 产物中该变量静态初始化为
`twice(21)` 的编译期计算值（42），且 `decorated_var` 的运行期取值与
exec 语义一致，以便 var 装饰器完整走通 build 管线。

**验收标准**：
- [ ] 09-metadata.cx cbe 探针按终态收敛：CBE OK（路径 a）或
      known deferred face 登记与最终诊断精确一致（路径 b）
- [ ] var 面产物 C 可 cc -std=c11 -Wall -Wextra 编译零警告
- [ ] 非可折叠 synthetic CALL（依赖运行期值）报语义化英文错误
- [ ] func/方法装饰器终态落地：包装语义正确产出（路径 a）或
      语义化拒绝（路径 b）
- [ ] 全量回归绿（clux_test 全量 + build_smoke + WSL ASAN 零泄漏）

### 2.3 不在范围内

- **语言级反射**：Meta.name/field_name/variant_* 全家独立立项，
  本 story 不实现任何反射原语
- **test 块执行语义**：check 跳过 + cbe 擦除维持现状（#T3.1 裁决），
  反射断言随 test 块对 cbe 不可见
- **装饰器运行期动态语义**：comptime func 值装饰器语义维持编译期
  应用（US202612090001 裁决），不引入运行期装饰器协议
- **类型级装饰器（struct/enum/union/type alias/bitfield/interface）
  的 cbe 通道**：cbe 拦截位存在但语料未覆盖；若 func 面走编译期
  应用则类型面同机制顺延评估，否则维持现状拦截（白名单行为不变）
- **白名单机制重构**：validate.c 冻结白名单结构不动（#529 裁决
  维持），仅按终态增删放行类别

## 3. 影响分析

### 3.1 受影响的规格

| 规格章节 | 变更类型 | 说明 |
|----------|----------|------|
| 白皮书 §9 装饰器与元信息 | 修改 | 增补「C 后端形态」注记：var 面 CTFE 折叠 + func 面终态（编译期应用或拒绝） |
| 白皮书 §9 反射章节 | 注记 | 反射实现独立立项的归属注记（本 story 不改规格正文） |
| 全量 SPEC（cbe conformance 门禁相关） | 修改 | 09-metadata 探针态随终态合并更新 |

### 3.2 受影响的设计

| 设计章节 | 变更类型 | 说明 |
|----------|----------|------|
| cbe transform.c / transform_stmt.c | 修改 | var 面防御位按出树形态实证定夺摘除；synthetic CALL 初始化器折叠或拒绝分支 |
| cbe validate.c | 不变/微调 | 白名单零改动（路径 a 天然放行 / 路径 b 拦截即诊断） |
| cbe printer.c pr_module_vars | 修改 | 折叠后字面量初始化器渲染（既有通道，验证零适配或小修） |
| sema decorate.c / semantic.c decorate_var（若走路径 a） | 修改 | func 级装饰器编译期应用扩展——包装结果物化回树，属 US202612090001「切换批收编」的兑现 |
| tests/test_cbe_conformance.cpp | 修改 | kDeferredFaces 终态登记/移除 |
| e2e 黑盒 | 新增 | 装饰器 build→cc→run 用例（按终态） |

### 3.3 破坏性变更

- **是否有破坏性变更**：否
- **影响范围**：cbe 输出面收口（失败转产出或转语义化拒绝）；
  sema 出树形态若走路径 a（func 装饰器编译期应用）则影响下游全链
  （exec/cbe/golden）——设计批单独评估 blast-radius
- **迁移方案**：无

### 3.4 依赖关系

- 无外部依赖；#529 白名单裁决、#T3.1 test 块擦除、US202612180001
  reach/unused 层（T3.1 cbe attribute 渲染）均已完成，本 story 消费
  其结论
- kDeferredFaces 终态化依赖 F-01/F-03 落地后探针实证

## 4. DFX约束

### 4.1 可靠性

| 约束项 | 要求 | 优先级 |
|--------|------|--------|
| 非法 C 静默产出禁止 | 非可折叠/非支持形态必须语义化英文报错 + 精确位置，不得静默产出不可编译 C | P0 |
| 探针登记一致性 | kDeferredFaces expect_diag 与实际诊断文本精确同步，unexpected face = 回归信号不变 | P0 |

### 4.2 兼容性

| 约束项 | 要求 | 优先级 |
|--------|------|--------|
| 白名单不变式 | validate.c 冻结白名单结构不动；放行仅经由出树形态收敛（零 DECORATOR/零非法节点）达成 | P0 |

## 5. 里程碑

| 里程碑 | 交付内容 | 完成标志 |
|--------|----------|----------|
| M1 | F-01/F-02 var 面 CTFE 折叠 + 放行 | 09-metadata var 行 CBE 产出正确 |
| M2 | F-03 func/方法面终态裁决 + 实现 | 装饰器三面（var/func/方法）终态落地 |
| M3 | F-04 探针门禁收口 + e2e 黑盒 | 探针按终态全绿 + e2e 通过 |
| M4 | F-05 文档链同步 + 全量回归 + ASAN | 全量绿 + 零泄漏 + 文档合并提交推送 |

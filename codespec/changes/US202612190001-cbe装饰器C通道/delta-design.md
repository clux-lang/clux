# US202612190001 Design 增量设计

> 本文档描述对 DESIGN.md（及 sema-design.md cbe 相关节）的增量变更。
> 完成后需合并到全量 DESIGN.md。

---

## 1. 设计背景

09-metadata.cx 是 cbe conformance 最后一个缓议面（#519）。两路失败面
经 2026-12-19 调研实证：

- **var 装饰器面**：sema decorate 层已材质化（VALUE 槽 synthetic
  CALL，出树零装饰器残留），缺口在 C 静态初始化器合法性——synthetic
  CALL 非地址常量，`static int32_t sym = twice(21);` C 编译必拒。
- **func/方法装饰器面**：出树装饰器列表残留（US202612090001
  「本批不动树，切换批收编」），白名单拦截（09-metadata.cx:21:2）。
- **反射面**：全链未实现且对 cbe 不可见（test 块跳过+擦除），独立
  立项，本 story 不做。

exec 侧包装语义关键实证（`src/exec/stmt.c:62-90` exec_apply_decorator）：
装饰器求值为 func 值时以被饰值为唯一实参 invoke——`[[add100]] func
raw` 落地为 `raw = add100(raw)`，**包装结果是闭包值**（add100 返回
`func |f| w(x) { return f(x) + 100; }` 闭包，捕获 f=raw）。

## 2. 设计方案

### 2.1 D1：var 面 CTFE 折叠落点——sema decorate 层收窄（裁决）

**候选对照**：

| 候选 | 落点 | 优点 | 缺点 |
|------|------|------|------|
| A | sema decorate 层折叠收窄 | exec-1 求值同源单点；出树形态收敛（VALUE 槽=字面量）；cbe 纯机械渲染零 CTFE；与「modvar 常量收窄」既有先例一致 | 装饰器半部职责扩一行 |
| B | cbe 侧 CTFE | sema 零改动 | cbe 引入求值环境（架构越层：cbe 无 exec-1）；同源保证被打破（两处求值漂移风险）；#529「白名单趟无状态」精神相悖 |

**定夺：候选 A**。decorate_var（`src/sema/semantic.c:453`）func 值
分支扩展：材质化 CALL 构造后，对**模块级** var（父链直达模块语句
列表，无函数体包裹）以 exec-1 invoke 链求值最终值 →
`solidify_render_literal`（semantic.c:979 既有值→字面量渲染器）
替换 VALUE 槽为字面量——出树终态 `STMT_VAR(VALUE=LITERAL)`。

- **收窄失败**（值无字面量渲染器/求值 error）→ ERROR diag 中止
  （模块级被饰初始化器必须折叠为编译期常量——C 静态初始化器约束，
  与 #292「模块级 var 初始化器编译期可知性校验」同一规格意图）。
- **局部 var 装饰器不收窄**：函数体内 CALL 合法（运行期表达式
  渲染），保持材质化形态零变动——按「父链是否含 STMT_FUNC」分流。
- comptime var 跳过（既有，恒顶层 comptime 摘除在前）。

**cbe 侧零 CTFE**：printer pr_module_vars 既有通道直接渲字面量初始
化器，零适配（实现批验证）。

### 2.2 D2：func/方法装饰器终态——cbe 语义化拒绝（裁决，态 b）

**候选对照**：

| 候选 | 路径 | 可行性实证 |
|------|------|-----------|
| a | 编译期应用收编（包装结果物化回树） | **确定性可行（2026-12-19 论据修正，原「不可行」裁决被证伪）**：func 值本身是 AST 载体——`clux_function_t.ast` 槽借用原声明节点（function.c，三指针全借用原树），闭包字面量同通道（exec_expr_func_decl = exec_func_decl_impl），挂接完整 FUNC_DECL（expr.c:1337）；包装闭包捕获链存值引用，被饰函数 AST 可静态回溯。装饰器应用本质为纯编译期**局部 AST 重塑**（wrapper 体 AST + 被饰声明 AST + 捕获静态替换 → 新 FUNC_DECL 重绑原名）。唯一边界同 var 面「编译期可知性」约束：包装闭包捕获须为编译期可知量方可静态替换。成本 = decorate_func 物化趟（树重组 + 捕获静态化门禁），未立项 |
| b | cbe 语义化拒绝 + kDeferredFaces 终态登记 | 零架构越层；诊断明确引导（func/method 装饰器=编译期函数值包装，C 后端不支持）；09-metadata func/方法行持续 known face |

**定夺：态 b（过渡态——系 decorate_func 物化趟未立项，非「不可行」
语义裁决，见候选 a 修正注记）**。但**拦截点前移对齐**：func/方法装饰器在 cbe 的拒绝
诊断从白名单通用文本升级为**专用通道**——validate.c 冻结白名单结构
不动（#529 不变式），白名单 `decorator` 放行进 transform 后由
transform 既有防御位（transform.c:83 func / class 成员 func 路径）
产出专用诊断：

```
error: func/method decorator is not supported by the C backend
  (decorator wraps the function as a compile-time function value)
--> 09-metadata.cx:21:2
```

（英文文案，含位置；白名单放行仅对 decorator 构造类别放开——
var 面出树零装饰器本来不触发，func 面经 transform 专用诊断。若
实现批实证白名单放行通道复杂度超预期，回退方案＝维持白名单拦截，
仅同步 kDeferredFaces expect_diag 与通用文本——两态均满足
delta-spec 5.31 规则 3 的「登记一致」终态。）

### 2.3 D3：cbe 十拦截点处置矩阵

| 拦截点 | 现行为 | 处置 |
|--------|--------|------|
| transform.c:83-84（decorated function） | cbe_fail | D2 专用诊断落点（func 面） |
| transform.c:398-400（decorated variable） | cbe_fail | **实证不触发**（出树 var 装饰器零残留）——保防御位，白盒测试固化「不触达」 |
| transform_stmt.c:36-37（decorated var definition） | cbe_fail | 同上 |
| transform_type.c:123/160/195/245/265/308/383（field/通用/struct/alias/union/enum/bitfield） | cbe_fail | 维持现状（语料未覆盖类型面；类型级装饰器 cbe 通道后续按需立项）——本 story 零改动 |
| validate.c 白名单 `decorator` | 拦截 | 按 D2：放行进 transform（或回退维持）；白名单**结构**不动 |

### 2.4 D4：comptime func C 产物形态与 unused 协同

D1 收窄后 `twice` 无 C 侧消费（装饰值已折叠进初始化器字面量）——
comptime func 在 C 产物的消亡路径复用 US202612180001 既有协议：

- reach 层已标注运行期不可达函数（orig 名 + unused 标注）；
- cbe attribute 渲染（T3.1）对 unused 函数渲
  `__attribute__((unused))`——comptime func 若进 C 产物走此通道，
  cc 零警告；
- 若 comptime func 既不进 C 产物（pr_module_vars 跳过 comptime
  标记的先例），则零足迹——**实现批第 0 步实证**当前形态后二选一
  收口，禁止 cc -Wunused-function 警告即可。

### 2.5 D5：kDeferredFaces 终态登记

- D1 收口后 09-metadata.cx 仅剩 func/方法装饰器行失败（态 b）；
- 登记更新：`{"09-metadata.cx", "func/method decorator", 
  "cbe: func/method decorator C channel (follow-up)"}`
  （expect_diag 命中 D2 新诊断或回退后的白名单文本，精确同步）；
- 探针判据（strstr）与 unexpected face 通道不变。

### 2.6 反射面（本 story 零实现）

Meta.\*/Kind.variant_\* 维持 test 块内不可见；反射实现独立立项
（delta-spec 5.31 规则 7 注记）。设计侧无改动。

## 3. 数据模型变更

无新增数据结构。decorate_var 扩展复用既有
`solidify_render_literal` 渲染器与 exec-1 环境；cbe 侧仅诊断与
拦截位调整。

## 4. 接口变更

| 接口 | 变更 |
|------|------|
| decorate_var（sema_internal.h 既有导出） | 行为扩展：模块级被饰 var VALUE 槽折叠收窄；签名不变 |
| cbe transform 诊断 | 新增 func/method decorator 专用错误文本（英文） |
| 其余 API | 零变更 |

## 5. 风险与缓解

| 风险 | 缓解 |
|------|------|
| D1 收窄改变出树形态，波及 golden/既有断言 | 先白盒实证出树终态；模块级收窄仅影响「模块级 + func 值装饰器」交集面（当前语料仅 09-metadata.var 一处）；golden 重建走既有流程 |
| 收窄后 solidify_render_literal 不支持的值类型（struct/闭包返回值等） | 报错即终态（与 #292 同语义）；09-metadata var 面为 i32 标量，首期覆盖达标 |
| 白名单放行通道（D2 主案）改动面超预期 | 回退方案已定义（维持白名单拦截 + 登记同步），两态均满足 spec 终态 |
| exec-1 invoke 链在装饰器含副作用时的求值次数漂移 | 装饰器表达式求值在 decorate_var 既有路径已发生一次；收窄 invoke 复用同一 wrapper 值，无二次求值表达式——求值次数不增 |

## 6. 任务分解（tasks.md 输入）

- **T1 调研实现在先**：T0 出树形态实证（decorate 后 var/func/comptime
  func 三形态 golden）→ T1 D1 折叠收窄实装（decorate_var 扩展 +
  模块级/局部分流 + 收窄失败报错）→ 白盒单测三面。
- **T2 func 面终态**：D2 专用诊断（或回退登记同步）→ 白盒 +
  kDeferredFaces 更新 → 探针全绿。
- **T3 收口**：e2e 黑盒（build→cc→run 装饰器 var 用例）→ 全量回归
  + WSL ASAN。
- **T4 文档链**：白皮书 §9 注记 → delta-spec/design 合并回全量 →
  收口提交推送 + #519 关闭。

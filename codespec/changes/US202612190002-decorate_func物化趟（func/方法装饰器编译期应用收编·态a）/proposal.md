# US202612190002 decorate_func 物化趟 需求澄清

## 1. 背景与动机

### 1.1 现状痛点

- func/方法装饰器当前处于**态 b（语义化拒绝，过渡态）**：sema decorate 层
  （`decorate_sweep`，src/sema/semantic.c:906）只拦 `STMT_VAR` 走
  `decorate_var`，STMT_FUNC/EXPR_FUNC_DECL 上的装饰器**透传出树**，消费
  点退到 exec 运行期（exec/stmt.c:1362 运行期值重绑定）。
- US202612190001 D2 原裁决「态 a 编译期应用收编**不可行**（闭包值无静态
  可逆 AST 对应物）」已被**证伪**（be97de2/416a523 论据修正）：
  - `clux_function_t.ast` 槽存整个 FUNC_DECL 节点（借原树，engine/function.c:16）
  - func 值 data[0] 直挂 `clux_function_t*`（engine/func.c:107）
  - 闭包字面量同构造通道（exec/expr.c:1337，`clux_context_func_set_ast`）
  - 包装闭包捕获链存值引用 → 被饰函数 AST 可全程静态回溯
- 后果：func 装饰器走运行期路径，cbe（C 后端）无法消费——transform
  tr_func 需要专用诊断拒绝、`kDeferredFaces` 须登记 09-metadata，
  CbeConformanceGate 处于登记挂起态，非全绿。

### 1.2 业务驱动

- **语言语义一致性**：var 面装饰器已编译期材质化（D1），func 面应收敛到
  同一「编译期确定性单次求值」语义，消除「var 编译期、func 运行期」的
  双轨分裂。
- **cbe 全绿收口**：态 a 落地后 func/方法装饰器在出树前物化完毕，cbe
  transform 不再遭遇 func 装饰器残留，`kDeferredFaces` 可移除
  09-metadata 登记，CbeConformanceGate 回全绿。
- **文档链对齐**：全量 DESIGN §4.14.2 / SPEC §5.31 规则 3 / 白皮书
  §9.13 已修正为「态 b 系过渡态，态 a 可行待立项」——本 story 即该
  「立项」兑现。

## 2. 变更内容

### 2.1 功能清单

| 功能ID | 功能名称 | 优先级 | 说明 |
|--------|----------|--------|------|
| F-01 | decorate_func 物化趟 | P0 | sema decorate 层扩展：exec-1 求值装饰器表达式得 wrapper → invoke wrapper(源函数值) 得包装闭包值 w → `w.function->ast` 取闭包体 AST 片段 → 与被饰声明 AST 重塑为新 FUNC_DECL 重绑原名 |
| F-02 | 双实体协议防自引用 | P0 | 原体 `$decorated$` 改名保体 + 新体重绑原名引用 orig，防新体内 f 引用指向自身死循环（参照 US202612180001 orig 协议与 exec stmt.c:1362 运行期值重绑定语义） |
| F-03 | 捕获静态化门禁 | P0 | w 的捕获值须编译期可知：func 值→静态替换引用、字面量→inline、运行期值→ERROR（与 D1 solidify 编译期可知性同一约束） |
| F-04 | 出树零 func 装饰器残留不变式 | P0 | sema 出树后全树无 func/方法装饰器残留（对齐 SPEC §5.31 规则 4 var 面） |
| F-05 | cbe 侧收口 | P0 | transform tr_func 专用诊断降级为不可达防御位；`kDeferredFaces` 移除 09-metadata 登记（CbeConformanceGate 回全绿）；09-metadata.cx func 装饰器用例黑盒输出断言内容 |

> **优先级定义**
> - P0：MVP 必须，没有此功能产品无法上线
> - P1：重要增强，显著提升核心体验
> - P2：未来优化，锦上添花

### 2.2 用户故事

**目标用户**：clux 语言使用者（func/方法装饰器消费方）与 cbe（C 后端）
下游消费者。

**US-01**：作为 clux 语言使用者，我希望 func/方法上的装饰器在**编译期**
确定性应用（与 var 面装饰器语义一致），以便模块内任意调用点拿到的即
包装后函数体，且 cbe 编译目标与执行器目标行为一致。

**验收标准**：
- [ ] `@log fn f(...) {...}` 形态：出树后树中只余重塑产物（原体改名 +
      新体重绑原名），零装饰器残留
- [ ] 包装闭包体经捕获静态化门禁重塑回树，编译期可知捕获正确落地
      （func 值引用 / 字面量 inline）
- [ ] 捕获含运行期值时诊断 ERROR（英文文案），不产出残缺树
- [ ] 同一函数多装饰器按应用序正确叠放
- [ ] class 成员方法装饰器与顶层 func 装饰器同通道收编
- [ ] cbe 编译含 func/方法装饰器的 09-metadata.cx 用例黑盒通过，
      输出断言内容；CbeConformanceGate 全绿
- [ ] 全量 e2e 零回归；WSL ASAN 零泄漏

### 2.3 不在范围内

- **type 级声明装饰器**：func/方法面收编不涉 type 面，type 装饰器维持
  现状（后续另行立项）
- **comptime var 装饰器**：comptime 层已摘除，不在本 story 作用面
- **闭包析构/decorate 后闭包退化**：沿用现有闭包语义，不在本 story 改动
- **运行期动态装饰**（`f = decorator(f)` 赋值形态）：值级应用仍走 exec
  运行期通道，本 story 只收编**声明位装饰器**
- **函数体内局部面 func 装饰器**：**已入物化域**（T0.7 裁决
  2026-12-19：与局部泛型实例化同构，见 delta-design D7；原「收窄
  拒绝」方案废止）——不在范围的是装饰器表达式/包装捕获依赖运行期
  局部值的场景（D4 门禁拒绝，delta-spec 异常场景 4）
- **09-metadata 反射行为的扩展**：只做现有用例的黑盒输出断言收口，
  不新增反射能力

## 3. 影响分析

### 3.1 受影响的规格

| 规格章节 | 变更类型 | 说明 |
|----------|----------|------|
| 5.31 装饰器 | 修改 | 规则 3 从「态 b 语义化拒绝（过渡态）」升级为「态 a 编译期应用收编」终态；补 decorate_func 物化趟协议（重塑/双实体/门禁/零残留不变式） |
| 5.31 规则 4 | 修改 | 「出树零 var 装饰器残留」不变式扩面覆盖 func/方法装饰器 |
| 5.31 规则 6 | 修改 | cbe 侧登记条款同步：`kDeferredFaces` 移除 09-metadata 项 |

### 3.2 受影响的设计

| 设计章节 | 变更类型 | 说明 |
|----------|----------|------|
| 4.14 装饰器（D2） | 修改 | §4.14.2 从「态 b 过渡态定夺」升级为态 a 终态设计：重塑协议、双实体协议、捕获静态化门禁 |
| decorate 层设计（层表位 2） | 修改 | `decorate_sweep` 扩展 decorate_func 分支：STMT_FUNC/EXPR_FUNC_DECL 拦截条件、模块级/局部面判定、与 classflat 的执行序注记更新。勘误（T4.3 核对）：「层表位 2」为旧层表编号，19 层洋葱层表现位为 4（§4.14.6 已按位 4 合并） |
| cbe transform（tr_func） | 修改 | 专用诊断降级为不可达防御位（理论上不可达，留防御性 panic/diag） |

受影响代码面（对照既有实现核实）：
- `src/sema/semantic.c`：decorate_sweep（:906）扩展 + decorate_func
  新函数（复用 decorate_var :480 的 exec-1 求值/材质化/D1 折叠模式）
- `src/sema/decorate.c`：pass_decorate 薄壳层注记更新
- `src/cbe/transform.c`（tr_func 位）+ `kDeferredFaces` 登记表
- e2e 语料：09-metadata.cx 黑盒用例
- docs/whitepaper/09-metadata.md §9.13 终态化收口

### 3.3 破坏性变更

- **是否有破坏性变更**：**是（语义升位）**
- **影响范围**：
  - 依赖「装饰器出树残留→运行期应用」的现有行为观测面：func/方法
    装饰器从运行期包装切换为编译期重塑，运行期包装产物（包装闭包值）
    不再出现在模块级运行期初始化中
  - 出树树形变化：STMT_FUNC 装饰器包装消失、新增重塑 FUNC_DECL 节点
    ——下游 pass（classflat/emit）看到的树形改变
  - cbe 对 func 装饰器从「登记拒绝」变为「正常消费」
- **迁移方案**：
  - 出树不变式保证重塑产物语义等价（黑盒 e2e 零 diff 裁断，与 var 面
    D1 同一验证策略）
  - exec stmt.c:1362 运行期装饰器应用点代码保留——声明位出树
    零残留后不可达，删除评估推迟切换批（分批重写纪律）；值级动态
    装饰（`f = decorator(f)`）走普通调用通道与之无关
  - cbe 诊断降级为不可达防御位而非删除，遭遇即暴露不变式破坏

### 3.4 依赖关系

- **依赖 US202612190001 D2 论据修正（已合入）**：be97de2 + 416a523 的
  文档链修正为本 story 的设计前提（态 a 可行性论证）
- **依赖 exec-1 同源求值基建（已有）**：decorate 层 exec1 求值通道、
  `clux_context_func_set_ast` 挂接协议、`solidify_render_literal`
  静态化族均是既有能力，本 story 只组合消费
- **依赖 US202612180001 orig 双实体协议先例（已合入）**：`$decorated$`
  改名 + 原名重绑协议参照该 story 的 var 面实现
- 无外部团队/系统依赖

## 4. DFX约束（本次新增）

### 4.1 性能

| 约束项 | 指标 | 优先级 |
|--------|------|--------|
| decorate 趟递归开销 | 物化趟在既有 decorate_sweep 全树 walk 内完成，不顺增独立全树遍历（扩展现有 sweep 而非新趟） | P1 |
| exec-1 求值次数 | 装饰器表达式按使用点单次求值，重塑产物零重复求值 | P1 |

### 4.2 可靠性

| 约束项 | 要求 | 优先级 |
|--------|------|--------|
| 自引用死循环 | 双实体协议保证：新体重绑原名引用 orig，原体改名保体，任何构造不得形成编译期无限回归 | P0 |
| 残缺树禁止 | 门禁失败（运行期捕获等）必须诊断失败并销毁输入树（PASS_IN_PLACE 失败自毁契约），不得产出半重塑树 | P0 |
| 内存零泄漏 | WSL ASAN 零泄漏；新分配走 engine channel；树归上游载体契约不破坏 | P0 |
| 双端一致 | Windows/WSL 双端构建测试通过；cbe 与执行器双目标黑盒行为一致 | P0 |
| 报错文案 | 新增诊断一律英文（2026-12-10 裁决） | P0 |

## 5. 里程碑

| 里程碑 | 交付内容 | 完成标志 |
|--------|----------|----------|
| M1 | decorate_func 物化趟核心 | F-01/F-02/F-03 落地：重塑+双实体+门禁，单测/e2e 用例通过，出树零 func 装饰器残留不变式可断言 |
| M2 | 全链收口 | F-04/F-05 落地：cbe tr_func 降级+kDeferredFaces 摘项+CbeConformanceGate 全绿+09-metadata.cx 黑盒断言；全量 e2e 零回归；WSL ASAN 零泄漏；文档链（SPEC §5.31 / DESIGN §4.14 / 白皮书 §9.13 终态化）五处回写收口 |

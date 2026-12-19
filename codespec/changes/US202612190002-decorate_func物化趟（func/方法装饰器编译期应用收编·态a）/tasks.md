# US202612190002 decorate_func 物化趟 任务清单

> 本文档作为 AI Agent（CodeAgent / Cursor）的输入，拆解为可执行的开发任务。
> 每个任务应具体到文件/模块级别。

---

## T0 调研批（实证四项待解决问题 + golden 影响面摸底）——已收口

- [x] **T0.1 方法面 invoke 实证**：exec-1 环境 class 方法不在值层
  （exec_stmt_class 只处理 FIELD/EMBED，方法随三表通道；
  check_class_install_methods 注记同口径）——原候选 A「class 加载后
  member 取方法值」不可行。**定夺候选 A′（修正版）**：被饰方法值由
  decorate 层对方法声明 FUNC_DECL 直接 exec_operand 求值创建（签名
  求值 + 挂 ast，体不求值；方法无捕获表零负担），不经 class 值
  member 通道；候选 B 不启用。回写 delta-design §2.6/§7。
- [x] **T0.2 非单 return 闭包形态实证**：w 的 ast **不恒为** wrapper
  体内闭包体——协议锚定弱化为「w 有 ast 且 ast 为有体 FUNC_DECL，
  否则 ERROR（D3 失败自毁）」：单 return 闭包/变量周转/组合工厂返回
  闭包均为被返回闭包 FUNC_DECL（统一经 exec/expr.c:1337 挂接，物化
  均成立）；返回非树内闭包（extern/cfunc/无体）→ ast NULL → ERROR。
  回写 delta-design §7。
- [x] **T0.3 递归自引用改写定位**：check-1 名字解析前置不可用
  （decorate 位 2 先于 typecheck 位 7）。**协议零改写点**：改名只改
  原 FUNC_DECL NAME 叶，原 body 递归引用叶不动——新体重绑原名后
  递归调用经 check-1 解析走新体=包装后版本（Python 递归装饰同
  语义），逐层新体→原体交替可终止。回写 delta-design §7 +
  delta-spec 规则 2 验收细化。
- [x] **T0.4 reach 层级联交互实证**：reach 引用键=NAME 文本；新体体
  内静态化后含 `$decorated$…` 引用叶 → 新体→原体边；新体可达 ⇒
  BFS 传播原体 reachable，原体恒被引用**永不进报根集**，reach
  **零特判**。orig 由物化点自动附着（裸文本）；keep 槽归属新体，
  T1 白盒用例固化。回写 delta-design §7。
- [x] **T0.5 golden 影响面摸底**（受影响用例清单）：① test_cbe.cpp
  :3328-3353 tr_func 诊断断言（T3.1 降级后改白盒注入防御位形态）；
  ② test_cbe_conformance.cpp CbeConformanceGate 09-metadata 登记命中
  断言（T3.2 摘项后改全绿态）；③ e2e 09-metadata.cx expect_diag 拒绝
  态（T3.3 改 cbe 黑盒输出断言）；④ test_decorator.cpp（纯 parser
  面）/ test_node_semantic.cpp:750-768（node 访问器面）零影响；
  ⑤ decorate 段白盒 golden（run_upto 面）按物化新形态新增用例 +
  开工逐例归因。
- [x] **T0.6 泛型函数模板装饰器实证**（validation.md §7.2）：**裁决
  暂排除**——① invoke wrapper(f) 的 f 是 func_template 值非 func
  值，捕获静态化无保证；② 态 a 声明期一次性物化对类型依赖形态语义
  漂移（P14「泛型按实例计算」先例）；③ 语料零命中。实现：decorate
  sweep 对带 generics 的 STMT_FUNC 装饰器显式拒绝（英文诊断）；
  delta-spec 规则 1 适用域已补注。

## T1 decorate_func 物化趟核心批（模块级 func 面）

- [ ] **T1.1 sweep 双拦扩展（D1）**：`src/sema/semantic.c`
  `decorate_sweep`（:906）扩展——STMT_FUNC 带非空装饰器列表走新
  `decorate_func`；`in_func` 局部面与模块级同通道物化（T0.7 裁决
  2026-12-19：与局部泛型实例化同构，被饰函数值经 exec_operand 求
  值创建不依赖运行期局部帧）；带 generics 的 STMT_FUNC 装饰器走
  T0.6 拒绝（英文诊断）
  - 验收：模块级与局部面均进入物化通道（白盒断言）；泛型装饰器
    用例报错且编译中止
- [ ] **T1.2 物化主通道（D2/D3）**：`decorate_func` 实装——exec-1
  `exec_operand` 求值装饰器表达式（复用 decorate_var :480 模式）→
  invoke wrapper(被饰函数值) → `clux_func_get_ast`
  （engine/func.c:107）回溯闭包体 FUNC_DECL → ownership-aware
  clone BODY 子树；invoke 失败/结果非闭包值 → ERROR diag（英文，
  含被饰函数名）+ 失败自毁（PASS_IN_PLACE 契约）
  - 验收：`[[add100]] func raw` 物化走通（白盒 golden 三面：出树
    形态/零装饰器残留/诊断面）
- [ ] **T1.3 壳保留体替换（D2）**：原 FUNC_DECL 壳全保留（名字/形参/
  返回类型/pot/location），仅 BODY 槽替换为 clone 后闭包体体段
  （捕获静态替换后）；原体前插改名实体
  - 验收：白盒 golden 断言重塑产物形态（壳原位 + 体替换 + 前插原体）
- [ ] **T1.4 捕获静态化三分流（D4）**：clone 后闭包体捕获条目逐项过
  编译期可知性门禁——func 值捕获→体内引用替换为 `$decorated$`
  实体引用；字面量捕获→inline 字面量节点；运行期值捕获→ERROR
  （英文，含函数名与 "compile-time known" 引导）；替换后捕获表/
  捕获形参清除（闭包降级为普通函数体）；复用 N2 闭包退化判定基建
  （closure.c 引用点定位器）
  - 验收：三类捕获各至少一用例（两正一拒）；golden 断言捕获表清零
- [ ] **T1.5 双实体 + 多装饰器叠放（D5）**：原体改名
  `$decorated$<name>`（synth_seq 自增消歧），新体重绑原名；多装饰
  器逐轮物化（`[[a]][[b]] fn f` ≡ `a(b(f))`，改名链
  `$decorated$f$1`→`$decorated$f$2`）；递归函数体内自引用按 T0.3
  协议改写
  - 验收：多装饰器 e2e 输出断言；递归用例（`[[log]] func fact`）
    可终止且正确
- [ ] **T1.6 白盒测试面**：物化 golden 三面（出树形态/诊断/零残留
  摸底断言）+ 局部面物化用例（`fn main` 内 `[[d]] func helper` 走
  同通道）+ 泛型装饰器拒绝用例 + T0.5 受影响用例重写
  - 验收：新增用例全绿；受影响 golden 重写归因落档
- [ ] **T1.7 批收口**：构建零警告 + 全量绿 + clang-format + 逐个推送
  - 验收：Windows 全量 ctest 绿；提交逐 sha push

## T2 方法面批（D6）

- [ ] **T2.1 class 成员方法装饰器原位物化**：decorate 层对 class 体内
  STMT_FUNC 方法装饰器原位双实体物化（按 T0.1 定夺的候选 A/B 落地）；
  classflat（classflat.c）对 `$decorated$` 实体与新体按 N4 协议统一
  mangling 验证
  - 验收：方法面装饰器 e2e（class 方法 `[[d]] func m` 调用语义正确）
- [ ] **T2.2 方法面测试 + 批收口**：方法面白盒 golden + 多装饰器方法
  用例 + 全量回归 + clang-format + 逐个推送
  - 验收：全量绿；黑盒零 diff

## T3 cbe 收口批（D8）

- [ ] **T3.1 tr_func 诊断降级不可达防御位**：`src/cbe/transform.c`
  tr_func 专用诊断语义从「态 b 不支持声明」降级为「不变式破坏信号」
  ——文案/位置锚定不变，注释注记升位；白盒注入残留节点断言防御位
  可触发
  - 验收：防御位白盒用例绿；正常编译流不可达
- [ ] **T3.2 kDeferredFaces 摘项**：kDeferredFaces 登记表移除
  09-metadata.cx 条目（func/method decorator 项）；CbeConformanceGate
  全绿复核；unexpected face 判定通道回归零扰动
  - 验收：`CbeConformanceGate*` 全绿；其余 deferred face 条目零扰动
- [ ] **T3.3 09-metadata.cx 黑盒断言**：func 装饰器用例从 expect_diag
  拒绝态改为 cbe 黑盒编译运行输出断言（包装后调用语义）；e2e 门禁
  接入
  - 验收：09-metadata.cx cbe 黑盒通过，输出断言命中
- [ ] **T3.4 批收口**：全量回归 + 双端冒烟
  - 验收：Windows/WSL 双端全量绿

## T4 收口批（验收 + 文档链终态化）

- [ ] **T4.1 e2e 黑盒终验**：出树零 func 装饰器残留不变式断言（下游
  层零 DECORATOR 挂接扫描）；e2e 全量黑盒零回归；conformance 全绿
  - 验收：不变式断言进白盒/e2e 门禁；全量黑盒零 diff
- [ ] **T4.2 WSL ASAN 零泄漏终验**：WSL 全量 ASAN（external_symbolizer
  =addr2line），PASSED 最后一行即零泄漏；clone 借用浅拷贝路径重点
  复核
  - 验收：WSL ASAN 零泄漏
- [ ] **T4.3 文档链终态化五处回写**：
  - 全量 SPEC §5.31（规则 3/4/6 + 异常场景 2 修改，§5.32 合并）
  - 全量 DESIGN §4.14（§4.14.2 升位态 a 终态 + 物化趟设计合并 +
    D3 处置矩阵 tr_func 行 + D5 登记终态）
  - 白皮书 docs/whitepaper/09-metadata.md §9.13 终态化（态 a 收编
    注记 + 黑盒断言形态）
  - delta-spec/delta-design 合并检查清单勾稽
  - proposal 影响分析核对（§3.1/§3.2 章节编号）
  - 验收：五处文档链口径一致（态 a 终态零「过渡态」残留）
- [ ] **T4.4 收口提交推送**：文档链 + tasks 勾选收口提交，逐 sha push；
  #519 相关开放项终验
  - 验收：提交推送完成；工作区净

---

## 任务依赖关系

```text
T0 调研批（四项实证 + golden 摸底）
    ↓
T1 核心批（sweep 双拦 → 物化主通道 → 壳保留体替换 →
    捕获三分流 → 双实体叠放 → 测试 → 收口）
    ↓
T2 方法面批（原位物化 → 测试收口）
    ↓
T3 cbe 收口批（tr_func 降级 → kDeferredFaces 摘项 → 黑盒断言）
    ↓
T4 收口批（不变式终验 → ASAN → 文档链五处 → 提交推送）
```

## AI Agent 执行指引

1. **按顺序执行**：遵循上述依赖关系，先完成依赖项
2. **参考文档**：
   - 业务规则参考：`delta-spec.md`（§5.32 规则 1-4 + 异常场景 1-4）
   - 技术设计参考：`delta-design.md`（D1-D8 决策 + 风险表）
   - 全量规格参考：`codespec/specs/spec.md` §5.31
   - 全量设计参考：`codespec/specs/design.md` §4.14
3. **代码规范**：遵循项目现有代码风格；新代码报错一律英文
4. **测试覆盖**：delta-spec §5.32 每条规则至少一测试用例
   （规则 1 物化/规则 2 双实体/规则 3 门禁三分流/规则 4 零残留 +
   异常场景 4 局部面运行期捕获拒绝 + 规则 1 适用域泛型拒绝）
5. **提交粒度**：每批收口一次提交，逐个 sha push（网关拦截批量推送）
6. **纪律**：先按设计实现，测试收口时逐例归因失败（先开发后分析）；
   测试临时文件走 CLUX_TEST_TMP_DIR

## 约束

- 任务粒度建议 0.5-2 天
- 每个任务要具体到文件级
- 明确任务依赖关系
- 每个任务要有明确的验收标准

# US202612190001 cbe装饰器C通道 任务清单

> 批次序列依 delta-design §6；每批一提交，逐个 sha push。

## 4. 任务批次

### T1 var 面 D1 折叠收窄（sema decorate 层扩展）

- [x] T0 出树形态实证：run_upto("decorate") 后 09-metadata.cx 各构造
  golden 探针——被饰模块级 var（VALUE=synthetic CALL 形态确认）、
  被饰 func（装饰器列表残留确认）、comptime func 出树形态
  （delta-design D4 实证项）
- [x] T1.1 decorate_var 扩展（semantic.c:453 func 值分支）：材质化
  CALL 构造后，模块级 var（父链无 STMT_FUNC 包裹）以 exec-1 invoke
  链求值最终值 → solidify_render_literal（semantic.c:979）折叠
  收窄 VALUE 槽为字面量；复用既有 wrapper 值（装饰器表达式不二次
  求值）
- [x] T1.2 分流与失败路径：局部 var 装饰器不收窄（CALL 合法，零
  变动）；模块级收窄失败（值无字面量渲染器/invoke error）→ ERROR
  diag 英文报错（「decorated module-level initializer must fold to
  a compile-time constant」语义方向）；comptime var 跳过维持
- [x] T1.3 白盒单测三面：模块级折叠（[[twice]] var = 21 →
  VALUE=字面量 42）、局部不收窄（CALL 形态）、收窄失败报错
- [x] T1.4 批收口：构建零警告 + 全量绿 + golden 受影响面重建 +
  clang-format + tasks.md 勾选 + 提交

### T2 func/方法面 D2 终态 + kDeferredFaces 收口

- [x] T2.1 出树拦截位实证：T1 后跑 CbeConformanceGate，确认
  09-metadata.cx 剩余错误即 func 装饰器拦截（21:2）；白盒核实
  var 防御位（transform.c:398/transform_stmt.c:36）不触达
- [x] T2.2 D2 主案：白名单 decorator 放行进 transform，transform
  func 装饰器防御位（transform.c:83）产出专用英文诊断
  （「func/method decorator is not supported by the C backend
  (decorator wraps the function as a compile-time function
  value)」）；若放行通道改动面超预期 → 回退方案：维持白名单
  拦截 + 登记同步（两态均满足 delta-spec 5.31 规则 3）
- [x] T2.3 kDeferredFaces 终态登记：expect_diag 精确同步最终诊断
  文本；backlog 更新为 func/method decorator 通道后续
- [x] T2.4 探针全绿验证：CbeConformanceGate 全绿（09-metadata =
  known deferred face 精确命中）；build_smoke 无回归
- [x] T2.5 批收口：提交

### T3 收口批（e2e 黑盒 + 全量回归 + ASAN）

- [x] T3.1 e2e 黑盒用例：装饰器 var build→cc→run 输出断言
  （decorated_var ≡ 42，run_stdout 协议）；comptime func 消亡
  路径 cc 零警告核实（D4 实证收口）
- [x] T3.2 全量回归：clux_test 全量 + e2e/cbe 全家 + build_smoke
  双端
- [x] T3.3 WSL ASAN 全量零泄漏
- [x] T3.4 批收口：提交

### T4 文档链批

- [x] T4.1 白皮书 §9 装饰器章节增补「C 后端形态」注记（§9.13）：var 面
  D1 折叠收窄 + func/方法面 D2 拒绝终态
- [x] T4.2 delta-spec 合并回全量 SPEC.md（§5.31 新增 + §5.29 规则 6
  终态注记）
- [x] T4.3 delta-design 合并回全量 DESIGN.md（§4.14 D1-D5 决策）
- [x] T4.4 收口提交推送 + #519 关闭

## 5. 验证清单

- [x] 09-metadata.cx 探针：var 面零白名单/transform 拦截；func 面
  known deferred face 精确命中（unexpected face 零）
- [x] 模块级被饰 var C 产物 cc -std=c11 -Wall -Wextra 零警告
  （e2e 08-metadata：comptime func twice 折叠消费后从产物剥离，
  cc -Werror 严格编译零警告）
- [x] 模块级非可折叠被饰初始化器报英文语义化错误
  （T1.2 decorate_var 收窄失败路径 + 白盒固化）
- [x] 局部 var 装饰器行为零变动（exec 语义 + cbe 局部渲染）
  （T1 白盒：按父链含 STMT_FUNC 分流，局部保持材质化形态）
- [x] e2e 黑盒 build→cc→run 输出断言通过
- [x] 全量回归绿 + WSL ASAN 零泄漏
- [x] kDeferredFaces 登记与实际诊断零漂移
- [x] 白名单结构零改动（#529 不变式终验：kind 集合追加 DECORATOR
  条目，冻结结构 + 零条件逻辑维持）

## 6. 开放项

- 类型级装饰器（struct/enum/union/alias/bitfield/interface）cbe
  通道：本 story 不做（delta-design D3 维持现状），后续按语料
  覆盖需求立项
- 反射实现（Meta.*/Kind.variant_*）：独立立项（check/exec 大工程，
  cbe 不可见）
- func/方法装饰器 C 通道（若未来需要包装语义进 C 产物）：
  **确定性可行，待立项**（2026-12-19 论据修正）——func 值本身携带
  声明 AST（`clux_function_t.ast` 槽借用原树，闭包同通道），装饰器
  应用本质为纯编译期局部 AST 重塑；立项件 = decorate_func 物化趟
  （树重组 + 捕获静态化门禁，边界同 var 面编译期可知性约束）。
  原登记「依赖闭包值→AST 逆合成、裁决不可行」系论据错误（值内
  驻留 AST 片段，无「逆合成」难题），见 delta-design D2 修正注记

# US202612140001 mount 形态空白补齐 需求澄清

## 1. 背景与动机

### 1.1 现状痛点

#547 classdown 转写趟收口后，sema 结束时 class 已退化为 struct + function，cbe 侧零 class 形态可见。但**class+magic 程序仍无法走 cbe**——magic 调用点（`a + b`、`a == b`、`Type::method()` 等树上形态）在 mount 层完全无固化，保持原形态直到 cbe，撞 printer 运算符白名单/未知 callee 面：

- **magic 二元/一元运算符**：mount `mnt_value` 的 EXPR_BINARY 分支（mount.c:382-508）无任何「查宿主钩子表」路径；exec 侧靠运行期回退（exec_magic_binary_view），cbe 侧渲染为 C 原生运算符（`+` 对 struct 无意义 / `==` 对 struct 在 C 编译期硬错）。
- **`::` 静态方法调用**：属性侧已被 classflat 消解（semantic.c:3122-3161），但 `Type::method()` 的 callee 保持 `::` binary 直到 cbe，printer 走 binary 分支渲 UNKNOWN → `pr_fail_bad_expr` 间接失败（无明确诊断）。
- **类型判等 `==`/`!=`**：check 层 shadow 短路只放行不折叠（engine/struct.c:132-134、class.c:144-146）；cbe 缺 TYPE 槽渲原生 `a == b`——C struct 无 `==` 运算符，下游 cc 编译期硬错。
- **测试盲区**：conformance 语料 03-magic.cx 全部 magic 消费点在 test 块内，而 test 块被 cbe 入口趟整体擦除（validate.c:150-190）——语料通过 ≠ magic 能走 cbe，实际覆盖为零。

另有一个既有语义缺陷同批收口：exec 引擎槽位永远先行（expr.c:609-610），class_eq 逐字段比较永不失败 → **`__eq__` 钩子在 exec 下被内建遮蔽可能永不派发**；固化前移后调用点在进 exec 前已是普通调用，遮蔽歧义在源头消除。

### 1.2 业务驱动

**架构原则（用户定稿）**：魔法函数、静态调用、`__call__`、类型运算（判等/extends）理论上应在 sema 阶段完全消减，后端看到的就是普通函数调用和全局变量访问——后端不感知，与 C 语言对齐。这是 defer 脱糖、T9 路线 A（调用点固化前移至 mount）、批 30（`__call__` 固化）一以贯之的原则；本 story 补齐该原则在 mount 层的形态空白残余，使 class+magic 程序可经 `--emit-c` 编译到 C。

## 2. 变更内容

### 2.1 功能清单

| 功能ID | 功能名称 | 优先级 | 说明 |
|--------|----------|--------|------|
| F-01 | magic 二元/一元运算符调用点固化 | P0 | mount `mnt_value` EXPR_BINARY 分支：left 类型 unwrap 为带对应钩子的 class → 整节点替换为 EXPR_CALL（`C$__add__` 键 fixpoint id 叶 + 操作数前置）；一元 3 钩子同协议；判据与 `exec_magic_binary_view` 对齐（const 矩阵/指针接收者/EQ、NE 共用 `__eq__`+NE 取反/rhs 按指针/比较族 bool 强制） |
| F-02 | `::` 静态方法调用固化 | P0 | 放开 `mnt_fix_member_call` 的 `::` 文本判别（mount.c:1082），镜像 `.` 处理但 receiver 不前置（纯静态调用），产出普通名字叶调用 |
| F-03 | 类型判等编译期折叠 | P0 | 裁决 `__eq__` 钩子优先：有 `__eq__` → 固化为 `C$__eq__(a, b)` 调用；无钩子 struct/class → sema 按需合成 `$eq` 逐字段比较函数（嵌套递归：字段类型有 `__eq__` 调其 id、嵌套无钩子类型递归合成）；NE 折叠为取反 |
| F-05 | index/slice/assign/deref 链固化 | P0 | 宿主带 `__index__`/`__slice__`/`__assign__`/`__deref__` 钩子的调用点（SUBSCRIPT/SLICE/ASSIGN/member miss 回退链）mount 固化为普通调用；slice hi 缺省走 `__len__` 的既有通道对齐（magic.c:358） |
| F-04 | 测试基建 | P1 | test_cbe.cpp 增设管线驱动用例新模式（经 sema 管线后断言 cbe 产物）；03-magic.cx 扩充顶层非 test 消费函数（apply_adder 手法）；e2e/cbe/ 新增 04-magic 目录（.cx + .c + .h 对照） |

> **固化形态裁决（2026-12-14）**：路径 B——mount 把 magic 运算符整节点替换为 EXPR_CALL，cbe 零改动零感知（EXPR_CALL 本就在冻结白名单 in册）。不采用路径 A（binary TYPE 槽判别，printer 感知协议——$str/#len 先例），因该路径不满足「后端只见普通函数调用」的严格原则。

> **`==` 权威语义裁决（2026-12-14）**：`__eq__` 钩子优先——定义了 `__eq__` 就固化为其调用；未定义才逐字段。与语料 eqInsideAggregate 注释意图一致（03-magic.cx:264），且消除 exec 遮蔽歧义。

### 2.2 用户故事

**US-01**：作为 clux 语言使用者，我希望用 class + magic 钩子（`__add__`/`__eq__`/`__len__` 等）编写的程序能经 `--emit-c` 编译为合法 C，以便脱离 exec 解释器获得原生编译产物。

**验收标准**：
- [ ] class+magic 程序（含二元/一元运算符、`==`/`!=`、`::` 静态调用）经 sema 管线后树上无 magic 派发形态残余——cbe 只见普通函数调用与全局变量访问
- [ ] cbe 产物经 cc（-std=c11 -Wall -Wextra）编译零错误零警告
- [ ] 与 exec 运行行为等价（`__eq__` 遮蔽歧义消除后语义一致）
- [ ] cbe 模块零改动或近零改动（路径 B 目标：transform/printer 无需感知 magic）

**US-02**：作为 clux 编译器维护者，我希望 magic 消减测试有管线级门禁覆盖，以防未来 sema 层变更悄悄破坏固化协议。

**验收标准**：
- [ ] test_cbe.cpp 存在管线驱动用例（source → sema → cbe 产物 golden 断言）
- [ ] e2e/cbe/04-magic 黑盒对照目录（.cx 与 .c/.h 双份维护，构建即验证）
- [ ] conformance 03-magic.cx 顶层含非 test 消费函数，探针真实覆盖 magic 渲染面

### 2.3 不在范围内

- 泛型/模板相关失败面（rest 形参/值参数包实例化）——挂 #518
- metadata/装饰器初始化器失败面——挂 #519
- sema 侧 unused 治理 + test 擦除孤儿清扫——挂 #536
- exec 运行期 magic 回退通道删除——exec-1 CTFE 永续保留（engine CLUX_TYPE_CLASS/vtable/三表不删，#547 裁决），本 story 只做调用点固化前移，不动 exec 回退协议
- extends 类型运算的泛型场景——单态代码已在 check 层消解，泛型随 #518

## 3. 影响分析

### 3.1 受影响的规格

| 规格章节 | 变更类型 | 说明 |
|----------|----------|------|
| mount 层职责（§5 sema 层表 output 前各层） | 修改 | mnt_value EXPR_BINARY 分支扩展 magic 钩子固化通道；mnt_fix_member_call 放开 `::` 判别 |
| 类型判等语义条款（白皮书 §比较运算 + 全量 spec 对应节） | 修改 | `==`/`!=` 权威语义定为 `__eq__` 钩子优先，未定义逐字段；固化产物条款 |
| cbe 冻结白名单契约（#529） | 不变 | 路径 B 产物（EXPR_CALL/名字叶）均白名单在册，零触碰 |

### 3.2 受影响的设计

| 设计章节 | 变更类型 | 说明 |
|----------|----------|------|
| mount 固化协议（design §mount/fixpoint） | 修改 | magic 运算符整节点→EXPR_CALL 改写协议；`::` 静态调用改写协议（receiver 不前置） |
| sema 合成函数通道 | 新增 | `$eq` 逐字段比较函数按需合成（嵌套递归，fixpoint 登记） |
| exec/check magic 派发 | 不变 | 运行期回退协议原样保留（CTFE）；check 层判等演算维持 |

### 3.3 破坏性变更

- **是否有破坏性变更**：是（行为级）
- **影响范围**：`==`/`!=` 对带 `__eq__` 钩子的 class，其生效语义从「exec 引擎内建逐字段（钩子被遮蔽）」变为「钩子优先」——exec 与 cbe 行为统一到钩子语义。既有 magic 系测试中依赖逐字段比较结果的断言需按新语义逐例归因（先开发后分析失败用例，更新断言或修真 bug）。
- **迁移方案**：固化在前（mount），exec 消费同一固化产物——无并存期、无双轨。

### 3.4 依赖关系

- #547 classdown 转写趟（已完成，ab94d06）——cbe 零 class 形态是本 story固化产物免特判的前提
- fixpoint id 协议（sema_fixpoint_func_id 幂等通道）——既有基建，无前置变更

## 4. DFX约束（本次新增）

### 4.1 性能

| 约束项 | 指标 | 优先级 |
|--------|------|--------|
| sema 管线耗时 | magic 固化不引入全树二次遍历（搭 mnt_value 既有遍历） | P1 |
| cbe 产物质量 | -std=c11 -Wall -Wextra 零警告（既有门禁） | P0 |

### 4.2 可靠性

| 约束项 | 要求 | 优先级 |
|--------|------|--------|
| 判别次序 | `$str` 判等通道先判 → magic 钩子判 → ptr_member，互不遮蔽（mount.c:414-475 共存次序） | P0 |
| exec/cbe 语义一致 | 固化后两条后端路径行为等价（`__eq__` 遮蔽消除） | P0 |
| ASAN | 编译器本体 ASAN 扫描零泄漏（key 借 pass arena 惯例，批 30 教训） | P0 |

## 5. 里程碑

| 里程碑 | 交付内容 | 完成标志 |
|--------|----------|----------|
| M1（批 1+2） | magic 二元/一元运算符固化 + `::` 静态方法调用固化 | 管线驱动 golden：`a+b`/`==`/`::` 调用点固化产物为普通 EXPR_CALL；全量回绿 |
| M2（批 3+4） | 类型判等折叠（`__eq__` 优先 + `$eq` 合成）+ index/slice/assign/deref 链固化 | 链族调用点（SUBSCRIPT/SLICE/ASSIGN/member miss）固化产物为普通调用；判等 golden；全量回绿 |
| M3（批 5） | 测试基建（管线驱动用例/03-magic 顶层消费/e2e 04-magic） | e2e 黑盒：class+magic 程序 --emit-c 后 cc 编译零错误且运行行为与 exec 等价；conformance 探针含 magic 渲染覆盖；全量回绿 + ASAN |

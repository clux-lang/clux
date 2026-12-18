# US202612170004 cbe参数包与rest形参实例化通道 需求澄清

## 1. 背景与动机

### 1.1 现状痛点

conformance 语料 `conformance/06-generics.cx` 的 cbe 探针至今全文件 FAIL，
06-generics 是 12 个语料中唯一无法进入 build 门禁的模板失败面（#518 立项）：

```
$ build/clux_test.exe --gtest_filter='CbeConformanceGate*'
06-generics.cx ... unexpected face: construct 'tuple' is outside the frozen C-backend whitelist
```

失败链条（2026-12-17 调研实证，黑盒+代码双侧）：

1. `func pack_count[...Args](tag: str, args: ...Args): u64` 调用点
   `pack_count[i32, str]("t", 1, "x")`（06-generics.cx:108/113）；
2. 类型实参超出 positional 段收口为 **EXPR_TUPLE**（`src/sema/semantic.c:1282-1297`，
   `create_tuple_node` 挂 `inst->args` 包槽，`inst->owned_pack` 标记）；
3. 实例物化 `inst_materialize`（semantic.c:2089）→ `inst_clone`（semantic.c:2032）
   深克隆定义体：`inst_param_subst`（semantic.c:1940-1961）对形参 `args` 命中时
   执行 `replacement = inst_clone(arg)`——**TUPLE 节点被克隆进物化体**；
4. 物化体 `pack_count$i32$str` 的 rest 形参 `args: ...<i32,str>` 位置落着
   EXPR_TUPLE 节点；
5. cbe 入口冻结白名单（`src/cbe/validate.c:19` `va_kind_allowed`，
   #529 裁决「非必要不修改」）拒绝 `tuple` → 整文件 CBE FAIL。

**kDeferredFaces 诊断漂移**：tests/test_cbe_conformance.cpp:41 为 06-generics
登记的期望诊断 `"rest expression"` 已失配（现报白名单拒绝 `"tuple"`），归类从
known deferred face 掉成 unexpected face——探针仍绿只因 cbe 段仅报告不参与
门禁判定，但登记表已与实际诊断脱钩。

### 1.2 调研实证（2026-12-17，黑盒+代码双侧）

- **值 rest 形参在物化体中从未铺平**：exec 路径走运行期 pack 绑定
  （generic_infer_call 对 EXPR_REST 止步交运行期，semantic.c:1733），
  cbe 路径没有 heterogeneous pack 的 C 表示——这是缓议的设计裁决点本身。
- **调用点已就绪**：使用点已被 `generic_fold_sites` 折叠为实例名普通调用
  （3 个值实参直传），物化函数本体是唯一缺口。
- **inst_clone 四钩子协议现状**：GENERIC_PARAMS→NULL 槽、
  LITERAL_IDENTIFIER→形参代换、EXPR_SUBSCRIPT→自引用折叠、base 名叶
  通用改名——本 story 在形参代换钩子上扩展，协议骨架不动。
- **可变参数已收口，无需重做**：extern cfunc 匿名 `, ...` C-variadic 原型
  渲染已在 US202612170002 批 3（#613）落地，build_smoke 的 printf e2e
  用例在跑；具名 `...args: Args` 模板 Rest 语法是本 story 对象，
  与匿名 variadic 分属两条通道。
- **白皮书 §6.4 既有裁决**：「参数包必须放在参数列表最后」「包在实例化
  时展开」——展开语义是规格明文，cbe 只是缺物化期的铺平通道。

### 1.3 设计基准（本 story 的取舍）

- **铺平通道（本 story 采用）**：物化期把 heterogeneous pack 展开为 N 个
  具体形参（`args$0: i32, args$1: str`）；体内消费降级——`#len(args)`→N
  字面量、`args[i]`（常量下标）→`args$i` 形参引用、**动态下标显式拒绝**
  （异构包每元素类型不同，无统一 C 降级）；调用点 N 实参直传
  （`$` 前缀合成名走既有名字合成三分法规范——check 层 `$` 报错不受影响，
  合成名不进用户命名空间）。
- **元组值通道（排除）**：需为 `<T1,T2>` 设计 C struct 表示——tuple 本身
  在 cbe 白名单外，属另一失败面，超出本 story 范围；铺平通道零运行期
  支持、零额外面。
- **白名单不动**：validate.c 冻结白名单不因本 story 放松——物化体经铺平
  后不再含 TUPLE/REST 节点，白名单自然放行；`va_skip_top` 对泛型模板
  原式的豁免维持现状（模板本体不进 C 产物）。
- **comptime 值参数包 `...N: u64`**：编译期消费，物化期已消解，
  cbe 理论无感知——设计批核实，不在本 story 扩展。

### 1.4 业务驱动

- 06-generics.cx 探针转绿 + CBE OK，cbe conformance 语料全绿收口
  #518 模板失败面；
- clux build 链路对参数包泛型函数完整可用（模板语义 → 物化 → C 产物）；
- 清偿 #529 白名单裁决遗留的 kDeferredFaces 登记漂移。

## 2. 变更内容

### 2.1 功能清单

| 功能ID | 功能名称 | 优先级 | 说明 |
|--------|----------|--------|------|
| F-01 | 物化期 rest 形参铺平 | P0 | inst_materialize/inst_param_subst 协议扩展：命中 `...Args` rest 形参时，TUPLE 包实参按元素展开为 N 个具体形参（`args$0: T0, args$1: T1`），$ 前缀合成名走名字合成三分法；物化体不再含 TUPLE/REST 节点 |
| F-02 | 体内消费降级 | P0 | `#len(args)` 折叠为 N 字面量；`args[i]` 常量下标折叠为 `args$i` 形参引用；动态下标/非常量下标显式报错拒绝（英文文案，语义化——异构包无统一 C 类型）；调用点 N 实参直传（fold 侧适配铺平后的形参表） |
| F-03 | 探针与门禁收口 | P0 | tests/test_cbe_conformance.cpp kDeferredFaces 漂移收口：06-generics.cx CBE OK 后移除 deferred 登记，探针全绿；build_smoke/e2e 黑盒补参数包泛型用例（build→cc→run 输出断言） |
| F-04 | 文档链同步 | P1 | 白皮书 §6.4 增补铺平降级注记（物化展开的 C 后端形态）；全量 SPEC/DESIGN 合并；US202612170002 proposal 中「具名 `...args` 通道本 story 不触碰」的注记随终态更新 |

### 2.2 用户故事

**目标用户**：clux 语言使用者（系统程序员），需要带参数包的泛型函数经
`clux build` 产出可编译运行的 C 产物。

**US-01**：作为 clux 用户，我希望声明
`func pack_count[...Args](tag: str, args: ...Args): u64 { return #len(args); }`
并调用 `pack_count[i32, str]("t", 1, "x")` 后，`clux build` 产出的 C 产物中
该实例展开为 `pack_count$i32$str(const char *tag, int32_t args$0, const char *args$1)`
形态、可 cc 编译运行且行为正确，以便参数包泛型函数与普通泛型函数一样
完整走通 build 管线。

**验收标准**：
- [ ] 06-generics.cx cbe 探针 CBE OK，kDeferredFaces 移除 06-generics 登记，探针全绿
- [ ] 物化体中无 TUPLE/REST 节点（validate.c 白名单自然通过，零白名单改动）
- [ ] `#len(args)`→N、`args[i]`（常量下标）→`args$i` 降级正确；动态下标报语义化英文错误
- [ ] e2e 黑盒：带参数包泛型用例 build→cc→run 输出断言通过
- [ ] 全量回归绿（clux_test 全量 + build_smoke + WSL ASAN 零泄漏）

### 2.3 不在范围内

- **元组 `<T1,T2>` 的通用 C 表示**：tuple 值通道独立立项（若未来需要），
  本 story 铺平通道不引入 tuple C 表示
- **匿名 `, ...` C-variadic 重做**：US202612170002 批 3（#613）已收口，
  本 story 仅消费其结论，不触碰 extern cfunc 通道
- **metadata/反射失败面**：#519 另行立项（09-metadata 保持 known deferred）
- **动态下标的运行期支持**：异构包动态下标无 C 降级，显式拒绝即终态
  （用户如有需求走元组/数组等显式容器，未来另议）
- **comptime 值参数包扩展**：既有编译期消费路径不动

## 3. 影响分析

### 3.1 受影响的规格

| 规格章节 | 变更类型 | 说明 |
|----------|----------|------|
| 白皮书 §6.4 参数包 | 修改 | 增补「实例化展开的 C 后端形态」注记：N 铺平形参 + `#len`/常量下标折叠规则 + 动态下标拒绝 |
| 全量 SPEC §5.X（cbe 门禁相关章节） | 修改 | 06-generics 探针态从 deferred 转 OK 的门禁描述随实现批合并 |

### 3.2 受影响的设计

| 设计章节 | 变更类型 | 说明 |
|----------|----------|------|
| inst_clone/inst_param_subst 物化协议 | 修改 | 形参代换钩子扩展 rest 形参铺平分支（semantic.c:1940 区域）；owned_pack 消费路径收口 |
| generic_fold_sites 调用点折叠 | 修改 | 适配铺平后形参表（N 实参直传） |
| cbe validate.c | 不变 | 白名单零改动，靠物化体无 TUPLE/REST 节点自然通过 |
| tests/test_cbe_conformance.cpp | 修改 | kDeferredFaces 移除 06-generics 登记 |
| build_smoke/e2e | 新增 | 参数包泛型 build→cc→run 用例 |

### 3.3 破坏性变更

- **是否有破坏性变更**：否
- **影响范围**：物化协议扩展仅作用于 rest 形参实例化路径；exec 路径
  （运行期 pack 绑定）不动；既有非参数包泛型实例物化行为不变
- **迁移方案**：无

### 3.4 依赖关系

- 无外部依赖；#613（extern cfunc variadic）已完成，#529 白名单裁决维持
- kDeferredFaces 漂移收口依赖本 story F-01/F-02 落地后探针转绿

## 4. DFX约束（本次新增）

### 4.1 性能

| 约束项 | 指标 | 优先级 |
|--------|------|--------|
| 物化铺平 | 编译期一次性展开，不增加运行期开销（零运行期支持） | P0 |

### 4.2 可靠性

| 约束项 | 要求 | 优先级 |
|--------|------|--------|
| 动态下标拒绝 | 语义化英文报错 + 精确位置，不得静默产出错误 C | P0 |
| 白名单不变式 | 物化体进 cbe 前 validate.c 全量校验通过（无 TUPLE/REST 残留） | P0 |

## 5. 里程碑

| 里程碑 | 交付内容 | 完成标志 |
|--------|----------|----------|
| M1 | F-01/F-02 物化铺平与消费降级 | 06-generics.cx 探针 CBE OK |
| M2 | F-03 探针门禁收口 + e2e 黑盒 | 探针全绿 + e2e 输出断言通过 |
| M3 | F-04 文档链同步 + 全量回归 + ASAN | 全量绿 + 零泄漏 + 文档合并提交 |

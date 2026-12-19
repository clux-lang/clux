# US202612190002 decorate_func 物化趟 Design 增量设计

> 本文档描述对 DESIGN.md 的增量变更。
> 完成后需合并到全量 DESIGN.md 中。

---

## 1. 设计背景

### 1.1 设计目标

把 func/方法声明位装饰器从「态 b（sema 透传出树→exec 运行期包装→
cbe 语义化拒绝）」升位为「态 a（sema decorate 层编译期物化，出树零
func 装饰器残留，cbe 正常消费）」，兑现 2026-12-19 论据修正
（be97de2/416a523）：func 值 = AST 载体（`clux_function_t.ast` 借原
树），装饰器应用本质为纯编译期局部 AST 重塑。

### 1.2 设计约束

1. **素材全程在手**：wrapper 闭包体 AST 可经 func 值 ast 载体静态
   回溯——重塑协议不得引入「逆合成」类无终止操作；
2. **exec-1 同源求值**：装饰器求值复用 decorate 层既有 exec1 通道
   （与 decorate_var 同一环境），禁止新建求值环境；
3. **PASS_IN_PLACE 契约**：decorate 层原位层，树归上游载体，本层新
   分配走 engine channel；失败自毁输入树返回 NULL；
4. **与 classflat 执行序不重叠破坏**：decorate（层表位 4）在
   classflat 之前，var 面先例已证作用对象不重叠；
5. **捕获静态化门禁**：与 var 面 D1 `solidify_render_literal` 同一
   「编译期可知性」约束族；
6. **英文诊断**（2026-12-10 裁决）；**WSL ASAN 零泄漏**；
7. **kDeferredFaces 白名单结构不动**（#529 不变式），出树零残留即
   自然通过。

### 1.3 非目标

- type 级声明装饰器（维持现状，后续立项）；
- 值级动态装饰（`f = decorator(f)` 赋值形态，运行期通道不变）；
- 局部面 func 装饰器**已入物化域**（原收窄拒绝方案被 T0.7 裁决推翻，
  见 §2.7 D7）；装饰器表达式/包装捕获依赖运行期局部值的场景走 D4
  门禁拒绝（非目标的是「局部运行期值的编译期物化」，非局部面本身）；
- 闭包析构形态变更（沿用现有闭包语义）；
- cbe 白名单结构调整（#529 冻结集合维持现状）。

---

## 2. 设计决策

### 2.1 D1：物化落点——sema decorate 层扩展 decorate_sweep

**决策**：func/方法声明位装饰器在 decorate 层（层表位 4）的
`decorate_sweep` 中拦截物化——新增 `decorate_func` 分支，与
`decorate_var` 并列。

**方案对比**：

| 方案 | 优点 | 缺点 |
|------|------|------|
| A sema decorate 层物化（采纳） | exec-1 同源求值单点；出树形态收敛；cbe 纯机械渲染；复用 decorate_var 全部基建（exec-1 invoke/材质化/诊断模式） | decorate 层职责扩面（可接受——层职责本就是「装饰器求值应用」） |
| B cbe 侧重塑 | sema 零改动 | cbe 引入 AST 重塑引擎，架构越层；exec/cbe 双实现同源保证被打破；捕获静态化门禁须在 cbe 重复 |
| C 维持态 b 运行期包装 | 零实现 | 与本 story 目标相悖；cbe 永久缓议面 |

**理由**：与 var 面 D1（§4.14.1）候选对照同构，A 的三点优势完全
复用；态 a 论证（416a523）已确立「素材在手、纯编译期局部重塑」的
前提，A 是该论证的直接落地。

**实现位点**：`decorate_sweep`（semantic.c:906）现拦
`STMT_VAR && !comptime_is_var`；扩展为双拦——STMT_VAR 走
decorate_var（既有），STMT_FUNC 带非空装饰器列表走 decorate_func
（新增）。`in_func` 判定（局部面）与模块级同通道物化，见 D7。

### 2.2 D2：重塑协议——壳保留 + 体替换

**决策**：重塑产物 = **原 FUNC_DECL 壳全保留**（名字、形参表、返回
类型、pot/属性挂接、location），仅 **BODY 槽替换**为 clone 的闭包体
体段（捕获静态替换后），并在原声明位前插改名后的原体声明。

**方案对比**：

| 方案 | 优点 | 缺点 |
|------|------|------|
| A 壳保留 + 体替换（采纳） | 签名/pot/TYPE 槽零扰动；调用点类型检查零适配；unparse/下游层/泛型物化链零改动面；diff 面最小 | 新体与被饰声明的签名兼容性需门禁（闭包签名 ≠ 被饰签名时须交验——但 wrapper 调用形态本就要求包装结果可按原名调用，形态天然收敛） |
| B 整树重建（新 FUNC_DECL 全新构造） | 重塑自由度高 | 签名复刻/属性迁移代码量大；TYPE 槽/类型表锚点（sema_record_node_type）重建；泛型/挂接链全量重建风险 |

**理由**：包装结果的调用形态 ≡ 被饰函数签名（`raw = add100(raw)`
后调用点按原签名调用），壳即天然正确的签名载体；B 的自由度本故事
用不到。白盒 golden 断言重塑产物形态（壳原位 + 体替换 + 前插原体）。

### 2.3 D3：闭包体素材获取——exec-1 真invoke + ast 回溯 + 片段 clone

**决策**：主通道 = **真 invoke**——exec-1 求值装饰器表达式得
wrapper → 以被饰函数值为实参 invoke（复用 `exec_operand` 通道，与
decorate_var 的 CALL 求值同构）→ 得包装闭包值 w →
`w.function->ast`（engine/func.c:107 一跳）取闭包体 FUNC_DECL →
**ownership-aware clone**（借用浅拷贝）闭包体 BODY 子树作为重塑
素材。

**理由**：
- 真_invoke 是通用通道——wrapper 体内任意控制流（条件 return、闭包
  经变量周转、组合装饰器工厂）均正确，不依赖「单 return 闭包字面量」
  形态假设；
- clone 必要性：ast 槽**借**原树（wrapper 声明树，归 exec-1 输入树
  载体），重塑产物不得偷挂借来节点（树归上游，最终销毁会双悬空）；
  clone 走 ownership-aware clone（借用浅拷贝/拥有深克隆纪律）；
- invoke 求值失败/结果非闭包值 → ERROR diag（英文，含被饰函数名），
  失败自毁树（PASS_IN_PLACE 契约）。

### 2.4 D4：捕获静态化——三分流 + 与 N2 闭包退化同构

**决策**：对 clone 后闭包体执行**捕获静态替换 + 捕获表清除 + 闭包
降级为普通函数体**：w 的捕获条目逐项过**编译期可知性门禁**——

| 捕获形态 | 处置 |
|----------|------|
| func 值捕获 | 体内引用替换为对应声明名的引用形态（经双实体协议指向 `$decorated$` 实体或模块级声明） |
| 字面量捕获 | 体内引用 inline 为字面量节点 |
| 运行期值捕获 | **ERROR**（英文，含被饰函数名与 "compile-time known" 引导） |

替换后捕获表/捕获形参清空（新体是普通函数，非闭包），body 内原
捕获引用点全部改写。

**理由**：
- 与 N2 闭包退化（closure.c）的「捕获消除」**操作同构**（捕获引用
  改写 + 表清除 + 降级），但替换物不同（退化→env 参数/提升；
  物化→静态引用/inline）——复用其**判定基建**（引用点定位/改写器
  形态），替换渲染独立实现；
- 门禁语义与 var 面 D1 `solidify_render_literal` 收窄失败同一约束
  族：编译期不可知 → 显式拒绝而非静默双轨；
- 运行期捕获无 e2e 语料面（09-metadata.cx 用例捕获均为 func 值），
  拒绝面零回归。

### 2.5 D5：双实体协议——$decorated$ 原体改名 + 防自引用

**决策**：重塑产物为双实体——**原体改名**（`$decorated$` 前缀合成
空间名，如 `$decorated$raw`，用户禁入语义同 `$` 前缀）保留原 FUNC_
DECL 全量（含原 body），**前插**于被饰声明位；**新体**（壳保留 +
替换体）**重绑原名**。新体 body 内对被饰原函数的引用（D4 func 值
捕获替换点）一律指向 `$decorated$` 实体。

**防死循环论证**：新体重绑原名后，其 body 内原名引用若指向新体自身
即成自引用环；$decorated$ 改名把「原函数」与「包装结果」剥为两实体
——新体引用原体走改名名，原体引用（递归调用）走原名，环仅在原体
内部闭合并终止于原 body（有限 AST）。与 US202612180001 orig 协议
（原体保体 + 新体重绑）同构。

**协议细节**：
- 多装饰器叠放（`[[a]][[b]] fn f` ≡ `a(b(f))`）逐个应用：每应用
  一个装饰器物化一次，第 N 次物化的「被饰原体」= 第 N-1 次物化产物
  （当前树中绑原名的实体），改名命名复用 synth_seq 自增消歧
  （`$decorated$raw$1`、`$decorated$raw$2`），终止于应用序耗尽；
- 递归函数（原体内部 `f(...)` 递归）：递归点解析在 check-1 按名——
  原体改名后其内部递归引用须同步改写指向改名实体（体内自引用随体
  归属改写，物化批实证递归 e2e：`[[log]] func fact` 可终止且正确）；
- `[[#keep()]]`/`[[#name()]]` 标记协议（§5.30）：`$decorated$` 实体
  由 reach 层按 orig 语义级联（装饰器重塑引用即使用点，原体经新体
  body 引用可达——reach 级联自然覆盖，白盒固化）。

### 2.6 D6：方法面与执行序——decorate 位 4 先于 classflat

**决策**：class 成员方法装饰器在 decorate 层**原位物化**（class
体内原位双实体），后续 classflat 全局化时对 `$decorated$` 实体与新
体按 N4 命名协议（容器名+id）统一 mangling——协议天然兼容，classflat
对两实体零特判。

**候选对照**：

| 方案 | 优点 | 缺点 |
|------|------|------|
| A decorate 层原位物化（采纳） | 装饰器求值应用职责单一层收口；classflat 零改动；方法面与顶层 func 面同物化协议 | 方法值的 exec-1 invoke 通道需实证（T0 调研批实证：class 加载后方法值获取形态） |
| B 方法装饰器延迟至 classflat 后物化 | 全局化后方法即顶层函数，与 func 面协议合一 | 物化散布两层破坏职责分层；层表新增执行序例外 |

**定夺**：A 为主通道；T0.1 实证落档（§7）：class 方法不在 exec-1
值层（exec_stmt_class 只处理 FIELD/EMBED），被饰方法值改由 decorate
层对方法声明 FUNC_DECL 直接 `exec_operand` 求值创建（候选 A 修正版
A′，无需 class 值 member 通道）；候选 B 不启用。层序与 classflat
零特判结论维持。

**T2 层序实证修正（前插位上移宿主语句序列）**：原设计假设双实体
留在 class 体内原位。实证推翻：typecheck（层位 7）先于 method
全局化（层位 11）——orig 留在类型体内则新体内部 $decorated$ 裸名
在 typecheck 期不可解析。按 D5「声明序先于壳体引用」收窄：方法面
前插位上移到宿主类型声明所在语句序列（orig 以普通函数前插宿主
STMT_CLASS 之前），宿主壳与新体原位不动；classflat/method 仍零
特判（实体验证 e2e exit=102 + method 层穿透白盒绿）。多装饰器
方法面白盒（链式引用 + 兄弟序）绿；多装饰器 e2e 受阻于 cbe 存量
边界（type 别名 = 捕获表 func 被 transform_type.c 显式拒绝，与
本批无关，后续立项）。

**与 classflat 执行序重叠复核**（沿袭 var 面先例注记）：decorate
只对 STMT_FUNC 做前插声明 + BODY 槽替换（树结构变更限于声明位
插入），classflat 对 STMT_VAR 只改写 TYPE 槽、对 class 成员做平铺
移动——decorate 产物被 classflat 视作普通成员/顶层函数照常平铺，
作用对象不冲突；全树递归覆盖面等价，黑盒 e2e 零 diff 裁断。

### 2.7 D7：局部面同通道物化——与局部泛型实例化同构

**决策**（T0.7 裁决 2026-12-19，推翻原「收窄拒绝」方案）：函数体内
声明位 func 装饰器（局部面）与模块级走**同一物化通道**——被饰函数值
经 `exec_operand` 对 FUNC_DECL 直接求值创建（`exec_func_decl_value`
模式：declare_named=false，只求值签名类型 + 挂 ast，体不求值，不
依赖运行期局部帧）；装饰器表达式经 exec-1 求值、invoke wrapper、
clone 闭包体、双实体重塑全套协议复用。

**理由**：
- **原「局部环境无 exec-1 invoke 通道」论据被证伪**：物化所需的
  invoke 通道不依赖局部运行期帧——被饰函数值创建只做签名求值+挂
  ast（T0.1 A′ 同款，exec/expr.c:1402 `exec_func_decl_value` 即
  运行期包装路径的现成基建）；包装闭包 w 的 ast 回溯一跳取得。
- **与局部泛型实例化同构**（用户 2026-12-19 裁决）：装饰器和泛型
  都是「改变局部 AST 的编译期计算」——`exec_func_decl_instance`
  （exec/expr.c:1394）已在绑定环境重执行声明 AST，证明「依赖局部
  环境的 comptime」通道存在；局部 func 装饰器物化属同一计算族。
- **真正的门禁是捕获静态化（D4），不是局部性**：装饰器表达式/
  包装捕获若依赖运行期局部值（外层函数的局部 var 等），命中 D4
  三分流的「运行期值 → ERROR」（规则 3 同一编译期可知性约束族，
  英文诊断含被饰函数名）；依赖编译期可知量（模块级 func/字面量）
  时物化照常成立。局部性本身不构成拒绝理由。
- 透传出树破坏零残留不变式的问题由「局部面同通道物化」自然消解
  ——四面（模块级/局部/方法/嵌套）统一消费，无残留无双轨。

### 2.8 D8：cbe 侧收口——tr_func 降级不可达 + kDeferredFaces 摘项

**决策**：
1. transform tr_func 专用诊断**降级为不可达防御位**：诊断代码保留、
   文案不变（`func/method decorator is not supported by the C
   backend …`），语义从「态 b 不支持声明」变为「不变式破坏信号」
   ——出树零残留后正常编译流不可达，白盒注入残留节点断言可触发；
2. validate 白名单 DECORATOR 放行条目**维持现状**（#529 冻结集合已
   在态 b 批追加，摘除属结构变动；零残留下放行条目空转，防御深度由
   tr_func 不可达位兜底）；
3. `kDeferredFaces` **移除** 09-metadata.cx 条目
   （`{"09-metadata.cx", "func/method decorator", …}`），
   CbeConformanceGate 回全绿；unexpected face 判定通道
   （strstr 失配→FAIL）不变；
4. 09-metadata.cx func 装饰器用例从 expect_diag 拒绝态改为**黑盒
   输出断言**（cbe 编译运行，输出 = 包装后调用语义）。

---

## 3. 数据模型变更

无表结构变更（编译器工程无 DB）。AST 出树形态变更（§2.2/D5）：

| 形态 | 物化前（态 b） | 物化后（态 a） |
|------|----------------|----------------|
| 模块级 `[[d]] func f` | STMT_FUNC 带装饰器透传出树 → exec 运行期包装 | 原位两实体：`$decorated$f`（原体）+ `f`（壳保留、体=clone(d 闭包体，捕获静态替换)），零装饰器节点 |
| class 方法 `[[d]] func m` | 同上，方法面全局化后运行期包装 | class 体内两实体原位物化 → classflat 平铺 |

命名约束追加：`$decorated$` 前缀合成空间名（用户禁入，synth_seq
自增消歧），见 delta-spec §6.1 追加行。

## 4. 接口设计变更

### 4.1 新增（sema 内部接口）

```
int decorate_func(pipe_ctx_t *ctx, clux_context_t *exec1,
                  allocator_t *channel, node_t *stmt_func,
                  bool module_level);
```

- `stmt_func`：STMT_FUNC 包装节点（带非空装饰器列表）；
- `module_level`：局部面与模块级同走物化通道（D7/T0.7 裁决），本参数
  不再承担分流语义——实现批按最小接口收窄（若无诊断分级需求则
  删除该参数）；
- 返回 0 成功 / -1 失败（diag 已报，调用方 decorate_sweep 逐级上浮
  → pass_decorate 失败自毁树）；
- `decorate_sweep`（semantic.c:906）扩展双拦：STMT_VAR（既有）+
  STMT_FUNC 装饰器（新增）；签名不变。

### 4.2 既有接口零变更

`decorate_var`/`pass_decorate` 签名不变；exec 运行期装饰器应用点
（exec stmt.c:1362）**代码保留**（声明位出树零残留后不可达；删除
评估推迟切换批——分批重写纪律）；无公共 API 变更。

## 5. 流程设计

### 5.1 模块级单装饰器物化

```mermaid
sequenceDiagram
    participant SW as decorate_sweep
    participant DF as decorate_func
    participant E as exec-1
    participant T2 as 树（出树产物）

    SW->>DF: STMT_FUNC（装饰器非空，模块级）
    DF->>E: exec_operand 求值装饰器表达式
    E-->>DF: wrapper（func 值）
    DF->>E: invoke wrapper(被饰函数值)
    E-->>DF: 包装闭包值 w
    DF->>DF: w.function->ast 取闭包体 FUNC_DECL
    DF->>DF: clone BODY 子树（借用浅拷贝）
    alt 捕获全编译期可知
        DF->>DF: 捕获静态替换（func值→$decorated$引用/字面量→inline）
        DF->>DF: 原体改名 $decorated$f 前插 + 壳保留新体重绑 f（BODY 已替换）
        DF-->>T2: 双实体产物（零装饰器节点）
    else 捕获含运行期值
        DF-->>SW: -1（ERROR diag 英文）
        SW-->>T2: pass_decorate 失败自毁树
    end
```

### 5.2 多装饰器叠放（`[[a]][[b]] fn f` ≡ `a(b(f))`）

1. 逐个应用：先 b 后 a（近者先应用）；
2. 每轮物化产物即下轮输入（当前绑原名实体为被饰原体）；
3. 改名链 `$decorated$f$1`（b 轮原体）→ `$decorated$f$2`（a 轮原体
   = b 轮新体），synth_seq 自增；
4. 终态：f = a(b(原 f))，body 引用链 f → $decorated$f$2 →
   $decorated$f$1 → 原 body，各环节有限终止。

## 6. 风险与缓解

| 风险 | 可能性 | 影响 | 缓解措施 |
|------|--------|------|----------|
| 方法面 exec-1 invoke 通道不可行（class 方法值获取） | 中 | 高 | D6 候选 B 兜底（classflat 后物化，层序注记增补）；T0 调研批先行实证 |
| clone 借用浅拷贝破坏所有权追踪（借/拥有混用） | 低 | 高 | ownership-aware clone 纪律；WSL ASAN 零泄漏门禁 |
| 递归函数物化后递归点解析漂移（原名→新体） | 中 | 中 | D5 递归协议：体内自引用随体归属改写；递归 e2e（fact 斐波那契）断言可终止且正确 |
| 下游层对前插实体形态敏感（golden 断言树形） | 中 | 低 | 白盒 golden 按新形态重写（T0 摸底受影响用例清单）；黑盒输出零 diff 裁断 |
| exec 运行期应用点残留死代码路径与新树形态不一致 | 低 | 低 | 不可达防御评估推迟切换批；本批只加注释注记 |
| capture 替换遗漏引用点（非显式捕获名形态） | 低 | 中 | N2 同构基建复用（引用点定位器已覆盖闭包体全部引用形态）；白盒 golden 全覆盖断言 |

## 7. T0 调研批实证结论（2026-12-19 落档）

- [x] **T0.1 exec-1 环境 class 方法值获取形态**（D6 候选定夺）：
      「class 加载后按 member 访问从 exec-1 取方法值」的原候选 A
      形态**不可行**——`exec_stmt_class`（exec/stmt.c:376）只处理
      FIELD/EMBED，方法随三表通道不进 exec 值层（`check_class_install_
      methods` 注记同口径）。**定夺：候选 A 修正版（A'）**——被饰
      方法值由 decorate 层对方法声明 FUNC_DECL 直接 `exec_operand`
      求值创建（exec_expr_func_decl 只求值签名类型 + 挂 ast + 捕获
      快照，体不求值；方法签名引用的类型名经 install 期登记在 exec-1
      全局可解析；方法无捕获表，快照零负担），**无需经 class 值
      member 通道**。物化后 class 体内双实体形态不变，classflat
      平铺零特判结论维持；候选 B 不启用。
- [x] **T0.2 非单 return 闭包形态**：invoke 通道 = exec_call_install_
      executor + `clux_context_invoke`（call.c:306，decorate_var D1
      已实证同通道）。w（invoke 返回值）的 ast **不恒为 wrapper 体内
      定义的闭包体**——它是「最终返回 func 值」的 ast 载体：单 return
      闭包字面量 / 变量周转 / 组合工厂返回闭包 → 均为被返回闭包的
      FUNC_DECL（闭包字面量统一经 exec/expr.c:1337 func_set_ast 挂
      接，物化在这些形态下均成立、语义等价）；返回值非树内闭包
      （extern/cfunc/无体前向声明等）→ ast NULL 或无 body → D3
      失败自毁通道覆盖。**协议锚定弱化为「w 有 ast 且 ast 为有体
      FUNC_DECL，否则 ERROR」**——比「恒为包装闭包体」更弱且正确。
- [x] **T0.3 递归自引用改写定位**：check-1 名字解析前置不可用
      （decorate 位 2 先于 typecheck 位 7，无解析结果表）。实际
      **协议零改写点**：改名只改原 FUNC_DECL 的 NAME 叶，原 body
      体内递归引用叶（名形叶 `f`，reach/raii 同构形态）保持不动——
      新体重绑原名后，递归调用经 check-1 解析到新体 = **递归调用天然
      走包装后版本**（与 Python 递归装饰语义一致）。树内按名扫描
      改写不引入；递归 e2e（fact）验收「每轮递归经包装」语义。
- [x] **T0.4 `$decorated$` 与 reach 层级联**：reach（表位 18）引用
      体系键 = NAME 叶文本（$f$N id）。新体体内捕获静态化后含
      `$decorated$…` 名形叶引用 → 建新体→原体边；新体可达则 BFS
      传播原体 reachable——**原体恒被新体引用，永不进报根集，
      reach 零特判**。orig 名按 install_marker_sweep 惯例由物化点
      自动附着（裸文本），防御场景报 orig；keep 槽归属新体（用户
      可见面），T1 白盒用例固化。
- [x] **T0.5 golden 影响面摸底**（受影响用例清单，T1/T3 重写面）：
      ① `tests/test_cbe.cpp:3328-3353`（tr_func 诊断断言 → T3.1
      降级后改白盒注入形态）；② `tests/test_cbe_conformance.cpp`
      （CbeConformanceGate 09-metadata 登记命中断言 → T3.2 摘项后
      改全绿态）；③ e2e 09-metadata.cx expect_diag 拒绝态
      （→ T3.3 黑盒输出断言）；④ `tests/test_decorator.cpp`（纯
      parser 面）与 `tests/test_node_semantic.cpp:750-768`（node
      访问器面）零影响；⑤ decorate 段白盒 golden（test_pipeline/
      test_phase_a 系 run_upto 面）须按物化新形态新增用例，开工时
      逐例归因。
- [x] **T0.6 泛型函数模板装饰器**：裁决**暂排除**——①invoke
      wrapper(f) 的 f 是 func_template 值非 func 值，捕获静态化
      无保证；②P14 语义为「按实例计算」，态 a 声明期一次性物化
      对类型依赖形态语义漂移；③e2e/conformance 语料零命中。
      实现：decorate sweep 对带 generics 的 STMT_FUNC 装饰器显式
      拒绝（英文诊断），delta-spec §5.32 规则 1 适用域已补注。
- [x] **T0.7 局部面物化可行性**（用户裁决 2026-12-19，推翻原 D7
      「收窄拒绝」）：**局部 func 装饰器与局部泛型实例化同构**——
      二者都是「改变局部 AST 的编译期计算（依赖局部环境的
      comptime）」；`exec_func_decl_instance`（exec/expr.c:1394，
      绑定环境重执行声明 AST）已证明该计算族通道存在，局部装饰器
      物化必然可行。技术支撑三重：①被饰函数值经
      `exec_func_decl_value`（exec/expr.c:1402，declare_named=false）
      求值创建——只做签名求值+挂 ast，不依赖运行期局部帧（运行期
      包装路径 exec/stmt.c:1336-1376 已实证同模式）；②原 D7
      「局部环境无 exec-1 invoke 通道」论据不成立——物化 invoke 的
      实参（被饰函数值）与 wrapper（模块级可达）均编译期可造；③
      真正的门禁是 D4 捕获静态化（装饰器表达式/包装捕获依赖运行期
      局部值 → ERROR，规则 3 同一约束族），局部性本身不构成拒绝
      理由。回写：D7 重写（§2.7）+ delta-spec 规则 1 适用域 +
      异常场景 4 + tasks T1.1/T1.6。

---

## 合并检查清单

- [ ] D1-D8 决策合并到 DESIGN.md §4.14（§4.14.2 升位态 a 终态 +
      新增 §4.14.6 decorate_func 物化趟设计）
- [ ] §4.14.3 D3 处置矩阵 tr_func 行改「不可达防御位」
- [ ] §4.14.5 D5 kDeferredFaces 登记（09-metadata 条目摘除终态）
- [ ] 层表 decorate 行职责注释更新（位 4：装饰器求值应用 + func/方法面物化）
- [ ] mermaid 图表可正常渲染

## 约束
- 设计要与 DESIGN.md 的架构风格保持一致
- 每个设计决策要说明理由
- 考虑与现有系统的兼容性

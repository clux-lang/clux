# US202612190001 Spec 增量设计

> 本文档描述对 SPEC.md 的增量变更，使用 ADDED/MODIFIED/REMOVED 标记。
> 完成后需合并到全量 SPEC.md 中。

---

## ADDED Requirements

### 5.31 装饰器 C 通道（US202612190001）

#### 5.31.1 业务规则

1. **被饰模块级 var 的 CTFE 折叠**：普通 var 装饰器经语义期材质化
   （US202612090001 表位 2 decorate 层）产出 synthetic CALL 初始化器
   后，cbe 通道**必须**在编译期对该初始化器求值折叠——求值语义与
   exec-1 同源（同一求值环境），折叠结果为字面量时落 C 静态初始化器。
   - **验收条件**：`[[twice]] var decorated_var: i32 = 21;` → C 产物
     `static int32_t <sym> = 42;`（`twice` 为 comptime func，装饰即
     编译期函数调用语义）
   - **验收条件**：折叠值与 exec 运行期取值一致（同源求值保证，
     e2e 黑盒断言）

2. **非可折叠初始化器拒绝**：synthetic CALL 初始化器依赖运行期值
   或求值失败时，cbe **必须**显式拒绝——语义化英文诊断（含被饰
   变量名与「编译期常量初始化器」引导），**禁止**静默产出不可编译
   或语义错误的 C。
   - **验收条件**：非可折叠形态（如初始化器引用运行期函数返回值）
     → cbe 报错且错误文本含变量名；产物落盘不发生

3. **func/方法装饰器终态二选一**：函数级/方法级声明装饰器（出树
   装饰器列表残留，US202612090001「切换批收编」遗留）在 cbe 通道
   **必须**落入以下两态之一，**禁止**维持「白名单拦截文本与登记
   失配」或 unexpected face 状态：
   - **态 (a) 编译期应用**：decorate 层扩展把装饰器包装结果物化回
     树（包装函数体替换被饰函数体），cbe 渲包装后函数体；出树零
     声明装饰器残留；
   - **态 (b) 语义化拒绝**：cbe 诊断明示「func/method decorator not
     supported by C backend」（英文），kDeferredFaces 登记与最终
     诊断文本精确一致。
   - **验收条件**（两态共同）：09-metadata.cx 探针要么 CBE OK，要么
     known deferred face 且 expect_diag 命中实际诊断（unexpected
     face = 回归信号不变）
   - **定夺时机**：态选在 delta-design 批实证 exec 包装形态与物化
     成本后收口；spec 不预设

4. **var 面出树零残留不变式**：decorate 层既有契约（var 装饰器节点
   全消费、材质化进 VALUE 槽）维持——cbe validate/transform 对 var
   装饰器面零额外放行需求（出树零 DECORATOR 节点即白名单自然通过，
   #529 白名单不变式维持）。
   - **验收条件**：`[[twice]] var` 行经白名单校验零 decorator 拦截
   - **验收条件**：若 transform 防御位（transform.c:398/
     transform_stmt.c:36）对材质化后形态误拦，摘除防御位并保白名单
     不动

5. **comptime func 渲染形态**：模块级 comptime func 的 C 产物形态
   （进产物 as 普通函数 vs 编译期消费后剥离）**必须**与被饰 var 折叠
   通道自洽——折叠通道消费的 comptime func 若无运行期引用，产物中
   对应 C 函数的 unused 治理遵循 US202612180001 既有协议（unused
   attribute 或剪枝），**禁止**产出 cc -Wunused-function 警告。
   - **验收条件**：09-metadata.cx C 产物 cc -std=c11 -Wall -Wextra
     零警告（含装饰器依赖的 comptime func 消亡路径）

6. **探针门禁终态**：kDeferredFaces 对 09-metadata.cx 的登记按
   F-03 终态收口——态 (a) 全绿则**移除**该条目（缓议面清单清零）；
   态 (b) 则 expect_diag 与实际诊断文本精确同步。
   - **验收条件**：`CbeConformanceGate*` 全绿；unexpected face
     判定通道（strstr 失配→FAIL）回归语义不变

7. **反射面归属注记**：语言级反射（Meta.\*/Kind.variant_\* 全家，
   09-metadata.cx test 块内全部断言）**不在本 story 范围**——
   check 跳过 test 块体 + cbe 擦除 test 块（#T3.1）维持不变，
   反射实现独立立项。
   - **验收条件**：09-metadata.cx 反射断言的管线行为零变动
     （pipeline 零错误 + cbe 零可见）

#### 5.31.2 交互流程

```mermaid
sequenceDiagram
    participant U as clux 用户
    participant S as sema decorate 层
    participant CE as cbe 折叠通道
    participant CC as cc 编译器

    U->>S: [[twice]] var decorated_var: i32 = 21;
    S->>S: decorate_var 材质化（既有）
    S-->>CE: STMT_VAR(VALUE=synthetic CALL(twice, 21))
    CE->>CE: CTFE 折叠（exec-1 同源求值）
    alt 折叠成功
        CE->>CC: static int32_t sym = 42;
        CC-->>U: 产物可编译运行（decorated_var ≡ 42）
    else 非可折叠
        CE-->>U: 语义化英文报错（含变量名）
    end
```

#### 5.31.3 异常场景

1. **场景：被饰 var 初始化器非编译期可知**
   - **触发条件**：装饰器材质化后的 synthetic CALL 依赖运行期值
   - **系统行为**：cbe 显式拒绝（规则 2）
   - **用户感知**：英文错误，含变量名与「编译期常量初始化器」引导

2. **场景：func 装饰器遇 cbe（若终态为拒绝）**
   - **触发条件**：`[[add100]] func raw` 经 cbe 通道
   - **系统行为**：cbe 诊断「func/method decorator not supported
     by C backend」（规则 3 态 b）
   - **用户感知**：明确不支持引导；kDeferredFaces 登记同步

3. **场景：装饰器求值本身报错**
   - **触发条件**：装饰器表达式 exec-1 求值产出 error
   - **系统行为**：sema 层既有拒绝（decorate_var 求值 error → ERROR
     diag 中止，US202612090001 既有），cbe 不触达
   - **用户感知**：既有 sema 诊断（零新诊断）

## MODIFIED Requirements

### 5.30 cbe conformance 门禁（#521/US202612170004 §5.29 关联）

#### 5.30.1 业务规则

1. **缓议面清单**：kDeferredFaces 现存唯一条目 09-metadata.cx 按
   §5.31 规则 6 终态收口后，缓议面清单清零（态 a）或保留唯一
   终态登记条目（态 b）。探针判定通道（parse+pipeline 零错误硬
   门禁 + cbe 段 strstr 判据）**不变**。

## REMOVED Requirements

无。

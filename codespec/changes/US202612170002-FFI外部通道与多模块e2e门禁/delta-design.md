# US202612170002 Design 增量设计

> 本文档描述对 DESIGN.md 的增量变更。
> 完成后需合并到全量 DESIGN.md 中。

---

## 1. 设计背景

### 1.1 设计目标

打通 clux → C 的函数消费通道（cbe extern 三声明渲染 + variadic 语义收口），
以 printf 输出断言收口 #598 多模块 e2e 正向门禁。

### 1.2 设计约束

1. FFI trivial 门禁（§5.16 规则 7）行为不变；`...` 无类型天然不参与逐位检查
2. 产物 .c include 链零标准库 IO 头（cluxrt.h 契约固化，不改现状 include）
3. FFI 原型一律渲染定长类型（复用 printer_type 既有映射，`i32 → int32_t`）
4. cbe 白名单放行属纯增量（三 kind 今日 fail-fast，无既有消费方）
5. 具名 `...args: Args` 模板 Rest 通道零改动
6. cbe 缓议失败面（#518 模板/#519 metadata）门禁行为不变

### 1.3 非目标

- `[export] extern` 导出方向（port 包形态）——cbe 显式拒绝（拒绝分支
  设计见 §2.1 末；export 为同 kind 子节点标志，白名单按 kind 放行
  不区分，须按 export 子节点判别）
- lib → 系统头映射表 / C 头文件消费（cbe 自渲染原型，零 include）
- nolibc 选项 / str 重设计 / test story（#536）

---

## 2. 设计决策

### 2.1 cbe extern 三声明渲染落点

**决策**：白名单放行 + 渲染分支分两层落位——

| 声明 | validate.c `va_kind_allowed` | transform/printer 渲染 |
|------|------|------|
| `extern lib` | 三 kind 全部加入允许名单 | **零渲染**（transform 主循环跳过，纯 clux 侧登记） |
| `extern cfunc` | 同上 | 声明方模块 .c 渲染自包含 extern 原型（含 variadic `...`） |
| `extern var` | 同上 | 声明方模块 .c 渲染 `extern <type> <name>;` |

**理由**：
- 白名单是唯一拒绝点（黑盒实证），`va_kind_allowed` 加三个 case 即放行
- 原型渲染进**声明方 .c**（不进 .h）：extern 声明是模块内部消费，不构成
  导出面（export 方向不在范围）；调用点与原型同翻译单元，C 侧自包含合法
- `extern lib` 零渲染与 §1.3 FFI 原则一致（纯登记，`*`/具名形态区分供
  clux 侧解析用，C 产物无痕迹）

**渲染形态**（printf 例）：

```c
/* 声明方模块 .c 顶部声明区 */
extern int32_t printf(const char *fmt, ...);
```

- 符号名消解：`libc::printf` → C 符号直名 `printf`（lib alias 不进符号名；
  C 侧符号即库内名）
- 类型复用 printer_type 既有映射（`str → const char *`、`i32 → int32_t`）
- variadic 尾参：形参表遇孤立 rest 渲染 `, ...`

**方案对比**（原型渲染位置）：

| 方案 | 优点 | 缺点 |
|------|------|------|
| A：声明方 .c（采纳） | 自包含、不污染导出面、与调用点同单元 | 其他模块重复声明需各自渲染（天然，无冲突） |
| B：声明方 .h | 跨模块共享 | 暗示导出语义，与 export 方向混淆 |

**`[export] extern` 拒绝分支**（§1.3 非目标的实现承载）：

- parser 侧 export 不构成独立 kind——`read_export` 产出的 export_node
  经 `stmt_extern_cfunc_node_set_export`/`stmt_extern_var_node_set_export`
  设为**同 kind 节点的子节点**（extern_decl.c:135/242），故白名单按
  kind 放行会连带放行 `[export] extern`
- 拒绝判别按 **export 子节点标志**：cbe 走 `stmt_extern_cfunc_node_
  get_export`/`stmt_extern_var_node_get_export` 非 NULL 即拒绝
  （落点 validate.c 或 transform 入口，T1.1 调研定夺；报错文案
  `export extern declarations are not supported by the C backend`）
- 普通（无 `[export]`）extern 三声明不受影响（getter 为 NULL 放行）

### 2.2 调用点/引用点直 call/直引用

**决策**：复用 flowcheck 外部符号登记（flowcheck_walk.c:1421）既有通道，
cbe 调用点渲染直名调用（`printf("x", 1)`），无跳板、无包装。

**理由**：extern cfunc 是 C ABI 直连（非 clux env-first 约定），C 侧符号
即可链接符号，cc 链接期消解（`from "*"` 形态下即 libc 默认链接）。

### 2.3 variadic 两个新增 check 层检查落位

**决策**：两个新检查统一落位 **check 层形参表遍历**（与 FFI trivial 门禁
同层，typecheck_type.c extern 声明检查的邻近逻辑）：

1. **仅 extern cfunc**：普通 func（STMT_FUNC/EXPR_FUNC_DECL 形参表）中的
   孤立 rest → check 层显式报错，文案 `anonymous variadic '...' is only
   allowed in extern cfunc parameter lists`（前移今日 exec 层 expr.c:826
   的参数包语境偶然拦截）
2. **仅尾位**：任何形参表（含 extern cfunc）中非最后一位的孤立 rest →
   check 层显式报错，文案 `variadic '...' must be the last parameter`

**理由**：
- 拒绝点前移到 check 层与「快速失败」原则一致（exec 层报错太晚且文案
  语境错误）
- 具名 rest（`...Args`）有类型载体，走模板参数包通道，不受孤立 rest
  检查影响（AST 形态天然区分：孤立 rest 无类型子节点）

### 2.4 variadic 调用点签名交验

**决策**：typecheck 调用点交验按 callee 签名分流——签名尾参为孤立 rest
时：定参逐位类型检查照旧 + 实参数超过定参数即放行（超额位不做逐位交验）；
定参位交验不放松（类型不匹配照报）。

**理由**：C varargs 语义——超额实参类型由格式字符串约定，编译器不逐位
交验（与 C 编译器对变参调用的行为一致：定参强检查，变参弱检查）。

### 2.5 e2e `run_stdout` 协议

**决策**：scripts/cbe_e2e.sh 新增机器可读行解析（与 run_exit 同模式）：

```bash
run_stdout=$(grep -oE '^[[:space:]]*run_stdout=.*$' README.md ...)
```

- 运行后捕获 stdout 逐字节与声明值比对（尾部换行规约：声明值不含尾
  换行，比对时剥除实际输出末尾单个 `\n`——printf 不自动补换行，用例
  自行控制）
- 与 run_exit 可同时声明：先断言输出再断言退出码
- run_stdout 断言值避免平台相关格式符（`%zd` 等），保证门禁确定性

### 2.6 cluxrt.h 隔离契约固化

**决策**：零代码改动（现状已满足）——契约固化两处：
1. cluxrt.h 头部注释块声明 include 契约（只引 stdbool/stddef/stdint；
   标准库 IO 头只允许出现在 cluxrt.c 翻译单元）
2. e2e golden diff 天然断言（产物 .c 的 include 行逐字节固化）

---

## 3. 数据模型变更

无新增表/字段。cbe 侧消费既有 AST（STMT_EXTERN_LIB/CFUNC/VAR 三 kind
parser 已产出），无 engine/数据结构改动。

---

## 4. 接口设计变更

### 4.1 新增（内部接口）

| 接口 | 位置 | 说明 |
|------|------|------|
| cbe extern 原型渲染 | transform.c/printer.c | STMT_EXTERN_CFUNC/VAR 渲染分支（§2.1 形态） |
| check 层 variadic 门禁 | typecheck（形参表遍历） | 两检查点 + 英文文案（§2.3） |
| typecheck variadic 调用点分流 | typecheck call 交验 | 定参逐位 + 超额放行（§2.4） |
| e2e run_stdout 断言 | scripts/cbe_e2e.sh | 机器可读行解析 + stdout 比对（§2.5） |

### 4.2 修改接口

cbe validate.c `va_kind_allowed`：追加三 kind（纯增量放行）。

---

## 5. 流程设计

### 5.1 extern cfunc 全链路（声明 → 渲染 → 链接）

```mermaid
sequenceDiagram
    participant P as parser
    participant S as check/sema
    participant CB as cbe
    participant CC as cc

    P->>S: STMT_EXTERN_CFUNC(lib::name, params, ret)
    Note over S: trivial 门禁（既有）<br/>+ variadic 两新检查（仅 cfunc/仅尾位）<br/>+ flowcheck 符号登记（既有）
    S->>CB: 白名单放行 + transform
    Note over CB: extern lib 零渲染<br/>cfunc 自渲染原型进声明方 .c<br/>调用点直名渲染
    CB->>CC: out/src/*.c（零标准库 IO 头）
    Note over CC: cc 链接期消解符号<br/>（from "*" = libc 默认链接）
```

### 5.2 e2e 门禁五步判定（扩展后）

1. emit-c（黑盒 CLI）→ 2. golden 逐字节 diff → 3. cc -std=c11
   -Wall -Wextra -Werror 编译 → 4. 链接运行 + run_stdout 输出断言
   （声明时）→ 5. run_exit 退出码断言（声明时）。

---

## 6. 风险与缓解

| 风险 | 可能性 | 影响 | 缓解措施 |
|------|--------|------|----------|
| extern 符号与产物内 clux 符号同名冲突 | 低 | 中 | C 侧兼容重复声明合法；naming 模块前缀隔离 clux 侧符号 |
| variadic 检查误伤模板参数包（具名 rest） | 中 | 高 | 检查点仅针对孤立 rest（无类型子节点），AST 形态天然区分；#227 参数包回归测试守门 |
| printf 输出平台差异（%zd 等） | 中 | 中 | US-02 验收明确避免平台格式符；golden/run_stdout 断言值固定 |
| run_stdout 尾换行规约歧义 | 中 | 低 | §2.5 规约：声明值不含尾换行，比对剥除实际输出末尾单个 \n |
| exec 层旧偶然拦截残留（expr.c:826） | 低 | 低 | check 层前移后 exec 报错不可达（check 先行拒绝）；文案断言更新 |

---

## 7. 待解决问题

- [ ] extern cfunc 声明出现在非顶层（块内）时的渲染落点——现状 parser
  允许块内声明？实现批调研确认，预期顶层限定（与 check 层声明位置规则
  对齐）
- [ ] run_stdout 多行值支持——首版限单行（`grep -oE` 单行语义），多行
  需求出现时再扩展（不预设）

---

## 合并检查清单

- [ ] 设计决策已添加到 DESIGN.md（cbe extern 渲染/variadic 检查落位/
      调用点交验/run_stdout 协议/cluxrt 契约）
- [ ] 接口设计变更已添加到 DESIGN.md
- [ ] 流程设计已添加到 DESIGN.md
- [ ] mermaid 图表可正常渲染
- [ ] 与 delta-spec.md §5.27 七条规则逐条勾稽

## 约束
- 设计要与 DESIGN.md 的架构风格保持一致
- 每个设计决策要说明理由
- 考虑与现有系统的兼容性

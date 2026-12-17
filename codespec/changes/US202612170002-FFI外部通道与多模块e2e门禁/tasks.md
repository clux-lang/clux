# US202612170002 任务清单

> 本文档作为 AI Agent（CodeAgent / Cursor）的输入，拆解为可执行的开发任务。
> 每个任务应具体到文件/模块级别。

---

## T1 cbe extern 渲染批（F-01，M1 前半）

- [x] **T1.1 渲染链调研收口**（2026-12-17，实证落点清单）
  - STMT_EXTERN_LIB/CFUNC/VAR 三 kind 的 AST 槽位结构（lib alias/name/
    params/ret/type 子节点布局）与 unparse 现状
  - transform/printer 对既有顶层声明（STMT_FUNC 等）的声明区渲染模式
    （原型渲染进声明方 .c 的挂载点）
  - flowcheck 外部符号登记（flowcheck_walk.c:1421）→ cbe 调用点名字
    消解链：`libc::printf` 调用点今日渲染什么、放行后应渲染什么
  - `[export] extern` 判别通道：export 为同 kind 子节点标志
    （`stmt_extern_cfunc_node_get_export`/`stmt_extern_var_node_get_export`，
    extern_decl.c:135/242 set 侧）——拒绝分支落点（validate.c 或
    transform 入口）定夺
  - 块内 extern 声明渲染落点调研（delta-design §7 待解决项：parser
    是否允许块内声明？预期顶层限定，与 check 层声明位置规则对齐）
  - 产出：T1.2-T1.4 的落点清单（文件:函数级）——
    - **T1.2 `validate.c`**：`va_kind_allowed` 追加四 kind——
      STMT_EXTERN_LIB/CFUNC/VAR + **EXPR_REST**（形参表孤立 `...` 是
      EXPR_REST 无子节点，expression.c:1340 实证；缺它 probe 原型过不了
      白名单）；四 kind 子节点形态（SYMBOL export 标志/LITERAL_IDENTIFIER
      lib+name/FUNC_PARAMS 形参/LITERAL_STRING path/类型表达式）均已收录。
      `[export] extern` 拒绝：`cbe_entry_trip` 顶层循环按
      `stmt_extern_cfunc_node_get_export`/`stmt_extern_var_node_get_export`
      非 NULL 即报 `export extern declarations are not supported by the
      C backend`（先于 va_walk）；**块内 extern**：va_walk 加 depth 参数，
      三 extern kind 深度 ≥2 报 `extern declarations are only supported
      at module scope in the C backend`（定夺：parser 允许块内声明
      statement.c:968，cbe 顶层限定，显式诊断而非白名单误伤）
    - **T1.3 `transform.c` + `printer.c`**：transform 主循环三 case 镜像
      IMPORT 零 C body 先例（transform.c:575）；extern lib 纯跳过（lib
      装载是 clux 侧语义，C 链接名不含 alias）；printer .c 区（module vars
      之后、函数定义之前）遍历视图渲 cfunc 原型 `extern <ret> <name>(
      <params>);` 与 var 声明 `extern <type> <name>;`，类型走既有
      pr_type 映射（i32→int32_t、str→const char *），形参表尾孤立
      rest 渲 `, ...`
    - **调用点零改动**：裸名调用 `printf(...)` 经 printer_expr.c:403
      EXPR_CALL 分支查消解表 miss 原文放行=正确 C 直名，**零注册**；
      限定名调用 `libc::printf(...)` 今日 sema 即报 undefined name
      （typecheck.c:1331 `::` 左名不命中模块表→ check_expr(left) 报错，
      extern lib alias 不是 module），到不了 cbe——e2e 用例调用点一律
      裸名（T3.2 声明仍用限定名语法）

- [x] **T1.2 白名单放行**：`src/cbe/validate.c` `va_kind_allowed` 追加
  STMT_EXTERN_LIB/CFUNC/VAR 三 case（含子节点形态的必要放行，参考
  STMT_IMPORT 先例注释风格）
  - **`[export] extern` 拒绝分支**：按 export 子节点标志判别
    （`stmt_extern_cfunc_node_get_export`/`stmt_extern_var_node_get_export`
    非 NULL 即拒绝，文案 `export extern declarations are not supported
    by the C backend`）——落点按 T1.1 调研定夺；普通（无 `[export]`）
    extern 不误伤（delta-spec §5.27 规则 8）
  - 验收：含三声明的源 emit-c 不再报 "outside the frozen C-backend
    whitelist"（transform 细粒度拒绝可能接管，属预期中间态）；
    `[export] extern` 源报新拒绝诊断

- [x] **T1.3 transform/printer 渲染分支**
  - extern cfunc：声明方 .c 渲染自包含 extern 原型——`extern <ret>
    <name>(<params>);`，类型复用 printer_type 映射（`i32 → int32_t`、
    `str → const char *`），形参表尾遇孤立 rest 渲染 `, ...`
  - extern var：渲染 `extern <type> <name>;`
  - extern lib：transform 主循环零渲染（跳过，纯 clux 侧登记）
  - 调用点/引用点：直名 call/引用（lib alias 不进 C 符号名）
  - 验收：probe.cx（printf 三声明 + 调用点）emit 出合法 C11，
    cc -std=c11 -Wall -Wextra -Werror 零警告（含 cluxrt 链接可运行）

- [x] **T1.4 cbe 白盒单测**
  - tests/：extern 三声明渲染 golden（原型文本/零渲染/include 链断言）
  - 产物 include 链断言：零标准库 IO 头；`extern int32_t printf(const
    char *fmt, ...);` 原型形态固化
  - `[export] extern` 拒绝 diag 用例（文案断言）+ 普通 extern 放行
    对照（不误伤）
  - 构建 + 全量测试绿 + clang-format

## T2 variadic 语义收口批（F-02，M1 后半）

- [x] **T2.1 check 层两新检查**
  - 仅 extern cfunc：普通 func 形参表孤立 rest → check 层报错
    `anonymous variadic '...' is only allowed in extern cfunc parameter
    lists`（前移 exec 层 expr.c:826 偶然拦截；具名 `...Args` 有类型
    子节点，天然不受影响）
  - 仅尾位：任何形参表非最后一位孤立 rest → check 层报错
    `variadic '...' must be the last parameter`
  - 落位：typecheck 形参表遍历（与 FFI trivial 门禁同层，具体函数
    由 T1.1/T2.1 调研对齐）
  - 验收：probe2（普通 func）/probe3（非尾位）报新文案；probe4（具名
    参数包）零回归

- [x] **T2.2 调用点签名交验分流**
  - typecheck call 交验：callee 签名尾参孤立 rest 时——定参逐位类型
    检查照旧，实参数超过定参数放行（不做超额逐位交验）
  - trivial 门禁 `...` 位豁免确认：逐位循环遇 rest 天然跳过（验证
    现状，非新代码）
  - 验收：`printf("x", 1, 2)` 放行；`printf(42)` 定参位类型不匹配照报

- [x] **T2.3 测试面**
  - 新检查 diag 断言（两条新文案）+ 调用点放行/拒绝用例
  - #227 参数包回归 + FFI trivial 门禁回归（零变动确认）
    - 实证勘误（T2.3 落地发现）：T2.1 在 src/exec/expr.c 对匿名 rest
      前移拦截，把既有 "parameter pack requires a name" 文案替换为新
      文案——test_exec.cpp 两处断言随新文案更新（实现侧有意变更，
      "零变动"预期被证伪，用例归因收口）；其余参数包/FFI 门禁用例
      零变动跑绿
  - STMT_DISCARD 转写测试面（T2.2 附属，用户裁决 `_ = e` sema 输出期
    转写）：output kind 形态断言 ×2 + unparse round-trip + cbe 渲染
    黄金 `(void)(printf("x", 1, 2));` + exec 分派表 NULL 断言 +
    engine variadic 元数据/判等单测（13 用例，全量 3497 绿）
  - 构建 + 全量绿 + clang-format

## T3 e2e 门禁批（F-03，M2）

- [ ] **T3.1 run_stdout 协议**：`scripts/cbe_e2e.sh`
  - 解析 `^[[:space:]]*run_stdout=.*$`（与 run_exit 同模式，可并列）
  - 运行捕获 stdout 与声明值逐字节比对（规约：声明值不含尾换行，
    剥除实际输出末尾单个 `\n` 后比对）
  - 验收：声明 run_stdout 的用例输出正确全绿、输出偏差失败

- [ ] **T3.2 多模块 FFI printf 用例**
  - e2e/cbe/ 新用例：main.cx import 辅助模块 .cx +
    `extern lib libc from "*";` + `extern cfunc libc::printf(fmt: str,
    ...): i32;` + 字符串/数值格式化输出（避免平台格式符）
  - golden main.c/main.h + README 机器可读 `run_exit=0` + `run_stdout=...`
  - 验收：cbe_e2e.sh 新用例全绿（emit→golden→cc→运行→输出/退出码断言）

- [ ] **T3.3 e2e 回归收口**
  - 既有 01-entry~04-magic 全量零回归
  - cluxrt.h 契约注释固化（runtime/cluxrt.h 头部：include 契约——只引
    stdbool/stddef/stdint，标准库 IO 头只在 cluxrt.c 翻译单元）

## T4 文档链批（F-04，M3）

- [ ] **T4.1 白皮书修订**
  - §8.8/§8.10：variadic 尾参 `...` 形态定稿（仅 extern cfunc、
    仅尾位）；隔离不变式（定长类型渲染 + 零标准库 IO 头）落 §8
  - §8.9：`[export] extern`（port 包形态）cbe 显式拒绝注记
    （§5.27 规则 8 落地形态）
  - §4.17.6/§8 相关注记按落地形态收敛

- [ ] **T4.2 全量文档合并**
  - delta-spec.md §5.27 合并回全量 SPEC.md（§5.25 注记收口同步）
  - delta-design.md 合并回全量 DESIGN.md
  - 语法着色/vscode 如涉及同步

- [ ] **T4.3 收口**
  - 全量测试绿 + WSL ASAN 零泄漏 + clang-format
  - 提交（aserjoker 身份）+ 逐个推送

---

## 任务依赖关系

```text
T1.1 调研
  ↓
T1.2 白名单放行 → T1.3 渲染分支 → T1.4 cbe 单测
                                        ↓
                     T2.1 check 层检查 → T2.2 交验分流 → T2.3 测试
                                                              ↓
                                    T3.1 run_stdout → T3.2 用例 → T3.3 回归
                                                                      ↓
                                                          T4.1/4.2/4.3 文档收口
```

## AI Agent 执行指引

1. **按顺序执行**：遵循依赖关系；T1/T2 内部任务串行（同一文件面），
   T1.4 与 T2.1 可在渲染分支落地后并行
2. **参考文档**：
   - 业务规则参考：`delta-spec.md`（§5.27 八条规则）
   - 技术设计参考：`delta-design.md`（六项决策）
   - 全量规格参考：`codespec/specs/spec.md`（§5.25/§5.16 规则 7）
3. **代码规范**：英文报错文案；遵循项目现有代码风格；clang-format 收口
4. **测试覆盖**：每条 §5.27 规则至少一个用例（含 golden 与 diag 双通道）
5. **提交粒度**：每个 T 批一次提交（探针经验：先黑盒 probe 后写正式用例）

## 约束

- 任务粒度 0.5-2 天
- 每个任务具体到文件级
- cbe 缓议失败面（#518/#519）门禁行为不变——T1 放行不触碰 known
  deferred face 报错文本
- 具名 `...args: Args` 模板 Rest 通道零改动（T2 全程回归守门）

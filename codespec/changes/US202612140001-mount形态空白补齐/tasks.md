# US202612140001 任务清单

> 本文档作为 AI Agent（CodeAgent / Cursor）的输入，拆解为可执行的开发任务。
> 每个任务应具体到文件/模块级别。

> 纪律总则（全批适用）：
> - **先开发后分析失败用例**：功能实现不拿存量用例当闸门；`==` 钩子优先为
>   行为级变更，测试收口时逐例归因（更新断言或修真 bug）。
> - **每批收尾三件套**：构建零警告 + 全量 gtest 回绿 + WSL ASAN 零泄漏；
>   提交按批（git 身份 aserjoker，逐个推送）。
> - **cbe 零改动门禁**：`git diff --stat src/cbe/` 每批收尾必须为空。
> - **固化判据逐字对齐 exec**：src/exec/magic.c 为权威源；批内每条判据
>   实现后在 PR 描述/提交信息中列对应 magic.c 行号。
> - **类型锚点纪律**：sema_get_node_type 键为原节点指针，类型取于整节点
>   替换前（delta-design §1.2 约束 3）。

---

## 批 1（M1）：magic 二元/一元运算符固化（F-01）

- [x] **T1.1 钩子映射表落 mount 侧镜像**
  - 文件：`src/sema/mount.c`（或新拆 `src/sema/mnt_fix_magic.c`，按分支体量定）
  - 实现 `mnt_binary_hook(op)`：15 二元 op → 钩子名（`+ - * / % → __add__ __sub__ __mul__ __div__ __mod__`；`& | ^ << >> → __and__ __or__ __xor__ __shl__ __shr__`；`== != → __eq__` 共用；`< <= > >= → __lt__ __le__ __gt__ __ge__`）
  - 实现 `mnt_prefix_hook(op)`：`- ~ ! → __neg__ __bnot__ __not__`；一元 `+` 返回 NULL（不派发）
  - 镜像源：magic.c:358-423（magic_binary_hook/magic_prefix_hook）
  - 验收：表与 exec 源逐项一致（人工核对 + golden 覆盖）；一元 `+` 保持原生

- [x] **T1.2 mnt_value EXPR_BINARY 分支追加固化段**
  - 文件：`src/sema/mount.c`（mnt_value EXPR_BINARY 分支，现 :382-508）
  - 判别次序：`$str` 先判（既有）→ **magic 钩子判（新增）** → ptr_member（既有）；三候选并行**前置取型**（left/right 类型在任一替换前取齐；OUT 链 clux_type_out_unwrap 剥后判，沿批 28 教训）
  - 固化判据（无 const 矩阵分叉——exec binary view 本无 magic_select_hook）：unwrap 后 kind==CLASS 且 `clux_class_is_method(type, hook)` 在册；含 `$` 合成钩子名跳过（沿 :1098 先例）
  - 固化产物：整节点替换 EXPR_CALL——callee=`sema_fixpoint_func_id(fp, "C.__add__")` 点号键 id 叶（mnt_join_key 先例）；self 值接收者包 `.&` 后缀 binary、指针原样；rhs 非 PTR 包 `.&`（对齐 magic.c:470）、PTR 原样；`!=` 产物外包 prefix `!` 节点
  - 原 binary 三槽清空归 pass arena（mnt_value 替换协议，:471 先例）
  - 业务规则：delta-spec §5.19.1 规则 2/3；技术设计：delta-design §2.2
  - 验收（delta-spec）：`a + b` 且 `Num.__add__` 在册 → 树上 `Num$__add__(a, b)` 形态（管线 golden）；`a == b` 固化 `__eq__`、`a != b` 固化 `__eq__`+取反；标量/无钩子 class 保持原生 binary；`-a` 且 `__neg__` 在册 → `C$__neg__(a)` 形态

- [x] **T1.3 一元代数固化（EXPR_PREFIX 分支）**
  - 文件：同 T1.2（mnt_value EXPR_PREFIX 分支）
  - 判据/协议同 T1.2（单操作数前置首参，值接收者包 `.&`）
  - 验收：`-a`/`~a`/`!a` 各一测试用例；一元 `+` 零改写断言

- [x] **T1.4 批 1 白盒测试 + 收口**
  - 文件：`tests/test_cbe.cpp`（或新 `tests/test_mount_magic.cpp`，管线驱动模式：源码全管线后断言树形态）
  - 用例：15 二元逐 op 固化 golden、EQ/NE 共用+取反、指针 self 直传、标量保持原生、无钩子 class 保持原生、合成名跳过、3 一元固化、一元 + 原生
  - exec 既有 Magic* 63 用例全绿回归（固化后 exec 消费同一调用形态——若断言破裂逐例归因）
  - 收口三件套 + `git diff --stat src/cbe/` 为空 + 提交

## 批 2（M1）：`::` 静态方法调用固化（F-02）

- [x] **T2.1 mnt_fix_member_call 放开 `::` 判别**
  - 文件：`src/sema/mount.c`（mnt_fix_member_call，现 :1070-1162；放开 :1082 文本判别）
  - `op == "::"` 且左叶为 class 名（名字叶解析到 CLASS 类型）、右叶方法在册 → callee 换 `"C.m"` 键 id 叶；**receiver 不前置**（与 `"."` 在 self_arg 组装处分叉）
  - 属性侧不触碰：`Type::attr` 仍走 classflat（semantic.c classflat_qualify）
  - 业务规则：delta-spec §5.19.1 规则 4；技术设计：delta-design §2.3
  - 验收：`Counter::tick()` → 树上 `Counter$tick()` 形态零前置实参；`Type::attr` 产物零变化（既有 golden 保持）

- [x] **T2.2 批 2 测试 + 收口**
  - 用例：静态方法固化 golden、receiver 零前置断言、静态属性不误固化、class 名非 class 类型不固化
  - 收口三件套 + cbe 零改动门禁 + 提交；**M1 完成**（批 1+2）

## 批 3（M2）：类型判等编译期折叠（F-03）

- [x] **T3.0 前置调研：`__eq__` 固化判据接线点 + check 层 shadow 短路现状**
  - 确认 EQ/NE 固化判据在 T1.2 已覆盖（钩子在册分支）；本批只补**无钩子复合类型**折叠路径
  - 摸底 check 层 `==` 对 struct/class 的 shadow 短路点（class_eq 内建逐字段），确认固化前移后该通道成为不可达死码或仅 CTFE 兜底

- [x] **T3.1 `$eq` 合成函数合成器**
  - 文件：`src/sema/mount.c` 或 mnt_fix_magic.c（`mnt_synthesize_eq(type)`）
  - 签名形态：`(self: *const T, o: *const T) -> bool`（conformance 03-magic.cx:240 同构）
  - 合成名带 `$` 中缀（三分法规范），精确形式实现时定夺；fixpoint 登记**幂等**（同类型只合成一次，判重先查表）
  - 合成体逐字段：标量/bool 原生 `==`；str 字段走 `$str` TYPE 槽通道；指针字段地址比较；复合字段递归（有 `__eq__` 调钩子、无钩子递归合成、指针字段不展开→天然防环）
  - 合成函数体挂模块级声明表（后续层零感知；check 对 `$` 名既有放行）
  - 业务规则：delta-spec §5.19.1 规则 5；技术设计：delta-design §2.4
  - 验收：无钩子 struct `a == b` → `$eq` 合成函数调用 + 合成体逐字段递归（嵌套字段带 `__eq__` 调钩子——eqInsideAggregate 语义在 C 侧成立）；同类型幂等（重复比较点不重复合成）

- [x] **T3.2 判等折叠接线 + 测试收口**
  - `==`/`!=` 分派：左 unwrap 复合 → 有 `__eq__` 固化钩子调用（T1.2 路径）/ 无钩子固化 `$eq` 调用；NE 产物外包 `!`；标量/str 走既有通道零触碰
  - cbe 产物验证：无原生 `==` 施加于 struct 值 → `cc -std=c11 -Wall -Wextra` 零错误零警告
  - 行为级变更归因：带 `__eq__` 的 class 的 `==` 断言逐例归因（exec/cbe 双路径行为一致由 e2e 兜底）
  - 收口三件套 + 提交

## 批 4（M2）：index/slice/assign/deref 链固化（F-05）

- [x] **T4.0 前置调研：n5_assign_rewrite 职责边界核查**
  - 确认 `__assign__` 赋值槽改写与既有 n5_assign_rewrite（批 #447 跨型 `$assign$`）非重叠：后者是鸭子互赋构造、前者是钩子宿主调用点固化；若形态相交设计退让规则

- [x] **T4.1 index/slice 固化**
  - 文件：mnt_value EXPR_SUBSCRIPT/EXPR_SLICE 分支
  - `v[i]` → `__index__(v,i)` 调用；const 接收者认 `__const_index__` fallback（magic_select_hook 矩阵逐字对齐：const 仅认 fallback，仅有非 const 版不固化保持原形态由 check 收口）
  - `a[lo:hi]` → `__slice__(a,lo,hi)` 调用；同 const 矩阵；hi 缺省**固化时展开**为 `__len__` 调用（magic.c:358 协议编译期化）
  - 验收：`v[i]` 且 `__index__` 在册 → `C$__index__(v, i)` 调用形态；const 接收者认 `__const_index__`

- [x] **T4.2 assign/deref 固化**
  - `a = b` 左值类型带 `__assign__` → 赋值槽整节点改写 `C$__assign__(a, b)` 调用语句（void 语义，值位置缺席不产值）
  - `p.*` / member miss 回退链 → `C$__deref__(p)` 调用；const 认 `__const_deref__`
  - 验收：delta-spec §5.19.1 规则 6 三条验收条件 + 既有 exec magic 回退链测试全绿（协议未破坏）

- [x] **T4.3 批 4 测试 + 收口**
  - 用例：四形态固化 golden + const fallback 矩阵四象限（const/非 const × prefer/fallback）+ slice hi 缺省展开 + `__assign__` void 语义值位置缺席
  - 收口三件套 + cbe 零改动门禁 + 提交；**M2 完成**（批 3+4）

## 批 5（M3）：测试基建 + e2e 黑盒（F-04）

- [x] **T5.1 03-magic.cx 顶层非 test 消费函数**
  - 文件：`conformance/03-magic.cx`
  - 顶层非 test 块消费函数使 magic 渲染覆盖脱离 test 块擦除盲区（#529 擦除致渲染覆盖为零）；既有 test 块行为断言保持
  - 验收：conformance 全绿 + cbe 产物含 magic 消费函数体渲染

- [x] **T5.2 e2e/cbe/04-magic 黑盒门禁**
  - 目录：`e2e/cbe/04-magic/`（语料 + 期望输出 + 门禁脚本，沿 #520-4 e2e 先例）
  - 链路：`build --emit-c` → `cc -std=c11 -Wall -Wextra` 零错误零警告 → 运行输出断言（exec 路径与 cbe 路径行为一致）
  - 语料覆盖：15 二元代表性 op + EQ/NE + `::` 静态 + `__eq__` 判等嵌套 + index/slice/deref 消费 + `$eq` 合成场景
  - 验收：delta-spec §5.19.1 规则 1/7——树上无 magic 派发形态残余、cbe 产物只含普通调用/名字叶、exec/cbe 行为一致

- [x] **T5.3 输出期边界零残余断言**
  - 管线驱动 golden 在输出期边界断言"零 magic 派发形态残余"（delta-spec §6.7 修订约束——违约即快速失败的测试承载）
  - 验收：构造带 magic 的 class 程序 → 输出期树扫描断言无 `::` binary callee/无钩子宿主原生二元/无 SUBSCRIPT-SLICE 回退形态

- [x] **T5.4 批 5 收口 + 全链验证**
  - 收口三件套 + cbe 零改动门禁终验 + **M3 完成**
  - 全链验证：全量 gtest（基线 3298+绿）+ conformance + e2e/cbe 全目录 + WSL ASAN

## 文档更新

- [ ] **T6.1 合并 delta-spec.md 到全量 SPEC.md**（新增 §5.19 + §5.8/§6.7 修订，沿 T3.4 先例）
- [ ] **T6.2 合并 delta-design.md 到全量 DESIGN.md**（§2.5.2 mount 行注释 + §2.5.8 键协议增量 + 流程图）
- [ ] **T6.3 whitepaper/周边同步评估**（magic 消减时序注记是否入白皮书 §3.15；vscode 插件无需动）

---

## 任务依赖关系

```text
批1 T1.1 → T1.2 → T1.3 → T1.4
                ↓
批2            T2.1 → T2.2 ──── M1 ✓
                ↓
批3        T3.0 → T3.1 → T3.2
                ↓
批4        T4.0 → T4.1 → T4.2 → T4.3 ─── M2 ✓
                ↓
批5            T5.1 → T5.2 → T5.3 → T5.4 ─── M3 ✓
                ↓
文档        T6.1 → T6.2 → T6.3
```

- 批 1 钩子映射表（T1.1）是批 3/4 的判据基建；批 2 只依赖 mount 通道理解，可与批 1 后半并行（但同文件串行更稳）
- 批 5 依赖批 1-4 全部完成（e2e 语料覆盖全形态）
- 每批独立提交、独立回滚；批间无跨批半成品依赖

## 回滚方案

- 每批一个提交：问题批 `git revert <batch-commit>` 即回滚，前批产物不受影响
- `==` 行为级变更若需回退：批 3 提交独立于批 1，可单独 revert 恢复内建逐字段语义
- 固化误伤兜底：全部固化判据带"不满足即保持原形态"降级路径，exec 运行期回退协议保留为漏网形态的 CTFE 兜底（非正式派发）

## 验证方法

- **白盒**：管线驱动 golden（tests/，断言 mount 产物树形态——`Num$__add__(a, b)` 调用/名字叶）
- **行为**：exec 既有 Magic* 63 用例 + check 侧 48 用例全绿回归；破裂断言逐例归因
- **黑盒**：e2e/cbe/04-magic（build --emit-c → cc -std=c11 -Wall -Wextra → 运行输出断言）
- **边界**：输出期零残余扫描断言（T5.3）
- **内存**：WSL ASAN（external_symbolizer_path=/usr/bin/addr2line，PASSED 末行为准）
- **门禁**：`git diff --stat src/cbe/` 每批为空；conformance 全绿

## AI Agent 执行指引

1. **按批顺序执行**：批 1 → 批 2 → 批 3 → 批 4 → 批 5 → 文档；批内按任务号
2. **参考文档**：
   - 业务规则：`delta-spec.md` §5.19（规则编号在任务中引用）
   - 技术设计：`delta-design.md` §2（决策编号在任务中引用）
   - exec 权威判据：`src/exec/magic.c`（行号锚点在任务中给出）
   - 全量规格/设计：`codespec/specs/spec.md` / `design.md`
3. **代码规范**：C11、项目 clang-format、新报错文案一律英文
4. **测试落盘**：统一 `CLUX_TEST_TMP_DIR`（build/tmp），禁止系统临时目录
5. **提交粒度**：每批一提交（aserjoker 身份），逐个推送

## 约束

- 任务粒度 0.5-2 天；批内任务可半天级
- 每个任务有明确验收标准（引用 delta-spec 验收条件）
- cbe 源码零改动是贯穿门禁
- 不在范围：泛型 #518 / metadata #519 / unused #536 / exec 回退删除

# US202612180001 任务清单

> 本文档作为 AI Agent（CodeAgent / Cursor）的输入，拆解为可执行的开发任务。
> 每个任务应具体到文件/模块级别。

---

## 1. T1 批——引用登记表基建 + warning 通道启用（proposal M1）

- [x] **T1.1 use_registry 数据结构与登记谓词 API**
  - 新建 `include/sema/use_registry.h` + `src/sema/use_registry.c`
    （delta-design §3.1：use_registry_t / use_exempt_kind_t 五类 /
    use_mark_use（登记即建边）/ use_mark_exempt / use_mark_param /
    use_query_reachable / use_query_param_read /
    use_registry_finalize（活根可达闭包 worklist BFS + 死集合源码序
    报根排序 + 死内部边抑制标记））
  - 内存：全部块内存经构造传入 allocator_t 统一通道；destroy 单点回收
  - CMake GLOB 接入（touch CMakeLists 触发重扫描）
  - 白盒单测 `tests/test_use_registry.cpp`：登记幂等（复跑状态一致）、
    O(1) 语义冒烟、可达闭包传递性、死互递归环收敛（不死循环）、
    豁免叠加、形参读登记、源码序报根
  - 验收：单测绿；`use_mark_*` 是表唯一写入通道（头文件注释固化
    #519 契约）
- [x] **T1.2 pipe_ctx 挂载 + WARNING 渲染冒烟**
  - `include/sema/pass_ctx.h`：pipe_ctx_t 追加 `uses` 字段
    （delta-design §3.2）
  - `src/sema/pipeline.c`：pipeline_onion_run 入口
    use_registry_create、成功/失败收尾 destroy（pass_semantic_abort
    无涉——uses 直接 destroy）
  - 冒烟断言：构造含 CLUX_DIAG_WARNING 的 context → 经
    `build_print_diags` 同款通道（clux_diag_to_string）断言
    `warning:` 首行前缀；`clux_context_diag_has_error` 对纯
    WARNING context 返回 false（现有通道零接线验证，无生产改动）
  - 验收：既有全量测试零回归（uses 为空表透传，行为无变化）

## 2. T2 批——登记点接线 + unused 检查层（proposal M2）

- [x] **T2.1 unused 层骨架接入层表**
  - 新建 `src/sema/unused.c`（pass_unused + shell_unused）；
    `src/sema/pipeline.c` g_pipeline 插 `{17,"unused",PASS_IN_PLACE}`，
    classdown 顺移 18 并追加 `{19,"prune",…}` 占位（prune 实装在
    T3.2，先 identity）
  - `include/sema/pipeline.h` 追加 pass_unused/pass_prune 声明；
    `src/sema/verify.c` 契约表扩两行（unused 后 discard 形态/零新增
    ERROR；prune 后类型计数不变/id 叶零变化）
  - 带错门：入口 `clux_context_diag_has_error(ctx->engine)` →
    identity 直通
  - 白盒层表数字迁移：test_pipeline 表位断言归因（classdown 17→18，
    先开发后归因纪律）
  - 验收：全量绿；onion_run_upto 层名校验域自动覆盖新层名
- [x] **T2.2 登记点接线（逐层 mark，delta-design §2.4 D4 清单）**
  - `src/sema/semantic.c`（install 层）：pub/export 声明 →
    use_mark_exempt(USE_EXEMPT_EXPORT)；main 按名 →
    USE_EXEMPT_ENTRY；comptime var/init 求值前 init AST 标识扫描 →
    use_mark_use（referrer=NULL——防 exec-1 求值通道漏登记误剪，
    实现期待解决问题 #2 定夺粒度）
  - decorate 层：装饰器函数 + 被装饰原函数 → 豁免/登记
  - classhook 层：合成钩子 + 用户钩子名成员 → use_mark_exempt
    (USE_EXEMPT_MAGIC)
  - typecheck 五文件（typecheck_call.c/typecheck_type.c 等）：
    check_call_value/名字解析处 use_mark_use（referrer=当前函数 id）；
    形参读 use_mark_param；$eq 折叠消费点登记
  - solidify（mount mnt_fix_*）：magic 固化点登记被固化实体
  - anon/lifecycle：合成函数入表建实体项 + 退化调用点 use_mark_use
  - 实体键 = 不动点 id（fixpoint 表查取；形参键 = 函数 id + 形参名，
    待解决问题 #1 形参名映射核实）
  - 白盒断言：代表性源码（手写调用/豁免面五类/comptime init 引用）
    的登记表状态断言（经 pipeline_onion_run 截断 run_upto("unused")
    前注入查询 seam）
  - 验收：登记表状态幂等（复跑一致）；全量零回归（unused 层此时
    只建表不动作）
- [x] **T2.3 unused 层实装（warning + discard + 级联）**
  - `src/sema/unused.c` 实装：finalize 可达闭包 → 死闭包按源码序
    报根（英文 warning：实体名 + 引导动作，样本见 delta-design
    §4.1）→ reachable 函数未读形参 warning + 体内首插
    `_ = <param>;`（复用 #368 丢弃绑定；合成函数 $ 前缀静默插不报；
    死函数形参不报不插）
  - discard 语句经既有丢弃检查通道局部交验（无「未使用表达式」
    二次诊断）
  - 白盒 golden 四面：警告面（未引用手写函数/全局 var 恰一条
    warning，退出码与产物不受影响）/ 级联面（A 仅被死 B 引用只报
    B；死互递归环报源码序首个）/ 豁免面（export/main/魔法链/
    装饰器/反射标记五类零 warning）/ discard 面（手写 warning+插
    入、合成静默、产物函数体首语句形态断言）
  - 带错免检断言：带 ERROR 的编译单元 warning 数为 0
  - 验收：四面 golden 绿；has_error 不计 WARNING（编译退出码 0，
    产物落盘）

## 3. T3 批——prune 层 + test 入口忽略 + 孤儿清扫（proposal M3）

- [x] **T3.1 test 块入口忽略前移**
  - `src/sema/pipeline.c` pipeline_onion_run 入口（program 校验后、
    pkg 构造前）：扫描顶层 STMT_TEST 丢弃（parser 外树期
    delete_node 安全；orchestrator 跨模块路由统一生效）；入口注释
    固化 test→export func 翻译契约（clux test 另立项）
  - `src/cbe/validate.c` cbe_entry_trip test 分支注释更新（语义已
    前移，保留为防御；行为零变化，#529 冻结白名单零触碰）
  - e2e 断言：含 test 块源码经 build 编译 → 仅被 test 引用的函数
    从 program_t/C 产物零残留（孤儿清扫）；多模块依赖场景回归
  - 语义/flowcheck 侧既有 STMT_TEST 分支不动（入口已剔除，分支
    变成不可达防御）
  - 验收：`git grep` prune/unused 实现无 STMT_TEST 特判；conformance
    零回归
- [x] **T3.2 prune 层实装（输出期剪枝）**
  - `src/sema/prune.c` 实装：读 use_query_reachable → 死实体从
    PROGRAM children 摘指针（**不调 delete_node**——随包 arena 批
    回收，delta-design §2.5 D5 硬规则）；类型声明（STMT_TYPE/ENUM/
    UNION/STRUCT/INTERFACE/CLASS）不剪；id 叶零改写；带错门
    identity 直通
  - 验收四面：未使用手写函数/全局 var 从 program_t 消失（下游
    exec/cbe 零残留断言）；已使用实体（含豁免面）产物逐字节不变；
    合成实体未被消费静默剪除；带 ERROR 编译单元产物不剪
  - pass_output 零改动断言（剪前剪后 output 层代码 diff 为零）
  - 验收：白盒 golden + e2e；层表 verify 行生效
- [x] **T3.3 全量归因收口**
  - conformance 语料逐例归因（诊断 golden 与产物断言的扰动面：
    未使用实体 warning 新增、产物剔除）
  - e2e 黑盒全量 + WSL ASAN 全量（剪枝摘指针路径零泄漏）+ 构建零
    警告 + clang-format
  - 验收：全量绿 + ASAN 零泄漏

## 4. T4 批——文档链与收口（proposal M4）

- [x] **T4.1 白皮书章节**：warning 诊断面（unused 警告语义 + 豁免面
  引导）+ 剪枝语义（unused 治理 + test 孤儿清扫 + 反射可达契约）
- [x] **T4.2 合并 delta-spec.md 到全量 SPEC.md**（§5.30 新增 +
  §5.10.1 规则 6 修订 + 6.10/6.7 + 术语四条 + 层表名同步）
- [x] **T4.3 合并 delta-design.md 到全量 DESIGN.md**（§4.13 新增 +
  §2.5.2 层表 22 层 + §2.5.5 pipe_ctx 字段行 + API 域）
- [x] **T4.4 收口提交推送**（逐个 sha push）+ 关闭 #536/#611

## 5. 验证

- [x] 每批收口：Windows 全量 ctest 绿 + 构建零警告 + clang-format
- [x] T3.3：conformance + e2e 黑盒 + WSL ASAN 零泄漏
- [x] 验收条件核对：delta-spec §5.30 每条规则的验收条件至少一个
  测试断言承载（规则 1 幂等 / 规则 2 零特判 grep / 规则 3 warning
  +不阻断 / 规则 4 discard 三态 / 规则 5 级联+环 / 规则 6 豁免五类
  / 规则 7 剪枝+逐字节不变+带错免剪 / 规则 8 孤儿清扫+零特判 /
  规则 9 API 契约入文档）

---

## 任务依赖关系

```text
T1.1 use_registry 基建 ──→ T1.2 挂载+渲染冒烟
        ↓
T2.1 unused 层骨架（层表+带错门）
        ↓
T2.2 登记点接线（七层 mark）──→ T2.3 unused 实装（warning/discard/级联）
        ↓                              ↓
T3.1 test 入口忽略 ──→ T3.2 prune 实装 ──→ T3.3 全量归因收口
                                              ↓
                                        T4 文档链 + 收口提交
```

## AI Agent 执行指引

1. **按顺序执行**：遵循上述依赖关系；T2.2 是最大接线面（七个层
   文件），逐层 mark 后立即跑白盒登记断言
2. **参考文档**：
   - 业务规则参考：`delta-spec.md`（§5.30 九条规则）
   - 技术设计参考：`delta-design.md`（D1-D10 决策 + 登记点清单 +
     算法步骤）
   - 全量规格参考：`codespec/specs/spec.md`；全量设计参考：
     `codespec/specs/design.md`
3. **代码规范**：遵循项目现有 C 风格（新代码报错/警告一律英文）；
   容器 key 由调用方提供；登记表不持有树所有权
4. **测试纪律**：先开发后分析失败用例——golden 表位/诊断断言扰动
   逐例归因，不拿存量用例当实现闸门
5. **提交粒度**：每批一提交（T1/T2/T3 可再按任务拆分），逐个 sha
   push
6. **回滚方案**：每批独立提交可单独 revert；unused/prune 层带错门
   identity 直通即天然关闭态——紧急回滚只需摘 g_pipeline 表条目

## 约束

- 任务粒度 0.5-2 天/项；T2.2 最大（可按层再拆半天粒度）
- 每个任务具体到文件级（上表已列）
- 明确任务依赖关系（上图）
- 每个任务有明确验收标准（上表「验收」行）
- 登记谓词 API 签名稳定是硬约束（#519 契约）——T1.1 定稿后不得
  再改签名，只可加新 API

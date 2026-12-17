# US202612170001-modules表会话级化 任务清单

> 本文档作为 AI Agent（CodeAgent / Cursor）的输入，拆解为可执行的开发任务。
> 每个任务应具体到文件/模块级别。
> 业务规则参考：delta-spec.md §5.26（五规则）+ §5.24/§5.20/§5.6 修订；
> 技术设计参考：delta-design.md §2（五决策）+ §6（风险缓解）；
> 验收纪律：每任务完成即「构建零警告 + 相关测试绿 + clang-format」，
> 收尾批全量 + WSL ASAN。

---

## T1 架构批（表级共享基建 + 注册前移）

- [x] T1.1 context owns_modules 字段 + dispose 分叉
  - 文件：`include/engine/context.h`（`bool owns_modules` 字段，创建恒
    true）、`src/engine/context.c`（`delete_clux_context` modules 销毁段
    按 `owns_modules` 分叉：true → 现行 `module_bucket_dispose` +
    `delete_rbtree`（context.c:360-361）；false → 只置 NULL）。
  - 依据：delta-design §2.1 / §4.2；spec §5.26 规则 3。
  - 验收：单 context 场景行为不变（存量用例零改动全绿）；DT：
    拥有者销毁释放恰一次（ASAN），共享者销毁后拥有者继续消费无 UAF。

- [x] T1.2 clux_context_share_modules API
  - 文件：`include/engine/context.h` + `src/engine/context.c`
    （`void clux_context_share_modules(clux_context_t *dst, const
    clux_context_t *src)`；置 `dst->modules = src->modules;
    dst->owns_modules = false`）。
  - 前置断言（违反 panic，英文）：dst 表空且 owns；src 为拥有者。
  - 依据：delta-design §4.1；spec §5.26 规则 1。
  - 验收：DT——share 后双方 `get_module` 返回同一指针；违反前置
    panic 用例（死亡测试）。

- [x] T1.3 orchestrate 注册前移（图构建后早期全量）
  - 文件：`src/module/orchestrate.c`（`module_orchestrate`：图构建
    成功后、拓扑序 pipeline 循环前，遍历全部模块节点调用
    `clux_context_create_module` 完成全量注册；拓扑序循环内改为
    「取既有 module + 内容填充」）。
  - 同 stem 撞名维持诊断拒绝（create_module NULL → context diags
    表 duplicate module name，通道与文案不变，时机前移）。
  - 依据：delta-design §2.2；spec §5.26 规则 2。
  - 验收：DT——图构建后任意模块名可 get_module 命中；撞名用例
    诊断形态不变。

- [x] T1.4 pipeline 兜底分支「先查后建」
  - 文件：`src/sema/pipeline.c`（兜底路径「sema->module 空仍创建」
    改为先查 modules 表命中即复用、miss 才 create——防预注册与兜底
    二次 create 撞名误判）。
  - 依据：delta-design §6 风险 3 缓解。
  - 验收：既有单模块直调用例零改动全绿（决策 3 兜底保留语义）。

- [x] T1.5 T1 批收口
  - 构建 + 全量测试绿 + clang-format；提交。

## T2 接线批（exec-1 共享 + 只读防护 + 断言）

- [x] T2.1 exec-1 创建点接共享表
  - 文件：`src/sema/semantic.c`（exec-1 创建点 `create_clux_context
    (channel)` 后追加 `clux_context_share_modules(exec1, ctx)`）。
  - 依据：delta-design §5.1 时序步骤 3；spec §5.26 规则 1。
  - 验收：exec-1 内 `A::b` 解析命中 engine 注册模块（DT）；消费链
    （expr.c）零改动（diff 证明）。

- [x] T2.2 create_module 只读防护 panic
  - 文件：`src/engine/context.c`（`clux_context_create_module` 入口
    `!self->owns_modules` → panic，英文语义化消息）。
  - 依据：delta-design §2.3；spec §5.26 规则 4。
  - 验收：死亡测试——共享 context 上 create_module panic；拥有者
    行为不变；消息断言含 read-only 语义。

- [x] T2.3 不变式断言 DT（exec-1 永不写模块面）
  - 文件：`tests/`（新增或扩展 context/module 相关测试）——
    (a) exec-1 全生命周期内 modules 表键集合前后快照不变；
    (b) exec-1 消费 `A::b` 后 module exports/scope 内容与 engine
    侧观察一致（写入只来自 engine 填充）；
    (c) exec-1 销毁（正常 + abort 双路径）后 engine 继续消费模块
    导出物无 UAF。
  - 依据：delta-design §2.4；spec §5.26 规则 5。
  - 验收：三断言全绿；T2.4 遗留的同 context「注册+消费」DT 单测
    保留为白盒回归。

- [x] T2.4 T2 批收口
  - 构建 + 全量测试绿 + clang-format；提交。

## T3 验收批（e2e 真值 + 全量 + ASAN）

- [ ] T3.1 e2e 真值用例：comptime var = shapes::scale(2)
  - 文件：`tests/`（e2e 黑盒，多模块工程 fixture：main.cx
    `import shapes from "./lib/shapes"` + `comptime var x =
    shapes::scale(2);`），断言编译期真实计算结果（值断言，非仅
    无诊断）。
  - 依据：delta-design §2.5；spec §5.24.1 规则 2 新验收条件。
  - 验收：e2e 用例绿；断言真实计算值。

- [ ] T3.2 全量回归
  - ctest 全量（基线 3471+）零回归；conformance 零 diff。
  - 失败用例逐例归因（更新断言或修真 bug），不整批跳过。

- [ ] T3.3 WSL ASAN 零泄漏
  - WSL 下 ASAN 全量（external_symbolizer_path=/usr/bin/addr2line，
    PASSED 为最后一行）；重点覆盖多模块 e2e + exec-1 双销毁路径。
  - 验收：零泄漏零越界；提交 + 推送（逐个 sha push）。

## T4 文档批（文档链同步 + 勾稽）

- [ ] T4.1 US202612160001 delta-design §7 开放项勾销
  - 文件：`codespec/changes/US202612160001-import多文件聚合/
    delta-design.md`（§7 最后一项勾选 + 指向本 story 收口注记）。

- [ ] T4.2 delta-spec 合并回全量 SPEC.md
  - 文件：`codespec/specs/spec.md`——新增 §5.26；替换 §5.24.1
    规则 2 / §5.20.1 规则 2 / §5.6 不变式条目；术语表补
    「会话级 modules 注册表」。

- [ ] T4.3 delta-design 合并回全量 DESIGN.md
  - 文件：`codespec/specs/design.md`——§4.4 补 owns_modules/
    share/分叉终态；§4.9 补注册前移与装配时序；§4.9.4 风险条目
    「exec-1 隔离 context 下跨模块 CTFE 消费」更新为已收口；
    T1.1 裁决①修订声明落终态注记。

- [ ] T4.4 白皮书 §8 同步
  - 文件：`docs/whitepaper*`（§8 模块章——modules 表会话级共享与
    exec-1 只读协议，一节增量）。

- [ ] T4.5 文档链勾稽 + 提交推送
  - 四文档（proposal/delta-spec/delta-design/tasks）验收项勾选；
    合并检查清单全勾；提交 + 逐个 sha push。

---

## 任务依赖关系

```text
T1.1 → T1.2 → T1.3 → T1.4 → T1.5
                                  ↓
                       T2.1 → T2.2 → T2.3 → T2.4
                                            ↓
                                 T3.1 → T3.2 → T3.3
                                                    ↓
                                       T4.1~T4.5（可并行小项）
```

## AI Agent 执行指引

1. **按顺序执行**：T1 架构批先行（T2 消费 T1 的 share API）。
2. **参考文档**：delta-spec.md 规则编号 / delta-design.md 决策编号
   已逐任务标注。
3. **代码规范**：新代码报错/打印一律英文（含 panic 消息）；全部堆
   内存经 allocator_t 通道；测试落盘用 CLUX_TEST_TMP_DIR。
4. **验收纪律**：先按设计实现（不拿存量用例当实现闸门），测试收口
   时逐例归因失败；重型验证（全量/ASAN）串行执行。
5. **提交粒度**：每任务批收口提交；推送逐个 sha（网关拦截批量推送）。

## 约束

- 任务粒度 0.5-2 小时级；每个任务具体到文件级。
- 推翻 T1.1 裁决①的授权与边界见 delta-design §0（仅 context.c 字段
  与 dispose 路径；key 协议/module 结构/API 签名不动）。
- 每任务完成标志：对应验收条件全数满足。

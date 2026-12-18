# US202612170004 任务清单

> 本文档作为 AI Agent（CodeAgent / Cursor）的输入，拆解为可执行的开发任务。
> 每个任务应具体到文件/模块级别。

---

## T1 铺平实现批（F-01/F-02）

- [x] T1.1 前置核实：comptime 值参数包 `...N: u64` cbe 零感知黑盒核实
  （预期仅固化断言零改动）；零包实参实例（`pack_count[]`）现状摸底。
  落点：conformance/06-generics.cx 黑盒 + 必要时补探针
- [x] T1.2 rest 形参铺平：sem inst_clone 形参表克隆分流 +
  `inst_flatten_rest_param` helper——rest 形参（EXPR_REST）命中
  owned_pack TUPLE 实参时展开为 N 个 `args$<i>: <元素类型>` 具体形参；
  未识别形态保持原样克隆（交通用克隆协议）。落点：src/sema/semantic.c
  （inst_clone L2032 / inst_param_subst L1940 区域）
- [x] T1.3 体内消费折叠：`#len(args)`→N 字面量、`args[<整型常量>]`→
  `args$i` 名叶（menv.flattened 铺平表判别）；inst_env_t 扩展
  flattened 瞬时表。落点：src/sema/semantic.c
- [x] T1.4 动态下标拒绝：check 通道按铺平表判别非常量下标，英文诊断
  `rest parameter '%s' requires a compile-time constant index`；
  铺平表在 check 侧的可见性承载按最小面实现。落点：src/sema/（check 通道）
- [x] T1.5 白盒单测：物化 golden 三面——铺平形参表/折叠体/拒绝诊断；
  非参数包物化零变动回归。落点：tests/（semantics 系）
- [ ] T1.6 批收口：构建零警告 + 全量绿（06-generics exec 探针不回归）+
  clang-format + tasks.md 勾选 + 提交

## T2 探针门禁收口批（F-03）

- [x] T2.1 kDeferredFaces 移除 06-generics 登记（预期 CBE OK 达成后
  同批收口）。落点：tests/test_cbe_conformance.cpp L40-49
- [x] T2.2 `CbeConformanceGate*` 探针全绿验证：06-generics.cx
  parse+pipeline 硬门禁 + cbe 段零 unexpected face
- [x] T2.3 e2e 黑盒用例：参数包泛型（`...Args` rest 形参 + `#len` 消费）
  build→cc→run，`run_stdout` 输出断言 + golden main.c/main.h。
  落点：e2e/cbe/（新用例目录）+ scripts/cbe_e2e.sh 既有协议复用
- [x] T2.4 批收口：build_smoke 双端验证 + 全量绿 + 提交

## T3 全量验证批

- [x] T3.1 全量回归：clux_test 全量 + conformance 探针全量 + build_smoke
- [x] T3.2 WSL ASAN：全量零失败零泄漏
- [x] T3.3 白名单不变式终验：validate.c `va_kind_allowed` 零 diff 确认

## T4 文档链批（F-04）

- [x] T4.1 白皮书 §6.4 增补铺平降级注记（实例化展开的 C 后端形态：
  N 铺平形参 + `#len`/常量下标折叠规则 + 动态下标拒绝）
- [x] T4.2 delta-spec 合并回全量 SPEC.md（§5.29 新增 + §5.4/§5.19.3 修订）
- [x] T4.3 delta-design 合并回全量 DESIGN.md（泛型物化章节铺平协议）
- [x] T4.4 收口提交推送（US202612170004 故事关闭 + #518 任务关闭）

---

## 任务依赖关系

```text
T1 铺平实现批（T1.1 前置核实 → T1.2 铺平 → T1.3 折叠 → T1.4 拒绝 → T1.5 单测 → T1.6 收口）
    ↓
T2 探针门禁收口批（06-generics CBE OK 依赖 T1 落地）
    ↓
T3 全量验证批
    ↓
T4 文档链批
```

## AI Agent 执行指引

1. **按顺序执行**：T1.1 未核实前不动 T1.2（设计批待解决问题先行裁定）
2. **参考文档**：
   - 业务规则参考：`delta-spec.md`（§5.29 七条规则）
   - 技术设计参考：`delta-design.md`（2.1-2.3 决策）
   - 规格依据：白皮书 §6.4「包在实例化时展开」
3. **代码规范**：新代码报错一律英文；合成名走 `$` 前缀三分法
4. **关键不变式**：validate.c 白名单零改动（T3.3 终验断言）；
   exec 探针零回归；未识别 rest 形态交通用克隆不静默改写
5. **提交粒度**：T1/T2/T3/T4 各一批，逐批提交（逐个推送）

## 约束

- 任务粒度：T1 为本 story 主实现批（约 1 天），T2-T4 各 0.5 天
- 每个任务具体到文件级（semantic.c / test_cbe_conformance.cpp / e2e/cbe）
- 验收标准见 delta-spec.md §5.29 验收条件逐条

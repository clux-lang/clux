# US202612170003 一致性验证报告

> 验证时间：2026-12-17
> 验证范围：proposal.md / delta-spec.md / delta-design.md / tasks.md 四层文档链
> 验证方式：AI 自主分析（对照 src/cbe、src/cmd、src/module 现状代码核验）

---

## 1. 验证概览

| 检查项 | 结果 | 说明 |
|--------|------|------|
| proposal → delta-spec 对应完整性 | ✅ 通过 | F-01~F-06 全部映射到 §5.28 八条规则，无遗漏功能点 |
| delta-spec → delta-design 对应完整性 | ✅ 通过 | 八条规则均有设计决策承载（§2.1-2.7） |
| delta-design → tasks 对应完整性 | ✅ 通过（修复后） | 七项决策均落批 T1-T4；T2.2b/T1.2/T4.3 三处缺口已当场补齐 |
| 业务规则 ↔ 技术实现一致性 | ✅ 通过（修复后） | 规则 4 库模式禁止项随 C API 导出缺口整体暂缓另立项（§3.5），bin 单模式闭环 |
| 验收标准覆盖度 | ✅ 通过 | 八条规则每条至少一个验收通道（白盒或冒烟） |
| 基线兼容性 | ✅ 通过 | --emit-c/orchestrate/cbe_emit_program 既有契约零变动或显式参数化兼容 |
| 可实施性 | ✅ 通过 | 批次依赖线性清晰（T1→T2→T3→T4）；验证方法明确（基线 3497 绿 + WSL ASAN） |

**总体结论：通过**——两个 Major 问题在验证过程中发现并当场修复；三个 Minor 配套缺口已同步补齐。文档链可进入实现批。

---

## 2. 文档链逐层核验

### 2.1 proposal.md → delta-spec.md

- F-01 嗅探 → 规则 1/8（候选序、全失败诊断、CC 不可执行不回退、MSVC 拒绝）✅
- F-01 选项组装 → 规则 2/3（致命项后置、CFLAGS 追加、两档位、禁 -Werror）✅
- F-02/F-03 → 规则 3/4（bin 模式、平台后缀；库模式禁跳板禁止项随 §3.5 暂缓裁决移出，恢复时闭环）✅
- F-04 多模块聚合 → 规则 5（orchestrate 闭包、cluxrt 单份、--emit-c 零变动）✅
- F-05 接线 → 规则 6 + REMOVED --keep-c ✅
- F-06 测试面 → 规则 7（快速失败/透传）+ tasks T3 冒烟门禁 ✅
- 非目标（MSVC/交叉编译/run/test/并行/lockfile）双侧一致 ✅

### 2.2 delta-spec.md → delta-design.md

- 规则 1/8 → §2.1/2.2（spawn 失败二分类 + `--version` 探测 + MSVC 两级判别）✅
- 规则 2/3 → §2.4（argv 顺序契约：致命项后置依赖后项覆盖前项）✅
- 规则 4 → §2.5（bin 链接分派 + 入口协议归一化 + 库模式暂缓段；staticlib 两阶段随暂缓裁决移出）✅
- 规则 5 → §2.3（cluxrt 落盘副本，覆盖写幂等单份）✅
- 规则 6/7 → §2.6（build_run 驱动序列 + spawn stderr 透传）✅
- 测试策略 → §2.7（白盒 + build_smoke.sh 双级）✅

### 2.3 与现状代码的实证核验（本轮验证关键动作）

| 核验点 | 证据 | 结论 |
|--------|------|------|
| `cmd_build` 默认路径 | src/cmd/build.c `cmd_not_implemented` | proposal §1.1 痛点陈述属实 |
| `cbe_emit_program` 签名 | src/cbe/cbe.c 四参 + ctx.entry_main=NULL 初始化 | §2.5 参数化方案的兼容层设计可行 |
| transform/printer 跳板落点 | transform.c:508 登记 entry_main；printer.c:1049 生成 cluxrt_entry | **原设计"依赖 cbe 既有行为不改"被证伪**（见 §3.1） |
| `<out>` 自包含布局 | §5.24 布局契约（src/ + runtime/） | §2.3 cluxrt 落盘副本方案与既有行为逐字对齐 |

---

## 3. 发现问题与修复记录

### 3.1 Major①（已修复）：库模式 main 跳板与规则 4 禁止项冲突

- **问题**：delta-design §2.5 原文"库模式依赖 cbe 既有渲染行为不改，clux 侧仅不额外构造跳板"。经代码实证：cbe 现状 transform.c:508 登记 `ctx->entry_main`、printer.c:1049 生成 `cluxrt_entry` 跳板——cdylib/staticlib 模式下跳板**仍会被 emit**，直接违反 delta-spec 规则 4 禁止项"不生成 main 跳板调用"。
- **修复**：§2.5 重写为 **cbe 入口参数化**——新增 `cbe_emit_program_entry(prog, out_dir, bool gen_entry, allocator, result)`，旧四参 `cbe_emit_program` 原样保留并委托 gen_entry=true（emit-c/bin 链路零感知）；库模式 gen_entry=false 时不登记 entry_main、不生成跳板、入口 main 按普通导出函数渲染。tasks.md 补 T2.2b 配套任务（含白盒断言：库模式产物无 cluxrt_entry、`--emit-c` golden 零 diff）。
- **状态**：✅ 已修复并回写设计 + 任务两层（后经 §3.5 裁决联动收窄：参数化 API 方案随库模式整体暂缓另立项，本 story 保留 gen_entry 恒 true 既有四参签名）。

### 3.2 Major②（已修复，用户裁决）：system() → spawn 双实现

- **问题**：初版 §2.1 采纳 system()。用户裁决（2026-12-17）："不应该使用 system，应该使用 exec（linux）、CreateProcess（windows）"。
- **论证**：两条 spec 级硬伤——①规则 1 要求"CC 不可执行"精确诊断不静默回退，system() 下"程序不存在"与"子进程报错"混在同一退出码不可辨；spawn 启动失败错误码（ENOENT/EACCES/ERROR_FILE_*）才是嗅探协议的判别信号。②探针 `--version` 版本噪声需选择性静默 stdout，system() 做不到（拼 `>NUL` 回到 shell 元字符问题）；spawn 经 file_actions/STARTF_USESTDHANDLES 单开关解决，编译期 stderr 照旧透传（规则 7 无损）。另：argv 直传让白盒单测直接断言向量、平台无关；cmd.exe 元字符解释整体消除；CERT MSC33-C。
- **修复**：§2.1 重写（posix_spawn+waitpid / CreateProcessW+GetExitCodeProcess 双实现 + 三方案对比表），§2.2/2.4/2.6/2.7、§5.1、风险表共 12 处联动修订；tasks.md T1.2-T1.5 同步；cmd.exe 引号规则经验记忆已加范围收缩注记（build/工具链侧新代码禁止引用，仅适用存量 system() 调用点）。
- **状态**：✅ 已修复，全文档链零 system() 残留（proposal L107 仅泛述"引号规则"，不需改）。

### 3.3 Minor（已同步修复）

1. **tasks T1.2 缺 MSVC 三元组子串判别**：design §2.2 有"②CC 值含 msvc 三元组子串"两级判别，tasks 原只写基名 → 已补齐对齐。
2. **tasks T4 缺 `<out>/obj/` 布局契约定夺动作**：design §7 待解决问题第 2 条未挂到任务 → 已补入 T4.3（建议补注记，§5.24 自然扩展）。
3. **proposal §3.3 破坏性变更表述**："低风险是"措辞不精确——实为"低风险，是"（保留原判读，不改正文，仅此处注记勘误）。

### 3.4 Major③（validation 定稿后追加，用户裁决）：main 入口协议归一化 + 全函数 env 首参 ABI

- **问题**（用户 2026-12-17 复审发现）：clux main 现状三处特例——cluxrt 无 env 通道（cluxrt.c:72 `cluxrt_entry(argc, argv)`）、跳板手工拼胖指针（printer.c:1038-1056）、`tr_entry_check` 特例签名门禁（transform.c:434-462）。main 是"无 env 的孤立入口"，未来调用栈/backtrace 等运行期特性线程贯穿时会被此特例挡路。
- **用户裁决**（AskUserQuestion 三问）：①env 落点=**全函数统一 env 首参**；②main 签名=**不设 cbe 预检门禁，由跳板固定调用形态天然拒绝**（签名不匹配 → C 编译器报错经规则 7 stderr 透传）；③归属=**并入本 story T2.2b**。
- **修复**：delta-design §2.5 追加"入口协议归一化"设计四条（cluxrt_env_t 不透明环境/全函数 env 首参/跳板按名代理零特例/cbe_emit_program 四参签名本 story 不参数化）+ 既有行为破坏面注记（C 产物 golden 属预期全量更新，e2e 脚本零改动）；§6 风险表追加 env ABI 渲染点遗漏行；tasks.md T2.2b 扩展为五步（①cluxrt env ②全函数首参 ③main 归一化删门禁 ④参数化暂缓注记 ⑤golden 全量更新+cfunc 豁免测试+门禁终验）。
- **状态**：✅ 已修复并回写设计 + 任务两层（后经 §3.5 裁决联动收窄：cfunc 豁免术语修正 + gen_entry 参数化随库模式另立项）。

### 3.5 Major④（validation 定稿后追加，用户裁决）：C API 导出系统缺口 → 库模式整体暂缓

- **问题**（用户 2026-12-17 复审发现，两点）：
  1. **术语纠正**：env ABI 豁免对象应为 **cfunc**（这一 C 函数边界），非泛指"FFI extern 豁免"——extern cfunc 声明是 C ABI 边界不注入 env；未来 cfunc 函数定义同属 C ABI 边界，同样豁免。
  2. **C API 导出系统缺口**：库模式（cdylib/staticlib）验收"产物可被第三方 C 程序链接消费"在现状语言能力下不成立——实证四项：cbe 现状拒绝 cfunc 函数定义（transform.c:88 `cbe_fail_unsupported(ctx, stmt, "cfunc function")`）；C 符号统一模块前缀（naming.c cbe_naming_module_symbol）无裸名导出通道（clux 名 ≠ 编译后名）；无符号冲突检查（exported_names 表仅名字去重）；无 extern "C" 类 C 链接规范关键字。
- **用户裁决**：cdylib/staticlib 库模式连同 `--mode` 选项、AR/llvm-ar/ar 嗅探、staticlib 两阶段归档（`<out>/obj/` + ar rcs）、`cbe_emit_program` gen_entry 参数化**整体移出本 story 另立项**；本 story 收窄为 bin 单模式（`--mode` 不注册，传入走 cmd 层未知选项既有报错）。
- **修复范围**（全文档链六文件）：proposal（F-01/F-03/F-06/已裁决明细 4/US-01/§2.3 暂缓条目/§3.1/§3.2/M1-M2）；delta-spec（规则 1 AR 句/规则 4 重写 + 暂缓依据与注记/mermaid/异常场景 4/§5.27 注记/术语）；delta-design（约 22 处：§1.1/§2.2 toolchain_t 去 ar_path/§2.5 库模式暂缓段 + 归一化四条 cfunc 豁免/§2.6 probe 签名/§4.1 build_mode_t 单枚举/§4.2/§5.1-5.2 mermaid/§6 风险表/§7 空置）；tasks（T1.1/T1.2/T1.3/T1.4/T1.5/T2.1/T2.2b 重构为四步/T2.3/T3.1/T4.3）；本报告 §4/§5。库模式 story 恢复前置=C API 导出系统四件套（cfunc 函数定义、裸名导出、符号冲突检查、extern "C" 类关键字）落地。
- **状态**：✅ 已修复并回写全文档链；`cbe_emit_program` 四参签名本 story 零改动（bin 模式入口恒生成）。

---

## 4. 残留风险与观察项（不阻塞实现批）

| 项 | 说明 | 处置 |
|----|------|------|
| Windows CRT 转义 join | argv→lpCommandLine 转义（尾反斜杠/引号）是 T1 最大技术风险 | design §6 首行已列缓解：spawn 层单点 + 白盒断言 |
| CFLAGS 带引号内嵌空格 | 首版简单空白拆分不支持 | 文档注记收窄 + fatal 后置保核心语义 |
| `--mode` 选项报错文案 | 随库模式暂缓另立项（本 story 不注册该选项） | cmd 层未知选项既有报错形态覆盖（delta-spec 异常场景 4） |
| 库模式恢复前置 | C API 导出系统四件套未落地（cfunc 定义/裸名导出/符号冲突检查/extern "C" 关键字） | 另立项；恢复时闭环规则 4 暂缓注记（不生成 main 跳板）+ gen_entry 参数化 |

---

## 5. 结论与下一步

**验证结论：通过**。四个文档逻辑一致、追溯完整、与现状代码实证相符；四个 Major 问题（库模式跳板、system() 机制、main 入口归一化 + env ABI、C API 导出缺口→库模式暂缓）均已在验证中当场修复并回写。story 范围终态：**bin 单模式 build 管线 + 入口协议归一化 + 全函数 env 首参 ABI（cfunc 豁免）**；cdylib/staticlib 库模式与 C API 导出系统另立项。

**下一步**：按 tasks.md 四批进入实现（T1 工具链层 → T2 驱动集成 → T3 冒烟门禁 → T4 文档链），每批一次提交、逐个推送。

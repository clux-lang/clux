# US202612170003 需求澄清

## 1. 背景与动机

### 1.1 现状痛点

- `clux build` 默认路径是 `cmd_not_implemented`（src/cmd/build.c:221）——今日只有
  `--emit-c` 能走到 C 产物落盘，从 .cx 到二进制产物的最后一公里（编译器调用、
  选项组装、链接）完全依赖手工：cbe_e2e.sh 五步门禁（emit→golden→cc→链接→运行）
  是这条管线的 shell 原型，技术风险已探明，但用户侧没有产品化入口。
- `--emit-c` 链路是**单文件**的（build.c emit_c 直跑 parser→pipeline，不走
  orchestrate 模块图）——含 import 的源无法一次编译，与 e2e 05-ffi-printf 已
  验证的多模块形态脱节。
- 编译器选择/选项全部硬编码在 e2e 脚本里（CC=clang 手工注入），无环境变量
  约定（CC/CFLAGS），无编译模式（可执行/动态库/静态库）支持。

### 1.2 业务驱动

- **打通端到端**：`clux build main.cx` 一条命令从 clux 源到可运行的二进制产物，
  clux 成为可独立分发/部署的语言工具链，而非"生成 C 请自行编译"的半成品。
- **test story 的基础设施**（用户裁决，2026-12-17）：test 命令管线大体仿照
  build 管线完成——test 块在纯 sema 层退化为函数 + 合成入口逐个调用，退化后
  产物就是普通 .cx，走既有 build 管线**零改动**。build 管线分阶段
  （emit→compile→link）设计，test story 直接复用，只剩 sema 增量。
- e2e 门禁已证明全链路可行（US202612170002 T3 收口），现在是内化时机的成熟点。

## 2. 变更内容

### 2.1 功能清单

| 功能ID | 功能名称 | 优先级 | 说明 |
|--------|----------|--------|------|
| F-01 | 编译工具链嗅探 | P0 | CC 环境变量 > clang > gcc > cc 顺序嗅探 C 编译器；全部嗅探失败明确英文报错并列出已尝试项；AR/llvm-ar/ar 归档工具嗅探随 staticlib 库模式一并暂缓另立项（2026-12-17 裁决） |
| F-02 | 编译选项组装 | P0 | 致命项强制追加不可覆盖：-std=c11、-I<out>（cluxrt include）；CFLAGS 环境变量尊重并追加（优化/-g 等可自定义）；档位：默认 debug（-g -O0 -Wall -Wextra，不带 -Werror），--release 切 -O2 |
| F-03 | 编译模式 | P0 | bin（默认且唯一，可执行），产物 <stem>（Windows 自动 .exe）；cdylib/staticlib 库模式与 `--mode` 选项整体暂缓另立项（2026-12-17 裁决：前置缺口=C API 导出系统——cfunc 函数定义、裸名导出、符号冲突检查、extern "C" 类关键字均未支持） |
| F-04 | 多模块聚合 build | P0 | build 走 orchestrate 模块图：入口 .cx 的 import 闭包全部 emit 到同一 <out>（<out>/src/*.c|.h 同构布局）后一起编译链接——与 e2e 05-ffi-printf 门禁形态对齐 |
| F-05 | build 子命令接线 | P0 | 默认路径替换 not_implemented；--output 为目录（默认 ./out）承载 C 产物与最终二进制产物；C 中间产物默认保留（keep-c flag 冗余收口——删除并 grep 确认零消费者）；cluxrt 严格链接（runtime/cluxrt.{c,h} 或落盘副本）；cbe 诊断透传（含 known deferred face 报错文本不变） |
| F-06 | 测试面 | P0 | build 冒烟用例：bin 模式产物可运行退出码 0；嗅探失败/CFLAGS 覆盖致命项诊断用例；e2e 门禁（cbe_e2e.sh 五步独立管线）保持不动，build 另加冒烟门禁（bin 运行验收；库第三方链接消费验收随库模式暂缓另立项） |

> **优先级定义**
> - P0：MVP必须，没有此功能产品无法上线

**已裁决事项明细（2026-12-17 用户裁决，proposal 阶段收口）**：

1. **多模块**：build 首版即支持 import 多模块聚合（走 orchestrate 模块图），
   与 e2e 05-ffi-printf 形态对齐，不做单文件缩水版
2. **警告档位**：日常宽松 + 档位 flag——默认 debug（-g -O0 -Wall -Wextra，
   **不带 -Werror**），--release 切 -O2；-Werror 零警告标准归 e2e 门禁，不进
   build 默认值
3. **产物约定**：--output 为目录（默认 ./out）；产物 exe=<stem>（Windows
   .exe）；C 中间产物默认保留同目录，--keep-c 变为冗余 flag 删除
4. **库模式暂缓**（2026-12-17 用户裁决）：cdylib/staticlib 库模式连同
   `--mode` 选项、AR 嗅探整体移出本 story 另立项——前置缺口=C API 导出
   系统四件套：cfunc 函数定义（cbe 现状 transform.c:88 拒绝）、裸名导出
   （clux 名与编译后名一致；现状 C 符号统一模块前缀）、符号冲突检查
   （exported_names 表仅名字去重）、extern "C" 类 C 链接关键字

### 2.2 用户故事

**US-01**：作为 clux 语言用户，我希望 `clux build main.cx` 一条命令把入口源文件
（含其 import 闭包）编译为可执行文件，以便不需要了解 C 后端细节、不手工组装
cc 命令即可获得可部署的二进制产物。

**验收标准**：
- [ ] `clux build main.cx` 在含 import 的多模块源上产出可运行 exe，退出码 0
- [ ] `--release` 产出 release 档优化产物（cdylib/staticlib 库模式验收随
      暂缓另立项，见 §2.3）
- [ ] CC/CFLAGS 环境变量被尊重；致命项（-std=c11、cluxrt include）不可覆盖
- [ ] 嗅探失败、编译失败（透传编译器 stderr）、cbe 诊断均快速失败且有明确
      英文报错
- [ ] e2e 门禁（cbe_e2e.sh）零改动零回归

**US-02**：作为后续 test story 的开发者，我希望 build 管线内部按
emit→compile→link 三阶段分层（可编程复用，而非一坨过程式脚本），以便 test
命令（sema 层 test 块退化 + 合成入口）产出普通 .cx 后直接复用 build 管线，
test story 只剩 sema 增量。

**验收标准**：
- [ ] build 实现按工具链层（嗅探/选项/执行）与驱动层（build 命令）分离，
      子命令各一文件
- [ ] 不为 test 预留任何专属通道/hook（纯 sema 退化设计定案，见 §3.4）

### 2.3 不在范围内

- **run 语义**：build 到二进制产物为止；产物自动运行、run_exit/run_stdout
  比对归后续 run/test 命令
- **cdylib/staticlib 库模式与 C API 导出系统**（2026-12-17 用户裁决，暂缓
  另立项）：前置缺口实证四项——cfunc 函数定义（cbe 现状 transform.c:88
  拒绝）、裸名导出（clux 名与编译后名一致；现状 C 符号统一模块前缀）、
  符号冲突检查（exported_names 表仅名字去重）、extern "C" 类 C 链接关键字；
  `--mode` 选项与 AR/llvm-ar/ar 嗅探随库模式一并暂缓
- **MSVC/clang-cl 支持**：另一套 flag 体系（/W4、/DLL），另立项；首版嗅探到
  MSVC 风格编译器时报 `not supported` 引导诊断（而非误用 GCC flag）
- **目标三元组/交叉编译**：--target 缓议另立项
- **test 命令**：本 story 不实现；也不为 test 在 build 管线预留 hook
  （2026-12-17 裁决：test 在纯 sema 层退化，退化产物走 build 零改动）
- **lockfile**：--locked 既有占位 flag 原样保留，不消费不删
- **cbe 缓议失败面**（#518 模板 / #519 metadata）：build 侧只透传 cbe 白名单
  诊断，不做兜底改写
- **并行编译（编译器 jobserver/-j）**：首版串行调用编译器（单次调用全部
  翻译单元），并行化缓议

## 3. 影响分析

### 3.1 受影响的规格

| 规格章节 | 变更类型 | 说明 |
|----------|----------|------|
| spec.md §5.28（新增） | 新增 | build 命令与端到端编译管线：工具链嗅探规则/选项组装协议/bin 产物约定（cdylib/staticlib 随 C API 导出系统暂缓另立项）/多模块聚合/诊断通道 |
| spec.md §5.27 规则 7 | 修改（注记） | 多模块 e2e 门禁补注记：独立 shell 管线地位不变，build 命令冒烟为并行补充通道 |
| spec.md §5.16/§5.25 | 不变 | emit-c 选项语义（--emit-c/--output）行为不变，build 在其上叠加编译段 |

### 3.2 受影响的设计

| 设计章节 | 变更类型 | 说明 |
|----------|----------|------|
| design.md §4.11（新增） | 新增 | build 驱动设计：toolchain 嗅探层/选项组装/bin 链接分派（库模式分派随暂缓另立项）/子进程执行协议（含 Windows 路径与引号规则）/入口协议归一化与 env ABI/与 orchestrate+cbe_emit_program 的衔接 |
| cbe 产物布局 | 不变 | <out>/src/*.c|.h + <out>/runtime/cluxrt.{c,h} 自包含布局沿用，build 在其上编译链接 |
| src/cmd/ | 新增+修改 | build.c 默认路径实装；新增 toolchain/build 驱动实现文件（子命令/层次各一文件，架构分离惯例） |

### 3.3 破坏性变更

- **是否有破坏性变更**：低风险是
- **影响范围**：
  1. `clux build` 默认路径从 `cmd_not_implemented` 变为实装（原即不可用，无
     存量消费者，非破坏）
  2. `--keep-c` flag 删除（C 中间产物默认保留后语义反转冗余）——需 grep
     脚本/测试/文档确认零消费者后删除；若有消费者改为保留 flag 不消费
  3. `--output` 在 build 默认路径下语义 = 目录（与 --emit-c 一致，无歧义）
- **迁移方案**：无需迁移；keep-c 删除属未消费 flag 清理

### 3.4 依赖关系

- **orchestrate 模块图**（US202612160001 已交付）：build 多模块聚合的模块
  发现与顺序编排——接入点为 build 命令驱动层，聚合链本身零改动
- **cbe_emit_program**（M3-2 已交付）：C 产物落盘布局与 cluxrt 复制契约
- **cluxrt include 契约**（US202612170002 T3.3 固化）：生成产物零标准库 IO 头
  ——build 编译选项只需 -std=c11 + -I<out>，隔离不变式延续
- **test story 设计决议**（2026-12-17 用户裁决，已存 memory）：test 在纯 sema
  层退化（test 块→函数 + 合成入口），退化产物走 build 管线零改动——**本 story
  的 build 分层设计不得引入 test 专属通道**

## 4. DFX约束

### 4.1 性能

| 约束项 | 指标 | 优先级 |
|--------|------|--------|
| 嗅探开销 | 编译器探测（--version 类探测调用）每命令至多一次/工具 | P1 |
| 编译阶段 | 首版串行单次编译器调用（全部翻译单元一批），并行化缓议 | P1（缓议项） |

### 4.2 可靠性

| 约束项 | 要求 | 优先级 |
|--------|------|--------|
| 嗅探失败 | 明确英文报错列出全部已尝试候选（如 `no C compiler found: tried clang, gcc, cc (set CC to override)`） | P0 |
| 编译失败 | 编译器 stderr 原样透传 + clux 侧一行定位（哪个翻译单元/链接阶段失败），退出码非 0 | P0 |
| 中间态 | 编译失败时 <out> 保留已完成产物（不清理），便于诊断重跑 | P1 |
| 快速失败 | cbe/sema 诊断存在时绝不进入编译调用（沿 emit_c 既有先例） | P0 |

## 5. 里程碑

| 里程碑 | 交付内容 | 完成标志 |
|--------|----------|----------|
| M1 | 编译工具链层：嗅探（CC>clang>gcc>cc）+ 选项组装（致命项/CFLAGS/档位）+ bin 链接分派 + 入口协议归一化与 env 首参 ABI + 子进程执行协议 | 单文件源 `clux build` 产出 bin 可执行产物；嗅探/编译失败诊断用例绿 |
| M2 | build 驱动层多模块聚合：orchestrate 接入 + import 闭包全量 emit→编译→链接 + 产物/C 中间产物约定 + keep-c 收口 + 冒烟门禁（bin 运行） | e2e 05-ffi-printf 同形态源一键 build 通过；既有 e2e 门禁零回归 |
| M3 | 文档链：spec.md §5.28 + §5.27 注记；design.md §4.11；白皮书相应章节；SDD 合并收口 | 全量测试绿 + WSL ASAN + clang-format + 提交推送 |

## 约束

- cbe 缓议失败面（#518/#519）门禁行为不变；known deferred face 报错文本
  build 侧零改写只透传
- e2e 门禁（scripts/cbe_e2e.sh）保持独立 shell 管线零改动——golden diff 防回归
  闸门不依赖被测物
- 新代码报错文案英文；遵循项目架构分离惯例（驱动层/工具链层各一文件）
- 提交身份 aserjoker；每里程碑批一次提交逐个推送

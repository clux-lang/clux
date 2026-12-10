# US202612100001-cbackend输出 需求澄清

## 1. 背景与动机

### 1.1 现状痛点

- clux 目前只有 tree-walking 解释执行（exec），无编译产物；`clux build` 仅有
  `--emit-ast`（parser→JSON）通道，`--emit-c` / `--keep-c` / `--output` 选项已
  注册占位但未实装
- sema 十九层洋葱管线收口（US202612090001）后，`sema_emit` 产出干净的固化树
  program_t（id 叶消解、合成名自持、模块单树挂载合并）——编译后端的输入端已
  就绪，缺的只是后端本体
- 语言要走向实用必须有原生编译通道；C 后端是最低成本路径：C 语法树几乎是
  CLUX AST 的子集，sema 出口树又已完成全部退化（defer→func、闭包退化、
  RAII 展开、方法全局化），剩余形态距 C 仅一步之遥

### 1.2 业务驱动

- **编译执行**：产物为 C 源码，经系统 cc 编译为原生二进制，摆脱解释执行性能
  与分发形态限制
- **生态借力**：C 后端天然对接 C 工具链（调试器、打包、交叉编译、FFI 无缝）
- **验证闭环**：conformance 语料可通过"生成 C → cc 编译 → 运行"通道做第二重
  语义验证，与 exec 解释执行互为印证

## 2. 变更内容

### 2.1 功能清单

| 功能ID | 功能名称 | 优先级 | 说明 |
|--------|----------|--------|------|
| F-01 | 转写层（clux AST→C AST） | P0 | sema 产物 program_t 转写为 C 语义 AST（CLUX AST 子集表示）；全量覆盖 sema 出口构造（?T/slice/tag union 等复合类型一并给出 C 表示）；函数名转写携带模块前缀（program 新增模块 id 锚定短 hash）；可见性映射——export 对象在 .h 声明并外部链接，非 export 对象仅存 .c 并转写为 C static；导出传递性——export class 的子类型与方法/属性继承导出属性一并导出 |
| F-02 | 缺失 C 节点补齐 | P0 | 调研并新增 CLUX AST 未覆盖的个别 C 节点（预计：cast 表达式、前置声明等），遵守 AST 节点落地五层清单纪律 |
| F-03 | C 打印器（C AST→C 源码） | P0 | C AST 序列化为 C11 文本：缩进布局、运算符优先级加括号、C 前置声明序（定义先于使用） |
| F-04 | cluxrt 运行时最小支撑 | P0 | 固定随附的 runtime/cluxrt.c：C main 入口（argc/argv 包装转写为 clux []str 后调用模块前缀的 clux main）、panic/assert 通道、复合类型辅助（slice 越界/optional 判别等由设计定夺） |
| F-05 | build --emit-c 端到端聚合 | P0 | build 命令聚合 parser→sema→cbe→落盘；产物布局为输出目录分层——生成代码置 <out>/src/（与 clux 源码项目同构，当前单文件 = src/<name>.c + src/<name>.h；export 在 .h 声明、非导出仅存 .c）+ cluxrt（cluxrt.c + cluxrt.h）复制进 <out>/runtime/；--emit-c 为开关、输出目录统一走 --output（选项从 STRING 改 FLAG；语义为目录，缺省 ./out）；<out>/deps/ 为未来三方件预留；暂不直接产出二进制 |

### 2.2 用户故事

**目标用户**：clux 语言使用者（编译执行）、语言设计者（双通道语义印证）

**US-01**：作为 clux 用户，我希望 `clux build foo.cx --emit-c --output out/`
在输出目录产出可独立编译的分层 C 源码产物（out/src/foo.c + out/src/foo.h +
out/runtime/cluxrt.c + out/runtime/cluxrt.h），以便用系统 cc 工具链得到原生二进制。

**验收标准**：
- [ ] 生成 C 严格 C11，MSVC/GCC/Clang 均可编译（不含编译器扩展）
- [ ] clux 标准入口签名 `func main(args: []str): i32`，且必须 export
- [ ] C main 函数由 cluxrt 提供：argc/argv 包装转写为 clux 的 []str 后调用模块前缀的 clux main（返回值与退出码语义一致）
- [ ] 函数名转写携带模块前缀（program 新增模块 id 锚定短 hash），clux main 不直接映射 C main
- [ ] 产物布局分层：生成代码置 <out>/src/，与 clux 源码项目同构（当前单文件 = src/<name>.c + src/<name>.h）；cluxrt（cluxrt.c + cluxrt.h）复制进 <out>/runtime/；`--output` 指定输出目录（不存在则创建），未指定时默认 ./out
- [ ] export 对象在 .h 中声明（外部链接），非导出对象仅存 .c（static，文件外禁止访问）
- [ ] 全量 sema 出口构造可转写（不支持的构造为转写层显式错误，非静默劣化）
- [ ] 可见性映射：export 函数外部链接；非 export 函数转写为 C static（文件外禁止访问）；未引用的非导出函数是代码错误，经 C 编译告警暴露（cbe 不剪枝不标记，使用分析后续前移 sema）
- [ ] 导出传递性：export class 的子类型与方法/属性随 class 导出一并导出（.h 中声明）
- [ ] `test "name" {}` 块首版跳过不生成代码
- [ ] 模块级 var 产出 C 静态初始化器（无 init 包装函数）；初始化器无法 C 静态表达 = sema 校验缺陷，cbe 显式报错

**US-02**：作为语言设计者，我希望 conformance 语料走"→C→编译→运行"通道，
以便与 exec 解释执行互相验证语义。

**验收标准**：
- [ ] conformance 语料除 test 块外可全部转写为可编译 C
- [ ] 全量 gtest 绿 + 生成 C 编译零警告（-Wall -Wextra 基准）

### 2.3 不在范围内

- 直接产出二进制（cc 调用与链接管线）：首版只产出 C 文本
- test 块 runner 生成：test 块首版跳过
- C 之外的其它后端
- 生成 C 的格式化美观工具级打磨（可读即可，clang-format 可后处理）

## 3. 影响分析

### 3.1 受影响的规格

| 规格章节 | 变更类型 | 说明 |
|----------|----------|------|
| 全量 SPEC 新增章节（后端） | 新增 | cbe 模块行为规格：转写层规则、C AST 形态约束、打印规则、cluxrt 接口契约 |
| 5.18 洋葱管线（输出期边界） | 修改 | output 层产物 program_t 的下游消费者从 exec 扩为 exec + cbe；program_t 新增模块 id 锚定短 hash 字段（供 cbe 生成模块前缀函数名）；sema 层表语义不变 |
| CLI 规格（build 命令） | 修改 | --emit-c 选项 STRING→FLAG；--output 语义扩展为输出目录（缺省 ./out） |

### 3.2 受影响的设计

| 设计章节 | 变更类型 | 说明 |
|----------|----------|------|
| 全量 DESIGN 新增章节（cbe 架构） | 新增 | src/cbe 独立模块架构：转写层 + C 打印器两段式；C AST 用 CLUX AST 子集表示 |
| parser node 体系 | 新增 | 缺失 C 节点补充（cast 表达式等，五层清单落地） |
| runtime/cluxrt.c | 新增 | 运行时最小支撑：C main 入口（argc/argv→[]str 包装）+ panic/assert/复合类型辅助，与生成 .c 的接口契约 |
| program_t 结构（sema 产物） | 修改 | 新增模块 id 锚定短 hash 字段，供转写层生成模块前缀函数名（sema 对外 API 不变） |

### 3.3 破坏性变更

- **是否有破坏性变更**：否
- **影响范围**：`--emit-c` 选项从 STRING（带值）改为 FLAG（开关）——选项
  注册于 build/run 两命令，当前无实装行为，无存量用户影响
- **迁移方案**：不适用（占位选项直接生效）

### 3.4 依赖关系

- sema 洋葱管线产物 program_t（US202612090001 已收口）：cbe 唯一输入
- unparse 序列化基建：C 打印器复用其基建模式（kind 分派、缩进、优先级）
- AST 节点体系扩展通道（五层清单先例）

## 4. DFX约束（本次新增）

### 4.1 性能

| 约束项 | 指标 | 优先级 |
|--------|------|--------|
| 单文件转写耗时 | 与 sema 同数量级（O(树大小)） | P1 |
| 生成 C 编译产物质量 | 无刻意劣化（如逐表达式拆临时变量泛滥） | P2 |

### 4.2 可靠性

| 约束项 | 要求 | 优先级 |
|--------|------|--------|
| 转写失败快速失败 | 不支持的构造显式报错，禁止静默产出错误 C | P0 |
| 生成 C 可编译性 | conformance 语料 100% 可编译（-Wall -Wextra 零警告） | P0 |
| 语义保持 | 双通道（exec/编译运行）对 conformance 断言结果一致 | P0 |

## 5. 里程碑

| 里程碑 | 交付内容 | 完成标志 |
|--------|----------|----------|
| M1 | 转写层骨架 + 缺失节点调研补齐 + C 打印器 trivial 子集 | 标量/控制流/函数语料 →C 可编译运行 |
| M2 | 全量构造覆盖 + cluxrt（含 C main 入口/argc/argv 包装）+ 模块前缀命名 + 模块级 var 静态初始化器 | conformance 全语料（除 test 块）双通道一致 |
| M3 | build --emit-c 端到端聚合 + 文档同步 | clux build foo.cx --emit-c --output out/ 全链可用 |

## 约束

- 生成 C 严格 C11；C AST 为 CLUX AST 子集表示（node_t 树），不引入独立 C AST 数据结构
- src/cbe 独立模块，不进 sema 洋葱层表；sema 对外 API（sema_create/walk/has_error/emit/destroy）不变
- 产物布局分层：生成代码置 <out>/src/，与 clux 源码项目同构（当前单文件 = src/<name>.c + src/<name>.h；export 对象在 .h 声明，非导出对象仅存 .c）；cluxrt.c + cluxrt.h 复制进 <out>/runtime/；<out>/deps/ 为未来三方件预留（本 US 不创建）；test 块首版跳过
- C main 入口由 cluxrt 提供：argc/argv 包装转写为 []str 后调用模块前缀的 clux main；clux 标准入口签名 `func main(args: []str): i32` 且必须 export；clux 函数名转写携带模块前缀（模块 id 短 hash 锚定，不直接映射 C 函数名）
- 可见性映射先行：export 对象外部链接（.h 声明）、非 export 对象转写为 C static（文件外禁止访问）；export class 的子类型与方法/属性继承导出属性一并导出（导出传递性）——模块机制完整落地前以 export 标注驱动，不依赖模块系统其余部分
- 转写层全量覆盖 sema 出口构造；不支持的构造显式报错非静默劣化

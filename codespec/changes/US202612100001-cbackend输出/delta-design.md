# US202612100001 增量设计（C 后端输出 cbe）

> 本文档描述对 DESIGN.md 的增量变更。基于已定稿的 proposal.md 与
> delta-spec.md（§5.19 / §6.9），给出 cbe 模块的技术方案。
> 完成后需合并到全量 DESIGN.md 中。

---

## 1. 设计背景

### 1.1 目标

- 新增独立模块 `src/cbe`：将 sema 洋葱管线输出期产物 program_t 转写为
  严格 C11 分层产物（生成代码 `<out>/src/<name>.c` + `<name>.h` +
  cluxrt 复制进 `<out>/runtime/`）
- 双段流水线：转写层（program_t → C AST）+ C 打印器（C AST → C11 文本）
- conformance 语料（除 test 块）可全部转写、`-std=c11 -Wall -Wextra`
  零警告编译、运行语义与 exec 通道一致

### 1.2 约束

- C AST 用 CLUX AST 子集表示（node_t 树），**不引入独立 C AST 数据结构**；
  缺失的 C 节点按既有 AST 节点落地五层清单纪律补齐
- cbe 不进 sema 洋葱层表；sema 对外 API（sema_create/walk/has_error/emit/
  destroy）不变；program_t 既有字段与下游消费协议不变
- 依赖方向遵守全量设计 §3.1.2：sema → cbe；core 头不反向依赖 parser
- 生成 C 严格 C11，不含编译器扩展

### 1.3 非目标

- 不直接产出二进制（cc 调用与链接管线后续另行立项）
- 不生成 test 块 runner（test 块首版跳过）
- 不做生成 C 的工具级格式化打磨（clang-format 可后处理）

---

## 2. 设计决策

### 决策 D1：模块拆分与两段式架构

**背景**：cbe 职责为转写 + 打印两段，且需独立于 sema 洋葱管线。

**方案对比**：

| 方案 | 说明 | 取舍 |
|------|------|------|
| A. 单文件 cbe.c | 全部逻辑一个文件 | 转写/打印/命名职责混合，违背模块按职责拆分文件惯例，弃 |
| B. 两段式四文件（采纳） | cbe.h/cbe.c 入口 + transform.c 转写 + printer.c 打印 + naming.c 命名 | 职责单一，与 sema/exec 拆分惯例一致 |
| C. 独立 C AST 数据结构 | 自建 C 节点体系 | 违背"C AST 为 CLUX AST 子集表示"约束，重复五层清单成本，弃 |

**理由**：naming 单独成文件是因为模块前缀 + `$` 消解 + 合法 C 标识符
映射是转写与打印共用的纯函数集；transform/printer 分离沿用 unparse
"kind 分派 + 缩进 + 优先级"基建模式但不共享可变状态。

**结构**：

```
src/cbe/
├── cbe.h        # 对外 API（cmd/build 消费）
├── cbe.c        # 入口 cbe_emit_program：编排 transform→printer→落盘
├── cbe_internal.h  # 内部共享：cbe_ctx_t、命名查询、错误通道
├── naming.c     # 模块前缀 + $ mangling + 合法 C 标识符消解
├── transform.c  # program_t → C AST（kind 分派，按构造族拆函数）
└── printer.c    # C AST → C11 文本（缩进/优先级加括号/前置声明序）
runtime/
├── cluxrt.c     # 固定随附运行时（手写，非生成）
└── cluxrt.h     # 接口契约头（运行时与生成代码间防漂移）
```

构建集成：`src/cbe` 新目录进 CMake 收集范围（新增源文件须 touch
CMakeLists.txt 触发 GLOB/aux_source_directory 重扫，禁根目录 `cmake .`）。

### 决策 D2：C AST 形态——CLUX node_t 子集 + 缺失节点补齐

**背景**：sema 出口树已完成 defer→func、闭包退化、RAII 展开、方法全局化
等退化，剩余形态距 C 仅一步之遥；但 C 仍有少数构造在 CLUX AST 中无对应。

**方案**：C AST 复用 node_t；转写层把 program_t 的语义树改写为"C 方言
子集"——仅使用 node_t 中可映射到 C 的 kind 集合，未覆盖 kind 即显式报错。

**缺失节点调研清单**（✅ 2026-12-10 M1-1 全量核对定稿：**结论为零新增**）：

| 初始清单项 | 调研结论 | 证据 |
|------------|----------|------|
| cast 表达式（EXPR_CAST） | **无需新增**：`as` 已由 CLUX_NODE_EXPR_BINARY 承载（as/is 同优先级层，SYMBOL="as"、RIGHT=类型），transform 特判 binary-as → C cast `(T)(expr)` | src/parser/expression.c as_is 层（`as_is_operators`） |
| 前置声明（CForwardDecl） | **不进 parser，由 printer 合成**：`.h` 函数原型/`typedef struct X X;` 是产物侧结构，与语义树无关（最小改动原则定夺） | — |

其余 C 构造逐项核对（均直用既有 kind，禁止新增）：

| C 构造需求 | 承载 kind | 说明 |
|------------|-----------|------|
| 类型表达式 `[N]T`/`*T`/`[]T`/`?T`/`const`/`volatile` | EXPR_BINARY 前缀形态 | SYMBOL 区间文本判别（unparse.c 同一判据），LEFT 缺失即前缀 |
| C 初始化列表 | EXPR_CONSTRUCT | 出口树具名化形态 `.{...}` 已实证（test_output golden） |
| 成员访问 `a.b` | EXPR_BINARY（SYMBOL="."） | 同 binary 三形态 |
| 函数调用/取地址/解引用 | EXPR_CALL / EXPR_BINARY（`&`/`*` 前缀） | — |
| 结构化 for | STMT_FOR（INIT/COND/UPDATE 三独立槽） | foreach 出口已脱糖为索引 for（N1），不产逗号表达式 |
| ++/--、逗号表达式、sizeof/alignof | 出口树不存在 | comptime 折叠为字面量；循环增量按 `i = i + 1` 文本打印 |
| defer/闭包捕获 | 出口树已退化 | S1-S9 脱糖前移（defer→func 对象、闭包退化） |
| switch/union/enum/bitfield | STMT_SWITCH / EXPR_UNION / EXPR_ENUM_DECL / EXPR_BITFIELD_DECL | 既有 kind 直用 |

> 五层清单（node 类型→节点文件→解析函数→双路径分派→测试三件套）本 US
> 全程不触发——M1-2 任务收窄为形态对照表的测试固化（transform 对 binary-as
> 与类型前缀形态的识别用例），无 parser 改动。
>
> **基线突破注记（M2-7b 批 31，2026-12-12）**：零新增节点基线被有意突破
> 一次——新增 `CLUX_NODE_EXPR_PTR_MEMBER` 专用节点承载指针接收者成员访问
> 的 `->` 渲染判别（旧协议为 binary TYPE 槽 `$ptr` 合成叶，批 24 引入、
> 批 28 扩展，现退役）。该 kind 复用 binary 四槽布局（LEFT/SYMBOL/RIGHT/
> TYPE，SYMBOL 恒 "."），parser 永不产出（产出点三处：mount.c 指针接收者
> 判定点的节点替换、closure_env_member、raii_member_access）；五层清单
> 仍不触发 parser 半边。TYPE 槽协议对该 kind 弃用（恒 NULL）；`$ptr`
> 其余用途（?T 尾星零开销判别、take_sugar 块回填）不受影响。

### 决策 D3：命名协议——模块前缀 + `$` 消解

**背景**：C 全局命名空间平坦，clux 多模块同名符号会冲突；CLUX 合成名含
`$`（§6.1 合成空间），C 标识符禁 `$`。

**方案**：

1. **模块前缀**：`<module_id_hash>_<name>`。module_id_hash 为模块名/路径
   锚定的短 hash（FNV-1a 类，定长十六进制，如 `m3f9a2c1_`），
   program_t 携带（见 §3 数据模型变更）。同模块重跑幂等：hash 输入仅为
   模块 id 与固定盐，不含时间/路径随机量。
2. **`$` 消解**：合成名中 `$` 映射为 `_`，消解后若与用户名冲突则追加
   短 hash 后缀消歧（naming.c 内部维护本翻译单元消解表）。
3. **clux 特权符号**：`main` 转写为模块前缀名（如 `m3f9a2c1_main`），
   禁止直接映射 C main；`main` 的 C 定义仅 cluxrt.c 一处。

### 决策 D4：复合类型的 C 表示

| clux 类型 | C 表示 | 说明 |
|-----------|--------|------|
| `i8/u8/.../i64/u64` | `int8_t/uint8_t/...` | `<stdint.h>` |
| `f32/f64` | `float/double` | |
| `bool` | `bool` | `<stdbool.h>` |
| `str` | `const char*` | **零长约定**：指向 intern 字符串表，NUL 结尾；不可变 |
| `[]T` / slice | `struct { E* ptr; size_t len; }` 胖指针（E=T 的元素 C 型；const 语义随元素型：`[]const i32`→`const int32_t*`，`[]i32`→`int32_t*`） | 越界检查经 cluxrt 辅助函数；**D4 修订（M2-7b 批 32，2026-12-12）**：去掉 ptr 的统一 `const`（原 `const T*` 使 `&ptr[...]` 触发 discards-qualifiers） |
| `?T` / optional | `struct { T val; bool has; }`（T 为非指针）/ 指针 NULL 判别（T 为指针，**零开销表示**） | 判别通道由 transform 静态选定 |
| tag union | `struct { tag_t tag; union { ... } as; }` | 变体成员按 tag 命名 |
| struct/class | `struct <mangled>` | 字段平铺；方法已全局化，不进结构 |
| `*T` | `T*` | |

> 具体形态在 M2 实施时以 conformance 语料驱动定稿；表为初始契约，与
> delta-spec 规则 1"全量覆盖 + 显式报错"配合——尚未覆盖的构造报
> "构造 X 尚不支持 C 后端输出"（含构造名与源位置）。

### 决策 D5：可见性映射与导出传递性

- export 函数/类型/变量 → `.h` 声明 + 外部链接；实现体只在 `.c`
- 非 export → 仅存 `.c`，转写为 C `static`；**不剪枝不标记**——未引用的
  非导出函数是代码缺陷信号，经 C 编译 `-Wunused-function` 告警暴露为
  构建失败；使用分析后续在 sema 落地后前移为编译期诊断
- **批 32 裁决注记（2026-12-12，"不剪枝不标记"分治细化）**：未使用
  代码治理移到 sema 侧，cbe 不做发射期死代码剥离——(a) 非 export 且
  无人引用的裸函数 = sema 编译错误拒绝；(b) class 未使用成员函数 =
  sema 擦除；(c) unused-parameter 也由 sema 拒绝，未使用变量/参数用
  `_ = xxx;` 丢弃语法（复用既有丢弃绑定通道的声明位扩展）。调查实证：
  约 95% 的探针警告（128 条）是编译器合成物孤儿（class 四钩子/魔法
  方法/N5 `_dispose_<T>`/defer 闭包/挂载单例 `_m`），根因 #529 test 块
  擦除只删消费点不删定义——sema 拒绝打不中合成物，合成物须擦除趟
  扩展或发射侧可达性跟随消亡。全部缺失，挂起立项（见 tasks.md
  M2-3 注记）；过渡期探针豁免 `-Wno-unused-function
  -Wno-unused-variable` 两个 flag，`-Wunused-parameter` 已由 cbe 侧
  过渡通道（`pr_unused_params_reset` 发射 `(void)p;`）清零，立项
  收口后恢复严格零警告并届时删除该过渡通道
- export class 的子类型与方法/属性继承导出属性一并进 `.h`（导出传递性）
- 跨文件引用非导出符号 → C 编译报未声明，禁止通过

### 决策 D6：入口协议与 cluxrt 契约

- clux 标准入口签名 `func main(args: []str): i32`，必须 export；
  无 main 或未 export → `build --emit-c` 显式报错
- `runtime/cluxrt.c` 提供 C main：

```c
int main(int argc, char** argv) {
    // argc/argv 包装为 clux []str 胖指针（argv 字符串直接零长借用）
    // 调用 <module_id_hash>_main(args)，返回值透传为进程退出码
}
```

- cluxrt 其余最小面：panic/assert 通道（语义化消息 + 非零退出码）、
  slice 越界检查辅助（确定性失败非 UB）、optional 判别辅助；
  具体函数签名在 M2 与 transform 对齐定稿，接口契约以 cluxrt.h 随附

### 决策 D7：模块级 var——C 静态初始化器（无 init 包装函数）

- 模块级 var 直接转写为 `.c` 顶层 **C 静态初始化器**定义，
  零运行期初始化代码；含依赖链（a 引用 b）时 C 编译器保证静态初始化序
- 初始化器无法 C 静态表达 = sema"模块级 var 初始化器编译期可知性校验
  （C 规范）"漏放（上游缺陷），cbe 显式报错（指明 var 名与源位置）
- **禁止生成模块级 init 包装函数**

### 决策 D8：CLI 聚合——build `--emit-c` FLAG + `--output` 输出目录（分层布局）

- `--emit-c` 从 STRING 改 FLAG（开关，无值）；`--output` 指定**输出目录**，
  目录不存在则创建，未指定时默认 `./out`；产物按层置于其下：

```text
out/
├── src/         # 生成代码，与 clux 源码项目同构（当前单文件 = src/foo.c + src/foo.h）
├── runtime/     # cluxrt.c + cluxrt.h，由源码树 runtime/ 复制
└── deps/        # （未来）三方件；本 US 仅预留命名，不创建目录
```

- **防撞车**：生成代码与 cluxrt 分层放置，用户模块命名 cluxrt 不再与
  运行时撞车；cluxrt.c 配 cluxrt.h，接口契约显式化（漂移编译期暴露）
- **include 锚点**：include 以输出目录根为锚——生成代码
  `#include "runtime/cluxrt.h"`，编译加 `-I<out>`：
  `cc -std=c11 -Iout out/src/*.c out/runtime/cluxrt.c -o app`
- build 聚合链：parser→sema→emit→cbe→落盘；sema 有错快速失败不进 cbe
- run 子命令 `--emit-c`/`--keep-c` 占位选项行为与 build 对齐（not-implemented
  维持，实装归后续）

---

## 3. 数据模型变更

### ADDED：program_t 模块 id 短 hash

| 变更 | 内容 |
|------|------|
| 新增字段 | `module_id_hash`（模块 id 锚定短 hash，定长十六进制字符串） |
| 访问器对 | `program_set_module_hash(prog, const char* hash)` / `program_get_module_hash(prog)`——沿用 program.h 既有访问器对模式 |
| 赋值时机 | sema 创建 program_t 时锚定（输出期，与 set_module_name 同批次）；sema 对外 API 不变 |
| 消费方 | 仅 cbe（模块前缀命名输入，§5.19.1 规则 2）；exec/compiler/VM 不感知 |

既有字段、纯克隆协议（§5.10.1 规则 6）与下游消费协议均不变。

### MODIFIED：无

---

## 4. 接口设计变更

### ADDED：cbe 对外 API（src/cbe/cbe.h）

```c
// 转写 + 打印 + 落盘一体化入口；失败返回 false 且 errors 非空
// output_dir 为输出目录（不存在则创建），产物分层置于其下：
//   <out>/src/<name>.c + <name>.h（生成代码）
//   <out>/runtime/cluxrt.c + cluxrt.h（由源码树 runtime/ 复制）
bool cbe_emit_program(const program_t* prog, const char* output_dir,
                      cbe_result_t* result);
// result：生成物路径、错误向量（构造名+源位置+消息）
```

- cmd/build 唯一消费者；错误诊断走 build 既有错误通道输出
- cbe 不分配 program_t、不修改 program_t（const 输入）

### ADDED：cluxrt 接口契约（runtime/cluxrt.c + cluxrt.h）

| 函数族 | 契约 |
|--------|------|
| `main` | C main 唯一定义点；argc/argv→[]str 包装、调用 `<prefix>_main`、退出码透传 |
| panic/assert | 语义化消息 + `stderr` + 非零码退出；`_Noreturn` |
| slice 辅助 | 越界访问确定性失败（panic 通道），非 UB |
| optional 辅助 | 判别/解包；空解包走 panic 通道 |

### MODIFIED：cmd/build 选项

- `--emit-c`：STRING → FLAG；`--output` 语义扩展为**输出目录**
  （分层布局：生成代码落 `<out>/src/`、cluxrt.c/.h 复制落 `<out>/runtime/`；
  不存在则创建，缺省 `./out`）

---

## 5. 流程设计

```mermaid
flowchart TD
    A[CLI: clux build foo.cx --emit-c --output out/] --> B[parser]
    B --> C[sema 洋葱管线 19 层]
    C -->|sema_has_error| X[快速失败]
    C -->|program_t 含模块 id 短 hash| D[cbe_transform]
    D -->|naming: 模块前缀 + $ 消解| E[C AST node_t 子集]
    E -->|不支持的构造| Y[显式报错: 构造名+源位置]
    E --> F[cbe_printer]
    F --> G[out/src/foo.c + out/src/foo.h]
    G --> H[复制 cluxrt.c/.h → out/runtime/]
    H --> I[输出目录分层自包含 完成]
```

转写内部分派：transform.c 按 kind 行分派（沿用 kind 分派表惯例）；
`.h` 内容 = export 对象声明集（含导出传递性）；`.c` 内容 = 全部实现体 +
非导出对象 static 定义 + 模块级 var 静态初始化器。

---

## 6. 风险与缓解

| 风险 | 影响 | 缓解 |
|------|------|------|
| sema 出口构造覆盖遗漏 | 产出错误 C 或漏转写 | 全量覆盖断言 + 未覆盖 kind 显式报错；conformance 全语料双通道比对；unparse 类 fallback 掩盖 bug 的前车之鉴——禁止兜底原文输出 |
| `$` 消解后与用户名碰撞 | 链接错符号 | naming.c 消解表 + 碰撞追加短 hash；测试断言消解幂等 |
| C 静态初始化器与 clux 语义不等价 | 静默语义漂移 | sema 编译期可知性校验为闸门；不等价即 cbe 报错；conformance 模块级 var 用例含依赖链 a 引用 b |
| cluxrt 接口与生成物漂移 | 编译失败 | cluxrt.h 随附契约；M2 conformance 编译期即暴露 |
| MSVC/GCC/Clang 方言差异 | 部分平台编译失败 | 严格 C11 + stdint/stdbool；CI 约定编译器集 `-std=c11 -Wall -Wextra` |
| 生成 C 警告（未用参数/有符号比较等） | -Wextra 告警即失败 | printer 输出即达零警告；conformance 语料为验收基准 |

---

## 7. 待解决问题

| # | 问题 | 归属 |
|---|------|------|
| 1 | 缺失 C 节点全量清单核对（cast 之外是否还有） | ✅ 已定稿（2026-12-10 M1-1）：零新增，见 §D2 调研清单——cast 由 binary-as 承载，类型前缀复用 EXPR_BINARY，详见回填表 |
| 2 | ?T 指针类型零开销表示 vs 统一 struct 表示的选定规则 | M2 复合类型落地定稿 |
| 3 | cluxrt 辅助函数精确签名 | M2 与 transform 对齐 |
| 4 | 前置声明由 parser 节点承担还是打印器合成 | ✅ 已定夺（2026-12-10 M1-1）：printer 合成，不进 parser（产物侧结构，最小改动原则） |
| 5 | run 子命令 `--emit-c`/`--keep-c` 实装形态 | 后续版本 |

---

## 8. 合并检查清单

- [ ] ADDED §2 D1-D8 决策并入全量 DESIGN 对应章节（cbe 架构新增章节）
- [ ] ADDED §3 program_t 短 hash 字段并入 §3.2 核心数据结构表
- [ ] ADDED §4 接口契约（cbe.h/cluxrt）并入接口设计章节
- [ ] MODIFIED cmd/build 选项变更（--emit-c FLAG + --output 输出目录语义）并入 CLI 章节
- [ ] §1.2 模块清单新增 src/cbe 行（§3.1.2 依赖方向已由 delta-spec 同步）
- [ ] mermaid 图表可正常渲染
- [ ] M3 文档同步阶段覆盖白皮书 08-modules.md 入口签名章节
      （`func main(): i32` → `func main(args: []str): i32`）

## 约束

- 每条设计决策可追溯到 delta-spec 业务规则（§5.19.1 规则 1-7）
- 不破坏 onion 管线：cbe 零侵入 sema，仅消费 program_t const 引用
- 测试纪律遵循既有约定：EXPECT_STREC 精断、CLUX_TEST_TMP_DIR、
  WSL ASAN addr2line、每批全量绿

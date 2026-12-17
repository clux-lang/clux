# US202612170003 Design 增量设计

> 本文档描述对 DESIGN.md 的增量变更。
> 完成后需合并到全量 DESIGN.md 中（新增 §4.11）。

---

## 1. 设计背景

### 1.1 设计目标

将 e2e 门禁已验证的 "emit→cc→链接→运行" shell 原型（scripts/cbe_e2e.sh
五步门禁）内化为 `clux build` 产品路径：多模块聚合 emit（orchestrate 模块
图）→ 工具链嗅探（CC/AR 环境变量 + PATH 候选）→ 选项组装（致命项后置 +
CFLAGS 追加 + 档位）→ bin 编译链接 → 产物落 `<out>`（cdylib/staticlib
库模式整体暂缓另立项——2026-12-17 用户裁决，C API 导出系统缺口前置，
见 §2.5）。全程快速失败：sema 诊断绝不进编译调用，子进程 stderr 原样
透传。

**设计分解场景**：技术方案已在 proposal/delta-spec 明确（§5.28 八条规则），
本文聚焦实现细节——嗅探协议、命令组装、子进程执行、文件布局、测试基建。

### 1.2 设计约束

1. `--emit-c` 既有语义零变动（单文件链路不动，build 是其上叠加）。
2. e2e 门禁（scripts/cbe_e2e.sh）零改动——build 冒烟门禁是并行补充通道。
3. 诊断全英文；cbe deferred face 报错文本零改写只透传。
4. 新代码报错/打印一律英文（2026-12-10 裁决）。
5. 架构分离惯例：子命令各一文件，读写分拆（src/cmd 现有 8 文件布局延续）。
6. 与 src/module/build.c 同名文件注意命名区隔。

### 1.3 非目标

- MSVC 支持（显式拒绝，另立项）
- 交叉编译/目标三元组选择
- `clux run`/`clux test` 语义（test 纯 sema 退化方案已另行存档，build
  不为 test 预留任何 hook）
- 并行编译（翻译单元串行编译即可）
- lockfile / #518 / #519

---

## 2. 设计决策

### 2.1 子进程执行机制：自建 spawn 双实现（posix_spawn / CreateProcessW）

**决策**：子进程（嗅探探测、编译、归档）统一走自建轻量 spawn 抽象层
——POSIX 侧 `posix_spawn` + `waitpid`，Windows 侧 `CreateProcessW` +
`GetExitCodeProcess`。**禁止 `system()`**（修订：2026-12-17 用户裁决）。

**背景**：build 管线子进程调用是一次性、串行的，但 spec 规则 1 要求
"CC 指向不可执行路径"给出精确诊断且不静默回退——这需要把**启动失败**
（程序不存在/权限拒绝）与**子进程运行失败**（编译器自报错误）两类失败
区分开；system() 经 shell 把两者混在同一个退出码里，做不到。

**方案对比**：

| 方案 | 优点 | 缺点 |
|------|------|------|
| posix_spawn/CreateProcessW 双实现（采纳） | argv 数组直传零 shell——引号问题收敛为 Windows 侧单个 CRT 转义 join 函数；启动失败错误码（ENOENT/EACCES / ERROR_FILE_*）与退出码两类失败可辨，即规则 1 的判别信号；file_actions/STARTUPINFO 可把探针 stdout 重定向到空设备；不重定向时子进程默认继承 stderr，规则 7 透传语义保持 | 双平台分支约 150 行胶水 |
| system() | 一行调用 | ①经 shell（cmd.exe/`/bin/sh`）——空格路径/元字符引号地狱（本仓踩坑存档：整条命令需额外包一对引号）；②"不可执行"与"运行失败"不可区分，破坏规则 1 精确诊断；③无法选择性静默探针的 `--version` stdout（拼 `>NUL` 又回到 shell 元字符）；④CERT MSC33-C 明确不建议 |
| popen 捕获 | 可编程处理输出 | 捕获即不透传，违反规则 7 的原样透传要求；仍经 shell |

**理由**：
- 嗅探协议依赖失败分类：spawn 启动失败 = "候选不可执行"信号（CC 显式
  值不回退的判别基础）；非零退出码 = 候选存在但异常。system() 下两者
  同形，规则 1 验收条件"`CC` 指向的路径不可执行 → 同上诊断形态（不静默
  回退）"无从实现精确化。
- 探针 `--version` 的版本文本噪声经 spawn 层重定向到空设备（POSIX
  dup2 `/dev/null`；Windows `STARTF_USESTDHANDLES` + `NUL` 句柄），
  不污染用户终端；编译期 stderr 不重定向原样透传——两类语义一个开关
  （`silence_stdout`）。
- 命令组装从"命令字符串"改为 **argv 向量**：内部表示平台无关，白盒
  单测直接断言 argv 逐项与顺序；Windows 的 CRT 参数转义（反斜杠/引号
  规则拼装 lpCommandLine）收敛到 spawn 层单点 join 函数。
- 顺带消除 cmd.exe 元字符解释风险（`&`/`|`/`^` 等在 argv 直传下是
  普通字符）。

**平台实现要点**（spawn 层内 ifdef 分叉，层外零感知）：
- POSIX：`posix_spawn` + `waitpid` 取 `WEXITSTATUS`；`file_actions`
  按需 dup2 空设备到 stdout。
- Windows：argv 按 CRT 规则转义拼 `lpCommandLine` → `CreateProcessW` +
  `GetExitCodeProcess`；`STARTUPINFO` 按需设 `hStdOutput` 为 `NUL`；
  探测候选含路径分隔符时直接 CreateProcess 该路径，失败错误码即
  "不可执行"信号。
- 产物命名（组装层，与 spawn 无关）：`bin` → `<stem>.exe`（posix
  `<stem>`）。cdylib/staticlib 产物命名随库模式一并暂缓（§2.5）。

### 2.2 工具链嗅探层：名字判别先行 + `--version` 探测

**决策**：嗅探顺序 CC 环境变量（若设置且可用）＞ clang ＞ gcc ＞ cc
（AR/llvm-ar/ar 归档工具嗅探随库模式一并暂缓，§2.5）。候选可用性探测 =
实际运行 `<候选> --version`
（经 spawn 启动成功且退出码 0 判可用；**启动失败 = "不可执行"**——
ENOENT/EACCES/ERROR_FILE_* 错误码即规则 1"CC 不静默回退"的判别信号；
探针 stdout 重定向空设备防版本文本噪声）；MSVC 判别在探测**之前**按
名字短路。

**方案对比**：

| 方案 | 优点 | 缺点 |
|------|------|------|
| `--version` 实跑探测（采纳） | 跨平台统一（Windows access(X_OK) 不可靠）；顺带验证可执行 | 每候选一次子进程往返（候选≤3，可接受） |
| access/X_OK 检查 | 零子进程 | Windows 下 X_OK 语义近似无效；探测不到"存在但坏"的编译器 |
| which/where 命令解析 | 直观 | 再引一层子进程 + 输出解析，复杂度更高 |

**理由**：
- `--version` 是 clang/gcc/cc/ar 的公共子命令，e2e shell 原型已隐式验证
  该调用形态。
- CC 显式设置但探测失败 → 直接按规则 1 报错（`no C compiler found:
  tried <CC路径> (set CC to another compiler)`形态），**不静默回退**到
  PATH 嗅探——显式意图优先。
- MSVC 短路判别两级：① 候选基名（basename 去后缀）为 `cl`/`clang-cl`
  → 拒绝；② CC 值含 `msvc` 三元组子串或基名命中 → 同一拒绝诊断
  `MSVC-style compilers are not supported yet`。PATH 嗅探候选
  （clang/gcc/cc）基名固定，永不命中 MSVC 分支。

**嗅探结果结构体**（toolchain.h）：

```c
typedef struct {
  char *cc_path;   /* 拷贝自环境变量或候选名（PATH 解析交给 system 语义） */
  bool  is_windows; /* #if defined(_WIN32) 注入，控制产物后缀（.exe）与 CRT 转义路径 */
} toolchain_t;
```

注：候选名（如 `clang`）不预先解析为绝对路径——PATH 查找交给各平台
spawn 的原生语义（posix_spawn 默认按 PATH 搜索可执行文件；
CreateProcessW 应用名传 NULL 时按标准搜索序含 PATH），与用户终端
行为一致；`CC` 值含路径分隔符时按原样传入 spawn（启动失败错误码即
"不可执行"，形成"不静默回退"闭环）。

### 2.3 cluxrt 单份形态：`<out>/runtime/` 落盘副本

**决策**：多模块聚合 emit 时，cluxrt 以 `cbe_emit_program` 落盘的
`<out>/runtime/cluxrt.{c,h}` 副本参与编译链接；不直引源码树
`runtime/cluxrt.c`。

**理由**：
- `cbe_emit_program` 既有行为即产出自包含目录（`<out>/src/*.c|.h` +
  `<out>/runtime/cluxrt.{c,h}`，§5.24 布局契约）——每次调用都写
  runtime 副本，多模块循环调用天然幂等（同内容覆盖写），单份语义由
  "循环 N 次 + 覆盖写"构造保证，零新代码。
- 与 e2e 门禁五步管线形态逐字对齐（门禁同样编译 `<out>/runtime/
  cluxrt.c`），内化零语义偏移。
- 源码树直引方案要求 build 感知 clux 安装布局的 runtime 位置（源码树/
  安装树二态），引入布局耦合，收益仅省一次覆盖写——不值。

**编译输入集合**：`<out>/src/*.c`（全部模块翻译单元，逐个显式列出，
不用通配符——与 e2e 门禁同形态，命令可预测）+ `<out>/runtime/cluxrt.c`。

### 2.4 选项组装：致命项后置覆盖策略

**决策**：argv 顺序固定为——`<cc> [模式前置项] [档位项] <CFLAGS
拆分项> <致命项> <-o 目标> <输入集合>`。致命项（`-std=c11`、
`-I<out>`）固定置于 CFLAGS 之后，依赖 GCC/Clang"后项覆盖前项"语义
构造不可覆盖性。

**理由**：
- `-std=c99` 在前、`-std=c11` 在后 → C11 生效，满足规则 2 的
  `CFLAGS="-std=c99"` 验收条件，且零解析——不需要理解/过滤 CFLAGS
  内容，纯顺序构造。
- CFLAGS 拆分：按空白拆分为多 flag 追加（`strtok` 语义，连续空白视一
  个分隔符），不引 shell 级引号解析——文档注记 CFLAGS 不支持内嵌空格
  的带引号参数（首版收窄，与 e2e 原型一致）。
- 模式前置项：bin 无前置项（cdylib `-shared -fPIC` 等库模式项随库模式
  暂缓，§2.5）。
- 档位项：debug → `-g -O0 -Wall -Wextra`；release → `-O2 -Wall
  -Wextra`。**永远不含 `-Werror`**（规则 3 禁止项）。
- `-I<out>`：cluxrt.h 位于 `<out>/runtime/`，`<out>/src/*.c` 以
  `#include "../runtime/cluxrt.h"` 相对引用（既有契约），`-I<out>`
  为防御性兜底 + 与 e2e 门禁命令形态对齐。

### 2.5 bin 链接分派 + 入口协议归一化

**决策**：bin 单命令直出（编译+链接一体，编译器自行驱动链接）——与
e2e 原型一致，最短路径。

**库模式暂缓（2026-12-17 用户裁决）**：cdylib/staticlib 连同 `--mode`
flag、AR 嗅探、staticlib 两阶段归档（`.o` 落 `<out>/obj/` + `ar rcs`）
整体移出本 story，另立项。前置缺口=C API 导出系统，实证四项：
- cbe 现状拒绝 cfunc 函数定义（transform.c:88 `cbe_fail_unsupported(
  ctx, stmt, "cfunc function")`）——clux 侧无法定义 C 兼容函数体；
- C 符号统一模块前缀（naming.c cbe_naming_module_symbol），无裸名
  导出通道——clux 名 ≠ 编译后名，第三方 C 程序无法按名链接；
- 无符号冲突检查（exported_names 表仅做名字去重，无 C 符号层冲突
  判定）；
- 无 extern "C" 类 C 链接规范关键字语法。
即原规则 4 库模式验收"产物可被第三方 C 程序链接消费"在现状语言能力
下不构成真正 C API。库模式 story 须先落地 C API 导出系统四件套——
cfunc 函数定义、裸名导出（clux 名与编译后名一致）、符号冲突检查、
extern "C" 类关键字——再恢复 `cbe_emit_program_entry(prog, out_dir,
bool gen_entry, ...)` 入口参数化（gen_entry=false：transform 不登记
entry_main、printer 不生成跳板、main 按普通导出函数渲染，闭环原
规则 4 禁止项"库模式不生成 main 跳板"）。
- **入口协议归一化 + 全函数 env 首参 ABI（2026-12-17 用户裁决，并入
  T2.2b）**：main 现状是三处特例——cluxrt 无 env 通道（cluxrt.c:72
  `cluxrt_entry(argc, argv)`）、跳板手工拼 `clux_slice_str` 胖指针
  （printer.c:1038-1056）、`tr_entry_check` 特例签名门禁
  （transform.c:434-462 强制 `(args: []str) -> i32` + export）。
  归一化设计四条：
  1. **cluxrt 拥有 env**：`cluxrt_env_t` 不透明运行期环境（struct 定义
     私有于 cluxrt.c，cluxrt.h 仅前向声明 + `cluxrt_env_create/destroy/
     argc/argv` 访问器）；cluxrt 的 C main 创建 env → `int32_t
     cluxrt_entry(cluxrt_env_t *env)` → destroy，返回值透传退出码。
     env 现阶段载荷即 argc/argv；调用栈/backtrace 等未来运行期特性
     挂 env 扩展，入口 ABI 不再变。
  2. **全函数 env 首参**：cbe 生成的所有函数（普通函数/方法/提升函数）
     C 签名首参统一 `cluxrt_env_t *env`，调用点逐层透传；闭包退化函数
     的 captured `$env` 顺移第二参；**cfunc 豁免**——extern cfunc 声明
     是 C ABI 边界不注入 env（现行 cfunc 仅有 extern 声明形态；未来
     cfunc 函数定义同属 C ABI 边界，同样豁免）（2026-12-17 用户纠正：
     豁免对象是 cfunc 这一 C 函数边界，非泛指 FFI）。渲染面：
     pr_signature 全签名、全部 call 渲染点、函数值挂载 callee、
     闭包 invoke 链。
  3. **main 按普通导出函数渲染，零特例**：`tr_entry_check` 特例门禁
     删除——入口唯一感知点是**名字**：存在名为 main 的 export 函数时，
     跳板以**固定调用形态** `return
     <prefix>_main(env, args);` 按名代理（args 经 env 访问器构造）。
     签名不合法的 main（形参/返回不匹配）由该固定调用形态**天然拒绝**
     ——C 编译器实参/返回不匹配报错经规则 7 stderr 透传面向用户，
     不做 cbe 侧预检。
  4. `cbe_emit_program` 四参签名本 story 不参数化——bin 单模式下入口
     恒生成，零 API 破坏；gen_entry=false 参数化随库模式 story 恢复
     （见本节库模式暂缓段）。
  - **既有行为破坏面注记**：`--emit-c` 的 clux 级语义零变动（选项
    行为/诊断/落盘布局），但生成 C 产物全量携带 env 首参——白盒
    golden 与 e2e 门禁 golden 属**预期全量更新**（cbe_e2e.sh 脚本本身
    零改动，golden 文件随本批同步）。

### 2.6 文件布局与接口边界

**决策**：`src/cmd/build.c` 保留（flag 解析 + emit_c 既有路径 + build
管线驱动编排），新增 `src/cmd/toolchain.{c,h}` 承载工具链层全量逻辑。
不建 src/toolchain/ 新目录。

**方案对比**：

| 方案 | 优点 | 缺点 |
|------|------|------|
| src/cmd/toolchain.{c,h}（采纳） | 与 cmd 层既有文件平铺布局一致；internal 头不外泄 | 无 |
| src/toolchain/ 新目录 | 层级隔离 | 单文件对建一个目录，过度分层；CMake GLOB 无必要变更 |
| 并入 build.c 单文件 | 零新文件 | 嗅探+组装+执行+归档近 400 行，违反架构分离惯例 |

**分层职责**：

```c
/* toolchain.h —— 工具链层：与 CLI flag 解析彻底解耦 */

/* 嗅探：规则 1/8 全量逻辑。成功填 *tc，失败填 *err_msg（英文诊断，
   调用方负责打印与释放语义见头注释）。MSVC 命中 → 同一失败通道。 */
bool toolchain_probe(allocator_t *a, toolchain_t *tc,
                     char **err_msg);

/* 命令组装纯函数——白盒单测主靶点（不执行子进程）。产出 argv向量
   （char* 借用元素），内部表示平台无关、不拼命令字符串。 */
void toolchain_build_compile_cmd(const toolchain_t *tc,
                                 const build_compile_cfg_t *cfg,
                                 vec_t *argv /* 出参，借用 */);

/* 执行：spawn 双实现（posix_spawn/CreateProcessW，§2.1）+ 失败诊断
   组装（阶段名+翻译单元）。启动失败与子进程非零退出两类失败分别
   报错；silence_stdout=true 时探针 stdout 重定向空设备（编译期
   false，stderr 恒透传）。 */
bool toolchain_spawn(const toolchain_t *tc, vec_t *argv /* 借用 */,
                     bool silence_stdout, const char *stage_desc,
                     char **err_msg);
```

`build.c` 侧驱动序列（build_run 管线，cmd_build 默认路径替换
cmd_not_implemented）：

1. `module_orchestrate(allocator, context, entry_path, &programs)` 失败
   → 透传 context 既有诊断，返回非 0（规则 5 缺失/循环四类透传）
2. 逐 program `cbe_emit_program(prog, out_dir, allocator, &result)` 到
   同一 `<out>`——诊断存在则全量打印后返回（规则 7）；stem 收集
3. `toolchain_probe`（AR 嗅探随库模式暂缓）
4. bin 单命令编译链接 `toolchain_build_compile_cmd` +
   `toolchain_spawn`
5. 成功：打印产物路径，退出码 0

`--output` 目录按需创建沿用 `cbe_emit_program` 既有行为（mkdir 递归，
失败英文诊断）。

### 2.7 测试基建：白盒纯函数单测 + build 冒烟门禁

**决策**：两级测试。①toolchain 层白盒单测——命令组装/嗅探顺序/MSVC
拒绝/诊断文案全部为纯函数或注入式探测，不实际调用编译器；②冒烟门禁
（新增 scripts/build_smoke.sh）——真实 `clux build` bin 模式 + 产物
运行验收（cdylib/staticlib 第三方链接消费验收随库模式暂缓另立项）。

**理由**：
- 嗅探/组装逻辑的核心风险在**命令形态与顺序**，纯函数断言（argv 向量
  逐项断言+位置关系，平台无关）零真实子进程依赖，Windows/WSL 双端稳定。
  Windows CRT 转义 join 函数单测断言拼装结果。
- 真实编译往返交给冒烟脚本——与 e2e 门禁同哲学（真编译器是最终裁判），
  但脚本独立新建，cbe_e2e.sh 零改动。
- `toolchain_probe` 的 `--version` 探测注入候选表（测试传伪候选序列）
  断言顺序与回退；MSVC 基名判别为纯函数直接断言。

---

## 3. 数据模型变更

无——build 管线不引入持久化数据对象。`<out>` 目录布局沿用 §5.24
（`<out>/obj/` 扩展随 staticlib 模式暂缓另立项）。

## 4. 接口设计变更

### 4.1 新增模块接口（src/cmd/toolchain.h）

见 2.6 分层职责代码块。补充要点：

- `build_compile_cfg_t`（toolchain.h 定义）：`{ build_mode_t mode;
  bool release; const char *out_dir; const char *stem; vec_t *src_files;
  const char *cflags_env; }`——全部借用指针，toolchain 层零所有权。
- `build_mode_t`：本 story 仅 `BUILD_MODE_BIN` 一枚举（cdylib/
  staticlib 枚举与库模式分派随库模式 story 追加）。
- 错误通道：`char **err_msg` 出参（allocator 分配，调用方释放），与
  cmd 层现有英文诊断打印惯例衔接；不含位置信息（管线级错误无 AST 锚点）。

### 4.2 修改 CLI 行为（src/cmd/build.c）

- `cmd_build` 默认路径：`cmd_not_implemented("build", input)` →
  `build_run(input)`（新静态函数）。
- `--keep-c` flag 注册删除（delta-spec REMOVED；实现批 grep 确认零
  消费者后执行）。
- `--release` BOOL 选项新增；`--mode` STRING 选项随库模式 story 暂缓
  （2026-12-17 裁决，本 story 不注册）。
- perf/emit-ast/emit-c 三 flag 零变动。

## 5. 流程设计

### 5.1 build 主流程（bin 路径）

```mermaid
sequenceDiagram
    participant U as 用户
    participant B as cmd_build/build_run
    participant O as module_orchestrate
    participant CB as cbe_emit_program
    participant T as toolchain 层
    participant CC as cc/ar 子进程

    U->>B: clux build main.cx [--release|-o]
    B->>B: 选项解析
    B->>O: orchestrate(entry_path)
    alt 图构建失败
        O-->>B: context 既有诊断（透传）
        B-->>U: 退出码非 0
    end
    O-->>B: programs（拓扑序）
    loop 每模块
        B->>CB: emit_program(prog, out_dir)
        alt 诊断非空
            B-->>U: 全量打印诊断,退出码非 0
        end
    end
    B->>T: toolchain_probe
    alt 嗅探失败/MSVC 命中
        T-->>B: err_msg
        B-->>U: 英文诊断,退出码非 0
    end
    B->>T: build_compile_cmd + toolchain_spawn
    T->>CC: spawn([cc, 档位, CFLAGS 拆分项, 致命项, -o 产物, 输入集])
    alt 编译/链接失败
        CC-->>U: stderr 原样透传
        T-->>B: 定位行(阶段+翻译单元)
        B-->>U: 退出码非 0
    end
    B-->>U: 产物路径,退出码 0
```

### 5.2 库模式流程（暂缓，另立项）

cdylib/staticlib 流程（`-shared -fPIC` / 逐 `.o` + `ar rcs` 两阶段）
随 C API 导出系统缺口整体暂缓（§2.5 库模式暂缓段），本 story 不实现。

**流程说明**：

1. 选项解析层完成 release/output 提取（`--mode` 选项随库模式暂缓，
   本 story 不注册——cmd 层未知选项既有报错形态覆盖）。
2. orchestrate 失败诊断原样透传（context 已打印，build 只回非 0）。
3. emit 循环后存在任一诊断 → 全量打印后返回，杜绝编译调用。
4. 嗅探在 emit 之后（与 delta-spec 异常场景 1 一致：emit 之后、编译
   调用之前快速失败）。
5. Windows 侧 argv→lpCommandLine 的 CRT 参数转义收敛在 spawn 层单点
   join；`-o` 目标 Windows 显带 `.exe` 后缀（posix 无后缀）；不经
   cmd.exe，元字符解释整体消除。

## 6. 风险与缓解

| 风险 | 可能性 | 影响 | 缓解措施 |
|------|--------|------|----------|
| Windows CreateProcess lpCommandLine CRT 转义（空格路径/尾反斜杠） | 高 | 高（参数被吃导致编译调用静默失败） | 转义收敛 spawn 层单点 join；白盒单测断言拼装结果；argv 内部表示平台无关；不经 cmd.exe 元字符解释整体消除 |
| 嗅探探测在受污染 PATH 下命中损坏编译器 | 中 | 中 | spawn 启动失败与退出码失败两类可辨（优于 system() 同形混淆）；`--version` 实跑探测自身即过滤"存在但坏"；CC 显式设置优先且不回退 |
| cbe_emit_program 循环调用对 runtime 副本覆盖写竞态 | 低 | 低 | 单线程串行循环，覆盖写幂等；冒烟门禁覆盖验证 |
| MSVC 误判（CC 指向 gcc 别名但路径含 "cl" 子串） | 低 | 中 | 基名判别用 basename 去后缀后**全等**比较，不做子串匹配；三元组子串仅对 CC 显式值且探测输出辅助 |
| CFLAGS 含带引号内嵌空格参数拆分错误 | 中 | 低 | 首版文档注记不支持（简单空白拆分）；fatal flag 后置保证核心语义不受拆分影响 |
| 全函数 env 首参 ABI 变更的渲染点遗漏（签名/调用/挂载/invoke 某处漏透传） | 中 | 高（漏点=编译失败或 env 断链） | ABI 变更收敛 T2.2b 单批一次切换；白盒 golden 全量对照抓漏点；e2e 五步门禁（真编译+运行）终验；cfunc 边界显式豁免测试 |

## 7. 待解决问题

（原两项——`--mode` 选项解析错误文案、`<out>/obj/` §5.24 布局注记
——均随库模式暂缓裁决另立项，本 story 无待解决问题。）

---

## 合并检查清单

- [ ] §4.11 新增节插入全量 DESIGN.md（§4.10 之后、第 5 章之前）
- [ ] 流程设计（5.1/5.2 mermaid）随节合并
- [ ] 风险表随节合并（4.10.2 同款结构下作 4.11.2）
- [ ] toolchain.h 接口签名与实现批产出对齐后回核

## 约束
- 设计要与 DESIGN.md 的架构风格保持一致
- 每个设计决策要说明理由
- 考虑与现有系统的兼容性

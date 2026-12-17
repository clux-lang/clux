# US202612170003 任务清单

> 本文档作为 AI Agent（CodeAgent / Cursor）的输入，拆解为可执行的开发任务。
> 每个任务应具体到文件/模块级别。
> 业务规则参考 `delta-spec.md` §5.28 八条规则；技术设计参考 `delta-design.md` §2 七项决策。

---

## 批 T1 工具链层（src/cmd/toolchain.{c,h}，delta-design §2.2/2.4/2.6）

- [x] T1.1 头文件骨架：`src/cmd/toolchain.h`——`toolchain_t`（cc_path/
  is_windows）、`build_mode_t` 首枚举 BUILD_MODE_BIN（cdylib/staticlib
  枚举随库模式 story 追加）、`build_compile_cfg_t`（全借用指针）、
  `toolchain_probe`/`toolchain_build_compile_cmd`/`toolchain_spawn` 三 API 声明
  （签名按 delta-design §2.6）+ 新源文件接入构建（touch CMakeLists.txt 触发
  GLOB 重扫描，禁止根目录 `cmake .`）
- [x] T1.2 嗅探实现：`toolchain_probe`——CC 环境变量优先（探测失败不回退
  PATH，直接报错）＞ clang ＞ gcc ＞ cc（AR/llvm-ar/ar 归档工具嗅探随
  staticlib 库模式暂缓另立项，2026-12-17 裁决）；`--version` 经 spawn 实跑探测
  （启动成功+退出码
  0 判可用；**启动失败 = "不可执行"**——ENOENT/EACCES/ERROR_FILE_*
  即规则 1"CC 不静默回退"的判别信号；探针 stdout 重定向空设备防版本
  噪声）；
  MSVC 两级判别（对齐 delta-design §2.2）——①候选基名全等短路（cl/
  clang-cl → `MSVC-style compilers are not supported yet`）②CC 显式值含
  msvc 三元组子串 → 同一拒绝诊断；全失败诊断 `no C compiler found:
  tried clang, gcc, cc (set CC to override)`（spec 规则 1/8）
- [x] T1.3 命令组装纯函数：`toolchain_build_compile_cmd`——**产出 argv
  向量**（char* 借用元素，平台无关，不拼命令字符串）；顺序固定
  `[模式前置项][档位项][CFLAGS 拆分项][致命项][-o 目标][输入集合]`；
  致命项 `-std=c11` + `-I<out>` 后置（CFLAGS="-std=c99" 仍 C11 生效，
  spec 规则 2）；档位 debug `-g -O0 -Wall -Wextra` / release `-O2 -Wall
  -Wextra`，永不 `-Werror`（规则 3）；模式形态——bin 单命令直出（cdylib
  `-shared -fPIC`、staticlib 逐 `.o` + `ar rcs` 随库模式暂缓另立项，
  规则 4 暂缓注记）；Windows 后缀 `.exe`、posix 无后缀（is_windows 分叉）；
  输入集合显式列出 `<out>/src/*.c` +
  `<out>/runtime/cluxrt.c`（不用通配符）
- [x] T1.4 执行协议：`toolchain_spawn` 双实现——POSIX `posix_spawn` +
  `waitpid(WEXITSTATUS)`，Windows `CreateProcessW` +
  `GetExitCodeProcess`；argv 数组直传零 shell，**禁止 system()**（启动
  失败与运行失败同形混淆，破坏规则 1 精确诊断；CERT MSC33-C）；Windows
  argv→lpCommandLine 的 CRT 参数转义收敛本层单点 join（白盒断言）；不
  重定向时子进程继承 stderr；失败原样透传 stderr + clux 定位行（阶段名+
  翻译单元，规则 7）；`-o` 目标产物名 Windows 显带 `.exe` 后缀（posix
  无后缀）
- [x] T1.5 白盒单测：`tests/test_toolchain.cpp`——嗅探候选表注入断言顺序
  与回退、CC 失败不回退、MSVC 基名拒绝、argv 向量逐项断言（致命项位
  置/档位项/后缀，平台无关）、Windows CRT 转义 join 结果断言、
  诊断文案精确断言；全部纯函数零真实子进程
- [x] T1.6 批收口：构建零警告 + 全量绿（基线 3497）+ clang-format +
  tasks.md 勾选 + 提交

## 批 T2 build 驱动集成（src/cmd/build.c，delta-design §2.3/2.6）

- [x] T2.1 选项与 flag 清理：`--release` BOOL 选项新增（`--mode` 选项随
  cdylib/staticlib 库模式暂缓另立项，2026-12-17 裁决——本 story 不注册，
  用户传入走 cmd 层未知选项既有报错，规则 4 异常场景 4）；
  `--keep-c` 删除（先 grep 脚本/测试/文档确认零消费者，有外部消费者则
  降级为不消费兼容占位并注记，delta-spec REMOVED）；perf/emit-ast/emit-c
  零变动确认
- [x] T2.2 驱动编排 `build_run`：替换 `cmd_not_implemented("build", ...)`
  默认路径——`module_orchestrate(allocator, context, entry_path,
  &programs)` 失败透传 context 诊断返回非 0（规则 5）→ 逐 program
  `cbe_emit_program(prog, out_dir, ...)` 同一 `<out>`（诊断全量打印后返
  回，规则 7；cluxrt 覆盖写单份幂等，§2.3）→ `toolchain_probe` → 组装
  执行 → 产物路径打印；`--output` 目录按需创建沿用 cbe 既有行为（规则 6）
- [x] T2.2b 入口协议归一化 + 全函数 env 首参 ABI
  （delta-design §2.5 归一化设计四条；2026-12-17 用户
  裁决并入本批）：
  ① cluxrt env：`cluxrt_env_t` 不透明环境（定义私有 cluxrt.c，
  cluxrt.h 前向声明 + create/destroy/argc/argv 访问器），C main 创建
  env → `cluxrt_entry(env)` → destroy，返回值透传退出码；
  ② 全函数 env 首参：cbe 生成函数（普通函数/方法/提升函数）C 签名
  首参统一 `cluxrt_env_t *env`（pr_signature/全部 call 渲染点/函数值
  挂载 callee/闭包 invoke 链），闭包 captured `$env` 顺移第二参，调用
  点逐层透传；**cfunc 豁免**——extern cfunc 声明是 C ABI 边界不注入
  env（未来 cfunc 函数定义同属 C ABI 边界同样豁免；2026-12-17 用户
  纠正：豁免对象是 cfunc 这一 C 函数边界，非泛指 FFI）；
  ③ main 归一化零特例：`tr_entry_check` 签名门禁删除（现状
  transform.c:434-462），跳板固定调用形态 `return <prefix>_main(env,
  args);` 按名代理——非法 main 签名由固定调用形态天然拒绝（经规则 7
  stderr 透传）；名字是唯一感知点；
  ④ `cbe_emit_program` 四参签名本 story 不参数化——bin 单模式下入口
  恒生成；gen_entry=false 参数化随库模式 story 恢复（delta-design
  §2.5 库模式暂缓段）；
  ⑤ 测试面：白盒 golden 全量更新（env 首参属预期 ABI 变更）+ cfunc
  边界豁免测试 + e2e 门禁真编译运行终验（cbe_e2e.sh 脚本零改动，
  golden 随批同步）
- [x] T2.3 cmd 侧测试：--mode 按未知选项既有报错形态断言（本 story 不
  注册该选项）、emit 后诊断不进编译调用
  验证（源含 sema 错误断言无编译器调用）、orchestrate 失败透传用例
- [x] T2.4 批收口：构建 + 全量绿 + WSL ASAN 零泄漏 + clang-format + 提交

## 批 T3 冒烟门禁（scripts/build_smoke.sh，delta-design §2.7）

- [x] T3.1 脚本新建（独立于 scripts/cbe_e2e.sh，零改动后者）：多模块
  FFI 用例（复用 05-ffi-printf 形态的独立副本）走 `clux build` bin 模式
  ——产物运行断言输出与退出码 0（cdylib/staticlib 第三方链接消费验收
  随库模式暂缓另立项，规则 4 暂缓注记）
- [x] T3.2 回归收口：cbe_e2e.sh 字节级零改动确认（`git diff --stat` 断
  言）+ 冒烟脚本在 Windows/MSYS 与 WSL 双端可跑 + 提交（附带修复：POSIX
  探测 posix_spawn→posix_spawnp——裸名候选须经 PATH 查找，否则 WSL 下
  三候选全灭报 no C compiler found）

## 批 T4 文档链收口

- [ ] T4.1 白皮书 build 命令章节修订（§8 或对应工具链章节）+ `--keep-c`
  文档残留清理
- [ ] T4.2 合并 delta-spec.md 到全量 SPEC.md（ADDED §5.28 + MODIFIED
  §5.27 规则 7 注记 + REMOVED --keep-c + 术语三条）
- [ ] T4.3 合并 delta-design.md 到全量 DESIGN.md（新增 §4.11）；原待解决
  问题两项（--mode 错误文案、`<out>/obj/` §5.24 布局注记）均随库模式
  暂缓裁决另立项，本 story 无合并期定夺项
- [ ] T4.4 收口提交推送（逐个推送，单提交过大拆分）

---

## 任务依赖关系

```text
批 T1 工具链层（纯函数+嗅探，零 CLI 依赖）
    ↓
批 T2 build 驱动集成（消费 T1 API + orchestrate/cbe 既有链）
    ↓
批 T3 冒烟门禁（依赖 T2 可用的 clux build）
    ↓
批 T4 文档链收口
```

## AI Agent 执行指引

1. **按顺序执行**：批内任务也有序（T1.2-T1.5 依赖 T1.1 骨架）
2. **参考文档**：规则编号引 delta-spec §5.28.x；设计决策引 delta-design
   §2.x
3. **代码规范**：报错/打印全英文；const 参数=借用语义；架构分离（驱动层
   与工具链层各一文件）
4. **测试覆盖**：八条规则每条至少一个用例（白盒或冒烟二选一）
5. **提交粒度**：每批一次提交，提交信息含规则/决策编号回引
6. **禁止项**：-Werror 不进 build 默认；cbe_e2e.sh 零改动；--emit-c 语义
   零变动；不为 test 预留 hook

## 约束

- 任务粒度 0.5-2 天；每任务到文件级
- 既有行为破坏面：仅 --keep-c 删除（低风险，grep 确认通道已设计）
- 验证方法：`ninja -C build && cd build && ctest --output-on-failure`；
  ASAN 走 WSL；冒烟走 scripts/build_smoke.sh

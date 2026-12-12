# US202612100001 任务清单（C 后端输出 cbe）

> 本文档作为 AI Agent（CodeAgent / Cursor）的输入，拆解为可执行的开发任务。
> 每个任务具体到文件/模块级别；业务规则参考 delta-spec.md §5.19/§6.9，
> 技术设计参考 delta-design.md D1-D8。

---

## M1 转写层骨架 + 缺失节点调研 + 打印器 trivial 子集

- [x] **M1-1 缺失 C 节点全量调研核对**（✅ 2026-12-10 定稿：**零新增**）
  - 核对 node_t 既有 kind 表与 sema 出口构造全集，定稿缺失节点清单
  - 结论：cast 由 EXPR_BINARY("as") 承载（expression.c as/is 层）；类型
    前缀 [N]T/*T/[]T/?T/const/volatile 复用 EXPR_BINARY 前缀形态；
    前置声明由 printer 合成不进 parser；++/--/逗号/sizeof 出口树不存在
  - 已回填 delta-design.md D2 调研清单 + 待解决问题 #1/#4 闭合
- [x] **M1-2 缺失 C 节点补齐**（✅ 随 M1-1 收窄归零：零新增节点，
  parser 零改动；binary-as 与类型前缀的识别用例随 M1-6 trivial 子集
  一并落地，不单独成批）
  - **基线突破注记（M2-7b 批 31，2026-12-12）**：零新增节点基线被有意
    突破一次——M2-7b 实装期引入 `CLUX_NODE_EXPR_PTR_MEMBER` 专用节点
    （指针接收者成员访问 `->` 渲染判别，替换 binary TYPE 槽 `$ptr`
    合成叶协议）。parser 仍零改动（该 kind 永不由 parser 产出，产出点
    在 sema mount/closure/raii_service 三处）；详见 delta-design.md
    D2 基线突破注记
- [x] **M1-3 program_t 模块 id 短 hash 字段**（✅ 2026-12-10 完成）
  - include/core/program.h/.c：`program_set_module_hash` /
    `program_get_module_hash` 访问器对（沿用既有模式）
  - sema 输出期与 set_module_name 同批次锚定（output.c
    po_anchor_module_hash，盐 "clux-module-id-v1"）；FNV-1a 短 hash，幂等
  - 验收：同模块重跑 hash 稳定（PassOutputTest.ModuleIdHashAnchoredAndStable）；
    3299 全绿（3298 基线 + 新增 1 例，零破坏）+ clang-format 通过
- [x] **M1-4 src/cbe 四文件骨架 + CMake 接入**（✅ 2026-12-10 完成）
  - 新建 include/cbe/cbe.h（对外 API，按项目惯例头文件落 include/<模块>/）、
    src/cbe/cbe_internal.h、cbe.c、naming.c、transform.c、printer.c（D1 结构）；
    CMakeLists.txt 加 CBE_SOURCE 并挂 clux 与 clux_test 两目标
    （touch CMakeLists.txt 触发重扫，禁根目录 cmake .）
  - cbe_emit_program 入口编排：transform→printer 骨架 + 错误通道复用
    clux_error_t（构造名+源位置+消息，一条"构造 program 尚不支持 C 后端输出"）；
    transform 未实装恒 false（M1-6 替换），printer true 占位不可达；
    cbe_result_destroy 逐元素释放（容器不持有元素所有权）
  - 验收：3299 → 3302 全绿（新增 test_cbe.cpp 3 例，零破坏）；构建零警告；
    clang-format 通过
- [x] **M1-5 naming.c 模块前缀 + `$` 消解**（✅ 2026-12-10 完成）
  - 实装 D3 规则 1/2：`cbe_naming_module_symbol`（前缀 `<hash>_` +
    `$`→`_` 映射 + 幂等消解表 + 碰撞追加 FNV-1a 8 位 hex 后缀消歧，
    盐=消歧轮次）+ `cbe_naming_table_destroy`（vec 不持元素所有权，
    逐条释放双 string + 条目）
  - cbe_internal.h 按项目惯例（sema_internal.h 先例）迁至
    include/cbe/ 供 tests 直引；`cbe_ctx_t` 增 name_table 字段，
    表生命周期 = 单次 `cbe_emit_program`（失败/成功两路径接 destroy）
  - 验收：CbeNamingTest 4 例（两模块前缀可区分 / `$` 消解+幂等 /
    碰撞后缀形态精断 / destroy 防御）；3302 → 3306 全绿（零破坏）；
    clang-format 通过
- [x] **M1-6 transform.c + printer.c trivial 子集**（✅ 2026-12-10 完成）
  - 覆盖：i32/i64/f64/bool/str 字面量、var、binary/unary、if/while/
    return/block、函数定义与调用；未覆盖 kind 显式报错"构造 X 尚不支持"
  - printer：缩进布局、运算符优先级加括号、C 语法正确性
  - 实装要点：transform 白名单（tr_type 仅 IDENTIFIER + `*T` 一元前缀，
    `?T`/`[N]T` 等复合形态显式拒绝——M1-2 形态对照固化）；printer 14 标量
    映射（str 星号贴类型）、PR_BINOPS 18 项优先级最小加括号（左结合：
    左子 prec / 右子 prec+1；一元操作数强制括住防 `--` 黏连）、
    export→.h 原型 / 非 export→static 前置声明块 + static 定义、
    include guard、`1'5`→`15` 分隔符过滤、(void) 空参惯例、
    运算符白名单收口（`**` 报"运算符 '**'"，禁兜底原文）
  - 修复：mkdir -p 末段（结尾无 '/' 时最后一段永不创建）、
    STMT_EXPR/EXPR_GROUP 子表达式失败双报错、二元运算符两侧空格
  - 验收：CbeEmitTest 10 例（5 错误面恰 1 条统一文案 + 3 golden 逐字节
    断言 + 2 防御面）；3306 → 3313 全绿（零破坏）；clang-format 通过
- [x] **M1 收口**（✅ 2026-12-10 完成）
  - 三个 golden 语料（trivial/parens/scalars）产物经 clang 22
    `-std=c11 -Wall -Wextra -Werror` 零警告零错误编译通过
    （链接 cluxrt 归 M2-5；语料调整为指针比指针避免
    -Wstring-compare、形参全数使用避免 -Wunused-parameter）
  - clang-format 六文件复验通过；全量 3313 绿（基线 3306 + 净增 7，
    零破坏）；任务勾选齐全；M1 里程碑收口

## M2 全量构造覆盖 + cluxrt + 模块前缀 + 静态初始化器

- [x] **M2-1 复合类型 C 表示（一）：标量族 + str + slice**
  - D4 表落地：stdint/stdbool 映射；str = `const char*` 零长约定
    （intern 借用 + NUL 结尾）；`[]T` 胖指针 struct
  - 验收：含 str/slice 的 conformance 语料可转写编译运行
    （clang -std=c11 -Wall -Wextra -Werror -c 零警告；[N]T 定长数组
    与非标量 slice 元素显式报错归 M2-2；类型表示层先行，值层操作
    归 M2-2+）
- [x] **M2-2 复合类型 C 表示（二）：?T + tag union + struct/class**
  - ?T 双表示（指针 NULL 判别 / struct{val,has}）；tag union
    struct{tag,union{...}}；struct/class 字段平铺（方法已全局化）
  - 验收：对应 conformance 语料双通道一致
- [x] **M2-3 可见性映射 + 导出传递性 + 前置声明序**
  - export→.h 声明+外部链接；非 export→C static 仅存 .c（D5）；
    export class 子类型/方法/属性随 class 进 .h
  - printer 前置声明序：定义先于使用
  - 验收：非导出符号跨文件引用编译拒绝；未引用 static 经
    -Wunused-function 告警暴露（不剪枝不标记）
  - **批 32 裁决注记（2026-12-12）**："不剪枝不标记"细化分治——未使用
    治理移到 sema 侧（裸函数非 export 无人引用=编译错误；class 未使用
    成员函数=sema 擦除；unused-parameter=sema 拒绝 + `_ = xxx;` 丢弃
    语法声明位扩展），cbe 不做发射期死代码剥离。调查实证：探针 128 条
    警告约 95% 是编译器合成物孤儿（钩子/魔法方法/N5 `_dispose_<T>`/
    defer 闭包/挂载单例 `_m`），根因 test 块擦除只删消费点不删定义；
    sema 检查全缺失，已挂起立项（任务 #536）。过渡口径：探针豁免
    `-Wno-unused-function -Wno-unused-variable`，`-Wunused-parameter`
    由 cbe 侧过渡通道（`pr_unused_params_reset` 发射 `(void)p;`）清零；
    立项收口后恢复严格零警告并删除过渡通道（详见 delta-design.md D5
    批 32 裁决注记）
- [x] **M2-4 模块级 var C 静态初始化器**
  - .c 顶层静态初始化器定义；含依赖链（a 引用 b）；无 init 包装函数（D7）
  - 无法静态表达 → cbe 显式报错（var 名+源位置，指明 sema 校验缺陷）
  - 验收：模块级 var 用例零运行期初始化代码；构造不可静态表达用例报错
- [x] **M2-5 cluxrt 实现**（可与 M2-1/2 并行启动）
  - runtime/cluxrt.c + cluxrt.h：C main（argc/argv→[]str 包装、调
    `<prefix>_main`、退出码透传）、panic/assert（语义化消息+非零退出）、
    slice 越界检查、optional 判别（D6）
  - 验收：`int main(` 定义仅 cluxrt.c 一处；panic/越界确定性失败非 UB
- [x] **M2-6 入口协议 + main 校验**
  - `func main(args: []str): i32` 必须 export；无 main/未 export →
    build 报错（含标准签名提示）
  - 验收：退出码 = clux main 返回值；两模块入口链接场景通过
- [x] **M2-7 全量覆盖收口**（✅ 2026-12-12 完成）
  - conformance 全语料（除缓议面）走 →C→`cc -std=c11 -Wall -Wextra -Werror`
    compile-only 探针门禁（scripts/cbe_probe.sh，7 语料全 PASS；
    `-Wno-unused-function`/`-Wno-unused-variable` 两豁免位为 #536
    未引用治理过渡口径，收口后摘除恢复严格零警告）
  - 双通道运行比对（→C→编译→运行 vs exec 断言逐一比对）**收窄为注记，
    不做 100% 一致断言**（2026-12-12 裁决：exec 通道即 CTFE，本身只
    支持部分语法，与 clux 不完全一致、无完全可比性；CTFE 与 native
    系统性比对归 M3 后续批次按可比子集收窄开展）
  - ASAN 项以**编译器本体**口径完成（2026-12-12 裁决）：WSL build-asan
    （`-fsanitize=address -fno-omit-frame-pointer`）构建编译器本体，
    全量 3356 PASSED + 1 SKIPPED（EntryModulesLinkAndRun）零失败，
    ASAN/LSan 零报告零泄漏（external_symbolizer_path=/usr/bin/addr2line）；
    cbe 产物侧不做 ASAN 用例（无 FFI 无堆分配；未来 UAF 检测走 FFI 后
    标准外部 C 依赖或 sema 侧 UAF 检测引擎，不在 gtest 内集成）
  - 三编译器全集（MSVC/GCC/Clang）逐编译器编译验证归 CI 后续落地
- [ ] **M2 收口**：clang-format + 全量绿 + 任务勾选 + 提交

## M3 build --emit-c 端到端聚合 + 文档同步

- [x] **M3-1 build 选项改造**
  - src/cmd/build.c：`--emit-c` STRING→FLAG；`--output` 语义扩展为
    **输出目录**（分层布局——生成代码落 `<out>/src/`、cluxrt.c/.h 复制落
    `<out>/runtime/`；不存在则创建，缺省 `./out`）；src/cmd/run.c 占位
    选项对齐（D8）
  - 验收：`clux build foo.cx --emit-c --output out/` → out/src/foo.c +
    out/src/foo.h + out/runtime/cluxrt.c(+.h) 分层自包含可独立分发；
    无 --output 时落 ./out；`cc -std=c11 -Iout out/src/*.c
    out/runtime/cluxrt.c -o app` 可得到二进制
- [x] **M3-2 聚合链集成**
  - build 编排：parser→sema→emit→cbe→落盘；sema 有错快速失败不进 cbe
  - .h 只含导出对象声明；runtime/cluxrt.c + cluxrt.h 复制进
    `<out>/runtime/`（产物目录自包含，不依赖源码树 runtime/）；
    生成代码 `#include "runtime/cluxrt.h"`，编译加 `-I<out>`（D8）
  - 验收：全链可用；端到端测试改为黑盒语料门禁（e2e/cbe/ +
    scripts/cbe_e2e.sh——2026-12-12 裁决：不用 gtest，golden diff +
    严格 C11 编译 + run_exit 运行断言）
- [ ] **M3-3 SDD 文档合并**
  - delta-spec.md 合并回 SPEC.md（§5.19/§6.9 + MODIFIED 五处 +
    章节编号重整）；delta-design.md 合并回 DESIGN.md（cbe 章节 +
    §1.2 模块清单 + §3.2 数据结构表）
  - 术语同步：cbe/cluxrt/导出传递性进术语表
  - 合并注意事项：MODIFIED §5.18 新条目定为规则 13（避免与既有规则
    1-12 连续编号冲突，V2）；顺手修正基线 "§8.15 形态白名单" 悬空
    锚点（基线自身问题，V3）
  - 验收：合并检查清单逐项勾选
- [ ] **M3-4 白皮书 + 周边文档同步**
  - docs/whitepaper 08-modules.md 入口签名章节：
    `func main(): i32` → `func main(args: []str): i32`
  - 验收：旧签名 grep 零残留
- [ ] **M3-5 最终验证收口**
  - 全量 gtest 绿（基线 3298 + cbe 新增）+ conformance 双通道 +
    clang-format + 提交（逐个推送，单提交过大须拆分）

---

## 任务依赖关系

```text
M1-1 节点调研
  ↓
M1-2 节点补齐 ──┐
M1-3 短hash ────┤
M1-4 cbe骨架 ←──┘
  ↓
M1-5 naming → M1-6 trivial子集 → M1收口
  ↓
M2-1 标量/str/slice ─┐
M2-2 ?T/union/struct ┤（M2-1→M2-2 串行，其余并行）
M2-3 可见性/声明序 ──┤
M2-4 静态初始化器 ───┤
M2-5 cluxrt ─────────┤
  ↓                  │
M2-6 入口协议 ←──────┘
  ↓
M2-7 全量覆盖收口 → M2收口
  ↓
M3-1 选项改造 → M3-2 聚合链 → M3-3 文档合并 → M3-4 白皮书 → M3-5 终验
```

## AI Agent 执行指引

1. **按顺序执行**：遵循依赖关系；M2-1/2-2 与 M2-3/2-4/2-5 可交错，
   M2-5 cluxrt 可提前并行
2. **参考文档**：业务规则 delta-spec.md；技术设计 delta-design.md；
   全量规格 SPEC.md；全量设计 DESIGN.md
3. **代码规范**：遵循项目现有 C 风格；每批 clang-format
4. **测试覆盖**：每条 delta-spec §5.19.1 业务规则至少一个测试用例；
   printer 断言用 EXPECT_STREC 精断（禁止 fallback 掩盖漏 case）
5. **提交粒度**：每任务一提交，逐个 sha 推送
6. **构建纪律**：新增源文件 touch CMakeLists.txt 触发重扫；
   禁根目录 `cmake .`；测试落盘走 CLUX_TEST_TMP_DIR

## 约束

- 任务粒度 0.5-2 天；每个任务具体到文件级
- cbe 零侵入 sema：不进洋葱层表，sema API 不变，program_t 仅访问 const
- 转写失败快速失败：不支持构造显式报错，禁止静默劣化/部分产出
- 生成 C 严格 C11 无编译器扩展；MSVC/GCC/Clang 均可编译
- 回滚方案：删 src/cbe + runtime/cluxrt.c 回退 build.c；短 hash 字段
  纯新增删除无副作用

# 4. 语句

## 4.1 变量声明

```clux
var x: i32 = 1;
var y = 2;
var z = #none(i32);
var w: i32;              // 声明：TDZ，定义前引用报错
```

规则见[声明](03-declarations.md)。局部变量属于当前块作用域。变量
声明/定义分离与严格源码序见 §3.1.1 / §3.4。

## 4.2 赋值

```clux
x = 3;
x += 1;
x -= 1;
x *= 2;
x /= 2;
x %= 2;
```

目标必须是可写左值。复合赋值展开为“读取、运算、写回”。

**魔法赋值**：目标类型是 class 且定义了 `__assign__` 时，简单赋值
`a = b;` 展开为 `a.__assign__(b.&)`（返回 `void`，两个操作数都按指针传）；
复合赋值 `a += b;` 先展开为 `a = a + b`（`__add__` 派发）再按上一条派发
`__assign__`。成员 / 下标 / 解引用目标同样适用。

**`a = b.?`（try 糖）**展开成 `if (b.ok()) { a = b.value(); } else { ... }`，
then 分支的赋值同样派发 `__assign__`。

**初始化不派发 `__assign__`**：`var a = b;`、参数绑定、字段构造、返回值都
走**生命周期钩子**（`__init__` / `__init_copy__` 到位构造，见 §3.15.5），
不会调用 `__assign__`。

```clux
class V {
    x: i32;
    func __assign__(self: *V, o: *const V): void { self.x = o.x; }
}
var a: V = .V{ 1 };
var b: V = .V{ 2 };         // 初始化：不派发
a = b;                      // 赋值：a.__assign__(b.&)
```

## 4.3 块

```clux
{
    var x = 1;
    x += 1;
}
```

块引入独立作用域；块内声明的变量在退出块时结束生命周期。块内声明严格
源码序可见（没有块级提升）：名字只在声明/定义点之后可引用，前向引用须
显式前向声明（§3.1.1）。

## 4.4 if

```clux
if (cond) {
    ...
} else if (other) {
    ...
} else {
    ...
}
```

条件必须用圆括号包围。

## 4.5 switch

```clux
switch (value) {
    (1, 2) -> {
        ...
    }
    (3) -> {
        ...
    }
    default -> {
        ...
    }
}
```

- 条件必须用圆括号。
- 分支写作 `(pattern, ...) -> { ... }`。
- `default` 最多一个。
- 分支不 fallthrough。

## 4.6 while

```clux
while (cond) {
    ...
}
```

## 4.7 do-while

```clux
do {
    ...
} while (cond);
```

循环体至少执行一次。

## 4.8 for

```clux
for (var i = 0; i < 10; i += 1) {
    ...
}
```

三段式 `for` 的初始化、条件、更新都以 `;` 分隔；初始化可以省略。

## 4.9 foreach

```clux
foreach (var item of items) {
    ...
}
```

- 迭代对象必须是数组、切片、元组或可索引序列，求值一次。
- `var` 与裸名是两种语义：`var` 形态每轮循环重新定义迭代变量（独立
  轮作用域）；裸名形态的前提是名字已在外层定义，每轮给既有绑定赋值。
- 迭代变量可以带显式类型标注。

```clux
foreach (var item: Item of items) { ... }
```

```clux
var sum: i32 = 0;
var item: i32 = 0;
foreach (item of <1, 2, 3>) { sum = sum + item; }  /* 每轮赋值既有 item */
```

## 4.10 break / continue

```clux
break;
continue;
```

只作用于当前最近一层循环。

## 4.11 return

```clux
return;
return value;
```

返回表达式必须能转换为函数的声明返回类型。

## 4.12 defer

```clux
defer {
    cleanup();
}
```

`defer` 块在离开当前作用域时执行，按后进先出顺序。离开作用域的
**所有**通道都会触发——块尾正常退出、`return`（含深嵌套 return
沿词法作用域链 unwind）、`break` / `continue`（unwind 到最近循环体
边界）——执行序列与自动析构共用同一条出口链（§4.17.3）。

带捕获的 defer（捕获语法与函数捕获一致，见 §3.3——defer 本质上是函数）：

```clux
defer |h| {              % 裸名捕获：类型从定义点作用域现值推断
    close(h);
}
defer |(h = handle)| {   % 逐捕获括号：可带类型标注与默认值
    close(h);
}
```

两种形态可逐项混用：裸名 `|h|` 仅允许标识符；带类型标注或默认值的捕获
必须各自用括号包裹 `|(name: type = expr)|`——括号隔离捕获表达式内可能
出现的 `|`，避免与捕获列表闭合符冲突。空捕获列表写作 `||`。

## 4.13 表达式语句

```clux
log("hi");        // 返回 void：丢弃合法
_ = compute();    // 非 void 返回值：必须显式丢弃
```

表达式作为语句时以 `;` 结束。**丢弃检查**：表达式语句的求值结果若为
非 `void` 值（如 `a + b;`、返回非 void 的 `foo();`），语义期报错
`expression result of type 'T' is discarded; use '_ = ...' to discard
explicitly`——丢弃必须显式。`void` 调用语句放行。

### 4.13.1 `_` 丢弃绑定

`_` 是保留名，表示**特殊丢弃绑定**：

- 无需声明，可反复赋任意类型：`_ = a + b; _ = compute();`
- 不可读取：`var y: i32 = _;` 与复合赋值 `_ += 1;`（隐含读取）均报错
  `cannot read discard binding '_'`
- 不可声明：`var _: i32;` 报错
  `'_' is reserved for discarding values and cannot be declared`

`_ = expr;` 只求值右侧（副作用保留，参与 RAII 析构等一切求值期语义），
求值结果不绑定任何名字。sema 阶段把 `_ = expr;` 转写为**丢弃语句**
（discard）并登记丢弃返回值检查（§4.13）：C 后端（`--emit-c`）将丢弃
语句渲染为 `(void)(expr);`。

## 4.14 空语句

```clux
;
```

空语句不产生操作，只占一个语句位置。

## 4.15 comptime 语句

```clux
comptime if (LIMIT > 0) {
    ...
}

var seq: [3]i32 = .[3]i32{1, 2, 3};
comptime foreach (var x of seq) {
    ...
}
```

- `comptime if` 在编译期选择分支；未选分支不参与运行期代码。臂内的
  声明**不提升到臂外**——`comptime if (a > 0) { comptime var a = 1; }`
  中条件的 `a` 报未声明（严格源码序，§3.1.1）。
- `comptime foreach` 在编译期展开；序列长度和元素必须是编译期已知值。
  序列必须是**已有的编译期值**（局部/全局变量、参数等）：clux 没有数组字面量，
  所以不能直接写 `comptime foreach (var x of [1, 2, 3])`，先绑定到变量再迭代。
- `comptime var` 支持声明/定义分离（§3.4）：`comptime var a: T;` 声明
  登记类型不折叠，定义点求值折叠；声明后、定义前引用是**编译期 TDZ**，
  语义期直接报错。

## 4.16 编译期断言

```clux
static_assert(#sizeof(i64) == 8 as u64, "expected 64-bit i64");
```

- `static_assert` 是标准语句，可出现在任何语句位置。
- 条件在编译期求值（CTFE），必须是 `bool`：
  - `true` → 无操作，不生成运行期代码；
  - `false` → 编译失败，诊断带上 `msg` 的字符串字面量文本。
- 条件不是编译期常量、或不是 `bool` → 编译失败。
- 位于 `comptime if` 未选中分支里的 `static_assert` 不参与语义检查（随剪枝
  消失），可用于泛型/平台条件断言，例如禁止 `T == i32`：

```clux
func f[T](x: T): void {
    comptime if (T == i32) {
        static_assert(false, "f: T must not be i32");
    }
}
```

## 4.17 自动析构（RAII）

需要析构的绑定在离开作用域时**自动析构**，无需显式清理语句。析构语义
由类型定义，插入由编译器完成：插入点是 **sema**——自动析构是 AST 糖，
编译器把析构调用合成进归一化 AST，执行器/引擎自然执行，不引入运行期
隐式控制流。

### 4.17.1 "需要析构"谓词

类型 `T` **需要析构** ⟺ `T` **非平凡**（平凡性在类型构造期推导、
seal 后固化，§2.13；运行期零标志）：

- class 一律非平凡——四钩子无显式定义时自动合成（§3.5.1），
  `__dispose__` 至少有合成版；
- 传递性地包含 class 成分（struct 的字段、`?T` 的载荷、tag union 的
  variant、`[N]T` 的元素、元组的成员）即非平凡（任意嵌套深度递归推导）。

不拥有资源的**平凡**类型不需要析构：基础类型、指针、切片（`[]T`）、
函数值、纯数据 struct。谓词按**实例化后的类型**计算，泛型类型逐实例
精确判定。

**cunion 被排除**：无 tag，运行期不可知活跃成员，cunion 不可析构，
且**禁止声明 class 值形态的字段**（编译错误；tag union 携带运行期
判别，允许 class 变体——析构按活跃 tag 在 is 判定链内派发变体钩子）。

### 4.17.2 真实析构

类型的真实析构 = 钩子（class：显式或合成）先执行 + 逆**声明序**递归
析构所有非平凡字段。字段递归**不要求**外层类型显式实现 `__dispose__`
——含 class 字段的 struct 自动非平凡并走递归析构，不会静默漏析构
（class 字段经其 `__dispose__`，连续平凡区段可合并为 memcpy 块）。

真实析构由编译器合成（合成名形如 `$dispose$T`，`$` 名字空间见 §1.3）。
**谓词驱动插入**：平凡类型不合成析构、不插入调用——no-op 归零不是
优化，是基线。

各复合类型的析构展开：

| 类型 | 析构展开 |
|---|---|
| struct | 逆声明序逐字段（class 字段经其 `__dispose__`；struct 自身无钩子） |
| class | 钩子（显式或合成）+ 逆声明序逐字段 |
| `?T` | `none` 无操作；`some` 析构载荷 |
| tag union | 按运行期活跃 tag 析构对应 variant |
| `[N]T` | 逆序逐元素（`N` 为编译期常量，展开为固定循环） |
| 元组 | 逆序逐成员 |
| cunion | 禁止（见 §4.17.1） |
| 指针 / 切片 / 基础类型 / 函数值 | 无操作（不拥有资源） |

### 4.17.3 插入时机与顺序

- **触发点与 unwind 深度**：
  - 块尾正常退出——展开**本块**登记项；
  - `return`——表达式**先求值**（需要时物化，见 §4.17.5），再 unwind
    **整条词法链**：从 return 所在块到函数体边界，途经每一层块的 defer
    与析构登记项按 LIFO 全量执行；
  - `break` / `continue`——unwind 到**最近循环体边界**：循环体内
    （含嵌套块）的登记项执行，循环外层的登记项存活等待后续出口；
  - `comptime if` 选中分支作用域退出——展开该分支块。
- **顺序**：与 `defer` 共用同一条 LIFO 序——绑定按声明序"登记"，
  后登记的先析构；`defer` 块与自动析构按登记顺序交错执行。
- **手动析构**：`#dispose(x)`（§3.15.5）实参按**地址**接收——左值自动
  取址，指针直接作用于目标。因此它**析构的是目标值，不是绑定本身**：
  对堆对象 `#dispose(boxed)`（`boxed: *T`）释放目标后，`boxed` 这个
  指针值不需要析构，作用域出口无操作；对栈对象 `#dispose(v)` 提前析构
  后，`v` 的自动析构义务**不变**，作用域出口照常执行。语言**不做**
  重复释放的静态检查：重复安全性由类型自身状态保证——典型做法是钩子
  释放后把资源句柄置空（如 `?*T` 置 `none`），真实析构对空值天然无操作；
  需要"提前释放且出口不再触发"的对象应放在堆上经指针管理。
- **全局/模块级 `var` 禁止需要析构的类型**：程序存活期没有对应的作用域
  退出点；需要析构的值只能存活于函数内。

### 4.17.4 拷贝、移动与所有权通道

自动析构不引入所有权分析；拷贝/移动完全经由 §3.15 的既有钩子：

- 同类型初始化（`var b: T = a;`、实参、返回值、字段）走 `__init_copy__`
  （固定签名 `(self: *T, src: *T) -> void`，源按地址传入）：实现它就是
  拷贝语义；构造里置空源对象就是移动。没有它时同类型初始化保持
  **memcpy 位拷贝**——clux 数据严格兼容 `memcpy`，copy 指针字段造成的
  UAF / double-free 由实现者自己负责，编译器不做静态拦截。
- **初始化 = 目标位构造**（§3.15.5）：`return` 与实参传递的目标位分别是
  调用方提供的隐藏返回槽与函数帧上的形参——钩子直接在目标位构造，
  没有中间拷贝存在，也就没有需要特判消除的拷贝（**NRVO 无需特判**），
  所有权只有构造完成后的一个归属方。
- `__assign__` 只管赋值语句，不参与析构（旧值怎么释放由实现者负责，
  通常是实现里的 `#dispose(self)` 或字段逐一覆盖）。

### 4.17.5 临时值：提升（lift）

需要析构的临时值**无需显式绑定具名 `var`**——sema 在归一化 AST 里自动
把临时捕获提升为隐藏绑定（`$tmp$N`，`$` 名字空间见 §1.3），在其生命
终点插入真实析构。提升完全发生在 AST 层，执行器/引擎零感知。

**临时根判定**：调用或构造表达式（`make_thing()`、`.Res{v = 1}`）且
类型结果**非平凡**（需要析构，§4.17.1）。**捕获协议**（语句槽边界）：
临时根提升为 `var $tmp$N: T = <表达式>;` 插到语句前，语句后逆序
（LIFO，与 §4.17.3 同序）插入 `$dispose$T($tmp$N.&)`：

```clux
func work(): void {
    _ = make_thing();              // var $tmp$0: T = make_thing();
                                   // ... _ = $tmp$0; $dispose$T($tmp$0.&);
    var n = make_thing().count;    // 临时提升，n 从 $tmp 拷贝后即时析构
    var t = make_thing();          // 直通：t 直接 bind，作用域出口析构
}
```

裸调用语句按 §4.13 必须写 `_ = make_thing();`——丢弃检查与临时提升
叠加后，显式丢弃的非平凡临时仍自动获得析构（`_ =` 语句前插
`$tmp` 绑定、语句后插 dispose，`_ = $tmp$0` 保留在原语句位）。

- **槽直通**：`var` / `return` 的值槽**顶层单一**临时根不提升——`var`
  直接绑定（构造直通到 var 位，无二次拷贝），`return` 所有权随值转移；
  `foreach` 的 iterable 由脱糖（§2.7）直连 `$iter`。嵌套子树照常捕获。
- **`return` 物化**：捕获非空，或 return 值子树引用本 return 将展开的
  unwind 区间内待析构绑定（如 `return g;`——析构前插先于表达式求值同样
  use-after-dispose）时，先物化 `var $ret$N: T = <return 表达式>;`（引用
  判定为保守文本扫描，内层同名遮蔽的误判只导致多余物化：copy 语义等价
  + 钩子幂等，无害），析构后 `return $ret$N`。`$ret` 不析构（所有权
  流出）。`T` 取 return 值根的类型锚点（CALL / CONSTRUCT / 元组根），
  锚点缺失时按 unwind 登记项反查绑定类型；两者皆无的残余形态沿用裸
  形态并跳过析构（保守泄漏，保语义正确）。
- **惰性上下文不捕获**：`&&` / `||` / `?:` 的子表达式条件求值，提升即
  提前求值、破坏短路——整个惰性父节点解除捕获，其内临时值按引擎既有
  匿名值通道存活（v1 已知限制，不做自动析构）。
- **函数定义子树不捕获**：形参/捕获默认值在**调用点**求值，不在定义处。

**循环降维（零 flag 方案）**：cond/update（for 另含 init）含临时根的
`while` / `do-while` / `for` 统一降为 `for (;;)` + 段内 gate 块——临时在
gate 块内每轮声明、每轮析构（块每执行 push 新作用域），临时生命周期
封闭在轮次内，cond 求值次数与原语义一致：

- `while (C) B` → `for (;;) { gate(C); B' }`
- `do B while (C)` → `for (;;) { B'; gate(C); }`——原语义 `continue` 会
  再求值一次 cond，体内直接层 `continue` 语句前同构前插一份独立 gate
  （cond 假→析构→break 正确终止，真→落到 `continue` 回块顶正确继续）；
  `break` 无需前插（跳出循环本就不再求值 cond）。
- `for (I; C; U) B`：I 的临时物化到循环**外**（var 形态直通绑定）；
  C 有根时 gate 入 body 首（COND 槽空 = 恒真，§4.8）；U 有根时 gate
  块入 UPDATE 槽（`continue` 先走 update 再走 cond，对齐原语义）。

gate 块结构：`{ [vars]; if (C') {} else { [析构] break; } [析构]; }`。
早期构想的 `$first` flag 方案（隐藏运行期变量标记首轮）被否决：flag
把"首轮差异"编码为**运行期状态**，每次条件求值都要读写它；零 flag
方案把同样的差异编码为 **gate 块的作用域结构**——降维纯 AST 层，无
运行期代价，也无可忘置的标志位。

**foreach 元素逐轮析构**：var 形态且元素类型需要析构时，元素绑定与
`$iter` 登记进出口 unwind 链（§4.17.3）——元素在循环体水位之上、
`$iter` 之下：循环体每轮末尾由体块通道展开元素析构（元素是 copy，
析构的是拷贝而非容器成分）；体内任意深度的 `continue` / `break` 前由
块通道 unwind 到循环体水位（元素 + 体内绑定；`$iter` 不触发，出循环
后落到块尾显式析构）；深 `return` 沿全链 unwind（元素 → `$iter` →
外层）。裸名形态（每轮给外层既有绑定赋值）元素所有权不归循环，不
登记。

### 4.17.6 FFI 边界

C ABI 边界（`cfunc` / `extern` 的形参与返回类型）**拒绝非平凡类型**：
C 侧无法执行 clux 的生命周期协议（析构与拷贝构造都是钩子派发），出现即
编译错误。判定统一走平凡性推导（§2 类型系统）：class 值形态一律非平凡；
含 class 字段的 struct、含 class 变体/ 成员的 union 聚合非平凡；指针、
基础类型、切片视图平凡。**FFI 内部实现不禁止**——clux 侧实现的 FFI
包装函数内部可以操作非平凡值，但其公开签名必须平凡；跨边界传非平凡
数据只能经 `*void` 通道显式接管（见下）。匿名 variadic 尾参 `...`
无类型，不参与本条 trivial 逐位检查（§8.9）。

```clux
class Guard { ... func __dispose__(self: *Guard): void { ... } }
extern cfunc register_c(g: Guard): void;    // 编译错误：Guard 非平凡
extern cfunc register_c(p: *Guard): void;   // 合法：指针不拥有资源
```

**`*void` 平凡/非平凡通道**：`*void` 本身平凡（指针恒平凡），是非平凡
数据跨越 FFI / 线程边界的显式协议——擦除类型即用户显式接管生命周期，
与「指针生命周期照搬 C」一致。堆上创建 class 对象的完整模式：

```clux
extern lib libc from "*";
extern cfunc libc::malloc(size: usize): *void;
extern cfunc libc::free(p: *void): void;

// 出生：FFI 申请裸内存 → as 定型 → 手工调用构造函数
var p: *User = libc::malloc(#sizeof(User)) as *User;
p->__init__(...);

// 释放：手工调用析构钩子 → as 还原为 *void → FFI 释放
p->__dispose__();
libc::free(p as *void);
```

多线程等需要把 class 对象传出 clux 边界的场景同理：借由 `*void` 传递
（如 pthread 形参惯例），接收侧 `as` 还原后手工接管生命周期。

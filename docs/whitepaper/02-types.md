# 2. 类型

clux 的类型是静态的。类型本身也是表达式：类型表达式可以出现在类型位置，
也可以作为值参与 `#typeof`、`#sizeof`、泛型和编译期计算。

## 2.1 基础类型

```text
void    bool    str    usize
i8 i16 i32 i64
u8 u16 u32 u64
f32 f64
```

- `void` 只作为无返回值。`void` 永不 seal（§2.7 完整性契约），
  天然不完整——因此不能作为值类型，`*void` 也不能解引用。
- `bool` 是二值类型。
- `usize` 是独立的平台宽度无符号类型，不是 `u64` 或 `u32` 的别名。
- `str` 是 UTF-8 字符串值。
- 类型擦除边界是 `*void`（复合类型，非独立基础类型）：FFI 或显式
  类型擦除的无类型载荷由 `*void` 承载（C 风格吸收规则，见 §2.10）。

基础类型名不是关键字（§1.4）：与 identifier 合一，词法层按普通标识符
产出。内建类型在 global scope 以 type value 注册，
查找按一般标识符统一处理；但 sema 阶段会拒绝遮蔽这些类型名——
遮蔽内建类型是不合法的。

## 2.2 类型表达式

```clux
i32
User
Box[i32]
?i32
*User
[]u8
[4]i32
<i32, str>
func(i32, str) -> bool
cfunc(i32) -> i32
const i32
volatile u32
```

类型表达式可以嵌套：

```clux
?*Box[i32]
[4]?u8
func(*User) -> ?str
```

## 2.3 类型修饰

类型上有 `const` / `volatile` / `out` 三种修饰：

```clux
const i32
volatile u32
*const u8
[]volatile u32
*out u8          // 指针间接位 = 目标 must-init 契约（写前禁读 + 必写）
var x: out T = undefined;   // 局部 var 显式 must-init（离场前必须初始化）
```

`out` 是**类型限定符**（与 const/volatile 同层正交），表达「已分配未初始化」
的静态 must-init 契约——只在局部 `var` 声明与形参指针间接位两处合法。
它是**编译期标注**：检查期结束后整趟擦除（`*out T` → `*T`），
运行期值与擦除后类型同构——零标志零开销。详细规则见 §2.14。

指针和切片是**裸指针/视图**，没有所有权修饰。内存的生命周期与 C 一致，
由程序通过 FFI/库函数自行管理。

## 2.4 指针、切片、数组

```clux
*T         裸指针
[]T        切片
[N]T       长度 N 的数组
```

- `N` 是编译期整数表达式。
- 数组是值类型，长度属于类型。
- 切片是“指针 + 长度”的视图，不拥有元素；缓冲区由调用方管理。
- 对左值（变量 / 字段 / 下标 / 解引用）取切片产生指向**该对象自身存储**的视图：
  对同一对象取相同切片得到相同的下层指针，经切片写入会写回原对象。右值源
  （调用结果 / 字面量）没有稳定存储，其切片指向表达式产生的临时对象。
- 指针和切片指向的元素类型可以是 `const`。
- 指针可指向栈、堆或 FFI 内存，编译器不插入释放逻辑。

## 2.5 可选类型

```clux
?T
```

`?T` 要么是 none（零值），要么包含一个 `T`。

```clux
var x = #none(i32);   // x is ?i32{none}
var y = #some(i32, 3); // y is ?i32{3}
```

optional 的构造与查询全部通过内建函数完成：

```clux
#none(T)          // ?T{none}：构造无值（零值）
#some(T, v)       // ?T{v}：v 经 safe_cast 吸收到 T（如 *i32 吸收进 *void）
#is_none(x)       // 判空：none 返回 true
#take(x)          // 断言取值：some 返回载荷，none 是运行期错误
```

四个内建兼顾所有初始化位置（变量初始化、实参、返回值、字段初始化）：

```clux
func take(o: ?i32): i32 { return #take(o); }
take(#some(i32, 3));          // 实参
func give(): ?i32 { return #none(i32); }
```

`x.!` 是 `#take(x)` 的语法糖；`x.?` 是可选安全解包，上下文必须能处理无值。

optional 是独立类型，转换通道不穿透 optional 壁：`?*i32` 与 `?*void`
之间没有隐式或显式转换。`#some(T, v)` 在进入边界处做 safe_cast 吸收
（等价 `v safe_cast T` 后提升为 `?T`，如 `#some(*void, p)` 中 `p: *i32`
直接吸收）；恢复则发生在离开边界之后——先 `#take` 解包再 `as`。

## 2.6 元组

```clux
<i32, str>
<i32, i32, bool>
```

元组是值类型，元素按位置访问：

```clux
var t: <i32, str> = .<i32, str>{ 1, "a" };
var a = t[0];
```

## 2.7 函数类型

```clux
func(i32, str) -> bool
func|a: i32|(i32, i32) -> i32
cfunc(i32) -> i32
```

- `func` 是 clux 函数值，可以带捕获环境。**捕获列表是类型签名的
  一部分**：`func|a: i32|(i32, i32) -> i32` 与 `func(i32, i32) -> i32`
  是不同类型，两者不隐式互通（clux 没有语法级别的闭包擦除）。
- 捕获项按 `name: type` 写入类型；捕获项的**默认值**（`name: type = expr`）
  属于函数体定义，不参与类型判等。
- `cfunc` 是 C ABI 函数指针，没有捕获环境。
- `func` 与 `cfunc` 不隐式互通；需要 C 调用时使用 `cfunc(...)` 类型和
  `#cfunc_ptr(...)`。

## 2.8 类型别名

```clux
type UserId = u64;
type Handler = func(*Request) -> i32;
type Buffer[T] = []T;
```

别名是透明的；`UserId` 与 `u64` 是同一个类型。

## 2.9 泛型类型

```clux
Box[i32]
Map[str, User]
Result[i32, Error]
```

类型实参用方括号，不是圆括号。

## 2.10 类型转换

显式转换使用 `as`：

```clux
var n = 3 as i64;
var p = void_ptr as *u8;
```

clux 不进行隐式跨类型转换；整数和浮点字面量在上下文明确时可以按字面量类型
推断，但变量之间、聚合类型之间不会隐式转换。唯一的例外是类型擦除边界
（§2.1）：任何指针类型可以隐式吸收进 `*void`（C 风格，handle 不变）；
`*void` 转回具体指针必须显式 `as`。显式 `as` 在指针之间一律放行
（含不相关指针互转——显式转换是程序员担责通道）；指针与非指针之间
没有可定义的转换。`*void` 不可解引用：base `void` 永不 seal，
解引用会在完整性门禁处被拒绝。

## 2.11 类型运算

```clux
#sizeof(T)
#alignof(T)
#typeof(expr)
```

- `#sizeof` / `#alignof` 产生 `usize` 编译期值。
- `#typeof` 产生 `expr` 的类型值。
- `#sizeof` / `#alignof` 的操作数可以是任意**类型表达式**，包括泛型实例：
  `#sizeof(Cell[i32])`、`#sizeof(Matrix[i32, 3])`，以及泛型函数体内的
  `#sizeof(Cell[T])`（实例化之后它就是一个类型值）。
- 类型前缀形态同样合法：`#sizeof(*T)`、`#sizeof(**T)`、`#sizeof([]T)`、
  `#sizeof([N]T)`、`#sizeof(?T)`、`#sizeof(*const T)`、`#sizeof(const T)`。
  （指针/切片/数组/optional 的宽度与对齐按目标平台，见 §2.12。）

## 2.12 布局

- 基础类型的宽度由目标平台决定；`usize` 随平台。
- 数组是连续元素。
- struct 按字段声明顺序布局并遵守对齐。
- union / cunion / bitfield 的布局分别见对应章节。
- 跨 C ABI 的类型必须满足 C ABI 兼容规则。

## 2.13 类型判等的 coinduction 语义

类型判等与兼容沿类型图结构递归展开：struct 比字段表
（名+类型按声明序）；**class 以类型身份判等**——声明即身份，
结构相似不产生判等，与任何类型（含其他 class）的赋值要求类型
严格相等，构造与复制钩子（§3.15）是唯一转换通道；func 比
签名（捕获表+参数+返回类型）；指针比 base。递归类型的图里有环——
链表节点的 `next: *Node` 字段、方法签名首参指回自身
（如 `__deref__(self: *T) -> *T`）——两个同构但不同实例的类型比较时，
纯归纳展开会无限递归。

判等按 coinduction（bisimulation）处理：比较路径上再遇**同一对**类型
视为"假设相等"直接放行。类型图有限，最小反例必然在有限展开内出现，
内层的不等结果会沿比较路径传播——假设不会把不等判成相等。

- `equal` 是对称关系：回边按双向匹配（(A,B) 与 (B,A) 视为同对）。
- `extends` 是方向敏感关系：回边仅同向匹配；指针协变递归
  （`*D extends *B ⟺ D extends B`）由此接通。
- `extends` 的字段逐位比较用 `equal`（不变式，可变字段协变在写方向
  不健全）。**递归位因此不允许结构变异**：`struct IntList { next:
  *IntList; value: i32; }` 不 `extends` `struct List { next: *List; }`
  ——递归回环点要求结构同一。递归数据结构的变体节点用泛型表达：
  `List[T] { next: *List[T]; value: T; }`，由参数化而非子类型承担
  变化维度。

**平凡性在类型构造期推导、seal 后固化**（运行期零标志）：class 一律
非平凡；传递性地包含 class 成分（struct 的字段、`?T` 的载荷、
tag union 的 variant、`[N]T` 的元素、元组的成员）即非平凡，任意
嵌套深度递归判定。不含 class 成分的基础类型、指针、切片（`[]T`）、
函数值、纯数据 struct 平凡。"需要析构"谓词（§4.17.1）与 FFI 边界
非平凡门禁（§4.17.6）统一以此判定。

## 2.14 out 限定符——out 与 TDZ 解耦（US202612150001）

`out` 是完全类似 const/volatile 的**类型限定符**（静态契约轴）；TDZ
（`var a: T = undefined;` 引入、首赋值消解）是**动态初始化状态轴**——
两轴正交。out 只有两个合法位置：

- **形参指针间接位 `*out T`**：目标 must-init 契约——写前禁读 +
  必写（`.* =` 赋值或把指针**转传**给下一任 `*out T` 形参，二选一）；
- **局部 var 显式 out `var x: out T = undefined;`**：离场前（return /
  块结束）必须完全初始化（field-granularity 消解窗口）。

**访问契约三元组**——指针族三种修饰各锁一项访问权：

| 修饰 | 契约 |
|---|---|
| `*const T` | 禁写 |
| `*volatile T` | 禁优化 |
| `*out T` | 必写（must-init），写前禁读 |

**时序门：`out const T` 可组合**——首赋值即 const 锁定点：此前禁读，
此后读写皆禁，只能取址构造（`p.* = v` 一步到位）。这把"先构造后
冻结"压缩为单点时序，没有中间可变窗口。

**qualifier 传播**——out 经成员访问递归传导：
`t: out T ⟹ t.a: out i32 ⟹ t.a.&: *out i32`（const vtable field
槽位委托同款机制）；传播不放松读检查。

**兼容单向门与判等严格**——`*out T` extends `*T`（义务履行/降级出口）；
判等对 out 严格（`*out i32` ≠ `*i32`）；隐式 TDZ 变量的 `*T` 地址在
实参位经 `*T → *out T` 改写门放行（签名清除委托，单通道 `x.&`）；
其余方向一律编译错误，不产生隐式通道。

**封闭位置集**——`out` 只允许出现在：局部 `var` 声明、形参指针间接位。
判决看类型解析后的 type 对象结构（别名不可洗白）。禁止字段位、局部
`*out T` 指针、返回值位、容器元素位、`out` 叠加（`out out T`）。

**编译期标注擦除**：以上全部规则在检查期（帧内 DFA 状态机）执行，
检查期结束后专用擦除趟把 type 对象 out 标注位清零（`*out T` →
`*T`）——下游编译器与 VM 看到的类型里**不存在 out**。qualifier 字段
是 type_t 上的可清位，不携带任何运行期表示。

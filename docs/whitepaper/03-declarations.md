# 3. 声明

## 3.1 顶层结构

一个 `.cx` 文件可以包含任意顺序的顶层声明：

```clux
import foo from "foo.cx";
export func add(a: i32, b: i32): i32 { return a + b; }
struct User { name: str; }
test "Suite.Case" { assert(1 + 1 == 2); }
```

顶层声明之间不需要分隔符；声明末尾的 `;` 由各自语法决定。

### 3.1.1 声明与定义：严格源码序

任何名字（`var` / `func` / `struct` / `union` / `enum` / `type` 等）只在
**声明点或定义点之后**可见——clux 没有块级提升，也没有任何跨语句的隐式
前向可见机制。前向引用必须经**显式前向声明**表达：

- 变量：`var a: T = undefined;`（TDZ 化定义，§3.4；无初始化器语法
  `var a: T;` 已删除）；
- 函数：无体形态 `func g(p: T): R;`（§3.3）；
- 类型：无体类型语句，如 `struct B;` / `union U;` / `enum E: i32;` /
  `type A;`（非泛型形态，§3.5–§3.11）。**泛型不可前向声明**：泛型模板
  没有运行时地址，唯一消费通道是实例化，而实例化必须有体——无体泛型
  声明（struct/func/interface/type 四通道）一律报错。

无前向声明的前向引用一律报 `undeclared`（check / exec / comptime 三层
行为一致）。此源码序约束作用于声明语句、签名与初始化器位置；函数/
方法**体**的名字解析面向全模块已登记签名集——模块级 `func` 相互递归
天然成立（§3.3），体内引用后文模块级符号不属违约（显式前向声明在
此形态下是可选风格而非义务，cbe 输出 C 时由前置声明序按需合成 C
前向声明）；块级相互递归必须显式前向声明。


## 3.2 装饰器

声明前可以有一个或多个装饰器：

```clux
[[trace]]
[[metadata("role", "handler")]]
func handle(): void { ... }
```

语法：

```text
[[ <expr> ]]
```

装饰器适用于顶层 `var`、`func`、类型定义、struct / class 字段和 class 方法。
普通装饰器是值级包装；`metadata` 与类型装饰器是编译期标记。详见
[装饰器与元信息](09-metadata.md)。

## 3.3 函数

```clux
func name(a: i32, b: str): bool {
    return true;
}
```

语法：

```text
func <name> [<generic-params>] ( <params> ) : <return-type> { <block> }   // 定义
func <name> ( <params> ) : <return-type> ;                                // 前向声明（非泛型）
```

- 参数写作 `name: type`；函数参数**没有默认值**（闭包的捕获列表可以写
  `name: type = expr`，见下）。
- 返回类型必须显式写出；无返回值写 `void`。
- 函数体是块。
- **前向声明** = 无体形态 `func g(p: T): R;`：只声明名字与签名，不定义
  体；同名定义补完（签名不一致报错，重复定义报错）。声明后、定义前
  **调用合法**——静态层只交验签名，体执行延迟到运行期调用点；前向声明
  后全编译单元无定义由检查期报错。局部/嵌套 `func` 同理：块级相互递归
  由显式前向声明表达。**泛型函数不可前向声明**：泛型模板没有运行时
  地址，唯一消费通道是实例化，而实例化必须有体——无体泛型声明
  （`func g[T](x: T): T;`）报 "cannot be forward declared"。
- **模块级相互递归天然成立**：模块级 `func` 定义 = 签名安装 + 体延迟
  执行，后定义的函数在运行期调用点可达——`func a() { b(); }` 与
  `func b() { a(); }` 无需前向声明。
- 函数值/匿名函数：

```clux
var f = func(x: i32): i32 { return x + 1; };
```

- 带捕获的闭包（`|...|` 是捕获列表）：

```clux
var f = func |(offset: i32)| add(x: i32): i32 {
    return x + offset;
};
```

捕获项有两种形态，可逐项混用：

- **裸名** `|x, y|`：仅标识符，捕获类型从定义点作用域现值推断；
- **括号形态** `|(x: i32 = 123), (y: i32 = 234)|`：带类型标注或默认值时使用，
  括号**逐捕获**包裹——其作用是隔离捕获表达式内可能出现的 `|`，防止与
  捕获列表闭合符冲突（例如 `|n, (m: i32 = n | 1)|` 中的位或运算）。

捕获项可以带默认值（函数参数不可以）：

```clux
var g = func |(offset: i32 = 10)| add(x: i32): i32 {
    return x + offset;
};
```

- 闭包的前向引用经 var 声明形态表达：先 `var f: func |捕获表|(): R;`
  声明，后文 `var f = func |...| ...;` 定义。捕获保持**定义点快照**语义：
  捕获的名字必须在闭包定义点已定义——单向后向捕获（引用源码序后文才
  定义的名字）报错，需要时先写 var 前向声明；相互捕获被签名判等拒绝。

- 泛型函数：

```clux
func id[T](x: T): T { return x; }
```

- 方法：struct 内的 `func`，第一个参数是接收者：

```clux
struct Counter {
    value: i32;

    func add(self: *Counter, n: i32): void {
        self.value += n;
    }
}
```

实例方法用 `c.add(1)` 调用，静态方法用 `Counter::add(c, 1)` 调用。实参校验与
普通函数调用相同：数量必须匹配，每个实参必须能隐式转换到形参类型
（`func` 形参接受 `cfunc` 实参时自动包装）。

接收者同样按 `self` 形参参与隐式转换：值接收者先取地址（保留 `const` /
`volatile`）再比较。因此 `*T` → `*const T`、`T` → `*const T`、`*T` → `*T`
合法；`*const T` / `const T` 调用 `self: *T` 的方法会被拒绝（不得丢限定），
指针接收者调用值 `self` 形参也会被拒绝（需显式解引用）。

## 3.4 变量

局部变量：

```clux
var x: i32 = 1;
var y = 2;              // 类型推断
var z = #none(i32);
var u: i32 = undefined; // 未初始化
```

全局变量：

```clux
var counter: i32 = 0;
```

语法（定义 / 声明）：

```text
var <name> [':' <type>] '=' <expr> ';'   // 定义
var <name> ':' <type> ';'                // 声明
```

变量声明与定义分离（§3.1.1）：

- **声明** `var a: T;`：必须有类型标注（`var a;` 报错）；注册名字与类型，
  值处于 TDZ（未定义态）；同名重复声明报错。
- **定义** `var a: T = init;` / `var a = init;`：定义时类型可省略（按初值
  推断）；对已声明的名字，首个定义即首赋值，推断类型须与声明类型一致，
  重复定义报错；声明后从未定义由检查期 definite-assignment 报错。
- **TDZ 边界**：声明到定义之间的引用是 TDZ 违约——检查期 DFA 报
  `use of undefined value`，漏网处由运行期消费检查兜底。
- 显式 `undefined` 初始化（`var u: i32 = undefined;`）同样产生 TDZ 值。

**全局（模块级）`var` 的初始化器必须是编译期可知表达式**（C 静态存储期
初始化规则，`initializer element is not constant` 的对应物）：允许字面量、
`comptime` 常量引用、函数名（C 地址常量 `int (*f)(void) = g;` 的对应物）、
算术/位/比较运算（含一元负号）、取地址 `.&`（C 地址常量——不读操作数的
值、只取符号地址；操作数必须是**源码序在前的已声明/已定义名字**：
`var a = b.&; var b = 1;` 中 `b` 未声明报 `undeclared`，补 `var b: i32;`
前向声明后通过——等价 C `int *a = &b; int b = 1;` 里的合法写法是先写
`int b;` 再取址；互引用指针模式 `var a = b.&; var b = a.&;` 不可表达，
报 `undeclared`。单语句自引用合法：`var a: *i32 = a.&;`（C
`int *a = &a;` 的对应物，须带类型标注））与
元组/构造聚合；**值形态**引用普通模块 `var`、函数调用、下标、成员访问、
三元、内置函数等运行期求值形态一律拒绝（`var a = b; var b = 1;` 直接
报错——需要按值引用他名时用 `comptime` 常量）。`comptime var` 不适用此
白名单，其初值由编译期求值器独占校验（§3.4.1）。

编译期变量：

```clux
comptime var LIMIT: const u32 = 32;
```

`comptime var` 同样支持声明/定义分离：`comptime var a: T;` 声明（登记
类型、不折叠），后文 `comptime var a = init;` 定义（求值后折叠进引用
点）。声明后、定义前引用是**编译期 TDZ**，语义期直接报错——
`comptime var a: i32; comptime var b = a; comptime var a = 1;` 中 `b`
的初值引用在 `a` 定义点之前，报错。

### 3.4.1 编译期求值范围

`comptime var` 的初始化器、`comptime func` 的调用点，以及常量槽位（数组边界、
`type` 别名右手、枚举值、`static_assert` 条件、`#slice` 长度等）由编译期求值器
执行。可用的数据与操作：

- 标量、`str`、数组、元组、`struct`、tag `union`、`cunion`、`?T`、切片；
- 字段读写（含嵌套字段与指针自动解引用 `p.field`）、tag `union` 的 `is`
  判定与成员读取、`?T` 的 `#take` 解包与 `#is_none` 判空；
- `x.&` / `p.*`、数组 / 切片 / `str` 的切片表达式 `a[lo:hi]`、
  `#slice(ptr, len)`（切片视图）、`#data(x)`（首元素指针）与 `#take_opt(x)`
  （移出 optional 载荷并把源置 none）；
- 实例方法调用（含泛型方法）与静态方法调用：值接收者得到副本，`*T` 接收者直接
  修改接收者的存储；
- 错误处理语法糖 `x.?` / `x.!`（result struct 协议 `ok()` / `value()` /
  `error()` / `panic()`）：`x.?` 失败时执行 `return of_error(...)`，`x.!` 失败
  是编译期 panic（诊断，不是运行期 abort）；
- 复合值可继续参与运算（`==` / `!=` 按字段比较），结果可作编译期常量使用。

不在编译期求值范围内：通用堆分配、任意 FFI 调用、依赖运行期状态的表达式；
`#cfunc_ptr(f)`（C 函数指针没有编译期表示）与 `#panic(msg)`（编译期直接报错
而不是运行期终止）会被明确诊断。
`#data(x)` 返回的指针指向**编译期存储**，只能在同一段编译期求值内使用；
指针不得逃逸出其所属存储块的生命周期（与运行期的悬垂指针同义）。逃逸后的
解引用是编译期错误（`ctfe: use-after-free`），不会读到已释放的存储：

```clux
comptime func bad(): i32 {
  var p: *i32 = undefined;
  { var x: i32 = 5; p = x.&; }   // x 的存储随块退出释放
  return p.*;                     // 编译期错误：use-after-free
}
```

该检查覆盖编译期求值器里所有**能承载地址的写法**：`x.&`、`#data(x)`、
`#slice(ptr, len)`、切片表达式 `a[lo:hi]`（含在逃逸切片上再切片）以及 `*T`
接收者。clux 不提供指针算术与指针下标（`p + 1`、`p[i]` 都是编译错误），指针
只能整体传递，因此不存在"算出来的地址绕过检查"这条路径；按元素访问必须先得到
切片，而切片基址总是在解引用前校验。

## 3.5 结构体

```clux
struct User {
    name: str;
    age: i32;
}
```

struct 是**纯数据记录**：只含数据字段与 `...` 嵌入。方法、属性
（`var x: T = ...;` 静态值）、嵌套类型声明属于 class（§3.5.1）——
struct 声明中出现 `func` 成员、属性或子类型 → 语法层报错（三表能力
已删除，带行为与不变式的记录改用 class）。struct 全部成员公开、无
可见性：`pub` 于 struct 成员必须报错。

struct 的鸭子互赋维持既有语义：struct↔struct 按字段表判等兼容；
class 以类型身份参与类型系统，**退出鸭子判定**（class 间赋值要求类型
严格相等，见 §2.13）。含 class 字段的 struct 自动非平凡（平凡性由
类型构造期推导），互赋执行走非平凡递归通道（class 字段经其钩子）。
**跨型鸭子互赋**（2026-12-08 裁决）：赋值两侧均为 name-form 且字段表
判等（字段名/类型声明序一致）的**异名** struct 非平凡互赋，改写为跨型
合成函数 `$assign$<dst>$<src>(left.&, right.&)`——合成体跳过两侧宿主
钩子、纯按字段转交（class 字段经其 `__assign__` 全局化钩子、非平凡
嵌套 struct 递归、平凡字段直赋）。非平凡只在具体的字段上要求严格相等，
宿主类型名可不同：`var a: T = ...; var b: U = ...; a = b;`（T/U 字段表
一致、其中含 class 字段）合法且逐字段转交，不再整块拒绝。

语法元素：

- 字段：`name: type;`
- 嵌入：`...Base;`（嵌入域分野，见下）
- 泛型：`struct Box[T] { value: T; }`
- **类型前向声明**：无体形态 `struct B;` 注册不完整类型，定义补完；
  声明后、定义前**指针位置可用**，值位置报 `incomplete type`；
  前向声明后全编译单元无定义由检查期报错。
- **泛型不可前向声明**：泛型模板没有运行时地址，唯一消费通道是
  实例化，而实例化必须有体——无体泛型声明（`struct B[T];` /
  `struct Array[N: usize];` 等）报 "cannot be forward declared"，
  func/interface/type 泛型通道同此规则。
- **自引用豁免（单语句内）**：struct 声明进入时先注册本名字的类型壳
  （不完整态）供成员引用——`struct S { next: *S; }` 指针自引用合法；
  值位置自引用（`s: S;` 成员）报 `incomplete type`。这是单条声明语句
  内的注册前探，不是跨语句提升。

**`...` 嵌入域分野**：

- struct `...` 嵌入 **struct** → 合法：任意位置，纯展开（被嵌入字段
  平铺进宿主，宿主仍可鸭子互赋）。
- class `...` 嵌入 **struct** → 合法：数据复用，字段平铺展开
  （`class C { ...S; }`，S 为 struct）。
- 任意宿主 `...` 嵌入 **class** → **编译报错**：class 有类型身份与
  钩子协议，不能被平铺消解。

字段可以带装饰器：

```clux
struct User {
    [[metadata("unit", "px")]] x: i32;
}
```

字段元信息属于 struct / class；方法元信息属于 class。

### 3.5.1 类（class）

```clux
class User {
    pub name: str;
    age: i32;                 // 无 pub 前缀 = 私有

    var count: i32 = 0;       // 属性：类型命名空间的全局值，必须初始化器

    func rename(self: *User, n: str): void { self.name = n; }
    func create(n: str): *User { return User{ n, 0 }.&; }
}
```

class 是**带不变式与行为**的记录：以**类型身份**参与类型系统（声明即
身份，结构相似不产生判等），退出鸭子互赋判定。方法、属性、嵌套类型
声明、生命周期钩子、可见性都属于 class——这些成员出现在 struct 声明
中是语法错误（§3.5）。

**字段与属性语法二分**：

- 字段：`x: i32;`——实例存储，无 `var`、无初始化器，按声明序进入
  合成 `__init__` 签名。
- 属性：`var x: T = init;`——必须初始化器，求值为类型命名空间里的
  全局值（编译期平铺为 `C$x`）；方法是一种特殊属性（平铺为普通函数）。
- member_call 因此呈双形态：字段取值 `o.x` 与方法调用 `o.m(args)`。

**可见性（二元制）**：`pub` 前缀公有，无前缀默认私有；没有 protected。
私有成员仅类内可见。**构造点开放**：类外构造 `.C{...}` 可以经
`__init__` 参数传入私有字段初值——这是类外触达私有字段的唯一通道。

**构造协议**：class 具名字段构造 `.C{.x=1}` 报错；位置式 `.C{1, 2}`
等价于 `__init__` 调用。无显式 `__init__` 时合成默认构造：全部字段
按声明序作参数。匿名构造 `.{...}` **不能**赋给 class 目标（class 退出
鸭子判定，§3.15.5）——class 的唯一出生通道是显式 `.C{...}`。

**生命周期钩子默认合成**：`__init__` / `__init_copy__` / `__assign__` /
`__dispose__` 无显式定义时按声明自动合成；合成语义递归——class 字段
经其对应钩子，全非 class 字段退化为 memcpy / 无操作。class 因此恒为
非平凡类型（§3.15.5 平凡性）。

**extends 复用**：仅 `class D extends B { ... }`（class extends class），
编译期把基类成员**迁移**进子类——同名方法覆盖合法（子类胜）；同名
属性遮罩合法（子类后写者胜）；同名字段 / 子类型声明冲突报错。没有
运行期父子类概念，继承只是声明期的成员复用。

**extends 门禁**（2026-12-08 裁决收口）：

- **声明不带 extends**：`class A;` 只是前置占位协议，不携带继承信息；
  `class A extends B;`（无体声明带 extends）parser 层直接拒绝——壳上
  extends 是环与不完整类型的静默绕过通道。
- **基类必须是有体定义**：extends 宾语须为已定义的完整 class（前向
  声明壳不能作基类），语义期报错。
- **结构禁环 + 深度上限**：extends 链上环（自环或链环）语义期报错；
  链深度上限 64（静态栈防御），超限报 "extends chain too deep"。

class 支持泛型（`class Box[T] { ... }`）、前向声明与单语句内自引用
豁免，规则与 struct（§3.5）同构。

### 3.5.2 方法调用与魔法方法

**方法就是类型命名空间里的普通函数**。实例调用是语法糖：

```text
a.b(args)  ⇒  #typeof(a)::b(a.&, args)     // a 是 class 值
a.b(args)  ⇒  #typeof(a)::b(a,    args)     // a 已经是指针
```

因此 `self` 只是首参的约定名字（不是关键字），没有"实例方法/静态方法"的
声明区分；`a.b()` 传的是 `a.&`，形参写成值类型时会在调用点因 `*T → T`
不兼容而被普通实参规则拒绝。`T::b(a, ...)` 静态调用不插入接收者。

class 成员方法名可以写成 `__name__`（**魔法方法**）：它把该类型上的原生语法
位置改写为上面这套普通方法调用。魔法方法只能声明在 class 上（struct 声明
魔法方法是语法错误）。完整清单、签名要求、派发规则与限制
见 [§3.15 魔法方法](#315-魔法方法)。

## 3.6 枚举

```clux
enum Color: u8 {
    Red = 1,
    Green = 2,
    Blue = 4,
}
```

语法：

```text
enum Name : Underlying { Variant = value, ... }
```

`Underlying` 必须是整数类型或 `str`；variant 值是编译期常量（整数或字符串），类型须与 `Underlying` 一致。

无体形态 `enum E: i32;` 是类型前向声明（§3.5 同构）——**必须携带底层
类型**（底层类型是签名一部分）；定义补完，声明与定义的底层类型必须一致，
前向声明后无定义由检查期报错。

## 3.7 tag union

```clux
union Shape {
    circle: Circle;
    rect: Rect;
}
```

`union` 是带 tag 的联合体：同一时刻只有一个 member 有效。

无体形态 `union U;` 是类型前向声明（§3.5 同构：声明后定义前指针位置
可用、值位置报 `incomplete type`）；单语句内自引用豁免同样成立，如
`union U { A *U; }`。

## 3.8 C union

```clux
cunion Value {
    i: i32;
    f: f32;
}
```

`cunion` 没有 tag；所有 member 共享偏移 0，用于 C ABI 布局。

## 3.9 位域

```clux
bitfield Flags: u32 {
    a: 3;
    b: 5;
}
```

详见[位域](10-bitfields.md)。

## 3.10 interface

```clux
interface IWriter[W] {
    func write(self: *W, data: []u8): void;
}

class File implements IWriter[File] {
    func write(self: *File, data: []u8): void { ... }
}
```

接口是编译期约束，不产生运行期对象。约束的满足条件是**结构**的：类型只要提供接口要求的全部成员（名字与签名一致）即满足，**不要求**显式写 `implements I[...]`；`implements` 是可选的显式断言（写了同样会被逐项检查，缺失或签名不符即报错）。满足域**仅限 class**——行为成员（方法）只存在于 class，struct 是纯数据记录、无行为可约束，作为约束满足者报约束不满足（§6.5）。

## 3.11 类型别名

```clux
type UserId = u64;
type Buffer[T] = []T;
type Callback = func(i32) -> void;
```

别名透明；泛型别名按实参实例化。

无体形态 `type A;` 是别名前向声明：注册占位壳（不完整类型，指针位置
可用、值位置报 `incomplete type`），定义 `type A = T;` 原地补完
（补完后 `A` 即目标类型本身）；前向声明后无定义由检查期报错。

## 3.12 import / export / reexport

```clux
import foo from "foo.cx";
import bar from "bar.cx";
export func api(): void { ... }
export * from "other.cx";
```

- `import <alias> from "..."` 引入模块命名空间。
- `export` 把声明加入当前模块导出表。
- `export * from` 转发另一个模块的导出。

## 3.13 extern / FFI

动态库声明：

```clux
extern lib crt from "msvcrt";
```

外部 C 函数：

```clux
extern cfunc crt::puts(s: *const u8): i32;
```

只有 `cfunc` 能作为外部 C 函数声明：clux `func` 使用 env-first 的 clux
调用约定，不能作为 C ABI，因此 `extern func ...;` 会被明确拒绝（它不再
是 `extern cfunc` 的等价写法）。

外部数据符号：

```clux
extern var crt::errno: i32;
```

C ABI 函数定义：

```clux
cfunc callback(x: i32): i32 { return x + 1; }
```

`cfunc` 没有捕获环境，不能泛型，不能带捕获列表。

**声明层非平凡禁令**：`cfunc` / `extern` 函数签名的形参与返回类型拒绝
非平凡类型（class 值形态、含 class 成员/变体的聚合等）——C 侧无法执行
clux 的生命周期协议，出现即编译错误。判定统一走平凡性推导；FFI 内部
实现（clux 侧包装函数的函数体）不禁止操作非平凡值，但公开签名必须
平凡。非平凡数据跨边界只能经 `*void` 通道显式接管（见 §4.17.6 与
§5.11）。

## 3.14 test 块

```clux
test "Suite.Name" {
    assert(1 + 1 == 2);
}
```

顶层 `test "..."` 是测试声明；见[测试](11-testing.md)。

## 3.15 魔法方法

class 成员方法名可以写成 `__name__`（**魔法方法**），仅限下表内的名字；未知的
`__*` 方法名报错。魔法方法把该类型上的原生语法位置**改写为普通方法调用**
（改写形式见 §3.5.2），因此没有额外的调用协议：它就是一个普通方法。

### 3.15.1 派发规则

- 派发只发生在**前导操作数**上，且仅当它是 class。指针、`?T`、数组、切片、
  `str` 等接收者**不**自动解引用去派发（要派发就先显式解引用）。
- 内建类型有既有语义时永远优先：`i32 + i32`、`[N]T` 下标、`#len(str)` 等不会
  找魔法方法。
- 二元魔法方法的**右操作数按指针传**（`rhs: *const R`，零拷贝）：`a op b`
  ⇒ `#typeof(a)::__op__(a.&, b.&)`；`b` 不是左值时先物化临时副本。
- 魔法方法**可以是泛型**：派发点生成的是普通方法调用，按实参推断并实例化
  （`a + 5` ⇒ `a.__add__(5.&)` 推断出 `U = i32`）。clux 没有重载，
  泛型 + `comptime if` 就是重载的表达方式；聚合内部的判等同样有实参调用点，
  泛型 `__eq__` 在那里也会正常实例化。
- 静态调用 `T::__op__(x, ...)` 当然也可以直接写，它就是普通方法调用。

### 3.15.2 方法表

| 语法 | 方法 | 签名要求 |
|---|---|---|
| `a + b` `- * / %`，`& \| ^ << >>` | `__add__ __sub__ __mul__ __div__ __mod__`，`__and__ __or__ __xor__ __shl__ __shr__` | `(self: *const T, rhs: *const R) -> V` |
| `-a` / `!a` / `~a` | `__neg__` / `__not__` / `__bnot__` | `(self: *const T) -> V`（`__not__` 必须 `bool`） |
| `a == b` / `a != b` | `__eq__` | `(self: *const T, rhs: *const R) -> bool`；`!=` 自动取反 |
| `a < b` `<=` `>` `>=` | `__lt__` `__le__` `__gt__` `__ge__` | `(self: *const T, rhs: *const R) -> bool`，各自独立不互相推导 |
| `a[i]` | `__index__` / `__const_index__`（const 矩阵成对，见 §3.15.5） | `(self: *const T, i: I) -> R`；`R` 必须可解引用（`*U` / `*const U` / 带 `__deref__` 的 class） |
| `a[lo:hi]` | `__slice__` / `__const_slice__`（const 矩阵成对，见 §3.15.5） | `(self: *const T, lo: usize, hi: usize) -> S`；两个边界总是有实参 |
| `#len(a)` | `__len__` | `(self: *const T) -> usize` |
| `a.x` / `a.m()` / `a.*` 的回退 | `__deref__` / `__const_deref__` | `(self: *T) -> *T2` / `(self: *const T) -> *const T2`；返回值必须可解引用（`*U` 或再带 `__deref__` 的 class）。双钩子按 const 矩阵选择（见 §3.15.5），语义对标 C++ `operator->`（链式递归推进） |
| 真实析构的钩子段（自动析构 / `#dispose`） | `__dispose__` | `(self: *T) -> void`（**析构钩子**，不是完整析构：钩子先执行，编译器随后补全字段递归析构；见 §4.17）。self 保持 `*T`——构造系门禁只约束 `__init__` / `__init_copy__`（§3.15.5a） |
| `a = b;`（赋值） | `__assign__` | `(self: *T, rhs: *const R) -> void`；self 保持 `*T`（赋值目标是已构造对象，构造系门禁只约束 `__init__` / `__init_copy__`，§3.15.5a）；**初始化**（`var` / 实参 / 返回值 / 字段）不派发，见 `__init__` |
| `.T{args}`（位置式构造） | `__init__` | `(self: *out T, ...任意参数...) -> void`；`.T{args}` = 目标位 `undefined` + init（到位构造，§3.15.5）。class 一律禁具名字段构造（`.T{ .x = 1 }` 报错），具名填充仅限 struct 目标（§5.10）。**只有恰好一个非 `self` 形参时**，所有初始化位置（`var a: T = x`、实参、返回值、字段初始化）都改写成 `T::__init__(target.&, x)`；**同类型**源走 `__init_copy__` 而非 `__init__`（见下） |
| `x(args)`（调用） | `__call__` | `(self: *T, ...任意形参...) -> R`；形参与返回类型由实现者决定。被调用者类型是带 `__call__` 的 class 时派发；函数值 / 闭包的调用路径不受影响 |
| 同类型初始化（`var b: T = a;` / 实参 / 返回值 / 字段） | `__init_copy__` | `(self: *out T, src: *T) -> void`；固定签名，形参是**指针**，所以"参数传递 = 构造"不会自递归。初始化位置把源作为**地址**传入（与 `__assign__` 的 rhs 对齐），构造里可以置空源对象 ⇒ move。没有它时同类型初始化保持 **memcpy 位拷贝**——clux 数据严格兼容 memcpy，copy 指针字段造成的 UAF / double-free 由实现者自己负责；move-only 类型只需提供 `__init_copy__` 并在实现里置空源对象 |

### 3.15.3 运算符

```clux
class Vec2 {
    x: i32;
    y: i32;

    func __add__(self: *const Vec2, o: *const Vec2): Vec2 {
        return .Vec2{ self.x + o.x, self.y + o.y };
    }
    func __eq__(self: *const Vec2, o: *const Vec2): bool {
        return self.x == o.x && self.y == o.y;
    }
}
```

`__eq__` 是该**类型的相等性定义**：聚合内部的判等（`?T` 载荷、`[N]T` 元素、
其他 class 的同类型字段、union 载荷）同样调用它，而不是整块 `memcmp`。
实现上 `a == b` 在编译期（sema mount 挂载）固化为普通函数调用：类型定义了
`__eq__` 就直接调钩子；没有 `__eq__` 的 struct/class 按需合成内部函数
`T$$eq(a.&, b.&)`，函数体逐字段 / 逐元素 / 按 tag 展开，嵌套字段递归同
规则（有 `__eq__` 调钩子、指针字段按地址比较），叶子比较仍走同一条糖。
固化产物进入编译期求值与 C 后端时都是普通调用形态，运行期无判等派发。
没有 `__eq__` 的类型保持逐字段比较（结构体不整块 `memcmp`：C 的 padding
内容不确定）。

### 3.15.4 下标与切片

- `a[i]` 等价于 `(#typeof(a)::__index__(a.&, i)).*`：`__index__` 返回指向元素的
  指针 `R`，编译器再补一步解引用产元素视图，读 / 写 / 复合赋值都作用于该视图
  （写穿由通用 assign 完成）；返回 `*const U` 即只读；`R` 为带 `__deref__` 的
  class 时复用访问回退链产视图。越界检查由 `__index__` 自己决定（可直接
  `#panic`）。派发只发生在前导操作数为 class 时（内建 `[N]T`/切片下标语义
  永远优先）；`__index__` 派发是一次性的，不在链上递归推进。
- **const 矩阵（与 `__deref__` 成对同款）**：非 const 接收者优先
  `__index__`，仅有 `__const_index__` 时降级调用（加 const 安全方向）；
  const 接收者仅认 `__const_index__`，仅有 `__index__` 时报错（丢 const
  撕毁写保护）；双钩子皆缺则保留原下标错误（链断，不是硬错误）。
- `a[lo:hi]` 等价于 `#typeof(a)::__slice__(a.&, lo, hi)`，结果**不再**额外解引用
  （`__slice__` 直接返回值，通常是 `[]T`）。派发规则与 `a[i]` 同款：只发生在
  前导操作数为 class 时（内建切片语义永远优先），一次性派发，不在链上递归
  推进。
- `__slice__` / `__const_slice__` 按 **const 矩阵**选择（与 `__index__` 成对
  同款）：非 const 接收者优先 `__slice__`，仅有 `__const_slice__` 时降级调用
  （加 const 安全方向）；const 接收者仅认 `__const_slice__`，仅有 `__slice__`
  时报错（丢 const 撕毁写保护）；双钩子皆缺则保留原切片错误（链断，不是硬
  错误）。
- `__slice__` 的两个边界实参**一定有值**：省略下界时为 `0`，省略上界时为
  `#len(a)`，所以省略上界要求该类型实现 `__len__`，否则报错。两个缺省值在
  切片回退通道内补全——`#len(a)` 是一次 `__len__` 单钩子调用（self 加 const
  安全吸收），运行期真实求值；check 影子层取其返回类型 shadow 同构推进。
- 两个边界形参的类型必须是 `usize`（与原生切片一致）。源码里的整数字面量边界
  会自动补上 `usize` 后缀，`x[1:3]` 无需写成 `x[1usize:3usize]`；非字面量边界
  若是别的整数类型需显式 `as usize`。

```clux
class Window {
    data: [4]i32;

    func __len__(self: *Window): usize { return 4usize; }

    func __slice__(self: *Window, lo: usize, hi: usize): []i32 {
        return self.data[lo:hi];
    }
}

var w: Window = .Window{ .[4]i32{ 1, 2, 3, 4 } };
var all: []i32 = w[:];     // ⇒ w.__slice__(0, #len(w))
var mid: []i32 = w[1:3];   // ⇒ w.__slice__(1, 3)
```

### 3.15.5 访问回退与生命周期

- `__deref__` / `__const_deref__` 是 `.` 成员访问（读 / 写 / 调用）、
  `a.m()` 方法名单 miss 与 `.*` 的回退：直接成员永远优先；语义对标 C++
  `operator->`——`p.x` 等价 `(p.__deref__()).x`，链式递归推进，链上每个
  类型都必须能给出指针（自动补一步解引用）或再下一个钩子；环或超深
  报错（深度默认 8，环境变量 `CLUX_MAGIC_DEREF_DEPTH`（0..31）覆盖，
  `0` 表示禁用整条展开；命令行 flag `--magic-deref-depth` 待 `cmd
  run/test` 实装后接入）。
- **const 矩阵（钩子选择按接收者 const 状态单向门）**：clux 没有重载，
  const 场景返 const、非 const 场景返非 const 无法用单钩子表达，故成对
  提供双钩子：
  - 非 const 接收者优先 `__deref__`；仅有 `__const_deref__` 时**降级**
    调用之（`*T` 经安全转换吸收为 `*const T`——加 const 是安全方向）；
  - const 接收者仅认 `__const_deref__`；仅有 `__deref__` 时**报错**
    （丢 const 会撕毁写保护，与 C++ const 原则同向：加 const 放行、
    丢 const 拒绝）；
  - 双钩子皆缺：链断（回退到常规错误报告，不是硬错误）。
  `__index__` / `__const_index__` 与 `__slice__` / `__const_slice__` 都按同款
  矩阵选择（见 §3.15.4），差异仅在派发是一次性的（无链式推进）。
- 链上钩子调用是真函数调用：`self` 形参与其余实参（如 `__index__` 的
  `i`、`__slice__` 的 `lo`/`hi`）都按 C++ const 原则交验——恒等直过、
  安全方向 safe_cast 吸收、
  不安全方向拒绝，与 `a.m()` 的 `self` 通道完全一致（check 影子层与
  exec 的交验诊断逐字一致）。
- `__dispose__` 是**析构钩子**，不是完整析构。类型的**真实析构** = 钩子
  （若有）先执行 + 逆声明序递归析构"需要析构的字段"。自动插入（§4.17）
  与手动 `#dispose` 调用的都是真实析构。
- `#dispose(x)` 是**手动**析构内建（`#name` 形式，不占普通标识符命名空间）。
  实参按**地址**接收（零拷贝，不触发 `__init_copy__`）：`x` 是左值时自动
  取址，`x` 是指针（`*T`）时直接作用于目标——这使它对堆对象
  （`#dispose(boxed);`）与栈对象（`#dispose(v);`）同样可用。目标类型
  （实例化后）**需要析构**（谓词见 §4.17）就执行其真实析构，否则**静默
  无操作**（实参仍会求值）。所以泛型容器可以直接写
  `#dispose(self.item);` 而不需要为"有析构/没析构"的元素类型各写一份代码。
  语言**不做**重复释放的静态检查：重复安全性由类型自身状态保证（典型：
  钩子释放后把资源句柄置 `none`，真实析构对"空"值天然无操作），见 §4.17.3。
- `__assign__` 只在**赋值语句**上派发：`target = value` ⇒
  `target.__assign__(value.&)`；初始化（`var`、参数、构造字段、返回值）不派发。
- **构造源形态二分（到位构造 vs 匿名物化）**：var / return / 实参槽的**到位
  构造源必须是显式类型化构造 `.T{...}`**——直接在目标位逐槽构造，`var a: A = .A{...}`
  是 `A::__init__` 在 `a` 的位置上构造，仅 `__init__` 一次，`__init_copy__` /
  `__dispose__` 不触发。**匿名构造 `.{...}` 一律物化为匿名值**走完整值语义
  三连——「①临时出生（class 字段槽经其 `__init__`）→ ②复制到目标位（经
  `__init_copy__`）→ ③临时析构（经 `__dispose__`）」，**不再铺平到位**：匿名
  形态的语义就是「造一个值再用它」，必经完整值生命周期（匿名对象的代价）。
  匿名值只经鸭子互赋兼容 struct / tuple 目标（§2.13）；class 退出鸭子判定，
  **匿名构造不能赋给 class 目标**——class 的唯一出生通道是位置式 `.C{...}`。
  平凡复合下铺平与两阶段无观察差异（无钩子），实现层保持自由。
- **匿名位置构造源按字段分流（2026-12-08 裁决）**：匿名位置构造
  `.{a, b, ...}`（元素为常量 / 已有值 / 嵌套构造，**不含再嵌套的匿名
  构造**）赋给 struct 宿主时，按宿主 `__init_copy__` 能力分流——
  - 宿主定义了用户 `__init_copy__`：维持匿名物化三连（ANON_COPY，
    ①临时出生 → ②`__init_copy__` 复制 → ③临时析构），用户钩子语义优先；
  - 宿主**未定义**用户 `__init_copy__`：退化为**逐字段构造**
    （ANON_FIELDS）——目标位 `undefined` 初始化后按声明序逐字段落位：
    平凡字段直赋；class 字段经其 `__init__` / `__init_copy__` 在字段位
    正确构造；非平凡 struct 字段经合成 `$copy$F` 转交。含 class 字段的
    非平凡 struct 由此接受 `.{123, .C{456}, 234}` 这类非平凡鸭子形态的
    匿名位置源——**非平凡只在具体的字段上要求严格相等**，不再整块拒绝
    （整块 memcpy 会绕过 class 字段的钩子，退化按字段分头走正确性通道）。
  资格不满足（元素数与字段数不匹配、嵌套匿名构造等）时落回既有
  nonamed 具名化通道（空壳 `struct nonamed$N {}` + 位置元素保留）。
  具名位置构造 `.T{...}`（`T` 为无 `__init__` 钩子的 struct）维持既有
  拒绝语义（按 mixed 报错），不在分流范围。
- **钩子选择按"目标类型能力 × 源形态"判定**（`T` = 目标类型，`V` = 构造/源
  类型；钩子存在性在**实例化后的类型**上判定，泛型逐实例精确）：

  | 源形态 | 能力要求 | 退化形 |
  |---|---|---|
  | `.V{args}`，`V` 就是 `T` | `T` 有 `__init__` | `var a: T = undefined; T::__init__(a.&, args);`（到位构造） |
  | `.V{args}`，`V` 就是 `T` | 无 `__init__` | 零初始化 + 具名字段填充（§5.10 构造表达式） |
  | 已有值 `x: T` | `T` 有 `__init_copy__` | `var a: T = undefined; T::__init_copy__(a.&, x.&);` |
  | 已有值 `x: U`（`U` 非 `T`） | 单参 `__init__(u: U)` | `var a: T = undefined; T::__init__(a.&, x);`（**隐式构造**） |
  | `.{args}` 匿名位置源，`T` 为 struct | `T` 有用户 `__init_copy__` | 匿名物化三连：临时出生 → `T::__init_copy__(a.&, $tmp.&)` → 临时析构（ANON_COPY） |
  | `.{args}` 匿名位置源，`T` 为 struct | 无用户 `__init_copy__` | `var a: T = undefined;` 后按声明序逐字段落位（平凡直赋 / class 字段钩子 / 非平凡 struct 字段 `$copy$F`，ANON_FIELDS） |
  | 位兼容转换（§5.7 类型转换） | safe_cast 通道 | 零初始化 + 位模式转换（不经钩子） |

  **向上转换不出现在值场景**：`__init_copy__` 的源类型必须**严格等于**
  转换目标类型。class 的 `extends` 声明（§3.5.1）是编译期成员迁移，不构成
  子类型关系（class 间赋值要求类型严格相等，§2.13）；类型层 `extends` 运算
  （§2.11/§2.13）与声明关键字同名不同物，struct 的复用声明用 `...` 展开。
  向上转换只发生在**指针**场景（指针协变递归 `*D extends *B ⟺ D extends B`，
  §2.13），而指针**不自动派发魔法方法**（§3.15.2），两者互不相交——不存在
  "`.V{args}` 上行到 `T` 触发 `__init_copy__` 中转"的形态。

  通道都没有命中 → **回退 memcpy 位拷贝通道**（零初始化 + 位模式拷贝）。
  clux 数据严格兼容 `memcpy`：没有 `__init_copy__` 的类型，其同类型初始化按
  位拷贝直通；copy 指针字段造成的 UAF / double-free 由实现者自己负责，
  编译器不做静态拦截。**move-only 类型**（`Fatal` / `Own`）的实现方式就是
  提供 `__init_copy__` 并在实现里置空源对象——钩子一旦存在，位拷贝通道即被
  钩子接管，move 语义由此达成。
- **实参传递与返回值同构**：形参本质是函数帧上的临时变量定义。
  `foo(a)`（`a: B`，形参类型 `B`）退化为
  `var $tmp$init$N: B = undefined; B::__init_copy__($tmp$init$N.&, a.&); foo($tmp$init$N);`。
  返回值槽是调用方提供的隐藏目标位，同样到位构造——所有权随构造完成转移，
  没有中间拷贝存在，也就没有需要特判消除的拷贝（NRVO 语义自然成立）。
- **单遍退化封口**：生命周期退化在归一期**单遍**完成——类型物化后钩子能力
  已定型，无需不动点迭代。退化产物以 `$tmp$init$N` 合成名锚定：`$` 前缀名字
  不可能出现在用户源码（语义期报错），退化后实参根是合成名，"以用户名为
  实参的调用"这一可退化形态在退化后天然消失——重复扫描稳定（幂等），编译器
  不会掉进"对改写结果再次改写"的无限递归。
- `__init__` **不允许**把类型自身当形参（`func __init__(self: *out T, o: T)`）：构造
  `T` 需要先有 `T`，而参数传递本身又是构造 → 编译期无限递归。编译器直接拒绝
  这种声明，并提示改用 `__init_copy__`。`__init_copy__` 形参是指针，所以
  "参数传递 = 构造"不会自递归。
- `__init__` 存在时禁用具名（`.T{ .field = ... }`）构造；只有一个非 `self`
  参数时支持**隐式构造**——源表达式是已有值的位置（变量 / 成员 / 下标 /
  解引用 / 解包）时同样插入构造调用。

#### 3.15.5a 初始化钩子的 TDZ 规则

生命周期钩子调用有三层特殊 TDZ 要求：

1. **调用点类型驱动**：`__init__` / `__init_copy__` 的 `self` 形参强制
   `*out T`（构造系门禁——赋值 / 析构钩子的 `self` 保持 `*T`）。TDZ 豁免
   不再是"按名豁免通道"：调用点按 **callee 签名类型**驱动——被调函数首参
   带 `out` 编码时，实参 walk 前对该目标置"待写"状态，`undefined` 目标的
   取址（含退化形 `T::__init__(a.&, ...)`）据此合法；首参不带 `out` 的
   调用不产生任何豁免。
2. **钩子体内字段 TDZ**：进入 `__init__` / `__init_copy__` 体时 `self` 的
   **全部字段**处于 TDZ：
   - 读未赋值字段（含复合赋值隐含的读取）→ 编译错误；
   - 写字段合法，该字段赋值即清除 TDZ；
   - `self` 整体取址合法（钩子协议本身传 `self.&`）；把 `self` 传给其他函数
     不受静态限制——字段 TDZ 只约束钩子体内的**直接字段访问**；
   - `__assign__` / `__dispose__` 的 `self` 是已构造对象，**无**字段 TDZ。
3. **退出检查**：钩子退出（块尾 / `return` / 控制流汇合）时**所有字段**必须
   离开 TDZ——确定性初始化逐控制流路径检查，任一路径上存在未赋值字段即
   编译错误：

  ```clux
  class T {
      a: i32;
      b: i32;
      func __init__(self: *out T): void {   // 非法：self.b 未被赋值
          _ = self.a;                   // 非法：self.a 尚未初始化（读 TDZ 字段）
          self.a = 123;                 // 合法：TDZ 字段只写
          _ = self.a;                   // 合法：self.a 已赋值
      }
  }
  ```

**move-only 类型**就建立在这些规则上：

  ```clux
  class Fatal[T] {
      ptr: ?*T;
      func __init__(self: *out Fatal[T], p: *T): void { self.ptr = p; }
      func __init_copy__(self: *out Fatal[T], other: *Fatal[T]): void {
          self.ptr = other.take();  // 初始化 = move
      }
      func __assign__(self: *Fatal[T], other: *Fatal[T]): void {  // 赋值钩子 self 保持 *T（目标是已构造对象）
          self.ptr = other.ptr;
          other.ptr = #none(*T);    // 赋值 = move
      }
  }
  var a: Fatal[T] = b;   // 合法：__init_copy__ 把 b 置 none（move）
  a = b;                 // 合法：__assign__ 把 b 置 none（move）
  // 没有 __init_copy__ 时：var a: Fatal[T] = b; memcpy 位拷贝（指针别名
  //                              风险由实现者自负——move-only 必须提供钩子）
  ```

### 3.15.6 限制与诊断

- 方法名以 `__` 开头但不在上表：编译错误（保留名字空间）。
- 形参个数 / 形参类型 / 返回类型不满足表内要求：编译错误（例如 `__not__`
  不返回 `bool`、`__index__` 返回不可解引用的类型、`__slice__` 的边界不是
  `usize`）。
- 内建类型与内建语义优先；想用魔法方法就必须先包成 class（struct 声明
  魔法方法报错）。
- 指针 / `?T` / 数组 / 切片接收者不自动解引用派发：`p + q`（都是 `*T`）不会
  找 `__add__`。
- 泛型 `__init__`（`func __init__[U](self: *T, src: U)`）**支持**：`.T{args}`
  按实参推断 `U` 并实例化方法（同时绑定 class 实例的类型参数），构造节点直接
  调用实例。方法体里用 `comptime if (U extends X)` 分派不同来源形态。注意
  **同类型**初始化不走 `__init__`，而是走 `__init_copy__`（见上）。

## 3.16 unused 治理与输出期剪枝

sema 维护一张**引用登记表**（use registry）：每个函数、全局 var、形参的
引用状态在名字解析 / 调用点解析处逐引用登记（单次 O(1)，幂等）。检查期
与输出期都**只读这张表**——警告与剪枝的判定单点化，不存在按名 / 形态的
散落特判。

### 3.16.1 unused 警告

未被任何引用登记覆盖、且不属于豁免面（见下）的**手写**函数与全局 var
产生一条英文 `warning`（含实体名与引导动作：清理或显式消费）：

```text
warning: function `helper` is never used
```

- warning 不阻断编译、不计入 `has_error`、不拦截产物。
- 已产出 error 的编译单元跳过整个警告趟（带错免检——不在错树上二次报）。
- **形参**：手写函数体内未被读的形参 → warning + 语义期自动在函数体开头
  插入 `_ = <param>;`（复用丢弃绑定，零新语法）。
- **级联抑制**：死实体传递闭包只报根——A 仅被已死 B 引用时只对 B 报一条，
  不对 A 二次警告；互递归的死函数环按源码序取首个报根。

### 3.16.2 豁免面

以下实体一律视为 used（警告与剪枝双豁免），即使字面无调用点：

- `pub` / `export` 实体（导出即 used——公开 API 不可封闭判定）；
- `main` 入口协议函数；
- 魔法方法派发链可达实体（`__init__` / `__add__` / `__dispose__` 等钩子
  ——派发是运行期按形态寻址，编译期不可封闭判定消费面）；
- 装饰器求值体（装饰器在语义期被求值应用，求值体天然"被消费"）;
- 反射可达实体（经登记谓词 API 登记引用，见下）。

合成实体（class 自动生成方法、`$eq` 等合成体）未被消费时**静默剪枝**
（零诊断，产物剔除）；合成函数与豁免面函数的未读形参**不报不插**——
零诊断、零改写（产物逐字节不变）。

### 3.16.3 输出期剪枝

sema 输出期在纯克隆前按引用登记表**剪除**无引用且无豁免的手写实体与
合成实体：

- **类型不剪**（类型声明对产物无影响，避免类型引用面误报）；
- 已使用实体（含豁免面）的产物**逐字节不变**——剪枝的唯一效果是死实体
  从产物消失；
- exec 与 C 后端消费同一剪枝后产物（cbe 零独立剪枝）；
- 带 error 的编译单元跳过剪枝趟（带错免剪）。

**test 块语义自然导出**（剪枝对 test 零特判）：

- `build` / `run` 路径：sema 入口忽略顶层 test 块——其引用不进登记表，
  仅被 test 块引用的函数 / 全局 var 自然 unused，随剪枝剔除（build 孤儿
  清扫）。
- `test` 路径契约：test 块在早期被翻译为 `export func`——导出即 used，
  其引用的函数 / 全局 var 自然保留可执行。

### 3.16.4 反射可达契约

静态反射消费函数 / 类型实体时，经引用登记表的登记谓词 API 登记引用——
**反射可达 = 免剪枝**。反射实现不触碰剪枝趟，剪枝实现不感知反射。
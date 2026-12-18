# 6. 泛型与接口

clux 的泛型是编译期单态化：每个具体实参组合生成独立实体，运行期不保留类型参数。

## 6.1 泛型参数

```clux
func id[T](x: T): T { return x; }

struct Box[T] {
    value: T;
}

type Buffer[T] = []T;
```

类型参数在方括号中声明，使用逗号分隔。

## 6.2 默认值

```clux
func size_of[T = i32](): u64 {
    return #sizeof(T);
}

func f[T, U = i32](x: T): T { return x; }
```

默认值从右向左省略；后面的参数可以有默认值，前面的不能依赖后面的参数。

## 6.3 编译期值参数

```clux
func buffer[N: usize](value: i32): [N]i32 {
    return .[N]i32{ <value, N> };
}
```

值参数显式写 `N: <type>`。泛型参数永远在编译期绑定（整个参数列表都在
编译期单态化），没有"运行期泛型参数"这一形态，因此不需要 `comptime`
修饰词——写 `N: usize` 即可，它在编译期绑定为常量。

## 6.4 参数包

```clux
func first[...Args](args: ...Args): void { }
```

- 参数包必须放在参数列表最后。
- 参数包可以表示一组类型或一组编译期值。
- 包在实例化时展开。

实例化展开在 C 后端的承载形态为**物化期铺平**（US202612170004）：

- rest 形参展开为 N 个 `$` 前缀具体形参（`args: ...Args` →
  `args$0: T0, args$1: T1, ...`），C 产物为普通 N 形参函数签名。
- 体内消费在物化期折叠：`#len(args)` 折叠为元素个数 N 的字面量；
  `args[<编译期整型常量>]` 改写为对应铺平形参 `args$<下标>` 的引用。
- **动态下标禁止**：异构包逐元素类型不同，不存在统一 C 降级——对
  rest 形参的非常量下标访问被显式拒绝（要求编译期常量下标）。

## 6.5 约束

```clux
func write[W extends IWriter[W]](w: *W): void { ... }
```

`extends` 后是类型模式或接口约束；约束在实例化时检查。接口约束按**结构**判定：实参类型提供接口要求的全部成员（名字 + 签名）即为满足，无需 `implements` 声明；不满足时报出第一个缺失或签名不符的成员。**约束满足域仅限 class**（§3.10）——行为成员（方法）只存在于 class，struct 是纯数据记录、无行为可约束，作为约束实参报约束不满足。

## 6.6 显式实例化

```clux
id[i32](1)
Box[str]{ .value = "a" }
Buffer[u8]
```

类型实参用方括号；类型上下文不做隐式推导。

## 6.7 调用点推导

```clux
func pair[T](a: T, b: T): T { return a; }
var x = pair(1, 2);
```

当类型实参未显式写出时，调用点根据实参类型推导。

## 6.8 泛型方法与静态方法

```clux
class Box[T] {
    value: T;

    func map[U](self: *Box[T], f: func(T) -> U): Box[U] {
        return .Box[U]{ f(self.value) };
    }
}

var b = .Box[i32]{ 1 };
var s = b.map[str](func(x: i32): str { return "x"; });
```

## 6.9 泛型接口

```clux
interface IWriter[W] {
    func write(self: *W, data: []u8): void;
}

class File implements IWriter[File] {
    func write(self: *File, data: []u8): void { ... }
}
```

接口只做编译期结构检查，不产生运行期虚表。

## 6.10 实例化语义

- 每个具体类型组合产生一个独立实例。
- 泛型实例的类型元信息和类型装饰器按实例执行。
- 递归实例化必须收敛；实例化深度有上限。
- 实例化后的函数/类型可以像普通函数/类型一样使用。

## 6.11 泛型与元信息

```clux
[[metadata("size", #sizeof(T))]]
struct Box[T] { value: T; }

var n: usize = get_metadata[Box[i32]]("size");
```

泛型类型元信息属于具体实例，而不是泛型定义本身。

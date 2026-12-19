# 9. 装饰器与元信息

## 9.1 装饰器语法

```text
[[ <expr> ]]
```

装饰器可以出现在：

- 顶层 `var` / `func`；
- class 方法；
- struct / class 字段；
- 类型定义（struct / class / enum / union / cunion / bitfield / type alias）。

普通装饰器是值级包装；`metadata` 和类型装饰器是编译期标记。

## 9.2 metadata 装饰器

```clux
[[metadata("name", "user")]]
struct User {
    [[metadata("unit", "px")]]
    x: i32;
}

[[metadata("name", "widget")]]
class Widget {
    [[metadata("role", "handler")]]
    func run(self: *Widget): void { ... }
}
```

语法：

```text
[[metadata("<key>", <compile-time-value>)]]
```

规则：

- key 必须是字符串字面量。
- value 必须是编译期已知值。
- 同一个类型/字段/方法上 key 不得重复。
- 字段元信息属于 struct / class；方法元信息属于 class。
- 类型别名上的 metadata 作用于别名指向的类型；透明别名没有独立身份。

## 9.3 可存储的值

- 整数；
- `bool`；
- `str`；
- 无捕获函数值。

值在编译期求值，运行期只读。

## 9.4 运行期读取

```clux
var name: str = get_metadata[User]("name");
var unit: str = get_field_metadata[User]("x", "unit");
var role: str = get_method_metadata[Widget]("run", "role");
```

返回值类型是元信息条目自身的静态类型：

```clux
[[metadata("level", 3)]]
struct S { }

var level: i32 = get_metadata[S]("level");
```

规则：

- 类型实参必须是具体类型。
- key / 字段名 / 方法名必须是字符串字面量。
- 条目不存在是编译错误。
- 读取在编译期解析为常量，运行期没有查找表。

## 9.5 泛型实例

```clux
[[metadata("size", #sizeof(T))]]
struct Box[T] { value: T; }

var a: usize = get_metadata[Box[i32]]("size");
var b: usize = get_metadata[Box[i64]]("size");
```

泛型类型元信息属于每个具体实例，`T` 绑定为该实例的类型实参。

## 9.6 类型装饰器

类型装饰器是一个泛型 comptime 函数：

```clux
comptime func controller[T](url: str): void {
    metadata[T]("controller.url", url);
}

[[controller("/users")]]
struct UserController { }
```

调用语义：

```text
controller[UserController]("/users")
```

规则：

- 装饰器函数必须是 `comptime func`。
- 恰好有一个目标类型参数，`T` 绑定为被装饰的具体类型。
- 返回类型是 `void`。
- 可以带普通参数。
- 在类型完成之后执行。
- 泛型类型按每个具体实例执行。
- 类型装饰器不产生运行期代码。

## 9.7 类型装饰器写入元信息

```clux
comptime func controller[T](url: str): void {
    metadata[T]("controller.url", url);
}
```

`metadata[T]` 是编译期函数调用：

```text
metadata[<type>]("<key>", <compile-time-value>)
```

它只允许在 comptime 上下文使用；运行期不能写元信息。

## 9.8 编译期读取

```clux
comptime func check[T](): void {
    var url: str = get_metadata[T]("controller.url");
    if (url == "") {
        metadata[T]("controller.empty", true);
    }
}
```

`get_*` 在 comptime 函数内可用，结果直接折叠为常量。

## 9.9 执行顺序

对同一类型：

1. 类型密封；
2. 字段/方法 metadata 登记；
3. 类型装饰器按声明顺序执行。

类型装饰器因此可以读取字段/方法 metadata。

## 9.10 缺失与重复

```clux
var x = get_metadata[S]("missing"); // 编译错误
```

```clux
[[metadata("k", 1)]]
[[metadata("k", 2)]]
struct S { }                         // 编译错误：重复 key
```

## 9.11 值类型与函数

```clux
func handler(x: i32): i32 { return x + 1; }

[[metadata("handler", handler)]]
struct S { }

var f = get_metadata[S]("handler");
var y = f(41);
```

函数值元信息在读取后可以直接调用。

## 9.12 函数标记装饰器（#keep / #name）与 unused 治理

`#keep` 与 `#name` 是编译期内建，作函数装饰器使用时在装饰器消费点被
拦截并转译为被装饰函数声明节点上的**编译期标记**（求值为空，不进入
运行期通道）。标记落在 AST 节点上，随管线所有重建层的节点克隆自动
传播——没有外部侧表，也没有 `$` 前缀启发式判别。

### 9.12.1 #keep —— 豁免与保活

```clux
[[#keep()]]
func legacy_handler(x: i32): i32 { return x; }
```

语义：

- `#name(arg,...)` 文法必带实参括号，空参合法。
- keep 标记 = 豁免 unused 警告 + 作为可达性分析的 **root**：该函数
  引用的传递闭包（被其调用的函数链条）全部保活，零 unused 警告。

### 9.12.2 #name —— 原名标注

```clux
[[#name("handle_request")]]
func $priv$3(a: str): str { return a; }
```

语义：

- 实参必须是字符串字面量，否则编译错误。
- orig 名穿透 mangling：unused 警告报 orig 名；cbe 为非原名函数
  （orig 名 ≠ 渲染名）渲染 `/* orig: xxx */` 原名注释。
- 用户显式标注优先于一切自动附着。

未经 `[[#name()]]` 标注的函数自动附着 orig 名：源码函数在解析/安装后
附着源码名（此时 post-mount 名叶已 mangled 为 `$f$N` 形态）；合成函数
在合成点附着语义名（如 defer 语义名、生命周期钩子语义名）。

### 9.12.3 unused 治理（终态可达性分析）

class 转写完成后、输出生成前的**终态树**（类 C 形态：comptime 已展开、
class 已转写、魔法派发已固化直调、闭包已退化）上运行单遍可达性分析：

- **roots** = 终态树上全部 keep 标记节点集合，含自动打标面：
  - `pub` / `export` 函数（公开 API 面）；
  - main 入口协议函数与 cluxrt_entry 链；
  - class 生命周期钩子合成体（`__init__` / `__init_copy__` /
    `__dispose__` / `__eq__`）；
  - defer func 合成体、`$copy` / `$assign` 合成体；
  - 闭包退化产物。
- **不可达且无 keep 标记的函数**产出一条英文 warning（报 orig 名，
  引导动作：清理或 `[[#keep()]]` 保留）；死引用链只报根（级联抑制），
  死互递归按源码序取根，不死循环。
- **不剪枝**：unused 函数保留在 exec/cbe 产物中，分析层不修改树结构
  （只读分析 + 警告 + unused 标注）。死代码物理剔除由链接器
  （`-ffunction-sections` / `--gc-sections`）接手。
- **cbe 渲染**：unused 函数渲染 `__attribute__((unused))`（下游 cc
  编译零警告）；非原名函数渲染 `/* orig: xxx */` 注释。
- **warning 不阻断编译**：不计入 has_error、不拦截产物；编译单元已带
  error 时分析层整体跳过（带错免检，错树上不产噪音警告）。

### 9.12.4 keep 豁免契约（反射留口）

keep 标记是 unused 豁免的**唯一通道**：静态反射消费函数实体时，由
反射实现对相应节点打 keep 标记即豁免 unused 警告；反射实现不触碰
可达性分析层，分析层也不感知反射。




### 9.13 C 后端形态（cbe 通道）

装饰器在 C 后端按装饰位置分三面（US202612190001 收编后终态，
func/方法面经 US202612190002 decorate_func 物化趟升位态 a）：

- **var 面（D1 折叠收窄）**：模块级被饰 var 的装饰器是编译期函数
  调用——decorate 层材质化 CALL 后经 exec-1（与解释器同源）求值，
  值可渲染为字面量时折叠收窄 VALUE 槽，落 C 静态初始化器直接是
  常量（`[[twice]] var x: i32 = 21;` → `static int32_t ... = 42;`）。
  非可折叠初始化器报语义化英文错误；局部 var 装饰器不受影响。
  出树零 DECORATOR 残留（decorate 层全消费）。
- **func / 方法面（态 a：decorate_func 物化趟编译期应用收编，
  US202612190002）**：被饰 func/方法的装饰器在语义期 decorate 层
  编译期应用完毕——装饰器表达式经 exec-1（与解释器同源）求值得
  wrapper，以被饰函数值为实参 invoke 得包装闭包值，自其 AST 载体
  静态回溯闭包体，与被饰声明重塑为双实体：原体改名
  `$decorated$f`（合成空间，保体前插）+ 新体重绑原名（壳保留、
  BODY 替换为包装体，捕获静态替换后为零捕获普通函数）。包装闭包
  捕获须编译期可知（func 值 → 静态替换；字面量 → inline；运行期
  值 → 英文报错，与 var 面同一约束族）。多装饰器按源序叠放
  （`[[a]][[b]] fn f` ≡ `a(b(f))`）；递归调用经名字解析天然走
  包装后版本。出树零 func 装饰器残留——C 产物中调用点语义 ≡ 包装
  后调用（`[[add100]] func raw` 落 C 后 `raw(5)` 输出 105），
  cbe 正常消费零特判；transform func 防御位降级为不可达守卫
  （仅不变式破坏时触发）。泛型函数（func_template）声明位装饰器
  显式拒绝（沿「泛型按实例计算」语义另行裁决）。
- **类型/字段面**：维持既有拒绝（transform 既有防御位），随语料
  覆盖需求另立项。

comptime func 被折叠通道消费后从 C 产物剥离（无运行期引用即不渲
染），cc 严格零警告。

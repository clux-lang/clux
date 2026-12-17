# 8. 模块、包与 FFI

## 8.1 模块

一个 `.cx` 文件是一个模块。模块通过顶层 `export` 暴露声明：

```clux
export func add(a: i32, b: i32): i32 { return a + b; }
export struct User { name: str; }
```

未导出的顶层声明只在当前模块可见。

## 8.2 导入

```clux
import math from "./math.cx";
import shapes from "./lib/shapes";
```

语法：

```text
import <alias> from "<path>";
```

路径协议：

- **仅显式相对路径**：以 `./` 或 `../` 开头；`.cx` 后缀可省略。
- **项目根逃逸禁令**：项目根按两级判定协议确定——无 `clux.mod` 时为编译器
  执行（工作）目录，引入 `clux.mod` 后为其所在目录（仅作根定位锚点，不作
  模块发现）。import 路径经 `..` 段消解后必须落在项目根内；多级 `../`
  攀爬越界、绝对路径一律报错拒绝，禁止加载项目根外任何文件。
- **循环导入报错**：模块图构建期检测 import 环，快速失败，诊断附 import
  站点回溯链。

包内路径（非相对）从 `deps/` 解析——随包清单立项，规划中未实现（见 §8.5）。

## 8.3 访问导入成员

```clux
import math from "./math.cx";

func main(): i32 {
    return math::add(1, 2);
}
```

命名空间访问使用 `::`。

跨模块消费导出的泛型时，实例化体归属**定义方**模块（模块图路由收集、
装配期归并）；使用方模块只产生对定义方实例的引用，不复制定义体。

### 8.3.1 编译期共享协议（实现注记）

模块注册表为**编译会话级共享**：注册表由编译会话（engine context）
唯一拥有——模块**注册**（名字→模块映射）在模块图构建后一次性全量完成，
模块**内容**（导出面/作用域）仍按拓扑序在使用方之前填充；会话内的
编译期求值环境（exec-1）**只读借用**同一张表，因此编译期求值可以跨模块
消费导出物：

```clux
import shapes from "./lib/shapes";

comptime var x = shapes::scale(2);   // 编译期真实计算（x = 4）
```

求值环境销毁时不释放模块（模块随会话恰释放一次）；在只读求值环境上
注册模块属编程错误，编译器立即报错（fail-fast）。

## 8.4 重新导出

```clux
export * from "./other.cx";
```

重新导出把目标模块的导出表转发到当前模块（**传递闭包**：A reexport B、
B reexport C，则 A 的导出面含 C 的导出，装配期合并消解）。reexport 目标
同样受 §8.2 路径协议约束（仅显式相对、禁逃逸、循环报错）。

## 8.5 包清单（规划中，未实现）

**`clux.mod` 当前不存在于语言中**；以下为协议预留设计，随清单文件立项
实现。项目根两级判定协议中的 `clux.mod` 定位分支同样为预留（见 §8.2）。

包根目录包含 `clux.mod`，JSON 格式：

```json
{
  "name": "example",
  "version": "0.1.0",
  "entry": "src/main.cx"
}
```

多入口/子包：

```json
{
  "name": "example",
  "version": "0.1.0",
  "entry": {
    "example/app": "src/app.cx",
    "example/lib": "src/lib.cx"
  }
}
```

字段：

- `name`：包名，必需。
- `version`：版本字符串，可选。
- `entry`：入口文件，必需；可以是单个路径或子包名到路径的映射。
- `deps`：依赖表，可选；键为依赖名，值为依赖规格。

子包名必须以包名为前缀。

## 8.6 依赖

```json
{
  "deps": {
    "std": "file:../std",
    "http": "github:clux/http@0.1.0"
  }
}
```

依赖安装在包根目录的 `deps/` 下；依赖解析不嵌套。

## 8.7 非路径导入（规划中，未实现）

```clux
import std from "std/string";
```

非相对路径导入从当前包的 `deps/` 中解析；包名是路径第一段。依赖 `clux.mod`
包清单（§8.5），随清单立项实现；当前编译器仅支持 §8.2 的显式相对路径。

## 8.8 动态库声明

```clux
extern lib crt from "c";
```

`"*"` 表示当前进程自身已链接的符号。

`extern lib` 是纯 clux 侧登记语句（供 cfunc/var 限定名解析与 `*`/具名形态
区分）——C 后端产物**零渲染**，不出现在 `.c`/`.h` 中。

## 8.9 外部 C 函数

```clux
extern cfunc crt::puts(s: *const u8): i32;
extern cfunc libc::printf(fmt: str, ...): i32;   // 匿名 variadic 尾参
```

`extern cfunc` 的函数没有函数体，由运行时动态解析符号。只有 `cfunc` 能出现在
`extern` 后面；`extern func ...;` 会被明确拒绝，因为 clux `func` 是 env-first
调用约定，不是 C ABI。

**匿名 variadic 尾参 `...`**（C variadic）：形参表尾位的孤立 `...` 表示 C
可变参数。两个 check 层门禁：`...` **仅允许出现在 extern cfunc 形参表**
（普通 `func` 形参表中的孤立 `...` 报编译错误）；`...` **仅允许尾位**
（非尾位报编译错误）。具名 `...args: Args` 是模板 Rest 参数包语法（§6.4），
有类型载体、走模板通道，不受此约束。调用点签名交验按「定参逐位类型检查 +
超额实参放行」收口——`...` 前的定参（如 `printf` 的 `fmt`）逐位类型检查不
放松，越过定参的超额实参不做逐位交验（与 C 编译器对变参调用的行为一致）；
`...` 无类型，不参与 FFI trivial 逐位检查（§4.17.6）。

`export extern cfunc <lib>::<name>(...): T;` / `export extern var <lib>::<name>: T;`
把 C 声明放进当前模块的导出表，导入方以 `<module>::<name>` 使用。这样一组
纯声明可以构成 **port 包**，描述第三方 C 库；链接信息由包自己的 `clux.mod`
`native` 段提供（见 `docs/port-packages.md`）。**C 后端（`--emit-c`）显式
拒绝 `[export] extern` 声明**（报错 `export extern declarations are not
supported by the C backend`）——cbe 只做 clux 消费 C 方向，导出方向属于
port 包形态、不在 cbe 范围。

**C 后端渲染形态**（`--emit-c`）：`extern cfunc` 由声明方模块 `.c` 自渲染
**自包含 C extern 原型**（按签名逐位渲染，零 include 依赖）——clux 无
`int` 等无指明长度的 C 类型，原型一律渲染定长类型（`i32 → int32_t`、
`str → const char *`）；variadic 尾参渲染 `, ...`。调用点直名调用（lib
alias 不进符号名，C 侧符号即库内名）。**隔离不变式**：产物 include 链
永不出现标准库 IO 头——`runtime/cluxrt.h` 只引
`<stdbool.h>`/`<stddef.h>`/`<stdint.h>` 三个 freestanding 可用头，
stdio/stdlib/string 仅出现在 `cluxrt.c` 翻译单元；自渲染原型与 libc
系统头原型构造性不同现，声明冲突被排除。

## 8.10 外部变量

```clux
extern var crt::errno: i32;
```

外部变量可读写，读写直接作用于动态库中的符号地址。

C 后端渲染 `extern <type> <name>;` 进声明方模块 `.c`（定长类型映射同
§8.9），引用点直名引用。

## 8.11 C ABI 定义

```clux
cfunc clux_add(a: i32, b: i32): i32 {
    return a + b;
}
```

`cfunc` 定义按 C ABI 暴露；它没有捕获环境，不能泛型。

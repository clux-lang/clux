# 04-magic — 魔法方法端到端（#546 批 5）

## 测什么

class + magic 消费点经 `clux build --emit-c` 走 mount 固化后，全部以
普通调用形态进入 C 产物（输出树上零 magic 派发形态）。覆盖：

- §3.15.3 全部 15 个二元钩子（10 算术/位 + lt/le/gt/ge/eq），NE 无
  独立钩子——由 `__eq__` 取反合成；3 个一元钩子（neg/bnot/not）
- `::` 静态方法调用（mount 固化为普通直调，receiver 不前置）
- 类型判等编译期折叠：Pt 无 `__eq__` → `$eq` 逐字段合成；Holder
  （struct 宿主）嵌套递归，字段 e 走 AlwaysEq.`__eq__`（钩子优先）
- `__len__` / `__index__`（读 + 写）/ `__slice__` 消费
- `__deref__` member miss 回退（`w.n` ⇒ `w.__deref__().n`）+ 后缀
  `w.*`（钩子返回 PTR，渲染补 `(*...)` 解引用包裹）
- `__init_copy__` / `__assign__` 消费（cbe 为每个 class 合成这对
  函数，值拷贝构造与赋值固化为对应调用）

## 期望编译器行为

- 二元/一元钩子消费点固化为 `fc0ecd69_Num___add__(&(a), &(b))` 形态
  普通调用（值接收者与右值均包 `.&` 取址）；NE 由 `__eq__` 调用取反
- `::` 静态调用固化为 `fc0ecd69_Num_twice(3)` 普通直调
- struct/class 判等折叠：无 `__eq__` 钩子宿主 `p == q` → 合成
  `$eq` 闭包调用（`Pt__eq_m.$callee(&Pt__eq_m, &p, &q)`）；嵌套
  字段递归——Holder__eq 体内字段 e 调 AlwaysEq`__eq__` 钩子、字段
  k 原生 `==`；cbe 产物中无原生 `==` 施加于 struct/class 值
- `__index__` 写消费 `buf[1] = 20` 固化为 `*__index__(...) = 20`
  间接写；`__slice__` 缺省 hi 展开以 `__len__` 对齐
- `w.n` / `w.*.n` 均渲染 `((*Wrap___deref__(&(w)))).n`（PTR 返回
  包裹 + `.` 成员访问），严格 C11 合法
- 值拷贝 `var a2: Num = a` → `Num___init_copy__(&(a2), &(a))`；
  赋值 `a2 = b` → `Num___assign__(&(a2), &(b))`
- `cc -std=c11 -Wall -Wextra -Werror` 严格零警告编译通过（全部
  合成函数均被消费，无 unused-function）

## 运行期望

```
run_exit=96
```

链接 cluxrt 运行：total 累加 10 算术/位 + 3 一元 + 6 比较 + 静态调用
+ $eq 64 + 嵌套 $eq 128 + len/index/slice + deref 42×2 + 消费段
256 + 512 后对 251 取模，退出码 = clux main 返回值 96。

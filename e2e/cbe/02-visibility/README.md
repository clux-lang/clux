# 02-visibility — 可见性映射

## 测什么

D5 可见性映射：`export` 函数与未导出函数在 C 产物中的链接性分野。

## 期望编译器行为

- `export func main` → 外部链接（非 `static`），原型进 `.h`
- 未导出 `func helper` → `static` 限本翻译单元，不进 `.h`；
  `.c` 内前置声明注明「Forward declarations for non-export functions」
- 跨函数调用消解到模块前缀符号（`fc0ecd69_helper`），未消解原文放行
  通道不触发（callee 本模块内可消解）
- 当前渲染事实（golden 固化）：函数挂载单例闭包形态——`$env` 空
  环境结构体 + `._m` 模块级实例 + `$callee` 函数指针调用，属 M2 批 26
  机械渲染协议，后续协议塌缩须同步更新 golden
- 入口跳板与用例 01 相同（`cluxrt_entry` → `fc0ecd69_main`）

## 运行期望

```
run_exit=7
```

main 转调 helper 返回 7，链接运行退出码 7。

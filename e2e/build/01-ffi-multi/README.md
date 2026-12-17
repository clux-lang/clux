# 01-ffi-multi — build 命令冒烟门禁

## 测什么

US202612170003 §5.28（delta-design §2.7）：`clux build` bin 模式全链
黑盒——orchestrate（import 闭包）→ cbe 多模块 emit 同一 `<out>` →
toolchain 嗅探（规则 1）→ 单命令编译链接（规则 2/3，debug 档
-g -O0 -Wall -Wextra 无 Werror）→ 产物路径打印（规则 6）。

## 运行期望

```
run_exit=0
run_stdout=clux ffi: str=printf num=42
```

产物运行 stdout 输出 `clux ffi: str=printf num=42`，退出码 0
（helper 校验分支返回 1 作旁路断言）。

# 07-unused — 不可达函数 attribute 标注端到端（US202612180001 T3.1）

## 测什么

模块内含从入口不可达的非 export 函数（helper），经 `clux build --emit-c`
走 reach 层终态分析：

- reach 层报根：WARNING `function 'helper' is never used` + NOTE 提示
  `[[#keep()]]`（CLI 退出码仍 0，warning 不阻断构建）
- UNUSED 槽标注随终态树进入 cbe：定义签名渲
  `__attribute__((unused))` 前缀，下游 cc 零 -Wunused-function
- orig 注释：渲染名（模块前缀 mangled 名）≠ orig 名时定义上方渲
  `/* orig: xxx */` 行注释（main/helper 均含）
- static 前置声明（FWD_LOCAL）零标注：与定义同文件紧邻不重复

## 期望编译器行为

- `__attribute__((unused)) static int32_t fc0ecd69_helper(...)` 定义
  头部带 attribute 前缀（orig 注释行之后、static 之前）
- 每个函数定义上方有 `/* orig: <名> */` 行注释
- `cc -std=c11 -Wall -Wextra -Werror` 严格零警告编译通过（helper
  未被消费——attribute 前缀豁免 -Wunused-function）

## 运行期望

```
run_exit=0
```

main 返回 0，退出码 0。

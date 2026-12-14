# 03-bitfields — 位域端到端（#520）

## 测什么

位域声明 + 构造 + 字段读写的最小端到端形态：`clux build --emit-c` 对
`bitfield Flags: u32 { a: 3; b: 5; }` 走完 parser → pipeline → cbe 全链，
位域 typedef 直渲为 C 位域（白皮书 §10.7），布局与引擎 C 分仓逐位一致。

## 期望编译器行为

- `bitfield` 声明渲染为匿名 struct typedef + C 位域成员
  （`uint32_t a: 3; uint32_t b: 5;`），符号带模块前缀 `fc0ecd69_Flags`
- 字段宽度按字面量直渲；位域 typedef 无需前置声明
- 构造 `.Flags{ .a = 1u32, .b = 2u32 }` 渲染为 C 指定初始化器
  `{.a = 1, .b = 2}`；缺省字段依赖 C 聚合零初始化
- 字段读写 `f.a = 5` / `f.a + f.b` 走 binary "." 直渲，与 C 同形，
  截断/回绕语义由 C 编译器按位宽天然保证
- `[]str` 参数走 `(void)args;` 显式 unused 参数处置，严格 C11 零警告

## 运行期望

```
run_exit=7
```

链接 cluxrt 运行：`f.a = 5`、`f.b = 2` → `total = 7`，退出码 = clux
main 返回值 7。

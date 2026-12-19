# 08-metadata — 装饰器 var 面 D1 折叠收窄 e2e 门禁

## 测什么

US202612190001 T3.1：模块级被饰 var 经 sema decorate 层折叠收窄后的
端到端黑盒形态——`[[twice]] var decorated: i32 = 21;` 材质化 CALL 后
经 exec-1 invoke 链折叠为字面量 42，cbe 落 C 静态初始化器
`static int32_t fc0ecd69_decorated = 42;`（golden 钉死零 CALL 残留），
运行期真值输出 run_stdout 单行协议。

## 期望编译器行为

- decorator var 面出树零 DECORATOR（decorate 层全消费）→ cbe 白名单
  天然通过，transform var 防御位零触达
- VALUE 槽折叠为字面量 `42`（exec-1 同源求值）→ C 静态初始化器
  直接落常量（golden 钉死）
- comptime func `twice` 编译期消费后剥离——产物零对应 C 函数，
  cc 零警告（delta-spec 5.31 规则 5 消亡路径）
- clux 自身对 twice 发 `never used` WARNING 属 US202612180001 reach
  层协议（与 cc 警告无关，不阻塞 build；如需消警用 `[[#keep()]]`）

## 运行期望

```
run_exit=0
run_stdout=decorated=42
```

链接运行 stdout 单行：`decorated=42`（折叠真值与 exec 运行期一致），
退出码 0。

# 09-decorated-func — func 装饰器态 a 物化 e2e 门禁

## 测什么

US202612190002 T3.3（态 a 收编）：模块级 `[[add100]] func raw` 经 sema
decorate_func 物化趟声明期消费——原体改名 `$decorated$raw` 前插、壳
保留原位且 BODY 替换为 wrapper 闭包体 clone（捕获 f 静态替换为
`$decorated$raw` 引用、捕获表清除）。cbe 面零装饰器残留/防御位零
触达，物化产物以两个普通 C 函数形态渲染；链接运行断言包装后调用
语义 `raw(5) == 105`。

## 期望编译器行为

- 出树零 DECORATOR（物化趟全消费）→ cbe 白名单天然通过，tr_func
  防御位不可达（D8 不变式）
- 物化双实体渲染为普通 C 函数：`$decorated$raw` 保留原体、`raw`
  体含对原体的调用（`+ 100` 包装语义），零闭包/env 形态
- comptime func `add100` 编译期消费后剥离——产物零对应 C 函数，
  cc 严格零警告
- clux 自身对 add100 的 `never used` WARNING 属 reach 层协议，
  不阻塞 build

## 运行期望

```
run_exit=0
run_stdout=raw=105
```

链接运行 stdout 单行：`raw=105`（态 a 物化包装语义与 exec 运行期一致），退出码 0。

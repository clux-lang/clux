# 06-pack — 参数包 `...Args` rest 形参实例化通道 e2e 门禁

## 测什么

US202612170004 F-03：参数包泛型经 `clux build --emit-c` 的端到端黑盒
形态——rest 形参物化期铺平 + 体内消费降级 + 运行期真值输出
（run_stdout 单行协议）。

## 期望编译器行为

- `pack_count[...Args](tag, args: ...Args)` 物化实参包 `(i32, i32)`：
  形参表铺平为 `(tag, args$0: i32, args$1: i32)` 具体形参（golden 钉死
  C 签名 `(..., const char *tag, int32_t args$0, int32_t args$1)`）
- 体内消费降级：`#len(args)` 物化期折叠为常量 `2usize`；本例经调用
  返回 u64 后 `as i32` 打印（printf 格式符只用 %d 平台无关面）
- `pack_first[...Args](args: ...Args)`：`args[0]` 常量下标改写为
  `args$0` 名叶（golden 钉死）
- printf 经 FFI extern 三声明（05-ffi-printf 同款隔离不变式）

## 运行期望

```
run_exit=0
run_stdout=pack count=2 first=7
```

链接运行 stdout 单行：`pack count=2 first=7`（#len 折叠真值 2 +
args$0 常量下标真值 7），退出码 0。

#!/usr/bin/env bash
# cbe_probe.sh——conformance cbe 产物编译探针（#515 M2-7b 门禁固化）。
#
# 前置：先跑 clux_test 的 CbeConformanceGate（落盘产物到
# build/tmp/cbe_conf_probe/<语料>/，布局 src/main.c|main.h + runtime/）。
# 本脚本逐语料 cc compile-only（-c，不链接——cluxrt 自带 main 且多数语料
# 无 cluxrt_entry 跳板；cluxrt 链接链由 tests/test_cluxrt.cpp 单独门禁）。
#
# 警告口径（批 32 裁决，2026-12-12）：-Werror 使残余告警即失败，但暂时
# 豁免 -Wunused-function/-Wno-unused-variable——约 95% 残余告警是编译器
# 合成物孤儿（class 四钩子/魔法方法/N5 _dispose_<T>/defer 闭包/挂载单例），
# 根因 #529 test 块擦除只删消费点不删定义。unused 治理已立项 #536 移
# sema 侧（出口树可达性），收口后摘除以下两个豁免位，恢复严格零警告。
#
# 用法（WSL/bash 环境，需 cc）：
#   scripts/cbe_probe.sh [probe_dir]     # 缺省 build/tmp/cbe_conf_probe
set -u

probe_dir="${1:-build/tmp/cbe_conf_probe}"
if [ ! -d "$probe_dir" ]; then
  echo "cbe_probe: probe dir not found: $probe_dir" >&2
  echo "  run clux_test --gtest_filter='CbeConformanceGate*' first" >&2
  exit 2
fi

CC="${CC:-cc}"
CFLAGS=(-std=c11 -Wall -Wextra -Werror
        -Wno-unused-function -Wno-unused-variable)

fail=0
checked=0
for main_c in "$probe_dir"/*/src/main.c; do
  [ -f "$main_c" ] || continue
  corpus_dir=$(dirname "$(dirname "$main_c")")
  name=$(basename "$corpus_dir")
  out_obj=$(mktemp /tmp/cbe_probe_XXXXXX.o)
  if "$CC" "${CFLAGS[@]}" -I"$corpus_dir" -c -o "$out_obj" "$main_c" \
      > /tmp/cbe_probe_last.log 2>&1; then
    echo "PASS  $name"
  else
    echo "FAIL  $name"
    sed 's/^/      /' /tmp/cbe_probe_last.log
    fail=$((fail + 1))
  fi
  rm -f "$out_obj"
  checked=$((checked + 1))
done

rm -f /tmp/cbe_probe_last.log
echo "----"
echo "cbe_probe: $checked corpora checked, $fail failed"
[ "$checked" -gt 0 ] || { echo "cbe_probe: no probe output found" >&2; exit 2; }
exit "$fail"

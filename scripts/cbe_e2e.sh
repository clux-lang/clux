#!/usr/bin/env bash
# cbe_e2e.sh——cbe 端到端黑盒门禁（US202612100001 M3-1/M3-2）。
#
# 用例语料：e2e/cbe/<case>/（main.cx 输入 + main.c/main.h golden +
# README.md 用例说明，机器可读期望行 run_exit=<N>）。
#
# 判定（现阶段口径，2026-12-12 裁决：完全黑盒，只经 CLI 进编译器）：
# 1. emit-c 输出符合预期——产物 src/main.c|main.h 与 golden 逐字节
#    diff 零差异；runtime/cluxrt.{c,h} 复制齐备（D8 分层自包含）。
# 2. C 编译器对产物的编译结果符合预期——cc -std=c11 -Wall -Wextra
#    -Werror 严格零警告编译通过；声明 run_exit 的用例进一步链接
#    cluxrt 运行断言退出码。
#
# 前置提示：先确保 CLI 产物新鲜（ninja -C build clux），脚本对陈旧
# 二进制照常执行——陈旧产物导致的失败先查 clux.exe 时间戳再疑输入
# （多目标增量构建的端到端幻影失败教训）。
#
# 用法（WSL/bash 环境，需 cc）：
#   scripts/cbe_e2e.sh [case_dir...]   # 缺省 e2e/cbe/ 下全部用例
set -u

repo_root=$(cd "$(dirname "$0")/.." && pwd)
cd "$repo_root"

CLUX="${CLUX:-}"
if [ -z "$CLUX" ]; then
  # Windows 构建产物带 .exe（WSL 经 binfmt 可直接执行），Linux 裸名。
  for cand in build/clux build/clux.exe; do
    if [ -f "$cand" ]; then
      CLUX="$cand"
      break
    fi
  done
fi
if [ -z "$CLUX" ]; then
  echo "cbe_e2e: compiler CLI not found (build/clux{,.exe})" >&2
  echo "  build it first: ninja -C build clux" >&2
  exit 2
fi

CC="${CC:-cc}"
CFLAGS=(-std=c11 -Wall -Wextra -Werror)
E2E_ROOT="e2e/cbe"
OUT_ROOT="build/tmp/cbe_e2e"

if [ $# -gt 0 ]; then
  cases=("$@")
else
  cases=()
  for d in "$E2E_ROOT"/*/; do
    cases+=("${d%/}")
  done
fi
[ ${#cases[@]} -gt 0 ] || { echo "cbe_e2e: no cases under $E2E_ROOT" >&2; exit 2; }

fail=0
checked=0
for case_dir in "${cases[@]}"; do
  name=$(basename "$case_dir")
  src="$case_dir/main.cx"
  [ -f "$src" ] || { echo "FAIL  $name: missing $src"; fail=$((fail + 1)); continue; }

  out="$OUT_ROOT/$name"
  rm -rf "$out"
  if ! "$CLUX" build "$src" --emit-c --output "$out" > "$OUT_ROOT.last_cmd.log" 2>&1; then
    echo "FAIL  $name: clux build --emit-c exited non-zero"
    sed 's/^/      /' "$OUT_ROOT.last_cmd.log"
    fail=$((fail + 1)); continue
  fi

  # 1. golden diff（emit-c 输出符合预期）。
  golden_fail=0
  for f in src/main.c src/main.h; do
    base=$(basename "$f")
    if ! diff -u "$case_dir/$base" "$out/$f" > "$OUT_ROOT.last_diff.log" 2>&1; then
      echo "FAIL  $name: golden mismatch on $base"
      sed 's/^/      /' "$OUT_ROOT.last_diff.log" | head -30
      golden_fail=1
    fi
  done
  # runtime 复制产物齐备（分层自包含）。
  for f in runtime/cluxrt.c runtime/cluxrt.h; do
    if [ ! -f "$out/$f" ]; then
      echo "FAIL  $name: missing $out/$f"
      golden_fail=1
    fi
  done
  [ "$golden_fail" -eq 0 ] || { fail=$((fail + 1)); continue; }

  # 2. 编译验证：严格 C11 零警告。
  obj=$(mktemp /tmp/cbe_e2e_XXXXXX.o)
  if ! "$CC" "${CFLAGS[@]}" -I"$out" -c -o "$obj" "$out/src/main.c" \
      > "$OUT_ROOT.last_cc.log" 2>&1; then
    echo "FAIL  $name: strict C11 compile"
    sed 's/^/      /' "$OUT_ROOT.last_cc.log"
    rm -f "$obj"
    fail=$((fail + 1)); continue
  fi
  rm -f "$obj"

  # 3. 链接运行（README 声明 run_exit=<N> 的用例）。
  run_exit=$(grep -oE '^[[:space:]]*run_exit=[0-9]+' "$case_dir/README.md" \
             | head -1 | cut -d= -f2 || true)
  if [ -n "${run_exit:-}" ]; then
    app="$OUT_ROOT/${name}_app"
    if ! "$CC" -std=c11 -I"$out" "$out/src/main.c" "$out/runtime/cluxrt.c" \
        -o "$app" >> "$OUT_ROOT.last_cc.log" 2>&1; then
      echo "FAIL  $name: link"
      sed 's/^/      /' "$OUT_ROOT.last_cc.log"
      fail=$((fail + 1)); continue
    fi
    "$app"
    actual=$?
    if [ "$actual" -ne "$run_exit" ]; then
      echo "FAIL  $name: run_exit expected $run_exit, got $actual"
      fail=$((fail + 1)); continue
    fi
  fi

  echo "PASS  $name"
  checked=$((checked + 1))
done

rm -f "$OUT_ROOT.last_cmd.log" "$OUT_ROOT.last_diff.log" "$OUT_ROOT.last_cc.log"
echo "----"
echo "cbe_e2e: $((checked + fail)) cases checked, $fail failed"
exit "$fail"

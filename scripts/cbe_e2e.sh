#!/usr/bin/env bash
# cbe_e2e.sh——cbe 端到端黑盒门禁（US202612100001 M3-1/M3-2）。
#
# 用例语料：e2e/cbe/<case>/（main.cx 输入 + main.c/main.h golden +
# README.md 用例说明，机器可读期望行 run_exit=<N>）。
#
# 判定（现阶段口径，2026-12-12 裁决：完全黑盒，只经 CLI 进编译器；
# US202612170002 T3 扩展：多模块 emit + run_stdout 协议）：
# 1. emit-c 输出符合预期——用例目录全部 *.cx 各自经 CLI emit 到同一
#    <out>（产物落 <out>/src/<词干>.c|.h，多模块布局同构）；用例目录
#    内每个 golden（*.c/*.h）与 <out>/src/ 下同名产物逐字节 diff 零
#    差异；runtime/cluxrt.{c,h} 复制齐备（D8 分层自包含）。
# 2. C 编译器对产物的编译结果符合预期——<out>/src/*.c 每个翻译单元
#    cc -std=c11 -Wall -Wextra -Werror 严格零警告编译通过。
# 3. README 声明 run_exit=<N> 或 run_stdout=<...> 的用例——全部翻译
#    单元 + cluxrt 链接运行：run_stdout 声明值与实际 stdout 比对
#    （声明值不含尾换行，剥除实际输出末尾单个 \n 后逐字节比对，先断言
#    输出再断言退出码）；run_exit 声明值比对退出码。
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
# Windows Git-Bash 下可执行产物须显带 .exe（MSYS/MINGW 链接器不带
# 后缀不产出可执行文件）；WSL/Linux 空。
exe_suffix=""
case "$(uname)" in
  MINGW*|MSYS*|CYGWIN*) exe_suffix=".exe" ;;
esac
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
  # 多模块 emit（US202612170002 T3.2）：用例目录全部 *.cx 逐一经 CLI
  # emit 到同一 <out>——main.cx 是必有入口，辅助模块（如 helper.cx）
  # 各自独立 emit，产物布局同构（<out>/src/<词干>.c|.h）。
  build_fail=0
  for cx in "$case_dir"/*.cx; do
    [ -e "$cx" ] || continue
    if ! "$CLUX" build "$cx" --emit-c --output "$out" > "$OUT_ROOT.last_cmd.log" 2>&1; then
      echo "FAIL  $name: clux build --emit-c exited non-zero ($cx)"
      sed 's/^/      /' "$OUT_ROOT.last_cmd.log"
      build_fail=1
      break
    fi
  done
  [ "$build_fail" -eq 0 ] || { fail=$((fail + 1)); continue; }

  # 1. golden diff（emit-c 输出符合预期）：用例目录每个 golden
  #    （*.c/*.h）对应 <out>/src/ 同名产物。
  golden_fail=0
  for f in "$case_dir"/*.c "$case_dir"/*.h; do
    [ -e "$f" ] || continue
    base=$(basename "$f")
    if ! diff -u "$f" "$out/src/$base" > "$OUT_ROOT.last_diff.log" 2>&1; then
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

  # 2. 编译验证：严格 C11 零警告——<out>/src/ 每个翻译单元。
  compile_fail=0
  for src_c in "$out"/src/*.c; do
    [ -e "$src_c" ] || continue
    obj=$(mktemp /tmp/cbe_e2e_XXXXXX.o)
    if ! "$CC" "${CFLAGS[@]}" -I"$out" -c -o "$obj" "$src_c" \
        > "$OUT_ROOT.last_cc.log" 2>&1; then
      echo "FAIL  $name: strict C11 compile ($src_c)"
      sed 's/^/      /' "$OUT_ROOT.last_cc.log"
      compile_fail=1
    fi
    rm -f "$obj"
    [ "$compile_fail" -eq 0 ] || break
  done
  [ "$compile_fail" -eq 0 ] || { fail=$((fail + 1)); continue; }

  # 3. 链接运行（README 声明 run_exit=<N> 或 run_stdout=<...> 的用例）。
  run_exit=$(grep -oE '^[[:space:]]*run_exit=[0-9]+' "$case_dir/README.md" \
             | head -1 | cut -d= -f2 || true)
  run_stdout=$(sed -n 's/^[[:space:]]*run_stdout=\(.*\)$/\1/p' \
                   "$case_dir/README.md" | head -1)
  if [ -n "${run_exit:-}" ] || [ -n "${run_stdout:-}" ]; then
    app="$OUT_ROOT/${name}_app$exe_suffix"
    if ! "$CC" -std=c11 -I"$out" "$out"/src/*.c "$out/runtime/cluxrt.c" \
        -o "$app" >> "$OUT_ROOT.last_cc.log" 2>&1; then
      echo "FAIL  $name: link"
      sed 's/^/      /' "$OUT_ROOT.last_cc.log"
      fail=$((fail + 1)); continue
    fi
    stdout_f="$OUT_ROOT/${name}_stdout.txt"
    "$app" > "$stdout_f"
    actual=$?
    # run_stdout 比对（US202612170002 T3.1）：声明值不含尾换行；剥除
    # 实际输出末尾单个 \n 后逐字节比对（printf 不自动补换行，用例自行
    # 控制）。先断言输出再断言退出码。
    if [ -n "${run_stdout:-}" ]; then
      raw=$(cat "$stdout_f" && printf x) # 哨兵防命令替换吞尾换行
      raw=${raw%x}
      case "$raw" in
        *$'\n') raw=${raw%$'\n'} ;; # 剥除末尾单个 \n
      esac
      case "$raw" in
        *$'\r') raw=${raw%$'\r'} ;; # Windows 文本模式行尾 \r\n 视作单个换行
      esac
      if [ "$raw" != "$run_stdout" ]; then
        echo "FAIL  $name: run_stdout mismatch"
        echo "      expected: $run_stdout"
        echo "      actual  : $raw"
        fail=$((fail + 1)); continue
      fi
    fi
    if [ -n "${run_exit:-}" ] && [ "$actual" -ne "$run_exit" ]; then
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

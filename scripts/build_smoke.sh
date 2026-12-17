#!/usr/bin/env bash
# build_smoke.sh——`clux build` bin 模式端到端冒烟门禁（US202612170003
# T3，delta-design §2.7）。独立于 scripts/cbe_e2e.sh（后者字节级零改动）。
#
# 用例语料：e2e/build/<case>/（main.cx 入口 + 可选辅助模块 *.cx +
# README.md 机器可读期望行 run_exit=<N> / run_stdout=<...>）。
#
# 判定（§5.28 规则 1/2/3/5/6 全链黑盒）：
# 1. `clux build <case>/main.cx -o <out>` 退出码 0——orchestrate →
#    多模块 emit → toolchain 嗅探 → 单命令编译链接全链成功；stdout
#    末行为产物路径（规则 6，产物存在性由运行步骤隐式断言）。
# 2. 产物运行：run_stdout 声明值与实际 stdout 比对（声明值不含尾
#    换行，剥除实际输出末尾单个 \n 后逐字节比对，先断言输出再断言
#    退出码）；run_exit 声明值比对退出码。
#
# cdylib/staticlib 第三方链接消费验收随库模式 story 暂缓另立项
#（2026-12-17 裁决，规则 4 暂缓注记）。
#
# 用法（需 PATH 可嗅探到 C 编译器：cc/clang/gcc，规则 1）：
#   scripts/build_smoke.sh [case_dir...]   # 缺省 e2e/build/ 下全部用例
set -u

repo_root=$(cd "$(dirname "$0")/.." && pwd)
cd "$repo_root"

CLUX="${CLUX:-}"
if [ -z "$CLUX" ]; then
  # 探测顺序按运行平台分派：产物后缀两端不同（exe/裸名），Windows clux.exe
  # 经 WSL binfmt 可跑但产出带 .exe 的产物与平台断言不符——WSL 下优先
  # 裸名构建产物，仅未建裸名时回退 .exe。
  case "$(uname)" in
    Linux*) cands=(build/clux build/clux.exe) ;;
    *) cands=(build/clux.exe build/clux) ;;
  esac
  for cand in "${cands[@]}"; do
    if [ -f "$cand" ]; then
      CLUX="$cand"
      break
    fi
  done
fi
if [ -z "$CLUX" ]; then
  echo "build_smoke: compiler CLI not found (build/clux{,.exe})" >&2
  echo "  build it first: ninja -C build clux" >&2
  exit 2
fi

# Windows/MSYS 下 clux build 产物显带 .exe（toolchain is_windows 分叉）；
# WSL/Linux 无后缀。
exe_suffix=""
case "$(uname)" in
  MINGW*|MSYS*|CYGWIN*) exe_suffix=".exe" ;;
esac
E2E_ROOT="e2e/build"
OUT_ROOT="build/tmp/build_smoke"
mkdir -p "$OUT_ROOT"

if [ $# -gt 0 ]; then
  cases=("$@")
else
  cases=()
  for d in "$E2E_ROOT"/*/; do
    cases+=("${d%/}")
  done
fi
[ ${#cases[@]} -gt 0 ] || { echo "build_smoke: no cases under $E2E_ROOT" >&2; exit 2; }

fail=0
checked=0
for case_dir in "${cases[@]}"; do
  name=$(basename "$case_dir")
  src="$case_dir/main.cx"
  [ -f "$src" ] || { echo "FAIL  $name: missing $src"; fail=$((fail + 1)); continue; }

  out="$OUT_ROOT/$name"
  rm -rf "$out"
  stdout_f="$OUT_ROOT/${name}_stdout.txt"
  # 1. clux build 全链（bin 模式默认路径）；stdout 落捕档（产物路径行）。
  if ! "$CLUX" build "$src" -o "$out" > "$stdout_f" 2> "$OUT_ROOT.last_cmd.log"; then
    echo "FAIL  $name: clux build exited non-zero"
    sed 's/^/      /' "$OUT_ROOT.last_cmd.log"
    fail=$((fail + 1)); continue
  fi

  # 2. 产物运行断言（README 机器可读期望行）。
  run_exit=$(grep -oE '^[[:space:]]*run_exit=[0-9]+' "$case_dir/README.md" \
             | head -1 | cut -d= -f2 || true)
  run_stdout=$(sed -n 's/^[[:space:]]*run_stdout=\(.*\)$/\1/p' \
                   "$case_dir/README.md" | head -1)
  if [ -z "${run_exit:-}" ] && [ -z "${run_stdout:-}" ]; then
    echo "FAIL  $name: README.md declares neither run_exit nor run_stdout"
    fail=$((fail + 1)); continue
  fi

  app="$out/main$exe_suffix"
  if [ ! -f "$app" ]; then
    echo "FAIL  $name: missing artifact $app"
    sed 's/^/      /' "$stdout_f"
    fail=$((fail + 1)); continue
  fi

  "$app" > "$OUT_ROOT.${name}.run.log" 2>&1
  actual=$?
  if [ -n "${run_stdout:-}" ]; then
    raw=$(cat "$OUT_ROOT.${name}.run.log" && printf x) # 哨兵防命令替换吞尾换行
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
    sed 's/^/      /' "$OUT_ROOT.${name}.run.log"
    fail=$((fail + 1)); continue
  fi

  echo "PASS  $name"
  checked=$((checked + 1))
done

rm -f "$OUT_ROOT.last_cmd.log" "$OUT_ROOT.${name}.run.log" 2>/dev/null || true
echo "----"
echo "build_smoke: $((checked + fail)) cases checked, $fail failed"
exit "$fail"

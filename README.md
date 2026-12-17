# clux

> **C, but with LUX** — a minimal, statically-typed, C-like language.

clux is a small systems-language project experimenting with a clean, modern take on
C syntax: `var` type inference, `as` casts (no `(T)x`), strict `bool`, no implicit
conversions, and `{}` block statements. The compiler front-end is written in C11
using a hand-rolled "C-style OOP" style (opaque structs + vtable, all memory via a
custom `allocator_t`).

```
func main(): i32 {
    var name = "clux";
    printf("hello, %s\n", name);
    return 0;
}
```

## Status

M1–M7 are implemented and runnable end-to-end (lex → parse → desugar → sema →
C backend → host C compiler). `clux run` / `clux test` use the C backend.
M7 (generics) is implemented: generic functions, generic types
(`struct`/`enum`/`union`/alias instances with methods, generic methods and
recursive structs), comptime value parameters (`Matrix[T, N: u64]`),
type parameter packs including `<...Args>` type expansion, `extends` structure
constraints (`?`, `<?>`, `?*?`, `&`/`|`) and compile-time `interface` /
`implements` have landed. See `docs/whitepaper/README.md`.

**Language features available today**

- **M1 — core**: `i8 i16 i32 i64 u8 u16 u32 u64 f32 f64 bool str void`; `var` with
  inference or `: T` annotation; numeric/float suffixes (`7i8`, `2.5f32`) and
  multi-base literals (`0xFF`, `0o17`, `0b1010`); functions (no forward declarations);
  `if`/`else`, `while`, `for`, `break`/`continue`/`return`; full operator set with
  compound assignment; explicit `as` casts and **no implicit cross-type conversions**;
  `printf` builtin; duck-typed layout compatibility; TDZ (definite-assignment) analysis;
  compile-time evaluation (CTFE) for constant slots.
- **M2 — C-level expressiveness (minus pointers)**: `struct` / `enum` / tag `union` /
  `cunion`; static arrays `[N]T`; tuples `<T1,T2>` (with array↔tuple conversion);
  `switch` (no fallthrough); `do`/`while`; `type` aliases and compile-time type
  computation (`extends`, `==`, `?:`); `#sizeof` / `#alignof` / `#typeof`; function types
  `func(...)->T` and function literals; optional `?T` with `nil` (no path narrowing) and
  `.!` unwrap; `comptime var` / `comptime func`; `const` / `volatile` as real types;
  **`static_assert(cond, "msg")`** — standard compile-time assertion statement:
  the condition is folded by CTFE and a false/non-constant condition fails the
  build; assertions in pruned `comptime if` branches are not checked (useful for
  generic guards like `static_assert(T != i32, "...")`);
  fill value packs `.[N]T{ <v, M> }`;
  **`foreach`** — for-each sugar over arrays/slices, expanded by the front-end
  desugaring layer (`src/desugar/`) into an index `for` loop before sema, so
  sema / compiler / CTFE never see it (`tests/desugar_test.cpp`, `tests/foreach_test.cpp`).
- **M3 — pointers**: raw `*T` (C-like lifetime), postfix `.&` / `.*`,
  `*void` as the type-erasure boundary (C-style `void*` absorption), closure
  capture rules. Heap allocation is **not** a language
  feature: call `libc::malloc` / `libc::free` through FFI and initialize/free
  fields explicitly. Compile-time ownership was removed; the compiler only
  checks raw pointers. See `docs/whitepaper/02-types.md`.
- **M4 — slices and strings**: `[]T` fat pointers, `#slice(pointer, len)` (a
  non-allocating slice view), `#len`, `s[a:b]` slicing, `str` slicing to
  `[] const u8`, bounds checks.
- **M5 — modules**: `export` on global declarations, `import alias from "./mod"` with
  `alias::member` access, **relative path resolution against the importing file's
  directory** (`./`, `../`, `\`→`/` normalization, `.`/`..` collapsing, implicit `.cx`),
  **proxy re-export** (`export * from "./mod"`) with conflict detection, module-scoped
  globals, and circular-dependency detection. Imports are either relative source
  modules (`./`, `../`) or package names resolved from `deps/<pkg>/` (whose
  `clux.mod` supplies the entry); **import kind is never inferred from the file
  extension** (a `.so`/`.dll` suffix does not mean "dynamic library").
- **M6 — FFI**: `extern lib <alias> from "<library>"` (`"*"` = the current process),
  `extern cfunc` declarations lowered to direct C prototypes (`extern func` is
  rejected — clux `func` is not C ABI),
  `cfunc` definitions usable as C callbacks, `extern var` global data symbols, conditional declarations
  (`assert(OS_TYPE == "WIN64" ...)`, `-D KEY=VALUE`), `[[stdcall]]` / `[[cdecl]]`
  calling-convention decorators on C ABI functions, and recursive C-ABI type checking
  (scalars, pointers, `*void`, `str`, struct / cunion / enum). Port packages can
  `export extern cfunc/var`, so a pure-declaration `port.cx` is importable as a
  normal module (`port::fn` / `port::global`); `clux.mod`'s `native` section
  supplies `link` / `libdirs` / `runtime` for already-built C libraries
  (clux does not compile C sources or read C headers). `clux install
  --allow-scripts` runs opt-in `postinstall` hooks that may download/build
  those libs — see `docs/port-packages.md`.

**Not yet implemented**

- M7 generics: generic `func f[T]` with monomorphization, explicit/inferred
  type arguments, defaults and asymmetric ownership inference; generic
  `struct`/`enum`/`union`/`type` aliases with methods (including recursive
  structs); comptime value parameters (`N: u64`, explicit / inferred
  from array lengths / defaulted) for functions and types; type parameter
  packs (`func f[...Args](args: ...Args)`, explicit or inferred, empty packs,
  `#len(args)` / `args[i]` over the entry tuple); `extends` structure
  constraints with `?` / `<?>` / `?*?`, type/array/tuple/func/generic patterns
  and `&`/`|` composition; compile-time `interface` declarations,
  `struct ... implements I[...]` checking (attributes + method signatures),
  `T extends I[T]` constraints, generic methods (`func map_into[U]`,
  inferred at the call site and dispatched by direct CALL to the instance),
  static generic methods, `<...Args>` tuple type expansion (alias and struct
  parameter packs), cross-module instantiation (`mod::Box[i32]`,
  `mod::id[i32](...)`, generic methods, generic re-exports), interface
  composition with `&`, and comptime value parameter packs (`...N: u64`
  with `N[i]` / `#len(N)`). Remaining M7 gaps are tracked in
  `docs/whitepaper/06-generics.md`.
- `clux build` (single-file C backend): generates C and invokes the host C
  compiler (`--emit-c[=PATH]` writes the C only). See
  `docs/whitepaper/12-tooling.md`.
- `clux test`: runs `test "Suite.Name" { ... }` blocks on the C backend,
  one subprocess per test.
- Error handling (M8) and a standard library (M9).

## Build

Requirements:

- CMake ≥ 3.14
- A C11 / C++20 toolchain (tested with Clang / GCC; MSVC-style drivers also work)
- ICU (Unicode support, pulled in via `third_party/icu`)
- GoogleTest (git submodule at `third_party/gtest`)

```sh
git submodule update --init --recursive   # fetch GoogleTest
cmake -S . -B build
cmake --build build
```

Produces:

- `build/clux` — the compiler / runner driver
- `build/clux_test` — the unit + integration test executable

> **Note:** do **not** run `ninja clean` / `--clean-first`. A generated ICU data
> file lives in the build tree and has no rebuild rule; cleaning it breaks the
> next build. Use a fresh build directory for clean rebuilds instead.

> **Note:** the build tree is not tracked for freshness — after pulling source
> changes, rebuild before trusting `build/clux` or test results, or you will be
> running a stale binary against newer sources.

## Coverage

Source-based coverage uses LLVM's instrumentation (`-fprofile-instr-generate
-fcoverage-mapping`). It is opt-in via `-DCLUX_COVERAGE=ON` and only instruments
project sources — `third_party/` (ICU, GoogleTest) and `tests/` are excluded
from the report.

```sh
# Windows: add the LLVM bin directory to PATH or set LLVM_BIN
LLVM_BIN="/d/Program Files/clang+llvm-22.1.3-x86_64-pc-windows-msvc/bin" \
  ./scripts/coverage.sh

# Report only (reuse an existing build-cov/)
./scripts/coverage.sh --report
```

Manual equivalent:

```sh
cmake -B build-cov -DCLUX_COVERAGE=ON
cmake --build build-cov --target clux_test
cd build-cov && LLVM_PROFILE_FILE="cov-%p.profraw" ./clux_test
llvm-profdata merge -sparse *.profraw -o cov.profdata
llvm-cov report ./clux_test -instr-profile=cov.profdata \
    --ignore-filename-regex='(third_party|tests|_deps)'
```

Known exemptions when reading the report:

- `abort()` paths (e.g. allocator OOM) — the profiler is not flushed on abort,
  so these lines always show as uncovered; behaviour is verified by
  `EXPECT_DEATH` tests instead.
- Branches expanded from ICU macros such as `U8_NEXT` inside `position_next`.
- Dead branches already ruled out by an earlier guard.

## Usage

```
clux run <file.cx> [--emit-c[=PATH]]  # build with C backend, then run
clux build <file.cx> [--release] [--emit-c[=PATH]] [--output=PATH] [--locked]
clux test [<file.cx>] [--backend=c]   # run test blocks through C
clux install [--allow-scripts] [--force] [--locked]  # run postinstall hooks
clux format <file.cx> [-o PATH]       # format source in place (or to PATH / stdout)
clux version                          # version info
```

`clux install` never runs package scripts implicitly: without
`--allow-scripts` it only lists them. Hooks run with cwd = package root and
receive `CLUX_PKG_ROOT` / `CLUX_OS` / `CLUX_ARCH` / `CLUX_TARGET`; a
successful hook writes `.clux/postinstall.ok` so it is cached until the command
or its inferred script changes (`--force` reruns it). After hooks it writes
`clux.lock` with each package's `clux.mod` hash, postinstall command/script
hashes and native artifact hashes. `clux build --locked` / `clux install
--locked` verify that lockfile before proceeding.

`--emit-c` writes the generated C (and headers) without compiling/linking;
`clux build` keeps the emitted C under the output directory by default
(`src/` + `runtime/`, alongside the binary). The C compiler is sniffed from
`CC` > clang > gcc > cc; `-std=c11` and the include path are always appended
and cannot be overridden by `CFLAGS`. Default profile is debug
(`-g -O0 -Wall -Wextra`), `--release` switches to `-O2`; neither adds
`-Werror`. Only `.cx` source files are accepted.

Exit codes: `0` success, `1` compile error (unreadable file, lexical / syntax /
semantic error) or runtime error. `clux run` (source) and the executables
produced by `clux build` additionally return `main`'s integer result as the
process exit code.

Language conformance lives in `conformance/` — one `.cx` file per whitepaper
chapter, each declaring the spec requirements for that chapter with the
language's own `test` / `assert` blocks. The cases are implementation-neutral
(no C runtime, no test framework of this project), so they double as the
reference suite for a future self-hosted compiler:

```sh
./build/clux test conformance/02-types.cx
./build/clux test conformance/08-modules/main.cx   # entries with dependencies
```

`clux format` rewrites only whitespace / indentation / comment placement from the token
stream — it preserves declarations (including `union` / `cunion` / `import` / `export`),
keeps semantics, and is idempotent (applying it twice yields the same file). Those three
properties are covered by regression tests (`tests/fmt_test.cpp`, `FmtRegression.*`).

C-backend debugging:

```sh
./build/clux build conformance/02-types.cx   # C kept in ./out alongside the exe
```

## Project layout

```
src/core/        allocator, arena, vec, rbtree, strmap, omap, stream, string
src/parser/      lexer + recursive-descent / Pratt parser (+ source formatter)
src/desugar/     front-end desugaring (parser → sema; `foreach` → index `for`)
src/vm/          shared type/value/scope/function infrastructure (sema/CTFE only)
src/sema/        semantic analysis (shadow-value driven) + comptime
src/ctfe/        compile-time evaluation (AST interpreter for constant slots)
src/cbackend/    sema AST → C IR → generated C → host clang/gcc
src/diag/        shared diagnostic collector
src/driver/      pipeline orchestration (load -> lex -> parse -> sema -> C build -> run)
src/cmd/         subcommand dispatch (run / format / build / test / version)
include/         public headers (mirrors src/)
tests/           C++20 + GoogleTest suites
conformance/     language conformance suite (.cx, features self-declared with test blocks)
docs/            whitepaper (normative language spec)
```

## Documentation

Language specification (normative):

- `docs/README.md` — documentation index and conventions
- `docs/whitepaper/` — lexical structure, types, declarations, statements,
  expressions, generics, modules/FFI, metadata, bitfields, testing, tooling
- `docs/port-packages.md` — port packages (`export extern`) and `clux.mod`'s
  `native` section (`link` / `libdirs` / `runtime`, platform overrides)

## Testing

```sh
cd build && ctest --output-on-failure    # or: ./build/clux_test
```

All registered tests pass. Unit tests cover Lexer / Parser / C backend /
core containers; integration tests execute programs end-to-end through
`driver_run_file` (for `foreach` the CLI is spawned so the program's own
`printf` output can be asserted — see `tests/foreach_test.cpp`), including the
`conformance/` suite (its `test` blocks run through `clux test`, see
`tests/conformance_test.cpp`).

`driver_run_file` **编译并运行**，返回程序 `main` 的返回值（编译错误 / 无法启动 /
异常终止记 1）——所以用例里的 `if (...) { return N; }` 断言是真实生效的。
需要把"编译是否成功"与"程序返回值"分开断言的用例用 `driver_run_file_exit`，
只关心运行成功的用 `clux_expect_program_ok`（见 `tests/test_common.h`）。

> **Host requirement for the whole suite**: some tests create temp files via
> `std::filesystem::temp_directory_path()` / `tmpnam`. On hosts where spawned
> processes are denied writes to the `%TEMP%` root (the `fopen` fails with
> `errno 13`, Permission denied), those tests fail and the UCRT may abort the
> process — which makes the suite exit early and look "mostly green" when in fact
> most tests never ran. Point TMP/TEMP at a writable directory first:
>
> ```powershell
> New-Item -ItemType Directory -Force -Path build\tmp | Out-Null
> $env:TMP = (Resolve-Path build\tmp).Path; $env:TEMP = $env:TMP
> .\build\clux_test.exe
> ```

## Source encoding

All source and documentation files are **UTF-8 without BOM**. (The exception is
`third_party/`, whose MSVC project files need a BOM to be recognised as UTF-8.)

Historical note: some editors on Chinese-locale Windows save as GBK, and `.cpp`
files had crept in with a UTF-8 BOM. Both make Chinese comments render as mojibake
in other tools. A quick check (any output = offenders):

```powershell
Get-ChildItem -Recurse -Include *.c,*.h,*.cpp,*.md -Exclude third_party |
  Where-Object { (Get-Content $_.FullName -AsByteStream -TotalCount 3) -join ',' -eq '239,187,191' }
```

If you see mojibake when reading files in a terminal, check the terminal's codepage
before suspecting the file — on a GBK console, `Get-Content`/`type` render valid
UTF-8 Chinese as garbage:

```powershell
$OutputEncoding = [Console]::OutputEncoding = [Text.Encoding]::UTF8
```

## License

See repository license terms.

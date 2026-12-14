# Vow v0.1: a working implementation

This folder holds the compiler, runtime, tests, benchmarks and demo programs for the language described in [the Vow spec](../vow-language-spec.md).

```
vowc/        the compiler, about 2,900 lines of Python with no dependencies
  lexer.py parser.py ast.py      source to syntax tree
  checker.py check_expr.py       types, mutability, effects, arenas, par-for rules, contracts
  analysis.py                    aliasing rule (E0701) and facts used to remove bounds checks
  cgen.py cgen_expr.py           C11 code generation (restrict pointers, split slices, par-for outlining)
  driver.py                      command line: check | build | run | test | manifest
runtime/vow_rt.h                 header-only runtime: arenas, bounds traps, buffered output, thread pool
tests/                           21 tests (ok/ programs with expected output, err/ programs with expected error code)
bench/                           5 Benchmarks Game programs in Vow, plus Rust versions and run.sh
demos/                           programs showing why this helps agents
vowc.sh                          wrapper: sh vowc.sh run prog.vow --release -- args
```

## Using it

You need Python 3.9 or later and a C compiler. On a Mac, `xcode-select --install` provides clang.

```
sh vowc.sh run bench/nbody.vow --release -- 1000
sh vowc.sh test demos/01_review_the_header/tools.vow      # runs every `example` clause
sh vowc.sh manifest demos/01_review_the_header/tools.vow  # JSON: each function's params, uses, contracts, examples
sh vowc.sh check demos/03_vector_search/racy_search.vow --pretty
python3 tests/run.py                                      # 21 passed, 0 failed
sh bench/run.sh                                           # needs rustc on PATH
```

Diagnostics go to stderr as one JSON object per line. Many of them include a `fix` that a tool can apply without a model, for example `rename`, `change_binding` or `insert_text`.

## Benchmarks against Rust

These were measured on 13 Dec 2026 on a 2-core ARM64 Linux sandbox. Vow was compiled with gcc 12 at -O3 -mcpu=native. Rust was rustc 1.100.1 with opt-level=3, target-cpu=native, fat LTO and codegen-units=1. Each time is the best of 3 runs, and every output matched Rust byte for byte.

| Program | Input | Vow (s) | Rust (s) | Vow ÷ Rust | Why |
|---|---|---|---|---|---|
| binary_trees | 21 | 2.35 | 13.81 | **0.17** | `arena` blocks: allocation is a pointer bump and freeing is one reset. Idiomatic Rust uses `Box`, which means a malloc and free per node. |
| fannkuch | 12 | 28.23 | 28.74 | **0.98** | Fixed-size arrays and no bounds checks once the length facts prove them |
| mandelbrot | 16000 | 9.66 | 9.43 | 1.02 | Both use threads, and both reach the same loop |
| spectral | 5500 | 0.66 | 0.63 | 1.05 | Both use threads |
| nbody | 50M | 4.29 | 2.99 | 1.43 | This is a C compiler result, not a Vow one. Hand-written C runs at 4.0s with both gcc and clang 22, so Vow's generated C matches hand-written C. |

Vow is not faster than Rust everywhere. It wins clearly where the simplest way to write the program in Vow, an arena, is the fast way, while in Rust you would have to reach for a crate such as bumpalo. It roughly ties on loops over numbers. It loses on nbody, because LLVM's Rust frontend vectorises that loop better than either C compiler does. These figures have not been measured on Apple Silicon yet: rerun `sh bench/run.sh` on the Mac.

## What is new in v0.2

- C libraries: `extern fn`, `link`, `import` and the `ptr` type
- Text: f-strings, `==` on strings, and 24 text functions
- Growable lists (`List[T]`) and insertion-ordered maps (`Map[K, V]`), with the same safety rules as slices
- `wrap_add`, `wrap_sub` and `wrap_mul` for deliberate wrap-around
- A new benchmark, `collections`, covering list building, map counting and sorting. It runs at 1.25 times Rust's time.

All of this is set out in section 20 of [the spec](vow-language-spec.md).

Save work with `sh tools/checkpoint.sh "message"`. The checkpoint commits only when every test passes.

## What is not built yet

- Contracts are checked at run time in debug builds and act as optimiser hints in release builds. Nothing is proven statically yet.
- There are no generics, modules, strings beyond `str` byte slices, or hash maps.
- There is no foreign-function interface, so model calls happen in the host program. See demo 2.

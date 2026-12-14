# Vow v0.3: a fast language for AI agents to write

Vow compiles to native Apple Silicon programs through clang. Every function header states what the function may touch (`uses Fs, Net`), what it promises (`requires`, `ensures`) and worked examples the compiler runs. An agent writes the body; you review the header.

## Install on a Mac

1. Unzip `vow-mac.zip` and open Terminal in the `vow` folder.
2. Run `./install.sh`. If Apple's command line tools are missing it starts their installer; run it again afterwards.
3. Try it: `vowc new myapp && cd myapp && vowc run main.vow -- you`

## Point Claude at it

Open your project folder in Claude Code. `vowc new` puts a `CLAUDE.md` there that tells Claude the language rules, the write, check, fix loop and where to find every library function (`vowc doc`). Then just ask: "build a command-line tool that ...", or "a small web app on localhost that ...".

## Commands

```
vowc new NAME                 start a project (main.vow + CLAUDE.md)
vowc check FILES              errors as JSON lines, many with a machine-applicable fix
vowc test FILES               run every `example` clause
vowc run FILES -- ARGS        build in debug mode and run
vowc build FILES -o OUT --release
vowc doc [WORD]               every library function with its effects
vowc manifest FILES           JSON of each function's header, for review tools
```

## What it can do

- Lists, ordered maps, text with f-strings, structs, unions, `match`, results
- Files, folders, environment, running other programs
- TCP servers and clients, HTTP requests, JSON
- Any C library or Mac framework through `extern fn` and `link`
- Arenas for very fast allocation, and `par for` across cores with data races rejected at compile time

Examples: `examples/wordcount` (command-line tool), `examples/todo_web` (web app at localhost), `examples/sysinfo` (runs system commands, prints JSON).

## Folder layout

```
bin/vowc       the command          vowc/      compiler (Python 3, no dependencies)
runtime/       C runtime headers     CLAUDE.md  the agent guide
examples/      tested example apps   tests/     python3 tests/run.py
bench/         benchmarks vs Rust    demos/     why this helps agents
```

## Benchmarks against Rust

Measured on 14 Dec 2026 on an Apple Silicon Mac (macOS 27.0.1, arm64) with `sh tools/mac_check.sh --bench`. Vow was compiled with Apple clang 21 at -O3 -mcpu=apple-m1. Rust was compiled with opt-level=3, target-cpu=native, fat LTO and codegen-units=1. Each time is the best of 3 runs, and every output matched Rust byte for byte.

| Program | Input | Vow (s) | Rust (s) | Vow ÷ Rust | Why |
|---|---|---|---|---|---|
| binary_trees | 21 | 1.30 | 7.92 | **0.16** | `arena` blocks: allocation is a pointer bump and freeing is one reset. Idiomatic Rust uses `Box`, a malloc and free per node. |
| mandelbrot | 16000 | 1.07 | 1.21 | **0.89** | Both use threads |
| nbody | 50M | 1.15 | 1.21 | **0.95** | Apple clang vectorises this loop well; on ARM Linux with gcc it was 1.43 |
| spectral | 5500 | 0.10 | 0.10 | **0.99** | Both use threads |
| fannkuch | 12 | 23.00 | 21.12 | 1.09 | Permutation loops; close to a tie |
| collections | - | 0.28 | 0.19 | 1.50 | List building, map counting and sorting. Rust's hash map and sort are better tuned than Vow's runtime. |

On the Mac, Vow is faster than Rust on four of the six programs and within 10% on fannkuch. Its weak spot is the collections runtime (lists and maps), which is the next thing to tune.

The earlier ARM Linux figures (gcc 12, 2 cores) are kept in the git history; there nbody ran at 1.43 because gcc vectorised it worse than Rust's LLVM.

## What is new in v0.2

- C libraries: `extern fn`, `link`, `import` and the `ptr` type
- Text: f-strings, `==` on strings, and 24 text functions
- Growable lists (`List[T]`) and insertion-ordered maps (`Map[K, V]`), with the same safety rules as slices
- `wrap_add`, `wrap_sub` and `wrap_mul` for deliberate wrap-around
- A new benchmark, `collections`, covering list building, map counting and sorting (1.50 times Rust's time on the Mac).

All of this is set out in section 20 of [the spec](vow-language-spec.md).

Save work with `sh tools/checkpoint.sh "message"`. The checkpoint commits only when every test passes.

## What is not built yet

- Contracts are checked at run time in debug builds; nothing is proven statically yet.
- No user-defined generics; `List[T]` and `Map[K, V]` are built in.
- Native Mac windows are reachable only through C frameworks (`extern fn` + `link framework`); there is no UI library yet. For apps with a screen, the tested route is a local web app (see `examples/todo_web`).
- HTTP client calls use the system `curl`.
- The collections runtime (lists, maps, sort) is 1.5 times slower than Rust's standard library.

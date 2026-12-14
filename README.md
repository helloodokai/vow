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

- Contracts are checked at run time in debug builds; nothing is proven statically yet.
- No user-defined generics; `List[T]` and `Map[K, V]` are built in.
- Native Mac windows are reachable only through C frameworks (`extern fn` + `link framework`); there is no UI library yet. For apps with a screen, the tested route is a local web app (see `examples/todo_web`).
- HTTP client calls use the system `curl`.
- Benchmarks above were measured on ARM Linux, not yet on Apple Silicon: run `sh bench/run.sh` on the Mac (needs Rust).

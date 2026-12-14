# Vow v0.9: a fast language for AI agents to write

Vow compiles to native programs on macOS (Apple Silicon) and Linux servers (ARM and x86) through clang or gcc. Every function header states what the function may touch (`uses Fs, Net`), what it promises (`requires`, `ensures`) and worked examples the compiler runs. An agent writes the body; you review the header.

**Documentation: <https://helloodokai.github.io/vow/>** — the language, the tools, the library and the case for agents, in detail.

## Install on a Mac

1. Unzip `vow-mac.zip` and open Terminal in the `vow` folder.
2. Run `./install.sh`. If Apple's command line tools are missing it starts their installer; run it again afterwards.
3. Try it: `vowc new myapp && cd myapp && vowc run main.vow -- you`

## Install on a Linux server

1. Install a C compiler, Python 3 and SQLite headers, e.g. `sudo apt install build-essential python3 libsqlite3-dev` (Debian/Ubuntu) or `sudo dnf install gcc python3 sqlite-devel` (Fedora/RHEL).
2. Unzip, `cd vow`, run `sh install.sh`. It puts `vowc` in `~/.local/bin`.
3. Start a web service: `vowc new myapi --server`. It includes a `Dockerfile` and a systemd unit in `deploy/`.

Build with `VOW_PORTABLE=1 vowc build ... --release` when the binary must run on a different CPU of the same architecture (Docker images, fleets).

## Point an agent at it

Open your project folder in your coding agent. `vowc new` puts an `AGENTS.md` there that tells any coding agent the language rules, the write, check, fix loop and where to find every library function (`vowc doc`). Then just ask: "build a command-line tool that ...", or "a small web app on localhost that ...".

## Commands

```
vowc new NAME                 start a project (main.vow + AGENTS.md)
vowc new NAME --server        a JSON web service with SQLite, Dockerfile and systemd unit
vowc check FILES              errors as JSON lines, many with a machine-applicable fix
vowc fix FILES [--dry-run]    apply those suggested fixes automatically, then re-check
vowc test FILES               run every `example` clause
vowc run FILES -- ARGS        build in debug mode and run
vowc build FILES -o OUT --release
vowc doc [WORD]               every library function with its effects
vowc run tools/explain.vow -- FILE.vow   plain-English header cards (written in Vow)
vowc run tools/highlight.vow -- FILE.vow  colourised HTML of Vow source (written in Vow)
vowc manifest FILES           JSON of each function's header, for review tools
```

## What it can do

- Lists, ordered maps, text with f-strings, structs, unions, `match`, results
- Files, folders, environment, running other programs
- TCP servers and clients, HTTP requests, JSON
- SQLite built in (`db_open`, `db_exec`, `db_query`) with bound parameters, so SQL injection is not possible through values; the `Db` effect marks every function that touches it
- AI model calls (`ask`, `ask_system`) as the `Model` effect, for Anthropic or OpenAI; set `VOW_MODEL_REPLAY` to replay recorded answers so tests run offline and free
- Any C library or Mac framework through `extern fn` and `link`
- Arenas for very fast allocation, and `par for` across cores with data races rejected at compile time

Examples: `examples/wordcount` (command-line tool), `examples/todo_web` (web app at localhost), `examples/sysinfo` (runs system commands, prints JSON), `examples/csvstats` and `examples/dedupe` (written by another agent from AGENTS.md alone), `examples/calc` (calculator with variables and precedence, written by Claude Code on a real Mac — the first Vow program written by another agent on real hardware; all 20 of its worked examples pass), `examples/habits` (a habit tracker web app with a JSON API, SQLite store and streak maths in pure functions), `examples/forge` (describe a program in English; a model writes it in Vow and the compiler's errors and failing examples drive the fixes; it only runs programs the compiler proves just print).

## Folder layout

```
bin/vowc       the command          vowc/      compiler (Python 3, no dependencies)
runtime/       C runtime headers     AGENTS.md  the agent guide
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

## What is new in v0.9

- Generics: `fn first<T>(xs: List[T], def: T) -> T` and `struct Box<T> { val: T, }` —
  type parameters inferred from arguments, one specialized C function per instantiation.
- Recursive types: `struct Node { val: i64, kids: List[Node] }` — recursion through
  List, Map or slices is fine; by value is E0230.

## What is new in v0.8

- Namespaced imports: `import "../lib/geometry" as geo;` then `geo.dist2(a, b)` — the alias
exposes only that module's `pub` declarations (E0209 for a missing member, E0208 for a private one).
- `vowc review FILES`: one review card per function — signature, effects in plain English
("changes the database; network only to api.stripe.com; pure"), and contract counts. The
reviewer reads the cards, not the bodies.
- `main`'s card shows what it actually does — the entry point may use any effect, so the card
reports its real callees.

## What is new in v0.7

- Fine-grained effects: `Fs(read)`, `Fs(write)`, `Db(read)`, `Db(write)` and `Net("api.stripe.com")`.
  A function that can only read cannot write; a function that may only talk to one host cannot
talk to another (the runtime enforces it). A reviewer can rely on the header.
- HTTP server helpers: `http_read`, `http_method`, `http_path`, `http_header`, `http_body`,
  `http_reply`, `http_reply_json` - request parsing is no longer hand-rolled.
- Dates: `today_utc`, `date_days`, `date_from_days`, `date_add_days`, `date_weekday`.
- `pow_f64` and `stdin_line` (one line of input, empty at end of input).

## What is new in v0.6

- Modules: every file is a module. Declarations are private to their file unless marked
`pub`, so a module's interface is explicit and helpers stay hidden. Private use from
another file is E0208, and `vowc fix` can add the `pub` for you.

## What is new in v0.5

- `vowc fix`: the compiler applies its own suggested fixes (typos, `let` to `var`, missing
effects, integer to `.0`, chained comparisons rewritten Python-style) and re-checks until clean.
- 84 tests including six `vowc fix` scenarios; `examples/calc`, the first program written by
another agent on real hardware, merged with all 20 of its worked examples passing.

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

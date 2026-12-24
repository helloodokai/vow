# Benchmarks against Rust

Six programs, each written in Vow (`*.vow`) and in plain Rust with no crates (`rust/*.rs`), same algorithm.
One command builds both, checks the outputs match byte for byte, and times them:

```
sh bench/run.sh          # full sizes: about 4 minutes on an M3 Max
sh bench/run.sh quick    # smaller inputs, under a minute
```

It prints the machine, both compiler versions and the exact flags before the table.

- Vow: `vowc build --release --native`, tuned for the machine as Rust is by `target-cpu=native`. Contracts and bounds checks stay on; never `--unchecked`.
- Rust: `rustc -C opt-level=3 -C target-cpu=native -C codegen-units=1 -C panic=abort -C lto=fat`.
- Timing: best of 3 wall-clock runs. Ratio is Vow's time over Rust's: below 1 means Vow is faster.

## Latest run

macOS 27.0.1, Apple M3 Max (36 GB), Apple clang 21.0.0, rustc 1.88.0, Vow v0.70, 24 December 2026
([raw output](results/mac-m3max-2026-12-24.txt)). This run predates `--native`: Vow was built for `apple-m1`:

| Program | Argument | Vow (s) | Rust (s) | Vow ÷ Rust |
|---|---|---|---|---|
| binary_trees | 21 | 1.39 | 11.67 | 0.12 |
| nbody | 50000000 | 1.23 | 1.26 | 0.97 |
| mandelbrot | 16000 | 1.51 | 1.49 | 1.01 |
| fannkuch | 12 | 23.85 | 22.63 | 1.05 |
| spectral | 5500 | 0.13 | 0.12 | 1.06 |
| collections | 0 | 0.29 | 0.23 | 1.25 |

What it shows: on the four numeric programs Vow is on par with Rust, within 6% either way, which is about
the run-to-run noise. Both go through LLVM, so parity is what to expect there. On allocation-heavy work
(binary_trees) Vow's arenas are about 8 times faster than `Box`. On lists, maps and sorting (collections)
Vow is about 1.25 times slower than Rust's standard library, down from 1.53 before v0.66 made maps faster;
counting into the map is the gap (Vow sorts faster and iterates as fast).

One machine, one run. Your numbers will differ; run the script.

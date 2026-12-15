# vowc in Vow

A second Vow compiler, written in Vow: about 9,100 lines in 15 modules. It does what `vowc check`,
`build`, `run` and `test` do and produces the same output as the Python compiler in `vowc/`: the same JSON
diagnostics (with fixes), and the same C, byte for byte.

```
python3 -m vowc build selfhost/main.vow -o vowc-vow --release    # build it with the Python compiler
VOWC_ROOT=$PWD ./vowc-vow check prog.vow                         # then use it like vowc
VOWC_ROOT=$PWD ./vowc-vow run prog.vow -- args
```

`VOWC_ROOT` is the Vow folder (for `runtime/` and `std/`); without it the compiler looks one folder above its own.

## Pipeline

`lex` → `parse` (AST in `ast`, nodes as indexes into one list, since Vow has no recursive types) →
`check`, `check_stmt`, `check_expr` (types in `types`, library signatures in `stdlib`) → `analysis`
(aliasing for E0701, facts that drop bounds checks) → `cgen`, `cgen_expr` → `driver` (imports, policy, the C compiler).
Each mirrors the Python module of the same name, and walks the program in the same order, so type
names, temporaries and helpers come out with the same numbers.

`stdlib.vow` is generated from `vowc/stdlib.py` by `tools/selfhost_gen.py`; the test suite fails if it is stale.

## Proof of equivalence

`tools/selfhost_check.py` (part of `tests/run.py`) builds this compiler with vowc, then checks:

- `check` gives the same diagnostics and exit code on every `.vow` file in tests/, examples/, apps/ and selfhost/
- the C is identical for every program in tests/ok, examples/ and apps/, in debug, release and test builds
- every tests/ok program built by it prints the expected output
- bootstrap: the C it emits for itself equals the C vowc emits for it (so the compiler it builds is the same program)

Also checked by hand: 1,800 randomly mutated programs (`check` output identical for all).

## Speed (Apple M-series, median of 7; build includes clang)

| program | `check` Python | `check` Vow | | `build` Python | `build` Vow | |
|---|---|---|---|---|---|---|
| small (tests/ok/fib.vow, 15 lines) | 83 ms | 3 ms | 30x | 204 ms | 131 ms | 1.6x |
| medium (examples/habits, 282 lines) | 94 ms | 4 ms | 23x | 550 ms | 472 ms | 1.2x |
| large (this compiler, 9.1k lines) | 585 ms | 45 ms | 13x | 7.95 s | 7.44 s | 1.1x |

Python cold (no `__pycache__`) adds a few ms on small programs. Front end plus C generation alone
(`VOW_CC=true`): 80 ms vs 5 ms small, 100 ms vs 10 ms medium, 640 ms vs 60 ms large. A `build` is
mostly clang, so it gains less. Bootstrap (this compiler compiling itself, release): 7.5 s, of which
about 7 s is clang.

## Not done yet

These still need the Python compiler: `test --strength`, `--web`, `--mcp`, `--app`, `fix`, `review`,
`manifest`, `map`, `doc`, `new`, `deploy`. Until they are ported, `vowc` stays the Python one.

# 0001: Release builds are portable; native tuning is asked for

Status: accepted, 24 December 2026
Governs: `cpu_flags` and `cc_flags` in `vowc/driver.py`, `vowc/deploy.py`, `bench/run.sh`

## Context

`--release` passed `-march=native` (x86-64) or `-mcpu=native` (ARM Linux). A program built on a newer machine and
copied to an older server started, then died with SIGILL at the first instruction the server lacked. That took down
a live site on a small AWS Lightsail machine. `VOW_PORTABLE=1` avoided it, but only for someone who already knew.

Tuning buys little. On a 2.1 GHz Xeon with clang 18, best of three on reduced inputs, all six `bench/` programs built
for `x86-64` ran within 2% of `native`, and so did `x86-64-v2`.

## Decision

- `--release` MUST build for a CPU every machine of the architecture has: `-march=x86-64`, `-march=armv8-a`, or
  `-mcpu=apple-m1` on Apple Silicon. The flag is always named, because some distributions configure their compiler
  for newer CPUs by default.
- The x86 baseline is `x86-64`, not `x86-64-v2`: v2 was no faster and rules out some machines.
- Native tuning MUST be asked for with `--native`. `vowc deploy` MUST NOT use it.
- `bench/run.sh` MUST use `--native` while the Rust side uses `target-cpu=native`, so the two are compared alike.
- `VOW_PORTABLE` is removed: it would ask for what is already the default.

## Consequences

- A release binary can be copied to any machine of the same system and architecture that has the libraries it needs.
- Programs with hot loops that gain from AVX or newer ARM instructions need `--native` and must be built where they run.
- Check: `_cpu_flag_checks` in `tests/run.py` reads the flags the C compiler is given by build, run and deploy.

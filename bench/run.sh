#!/bin/sh
# Build every benchmark in Vow (release) and Rust, check outputs match, time both.
# Usage: sh bench/run.sh [quick]     (quick = smaller inputs)
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
OUT="${TMPDIR:-/tmp}/vow_bench"
mkdir -p "$OUT"
RUSTC="${RUSTC:-rustc}"
if ! command -v "$RUSTC" >/dev/null 2>&1 && [ -x "$HOME/.cargo/bin/rustc" ]; then
  RUSTC="$HOME/.cargo/bin/rustc"
fi
if [ "$1" = quick ]; then
  SET="nbody:5000000 spectral:2000 mandelbrot:4000 fannkuch:10 binary_trees:18 collections:0"
else
  SET="nbody:50000000 spectral:5500 mandelbrot:16000 fannkuch:12 binary_trees:21 collections:0"
fi
best() {  # best of 3 wall-clock seconds (python timer: macOS `date` has no %N)
  python3 -c '
import subprocess, sys, time
b = 1e9
for _ in range(3):
    s = time.perf_counter()
    subprocess.run(sys.argv[1:], stdout=subprocess.DEVNULL, check=True)
    b = min(b, time.perf_counter() - s)
print(b)' "$@"
}
# what produced these numbers: the machine, both compilers and the exact flags
echo "machine: $(uname -sm) $(sw_vers -productVersion 2>/dev/null) $(sysctl -n machdep.cpu.brand_string 2>/dev/null || grep -m1 'model name' /proc/cpuinfo 2>/dev/null | cut -d: -f2-)"
echo "vowc:    $(git -C "$HERE/.." describe --tags --always 2>/dev/null); vowc build --release --native (contracts and bounds checks on, no --unchecked)"
echo "C:       $( (${VOW_CC:-clang} --version 2>/dev/null || cc --version) | head -1)"
echo "rustc:   $("$RUSTC" --version) -C opt-level=3 -C target-cpu=native -C codegen-units=1 -C panic=abort -C lto=fat"
echo "timing:  best of 3 wall-clock runs each; ratio = vow / rust, below 1 means Vow is faster"
printf "%-14s %-10s %10s %10s %8s  %s\n" program arg vow_s rust_s ratio output
for item in $SET; do
  p=${item%%:*}; a=${item##*:}
  sh "$HERE/../vowc.sh" build "$HERE/$p.vow" -o "$OUT/$p.vow.bin" --release --native
  "$RUSTC" -C opt-level=3 -C target-cpu=native -C codegen-units=1 -C panic=abort -C lto=fat \
      "$HERE/rust/$p.rs" -o "$OUT/$p.rust.bin" 2>/dev/null
  "$OUT/$p.vow.bin" "$a" > "$OUT/$p.vow.out"; "$OUT/$p.rust.bin" "$a" > "$OUT/$p.rust.out"
  if cmp -s "$OUT/$p.vow.out" "$OUT/$p.rust.out"; then same=match; else same=DIFFERENT; fi
  tv=$(best "$OUT/$p.vow.bin" "$a")
  tr=$(best "$OUT/$p.rust.bin" "$a")
  printf "%-14s %-10s %10.3f %10.3f %8.2f  %s\n" "$p" "$a" "$tv" "$tr" "$(echo "$tv $tr" | awk '{print $1/$2}')" "$same"
done

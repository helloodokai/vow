#!/bin/sh
# Build every benchmark in Vow (release) and Rust, check outputs match, time both.
# Usage: sh bench/run.sh [quick]     (quick = smaller inputs)
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
OUT="${TMPDIR:-/tmp}/vow_bench"
mkdir -p "$OUT"
RUSTC="${RUSTC:-rustc}"
if [ "$1" = quick ]; then
  SET="nbody:5000000 spectral:2000 mandelbrot:4000 fannkuch:10 binary_trees:18 collections:0"
else
  SET="nbody:50000000 spectral:5500 mandelbrot:16000 fannkuch:12 binary_trees:21 collections:0"
fi
best() {  # best of 3 wall-clock seconds
  b=999999
  for k in 1 2 3; do
    s=$(date +%s.%N); "$@" > /dev/null; e=$(date +%s.%N)
    b=$(echo "$e $s $b" | awk '{t=$1-$2; print (t<$3)?t:$3}')
  done
  echo "$b"
}
printf "%-14s %-10s %10s %10s %8s  %s\n" program arg vow_s rust_s ratio output
for item in $SET; do
  p=${item%%:*}; a=${item##*:}
  sh "$HERE/../vowc.sh" build "$HERE/$p.vow" -o "$OUT/$p.vow.bin" --release
  "$RUSTC" -C opt-level=3 -C target-cpu=native -C codegen-units=1 -C panic=abort -C lto=fat \
      "$HERE/rust/$p.rs" -o "$OUT/$p.rust.bin" 2>/dev/null
  "$OUT/$p.vow.bin" "$a" > "$OUT/$p.vow.out"; "$OUT/$p.rust.bin" "$a" > "$OUT/$p.rust.out"
  if cmp -s "$OUT/$p.vow.out" "$OUT/$p.rust.out"; then same=match; else same=DIFFERENT; fi
  tv=$(best "$OUT/$p.vow.bin" "$a")
  tr=$(best "$OUT/$p.rust.bin" "$a")
  printf "%-14s %-10s %10.3f %10.3f %8.2f  %s\n" "$p" "$a" "$tv" "$tr" "$(echo "$tv $tr" | awk '{print $1/$2}')" "$same"
done

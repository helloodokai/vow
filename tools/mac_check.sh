#!/bin/sh
# Check Vow on a Mac and write mac-report.txt in the vow folder.
#   sh tools/mac_check.sh           install, tests, examples, starter project
#   sh tools/mac_check.sh --bench   the same, then the Rust speed comparison
#                                   (installs Rust with rustup if it is missing)
cd "$(dirname "$0")/.." || exit 1
R="$PWD/mac-report.txt"
echo "Checking Vow on this Mac. This takes a few minutes; the report goes to $R"
{
  echo "== system"
  sw_vers 2>/dev/null; uname -m
  python3 --version
  cc --version 2>&1 | head -1
  echo "== install"
  sh install.sh </dev/null
  echo "== tests"
  python3 tests/run.py 2>&1 | grep -v '^PASS'
  echo "== examples"
  for e in examples/*/main.vow; do
    echo "-- $e"
    python3 -m vowc test "$e" 2>&1 | tail -2
  done
  echo "== starter project"
  T=$(mktemp -d)
  python3 -m vowc new "$T/app" && python3 -m vowc run "$T/app/main.vow" -- Mac
  echo "starter exit code $?"
  if [ "${1:-}" = "--bench" ]; then
    if ! command -v rustc >/dev/null 2>&1 && [ ! -x "$HOME/.cargo/bin/rustc" ]; then
      echo "== installing rust (rustup, minimal profile)"
      curl -sSf https://sh.rustup.rs | sh -s -- -y --profile minimal
    fi
    echo "== speed comparison (best of 3, seconds; ratio = vow / rust)"
    bash bench/run.sh
  fi
  echo "== done"
} > "$R" 2>&1
echo "Done. Report written to $R"

#!/bin/sh
# Save a checkpoint: run the full test suite and commit only if everything passes.
# Usage: sh tools/checkpoint.sh "what changed"
set -e
cd "$(dirname "$0")/.."
[ -n "$1" ] || { echo "usage: sh tools/checkpoint.sh \"message\""; exit 2; }
result="$(python3 tests/run.py 2>&1 | tail -1)"
echo "$result"
case "$result" in
  *" 0 failed"*) ;;
  *) echo "tests failing - not committed. 'git diff' shows what changed since the last checkpoint."; exit 1 ;;
esac
git add -A
if git diff --cached --quiet; then echo "nothing to commit"; exit 0; fi
git commit -qm "$1 [$result]"
git log --oneline -1

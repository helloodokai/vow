#!/bin/sh
# Run the Vow compiler: ./vowc.sh build prog.vow -o prog --release
HERE="$(cd "$(dirname "$0")" && pwd)"
PYTHONPATH="$HERE${PYTHONPATH:+:$PYTHONPATH}" exec python3 -m vowc "$@"

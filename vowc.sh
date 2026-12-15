#!/bin/sh
# Run the Vow compiler: ./vowc.sh build prog.vow -o prog --release
HERE="$(cd "$(dirname "$0")" && pwd)"
# Not `python3 -m vowc`: that looks in the current folder first, so a folder there called vowc (another
# copy of Vow, say) would run instead of this one. Python's first search folder is made this one.
PYTHONPATH="$HERE${PYTHONPATH:+:$PYTHONPATH}" exec python3 -c "import runpy, sys; sys.path[0] = sys.argv.pop(1); runpy.run_module('vowc', run_name='__main__', alter_sys=True)" "$HERE" "$@"
